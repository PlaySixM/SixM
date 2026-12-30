#pragma once
// 0.2.41.1: how the game moves another player's car on every frame.
//
// Before: the client wrote the car's interpolated pose to the game 20 times a second (in its input tick), the game read
// it 20 times a second (its observation tick) and teleported the car there with SET_ENTITY_COORDS + SET_ENTITY_HEADING:
// at 60 fps the car stood still for two frames and jumped on the third, with no velocity (wheels still, physics settling
// it between jumps: the bobbing on flat ground), and its pitch and roll reset by the heading write.
//
// Now the client writes the pose with its velocity and the time it is for (QPC microseconds, one clock for both
// processes) on every presentation pass, and the game on every frame:
//   * carries that pose on at its velocity to the frame's time (leadPose, at most maxLeadUs);
//   * when it has the car's own handle, steers it there with velocity, the way FiveM's blender does: the target velocity
//     plus a correction that closes the position error in about 1/gain seconds. Height is left to the game's physics
//     (gravity, suspension, the road) unless the error is over zDeadband, so the car sits on its wheels, takes the
//     road's pitch and roll, and its wheels turn with its speed;
//   * sets the heading every frame, keeping the pitch and roll the physics gave it (RotationUnits);
//   * snaps (teleport) only when the car is too far off (snapDistance) or turned the wrong way;
//   * turns the front wheels by the steering angle the turn implies (kinematic bicycle model: tan(steer) = wheelbase *
//     yaw rate / forward speed), smoothed;
//   * 0.2.43 fix ("after I get out of my car it sinks a bit into the road"): leaves a car at rest alone. A parked car
//     the client wants still, where it already stands (restOff, restTurn), gets no velocity, heading or rotation writes,
//     so the game's physics keeps it on its wheels; before, every frame wrote the car's own measured vertical speed back
//     (gravity's last step), which the suspension never got to undo, and the car settled into the road.
// Without a handle the game teleports the car to the led pose on every frame instead (still smooth, no physics).
#include "remote_placement.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace sixm::larp {

// Same boot-relative milliseconds as vehicle feedback. Some Windows SDK
// import libraries omit the precise timer. Keep the existing clock if absent.
inline std::uint64_t flightCaptureMs(std::uint64_t coarse) {
    using Query = void (WINAPI *)(PULONGLONG);
    static const Query query = []() -> Query {
        const auto module = GetModuleHandleW(L"KernelBase.dll");
        return module ? reinterpret_cast<Query>(GetProcAddress(module, "QueryInterruptTimePrecise")) : nullptr;
    }();
    if (!query) return coarse;
    ULONGLONG precise{};
    query(&precise);
    const auto ms = precise / 10000;
    return ms >= coarse && ms - coarse <= 32 ? ms : coarse;
}

/// QPC time in microseconds: the same clock in every process on the machine.
inline std::uint64_t presentationMicros() {
    static const std::uint64_t frequency = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return std::uint64_t(f.QuadPart ? f.QuadPart : 1);
    }();
    LARGE_INTEGER c{};
    QueryPerformanceCounter(&c);
    const auto t = std::uint64_t(c.QuadPart);
    return t / frequency * 1000000ull + t % frequency * 1000000ull / frequency;
}

inline constexpr float twoPi = 2.f * std::numbers::pi_v<float>;
inline float wrapRadians(float a) { return std::remainder(a, twoPi); }

/// The pose `poseUs` was for, carried on at its velocity and yaw rate to `nowUs` (never back, at most maxLeadUs ahead:
/// a late client stops the car instead of sending it off).
inline constexpr std::uint64_t maxLeadUs = 150000;
inline NativePose leadPose(NativePose pose, Vec3f velocity, float yawRate, std::uint64_t poseUs, std::uint64_t nowUs,
                           std::uint64_t leadCapUs = maxLeadUs) {
    if (!poseUs || nowUs <= poseUs) return pose;
    const float s = float(std::min<std::uint64_t>(nowUs - poseUs, leadCapUs)) / 1e6f;
    pose.x += velocity.x * s;
    pose.y += velocity.y * s;
    pose.z += velocity.z * s;
    pose.radians = wrapRadians(pose.radians + yawRate * s);
    return pose;
}

