#pragma once
// SixM Arcade: the arena every minigame is played on (docs/developers/ARENA.md). A stage is a list of solid pieces in its own
// frame. The server owns it and says what changes and when; every game builds the same pieces and moves them from the same
// numbers, so nothing about a moving piece crosses the network again. Pure rules, no clock, no game calls
// (tests/arena_tests.cpp).
//
// Frame: x right, y forward, z up, metres, from the stage's origin; Stage::heading turns it (game heading, degrees).
// Time: `ms` is the server's arena clock (msix.time.now_ms), which each game follows from the messages it gets.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::arena {

inline constexpr std::size_t maxPieces = 600, maxMarks = 96, maxPlayers = 32;
inline constexpr float maxReach = 400.f;  ///< metres from the origin a piece or mark may stand

struct V3 {
    float x{}, y{}, z{};
    friend V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
    friend V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
    friend V3 operator*(V3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
    bool operator==(const V3 &) const = default;
};

/// What a piece is. `size` is the whole box; its origin is the middle of its TOP face, so z is where feet stand.
enum class Kind : std::uint8_t { tile, slab, floor, wall, beam, pillar, block, ramp, glass, count };
struct Shape {
    std::string_view name;
    V3 size;
};
inline constexpr std::array<Shape, std::size_t(Kind::count)> shapes{{
    {"tile", {4.f, 4.f, .5f}},     // the coloured field: Trapdoor, Paint, Colour Call
    {"slab", {8.f, 8.f, .5f}},     // bigger floors and car fields
    {"floor", {16.f, 16.f, .5f}},  // large car fields
    {"wall", {4.f, .5f, 4.f}},
    {"beam", {12.f, .8f, .8f}},    // sweepers
    {"pillar", {1.f, 1.f, 6.f}},
    {"block", {2.f, 2.f, 2.f}},
    {"ramp", {4.f, 8.f, .5f}},     // a tilted slab: the stage gives its pitch
    {"glass", {2.f, 2.f, .12f}},
}};

/// The eight colours. A colour always comes with its own symbol: nobody has to tell colours apart.
enum class Colour : std::uint8_t { base, coral, amber, lime, cyan, violet, white, dark, count };
inline constexpr std::array<std::string_view, std::size_t(Colour::count)> colourNames{"base", "coral", "amber", "lime", "cyan", "violet", "white", "dark"};
inline constexpr std::array<std::string_view, std::size_t(Colour::count)> symbolNames{"", "sun", "bolt", "palm", "wave", "star", "ring", "cross"};
inline constexpr std::array<std::uint32_t, std::size_t(Colour::count)> colourRgb{0x2B2145, 0xFF5A4E, 0xFFB238, 0x8EE04A, 0x35C9F0, 0x9A6BFF, 0xF4EFFF, 0x120B22};

/// normal: solid. warn: solid, blinks. crack: solid, trembles. fall: drops and is no longer solid. gone: not there.
enum class State : std::uint8_t { normal, warn, crack, fall, gone, count };
inline constexpr std::array<std::string_view, std::size_t(State::count)> stateNames{"normal", "warn", "crack", "fall", "gone"};
inline constexpr bool solid(State s) { return s == State::normal || s == State::warn || s == State::crack; }

/// How a piece moves by itself. spin: round `pivot` (its own middle at 0) by rate degrees a second. slide: there and back
/// along `by` once in `periodMs`, soft at both ends. move: once along `by`, taking periodMs, and it stays there.
/// tilt: leans to (pitch, roll) = (by.x, by.y) degrees within periodMs and stays (Tilt sends a new one as weight shifts).
struct Motion {
    enum class Type : std::uint8_t { none, spin, slide, move, tilt, count } type{};
    V3 by{}, pivot{};
    float rate{};                 ///< spin: degrees a second, clockwise seen from above below 0
    std::uint32_t periodMs{};
    std::int64_t from{};          ///< arena clock; before it the piece stands at its start
    V3 was{};                     ///< tilt: the lean it starts from (x pitch, y roll)
    bool operator==(const Motion &) const = default;
};
inline constexpr std::array<std::string_view, std::size_t(Motion::Type::count)> motionNames{"none", "spin", "slide", "move", "tilt"};

struct Piece {
    std::uint16_t id{};
    Kind kind{};
    V3 at{};
    float yaw{}, pitch{}, roll{};  ///< degrees
    Colour colour{};
    State state{};
    std::int64_t stateFrom{};      ///< the state holds from here; `before` until then
    State before{};
    Motion motion{};
};
inline State stateAt(const Piece &p, std::int64_t ms) { return ms >= p.stateFrom ? p.state : p.before; }

struct Pose {
    V3 at{};
    float yaw{}, pitch{}, roll{};
};
inline float turned(float degrees) { return float(std::remainder(double(degrees), 360.0)); }
inline float soft(float t) { t = std::clamp(t, 0.f, 1.f); return t * t * (3.f - 2.f * t); }
/// Where a piece stands at `ms`, in the stage's frame. A fall is the caller's own look (fallen()).
inline Pose poseAt(const Piece &p, std::int64_t ms) {
    Pose q{p.at, p.yaw, p.pitch, p.roll};
    const auto &m = p.motion;
    if (m.type == Motion::Type::none || ms <= m.from) {
        if (m.type == Motion::Type::tilt) q.pitch += m.was.x, q.roll += m.was.y;
        return q;
    }
    const auto gone = double(ms - m.from);
    switch (m.type) {
    case Motion::Type::spin: {
        const float a = float(std::remainder(gone / 1000.0 * double(m.rate), 360.0));
        const double r = double(a) * std::numbers::pi / 180.0, c = std::cos(r), s = std::sin(r);
        const V3 d = p.at - m.pivot;
        const bool own = m.pivot == V3{};
        if (!own) q.at = {m.pivot.x + float(d.x * c - d.y * s), m.pivot.y + float(d.x * s + d.y * c), p.at.z};
        q.yaw = turned(p.yaw + a);
        break;
    }
    case Motion::Type::slide: {
        if (!m.periodMs) break;
        const double t = std::fmod(gone, double(m.periodMs)) / double(m.periodMs);
        q.at = p.at + m.by * float(.5 - .5 * std::cos(2 * std::numbers::pi * t));
        break;
    }
    case Motion::Type::move: q.at = p.at + m.by * soft(m.periodMs ? float(gone / double(m.periodMs)) : 1.f); break;
    case Motion::Type::tilt: {
        const float k = soft(m.periodMs ? float(gone / double(m.periodMs)) : 1.f);
        q.pitch += m.was.x + (m.by.x - m.was.x) * k;
        q.roll += m.was.y + (m.by.y - m.was.y) * k;
        break;
    }
    default: break;
    }
    return q;
}
/// How far a falling piece has dropped (metres) `ms` after its fall began; it is taken away at fallMs.
inline constexpr std::int64_t fallMs = 1600;
inline float fallen(std::int64_t sinceMs) {
    const float t = float(std::clamp<std::int64_t>(sinceMs, 0, fallMs)) / 1000.f;
    return .5f * 14.f * t * t;
}

/// The stage's place in the world.
struct Frame {
    V3 origin{};
    float heading{};
    V3 toWorld(V3 p) const {
        const double r = double(heading) * std::numbers::pi / 180.0, c = std::cos(r), s = std::sin(r);
        return {origin.x + float(p.x * c - p.y * s), origin.y + float(p.x * s + p.y * c), origin.z + p.z};
    }
    V3 toStage(V3 w) const {
        const V3 d = w - origin;
        const double r = double(heading) * std::numbers::pi / 180.0, c = std::cos(r), s = std::sin(r);
        return {float(d.x * c + d.y * s), float(-d.x * s + d.y * c), d.z};
    }
};

/// Whether someone whose feet are at `feet` (stage frame) stands on the piece at `ms`: inside its top face with `rim`
/// metres to spare, and no further above it than `above` or under it than .6 m. Leaning pieces count by their plane.
inline bool standsOn(const Piece &p, V3 feet, std::int64_t ms, float rim = .3f, float above = .9f) {
    if (!solid(stateAt(p, ms))) return false;
    const Pose q = poseAt(p, ms);
    const V3 size = shapes[std::size_t(p.kind)].size, d = feet - q.at;
    const double y = double(q.yaw) * std::numbers::pi / 180.0, c = std::cos(y), s = std::sin(y);
    const float lx = float(d.x * c + d.y * s), ly = float(-d.x * s + d.y * c);
    if (std::abs(lx) > size.x * .5f + rim || std::abs(ly) > size.y * .5f + rim) return false;
    const float k = float(std::numbers::pi / 180.0);
    const float top = ly * std::tan(q.pitch * k) - lx * std::tan(q.roll * k);  // pitch lifts the far side, roll drops the right
    return d.z - top <= above && d.z - top >= -.6f;
}

/// Things drawn, never solid: gates, rings on the ground, beacons, an arrow, a wall of light (from `at` to `to`).
enum class MarkKind : std::uint8_t { gate, ring, beacon, arrow, wall, count };
inline constexpr std::array<std::string_view, std::size_t(MarkKind::count)> markNames{"gate", "ring", "beacon", "arrow", "wall"};
struct Mark {
    std::uint16_t id{};
    MarkKind kind{};
    V3 at{}, to{};
    float heading{}, radius{4.f};
    Colour colour{};
};

template <class Names> constexpr std::optional<std::uint8_t> number(const Names &names, std::string_view name) {
    for (std::size_t i = 0; i < names.size(); ++i)
        if (names[i] == name && !name.empty()) return std::uint8_t(i);
    return std::nullopt;
}
inline std::optional<Kind> kindOf(std::string_view name) {
    for (std::size_t i = 0; i < shapes.size(); ++i)
        if (shapes[i].name == name) return Kind(i);
    return std::nullopt;
}

}  // namespace sixm::arena
