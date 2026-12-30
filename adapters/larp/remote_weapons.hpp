#pragma once
// Weapon sync on the viewer (0.2.43): what the game module does to another
// player's replica so the viewer sees that player's weapon. Pure rules, no game calls, tested headless
// (tests/weapon_tests.cpp); weapon_host.inl runs them on the game's script fiber and makes the native calls.
//
// Per remote player, every frame, from its RemoteWeaponsV1 slot (weapon_observation.hpp) and the replica's ped:
//   1. Arm: when the weapon changes, check whether the replica already carries it, else give it (v1: one of the game's
//      four cheat loadout collections, tried in order, the one that worked remembered per weapon; v2 will be ViceHook's
//      remotePedArm), check again for a second, back off when no loadout has it (2 s, doubling, at most 60 s).
//   2. Equip or holster from `drawn`. After a give the hand is unknown, so the choice is made again.
//   3. Aim: while it aims (with the weapon in hand, on foot) the replica gets an aim-while-moving task; PedFollow stops
//      driving it (WeaponGate::holds, as SocialGate does for emotes) but keeps its corrections. The aim is retargeted at
//      most every 250 ms (re-tasking restarts the aim). 200 ms after the aim ends the travel task comes back.
//   4. Fire: each new shot (the wrapping counter's step; at most 3 a frame) is one cosmetic shot, only with the weapon in
//      hand. Shots made while holstered, before the baseline or after a reset are dropped.
//   5. Reload on a new reload count, with the weapon in hand.
//   6. Reset on a new ped (a new replica, lease loss), death or a vehicle: holster, end the aim, release the hold; the
//      counters start a new baseline. In a vehicle the weapon stays given (no give again on the way out).
// The local player must never be hurt by a replica's cosmetic shot (WEAPONS.md section 2 item 6: the viewer's own game
// reports its health drops, and the shooter's hit is already counted by the server): ReplicaDamageGuard and
// chooseFireMode below.
#include "../../shared/weapon_state.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <utility>