/// The units of GET_ENTITY_ROTATION / SET_ENTITY_ROTATION (order 2) on this build, learned by comparing the yaw with
/// GET_ENTITY_HEADING (radians) on a level car: until three level readings agree, the heading is written with
/// SET_ENTITY_HEADING instead. scale: rotation units per radian (1 or 180/pi), 0 unknown.
struct RotationUnits {
    float scale{};
    int radianVotes{}, degreeVotes{};
    void observe(Vec3f rotation, float headingRad) {
        if (scale || !std::isfinite(rotation.x) || !std::isfinite(rotation.y) || !std::isfinite(rotation.z) ||
            !std::isfinite(headingRad))
            return;
        constexpr float degrees = 180.f / std::numbers::pi_v<float>;
        // Level in either unit: under 0.1 radians (radians) or under 3 degrees (degrees) of pitch and roll.
        const bool levelRad = std::abs(rotation.x) < .1f && std::abs(rotation.y) < .1f;
        const bool levelDeg = std::abs(rotation.x) < 3.f && std::abs(rotation.y) < 3.f;
        // A heading near zero reads the same in both units: no evidence.
        if (std::abs(headingRad) < .2f) return;
        if (levelRad && std::abs(wrapRadians(rotation.z - headingRad)) < .01f) ++radianVotes;
        else if (levelDeg && std::abs(std::remainder(rotation.z - headingRad * degrees, 360.f)) < .6f) ++degreeVotes;
        if (radianVotes >= 3 && !degreeVotes) scale = 1.f;
        if (degreeVotes >= 3 && !radianVotes) scale = degrees;
    }
    /// The rotation that keeps `rotation`'s pitch and roll and turns its yaw to `headingRad`.
    Vec3f withHeading(Vec3f rotation, float currentHeadingRad, float headingRad) const {
        rotation.z += wrapRadians(headingRad - currentHeadingRad) * scale;
        return rotation;
    }
};

struct FollowStep {
    bool snap{};          ///< teleport to the target (too far off), then go on at the target velocity
    bool rest{};          ///< at rest where it should be: write nothing this frame (physics keeps it on its wheels)
    Vec3f velocity{};     ///< the velocity to set this frame
    float heading{};      ///< radians
    float steer{};        ///< front wheel steering, -1..1 of steerLockRad (positive: the turn the yaw rate makes)
    /// Smooth sync C (aircraft mode): set the whole rotation this frame, pitch and roll in radians (nose up, right side
    /// down) with `heading`, instead of the heading alone over the physics' pitch and roll.
    bool air{};
    float pitch{}, roll{};
};
/// Smooth sync C: the attitude the client presents a car with (DesiredCar pitch/roll with carAttitude), radians.
struct FollowAttitude {
    float pitch{}, roll{};
};

