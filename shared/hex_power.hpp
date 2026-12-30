#pragma once
// The hexlord's powers (after 0.2.48, docs/developers/POWERS.md): a bolt of lightning, a ward, a cage of light, a gate, a
// storm and a banishing.
// The player's client asks (command "hex-use", with the point its own screen is on), the server decides
// (server/hex_powers.hpp) and tells every client near with hexCapability:
//
//   sixm.hex.bolt     a bolt and everybody it hit, in order: the first arc leaves the hand, each next one the body before
//   sixm.hex.show     something that lasts (Shown): begun, changed, or running already when somebody came near or joined
//   sixm.hex.end      it is over, and how
//   sixm.hex.struck   a ward took a blow
//   sixm.hex.refused  the asking player only: why nothing happened, and how long until it can
//   sixm.hex.own      the asking player only: its energy and its cooldowns
//
// Hurl is super strength (shared/power_moves.hpp) and hovering is flight, both in the hexlord's colour (Shown::aura).
//
// Positions are the server's frame, headings degrees clockwise from north, pitch positive up, metres and milliseconds.
// Pure data and rules, every platform (tests/hex_power_tests.cpp).
#include "power_moves.hpp"
#include "power_state.hpp"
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

namespace sixm::hex {
using power::BodyKind;
using power::Vec;

enum class Spell : std::uint8_t {
    none,
    bolt,
    ward,    ///< asked again while it is up: put away
    cage,
    gate,
    storm,   ///< lightning out of the sky round the point aimed at
    banish,  ///< a person of the street goes through a portal and is gone; never a player
    struck,  ///< never a power: the player's own game says what its ward took there (street people, a fall), Ask::amount
};
inline constexpr std::size_t spells = 6;  ///< that are powers: bolt to banish
inline constexpr std::array<std::string_view, spells + 2> spellNames{"none", "bolt", "ward", "cage", "gate", "storm", "banish", "struck"};
/// The bit of a grant (power::Power) a spell needs; 0: none has it.
inline constexpr std::uint16_t bitOf(Spell s) {
    constexpr std::uint16_t bits[]{0, power::bolt, power::ward, power::cage, power::gate, power::storm, power::banish, power::ward};
    return bits[std::size_t(s)];
}
inline constexpr std::size_t slotOf(Spell s) { return std::size_t(s) - 1; }  ///< in an array of `spells`; only for the powers

// ---- the numbers both sides use ----
inline constexpr float boltRangeM = 60.f, boltJumpM = 8.f, handM = .35f;  ///< handM: the hand above the body's origin
inline constexpr std::size_t boltHits = 3;                                ///< the one aimed at and two more
inline constexpr std::uint32_t boltLieMs = 1600, boltRestMs = 4000;       ///< a player is thrown down at most this often, however many bolts
inline constexpr std::array<float, boltHits> boltShare{1.f, .7f, .5f};    ///< of the damage, arc by arc
inline constexpr std::uint32_t wardMs = 10000, cageMs = 10000;
inline constexpr float wardRadiusM = 1.6f, cageRadiusM = 7.f, cageRangeM = 40.f, cageHeightM = 4.f;
inline constexpr std::size_t cageMost = 24;                               ///< people and cars one cage holds
inline constexpr float gateRangeM = 150.f, gateLeastM = 4.f;
/// A gate opens, the player's own game steps through it after gateStepMs and stands at the exit; the server takes the first
/// position it reports there (within gateExitM) for gatePassMs. Both ends are drawn for gateMs.
inline constexpr std::uint32_t gateStepMs = 350, gatePassMs = 5000, gateMs = 2500;
inline constexpr float gateExitM = 12.f;
/// One stroke out of the sky every stormEveryMs, at somebody inside or at a free spot.
inline constexpr std::uint32_t stormMs = 6000, stormEveryMs = 400;
inline constexpr float stormRadiusM = 10.f, stormRangeM = 60.f;
/// The portal opens round the person, who is gone after banishGoneMs; it is drawn for banishMs.
inline constexpr float banishRangeM = 40.f;
inline constexpr std::uint32_t banishGoneMs = 700, banishMs = 1400;
inline constexpr float viewM = 150.f;                                     ///< who is told
inline constexpr std::uint32_t defaultGlow = 0x2BE07A;

/// One pool for all of them. The player's game counts it as the server does; the server's word (sixm.hex.own) corrects it.
inline constexpr float energyMost = 100.f, energyPerS = 7.f;
inline constexpr float costOf(Spell s) {
    constexpr float points[]{0, 14, 30, 30, 25, 45, 20, 0};
    return points[std::size_t(s)];
}
/// From one to the next of the same kind. A ward's counts from its end.
inline constexpr std::uint32_t cooldownOf(Spell s) {
    constexpr std::uint32_t ms[]{0, 900, 8000, 14000, 3000, 15000, 3000, 0};
    return ms[std::size_t(s)];
}
class Energy {
  public:
    float at(std::uint64_t now) const { return now > at_ ? std::min(energyMost, left_ + float(double(now - at_) * energyPerS / 1000.)) : left_; }
    void set(float points, std::uint64_t now) { left_ = std::clamp(std::isfinite(points) ? points : 0.f, 0.f, energyMost), at_ = now; }
    /// `slack`: the server's, for a request that came early on an uneven line.
    bool take(float points, std::uint64_t now, float slack = 0) {
        const float have = at(now);
        if (have + slack < points) return false;
        set(have - points, now);
        return true;
    }

