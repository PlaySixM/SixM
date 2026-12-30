#pragma once
// SixM Online: when the game module keeps the local player from harm (fix 0.2.40, 2026-12-15). Pure logic, tested
// headless (tests/combat_tests.cpp "player-shield"); vicehook_callback.cpp applies it with SET_ENTITY_INVINCIBLE and
// SET_ENTITY_CAN_BE_DAMAGED.
//
//   * Nobody is invincible by default. The F8 God Mode toggle and teleport protection are the only reasons the player is;
//     on every new character interval (a join, a respawn, a new ped) the game is told once that the player can be damaged,
//     so nothing left over (an earlier session, a host default) keeps a player invincible.
//   * Teleport protection. A teleport sometimes left the player at 1 HP: the placement put the player down before the
//     ground had loaded (or the far placement's hold ran out) and the fall that followed took the health, which the
//     server then took over. Every placement SixM makes (the spawn and far placement, a home door, a race respawn) and any
//     jump of the player's position (a menu teleport, the game's own respawn) protects the player for 15 s after it ends;
//     so does the server's own word (PresentationRecord::protectedUntil, "player.protected"), which also heals to full.
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace sixm::larp {

class PlayerShield {
  public:
    static constexpr unsigned teleportMs = 15000;
    static constexpr unsigned refreshMs = 250;  ///< while on: written again this often (the game's scripts reset it)
    static constexpr float jumpM = 30.f;        ///< on foot, a move this far between two samples is a teleport

    /// A placement SixM makes: protected until `ms` after now (called again while it runs, so it lasts `ms` past its end).
    void protect(std::uint64_t now, unsigned ms = teleportMs) { until_ = std::max<std::uint64_t>(until_, now + ms); }
    void end() { until_ = 0; }
    /// Protected now: by a placement of its own, or by the server's word (`serverUntil`, the presenter clock; 0 none).
    bool protectedAt(std::uint64_t now, std::uint64_t serverUntil) const { return now < until_ || (serverUntil && now < serverUntil); }

    /// A sample of the local player's position (`interval`: the character interval; a new one starts afresh). True when
    /// it jumped: on foot, farther than jumpM and than 60 m/s could cover since the last sample. In a vehicle never
    /// (a jet covers that much; a race respawn protects itself).
    bool sample(std::uint64_t now, std::uint32_t interval, float x, float y, float z, bool inVehicle) {
        const bool had = sampled_ && interval == sampleInterval_ && now >= sampleAt_ && now - sampleAt_ <= 2000;
        const float d = had ? std::hypot(x - sx_, y - sy_, z - sz_) : 0.f;
        const bool jump = had && !inVehicle && std::isfinite(d) && d > std::max(jumpM, 60.f * float(now - sampleAt_) / 1000.f);
        sampled_ = std::isfinite(x) && std::isfinite(y) && std::isfinite(z);
        sampleInterval_ = interval;
        sampleAt_ = now;
        sx_ = x; sy_ = y; sz_ = z;
        if (jump) protect(now);
        return jump;
    }

    enum class Write { none, on, off };
    /// What to write to the game now for `want` (God Mode or protected): on when it turns on, and again every refreshMs
    /// while on; off once when it turns off, and once at every new character interval (the default: damageable).
    Write decide(bool want, std::uint32_t interval, std::uint64_t now) {
        if (!known_ || interval != interval_) {
            interval_ = interval;
            known_ = false;
        }
        if (want) {
            if (known_ && on_ && now < nextRefresh_) return Write::none;
            known_ = on_ = true;
            nextRefresh_ = now + refreshMs;
            return Write::on;
        }
        if (known_ && !on_) return Write::none;
        known_ = true;
        on_ = false;
        return Write::off;
    }
    /// The presentation ended (no live session): off once if SixM had the player invincible, else nothing (God Mode
    /// of the single-player menu stays its own business).
    bool release() {
        const bool was = known_ && on_;
        known_ = on_ = false;
        until_ = 0;
        sampled_ = false;
        return was;
    }
    /// A write that did not reach the game: try again on the next decision.
    void failed() { known_ = false; }
    bool on() const { return known_ && on_; }

  private:
    std::uint64_t until_{}, nextRefresh_{}, sampleAt_{};
    std::uint32_t interval_{}, sampleInterval_{};
    bool known_{}, on_{}, sampled_{};
    float sx_{}, sy_{}, sz_{};
};

/// Damage between players is the server's alone (0.2.43; the server's rules are server/combat_rules.hpp judgeHit and
/// PvpBook). Hits between players go through the server: one accepted hit, one server damage, which the victim's game
/// then shows (NativeHealthDelivery). What the server never sees is damage this game deals by itself through another
/// player's replica ped: running the player over in the car it drives, a punch or bump of the replica, its explosion.
/// Left alone, the game's own health drop would reach the server as the game's damage ("vitals-observed") on top of the
/// server's hit: double damage. So wherever the game shows the server's health (and, as before, while PvP protection is
/// on), a fall of the player's health in a pass where the game says a replica (or the car one drives) damaged the player
/// is undone: the health goes back to what it was before, never above the server's health (`cap`), so a server hit
/// delivered in the same pass stays. Damage from anything else (a fall, fire, NPCs, traffic, police, water) is kept.
/// Pure rules (tests/combat_tests.cpp "pvp-guard"); CombatHost::pvpGuard applies them with
/// HAS_ENTITY_BEEN_DAMAGED_BY_ENTITY and SET_ENTITY_HEALTH.
class PvpGuard {
  public:
    /// One pass. `on`: guarded now (the game shows the server's health, or PvP protection is on); `interval`: the
    /// character interval (a new one starts afresh); `health`: the game's health now (-1 unknown); `byPlayer`: the game
    /// says a replica or a car one drives damaged the player since the last pass; `cap`: the server's health in the
    /// game's units (-1 unknown: no cap). Returns the health to put back (> 0), or 0 for nothing to do.
    int pass(bool on, std::uint32_t interval, int health, bool dead, bool byPlayer, int cap = -1) {
        if (!on || dead || health <= 0 || interval != interval_) {
            interval_ = interval;
            last_ = (on && !dead && health > 0) ? health : 0;
            return 0;
        }
        const int back = cap > 0 ? std::min(last_, cap) : last_;
        if (last_ > 0 && health < back && byPlayer) {
            ++undone_;
            last_ = back;
            return back;  // the health is put back to it
        }
        last_ = health;  // a rise (healing, the server's health) or the world's damage: kept
        return 0;
    }
    unsigned undone() const { return undone_; }

  private:
    std::uint32_t interval_{};
    int last_{};
    unsigned undone_{};
};

/// 0.2.43 review fix 8 (2026-12-18: vehicle damage between players works as in GTA Online; only on-foot bumps,
/// takedowns and special melee moves stay blocked). What the local player's game saw when another player's replica, or
/// the car it drives, damaged the local player. Pure; tests/combat_tests.cpp "pvp-guard".
///   onFoot    the replica is on foot (a bump, a jump into the player, an animation's push): undone, never damage
///             (punches and kicks reach the server through the attacker's own "combat-hit").
///   touch     a car, but nobody moving faster than minImpactMps: undone (a slow nudge never hurts).
///   strike    the replica's car hit the player at speed (a run-over, a ram, a crash into the player's car): undone
///             here, and reported to the server with the attacker's identity ("combat-struck"), which applies it (the
///             server's protections, kill credit, one damage path). Only the victim's game sees its own body.
///   ownRide   the replica drives the car the local player sits in (the player is its passenger): the crash is the
///             world's, kept (it reaches the server as the game's own damage, "vitals-observed").
///   selfCrash the local player drove into a slow or parked replica car: the world's, kept.
struct VehicleContact {
    static constexpr float minImpactMps = 3.f;  ///< about 11 km/h: below it, on both sides, a touch
    enum class Kind { none, onFoot, touch, strike, ownRide, selfCrash };
    /// `flagged`: the game says the replica (or its car) damaged the player (or the player's car) since the last pass.
    static Kind classify(bool flagged, bool replicaInVehicle, bool replicaCarIsLocalRide, float replicaCarMps, float localMps) {
        if (!flagged) return Kind::none;
        if (!replicaInVehicle) return Kind::onFoot;
        if (replicaCarIsLocalRide) return Kind::ownRide;
        const bool fast = std::isfinite(replicaCarMps) && replicaCarMps >= minImpactMps;
        if (fast) return Kind::strike;
        if (std::isfinite(localMps) && localMps >= minImpactMps) return Kind::selfCrash;
        return Kind::touch;
    }
    /// Whether PvpGuard undoes the game's own damage for it.
    static bool undo(Kind k) { return k == Kind::onFoot || k == Kind::touch || k == Kind::strike; }
    /// The health lost, in thousandths of the game's maximum (the server's scale for "combat-struck"); 0: nothing.
    static int permille(int before, int after, int maxHealth) {
        if (maxHealth <= 0 || before <= after) return 0;
        const long long p = (static_cast<long long>(before - after) * 1000 + maxHealth - 1) / maxHealth;
        return static_cast<int>(std::clamp<long long>(p, 1, 1000));
    }
};

}  // namespace sixm::larp
