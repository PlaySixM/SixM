#pragma once
// Player states (0.2.44): what a player's body does beyond its position, gait, jumps (tag 4), weapons (tag 12) and cars
// (tag 17). The owner's game reads its own player each tick (adapters/larp/player_state_host.inl), the client sends the
// state on its movement intents (TLV tag 19), the server checks it and forwards it with that player's enter and pose
// records (server/player_states.hpp), and every viewer's game reproduces it on the replica: plays the same scenario,
// ragdolls it, lays it down dead, attaches a carried player to its carrier.
//
// One posture at a time (the body's base state) plus a few flags, a serial that changes with each new episode (a new
// ragdoll, another scenario) so a viewer starts it again, and how long it has lasted (a late joiner does not replay a fall
// that ended long ago). A paired interaction (carry, drag, hostage, hug, any attachment of one player to another) is a
// link to the other player: the holder sends where the held body sits in its own frame; the held player sends whom it
// is held by. Viewers attach the held body only when both agree, or when the held player cannot resist (ragdoll, downed,
// dead): a player is never carried off by someone else's claim alone (pairAgreed below).
//
// Pure data and rules, every platform (tests/player_states.cpp).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>

namespace sixm {

struct PlayerState {
    enum Posture : std::uint8_t {
        normal = 0,       ///< standing, walking, running (the gait comes from the pose track)
        crouch = 1,       ///< crouched / stealth movement
        cover = 2,        ///< in cover (reserved: GTA VI 1.0.2.1 has no working cover read, so 0.2.44 never sends it)
        ragdoll = 3,      ///< limp physics: a fall, a hit, an explosion, a car
        gettingUp = 4,    ///< standing up again after a ragdoll
        downed = 5,       ///< knocked down and helpless, alive
        dead = 6,         ///< dead, until the respawn
        swimming = 7,
        diving = 8,       ///< under water
        climbing = 9,     ///< climbing a wall or a ledge
        vaulting = 10,
        ladder = 11,
        falling = 12,     ///< in the air without a jump (off a roof, out of a car)
        skydiving = 13,   ///< free fall
        parachuting = 14, ///< canopy open
        scenario = 15,    ///< playing a scenario (an emote, sitting, lying, leaning): `arg` is its hash, 0 unknown
        prone = 16,       ///< reserved: GTA VI 1.0.2.1 has no prone
    };
    static constexpr std::uint8_t maxPosture = prone;
    enum Flag : std::uint8_t {
        phone = 1,      ///< the phone is out
        enterIntro = 2, ///< scenario: it was started with its intro (sitting down, lighting up), viewers play it too
        coverRight = 4, ///< cover: facing right along the cover
        upperBody = 8,  ///< scenario: upper body only (the legs keep walking)
    };
    static constexpr std::uint8_t knownFlags = 15;
    enum LinkRole : std::uint8_t { none = 0, holding = 1, heldBy = 2 };
    enum LinkKind : std::uint8_t { attached = 0, carry = 1, drag = 2, hostage = 3, hug = 4 };
    static constexpr std::uint8_t maxLinkKind = hug;
    static constexpr float maxLinkOffsetM = 3.f;  ///< a held body sits within this of its holder's root

    std::uint8_t posture{};
    std::uint8_t flags{};
    std::uint16_t serial{};      ///< changes with each new episode (posture or scenario); wraps
    std::uint32_t arg{};         ///< scenario: the scenario hash; parachuting: the game's parachute state; else 0
    std::uint32_t elapsedMs{};   ///< how long the posture has lasted when this record was written (the server adds its age)
    std::uint64_t link{};        ///< the other player's entity (wire), 0 none
    std::uint8_t linkRole{};     ///< LinkRole
    std::uint8_t linkKind{};     ///< LinkKind
    std::int16_t offset[3]{};    ///< holding: the held body's root in the holder's frame (x right, y forward, z up), cm
    std::int16_t rotation[3]{};  ///< holding: the held body's pitch, roll, yaw relative to the holder, 360/65536 degrees

