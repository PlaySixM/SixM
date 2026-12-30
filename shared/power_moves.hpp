#pragma once
// Super strength (after 0.2.46): the moves a player with the power "strength" can make, and the messages about them. The
// player's client asks (command "power-use"), the server decides (server/power_moves.hpp) and tells everyone near with two
// notices: sixm.powers.move when a move begins, sixm.powers.impact when it lands, with every body it hits, how fast that
// body flies off and whose game runs it. Only that one game pushes the body; the others see it through its usual samples.
//
// Positions are the server's frame, headings degrees clockwise from north, speeds metres a second.
// Pure data and rules, every platform (tests/power_move_tests.cpp).
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::power {

enum class Move : std::uint8_t {
    none,
    punch,  ///< the game's own swing, which sends what it lands on flying
    slam,   ///< fists on the ground: everything around is thrown outward
    lift,   ///< a car or a person taken up over the head, held there
    hurl,   ///< what is held is thrown along the aim (also on the wire for a thing that was thrown and lands on somebody)
    drop,   ///< what is held is put down
    beam,   ///< heat vision hit (shared/power_beam.hpp): the server's word only, never asked for
    pose,   ///< stands like a hero until it moves; with any power, and it does nothing to anybody
    blast,  ///< an explosion (a Skyhook rocket, server/hover_rockets.hpp): the server's word only, never asked for
};
inline constexpr std::uint8_t lastMove = std::uint8_t(Move::blast);
inline constexpr bool mayAsk(std::uint64_t move) { return (move && move <= std::uint8_t(Move::drop)) || move == std::uint8_t(Move::pose); }
enum MoveFlags : std::uint8_t {
    fromAir = 1,  ///< a slam at the end of a dive: no wind-up, a wider ring
    timeUp = 2,   ///< put down because it was held for holdMs (the server's word, never asked for)
};

/// The timings and reaches the game module and the server share.
inline constexpr std::uint32_t punchContactMs = 200, slamWindupMs = 500, liftMs = 700;
inline constexpr std::uint32_t punchCooldownMs = 800, slamCooldownMs = 6000, liftCooldownMs = 1500, poseCooldownMs = 1000;
inline constexpr float punchReachM = 3.2f, punchReachCarM = 4.5f, slamRadiusM = 8.f, slamAirRadiusM = 11.f, liftReachM = 5.5f;
/// Held this long at most: what one player holds, no other can use and no game drives. The player is told holdWarnMs before.
inline constexpr std::uint32_t holdMs = 30000, holdWarnMs = 5000, lowerMs = 700;
inline constexpr float viewM = 150.f;             ///< who is told of a move
inline constexpr std::size_t maxHits = 12;        ///< bodies one move throws, the nearest first
/// No throw is faster than this: a person's samples may not say more than 12 m/s (server/entity_registry.hpp), a car's 70.
inline constexpr float maxPersonMps = 12.f, maxCarMps = 32.f;

/// What the client asks for.
struct MoveUse {
    Move move{};
    std::uint8_t flags{};
    std::uint32_t serial{};
    float x{}, y{}, z{};     ///< where the player stands
    float yaw{}, pitch{};    ///< the aim; pitch positive up
    std::uint64_t entity{};  ///< lift: what is taken up
};
inline bool finite(const MoveUse &u) {
    return std::isfinite(u.x) && std::isfinite(u.y) && std::isfinite(u.z) && std::isfinite(u.yaw) && std::isfinite(u.pitch) &&
           std::abs(u.x) < 1e6f && std::abs(u.y) < 1e6f && std::abs(u.z) < 1e5f;
}
inline std::string moveCommand(const MoveUse &u) {
    char s[200];
    std::snprintf(s, sizeof s, "power-use %u %u %u %.2f %.2f %.2f %.1f %.1f %llu", unsigned(u.move), unsigned(u.flags), unsigned(u.serial), u.x,
                  u.y, u.z, u.yaw, u.pitch, static_cast<unsigned long long>(u.entity));
    return s;
}
/// The words of a power-use command, the first being its name. Nothing for one that is not well formed.
inline std::optional<MoveUse> moveFromWords(const std::vector<std::string> &w) {
    if (w.size() != 10 || w[0] != "power-use") return std::nullopt;
    const auto whole = [&](const std::string &s, std::uint64_t max, std::uint64_t &out) {
        const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
        return ec == std::errc{} && p == s.data() + s.size() && out <= max;
    };
    const auto real = [&](const std::string &s, float &out) {
        const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
        return ec == std::errc{} && p == s.data() + s.size() && std::isfinite(out);
    };
    std::uint64_t move{}, flags{}, serial{};
    MoveUse u;
    if (!whole(w[1], lastMove, move) || !mayAsk(move) || !whole(w[2], fromAir, flags) || !whole(w[3], 0xFFFFFFFFull, serial) || !real(w[4], u.x) ||
        !real(w[5], u.y) || !real(w[6], u.z) || !real(w[7], u.yaw) || !real(w[8], u.pitch) || !whole(w[9], ~0ull, u.entity) || !finite(u))
        return std::nullopt;
    u.move = Move(move);
    u.flags = std::uint8_t(flags);
    u.serial = std::uint32_t(serial);
    u.yaw = std::remainder(u.yaw, 360.f);
    u.pitch = std::clamp(u.pitch, -89.f, 89.f);
    return u;
}

/// A move began: everyone near shows it. `target`: what is lifted or was held.
struct MoveStart {
    std::uint64_t id{}, actor{}, target{};
    Move move{};
    std::uint8_t flags{};
    float x{}, y{}, z{}, yaw{};
    std::uint32_t inMs{};    ///< until it lands (a lift: until the thing is overhead)
    std::uint32_t serial{};  ///< the actor's own request
};
enum class BodyKind : std::uint8_t { person, car, player };
/// The arms swing before what they hold leaves the hands (the drawn times of shared/hero_moves.hpp).
inline constexpr std::uint32_t hurlWindupMs(BodyKind k) { return k == BodyKind::car ? 270u : 260u; }
/// One body a move hits. `by`: the player whose game runs that body and pushes it.
struct MoveHit {
    std::uint64_t entity{}, by{};
    BodyKind kind{};
    float vx{}, vy{}, vz{};
    std::uint32_t ms{};    ///< a person or a player: how long it lies at least; a car in a blast or a beam: how long it burns
    std::uint32_t damage{};  ///< a person's; a player's health is the server's own; a car's engine in a blast
};
/// A blast: somebody near its middle burns, and lies longer than the others. An engine keeps at least this much, so the
/// game never adds an explosion of its own, which only one player would see.
inline constexpr std::uint32_t blastLieMs = 2500, blastBurnMs = 5000;
inline constexpr float blastEngineLeft = 150.f;
inline std::uint32_t blastBurns(const MoveHit &h) { return h.kind == BodyKind::car ? h.ms : h.ms >= blastBurnMs ? h.ms : 0u; }
struct MoveImpact {
    std::uint64_t id{}, actor{};
    Move move{};
    std::uint8_t flags{};
    float x{}, y{}, z{}, radius{};
    std::vector<MoveHit> hits;
};
struct MoveRefused {
    std::uint32_t serial{};
    std::string why;
};

struct Vec { float x{}, y{}, z{}; };
inline Vec along(float yawDeg, float pitchDeg) {
    const float h = yawDeg * 0.01745329252f, p = pitchDeg * 0.01745329252f;
    return {std::sin(h) * std::cos(p), std::cos(h) * std::cos(p), std::sin(p)};
}
inline Vec capped(Vec v, float most) {
    const float s = std::hypot(v.x, v.y, v.z);
    if (!(s > most)) return v;
    return {v.x * most / s, v.y * most / s, v.z * most / s};
}

/// What a player may take up, as its own game sees it: how far the nearest point of the body's box is, and how far that is
/// off the camera's and off the player's own direction (degrees, 0-180). The server checks the reach again, not the sight.
struct LiftSight { float distance{}, camera{}, facing{}, height{}; };
inline constexpr float liftBoxReachM = 2.5f, liftSightDeg = 60.f, liftTouchM = .5f, liftHeightM = 3.f;
/// Lower is taken first; nothing: not this one, and `why` says it. What the camera looks at goes before what the player
/// only faces, and that before what it merely touches.
inline std::optional<float> liftRank(const LiftSight &s, const char *&why) {
    why = "";
    if (std::abs(s.height) > liftHeightM) return why = "too high or low", std::nullopt;
    if (s.distance > liftBoxReachM) return why = "too far", std::nullopt;
    if (s.camera <= liftSightDeg) return s.distance;
    if (s.facing <= liftSightDeg) return 10.f + s.distance;
    if (s.distance <= liftTouchM) return 20.f + s.distance;
    return why = "neither the camera nor the player looks at it", std::nullopt;
}

/// Putting down: never onto the one who held it. How far the middle of a body stands from the player's, so that `gapM` stays
/// free between them. `halfWide`, `halfLong`: of its box; `offDeg`: the way it goes, against the way the body points.
inline constexpr float gapM = .6f, playerHalfM = .45f;
inline float putDistance(float halfWide, float halfLong, float offDeg) {
    const float a = offDeg * 0.01745329252f;
    return std::abs(std::sin(a)) * std::max(halfWide, 0.f) + std::abs(std::cos(a)) * std::max(halfLong, 0.f) + playerHalfM + gapM;
}
/// The ways to try, off the player's own heading: ahead first, behind last.
inline constexpr std::array<float, 8> putWays{0, 40, -40, 80, -80, 130, -130, 180};
/// On its way there: along the ground at once, down only when it is past the player's head. `t`: 0..1.
struct PutPath { float flat{}, down{}; };
inline PutPath putPath(float t) {
    t = std::clamp(t, 0.f, 1.f);
    const float d = std::max(0.f, (t - .4f) / .6f);
    return {1.f - (1.f - t) * (1.f - t), d * d * (3.f - 2.f * d)};  // it touches the ground with no speed
}

/// How a body flies off. `force`: the server's setting, 1 as designed. A move throws people less far than cars look like
/// they fly: a person's samples may not be faster than maxPersonMps.
inline Vec punchThrow(float yawDeg, BodyKind kind, float force) {
    const Vec d = along(yawDeg, 0);
    const bool car = kind == BodyKind::car;
    const float ahead = (car ? 15.f : 9.f) * force, up = (car ? 3.5f : 4.5f) * force;
    return capped({d.x * ahead, d.y * ahead, up}, car ? maxCarMps : maxPersonMps);
}
/// Outward from the middle, weaker toward the edge of the ring; what stands in the middle goes along the actor's heading.
inline Vec slamThrow(float dx, float dy, float radius, float yawDeg, BodyKind kind, float force) {
    const float flat = std::hypot(dx, dy);
    const float t = 1.f - .5f * std::clamp(flat / std::max(radius, 1.f), 0.f, 1.f);
    Vec d = flat > .3f ? Vec{dx / flat, dy / flat, 0} : along(yawDeg, 0);
    const bool car = kind == BodyKind::car;
    const float out = (car ? 9.f : 9.f) * t * force, up = (car ? 7.f : 6.f) * t * force;
    return capped({d.x * out, d.y * out, up}, car ? maxCarMps : maxPersonMps);
}
/// Along the aim, a little above it, so a level aim still carries.
inline Vec hurlThrow(float yawDeg, float pitchDeg, BodyKind kind, float force) {
    const Vec d = along(yawDeg, std::clamp(pitchDeg + 8.f, -60.f, 70.f));
    const bool car = kind == BodyKind::car;
    const float v = std::min((car ? 26.f : 12.f) * force, car ? maxCarMps : maxPersonMps);
    return {d.x * v, d.y * v, d.z * v};
}
}  // namespace sixm::power
