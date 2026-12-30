#pragma once
#include "shared/vehicle.hpp"
#include <deque>

namespace sixm {
// The measured displacement spans a chord. For powered flight, turn its
// midpoint velocity into the tangent at the end of the reading window.
inline void measureDriverMotion(VehicleSample &sample, const VehicleSample &base, Id elapsedMs) {
    if (!elapsedMs) return;
    const float perSecond = 1000.f / float(elapsedMs);
    auto &v = sample.motion;
    v.vx = (sample.pose.x - base.pose.x) * perSecond;
    v.vy = (sample.pose.y - base.pose.y) * perSecond;
    v.vz = (sample.pose.z - base.pose.z) * perSecond;
    const float turn = angleDelta(base.pose.heading, sample.pose.heading);
    v.yawRate = std::clamp(turn * perSecond, -720.f, 720.f);
    if (sample.flying && base.flying && elapsedMs <= 300 && std::abs(v.yawRate) <= 100.f && std::abs(turn) > .01f) {
        constexpr float rad = std::numbers::pi_v<float> / 180.f;
        const float h = (base.pose.heading + .5f * turn) * rad;
        const float speed = std::hypot(v.vx, v.vy);
        if (speed > 1.f && v.vx * std::sin(h) + v.vy * std::cos(h) > .9f * speed) {
            const float a = .5f * turn * rad;
            const float k = a / std::tan(a);
            const float x = v.vx;
            v.vx = k * x + a * v.vy;
            v.vy = k * v.vy - a * x;
        }
    }
    // Keep the pose after relocation, discard the fictitious velocity.
    if (!(std::hypot(v.vx, v.vy, v.vz) <= 1000.f))
        v.vx = v.vy = v.vz = v.yawRate = 0;
}
// Use the original feedback clock to expire old samples and order readings.
// For a flight pair with two recent capture timestamps, measure the velocity
// over that precise interval instead. Never mix the two clocks in a delta.
class DriverMotionWindow {
    struct Reading {
        Id stamp{}, fine{};
        VehicleSample sample{};
    };
    std::deque<Reading> recent;
  public:
    void clear() { recent.clear(); }
    void add(VehicleSample &sample, Id stamp, Id precise) {
        if (!recent.empty() && stamp <= recent.back().stamp) return;
        if (!sample.flying || precise < stamp || precise - stamp > 32) precise = 0;
        while (!recent.empty() && stamp - recent.front().stamp > 300) recent.pop_front();
        if (!recent.empty()) {
            const Reading *base = &recent.back();
            for (auto it = recent.rbegin(); it != recent.rend(); ++it) {
                if (stamp - it->stamp >= 90) { base = &*it; break; }
            }
            const Id elapsed = stamp - base->stamp;
            const Id fine = base->fine && precise > base->fine ? precise - base->fine : 0;
            const bool paired = fine && fine + 16 >= elapsed && fine <= elapsed + 16;
            measureDriverMotion(sample, base->sample, paired ? fine : elapsed);
        }
        recent.push_back({stamp, precise, sample});
    }
};
} // namespace sixm
