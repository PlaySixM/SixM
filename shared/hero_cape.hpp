#pragma once
// A hero's cape as cloth (SixM Heroes, a prototype: nothing in the game draws it yet; docs/developers/HERO_LOOKS.md).
// Every client works its own out of the body it already draws, so nothing about it is sent. Position based: a grid of
// points held at the shoulders, kept at their distances, pushed out of capsules (back, arms, legs), blown by the air the
// body flies through. No game types and no allocation; tested headless (tests/hero_cape.cpp).
//
// Space: metres, axes of the world, origin at the body (it moves with it). So 80 m/s never shows up as a position: the
// speed comes in as wind and a change of speed as inertia. z is up. Time runs in steps of 1/120 s whatever the frame
// rate, at most `mostSteps` a frame; after a longer gap or a jump of the body the cape is laid out again.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace sixm::hero::cape {

struct V3 {
    float x{}, y{}, z{};
    friend V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
    friend V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
    friend V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
};
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float length(V3 a) { return std::sqrt(dot(a, a)); }

struct Capsule { V3 a, b; float r{}; };

/// What the cape needs of the body in one frame.
struct Body {
    static constexpr std::size_t mostCapsules = 10;
    V3 left, right;        ///< where it is held: on the shoulders
    V3 back;               ///< unit, out of the back
    V3 down;               ///< unit, from the neck to the pelvis
    V3 velocity;           ///< m/s, of the body
    std::array<Capsule, mostCapsules> capsules{};
    std::size_t count{};
};

class Cape {
public:
    static constexpr std::size_t across = 11, along = 15, points = across * along;
    static constexpr float length_ = 1.15f, topWidth = 0.40f, hemWidth = 0.95f;
    static constexpr float step = 1.f / 120.f, gapReset = 0.5f, jumpReset = 1.2f, clothGap = 0.02f;
    static constexpr int mostSteps = 8, passes = 6;

    const V3 &at(std::size_t row, std::size_t col) const { return p_[row * across + col]; }
    const std::array<V3, points> &all() const { return p_; }
    bool ready() const { return ready_; }
    /// The rest length between two points of the pattern.
    static float rest(std::size_t r0, std::size_t c0, std::size_t r1, std::size_t c1) { return length(flat(r0, c0) - flat(r1, c1)); }

    void reset(const Body &b) {
        body_ = b;
        const V3 side = unit(b.right - b.left);
        for (std::size_t r = 0; r < along; ++r)
            for (std::size_t c = 0; c < across; ++c) {
                const V3 f = flat(r, c);
                p_[r * across + c] = r ? (b.left + b.right) * 0.5f + side * f.x + b.down * f.z + b.back * (0.09f + 0.10f * f.z) : held(b, c);
            }
        was_ = p_;
        left_ = 0;
        time_ = 0;
        ready_ = true;
    }

    /// `dt` seconds later the body is `now`.
    void update(const Body &now, float dt) {
        if (!(dt >= 0)) return;
        if (!ready_ || dt > gapReset || length(now.left - body_.left) > jumpReset || length(now.right - body_.right) > jumpReset) return reset(now);
        left_ = std::min(left_ + dt, step * mostSteps);
        const int n = int(left_ / step + 1e-3f);
        if (!n) { pending(now); return; }
        // Inertia: what the body gains the cape lags behind by. A hit or a stop from boost is capped, not a slingshot.
        V3 gain = (now.velocity - body_.velocity) * (1.f / (step * float(n)));
        if (const float g = length(gain); g > 45.f) gain = gain * (45.f / g);
        const Body from = body_;
        for (int i = 1; i <= n; ++i) one(mix(from, now, float(i) / float(n)), gain);
        left_ = std::max(0.f, left_ - step * float(n));
        body_ = now;
    }

private:
    std::array<V3, points> p_{}, was_{};
    Body body_{};
    float left_{}, time_{};
    bool ready_{};

