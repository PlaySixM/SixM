#pragma once
#include <chrono>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
namespace sixm {
using Id = std::uint64_t;
using Bytes = std::basic_string<unsigned char>;
using Clock = std::chrono::steady_clock;
inline Id millis() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch())
        .count();
}
struct ProtocolError : std::runtime_error {
    using std::runtime_error::runtime_error;
};
struct Pose {
    float x{}, y{}, heading{}, z{};
};
inline Pose interpolatePose(Pose p, Pose q, float fraction) {
    return {std::lerp(p.x, q.x, fraction), std::lerp(p.y, q.y, fraction),
            std::remainder(p.heading + fraction * std::remainder(q.heading - p.heading, 360.f), 360.f),
            std::lerp(p.z, q.z, fraction)};
}
/// World units per second (the derivative of a presented track).
struct Velocity {
    float x{}, y{}, z{};
};
struct Motion {
    float dx{}, dy{}, heading{}, dz{};
};
/// `limit`: the longest movement intent accepted, in units of 10 m/s (1 unless fastMotionCapability was negotiated).
inline bool valid(Motion m, float limit = 1.f) {
    return std::isfinite(m.dx) && std::isfinite(m.dy) && std::isfinite(m.heading) &&
           std::isfinite(m.dz) && std::hypot(m.dx, m.dy, m.dz) <= limit * 1.000001f && std::abs(m.heading) <= 180;
}
inline unsigned number(const char *arg, unsigned lo, unsigned hi) {
    std::string s(arg);
    if (s.empty() || s.find_first_not_of("0123456789") != s.npos)
        throw std::runtime_error("invalid numeric argument");
    auto n = std::stoul(s);
    if (n < lo || n > hi)
        throw std::runtime_error("numeric argument outside limits");
    return n;
}
} // namespace sixm
