#pragma once
// Shared world v1 (feature/shared-world-v1), the game module's pure rules for NPC fights, adopted robbery clerks and crew
// dispatch. No Windows or game headers: the game side is npc_host.inl (fights, clerks) and dispatch_host.inl (crew
// dispatch), the headless tests tests/shared_world_v1.cpp.
#include "../../shared/npc_combat_channel.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <set>
#include <vector>

namespace sixm::larp::fight {

/// 0.2.43 r3 review fix 3 (robbery clerks flickered as doubles): a read of the client's combat record fails whenever the
/// client writes it at that moment (the lock is tried, never waited for: observation_channel.hpp). The last good record
/// serves meanwhile; the record counts as gone (the local clerks come back) only after graceMs without a good read.
struct RecordGrace {
    static constexpr std::uint64_t graceMs = 2000;
    std::uint64_t lastGoodMs{};
    void good(std::uint64_t now) { lastGoodMs = now ? now : 1; }
    /// The last good record still serves at `now`.
    bool held(std::uint64_t now) const { return lastGoodMs && now >= lastGoodMs && now - lastGoodMs < graceMs; }
    void reset() { lastGoodMs = 0; }
};

/// A log line at most once per `everyMs`, with how many were held back meanwhile.
struct LogThrottle {
    std::uint64_t everyMs{30000}, nextMs{};
    unsigned held{};
    /// True when the line is to be written now; `skipped` is then how many were not written since the last one.
    bool due(std::uint64_t now, unsigned &skipped) {
        if (nextMs && now < nextMs) {
            ++held;
            return false;
        }
        skipped = held;
        held = 0;
        nextMs = now + everyMs;
        return true;
    }
};

/// What the owner's engine did to a ped, from the readings of one pass (-1 health: unknown). Kerosene's "killed" for
/// build 1.0.2.1 (health at most downHealth with a max above three times that) or the dead flag is dead; at most
/// woundedFraction of its max health is down (wounded, alive); a ragdoll is a ragdoll.
inline constexpr int downHealth = 20;
inline constexpr float woundedFraction = .25f;
inline std::uint8_t stateOf(int health, int maxHealth, bool deadFlag, bool ragdoll) {
    if (deadFlag || (health >= 0 && health <= downHealth && maxHealth > downHealth * 3)) return 4;  // npcb::dead
    if (health >= 0 && maxHealth > 0 && float(health) <= woundedFraction * float(maxHealth)) return 5;  // npcb::down
    if (ragdoll) return 6;  // npcb::ragdoll
    return 0;
}

/// The body state reported for one owned ped: a change is reported once it held for its dwell (a ragdoll that lasts a
/// frame is not news), dead at once and for good.
class BodyWatch {
  public:
    static constexpr std::uint64_t dwellMs = 300;
    // The 32-event ring can wrap in a pile-up. Retry a terminal state twice
    // while the same owner still sees a live server state. Death is final there.
    static constexpr std::uint64_t retryMs = 1000;
    int due(std::uint64_t grant, std::uint8_t server, std::uint8_t state, std::uint64_t nowMs, bool valid = true) {
        if (!grant) return -1;
        if (grant != grant_) {
            *this = {};
            grant_ = grant;
            // A new owner needs to report the end of a previous owner's fall.
            if (server == 5 || server == 6) reported_ = seen_ = server;
        }
        if (server == 4) confirmed_ = true;
        if (confirmed_) return -1;
        if (seen_ == 4) {
            if (attempts_ >= 3 || (attempts_ && nowMs - queuedAt_ < retryMs)) return -1;
            return 4;  // latch the death through failed pose reads
        }
        if (!valid && state != 4) return -1;
        if (state != seen_) seen_ = state, since_ = nowMs;
        if (state == reported_ || (state != 4 && nowMs - since_ < dwellMs)) return -1;
        return state;
    }
    // Only consume the transition after a complete event enters the ring.
    void queued(std::uint64_t nowMs) {
        reported_ = seen_;
        if (seen_ == 4) { ++attempts_; queuedAt_ = nowMs; }
    }
    std::uint8_t reported() const { return reported_; }

