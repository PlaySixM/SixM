#pragma once
// 0.2.43 smooth replicas (2026-12-18).
// Pure logic, no Windows or game headers: tests/replica_smoothing.cpp.
//
// Server NPCs and cars reach a viewer as samples the owner's game took 10 times a second, relayed on the server's 20 Hz
// tick and stamped by the viewing client with the time they ARRIVED (poseUs). The game leads each sample at its
// velocity to the frame's time. Arrivals are 50, 100 or 150 ms apart for the same 100 ms of the owner's motion, so the
// led target jumped by velocity x 50 ms at every sample (0.5 m for a car at 10 m/s) and, past the 150 ms lead cap,
// stood still and then jumped. The followers turned each jump into a surge of velocity (cars) or a nudge and a re-aimed
// walk (people): the cars moved in blocks, the people glided. Car headings were not led at all (traffic has no yaw
// rate): each sample turned the car in one step.
//
// Now, per replica:
//   * TargetSmoother: the led target carried on at its velocity (and yaw rate) every frame, with the difference to each
//     new led target taken out over tauS instead of at once (a first-order blend with velocity feed-forward: a target
//     moving steadily is followed with no lag at all). A difference larger than a teleport (snapM) is taken at once,
//     and the smoothed target never trails the led one by more than lagBaseM + lagLeadS x speed;
//   * SampleYawRate: a car's turn rate from its successive samples (the time between them from the distance it covered
//     at its speed, not from the arrival times), so the heading is led and turns continuously;
//   * pedFollowBefore: the order NPC replicas are followed in under the per-frame budget: any not followed for
//     pedOverdueUs first (longest first), then nearest first. Nearest-first alone starved the furthest ones within
//     150 m on every frame the budget ran out (19-29 replicas at 12-25 fps): their walking task timed out and they were
//     snapped every few seconds.
#include "native_pose.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace sixm::larp {

inline float wrapSmoothRadians(float a) { return std::remainder(a, 2.f * std::numbers::pi_v<float>); }

/// How far ahead a server NPC's or car's sample is led (players keep 150 ms): samples come every 100 ms and arrive up
/// to 150-200 ms apart, so a 150 ms cap froze the target before each late one. A client that stopped still stops it.
inline constexpr std::uint64_t replicaMaxLeadUs = 250000;

// Stop feeding a travel task once the pose has long since stopped advancing. The position stays at the
// capped lead (not the old sample), and a single 150-250 ms delay does not interrupt the gait.
inline Vec3f replicaVelocity(Vec3f v, std::uint64_t poseUs, std::uint64_t nowUs) {
    if (!poseUs || (nowUs > poseUs && nowUs - poseUs > 2 * replicaMaxLeadUs)) return {};
    return v;
}

// Traffic extrapolation must stop both the target and its feed-forward together.
// Cruise, then linearly brake over 200 ms. The integrated displacement is exactly
// trafficMaxLeadUs, even if a slow frame skips the entire ramp.
// The cruise was 150 ms (250 in all). One lost packet holds a TCP link for a round trip
// plus about 200 ms: every such stall braked each car nearly to a stop and the next
// sample pulled it forward again (tests/world_chain.cpp, 1 % loss: a car at 145 km/h
// drawn 2.5 m off at the 95th percentile, 0.55 m with this). A car is carried through
// one stall now. In an unbroken flow a sample is led 100 to 200 ms as before; a car
// whose owner really went silent rolls 200 ms further before it stops.
inline constexpr std::uint64_t trafficMaxLeadUs = 450000;
struct TrafficLead {
    std::uint64_t elapsedUs{};
    float weight{};
    Vec3f motion(Vec3f v) const { return {v.x * weight, v.y * weight, v.z * weight}; }
};
/// `capUs`: replicaMaxLeadUs (a player's car, and a server car that is turning), or trafficMaxLeadUs.
inline TrafficLead trafficLead(std::uint64_t poseUs, std::uint64_t nowUs, std::uint64_t capUs = replicaMaxLeadUs) {
    if (!poseUs) return {};
    const std::uint64_t ramp = 200000, start = capUs - ramp / 2;
    const auto age = nowUs > poseUs ? nowUs - poseUs : 0;
    if (age <= start) return {age, 1.f};
    if (age >= start + ramp) return {capUs, 0.f};
    const auto t = age - start;
    return {age - t * t / (2 * ramp), 1.f - float(t) / float(ramp)};
}

struct TargetSmoother {
    static constexpr float tauS = .15f;              ///< a jump of the led target is taken out with this time constant
    static constexpr float headingTauS = .12f;
    static constexpr float snapM = 6.f, snapLeadS = .5f;  ///< further off than this (+ s x speed): taken at once
    static constexpr float snapRad = 1.2f;           ///< a heading off by more than this: taken at once
    static constexpr float lagBaseM = 1.f, lagLeadS = .15f;  ///< never further behind the led target than this
    static constexpr float maxDtS = .25f;            ///< a longer gap (a hitch, a paused game): starts again at the target

    NativePose out{};
    std::uint64_t lastUs{};
    bool have{};
    unsigned snaps{};

    void reset() { *this = {}; }