  private:
    float left_{energyMost};
    std::uint64_t at_{};
};

// ---- the glow: "RRGGBB" ----
inline std::optional<std::uint32_t> glowFrom(std::string_view s) {
    std::uint32_t v{};
    if (s.size() != 6) return std::nullopt;
    const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v, 16);
    return ec == std::errc{} && p == s.data() + s.size() ? std::optional(v) : std::nullopt;
}
inline std::string glowText(std::uint32_t v) {
    char s[8];
    std::snprintf(s, sizeof s, "%06X", unsigned(v & 0xFFFFFF));
    return s;
}

// ---- what a client asks ----
struct Ask {
    Spell spell{};
    std::uint32_t serial{};
    float x{}, y{}, z{};     ///< where the player stands
    float yaw{}, pitch{};    ///< the aim
    float tx{}, ty{}, tz{};  ///< what the middle of the screen is on: a wall, a body, the ground. The server may only shorten or refuse
    float amount{};          ///< struck: points of damage
};
inline constexpr float amountMost = 500.f;
inline bool valid(const Ask &a) {
    for (const float v : {a.x, a.y, a.tx, a.ty})
        if (!std::isfinite(v) || std::abs(v) >= 1e6f) return false;
    for (const float v : {a.z, a.tz})
        if (!std::isfinite(v) || std::abs(v) >= 1e5f) return false;
    return a.spell > Spell::none && a.spell <= Spell::struck && std::isfinite(a.yaw) && std::abs(a.yaw) <= 1e4f && std::isfinite(a.pitch) &&
           std::isfinite(a.amount) && a.amount >= 0 && a.amount <= amountMost;
}
inline constexpr std::string_view command = "hex-use ";
inline constexpr std::size_t commandWords = 12;
inline std::string askCommand(const Ask &a) {
    char s[240];
    std::snprintf(s, sizeof s, "hex-use %u %u %.2f %.2f %.2f %.1f %.1f %.2f %.2f %.2f %.0f", unsigned(a.spell), unsigned(a.serial), a.x, a.y, a.z, a.yaw,
                  a.pitch, a.tx, a.ty, a.tz, a.amount);
    return s;
}
/// The words of a hex-use command, the first being its name. Nothing for one that is not well formed.
inline std::optional<Ask> askFromWords(const std::vector<std::string> &w) {
    if (w.size() != commandWords || w[0] != "hex-use") return std::nullopt;
    const auto read = [&](const std::string &s, auto &out) {
        const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
        return ec == std::errc{} && p == s.data() + s.size();
    };
    std::uint32_t spell{};
    Ask a;
    if (!read(w[1], spell) || spell > std::uint32_t(Spell::struck) || !read(w[2], a.serial) || !read(w[3], a.x) || !read(w[4], a.y) || !read(w[5], a.z) ||
        !read(w[6], a.yaw) || !read(w[7], a.pitch) || !read(w[8], a.tx) || !read(w[9], a.ty) || !read(w[10], a.tz) || !read(w[11], a.amount))
        return std::nullopt;
    a.spell = Spell(spell);
    if (!valid(a)) return std::nullopt;
    a.yaw = std::remainder(a.yaw, 360.f);
    a.pitch = std::clamp(a.pitch, -89.f, 89.f);
    return a;
}