  private:
    std::uint8_t seen_{}, reported_{};
    std::uint64_t since_{}, grant_{}, queuedAt_{};
    unsigned attempts_{};
    bool confirmed_{};
};

/// Who killed an owned ped: the last one that damaged it within windowMs before it died (a forwarded hit names the
/// attacker's player entity; the local player's own damage names `self`). 0: unknown.
class Killer {
  public:
    static constexpr std::uint64_t windowMs = 5000;
    void damaged(std::uint64_t by, std::uint64_t nowMs) {
        if (by) last_ = by, at_ = nowMs ? nowMs : 1;
    }
    std::uint64_t at(std::uint64_t nowMs) const { return at_ && nowMs - at_ <= windowMs ? last_ : 0; }

  private:
    std::uint64_t last_{}, at_{};
};

/// Forwarded hits are applied once each, by serial (the client keeps the newest 16 in the record).
class HitInbox {
  public:
    template <class F> void take(const NpcCombatV1 &r, std::uint64_t epoch, F &&apply) {
        if (epoch != epoch_) epoch_ = epoch, applied_ = 0;
        if (r.hitSerial < applied_) applied_ = 0;  // the client started again
        std::vector<const NpcHitV1 *> fresh;
        for (std::uint32_t i = 0; i < r.hitCount && i < NpcCombatV1::hitCapacity; ++i)
            if (r.hits[i].serial > applied_) fresh.push_back(&r.hits[i]);
        std::sort(fresh.begin(), fresh.end(), [](const NpcHitV1 *a, const NpcHitV1 *b) { return a->serial < b->serial; });
        for (const auto *h : fresh) {
            apply(*h);
            applied_ = h->serial;
        }
    }

  private:
    std::uint64_t epoch_{};
    std::uint32_t applied_{};
};

/// One engage event per NPC copy at most every everyMs (aiming re-sends while the player keeps aiming at it).
class EngageGate {
  public:
    static constexpr std::uint64_t everyMs = 1000;
    bool allow(std::uint64_t entity, std::uint64_t nowMs) {
        auto &last = at_[entity];
        if (last && nowMs - last < everyMs) return false;
        last = nowMs ? nowMs : 1;
        return true;
    }
    void forget(std::uint64_t entity) { at_.erase(entity); }

