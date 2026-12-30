#pragma once
// C013: networked vehicle transform shared by the codec, the server's vehicle world and the
// client's vehicle replicas. Units: metres, degrees, metres per second, degrees per second;
// the same server frame as Pose (heading clockwise from +Y).
#include "shared/types.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace sixm {

/// Orientation and velocity beside a Pose. pitch: nose up positive; roll: right side down
/// positive; yawRate: heading change per second.
struct VehicleMotion {
    float pitch{}, roll{}, vx{}, vy{}, vz{}, yawRate{};
    bool operator==(const VehicleMotion &) const = default;
};

/// What a driver proposes, and what viewers are sent: where the vehicle is and how it moves.
struct VehicleSample {
    Pose pose{};
    VehicleMotion motion{};
    bool flying{};  ///< Pilot's active hover, distinct from a grant to take off.
    bool boosting{};  ///< Visual thrust only, never grants flight or changes physics.
    std::uint8_t throttle{};  ///< Local pilot sound only (0..255), never serialized.
    bool hasHover{};          ///< A Skyhook that hovers: `hover` is its state byte (hover::State). Only while flying.
    std::uint8_t hover{};
};

inline bool valid(const VehicleMotion &m) {
    return std::isfinite(m.pitch) && std::isfinite(m.roll) && std::isfinite(m.vx) && std::isfinite(m.vy) &&
           std::isfinite(m.vz) && std::isfinite(m.yawRate) && std::abs(m.pitch) <= 180 && std::abs(m.roll) <= 180 &&
           std::abs(m.yawRate) <= 720 && std::hypot(m.vx, m.vy, m.vz) <= 1000;
}

inline bool valid(const VehicleSample &s) {
    return std::isfinite(s.pose.x) && std::isfinite(s.pose.y) && std::isfinite(s.pose.z) && std::isfinite(s.pose.heading) &&
           std::abs(s.pose.x) < 1e7f && std::abs(s.pose.y) < 1e7f && std::abs(s.pose.z) < 1e7f && std::abs(s.pose.heading) <= 360 &&
           valid(s.motion);
}

/// Shortest signed difference b - a of two angles in degrees, in [-180, 180].
inline float angleDelta(float a, float b) { return std::remainder(b - a, 360.f); }

/// The sample `seconds` after `s`, moving with its velocity and yaw rate (dead reckoning).
inline VehicleSample extrapolate(const VehicleSample &s, float seconds) {
    VehicleSample out = s;
    out.pose.x += s.motion.vx * seconds;
    out.pose.y += s.motion.vy * seconds;
    // A powered bike steers thrust with its heading. Integrate the same
    // clockwise turn through a missing pose, including the exit velocity.
    // Keep the linear fallback for impacts, spins and sideways slides.
    const float yaw = s.motion.yawRate;
    if (s.flying && seconds > 0 && seconds <= .5f && std::abs(yaw) >= 1.f && std::abs(yaw) <= 100.f) {
        constexpr float rad = std::numbers::pi_v<float> / 180.f;
        const float h = s.pose.heading * rad, vx = s.motion.vx, vy = s.motion.vy;
        const float speed = std::hypot(vx, vy);
        if (speed > 1.f && vx * std::sin(h) + vy * std::cos(h) > .9f * speed) {
            const float w = yaw * rad, angle = w * seconds;
            const float sn = std::sin(angle), cs = std::cos(angle);
            const float half = std::sin(.5f * angle);
            const float along = sn / w, across = 2.f * half * half / w;
            out.pose.x = s.pose.x + along * vx + across * vy;
            out.pose.y = s.pose.y + along * vy - across * vx;
            out.motion.vx = cs * vx + sn * vy;
            out.motion.vy = cs * vy - sn * vx;
        }
    }
    out.pose.z += s.motion.vz * seconds;
    out.pose.heading = std::remainder(s.pose.heading + s.motion.yawRate * seconds, 360.f);
    return out;
}

/// Orientation as a unit quaternion (w, x, y, z) in the server frame: X east, Y north, Z up.
/// heading turns clockwise about Z, then pitch raises the nose about the vehicle's X axis,
/// then roll lowers the right side about its forward (Y) axis: R = Rz(-heading) Rx(pitch) Ry(roll).
struct Orientation {
    double w{1}, x{}, y{}, z{};
};

inline Orientation multiply(const Orientation &a, const Orientation &b) {
    return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}

inline Orientation orientation(float heading, float pitch, float roll) {
    constexpr double rad = 3.14159265358979323846 / 360;  // half angles
    const double h = -heading * rad, p = pitch * rad, r = roll * rad;
    const Orientation qz{std::cos(h), 0, 0, std::sin(h)}, qx{std::cos(p), std::sin(p), 0, 0}, qy{std::cos(r), 0, std::sin(r), 0};
    return multiply(multiply(qz, qx), qy);
}