namespace sixm::larp {

/// joaat of a lower-case name (the game's 32-bit hash).
constexpr std::uint32_t weaponJoaat(const char *s) {
    std::uint32_t h = 0;
    for (; *s; ++s) {
        const char c = (*s >= 'A' && *s <= 'Z') ? char(*s - 'A' + 'a') : *s;
        h += std::uint8_t(c);
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    h += h << 15;
    return h;
}

/// The game's four cheat loadouts (F8 Player > loadouts uses the same), for _GIVE_WEAPON_COLLECTION_TO_PED.
inline constexpr std::array<const char *, 4> weaponLoadouts = {"LOADOUT_CHEAT_BASIC_WEAPONS", "LOADOUT_CHEAT_GUNSLINGER_WEAPONS",
                                                               "LOADOUT_CHEAT_HEAVY_WEAPONS", "LOADOUT_CHEAT_STEALTH_WEAPONS"};

/// Which loadout gave which weapon (learned per session): the one that worked is tried first next time.
class LoadoutCache {
  public:
    /// The order to try the loadouts in for `weapon`.
    std::array<int, 4> order(std::uint32_t weapon) const {
        std::array<int, 4> o{0, 1, 2, 3};
        const auto it = known_.find(weapon);
        if (it != known_.end() && it->second > 0) std::rotate(o.begin(), o.begin() + it->second, o.begin() + it->second + 1);
        return o;
    }
    void learned(std::uint32_t weapon, int loadout) {
        if (loadout >= 0 && loadout < 4) known_[weapon] = loadout;
    }
    bool knows(std::uint32_t weapon) const { return known_.contains(weapon); }

  private:
    std::map<std::uint32_t, int> known_;
};

/// The remote players whose replicas aim now: their movement driver (RemoteReservations::frame) leaves the travel task
/// to the aim task meanwhile. weapon_host.inl writes it every frame.
struct WeaponGate {
    std::array<std::uint64_t, 32> held{};
    unsigned heldCount{};
    bool holds(std::uint64_t entity) const noexcept {
        if (!entity) return false;
        for (unsigned i = 0; i < heldCount && i < held.size(); ++i)
            if (held[i] == entity) return true;
        return false;
    }
    void hold(std::uint64_t entity) noexcept {
        if (!entity || holds(entity) || heldCount >= held.size()) return;
        held[heldCount++] = entity;
    }
    void clear() noexcept { heldCount = 0; }
};
inline WeaponGate weaponGate;

/// What the planner knows this frame about one remote player.
struct WeaponFrame {
    std::uint64_t now{};      ///< ms
    std::uint64_t ped{};      ///< the replica's ped as one key (0: none resolved): a change is a new replica
    bool alive{true}, onFoot{true};
    int carried{-1};          ///< the replica carries the slot's weapon: 1 yes, 0 no, -1 not read this frame
    std::uint32_t epoch{};    ///< the slot's baseline epoch
    std::uint32_t weapon{};
    std::uint8_t flags{}, shots{}, reloads{};
    bool aimMoved{};          ///< the aim point or the walk goal moved since the last aim task (worth a retarget)
};

/// What to do to the replica this frame.
struct WeaponActions {
    int giveLoadout{-1};      ///< give this loadout (index into weaponLoadouts); -1 none
    bool giveFailed{};        ///< no loadout gave the weapon: backing off (log once per weapon)
    std::uint32_t equip{};    ///< put this weapon in hand
    bool holster{};           ///< put the weapon away (unarmed in hand)
    enum class Aim { none, start, retarget, stop } aim{Aim::none};
    unsigned fire{};          ///< cosmetic shots now
    bool reload{};
    bool reset{};             ///< holster, end the aim (the replica was given back to its movement driver)
    bool hold{};              ///< the weapon host drives the replica this frame (WeaponGate)
    unsigned dropped{};       ///< shots not shown (holstered, not carried): evidence for the log
};

class RemoteWeaponPlan {
  public:
    static constexpr std::uint64_t checkMs = 1000;       ///< how long a give is checked before the next loadout
    static constexpr std::uint64_t retargetMs = 250;     ///< re-tasking restarts the aim
    static constexpr std::uint64_t aimReleaseMs = 200;   ///< hysteresis after the aim ends
    static constexpr std::uint64_t firstBackoffMs = 2000, maxBackoffMs = 60000;
    static constexpr unsigned maxShotsPerFrame = 3;

    WeaponActions step(const WeaponFrame &f, const LoadoutCache &cache) {
        WeaponActions a;
        if (f.ped != ped_) {  // a new replica (or none): nothing of the old one carries over
            const bool wasActive = aimTask_ || equipped_;
            *this = RemoteWeaponPlan{};
            ped_ = f.ped;
            a.reset = wasActive;
            if (!f.ped) return a;
        }
        if (!f.ped) return a;
        if (!f.alive || !f.onFoot) {
            // Death: everything ends; a vehicle: holstered, the weapon stays given.
            a.reset = aimTask_ || equipped_;
            aimTask_ = false;
            aimEndAt_ = 0;
            equipped_ = 0;
            baselined_ = false;
            if (!f.alive) { target_ = 0; give_ = Give::none; }
            return a;
        }
        // Counters: a new baseline epoch (or the first sight) shows no old shots.
        unsigned newShots = 0, newReloads = 0;
        if (!baselined_ || f.epoch != epoch_) {
            baselined_ = true;
            epoch_ = f.epoch;
        } else {
            newShots = std::min(weapon::counterDelta(shots_, f.shots), maxShotsPerFrame);
            newReloads = std::min(weapon::counterDelta(reloads_, f.reloads), 1u);
        }
        shots_ = f.shots;
        reloads_ = f.reloads;

        // 1. Arm.
        if (f.weapon != target_) {
            target_ = f.weapon;
            give_ = f.weapon ? Give::checkFirst : Give::none;
            tries_ = 0;
            failures_ = 0;
            retryAt_ = 0;
            checkUntil_ = f.now + checkMs;
            if (!f.weapon && equipped_) { a.holster = true; equipped_ = 0; }
        }
        switch (give_) {
        case Give::none:
        case Give::carried:
            break;
        case Give::checkFirst:  // story characters and earlier gives may carry it already
            if (f.carried == 1) give_ = Give::carried;
            else if (f.carried == 0 || f.now >= checkUntil_) give_ = Give::needGive;
            break;
        case Give::needGive:
            if (f.now >= retryAt_) {
                a.giveLoadout = cache.order(target_)[std::size_t(tries_)];
                given_ = a.giveLoadout;
                give_ = Give::checking;
                checkUntil_ = f.now + checkMs;
                equipped_ = unknownHand;  // a collection puts something in hand or not: decided again below
            }
            break;
        case Give::checking:
            if (f.carried == 1) {
                give_ = Give::carried;
                learned_ = given_;
            } else if (f.now >= checkUntil_) {
                if (++tries_ < 4) {
                    give_ = Give::needGive;
                } else {
                    a.giveFailed = true;
                    tries_ = 0;
                    ++failures_;
                    retryAt_ = f.now + std::min(maxBackoffMs, firstBackoffMs << std::min(failures_ - 1, 5u));
                    give_ = Give::needGive;
                }
            }
            break;
        }
        const bool carried = give_ == Give::carried;

        // 2. Equip or holster.
        const bool drawn = (f.flags & WeaponState::drawn) && target_;
        if (carried && drawn && equipped_ != target_) {
            a.equip = target_;
            equipped_ = target_;
        } else if ((!drawn || !carried) && equipped_) {
            a.holster = true;
            equipped_ = 0;
        }
        const bool inHand = carried && equipped_ == target_ && target_;

        // 3. Aim.
        const bool wantAim = inHand && (f.flags & WeaponState::aiming) && !(f.flags & WeaponState::inVehicle);
        if (wantAim) {
            aimEndAt_ = 0;
            if (!aimTask_) {
                a.aim = WeaponActions::Aim::start;
                aimTask_ = true;
                aimAt_ = f.now;
            } else if (f.aimMoved && f.now - aimAt_ >= retargetMs) {
                a.aim = WeaponActions::Aim::retarget;
                aimAt_ = f.now;
            }
        } else if (aimTask_) {
            if (!inHand) {
                a.aim = WeaponActions::Aim::stop;
                aimTask_ = false;
                aimEndAt_ = 0;
            } else {
                if (!aimEndAt_) aimEndAt_ = f.now ? f.now : 1;
                if (f.now - aimEndAt_ >= aimReleaseMs) {
                    a.aim = WeaponActions::Aim::stop;
                    aimTask_ = false;
                    aimEndAt_ = 0;
                }
            }
        }
        a.hold = aimTask_;

        // 4. Fire, 5. reload: only with the weapon in hand (aiming, or from the hip).
        if (inHand) {
            a.fire = newShots;
            a.reload = newReloads > 0;
        } else {
            a.dropped = newShots;
        }
        return a;
    }
    /// The loadout that gave the current weapon, once (-1 none): for LoadoutCache::learned.
    int takeLearned() { return std::exchange(learned_, -1); }
    /// Whether the host should read "carries the weapon" this frame.
    bool wantsCarried() const { return give_ == Give::checkFirst || give_ == Give::checking; }
    bool aiming() const { return aimTask_; }
    std::uint32_t inHand() const { return equipped_ == unknownHand ? 0 : equipped_; }
    std::uint32_t target() const { return target_; }

  private:
    static constexpr std::uint32_t unknownHand = 0xFFFFFFFFu;
    enum class Give { none, checkFirst, needGive, checking, carried };
    std::uint64_t ped_{};
    Give give_{Give::none};
    std::uint32_t target_{}, equipped_{};
    int tries_{}, given_{-1}, learned_{-1};
    unsigned failures_{};
    std::uint64_t retryAt_{}, checkUntil_{}, aimAt_{}, aimEndAt_{};
    bool aimTask_{}, baselined_{};
    std::uint32_t epoch_{};
    std::uint8_t shots_{}, reloads_{};
};

/// How a cosmetic shot is made. A real weapon discharge (a task that fires) needs the local player's immunity to replica
/// bullets confirmed (the relationship-group rule, WEAPONS.md step 0); until then a damage-0 single bullet that ignores
/// the local player is used, and without that native nothing is fired (the aim still shows).
enum class FireMode { none, blank, weapon };
inline FireMode chooseFireMode(bool immunityConfirmed, bool blankAvailable, bool weaponFireAvailable) {
    if (immunityConfirmed && weaponFireAvailable) return FireMode::weapon;
    if (blankAvailable) return FireMode::blank;
    return FireMode::none;
}

/// The last line of defence against counting damage twice (WEAPONS.md section 2 item 6): for a moment after any replica
/// fired a cosmetic shot, a drop of the local player's health that the game blames on a replica is written back at once,
/// before the game's health is reported to the server ("vitals-observed"). Drops the game blames on anyone else (NPCs,
/// falls, the server's own damage delivered through NativeHealthDelivery) are left alone.
class ReplicaDamageGuard {
  public:
    static constexpr std::uint64_t windowMs = 1500;
    void fired(std::uint64_t now) { until_ = now + windowMs; }
    bool active(std::uint64_t now) const { return now < until_; }
    /// Every frame while active(): the local player's health now and whether a replica damaged it since the last frame.
    /// Returns the health to write back, or -1.
    int frame(int health, bool damagedByReplica, std::uint64_t now) {
        if (!active(now)) {
            last_ = -1;
            return -1;
        }
        if (damagedByReplica && last_ > 0 && health < last_) {
            ++undone_;
            return last_;  // last_ stays: the health is that again
        }
        last_ = health;
        return -1;
    }
    unsigned undone() const { return undone_; }

  private:
    std::uint64_t until_{};
    int last_{-1};
    unsigned undone_{};
};

}  // namespace sixm::larp
