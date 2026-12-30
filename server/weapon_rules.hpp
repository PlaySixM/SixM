#pragma once
// Weapon sync on the server (0.2.43). Pure logic: no MSix types, no
// clocks, no I/O, so the rules are unit-tested on their own (tests/weapon_tests.cpp). server/main.cpp owns a Track per
// player (on its world marker), feeds it the states its client sends on intents (TLV tag 12) and forwards the checked
// state with enter and pose records to viewers that negotiated weaponCapability. server/combat.cpp cross-checks
// "combat-hit" against it ([combat] weapon_checks; log only in 0.2.43).
//
// Server authority (goy-anticheat/DESIGN.md 4.1 H3): a client only says what its game holds and does. The server never
// forwards more than it checked: unknown flag bits are refused by the codec, a dead, protected or other-instance player
// is shown holstered, a denied weapon is shown holstered, and shots above [weapons] max_shots_per_second are not
// forwarded. No effect is relayed: every viewer makes its own from this state, and damage stays on "combat-hit".
#include "shared/weapon_state.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>

namespace sixm::weapons {

/// [combat] weapon_checks: the hit cross-check against the weapon state. 0.2.43 runs "log" only: "enforce" waits until the
/// minimum client release has weaponCapability (a server configured so is told and logs instead).
enum class CheckMode { off, log, enforce };

struct Config {
    bool enabled = true;                 ///< [weapons] enabled: weaponCapability is granted
    bool allowAny = true;                ///< [weapons] allowed = "any" (true) or a list of hashes (allowed)
    std::set<std::uint32_t> allowed;     ///< with allowAny false: the weapons shown
    std::set<std::uint32_t> deny;        ///< [weapons] deny: shown holstered and logged
    int maxShotsPerSecond = 20;          ///< [weapons] max_shots_per_second: shots above it are not forwarded (logged)
    unsigned freshMs = 1000;             ///< a state this recent counts as the player's current one (hit checks)
    CheckMode checks = CheckMode::log;   ///< [combat] weapon_checks
    float aimConeDeg = 45.f;             ///< [combat] aim_cone_deg: a firearm hit within this of the aim direction
    std::map<std::uint32_t, int> pellets;///< [weapons.pellets] hash -> projectiles per shot (shotguns); default 1
    int pelletsOf(std::uint32_t weapon) const {
        const auto it = pellets.find(weapon);
        return it == pellets.end() ? 1 : std::max(1, it->second);
    }
    bool shown(std::uint32_t weapon) const {
        if (!weapon) return true;
        if (deny.contains(weapon)) return false;
        return allowAny || allowed.contains(weapon);
    }
};

/// One player's weapon state on the server.
struct Track {
    bool seen{};               ///< a state was received
    WeaponState received{};    ///< the last state its client sent (its own counters)
    WeaponState shown{};       ///< the checked state (the server's counters): what viewers get
    std::uint64_t receivedMs{}, changedMs{};
    double tokens{};           ///< fire-rate bucket
    std::uint64_t tokensAt{};
    std::uint64_t shotsTotal{};///< accepted shots on this marker (only grows; the connection keeps its own total for hits)
    std::uint32_t previousWeapon{};
    std::uint64_t previousUntil{};  ///< the weapon before the last change still counts for hits until then
    std::uint64_t aimTarget{};      ///< "weapon-aim": the entity it aims at (0 none), checked against its view
    std::uint64_t clampedShots{}, deniedStates{};
    std::uint64_t shotMs{}, aimMs{};  ///< when a state last brought a shot / last said it was aiming (crime witnesses)
};

struct Accepted {
    bool changed{};            ///< the shown state changed (shape or counters)
    unsigned granted{};        ///< shots forwarded (the hit cross-check's budget grows by these)
    unsigned clamped{};        ///< shots not forwarded (above the fire rate): a weapon_fire_rate signal
    bool denied{};             ///< the weapon is denied: shown holstered
};

/// A state from the player's client (already shape-checked by the codec). `now`: server ms.
inline Accepted accept(const Config &c, Track &t, const WeaponState &in, std::uint64_t now) {
    Accepted a;
    const WeaponState before = t.shown;
    const int rate = std::max(1, c.maxShotsPerSecond);
    if (!t.seen) {
        // The first state sets the baselines: its counters are not shots made here.
        t.seen = true;
        t.received = in;
        t.shown.shots = in.shots;
        t.shown.reloads = in.reloads;
        t.tokens = rate;
        t.tokensAt = now;
    }
    // Fire rate: a bucket of `rate` shots that refills continuously and holds one second.
    t.tokens = std::min<double>(rate, t.tokens + double(now - std::min(now, t.tokensAt)) * rate / 1000.0);
    t.tokensAt = std::max(now, t.tokensAt);
    const unsigned shots = weapon::counterDelta(t.received.shots, in.shots);
    const unsigned granted = std::min<unsigned>(shots, unsigned(std::max(0.0, std::floor(t.tokens))));
    t.tokens -= granted;
    a.clamped = shots - granted;
    t.clampedShots += a.clamped;
    const unsigned reloads = std::min(weapon::counterDelta(t.received.reloads, in.reloads), 2u);
    t.received = in;
    t.receivedMs = now;
    if (shots) t.shotMs = std::max<std::uint64_t>(now, 1);
    if (in.flags & WeaponState::aiming) t.aimMs = std::max<std::uint64_t>(now, 1);

    a.denied = !c.shown(in.weapon);
    WeaponState next = in;
    next.shots = std::uint8_t(t.shown.shots + (a.denied ? 0u : granted));
    next.reloads = std::uint8_t(t.shown.reloads + (a.denied ? 0u : reloads));
    if (!a.denied) {
        t.shotsTotal += granted;
        a.granted = granted;
    }
    if (a.denied) {
        ++t.deniedStates;
        next.weapon = 0;
        next.flags = 0;
        next.aimYaw = 0;
        next.aimPitch = 0;
        next.aimDistDm = 0;
    }
    // aimTarget is kept until "weapon-aim 0 0": the command and the intents travel apart, and forViewer() uses it only
    // while the shown state has aimsAtPlayer.
    if (before.weapon && next.weapon != before.weapon) {
        t.previousWeapon = before.weapon;
        t.previousUntil = now + c.freshMs;
    }
    t.shown = next;
    a.changed = !(next == before);
    if (a.changed) t.changedMs = now;
    return a;
}

/// What the server knows of the player whose state is shown.
struct Subject {
    bool alive = true;
    bool protectedNow = false;  ///< spawn or teleport protection: no player damage either way
    bool inVehicle = false;     ///< seated in a vehicle the server knows
};

/// The state viewers are shown: holstered (flags 0, no aim; weapon and counters kept, so nothing replays later) while
/// the player is dead or protected; no aim from a vehicle (v1).
inline WeaponState presented(const Track &t, const Subject &s) {
    WeaponState out = t.shown;
    if (!s.alive || s.protectedNow) {
        out.flags = 0;
        out.aimYaw = 0;
        out.aimPitch = 0;
        out.aimDistDm = 0;
        return out;
    }
    if (s.inVehicle || out.has(WeaponState::inVehicle)) {
        out.flags = std::uint8_t((out.flags | WeaponState::inVehicle) & ~(WeaponState::aiming | WeaponState::aimsAtPlayer));
        out.aimYaw = 0;
        out.aimPitch = 0;
        out.aimDistDm = 0;
    }
    return out;
}

/// Whether a record to a viewer carries the state: on enter, while drawn or aiming, while shown otherwise than sent, and
/// for a second after a change.
/// Otherwise the viewer keeps the last state it was sent.
inline bool due(const Track &t, const WeaponState &shown, bool enter, std::uint64_t now) {
    if (!t.seen) return false;
    if (enter) return true;
    if (shown.flags & (WeaponState::drawn | WeaponState::aiming)) return true;
    // Shown otherwise than sent (dead, protected, in a vehicle): every record says so, the player's client may not send a
    // change for it.
    if (!(shown == t.shown)) return true;
    return t.changedMs && now >= t.changedMs && now - t.changedMs <= 1000;
}

/// "Aims at a player" for one viewer: kept (distance 0) only on the record to the viewer it aims at, whose replica of
/// the shooter then aims at the viewer's own character. Every other viewer is given the distance to that player instead
/// (`targetDistM`, the server's positions), or none when the target is not known.
inline WeaponState forViewer(WeaponState s, std::uint64_t viewerEntity, std::uint64_t aimTarget, std::optional<float> targetDistM) {
    if (!s.has(WeaponState::aimsAtPlayer)) return s;
    if (aimTarget && aimTarget == viewerEntity) {
        s.aimDistDm = 0;
        return s;
    }
    s.flags = std::uint8_t(s.flags & ~WeaponState::aimsAtPlayer);
    s.aimDistDm = aimTarget && targetDistM ? weapon::distToWire(*targetDistM) : 0;
    return s;
}

/// The state on one enter or pose record to one viewer, or nothing: viewers that did not negotiate weaponCapability
/// (older clients) never get one, a player that never sent a state has none, and otherwise WEAPONS.md 3b's rates apply.
/// `targetDistM`: the distance from the shooter to the player it aims at ("weapon-aim"), when known.
inline std::optional<WeaponState> forRecord(const Track &t, const Subject &s, bool viewerCapable, bool enter, std::uint64_t viewerEntity,
                                            std::optional<float> targetDistM, std::uint64_t now) {
    if (!viewerCapable || !t.seen) return std::nullopt;
    const WeaponState shown = presented(t, s);
    if (!due(t, shown, enter, now)) return std::nullopt;
    return forViewer(shown, viewerEntity, t.aimTarget, targetDistM);
}

// ---- Hit cross-check (step 7; [combat] weapon_checks) --------------------------------------------------------------

/// The attacker's weapon state as combat sees it (server/main.cpp fills it from the Track).
struct Evidence {
    bool capable = false;         ///< the attacker's client negotiated weaponCapability and sent a state
    std::uint64_t receivedMs = 0; ///< when its last state arrived
    std::uint32_t weapon = 0, previousWeapon = 0;
    std::uint64_t previousUntil = 0;
    std::uint64_t shotsTotal = 0; ///< accepted shots of the connection (only grows; survives a death's new marker)
    std::uint8_t flags = 0;
    float aimYawDeg = 0;          ///< server frame, clockwise from +Y
    std::uint64_t lastShotMs = 0; ///< Track::shotMs (crime witnesses: firing, not just holding a gun)
    std::uint64_t lastAimMs = 0;  ///< Track::aimMs
};

/// The cross-check of one firearm hit report: "" passes; otherwise the stable word of the first check it fails.
///   weapon_mismatch:  the reported weapon is not the one in hand now or within freshMs of a change;
///   hit_without_shot: more hits than shots made since the last accepted hit (x pellets), plus one shot of slack for an
///                     intent that arrives after the hit report (both ride the same connection, but the hit is reliable
///                     and the intent can be replaced before it is sent);
///   aim_cone:         a fresh aiming state points more than aimConeDeg away from the victim.
/// Players without the capability are not checked (old clients still deal damage).
class ShotLedger {
  public:
    static constexpr std::uint64_t shotSlack = 1;
    std::string check(const Config &c, const std::string &attacker, const Evidence &e, std::uint32_t weapon, int hits, float dx, float dy,
                      std::uint64_t now) const {
        if (c.checks == CheckMode::off || !e.capable) return {};
        if (weapon != e.weapon && !(weapon && weapon == e.previousWeapon && now <= e.previousUntil)) return "weapon_mismatch";
        const std::uint64_t used = chargedOf(attacker);
        const std::uint64_t available = e.shotsTotal > used ? e.shotsTotal - used : 0;
        if (std::uint64_t(std::max(hits, 0)) > (available + shotSlack) * std::uint64_t(c.pelletsOf(weapon))) return "hit_without_shot";
        const bool fresh = e.receivedMs && now >= e.receivedMs && now - e.receivedMs <= c.freshMs;
        if (fresh && (e.flags & WeaponState::aiming) && !(e.flags & WeaponState::inVehicle) && std::hypot(dx, dy) > 2.f) {
            const auto aim = weapon::direction(e.aimYawDeg, 0);
            const float flat = std::hypot(dx, dy);
            if (aim.x * dx + aim.y * dy < flat * std::cos(c.aimConeDeg * 3.14159265f / 180.f)) return "aim_cone";
        }
        return {};
    }
    /// An accepted firearm hit uses up its shots (whether or not the check passed: the next report is judged on its own).
    void charge(const Config &c, const std::string &attacker, const Evidence &e, std::uint32_t weapon, int hits) {
        if (!e.capable || hits <= 0) return;
        const int per = c.pelletsOf(weapon);
        auto &used = charged_[attacker];
        used = std::min(e.shotsTotal, used + std::uint64_t((hits + per - 1) / per));
    }
    void forget(const std::string &attacker) { charged_.erase(attacker); }
    std::uint64_t chargedOf(const std::string &attacker) const {
        const auto it = charged_.find(attacker);
        return it == charged_.end() ? 0 : it->second;
    }

  private:
    std::map<std::string, std::uint64_t> charged_;
};

inline const char *modeName(CheckMode m) { return m == CheckMode::off ? "off" : m == CheckMode::log ? "log" : "enforce"; }

}  // namespace sixm::weapons
