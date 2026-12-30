#pragma once
// Contact between players (0.2.43 fix, two-client test 2026-12-18 and decision): between online players only
// ordinary punches and kicks. No takedown, stealth kill, chokehold, grab, stomp, finisher or knockout on another player,
// and running or jumping into another player never pushes, knocks over or ragdolls them, on either screen. NPCs keep the
// game's full melee. [combat] players_takedowns / players_push (gameplay.toml, default false) let a server allow them.
//
// Why: another player is a replica ped in each game, which the game treats as an NPC. A takedown on it is a paired move
// the attacker's game plays alone (the victim's game never hears of it: the victim stood still while the server took
// its health per landed "punch", and only the death showed the strangle), and a bump or a knockout ragdolls the replica
// on one screen while its owner stands on the other. What the game module does (player_contact_host.inl):
//   * on every replica (each game, every refreshMs, and at once for a new ped): the config flags that keep takedowns,
//     lethal melee, grapples and knockouts off a ped (kNoTakedownFlags), and the ragdoll blocking bits for a player's
//     impact and bumps and for melee (kReplicaBlocking), plus SET_PED_CAN_RAGDOLL_FROM_PLAYER_IMPACT false;
//   * on the local player (while connected): the bump bits (kLocalBlocking): a replica running into the player does not
//     knock it over. Bullets, explosions, vehicles, fire and falls are untouched (their bits are never set);
//   * a guard: when a paired move starts anyway (a replica being stealth-killed or grappled by the local player), the
//     local player's and the replica's tasks are cleared at once, before the move hurts anyone (PairedGuard);
//   * the victim's side of an ordinary punch: the server tells the victim ("player.struck" after an accepted melee hit)
//     and its game plays a flinch towards the attacker and a pain sound on its own player (StruckReactions).
// Damage stays the server's (server/combat.cpp, combat_rules.hpp): nothing here changes a health.
//
// Pure rules, every platform (tests/combat_tests.cpp "player-contact").
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <map>
#include <optional>

