#pragma once
// The hexlord's powers as light: glowing hands, a branching bolt, the ward, the cage, the turning circle under the hero, the
// gate. The geometry only, for a pen that knows the camera (hex_host.inl; a counting one in tests/hex_view_tests.cpp), so what
// a frame may cost at most is known before the game runs. Every shape is our own and made of numbers here: no pictures.
// Metres, the game's frame: headings in radians, counter-clockwise from north.
//
// A pen has:  eye()  hides(V3)  px(V3, metres) in pixels of a screen 1080 high  colour(rgb)
//   line(a, b, rgba, pixels, most)     at most `most` rectangles
//   glow(at, metres, opacity, core)    one picture: a soft round spot
//   shell(at, radius, opacity)         one picture: a ball of thin light, brighter at its rim
//   spiral(at, heading, halfWide, halfHigh, turn 0..1, opacity)   one picture: the gate's
//   light(at, rgb, range, strength)    the game's own light
//   left()                             how many rectangles and pictures this frame still has
#include "../../shared/arena.hpp"
#include "../../shared/hex_power.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

namespace sixm::larp::hexdraw {
using V3 = arena::V3;

inline constexpr int framePieces = 1500;  ///< rectangles and pictures of one frame, everything together
inline constexpr int frameLights = 10;
inline constexpr std::size_t mostHeroes = 16;

inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float length(V3 a) { return std::sqrt(dot(a, a)); }
inline V3 unit(V3 a, V3 other = {0, 0, 1}) { const float l = length(a); return l > 1e-5f ? a * (1.f / l) : other; }
inline float clamp01(float v) { return std::clamp(v, 0.f, 1.f); }
inline float smooth(float v) { v = clamp01(v); return v * v * (3 - 2 * v); }
inline std::uint32_t mix(std::uint32_t a, std::uint32_t b, float t) {
    std::uint32_t out = 0;
    for (const int s : {16, 8, 0}) out |= std::uint32_t(std::lround(float(a >> s & 0xFF) * (1 - t) + float(b >> s & 0xFF) * t)) << s;
    return out;
}
inline std::uint32_t rgba(std::uint32_t rgb, float alpha) { return (rgb & 0xFFFFFF) << 8 | std::uint32_t(clamp01(alpha) * 255.f); }
inline std::uint32_t coreOf(std::uint32_t glow) { return mix(glow, 0xFFFFFF, .78f); }

/// The same numbers on every screen for the same seed.
struct Dice {
    std::uint32_t s;
    std::uint32_t next() { s += 0x9E3779B9u; std::uint32_t z = s; z = (z ^ (z >> 16)) * 0x85EBCA6Bu; z = (z ^ (z >> 13)) * 0xC2B2AE35u; return z ^ (z >> 16); }
    float unit() { return float(next() >> 8) / 16777216.f; }          ///< 0 to 1
    float both() { return unit() * 2.f - 1.f; }                       ///< -1 to 1
};

// ---- the bolt --------------------------------------------------------------------------------------------------------------
inline constexpr int boltParts = 16, branchParts = 4;
using BoltPath = std::array<V3, boltParts + 1>;
/// From `a` to `b`, broken at every half again and again: both ends stay where they are.
inline BoltPath boltPath(V3 a, V3 b, std::uint32_t seed) {
    BoltPath p{};
    Dice dice{seed};
    const V3 way = b - a, d = unit(way);
    const V3 u = unit(cross(d, std::abs(d.z) < .9f ? V3{0, 0, 1} : V3{1, 0, 0}), {1, 0, 0}), v = cross(d, u);
    p[0] = a, p[boltParts] = b;
    float off = std::clamp(length(way) * .08f, .06f, 1.8f);
    for (int step = boltParts; step > 1; step /= 2, off *= .56f)
        for (int i = step / 2; i < boltParts; i += step)
            p[i] = (p[i - step / 2] + p[i + step / 2]) * .5f + u * (dice.both() * off) + v * (dice.both() * off);
    return p;
}
struct Bolt {
    std::array<V3, hex::boltHits + 1> at{};  ///< the hand (or the sky), then each body
    int count{};                             ///< of `at`: one more than there are arcs
    std::uint32_t seed{}, glow{hex::defaultGlow};
    float ageMs{};                           ///< since it left the hand; below 0: not yet
    std::array<bool, hex::boltHits + 1> hidden{};  ///< something stands before it there
    bool landed{true};                       ///< it met something at its end
    static constexpr float arcMs = 55, lastsMs = 460, flickerMs = 45, flashMs = 260;
    bool over() const { return ageMs > lastsMs + arcMs * float(count); }
};
/// `detail`: 1 near .. 0 far.
template <class Pen> void draw(const Bolt &b, Pen &pen, float detail) {
    if (b.ageMs < 0 || b.over() || b.count < 2) return;
    pen.colour(b.glow);
    const std::uint32_t core = coreOf(b.glow), beat = std::uint32_t(b.ageMs / Bolt::flickerMs);
    for (int arc = 0; arc + 1 < b.count; ++arc) {
        const float age = b.ageMs - Bolt::arcMs * float(arc);
        if (age < 0 || age > Bolt::lastsMs) continue;
        const std::uint32_t seed = b.seed + std::uint32_t(arc) * 7919u;
        Dice now{seed ^ beat * 2654435761u};
        const float alpha = (1.f - smooth((age - 200.f) / (Bolt::lastsMs - 200.f))) * (.7f + .3f * now.unit());
        const V3 a = b.at[std::size_t(arc)], z = b.at[std::size_t(arc) + 1];
        const auto path = boltPath(a, z, now.next());
        const float thick = arc ? .7f : 1.f, grown = clamp01(age / Bolt::arcMs);
        const bool ha = b.hidden[std::size_t(arc)], hz = b.hidden[std::size_t(arc) + 1];
        const auto shown = [&](int i) { return !(i * 2 < boltParts ? ha : hz); };
        const auto size = [&](V3 p, float metres, float least, float most) { return std::clamp(pen.px(p, metres) * thick, least, most); };
        for (int i = 0; i < boltParts && float(i) < grown * boltParts; ++i) {
            const V3 p = path[std::size_t(i)], q = path[std::size_t(i) + 1], m = (p + q) * .5f;
            if (!shown(i) || pen.hides(m)) continue;
            if (detail > .3f) pen.line(p, q, rgba(b.glow, alpha * .34f), size(m, .16f, 3, 16), 5);
            pen.line(p, q, rgba(core, alpha), size(m, .035f, 1.2f, 5), 7);
            if (detail > .6f && i % 3 == 1) pen.glow(m, .55f * thick, alpha * .4f, false);
        }
        const int branches = detail > .6f ? (arc ? 2 : 4) : detail > .3f ? 2 : 0;
        for (int k = 0; k < branches; ++k) {
            const int from = 2 + int(now.next() % unsigned(boltParts - 4));
            if (!shown(from) || float(from) > grown * boltParts) continue;
            const V3 start = path[std::size_t(from)], d = unit(z - a);
            V3 side{now.both(), now.both(), now.both()};
            side = unit(side - d * dot(side, d), {1, 0, 0});
            const float reach = std::min(length(z - a) * (.12f + .16f * now.unit()), 5.f);
            V3 p = start;
            for (int i = 0; i < branchParts; ++i) {
                const V3 q = p + (d * .75f + side * .8f + V3{now.both(), now.both(), now.both()} * .55f) * (reach / branchParts);
                if (!pen.hides((p + q) * .5f)) pen.line(p, q, rgba(core, alpha * (.75f - .15f * float(i))), size(p, .02f, 1, 3), 3);
                p = q;
            }
        }
        if (arc == 0 && !ha && !pen.hides(a)) pen.glow(a, .5f, alpha, true);
        const float hit = age - Bolt::arcMs;
        if (hit >= 0 && hit < Bolt::flashMs && b.landed && !hz) {
            const float f = 1.f - hit / Bolt::flashMs;
            pen.glow(z, 1.1f + 1.4f * (1 - f), f * .85f, false);
            pen.glow(z, .7f * f + .15f, f, true);
        }
        if (hit >= 0 && b.landed) pen.light(z, b.glow, 9.f, 34.f * alpha);
    }
    if (b.ageMs < Bolt::lastsMs) pen.light(b.at[0], b.glow, 5.f, 12.f);
}

// ---- the hero: hands, and the circle on the ground ----------------------------------------------------------------------------
struct Hero {
    std::uint64_t who{};
    V3 at{};                     ///< the body's origin
    std::array<V3, 2> hands{};
    bool handsKnown{};
    float ground{};              ///< the floor's height under it
    float circle{};              ///< 0 to 1: how much of the circle shows
    float power{};               ///< 0 to 1: the hands gather
    std::uint32_t glow{hex::defaultGlow}, seed{};
    bool hidden{};
};
template <class Pen> void drawHands(const Hero &h, Pen &pen, float clock, float detail) {
    if (!h.handsKnown || h.hidden) return;
    pen.colour(h.glow);
    for (int i = 0; i < 2; ++i) {
        const V3 p = h.hands[std::size_t(i)];
        if (pen.hides(p)) continue;
        const float beat = .85f + .15f * std::sin(clock * 9.f + float(i) * 2.f + float(h.seed % 7));
        pen.glow(p, (.34f + .5f * h.power) * beat, .42f + .4f * h.power, false);
        if (detail > .3f) pen.glow(p, (.13f + .2f * h.power) * beat, .5f + .45f * h.power, true);
        if (h.power > .15f && detail > .6f) {  // short sparks out of the fist
            Dice dice{h.seed + std::uint32_t(clock * 22.f) * 31u + std::uint32_t(i)};
            for (int k = 0; k < 3; ++k) {
                const V3 d = unit({dice.both(), dice.both(), dice.both()});
                pen.line(p + d * .06f, p + d * (.14f + .2f * dice.unit() * h.power), rgba(coreOf(h.glow), h.power * .9f), 1.6f, 4);
            }
        }
    }
    if (detail > .3f) pen.light(h.hands[0] * .5f + h.hands[1] * .5f, h.glow, 2.6f + 3.f * h.power, 2.f + 9.f * h.power);
}
/// Two rings, twelve marks of our own between them and a seven-pointed star turning the other way.
inline constexpr float circleM = 1.55f;
template <class Pen> void drawCircle(const Hero &h, Pen &pen, float clock, float detail) {
    if (h.circle <= .02f || h.hidden || detail <= .3f) return;
    const float alpha = smooth(h.circle), r = circleM * (.55f + .45f * alpha), turn = clock * .55f + float(h.seed % 97);
    const V3 mid{h.at.x, h.at.y, h.ground + .03f};
    const auto on = [&](float a, float radius) { return V3{mid.x - std::sin(a) * radius, mid.y + std::cos(a) * radius, mid.z}; };
    const auto stroke = [&](V3 a, V3 b, float light, float px, int most) {
        if (!pen.hides((a + b) * .5f)) pen.line(a, b, rgba(h.glow, alpha * light), px, most);
    };
    constexpr float full = 2 * std::numbers::pi_v<float>;
    const int parts = detail > .6f ? 32 : 20;
    for (int i = 0; i < parts; ++i) {
        const float a = full * float(i) / float(parts), b = full * float(i + 1) / float(parts);
        stroke(on(a, r), on(b, r), .85f, 2.4f, 5);
        if (detail > .6f) stroke(on(a, r * .78f), on(b, r * .78f), .6f, 1.4f, 4);
    }
    if (detail > .6f) {
        constexpr int marks = 12;
        for (int i = 0; i < marks; ++i) {  // each mark: a stem and two arms, by its number
            const float a = turn * .5f + full * float(i) / marks, w = .1f;
            Dice dice{std::uint32_t(i) * 977u + 5u};
            const float low = r * .82f, high = r * .95f, bend = low + (high - low) * (.25f + .5f * dice.unit());
            stroke(on(a, low), on(a, high), .9f, 1.6f, 3);
            stroke(on(a, bend), on(a + w * (dice.next() & 1 ? 1.f : -1.f), dice.next() & 1 ? high : low), .9f, 1.6f, 3);
            if (dice.next() & 1) stroke(on(a - w, high), on(a + w * .4f, high), .9f, 1.6f, 3);
        }
    }
    constexpr int points = 7;
    for (int i = 0; i < points; ++i) stroke(on(-turn + full * float(i) / points, r * .76f), on(-turn + full * float(i + 3) / points, r * .76f), .6f, 1.5f, detail > .6f ? 9 : 5);
    pen.light({mid.x, mid.y, mid.z + .25f}, h.glow, 3.2f, 5.f * alpha);
}

// ---- the ward -----------------------------------------------------------------------------------------------------------------
struct Ward {
    std::uint64_t who{};
    V3 at{};
    float radius{hex::wardRadiusM}, share{1};
    float ageMs{};
    float endMs{-1};             ///< since it ended; below 0: it stands
    bool broken{};
    std::uint32_t glow{hex::defaultGlow}, seed{};
    struct Hit { V3 way{}; float ageMs{1e9f}; };  ///< from the middle toward where the blow came from
    std::array<Hit, 4> hits{};
    bool hidden{};
    static constexpr float growMs = 260, hitMs = 480, fadeMs = 350, breakMs = 520;
    bool over() const { return endMs >= 0 && endMs > (broken ? breakMs : fadeMs); }
};
template <class Pen> void draw(const Ward &w, Pen &pen, float clock, float detail) {
    if (w.over() || w.hidden) return;
    pen.colour(w.glow);
    const float grown = smooth(w.ageMs / Ward::growMs);
    const std::uint32_t core = coreOf(w.glow);
    if (w.endMs >= 0 && w.broken) {  // it bursts: splinters of light fly off
        const float t = w.endMs / Ward::breakMs, f = 1 - t;
        pen.shell(w.at, w.radius * (1 + .35f * t), f * f * .9f);
        if (w.endMs < 140) pen.glow(w.at, w.radius * 2.6f, .5f * (1 - w.endMs / 140), false);
        Dice dice{w.seed};
        for (int i = 0, n = detail > .6f ? 22 : detail > .3f ? 12 : 5; i < n; ++i) {
            const V3 d = unit({dice.both(), dice.both(), dice.both()}), side = unit(cross(d, {dice.both(), dice.both(), dice.both()}), {1, 0, 0});
            const V3 p = w.at + d * (w.radius * (1 + 1.5f * t * (.5f + dice.unit()))) + V3{0, 0, -1.2f * t * t};
            pen.line(p - side * (.14f * f), p + side * (.14f * f), rgba(core, f), 2.4f, 5);
        }
        pen.light(w.at, w.glow, 7.f, 26.f * f);
        return;
    }
    const float left = w.endMs >= 0 ? 1 - w.endMs / Ward::fadeMs : 1;
    // Weak, it flickers.
    const float flicker = w.share < .35f ? .72f + .28f * std::sin(clock * (18.f + 20.f * (.35f - w.share))) : 1.f;
    float struck = 0;
    for (const auto &h : w.hits) struck = std::max(struck, 1 - h.ageMs / Ward::hitMs);
    pen.shell(w.at, w.radius * grown, (.42f + .28f * w.share + .3f * clamp01(struck)) * left * flicker * grown);
    for (const auto &h : w.hits) {
        if (h.ageMs >= Ward::hitMs) continue;
        const float t = h.ageMs / Ward::hitMs, f = 1 - t;
        const V3 d = unit(h.way), p = w.at + d * w.radius, u = unit(cross(d, std::abs(d.z) < .9f ? V3{0, 0, 1} : V3{1, 0, 0}), {1, 0, 0}), v = cross(d, u);
        pen.glow(p, .9f * f + .25f, f, true);
        pen.glow(p, 1.7f, f * .7f, false);
        if (detail > .3f)  // a ring runs out over the ball from there
            for (const float wide : {.25f + .9f * t, .12f + .55f * t}) {
                const auto on = [&](int i) {
                    const float a = 2 * std::numbers::pi_v<float> * float(i) / 18.f;
                    return w.at + (d * std::cos(wide) + (u * std::cos(a) + v * std::sin(a)) * std::sin(wide)) * w.radius;
                };
                for (int i = 0; i < 18; ++i) pen.line(on(i), on(i + 1), rgba(core, f * .8f), 2.f, 3);
            }
        pen.light(p, w.glow, 4.f, 18.f * f);
    }
    pen.light(w.at, w.glow, w.radius * 2.f, 3.f * left);
}

// ---- the cage ----------------------------------------------------------------------------------------------------------------
struct Cage {
    std::uint64_t id{};
    V3 at{};
    float radius{hex::cageRadiusM};
    float ageMs{}, endMs{-1};
    std::uint32_t glow{hex::defaultGlow}, seed{};
    static constexpr int sides = 16;
    std::array<float, sides> ground{};   ///< the floor's height at its foot all round
    std::array<bool, 8> hidden{};
    static constexpr float growMs = 550, fadeMs = 500;
    bool over() const { return endMs > fadeMs; }
    float floorAt(float turn) const {    ///< 0 to 1, all the way round
        const float f = (turn - std::floor(turn)) * sides;
        const int i = int(f) % sides;
        return ground[std::size_t(i)] + (ground[std::size_t((i + 1) % sides)] - ground[std::size_t(i)]) * (f - std::floor(f));
    }
};
template <class Pen> void draw(const Cage &c, Pen &pen, float clock, float detail) {
    if (c.over()) return;
    pen.colour(c.glow);
    const float up = smooth(c.ageMs / Cage::growMs), left = c.endMs >= 0 ? 1 - c.endMs / Cage::fadeMs : 1, high = hex::cageHeightM * up * (.2f + .8f * smooth(left));
    const std::uint32_t core = coreOf(c.glow);
    const auto foot = [&](float turn) {
        const float a = 2 * std::numbers::pi_v<float> * turn;
        return V3{c.at.x - std::sin(a) * c.radius, c.at.y + std::cos(a) * c.radius, c.floorAt(turn) + .05f};
    };
    const auto shown = [&](float turn) { return !c.hidden[std::size_t((turn - std::floor(turn)) * 8.f) % 8]; };
    const int parts = detail > .6f ? 40 : detail > .3f ? 26 : 16, bars = detail > .6f ? 22 : detail > .3f ? 14 : 8;
    const float thick = std::clamp(pen.px(c.at, .05f), 1.6f, 5.f);
    for (int i = 0; i < parts; ++i) {
        const float a = float(i) / float(parts), b = float(i + 1) / float(parts);
        if (!shown(a)) continue;
        const V3 p = foot(a), q = foot(b);
        if (!pen.hides((p + q) * .5f)) pen.line(p, q, rgba(core, .85f * left), thick, 6);
        const V3 rise{0, 0, high};
        if (!pen.hides((p + q) * .5f + rise)) pen.line(p + rise, q + rise, rgba(c.glow, .75f * left), thick * .8f, 5);
    }
    for (int i = 0; i < bars; ++i) {
        const float turn = (float(i) + .5f) / float(bars);
        if (!shown(turn)) continue;
        const V3 p = foot(turn), q = p + V3{0, 0, high};
        if (pen.hides((p + q) * .5f)) continue;
        const float beat = .75f + .25f * std::sin(clock * 6.f + float(i) * 1.7f);
        pen.line(p, q, rgba(c.glow, .3f * beat * left), std::clamp(pen.px(p, .16f), 2.5f, 14.f), 3);
        pen.line(p, q, rgba(core, .8f * beat * left), std::clamp(pen.px(p, .03f), 1.f, 3.f), 3);
        if (detail > .3f) {  // light climbs the bars
            const float t = clock * .45f + float(i) * .37f;
            pen.glow(p + V3{0, 0, high * (t - std::floor(t))}, .4f, .55f * left, false);
        }
    }
    pen.light(c.at + V3{0, 0, 1.2f}, c.glow, c.radius * 1.6f, 9.f * left * up);
}

// ---- the gate: a turning spiral standing on the ground --------------------------------------------------------------------------
struct Portal {
    V3 at{};                     ///< its foot
    float heading{};             ///< it is passed through along this
    float halfWide{.95f}, halfHigh{1.3f};
    float ageMs{}, lastsMs{float(hex::gateMs)};
    std::uint32_t glow{hex::defaultGlow}, seed{};
    bool hidden{};
    static constexpr float openMs = 260, closeMs = 300, turnsPerS = 1.4f;
    bool over() const { return ageMs > lastsMs; }
    float open() const { return smooth(ageMs / openMs) * smooth((lastsMs - ageMs) / closeMs); }
};
template <class Pen> void draw(const Portal &g, Pen &pen, float, float detail) {
    if (g.over() || g.hidden || g.ageMs < 0) return;
    pen.colour(g.glow);
    const float open = g.open(), wide = g.halfWide * open, high = g.halfHigh * open, turn = g.ageMs / 1000.f * Portal::turnsPerS;
    const V3 mid = g.at + V3{0, 0, g.halfHigh + .05f}, side{std::cos(g.heading), std::sin(g.heading), 0};
    pen.glow(mid, g.halfHigh * 2.9f * open, .4f, false);
    pen.spiral(mid, g.heading, wide, high, turn - std::floor(turn), .95f * clamp01(open * 1.5f));
    if (detail > .3f) {  // sparks thrown off the rim
        Dice dice{g.seed + std::uint32_t(g.ageMs / 60.f) * 131u};
        for (int i = 0, n = detail > .6f ? 10 : 5; i < n; ++i) {
            const float a = 2 * std::numbers::pi_v<float> * (turn + dice.unit()), r = 1.f + .25f * dice.unit();
            const auto rim = [&](float ang, float k) { return mid + side * (std::cos(ang) * wide * k) + V3{0, 0, std::sin(ang) * high * k}; };
            pen.line(rim(a, r), rim(a + .22f, r + .16f), rgba(coreOf(g.glow), .85f * open), 1.8f, 4);
        }
    }
    pen.light(mid, g.glow, 6.f, 20.f * open);
}

// ---- a thing in the hero's power, a storm's place -------------------------------------------------------------------------------
struct Held { V3 at{}; float size{1}; std::uint32_t glow{hex::defaultGlow}; bool hidden{}; };
template <class Pen> void draw(const Held &h, Pen &pen, float clock, float detail) {
    if (h.hidden) return;
    pen.colour(h.glow);
    pen.glow(h.at, h.size * 2.6f, .34f, false);
    for (int i = 0, n = detail > .3f ? 8 : 4; i < n; ++i) {
        const float a = clock * 1.9f + float(i) * .785f, tilt = std::sin(float(i) * 2.4f);
        pen.glow(h.at + V3{std::cos(a) * h.size, std::sin(a) * h.size, tilt * h.size * .4f + .15f * std::sin(clock * 3 + float(i))}, .3f, .75f, i % 2 == 0);
    }
    pen.light(h.at, h.glow, 3.f + h.size * 1.5f, 8.f);
}
struct Storm { V3 at{}; float radius{hex::stormRadiusM}, ageMs{}, endMs{-1}; std::uint32_t glow{hex::defaultGlow}, seed{}; bool hidden{}; bool over() const { return endMs > 600; } };
inline constexpr float skyM = 55.f;  ///< how high its strokes begin
template <class Pen> void draw(const Storm &s, Pen &pen, float clock, float detail) {
    if (s.over()) return;
    pen.colour(s.glow);
    const float left = smooth(s.ageMs / 500) * (s.endMs >= 0 ? clamp01(1 - s.endMs / 600) : 1);
    Dice dice{s.seed + std::uint32_t(clock * 11.f) * 7u}, place{s.seed};
    for (int i = 0, n = detail > .3f ? 7 : 4; i < n; ++i)  // the cloud it comes from, lit from inside
        pen.glow(s.at + V3{place.both() * s.radius, place.both() * s.radius, skyM + place.both() * 4}, 22.f, left * (.1f + .3f * dice.unit()), false);
    if (s.hidden) return;
    const int parts = detail > .3f ? 28 : 14;
    for (int i = 0; i < parts; i += 2) {
        const auto on = [&](int k) { const float a = 2 * std::numbers::pi_v<float> * float(k) / float(parts) + clock * .3f; return s.at + V3{-std::sin(a) * s.radius, std::cos(a) * s.radius, .06f}; };
        if (!pen.hides(on(i))) pen.line(on(i), on(i + 1), rgba(s.glow, .6f * left), 2.2f, 5);
    }
}

// ---- one frame ---------------------------------------------------------------------------------------------------------------
struct Scene {
    std::vector<Hero> heroes;
    std::vector<Ward> wards;
    std::vector<Cage> cages;
    std::vector<Portal> portals;
    std::vector<Bolt> bolts;
    std::vector<Held> held;
    std::vector<Storm> storms;
    void clear() { heroes.clear(), wards.clear(), cages.clear(), portals.clear(), bolts.clear(), held.clear(), storms.clear(); }
    bool empty() const { return heroes.empty() && wards.empty() && cages.empty() && portals.empty() && bolts.empty() && held.empty() && storms.empty(); }
};
/// A slanting line is a stair of rectangles. Close to the eye it gets more of them, while there are plenty: too few look like dashes.
template <class Pen> struct Fine {
    Pen &pen;
    bool plenty{true};
    int kept{};    ///< lines leave this many for the pictures of whoever comes after
    int finest{99};
    int left() const { return pen.left(); }
    V3 eye() const { return pen.eye(); }
    bool hides(V3 p) const { return pen.hides(p); }
    float px(V3 at, float metres) const { return pen.px(at, metres); }
    void colour(std::uint32_t c) { pen.colour(c); }
    void line(V3 a, V3 b, std::uint32_t c, float pixels, int most) {
        const int room = pen.left() - kept;
        if (room <= 0) return;
        const float metre = plenty ? pen.px((a + b) * .5f, 1) : 0;
        pen.line(a, b, c, pixels, std::min({metre > 110 ? most * 5 : metre > 40 ? most * 2 : most, finest, room}));
    }
    void glow(V3 at, float metres, float opacity, bool core) { pen.glow(at, metres, opacity, core); }
    void shell(V3 at, float radius, float opacity) { pen.shell(at, radius, opacity); }
    void spiral(V3 at, float heading, float wide, float high, float turn, float opacity) { pen.spiral(at, heading, wide, high, turn, opacity); }
    void light(V3 at, std::uint32_t c, float range, float strength) { pen.light(at, c, range, strength); }
};
inline float detailAt(float metres) { return metres < 22 ? 1.f : metres < 55 ? .5f : .2f; }
/// The nearest first, so that a crowd never takes the light off what stands before the player. Nothing beyond hex::viewM.
template <class Pen> void drawScene(const Scene &s, Pen &under, float clock) {
    Fine<Pen> pen{under};
    const int all = under.left();
    enum Kind : std::uint8_t { bolt, ward, hands, cage, portal, held, storm, circle };
    struct Item { float rank; Kind kind; std::uint32_t at; float away; };
    static thread_local std::vector<Item> order;
    order.clear();
    const auto put = [&](Kind k, std::size_t i, V3 at, float handicap, float around = 0) {
        const float d = std::max(0.f, length(at - pen.eye()) - around);
        if (d <= hex::viewM) order.push_back({d + handicap, k, std::uint32_t(i), d});
    };
    for (std::size_t i = 0; i < s.bolts.size(); ++i) {  // the nearer end counts
        const auto &b = s.bolts[i];
        if (b.count < 2) continue;
        const V3 a = b.at[0], z = b.at[std::size_t(b.count) - 1];
        put(bolt, i, length(a - pen.eye()) < length(z - pen.eye()) ? a : z, 0);
    }
    for (std::size_t i = 0; i < s.wards.size(); ++i) put(ward, i, s.wards[i].at, 0);
    for (std::size_t i = 0; i < s.heroes.size(); ++i) {
        put(hands, i, s.heroes[i].at, 2);
        if (s.heroes[i].circle > .02f) put(circle, i, s.heroes[i].at, 14);  // the first to go
    }
    for (std::size_t i = 0; i < s.cages.size(); ++i) put(cage, i, s.cages[i].at, 4, s.cages[i].radius);
    for (std::size_t i = 0; i < s.portals.size(); ++i) put(portal, i, s.portals[i].at, 0);
    for (std::size_t i = 0; i < s.held.size(); ++i) put(held, i, s.held[i].at, 3);
    for (std::size_t i = 0; i < s.storms.size(); ++i) put(storm, i, s.storms[i].at, 5, s.storms[i].radius);
    std::sort(order.begin(), order.end(), [](const Item &a, const Item &b) { return a.rank < b.rank; });
    int waiting = int(order.size());
    for (const auto &i : order) {
        const int left = pen.left();
        if (left <= 0) return;
        float detail = detailAt(i.away);
        // The nearest may use half of the frame as they like; the others share the rest, plainer, so that all are seen.
        pen.plenty = left * 2 > all;
        const int share = left / waiting--;
        if (!pen.plenty) detail = std::min(detail, share > 160 ? 1.f : share > 60 ? .5f : .2f);
        pen.finest = pen.plenty || share > 60 ? 99 : 2;
        pen.kept = std::min(waiting * 5, all / 3);
        switch (i.kind) {
        case bolt: draw(s.bolts[i.at], pen, detail); break;
        case ward: draw(s.wards[i.at], pen, clock, detail); break;
        case hands: drawHands(s.heroes[i.at], pen, clock, detail); break;
        case circle: drawCircle(s.heroes[i.at], pen, clock, detail); break;
        case cage: draw(s.cages[i.at], pen, clock, detail); break;
        case portal: draw(s.portals[i.at], pen, clock, detail); break;
        case held: draw(s.held[i.at], pen, clock, detail); break;
        case storm: draw(s.storms[i.at], pen, clock, detail); break;
        }
    }
}

// ---- who is held ---------------------------------------------------------------------------------------------------------------
/// A body of a cage at its edge: back on the line, and what it still has of speed outward taken off. Nothing while it is well
/// inside, or when it is so far out that it cannot have walked there (thrown, taken away, put somewhere).
struct Kept { V3 at{}, velocity{}; };
inline bool keepInside(V3 middle, float radius, float half, V3 at, V3 velocity, Kept &out) {
    const float dx = at.x - middle.x, dy = at.y - middle.y, d = std::hypot(dx, dy), line = std::max(radius - half, .5f);
    if (!std::isfinite(d) || d <= line || d > radius + 9.f || std::abs(at.z - middle.z) > hex::cageHeightM + 2.f) return false;
    const float nx = dx / d, ny = dy / d, away = std::max(velocity.x * nx + velocity.y * ny, 0.f);
    out.at = {middle.x + nx * line, middle.y + ny * line, at.z};
    out.velocity = {velocity.x - nx * away * 1.2f, velocity.y - ny * away * 1.2f, velocity.z};
    return true;
}
}  // namespace sixm::larp::hexdraw