  private:
    std::map<std::uint64_t, std::uint64_t> at_;
};

/// The robbery clerk the robber's game adopts: when its robbing flag rises at a site, the clerk is the ped the player
/// aims at (within aimReach) or else the nearest native ped within nearReach; one adoption per site until released.
inline constexpr float aimReach = 12.f, nearReach = 8.f;
struct ClerkCandidate {
    std::uint64_t id{};     ///< any handle value (tests: a number)
    float distance{};
    bool aimed{}, human{}, player{}, ours{};  ///< ours: a SixM ped (replica, NPC copy)
};
inline std::uint64_t pickClerk(const std::vector<ClerkCandidate> &list) {
    const ClerkCandidate *best = nullptr;
    for (const auto &c : list) {
        if (!c.human || c.player || c.ours) continue;
        if (c.aimed && c.distance <= aimReach) return c.id;
        if (c.distance <= nearReach && (!best || c.distance < best->distance)) best = &c;
    }
    return best ? best->id : 0;
}
/// A robbery can end without the player leaving the shop.
inline bool releaseClerk(std::uint32_t previous, std::uint32_t site, bool robbingBefore, bool robbingNow) {
    return previous && (previous != site || (robbingBefore && !robbingNow));
}
/// An approaching NPC can already talk or collide while its outfit loads.
/// Finish showing it before a nearby player gets into an interaction.
inline bool showForInteraction(float distance) {
    return distance >= 0.f && distance <= 6.f;
}
/// Never substitute a passer-by for the missing clerk, even at the same site.
inline constexpr float hideReach = 3.5f;
struct LocalPed {
    std::uint64_t id{};
    float distance{};
    bool sameModel{}, human{}, player{}, ours{};
};
inline std::uint64_t pickHidden(const std::vector<LocalPed> &list) {
    const LocalPed *best = nullptr;
    for (const auto &p : list) {
        if (!p.human || p.player || p.ours || !p.sameModel || !(p.distance >= 0.f && p.distance <= hideReach)) continue;
        if (!best || p.distance < best->distance) best = &p;
    }
    return best ? best->id : 0;
}


// ---- 0.2.43 merge (shared world v1 with the review fixes) ------------------------------------------------------------
/// Whether an NPC this game shows hears events (SET_BLOCKING_OF_NON_TEMPORARY_EVENTS), for NpcHost::witnesses. Review
/// fix 9 opens an owned NPC's ears while the local player commits a crime near it and closes them 10 s later; v1's
/// fighters (owned with NPC combat on, policy 2) must keep hearing (a closed window made a fighting NPC deaf), and the
/// store's own clerk this game adopted (bound) is the engine's (its robbery runs on its events): never touched.
enum class Ears : std::uint8_t { leave, deaf, hear };
inline Ears ears(bool bound, bool fighter, bool owner, bool windowOpen, bool inRange) {
    if (bound) return Ears::leave;
    if (fighter) return Ears::hear;
    return windowOpen && inRange && owner ? Ears::hear : Ears::deaf;
}
/// NpcHost::applyPolicy: the policy to apply now (0: none to apply; 1 protected; 2 fighter). An exposure (the local
/// player's hits on a copy, replicaFights) holds the policy of a copy only: a copy handed to this game in place while
/// exposed (the engage that claimed it) becomes a fighter at once (before, it stayed protected and reported no body).
inline std::uint8_t policyChange(std::uint8_t current, bool owner, bool combatOn, bool exposed) {
    const std::uint8_t want = owner && combatOn ? 2 : 1;
    if (want == current || (exposed && !owner)) return 0;
    return want;
}
/// An exposed copy's health while exposed, and what it gets back when the exposure ends (or it becomes this game's own):
/// the maximum and health it had before (an owner kept kExposedHealth, five times a pedestrian's, so it took five times
/// the shots to fall). `before` <= 0 (unread): the ped's own maximum stays as it is.
struct ExposureRestore {
    int maxHealth{}, health{};
};
inline ExposureRestore restoreAfterExposure(int maxBefore, int healthBefore) {
    if (maxBefore <= 0) return {};
    return {maxBefore, healthBefore > 0 ? std::min(healthBefore, maxBefore) : maxBefore};
}

/// The weapon a forwarded hit is applied with (0.2.43 final review #4): the hit's weapon hash comes from another
/// player's game through the server, so the game is never handed a hash it does not know. A weapon the game says is
/// valid (WEAPON::IS_WEAPON_VALID, `valid`) is used as it is; anything else is the game's unarmed weapon when that is
/// valid, else 0. Each hash is asked once (at most maxKnown remembered: a flood of new hashes cannot grow it).
class HitWeapon {
  public:
    static constexpr std::uint32_t unarmed = 0x5595784Fu;  ///< GTA VI's unarmed (server/starter_weapons.hpp)
    static constexpr std::size_t maxKnown = 64;
    template <class Valid> std::uint32_t pick(std::uint32_t weapon, Valid &&valid) {
        if (weapon && weapon != unarmed && known(weapon, valid)) return weapon;
        return known(unarmed, valid) ? unarmed : 0;
    }
    unsigned refused() const { return refused_; }

  private:
    template <class Valid> bool known(std::uint32_t weapon, Valid &&valid) {
        const auto it = known_.find(weapon);
        if (it != known_.end()) {
            if (!it->second && weapon != unarmed) ++refused_;
            return it->second;
        }
        const bool ok = valid(weapon);
        if (!ok && weapon != unarmed) ++refused_;
        if (known_.size() < maxKnown) known_[weapon] = ok;
        return ok;
    }
    std::map<std::uint32_t, bool> known_;
    unsigned refused_{};
};

}  // namespace sixm::larp::fight