namespace sixm::larp::contact {

struct Rules {
    bool takedowns{};  ///< paired melee on another player is allowed
    bool push{};       ///< bumps and melee may ragdoll another player
    bool operator==(const Rules &) const = default;
    bool blocksAnything() const { return !takedowns || !push; }
};
/// The combat flags' permission bits (PresentationRecord::playersTakedowns / playersPush): a server allows a move between
/// players only by saying so; one that never says (an older server, combat off) gets neither.
inline Rules rulesOf(std::uint32_t combatFlags, std::uint32_t takedownsBit, std::uint32_t pushBit) {
    return Rules{(combatFlags & takedownsBit) != 0, (combatFlags & pushBit) != 0};
}

// ePedScriptConfigFlags of 1.0.2.1 (IN-GAME CHECK:
// which side of a paired move reads each one: they are set on the victim's replica, which is never player-controlled,
// so a flag that turns out to be the attacker's side costs nothing there).
inline constexpr int kNoTakedownFlags[] = {
    273,  // PCF_DisableAllMeleeTakedowns
    272,  // PCF_DisableLethalMeleeActions (finishers, stomps)
    131,  // PCF_DisableGrappleByPlayer (chokeholds, grabs)
    132,  // PCF_DisableGrappleByAi
    242,  // PCF_DisableMeleeKnockout (the one-punch knockout ragdolls the replica on one screen)
};
inline constexpr int kMinorContactFlag = 94;  // PCF_ActivateRagdollFromMinorPlayerContact: kept false while push is off
// Ragdoll blocking bits (RBF_*: the 1.0.2.1 mask has GTA V's bits 0..17).
inline constexpr std::uint32_t rbfPlayerImpact = 1u << 4, rbfMelee = 1u << 7, rbfPlayerBump = 1u << 13,
                               rbfPlayerRagdollBump = 1u << 14, rbfPedRagdollBump = 1u << 15;
/// Never: bullets (0), vehicles (1), fire (2), electrocution (3), explosions (5), objects (6), falls (9), water (10, 11).
inline constexpr std::uint32_t kKeptCauses = (1u << 0) | (1u << 1) | (1u << 2) | (1u << 3) | (1u << 5) | (1u << 6) | (1u << 9) |
                                             (1u << 10) | (1u << 11);
inline constexpr std::uint32_t kReplicaBlocking = rbfPlayerImpact | rbfMelee | rbfPlayerBump | rbfPlayerRagdollBump | rbfPedRagdollBump;
/// The local player keeps melee knockdowns (an NPC's punch is the game's) and loses only the bumps.
inline constexpr std::uint32_t kLocalBlocking = rbfPlayerBump | rbfPlayerRagdollBump | rbfPedRagdollBump;
static_assert((kReplicaBlocking & kKeptCauses) == 0 && (kLocalBlocking & kKeptCauses) == 0);

/// What to write on a replica: the rules to apply, and the rules it had (nullopt: none applied yet, nothing to undo).
struct ReplicaStep {
    Rules want{};
    std::optional<Rules> had;
    /// Takedown flags to set (true) or clear (false); nullopt: leave them.
    std::optional<bool> takedownFlags() const {
        if (!want.takedowns) return true;
        if (had && !had->takedowns) return false;
        return std::nullopt;
    }
    /// Push blocking to set (true) or clear (false); nullopt: leave it.
    std::optional<bool> pushBlocking() const {
        if (!want.push) return true;
        if (had && !had->push) return false;
        return std::nullopt;
    }
};

/// Which replicas need the rules written: a ped seen for the first time, another ped for the same player (the replica was
/// created again), a change of rules, and again every refreshMs (a body swap or ViceHook's replica policy may reset a
/// ped's flags). Entities not seen for forgetMs are forgotten.
class ReplicaBook {
  public:
    static constexpr std::uint64_t refreshMs = 2000, forgetMs = 10000;
    std::optional<ReplicaStep> due(std::uint64_t entity, std::uint64_t pedKey, const Rules &rules, std::uint64_t now) {
        auto it = book_.find(entity);
        if (it == book_.end()) {
            if (!rules.blocksAnything()) return std::nullopt;  // nothing to write on a replica the rules leave alone
            return ReplicaStep{rules, std::nullopt};
        }
        Entry &e = it->second;
        e.seen = now;
        if (e.pedKey != pedKey) return ReplicaStep{rules, std::nullopt};  // a new ped: the old one's flags went with it
        if (!(e.rules == rules)) return ReplicaStep{rules, e.rules};
        if (!rules.blocksAnything() || now - e.at < refreshMs) return std::nullopt;
        return ReplicaStep{rules, e.rules};
    }
    void applied(std::uint64_t entity, std::uint64_t pedKey, const Rules &rules, std::uint64_t now) {
        book_[entity] = Entry{pedKey, rules, now, now};
    }
    void sweep(std::uint64_t now) {
        for (auto it = book_.begin(); it != book_.end();)
            it = now - it->second.seen > forgetMs ? book_.erase(it) : std::next(it);
    }
    void clear() { book_.clear(); }
    std::size_t size() const { return book_.size(); }

  private:
    struct Entry {
        std::uint64_t pedKey{};
        Rules rules{};
        std::uint64_t at{}, seen{};
    };
    std::map<std::uint64_t, Entry> book_;
};

/// The local player's bump blocking: set while connected with push off (again every refreshMs and on a new ped), cleared
/// once when that ends on the ped it was set on (left the session, the server allows pushes).
class LocalGuard {
  public:
    static constexpr std::uint64_t refreshMs = 1000;
    enum class Step { none, set, clear };
    /// `pedKey`: the local player's ped (0 none); `want`: blocking wanted now. `clearKey` names the ped to clear.
    Step next(std::uint64_t pedKey, bool want, std::uint64_t now, std::uint64_t *clearKey) {
        if (want && pedKey) {
            if (setKey_ == pedKey && now - setAt_ < refreshMs) return Step::none;
            setKey_ = pedKey;
            setAt_ = now;
            return Step::set;
        }
        if (!setKey_) return Step::none;
        if (clearKey) *clearKey = setKey_;
        setKey_ = 0;
        setAt_ = 0;
        return Step::clear;
    }
    bool holding() const { return setKey_ != 0; }