// Filter short corrections for a seated passenger, without delaying stops or teleports.
struct PassengerVelocity {
    Vec3f value{};
    std::uint64_t last{};
    Vec3f sample(Vec3f next, std::uint64_t now) {
        if (last && now > last && now - last < 200000 && std::hypot(next.x,next.y) > .3f) {
            const float k = 1.f - std::exp(-float(now-last)/65000.f);
            next.x = value.x + k*(next.x-value.x);
            next.y = value.y + k*(next.y-value.y);
        }
        last = now;
        return value = next;
    }
};
// Some replica bodies accept velocity writes but do not integrate them.
// Measure actual progress since the last frame, excluding our own placement.
// Only replace missing travel, never add a second frame of motion to a
// working simulation. A ticket accepting the request is not proof it moved.
struct ReplicaTravel {
    NativePose base{};
    std::uint64_t last{};
    bool advance(NativePose actual, NativePose target, Vec3f velocity,
                 std::uint64_t now, NativePose &next) {
        const auto prior = base;
        const auto previous = last;
        base = actual;
        last = now;
        if (!previous || now <= previous || now - previous > 166667 ||
            !actual.valid() || !prior.valid() || !target.valid()) return false;
        const float dt = std::min(float(now - previous) / 1e6f, .125f);
        const float speed = std::hypot(velocity.x, velocity.y);
        const float dx = target.x - actual.x, dy = target.y - actual.y;
        const float gap = std::hypot(dx, dy);
        if (!std::isfinite(speed) || speed < .3f || gap < .003f ||
            dx * velocity.x + dy * velocity.y <= 0.f) return false;
        const float progress = ((actual.x - prior.x) * velocity.x + (actual.y - prior.y) * velocity.y) / speed;
        const float expected = speed * dt;
        if (progress >= .65f * expected) return false;
        const float catchup = std::clamp((gap - expected) * 5.f, 0.f, 4.f + .25f * speed);
        const float distance = std::min({gap, 4.f, expected + catchup * dt - std::max(0.f, progress)});
        // Keep suspension height on level roads. Let a stuck body climb
        // or descend gradually on slopes without copying a vertical jump.
        // A horizontal catch-up must not push the body down through a road.
        // Allow only a small rise on a confirmed incline. Descent is handled
        // by suspension and the ordinary velocity step, never by placement.
        const float dz = target.z - actual.z;
        const float lift = dz > .15f && velocity.z > .25f
            ? std::min({dz, .25f * distance, velocity.z * dt, .25f}) : 0.f;
        next = {actual.x + dx * distance / gap, actual.y + dy * distance / gap, actual.z + lift, target.radians};
        return next.valid();
    }
};
struct VehicleFollow {
    ReplicaTravel travel{};
    static constexpr float gain = 5.f;              ///< 1/s: a position error closes in about 0.2 s
    static constexpr float zGain = 2.f;             ///< 1/s, for a height error over zDeadband
    static constexpr float zDeadband = .75f;        ///< m: within it the height is the physics' (road, suspension)
    static constexpr float snapBase = 4.f;          ///< m, plus snapLead seconds of the car's speed
    static constexpr float snapLead = .35f;
    static constexpr float snapHeight = 4.f;        ///< m
    static constexpr float snapTurn = 1.75f;        ///< radians (100 degrees) of heading error
    static constexpr float wheelbase = 2.7f;        ///< m, a typical car
    static constexpr float steerLockRad = .6f;      ///< about 35 degrees at full lock
    static constexpr float steerTimeS = .12f;       ///< smoothing of the shown steering angle
    static constexpr float restSpeed = .3f;         ///< m/s: the client wants the car still...
    static constexpr float restYaw = .05f;          ///< ...not turning (radians per second)...
    static constexpr float restOff = .6f;           ///< ...and it stands within this of the target (m; leave at 1.2)...
    static constexpr float restTurn = .06f;         ///< ...facing within this of it (radians; leave at 0.15)...
    static constexpr float restHeight = 2.f;        ///< ...at about its height (the physics' own height, not the sample's)

    // Smooth sync C (DESIGN-SMOOTH-SYNC 3C): aircraft mode, while the car is in the air (the game says so) or the client's
    // attitude pitches or rolls past airTiltRad, and for airLeaveUs after: the whole rotation from the client every frame
    // (banks, dives, loops), the height followed with no dead band (a helicopter hovers instead of bobbing in 0.75 m), a
    // wider snap (10 m + 0.35 s of speed: a jet covers 2-3 m a frame), and never a snap for the heading (a loop turns it
    // over). Ground cars without an attitude, or level and on their wheels, keep the presentation above.
    static constexpr float airTiltRad = 10.f * std::numbers::pi_v<float> / 180.f;
    static constexpr std::uint64_t airLeaveUs = 300000;
    static constexpr float airZGain = 3.f;          ///< 1/s on the height error, no dead band
    static constexpr float airSnapBase = 10.f, airSnapHeight = 10.f;

    NativePose last{};
    std::uint64_t lastUs{}, airUntilUs{};
    float steer{};
    bool have{}, air{};
    bool resting{};
    unsigned snaps{}, airFrames{};

    void reset() { *this = {}; }