/// heading, pitch and roll (degrees) of an orientation. At straight up or down the heading is
/// taken from the up vector, so the result stays continuous through a loop.
inline void angles(const Orientation &q, float &heading, float &pitch, float &roll) {
    constexpr double deg = 180 / 3.14159265358979323846;
    const double w = q.w, x = q.x, y = q.y, z = q.z;
    // Columns of the rotation matrix: right = R(1,0,0), forward = R(0,1,0), up = R(0,0,1).
    const double fx = 2 * (x * y - w * z), fy = 1 - 2 * (x * x + z * z), fz = 2 * (y * z + w * x);
    const double rz = 2 * (x * z - w * y), uz = 1 - 2 * (x * x + y * y);
    const double ux = 2 * (x * z + w * y), uy = 2 * (y * z - w * x);
    pitch = static_cast<float>(std::asin(std::clamp(fz, -1.0, 1.0)) * deg);
    if (std::hypot(fx, fy) > 1e-6) {
        heading = static_cast<float>(std::atan2(fx, fy) * deg);
        roll = static_cast<float>(std::atan2(-rz, uz) * deg);
    } else {  // nose straight up (or down): the up vector points along -heading (or +heading)
        heading = static_cast<float>(std::atan2(fz > 0 ? -ux : ux, fz > 0 ? -uy : uy) * deg);
        roll = 0;
    }
}

/// Shortest-path spherical interpolation of two orientations.
inline Orientation slerp(Orientation a, const Orientation &b, double f) {
    double dot = a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z;
    if (dot < 0) {
        a = {-a.w, -a.x, -a.y, -a.z};
        dot = -dot;
    }
    double s0 = 1 - f, s1 = f;
    if (dot < 0.9995) {
        const double theta = std::acos(std::clamp(dot, -1.0, 1.0)), sinTheta = std::sin(theta);
        s0 = std::sin((1 - f) * theta) / sinTheta;
        s1 = std::sin(f * theta) / sinTheta;
    }
    Orientation q{s0 * a.w + s1 * b.w, s0 * a.x + s1 * b.x, s0 * a.y + s1 * b.y, s0 * a.z + s1 * b.z};
    const double n = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
    return {q.w / n, q.x / n, q.y / n, q.z / n};
}

/// Between two samples `dt` seconds apart, at fraction f of the way: positions follow a cubic
/// Hermite curve through both velocities (smooth through turns and speed changes), velocities
/// blend linearly. Level vehicles (cars, boats) take the shortest arc of each angle; once either
/// sample pitches or rolls past 45 degrees (aircraft in a loop or a roll) the orientation turns
/// on the shortest 3D path instead, so a loop over the top does not spin the heading round.
inline VehicleSample interpolate(const VehicleSample &a, const VehicleSample &b, float dt, float f) {
    f = std::clamp(f, 0.f, 1.f);
    const float f2 = f * f, f3 = f2 * f;
    const float h00 = 2 * f3 - 3 * f2 + 1, h10 = f3 - 2 * f2 + f, h01 = -2 * f3 + 3 * f2, h11 = f3 - f2;
    auto curve = [&](float p0, float v0, float p1, float v1) { return h00 * p0 + h10 * dt * v0 + h01 * p1 + h11 * dt * v1; };
    VehicleSample out;
    out.flying = f < 1.f ? a.flying : b.flying;
    out.boosting = out.flying && (f < 1.f ? a.boosting : b.boosting);
    out.hasHover = out.flying && (f < 1.f ? a.hasHover : b.hasHover);
    out.hover = !out.hasHover ? 0 : f < 1.f ? a.hover : b.hover;
    out.pose.x = curve(a.pose.x, a.motion.vx, b.pose.x, b.motion.vx);
    out.pose.y = curve(a.pose.y, a.motion.vy, b.pose.y, b.motion.vy);
    out.pose.z = curve(a.pose.z, a.motion.vz, b.pose.z, b.motion.vz);
    auto arc = [&](float x, float y) { return std::remainder(x + f * angleDelta(x, y), 360.f); };
    const auto steep = [](const VehicleMotion &m) { return std::abs(m.pitch) > 45 || std::abs(m.roll) > 45; };
    if (steep(a.motion) || steep(b.motion)) {
        angles(slerp(orientation(a.pose.heading, a.motion.pitch, a.motion.roll), orientation(b.pose.heading, b.motion.pitch, b.motion.roll), f),
               out.pose.heading, out.motion.pitch, out.motion.roll);
    } else {
        out.pose.heading = arc(a.pose.heading, b.pose.heading);
        out.motion.pitch = arc(a.motion.pitch, b.motion.pitch);
        out.motion.roll = arc(a.motion.roll, b.motion.roll);
    }
    out.motion.vx = std::lerp(a.motion.vx, b.motion.vx, f);
    out.motion.vy = std::lerp(a.motion.vy, b.motion.vy, f);
    out.motion.vz = std::lerp(a.motion.vz, b.motion.vz, f);
    out.motion.yawRate = std::lerp(a.motion.yawRate, b.motion.yawRate, f);
    return out;
}

} // namespace sixm