namespace sixm::larp::dispatch {

/// joaat of a lower-cased name (the game's crime and speech names).
inline constexpr std::uint32_t joaat(const char *s) {
    std::uint32_t h = 0;
    for (; *s; ++s) {
        const char c = *s >= 'A' && *s <= 'Z' ? char(*s + 32) : *s;
        h += std::uint8_t(c);
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    h += h << 15;
    return h;
}

/// Crew dispatch on a wanted player's game (DISPATCH.md section 5, probes 3 and 5): each crew member's copy joins the
/// local wanted episode once per episode, a law report about each member at most every reportGapMs, and the game's
/// own dispatch is switched off once per incident while the server says so. Pure: the host does the natives.
class Episode {
  public:
    static constexpr std::uint64_t reportGapMs = 10000;
    struct Plan {
        std::vector<std::uint64_t> join;  ///< crew members to register with the local incident now
        std::uint64_t report{};           ///< one crew member to describe on the radio now (0: none)
        bool dispatchOff{};               ///< switch the local incident's dispatch off now
    };
    /// One pass. `stars`: the local player's own stars as its game shows them; `incident`: its wanted incident (-1 none).
    Plan step(int stars, std::int64_t incident, const std::vector<std::uint64_t> &crew, bool offWanted, std::uint64_t nowMs) {
        Plan p;
        if (stars <= 0) {  // the episode ended: everything again next time
            joined_.clear();
            reported_.clear();
            offFor_ = -1;
            return p;
        }
        for (const auto c : crew)
            if (c && !joined_.count(c)) p.join.push_back(c), joined_.insert(c);
        if (!lastReport_ || nowMs - lastReport_ >= reportGapMs)
            for (const auto c : crew)
                if (c && !reported_.count(c)) {
                    p.report = c;
                    reported_.insert(c);
                    lastReport_ = nowMs ? nowMs : 1;
                    break;
                }
        if (offWanted && incident >= 0 && incident != offFor_) p.dispatchOff = true, offFor_ = incident;
        return p;
    }

  private:
    std::set<std::uint64_t> joined_, reported_;
    std::uint64_t lastReport_{};
    std::int64_t offFor_{-1};
};

/// The guard rail of DISPATCH.md section 5 (0.2.43 final review #9): registering a crew copy with the local incident
/// (VI_RAISE_PLAYER_WANTED_LEVEL on the copy, _QUEUE_LAW_REPORT_CRIME naming it) must never change the local player's
/// own stars, which the client reports and the server makes real. arm() before the calls with the stars then; check()
/// right after them (any change is undone) and on every frame for watchMs after (a queued report can act later: a
/// rise above the armed stars is undone; a drop is the game's or the server's own and is left). When it had to undo,
/// the host switches the crew natives off for the session (tripped()).
class StarGuard {
  public:
    static constexpr std::uint64_t watchMs = 3000;
    void arm(int stars, std::uint64_t nowMs) {
        stars_ = stars;
        until_ = nowMs + watchMs;
        armed_ = true;
        immediate_ = true;
    }
    bool watching(std::uint64_t nowMs) const { return armed_ && nowMs <= until_; }
    /// The stars the local player must be put back to now, or -1 (nothing to undo). `stars` < 0: not read (nothing).
    int check(int stars, std::uint64_t nowMs) {
        if (!armed_ || stars < 0) return -1;
        if (nowMs > until_) { armed_ = false; return -1; }
        const bool first = immediate_;
        immediate_ = false;
        if (stars == stars_ || (!first && stars < stars_)) return -1;
        tripped_ = true;
        ++undone_;
        return stars_;
    }
    bool tripped() const { return tripped_; }
    unsigned undone() const { return undone_; }

  private:
    int stars_{};
    std::uint64_t until_{};
    bool armed_{}, immediate_{}, tripped_{};
    unsigned undone_{};
};

/// 0.2.43 r3 review fix 6: how the guard rail puts the local stars back. VI_RAISE_PLAYER_WANTED_LEVEL only raises, so a
/// crew native that raised them was never undone: higher than `back` (or `back` 0) -> CLEAR_PLAYER_WANTED_LEVEL first, then
/// the raise to `back` when it is above 0; lower -> the raise alone.
struct StarRestore {
    bool clear{};
    int raiseTo{};  ///< 0: no raise
};
inline StarRestore restoreStars(int now, int back) {
    StarRestore r;
    if (back < 0 || now == back) return r;
    r.clear = now < 0 || now > back;  // unknown or too high: clear first (a raise alone cannot lower them)
    r.raiseTo = back > 0 ? back : 0;
    return r;
}

/// Who switches the game's own police dispatch: CombatHost::dispatchOff alone (it also puts it back on). Off while the
/// server's police serve this player, by either sign: the strict population gate with server police (review fix 6), or
/// the server's crew notice (police.crew dispatch_off, [population.police] native_dispatch_off). Before the merge
/// DispatchHost switched it off once per incident on its own and never back on, so a player could be left without any
/// police when the server's stopped serving (and the two hosts fought over one switch).
inline bool serverPoliceServe(bool strictGate, bool serverPolice, bool crewDispatchOff) {
    return (strictGate && serverPolice) || crewDispatchOff;
}

}  // namespace sixm::larp::dispatch