  private:
    std::uint64_t setKey_{}, setAt_{};
};

/// One reading of a replica near the local player.
struct PairReading {
    bool stealthKilled{};  ///< IS_PED_BEING_STEALTH_KILLED
    bool grappled{};       ///< GET_PED_IS_BEING_GRAPPLED
    bool grapplerKnown{};  ///< _GET_PED_GRAPPLER answered
    bool grapplerIsMe{};   ///< ... and named the local player
    float distanceM{};     ///< from the local player
    bool meInVehicle{};    ///< review fix 16: the local player sits in a vehicle (no paired move of its own)
};
inline constexpr float kPairReachM = 3.5f;
/// Whether the local player is in a paired move with this replica: it is being stealth-killed or grappled, by the local
/// player when the game names the grappler; a stealth kill with no grappler reading, within reach (only the local player
/// fights a replica on this screen). Review fix 16: a grapple counts only when the game names the local player (a failed
/// read cleared the local player's tasks for any grappled replica within reach: thrown out of a car), and never while
/// the local player is in a vehicle (the clear throws it out).
inline bool pairedWithMe(const PairReading &r) {
    if (r.meInVehicle || (!r.stealthKilled && !r.grappled)) return false;
    if (r.grapplerKnown) return r.grapplerIsMe || (r.stealthKilled && r.distanceM <= kPairReachM);
    return r.stealthKilled && !r.grappled && r.distanceM <= kPairReachM;
}

/// Breaks a paired move at once, then at most every cooldownMs while it still reads (the clear takes a frame or two).
class PairedGuard {
  public:
    static constexpr std::uint64_t cooldownMs = 400;
    bool reading(bool paired, std::uint64_t now) {
        if (!paired) return false;
        ++seen_;
        if (broke_ && now - lastBreak_ < cooldownMs) return false;
        broke_ = true;
        lastBreak_ = now;
        ++breaks_;
        return true;
    }
    std::uint64_t seen() const { return seen_; }
    std::uint64_t breaks() const { return breaks_; }

  private:
    bool broke_{};
    std::uint64_t lastBreak_{}, seen_{}, breaks_{};
};

/// The victim's reaction to an ordinary punch or kick the server accepted ("player.struck", PresentationRecord::struck*):
/// a new serial that is fresh (at most freshMs old: a late joiner or a record read late plays nothing), of melee, while
/// the player lives, at most once per spacingMs (a flurry of hits is one flinch at a time).
inline constexpr std::uint32_t struckMelee = 1, struckFirearm = 2;
class StruckReactions {
  public:
    static constexpr std::uint64_t freshMs = 1500, spacingMs = 250;
    bool take(std::uint32_t serial, std::uint64_t stamp, std::uint32_t kind, bool alive, std::uint64_t now) {
        if (!started_) {  // the first reading only sets the baseline: an old strike is not replayed
            started_ = true;
            serial_ = serial;
            return false;
        }
        if (serial == serial_) return false;
        serial_ = serial;
        if (kind != struckMelee || !alive || !stamp || stamp > now || now - stamp > freshMs) return false;
        if (played_ && now - playedAt_ < spacingMs) return false;
        played_ = true;
        playedAt_ = now;
        return true;
    }
    /// Whether a reading of `serial` would be new (the caller reads the player's life only then).
    bool pending(std::uint32_t serial) const { return !started_ || serial != serial_; }
    void reset() { *this = StruckReactions{}; }

  private:
    bool started_{}, played_{};
    std::uint32_t serial_{};
    std::uint64_t playedAt_{};
};

}  // namespace sixm::larp::contact