    bool operator==(const PlayerState &o) const {
        return posture == o.posture && flags == o.flags && serial == o.serial && arg == o.arg && link == o.link &&
               linkRole == o.linkRole && linkKind == o.linkKind && offset[0] == o.offset[0] && offset[1] == o.offset[1] &&
               offset[2] == o.offset[2] && rotation[0] == o.rotation[0] && rotation[1] == o.rotation[1] &&
               rotation[2] == o.rotation[2];  // elapsedMs is the record's age, not the state
    }
    bool has(Flag f) const { return (flags & f) != 0; }
    /// The default state: a viewer needs no record for it.
    bool plain() const { return posture == normal && !flags && !linkRole; }
    /// What the protocol accepts.
    bool valid() const {
        if (posture > maxPosture || (flags & ~knownFlags) || linkRole > heldBy || linkKind > maxLinkKind) return false;
        if (!linkRole && (link || linkKind)) return false;
        if (linkRole && !link) return false;
        if (linkRole != holding)
            for (int i = 0; i < 3; ++i)
                if (offset[i] || rotation[i]) return false;
        if (linkRole == holding &&
            std::hypot(float(offset[0]), float(offset[1]), float(offset[2])) > maxLinkOffsetM * 100.f + 1.f)
            return false;
        return true;
    }
    /// Postures in which a player cannot resist being picked up.
    static bool helpless(std::uint8_t p) { return p == ragdoll || p == downed || p == dead; }
    /// Postures that last only a moment: a viewer that hears of one late does not start it.
    static bool transient(std::uint8_t p) { return p == gettingUp || p == climbing || p == vaulting; }
    /// How late a transient posture may still be started on a replica.
    static constexpr std::uint32_t transientMs = 1500;
    /// Postures in which the replica's movement driver holds off (the pose comes from the game's own physics or the
    /// scenario, not from walking it to the server's position).
    static bool holdsReplica(std::uint8_t p) {
        return p == ragdoll || p == gettingUp || p == downed || p == dead || p == scenario || p == climbing || p == vaulting ||
               p == ladder;
    }
};
inline constexpr std::uint8_t playerStateTag = 19;
inline constexpr std::size_t playerStateBytes = 34;  ///< u8 posture, u8 flags, u16 serial, u32 arg, u32 elapsed, u64 link,
                                                     ///< u8 role, u8 kind, 3 x i16 offset, 3 x i16 rotation

namespace pstate {
/// Metres -> the wire's centimetres (clamped to +-maxLinkOffsetM).
inline std::int16_t cm(float metres) {
    if (!std::isfinite(metres)) return 0;
    const float m = std::clamp(metres, -PlayerState::maxLinkOffsetM, PlayerState::maxLinkOffsetM);
    return static_cast<std::int16_t>(std::lround(m * 100.f));
}
inline float metres(std::int16_t cm) { return float(cm) / 100.f; }
/// Degrees (any) -> the wire's angle (360/65536 degrees, wrapped to -180..180).
inline std::int16_t angle(float degrees) {
    if (!std::isfinite(degrees)) return 0;
    const float a = std::remainder(degrees, 360.f);
    return static_cast<std::int16_t>(std::clamp(std::lround(a * (32768.f / 180.f)), -32768l, 32767l));
}
inline float degrees(std::int16_t a) { return float(a) * (180.f / 32768.f); }
/// Whether viewers attach `held` to `holder`: the holder holds that entity, and the held player either says it is held
/// by that holder or cannot resist (helpless). `holderEntity`/`heldEntity`: their wire entities.
inline bool pairAgreed(const PlayerState &holder, std::uint64_t holderEntity, const PlayerState &held, std::uint64_t heldEntity) {
    if (holder.linkRole != PlayerState::holding || holder.link != heldEntity || !heldEntity || !holderEntity) return false;
    if (held.linkRole == PlayerState::heldBy) return held.link == holderEntity;
    if (held.linkRole == PlayerState::holding) return false;  // holding someone itself: never carried at the same time
    return PlayerState::helpless(held.posture);
}
/// The held player's own game: whether it lets the remote holder carry the local player now. `accepted`: it already
/// did (it reports heldBy that holder): it stays held while the holder holds it. Otherwise only while helpless.
inline bool acceptHold(const PlayerState &holder, std::uint64_t holderEntity, std::uint64_t selfEntity, std::uint8_t selfPosture,
                       bool accepted) {
    if (holder.linkRole != PlayerState::holding || holder.link != selfEntity || !selfEntity || !holderEntity) return false;
    return accepted || PlayerState::helpless(selfPosture);
}
/// The age a forwarded state carries: its age at the sender plus how long the server has had it (saturating).
inline std::uint32_t aged(std::uint32_t elapsedMs, std::uint64_t heldMs) {
    const std::uint64_t sum = std::uint64_t(elapsedMs) + heldMs;
    return sum > 0xFFFFFFFFull ? 0xFFFFFFFFu : std::uint32_t(sum);
}
/// A viewer starts this state on a replica: not a transient posture heard of too late.
inline bool startable(const PlayerState &s) {
    return !PlayerState::transient(s.posture) || s.elapsedMs <= PlayerState::transientMs;
}
/// The sender's cadence (client side): a changed state at once; while not plain, again every refreshMs (a record the
/// network replaces loses nothing for long); nothing while the game has no fresh reading (the server keeps the last one:
/// a player whose game fades out while dead stays dead for everyone).
class Reports {
  public:
    static constexpr std::uint64_t refreshMs = 1000;
    /// `current`: the game's reading now (nullopt: none fresh); `sinceMs`: when its posture began (same clock as nowMs).
    std::optional<PlayerState> next(const std::optional<PlayerState> &current, std::uint64_t sinceMs, std::uint64_t nowMs) {
        if (!current || !current->valid()) return std::nullopt;
        PlayerState s = *current;
        s.elapsedMs = nowMs >= sinceMs ? std::uint32_t(std::min<std::uint64_t>(nowMs - sinceMs, 0xFFFFFFFFull)) : 0u;
        const bool changed = !sent_ || !(s == last_);
        if (!changed && (s.plain() || nowMs - sentAt_ < refreshMs)) return std::nullopt;
        last_ = s;
        sent_ = true;
        sentAt_ = nowMs;
        return s;
    }
    void reset() { *this = Reports{}; }
    const PlayerState &last() const { return last_; }

  private:
    PlayerState last_{};
    bool sent_{};
    std::uint64_t sentAt_{};
};
/// Short names for logs.
inline const char *postureName(std::uint8_t p) {
    static const char *const names[] = {"normal",  "crouch",   "cover",    "ragdoll", "getting_up", "downed",
                                        "dead",    "swimming", "diving",   "climbing", "vaulting",  "ladder",
                                        "falling", "skydiving", "parachuting", "scenario", "prone"};
    return p <= PlayerState::maxPosture ? names[p] : "unknown";
}
}  // namespace pstate
}  // namespace sixm