// ---- what the server tells ----
/// The same zigzag on every screen.
inline constexpr std::uint32_t seedOf(std::uint64_t id) { return std::uint32_t((id * 0x9E3779B97F4A7C15ull) >> 32); }

/// One body a bolt hit. `by`: the player whose game runs that body: it alone pushes it and takes the damage off it.
struct BoltHit {
    std::uint64_t entity{}, by{};
    BodyKind kind{};
    float x{}, y{}, z{};    ///< where the server had it
    float vx{}, vy{}, vz{};
    std::uint32_t ms{};     ///< how long it lies at least; 0: it keeps standing (a car, a player thrown down a moment ago)
    std::uint32_t damage{}; ///< a person's; a car's engine; a player's health is the server's own
};
struct Bolt {
    std::uint64_t id{}, actor{};
    std::uint64_t storm{};   ///< a stroke of that storm, straight down out of the sky; 0: from the actor's hand
    std::uint32_t serial{};  ///< the actor's own request
    std::uint32_t glow{};
    float x{}, y{}, z{};     ///< where the first arc ends when it hit nobody
    std::vector<BoltHit> hits;
};
/// Something that lasts. The same id again: it changed (a ward's share, a cage's members).
struct Shown {
    enum Kind : std::uint8_t {
        aura = 1,  ///< this player is a hexlord: the glow of hands, of what is lifted and of the hover. As long as it is one
        ward,      ///< round the actor, wherever it goes
        cage,      ///< x y z: the middle, on the ground
        gate,      ///< x y z yaw: where it was entered; tx ty tz: the exit
        storm,     ///< x y z: the middle, on the ground; its strokes come as Bolt
        banish,    ///< x y z: the person in members[0], who is gone after banishGoneMs
    };
    static constexpr std::uint8_t lastKind = banish;
    std::uint64_t id{}, actor{};
    Kind kind{};
    std::uint32_t serial{};           ///< the actor's own request
    std::uint32_t glow{};
    std::uint32_t sinceMs{}, leftMs{}; ///< leftMs 0: until it is ended (aura)
    float x{}, y{}, z{}, yaw{}, tx{}, ty{}, tz{};
    float radius{};
    float share{1};                   ///< a ward: what it can still take, 0-1
    /// A cage: who may not leave it. The game that runs one of them keeps it inside; nobody else is held.
    std::vector<std::uint64_t> members;
};
struct Ended {
    enum How : std::uint8_t {
        over = 1,  ///< its time was up
        broken,    ///< a ward that took all it could
        away,      ///< put away by its player
        gone,      ///< its hero died, left, is another hero now, or is too far from this viewer: just take it off
    };
    std::uint64_t id{}, actor{};
    Shown::Kind kind{};
    How how{};
};
/// A ward took a blow. x y z: where it came from.
struct Struck {
    std::uint64_t id{}, actor{};
    float x{}, y{}, z{}, share{};
};
struct Refused {
    std::uint32_t serial{};
    std::string why;         ///< too-soon, no-energy, too-far, nobody-there, safe-zone, hands-full, in-a-car, no-power...
    std::uint32_t leftMs{};  ///< too-soon, no-energy: until it can be asked again
};
struct Own {
    float energy{energyMost};                        ///< points, now
    std::array<std::uint32_t, spells> coolingMs{};   ///< until each can be asked again, by slotOf
};
}  // namespace sixm::hex
