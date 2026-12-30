#pragma once
// SixM Online minigolf: the game-free parts of a putt (golf_host.inl uses them; tests/golf_tests.cpp checks them).
//   * the power meter: a triangle wave while the putt key is held;
//   * the stroke's launch speed from the power;
//   * the cup check for a ball the game's physics rolls;
//   * the fallback putt: when the game gives no rolling ball (no dynamic object, or one that does not move), the ball
//     rolls straight along the aim with constant rolling deceleration and drops when it passes the cup slowly enough.
//     The server checks this path like any other (it starts at the ball, stays on the hole, ends where it says).
#include "golf_records.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace sixm::larp::golf {

struct Tuning {
    float meterPeriodMs = 1600;  ///< empty -> full -> empty
    float maxSpeed = 9.0f;       ///< m/s at full power (physics ball)
    float simMaxSpeed = 7.0f;    ///< m/s at full power (fallback putt)
    float simDecel = 1.5f;       ///< m/s^2 rolling deceleration (fallback putt: 16 m at full power)
    float cupRadius = 0.11f;     ///< m: the ball is over the cup
    float cupDrop = 0.02f;       ///< m: and at most this high above the cup's surveyed height
    float dropSpeed = 2.0f;      ///< m/s: faster than this it lips out (fallback putt)
    float sampleMs = 100;        ///< path samples
    float maxRollMs = 12000;
};

/// Power 0..1 after the key has been held `heldMs`.
inline float meter(double heldMs, const Tuning &t = {}) {
    const double phase = std::fmod(std::max(0.0, heldMs), double(t.meterPeriodMs)) / t.meterPeriodMs;
    return float(phase < 0.5 ? phase * 2 : 2 - phase * 2);
}

inline float flat(GolfPoint a, GolfPoint b) { return std::hypot(a.x - b.x, a.y - b.y); }

/// A rolling ball at `at` is in the cup.
inline bool inCup(GolfPoint at, GolfPoint cup, const Tuning &t = {}) {
    return flat(at, cup) <= t.cupRadius && at.z <= cup.z + t.cupDrop;
}

/// The fallback putt from `ball` along unit direction (dx, dy) at `power`. Samples every sampleMs; the last point is the
/// rest (the cup's position when holed). `durationMs` gets the roll time.
inline std::vector<GolfPoint> simulate(GolfPoint ball, float dx, float dy, float power, GolfPoint cup, bool &holed,
                                       std::uint32_t &durationMs, const Tuning &t = {}) {
    holed = false;
    const float len = std::hypot(dx, dy);
    if (len > 0) { dx /= len; dy /= len; }
    float speed = std::clamp(power, 0.f, 1.f) * t.simMaxSpeed;
    const float total = flat(ball, cup);
    std::vector<GolfPoint> out{ball};
    GolfPoint at = ball;
    const float step = t.sampleMs / 1000.f;
    float elapsed = 0;
    while (speed > 0 && elapsed * 1000 < t.maxRollMs) {
        const float next = std::max(0.f, speed - t.simDecel * step);
        const float move = (speed + next) / 2 * step;
        // Does this step pass over the cup (closest approach within the cup radius) slowly enough to drop?
        const float rx = cup.x - at.x, ry = cup.y - at.y;
        const float along = std::clamp(rx * dx + ry * dy, 0.f, move);
        const float cx = at.x + dx * along, cy = at.y + dy * along;
        if (std::hypot(cup.x - cx, cup.y - cy) <= t.cupRadius && speed <= t.dropSpeed) {
            holed = true;
            elapsed += move > 0 ? step * along / move : 0;
            out.push_back(cup);
            break;
        }
        at.x += dx * move;
        at.y += dy * move;
        // Height: along the slope from the ball to the cup, by how far the ball has come towards it.
        const float done = total > 0 ? std::clamp(1 - flat(at, cup) / total, 0.f, 1.f) : 1.f;
        at.z = ball.z + (cup.z - ball.z) * done;
        speed = next;
        elapsed += step;
        out.push_back(at);
    }
    durationMs = std::uint32_t(elapsed * 1000);
    if (out.size() == 1) out.push_back(ball);  // a putt with no power still reports two points
    return out;
}

}  // namespace sixm::larp::golf