    /// One frame: the car is at `actual`; the client wants it at `target` moving at `velocity` (native units per
    /// second) and turning at `yawRate` (radians per second, the native heading's sense). `attitude`: the client's pitch
    /// and roll (smooth sync C; nullptr from an older client); `inAir`: the game reads the car off the ground.
    FollowStep step(NativePose actual, NativePose target, Vec3f velocity, float yawRate, std::uint64_t nowUs,
                    const FollowAttitude *attitude = nullptr, bool inAir = false) {
        FollowStep out;
        out.heading = target.radians;
        const float dt = have && nowUs > lastUs ? float(nowUs - lastUs) / 1e6f : 0.f;
        const bool timed = dt > 0.f && dt <= .25f;
        const float dx = target.x - actual.x, dy = target.y - actual.y, dz = target.z - actual.z;
        const float off = std::hypot(dx, dy);
        const float speed = std::hypot(velocity.x, velocity.y, velocity.z);
        const float turn = std::abs(wrapRadians(target.radians - actual.radians));
        if (attitude && (inAir || std::abs(attitude->pitch) > airTiltRad || std::abs(attitude->roll) > airTiltRad)) {
            air = true;
            airUntilUs = nowUs + airLeaveUs;
        } else if (air && (!attitude || nowUs >= airUntilUs)) {
            air = false;
        }
        if (air) {
            resting = false;  // an aircraft is never "at rest" mid-air
            travel = {};
            ++airFrames;
            out.air = true;
            out.pitch = attitude->pitch;
            out.roll = attitude->roll;
            out.snap = off > airSnapBase + snapLead * speed || std::abs(dz) > airSnapHeight + snapLead * std::abs(velocity.z);
            if (out.snap) {
                ++snaps;
                out.velocity = velocity;
            } else {
                float cx = dx * gain, cy = dy * gain;
                const float limit = 4.f + .5f * speed, c = std::hypot(cx, cy);
                if (c > limit) { cx *= limit / c; cy *= limit / c; }
                out.velocity = {velocity.x + cx, velocity.y + cy, velocity.z + std::clamp(dz * airZGain, -limit, limit)};
            }
            steer += (0.f - steer) * (timed ? 1.f - std::exp(-dt / steerTimeS) : 1.f);
            out.steer = steer;
            last = out.snap ? target : actual;
            lastUs = nowUs;
            have = true;
            return out;
        }
        // A late packet or one missed game frame should not hard-place a
        // moving car. Keep existing thresholds at rest and on discontinuities.
        const bool rolling = timed && std::hypot(velocity.x,velocity.y) > 2.f;
        const float grace = rolling ? std::min(8.f, speed * .22f) : 0.f;
        out.snap = off > snapBase + snapLead * speed + grace || std::abs(dz) > snapHeight || turn > snapTurn;
        if (out.snap) travel = {};
        const bool still = speed < restSpeed && std::abs(yawRate) < restYaw && std::abs(dz) <= restHeight;
        resting = !out.snap && still && off <= (resting ? 2.f * restOff : restOff) && turn <= (resting ? 2.5f * restTurn : restTurn);
        if (resting) {
            travel = {};
            out.rest = true;
            out.velocity = {};
            out.heading = actual.radians;
            out.steer = steer;
            last = actual;
            lastUs = nowUs;
            have = true;
            return out;
        }
        if (out.snap) {
            ++snaps;
            out.velocity = velocity;
        } else {
            // Horizontal: the target velocity plus a bounded correction.
            float cx = dx * gain, cy = dy * gain;
            const float limit = 4.f + .5f * speed, c = std::hypot(cx, cy);
            if (c > limit) { cx *= limit / c; cy *= limit / c; }
            out.velocity.x = velocity.x + cx;
            out.velocity.y = velocity.y + cy;
            // Vertical: what the physics does now (the car's own measured vertical speed), unless the height is off.
            // A suspension rebound or a presentation write is not a new
            // vertical impulse. Feed back only small changes consistent with
            // the road slope. Do not ram a grounded car into a lower target.
            const float slope = std::clamp(velocity.z, -8.f, 8.f);
            const float measured = timed ? (actual.z - last.z) / dt : slope;
            const float ride = std::clamp(measured, slope - .35f, slope + .35f);
            out.velocity.z = std::abs(dz) <= zDeadband ? ride :
                slope + std::clamp(dz * zGain, -.5f, 4.f);
        }
        // Steering from the turn: forward is (-sin h, cos h) in the native frame.
        const float forward = -std::sin(target.radians) * velocity.x + std::cos(target.radians) * velocity.y;
        float want = steer;
        if (std::abs(forward) >= 1.5f) want = std::clamp(std::atan(wheelbase * yawRate / forward) / steerLockRad, -1.f, 1.f);
        else if (speed < .3f) want = steer;  // parked or creeping: the wheels stay where they were
        const float k = timed ? 1.f - std::exp(-dt / steerTimeS) : 1.f;
        steer += (want - steer) * k;
        out.steer = steer;
        last = out.snap ? target : actual;
        lastUs = nowUs;
        have = true;
        return out;
    }
};

}  // namespace sixm::larp