    /// One frame: `raw` is the led target for `nowUs`, moving at `velocity` (units per second) and turning at `yawRate`
    /// (radians per second). Returns the target to follow this frame.
    NativePose step(NativePose raw, Vec3f velocity, float yawRate, std::uint64_t nowUs) {
        if (!raw.valid()) return raw;
        if (!std::isfinite(velocity.x) || !std::isfinite(velocity.y) || !std::isfinite(velocity.z)) velocity = {};
        if (!std::isfinite(yawRate)) yawRate = 0.f;
        if (have && nowUs == lastUs) return out;
        const float dt = have && nowUs > lastUs ? float(nowUs - lastUs) / 1e6f : -1.f;
        lastUs = nowUs;
        if (!have || dt < 0.f || dt > maxDtS) {
            have = true;
            out = raw;
            return out;
        }
        NativePose predicted = out;
        predicted.x += velocity.x * dt;
        predicted.y += velocity.y * dt;
        predicted.z += velocity.z * dt;
        predicted.radians = wrapSmoothRadians(predicted.radians + yawRate * dt);
        const float ex = raw.x - predicted.x, ey = raw.y - predicted.y, ez = raw.z - predicted.z;
        const float off = std::hypot(ex, ey, ez);
        const float speed = std::hypot(velocity.x, velocity.y, velocity.z);
        if (off > snapM + snapLeadS * speed) {
            ++snaps;
            out = raw;
            return out;
        }
        const float k = 1.f - std::exp(-dt / tauS);
        NativePose next = predicted;
        next.x += ex * k;
        next.y += ey * k;
        next.z += ez * k;
        // Never trail the led target by more than the lag limit (a car braking hard, a walker turning back).
        const float rx = raw.x - next.x, ry = raw.y - next.y, rz = raw.z - next.z;
        const float rest = std::hypot(rx, ry, rz), limit = lagBaseM + lagLeadS * speed;
        if (rest > limit) {
            const float pull = (rest - limit) / rest;
            next.x += rx * pull;
            next.y += ry * pull;
            next.z += rz * pull;
        }
        const float turn = wrapSmoothRadians(raw.radians - predicted.radians);
        next.radians = std::abs(turn) > snapRad ? raw.radians
                                                 : wrapSmoothRadians(predicted.radians + turn * (1.f - std::exp(-dt / headingTauS)));
        out = next;
        return out;
    }
};

/// How long a server car is carried past its last sample. Straight: through one stalled packet (trafficMaxLeadUs).
/// Turning: replicaMaxLeadUs, as before; carried further a copy leaves the bend on the tangent (1.7 m off the road at
/// 50 km/h against 0.7 m; tests/world_chain.cpp stall-events). Braking is not a reason: the samples' own velocity
/// already falls, and a copy let go early has further to catch up (5.4 m against 0.8 m in the same test).
inline constexpr float steadyTurnRad = .12f;  ///< rad/s: under it a car is taken to drive straight
inline std::uint64_t trafficLeadCapUs(float yawRate) {
    return !(std::abs(yawRate) < steadyTurnRad) ? replicaMaxLeadUs : trafficMaxLeadUs;
}
/// A copy the game's physics holds back (a wall, another car) may be placed on towards its target (ReplicaTravel) only
/// while that target is fresh news: led past replicaMaxLeadUs it is a guess, and a guess is never placed through
/// whatever stopped the body.
inline bool replicaTravelFresh(std::uint64_t poseUs, std::uint64_t nowUs) {
    return poseUs && nowUs >= poseUs && nowUs - poseUs <= replicaMaxLeadUs;
}

/// A car's turn rate (radians per second, the native heading's sense) from the samples it arrives with. The time a
/// sample covers is the distance moved over the speed while it moves (arrival times are 50 ms jittery); a stopped or
/// creeping car, a gap or a jump turns at 0.
struct SampleYawRate {
    static constexpr float minSpeed = 1.5f;      ///< m/s: under it, no turn is read (heading noise of a stopped car)
    static constexpr float maxRate = 1.5f;       ///< rad/s: a car at full lock turns well under this
    static constexpr float smoothing = .5f;      ///< share of each new reading taken
    static constexpr float minDtS = .03f, maxDtS = .6f;

    std::uint64_t lastPoseUs{};
    NativePose last{};
    float rate{};
    bool have{};

    void reset() { *this = {}; }

    /// The sample presented at `poseUs` is `pose`, moving at `speed` (m/s). Returns the turn rate to lead with.
    /// A new sample is a new pose: the client rewrites the same sample every pass with a poseUs that moves by up to a
    /// millisecond (two clocks), so the time alone does not tell.
    float observe(NativePose pose, std::uint64_t poseUs, float speed) {
        if (!poseUs || !pose.valid() || !std::isfinite(speed) || speed < minSpeed) {
            rate = 0.f;
            if (poseUs && pose.valid()) lastPoseUs = poseUs, last = pose, have = true;
            return rate;
        }
        if (have && pose.x == last.x && pose.y == last.y && pose.z == last.z && pose.radians == last.radians) return rate;
        if (have && poseUs > lastPoseUs) {
            const float moved = std::hypot(pose.x - last.x, pose.y - last.y);
            float dt = float(poseUs - lastPoseUs) / 1e6f;
            if (moved > 0.f) dt = moved / speed;
            if (dt < minDtS || dt > maxDtS) {
                rate = 0.f;
            } else {
                const float raw = std::clamp(wrapSmoothRadians(pose.radians - last.radians) / dt, -maxRate, maxRate);
                rate += (raw - rate) * smoothing;
            }
        } else if (have) {
            rate = 0.f;  // older than the last one: a new run
        }
        lastPoseUs = poseUs;
        last = pose;
        have = true;
        return rate;
    }
};

/// The order of NPC replicas under the per-frame follow budget (`a` before `b`): one not followed for pedOverdueUs goes
/// first (the longest wait first), then the nearest.
inline constexpr std::uint64_t pedOverdueUs = 100000;
inline bool pedFollowBefore(float distanceA, std::uint64_t sinceA, float distanceB, std::uint64_t sinceB) {
    const bool overA = sinceA >= pedOverdueUs, overB = sinceB >= pedOverdueUs;
    if (overA != overB) return overA;
    if (overA && sinceA != sinceB) return sinceA > sinceB;
    return distanceA < distanceB;
}

}  // namespace sixm::larp
