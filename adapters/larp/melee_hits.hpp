#pragma once
// One punch, one reported hit (fix 0.2.43). Pure logic, tested
// headless (tests/combat_tests.cpp "melee-gate"); CombatHost::melee (combat_host.inl) feeds it every frame for each
// replica within reach.
//
// What went wrong: while the player fights hand to hand, the replicas within reach are made damageable on the attacker's
// game with "health 1000, filled again after each hit", and a punch counted when the replica's health fell below the
// value last written. The game does not take 1000: the replica's max health stayed 150 (log "max health was 150"), so
// SET_ENTITY_HEALTH(1000) left it at 150 while the module remembered 1000. Every frame then read as a health drop, and
// with the replica as the melee target every frame was a punch: melee_frames=218 melee_on_replica=218 melee_hits=218
// for about four real punches, then 447/447/447. The server kept one hit per melee_recovery_ms (700) of that stream:
// 10 hits x 10 = the victim's 100 health in about 7 s (server combat_hit lines).
//
// Now: a hit needs a real fall of the health the game holds (the baseline is what the game reads back after the refill,
// never what was asked for), the game naming the player as the damager or the replica being the melee target, and at
// most one hit per punchMs per replica (a punch's damage can land over two frames).
#include <cstdint>

namespace sixm::larp {

class MeleeHitGate {
  public:
    static constexpr std::uint64_t punchMs = 300;  ///< the fastest jab chain on this build is about 0.45 s apart

    /// One frame. `health`: the replica's health now (-1 unknown); `flagged`: the game says the player damaged it since
    /// the last clear (a native boolean read from its low byte); `targeted`: it is the player's melee target this frame.
    /// True: one punch landed now.
    bool frame(int health, bool flagged, bool targeted, std::uint64_t now) {
        const bool dropped = health >= 0 && baseline_ >= 0 && health < baseline_;
        if (health >= 0 && baseline_ < 0) baseline_ = health;
        if (!dropped || !(flagged || targeted)) return false;
        if (lastHit_ && now - lastHit_ < punchMs) return false;
        lastHit_ = now ? now : 1;
        ++hits_;
        return true;
    }
    /// The health the game holds after this frame's refill (read back, -1 unknown): the next frame's baseline.
    void held(int health) { baseline_ = health; }
    void reset() { *this = {}; }
    unsigned hits() const { return hits_; }

  private:
    int baseline_{-1};
    std::uint64_t lastHit_{};
    unsigned hits_{};
};

/// 0.2.43 review fix 12: what a replica's health is filled back to while it takes hits on this game. The module asks for
/// a max of `wanted` (1000) but the game may keep its own (150 on this build) and may refuse a health above it: the fill
/// goes to the max the game reads back (`maxRead`, -1 unknown), so a refill always lands and the replica's local health
/// never ratchets down to a death on the attacker's screen (only the server decides a player's death). `maxBefore`: the
/// replica's max before it was exposed (the fallback when the read fails).
inline int replicaFillTarget(int maxRead, int maxBefore, int wanted) {
    if (maxRead > 0) return maxRead < wanted ? maxRead : wanted;
    if (maxBefore > 0) return maxBefore < wanted ? maxBefore : wanted;
    return 100;  // nothing known: a value every ped takes (above the game's down health of 20)
}
/// Whether the max the game holds now went back below the fight max read when exposed (the game reverted it): set again.
inline bool replicaMaxReverted(int maxNow, int fightMax) { return maxNow > 0 && fightMax > 0 && maxNow < fightMax; }

}  // namespace sixm::larp