    static V3 unit(V3 v) { const float l = length(v); return l > 1e-6f ? v * (1.f / l) : V3{0, 0, 0}; }
    /// The pattern laid flat: x across, z down.
    static V3 flat(std::size_t r, std::size_t c) {
        const float t = float(r) / float(along - 1), u = float(c) / float(across - 1) - 0.5f;
        return {u * (topWidth + (hemWidth - topWidth) * std::sqrt(t)), 0, t * length_};
    }
    /// The held edge: from shoulder to shoulder, bowed round the back of the neck.
    static V3 held(const Body &b, std::size_t c) {
        const float u = float(c) / float(across - 1);
        return b.left * (1.f - u) + b.right * u + b.back * (0.02f * std::sin(3.14159265f * u));
    }
    void pending(const Body &now) { const V3 v = body_.velocity; body_ = now; body_.velocity = v; }
    static Body mix(const Body &a, const Body &b, float t) {
        const auto m = [t](V3 p, V3 q) { return p * (1.f - t) + q * t; };
        Body o = b;
        o.left = m(a.left, b.left); o.right = m(a.right, b.right); o.back = unit(m(a.back, b.back)); o.down = unit(m(a.down, b.down));
        o.velocity = m(a.velocity, b.velocity);
        if (a.count == b.count)
            for (std::size_t i = 0; i < b.count; ++i) o.capsules[i] = {m(a.capsules[i].a, b.capsules[i].a), m(a.capsules[i].b, b.capsules[i].b), b.capsules[i].r};
        return o;
    }
    /// What keeps the cloth together: threads across and down, the two diagonals, and a soft hold against bending.
    struct Links {
        struct Link { std::uint16_t i, j; float rest, stiff; };
        std::array<Link, points * 6> all{};
        std::size_t count{};
        Links() {
            for (std::size_t r = 0; r < along; ++r)
                for (std::size_t c = 0; c < across; ++c) {
                    add(r, c, r, c + 1, 1.f);
                    add(r, c, r + 1, c, 1.f);
                    add(r, c, r + 1, c + 1, 0.6f);
                    if (c + 1 < across) add(r, c + 1, r + 1, c, 0.6f);
                    add(r, c, r + 2, c, 0.10f);
                    add(r, c, r, c + 2, 0.04f);
                }
        }
        void add(std::size_t r0, std::size_t c0, std::size_t r1, std::size_t c1, float stiff) {
            if (r1 < along && c1 < across && r1 > 0) all[count++] = {std::uint16_t(r0 * across + c0), std::uint16_t(r1 * across + c1), rest(r0, c0, r1, c1), stiff};
        }
    };
    void hold(std::size_t i, std::size_t j, float d, float stiff) {
        const V3 v = p_[j] - p_[i];
        const float l = length(v);
        if (l < 1e-6f) return;
        const bool a = i >= across, b = j >= across;  // the held edge does not give
        if (!a && !b) return;
        const V3 push = v * ((l - d) / l * stiff * (a && b ? 0.5f : 1.f));
        if (a) p_[i] = p_[i] + push;
        if (b) p_[j] = p_[j] - push;
    }
    static void out(V3 &p, const Capsule &c, V3 back) {
        const V3 ab = c.b - c.a;
        const float l2 = dot(ab, ab), t = l2 > 1e-9f ? std::clamp(dot(p - c.a, ab) / l2, 0.f, 1.f) : 0.f;
        const V3 on = c.a + ab * t, d = p - on;
        const float l = length(d), r = c.r + clothGap;
        if (l >= r) return;
        p = on + (l > 1e-5f ? d * (1.f / l) : back) * r;
    }
    void one(const Body &b, V3 gain) {
        time_ += step;
        // The air: against the flight, levelling off at 15 m/s (real wind at 80 m/s would only make a board of it), and a
        // light breeze when standing. The flutter runs down the cloth and grows with the wind.
        const float speed = length(b.velocity);
        const V3 wind = unit(b.velocity) * (-15.f * std::tanh(speed / 22.f)) + V3{0.5f, 0.35f, 0} * (1.f + 0.6f * std::sin(time_ * 0.9f));
        const float blow = length(wind);
        std::array<V3, points> push{};
        for (std::size_t r = 0; r + 1 < along; ++r)
            for (std::size_t c = 0; c + 1 < across; ++c) {
                const std::size_t i = r * across + c, q[4] = {i, i + 1, i + across, i + across + 1};
                const V3 n = unit(cross(p_[q[3]] - p_[q[0]], p_[q[2]] - p_[q[1]]));
                const V3 v = ((p_[q[0]] - was_[q[0]]) + (p_[q[3]] - was_[q[3]])) * (0.5f / step);
                const float down = float(r) / float(along - 1), wide = float(c) / float(across - 1);
                const float ripple = blow * down * (0.20f * std::sin(time_ * (7.f + blow * 1.1f) - down * 7.f + wide * 2.1f) +
                                                    0.10f * std::sin(time_ * (13.f + blow * 1.7f) - down * 11.f - wide * 4.3f));
                const V3 f = n * (dot(wind - v, n) * 3.4f + ripple * 3.4f) + (wind - v) * 0.35f;  // across the cloth, and a little along it
                for (const std::size_t k : q) push[k] = push[k] + f * 0.25f;
            }
        for (std::size_t i = across; i < points; ++i) {
            const V3 v = (p_[i] - was_[i]) * 0.985f;
            was_[i] = p_[i];
            V3 to = v + (V3{0, 0, -9.81f} + push[i] * 2.f - gain * 0.55f) * (step * step);
            if (const float l = length(to); l > 0.20f) to = to * (0.20f / l);  // 24 m/s against the body at most
            p_[i] = p_[i] + to;
        }
        for (std::size_t c = 0; c < across; ++c) was_[c] = p_[c] = held(b, c);
        static const Links links;
        for (int pass = 0; pass < passes; ++pass) {
            for (std::size_t k = 0; k < links.count; ++k) hold(links.all[k].i, links.all[k].j, links.all[k].rest, links.all[k].stiff);
            if (pass % 2 == 0) continue;
            for (std::size_t i = across; i < points; ++i)
                for (std::size_t k = 0; k < b.count; ++k) out(p_[i], b.capsules[k], b.back);
        }
        for (std::size_t i = across; i < points; ++i)  // never longer than the cloth, whatever happened
            if (const V3 d = p_[i] - p_[i % across]; length(d) > length_ * 1.25f) p_[i] = p_[i % across] + d * (length_ * 1.25f / length(d));
    }
};

}  // namespace sixm::hero::cape
