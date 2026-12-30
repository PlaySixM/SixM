#pragma once
// SixM Online crime and combat rules (feature/combat). Pure logic: no MSix types, no clocks, no I/O, so the
// rules are unit-tested on their own (tests/combat_tests.cpp). server/capabilities.cpp owns the state and feeds
// it the server's positions, vitals and times.
//
// Server authority: a client reports what
// its game saw (a wanted level, a bullet that landed on another player's body); the server decides what it means.
//   - A hit report names a visible player and a hit count, never a damage amount. The server checks both
//     players, their distance against the weapon's reach, that a shooter on foot faces the victim, spawn
//     protection, a per-attacker hit budget and how much damage the victim took this second, and takes the
//     damage from its own table.
//   - A wanted report only says what the reporter's own game shows. The server decides who else shares it (the
//     occupants of the wanted player's vehicle, nobody else) and when everyone's shared stars clear together.
#include "shared/types.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <utility>
#include <optional>
#include <string>
#include <vector>

namespace sixm::combat {

inline constexpr int maxWanted = 5;

struct RespawnPoint {
    std::string name;
    Pose pose;
};

struct Item {
    std::string name;           ///< 1-32 of a-z, 0-9, '_', '-'
    int health = 0, armor = 0;  ///< added (capped by the vitals service)
    int perLife = 1;            ///< uses between two respawns
    unsigned cooldownMs = 0;    ///< between two uses of this item
};

struct Config {
    bool enabled = false;  ///< [combat] enabled; nothing below applies without it
    // Damage between players.
    bool pvp = true;
    int firearmDamage = 20;           ///< per hit, before armour, for a weapon not in weaponDamage
    int meleeDamage = 10;
    std::map<std::uint32_t, int> weaponDamage;  ///< game weapon hash -> damage per hit
    float firearmRangeM = 150.f;
    float firearmConeDeg = 100.f;     ///< a shooter on foot: the victim within this either side of its heading (180: any)
    float meleeRangeM = 2.5f;         ///< the reach of a swing between two standing players (no toleranceM) ...
    float meleeSpeedAllowanceM = 1.f; ///< ... plus their speed x latencyS, at most this much
    /// Either side of the attacker's heading: the front half. A melee lock-on turns the attacker onto the victim within a
    /// moment, and the server's heading is that moment old (75 refused punches thrown while still turning: fix 0.2.40).
    float meleeConeDeg = 90.f;
    /// Closer than this (flat), the facing check is skipped for a swing: at arm's length the server's two positions are
    /// each a few tenths of a metre behind, which turns the direction between them anywhere (0.75 m before).
    float meleeFacingFreeM = 1.5f;
    unsigned meleeRecoveryMs = 700;   ///< between two accepted swings of one attacker
    /// Lag compensation (0.2.41: punches and shots on a moving player were refused as out of reach). The attacker swung
    /// at the victim it was shown, which is the victim's server position of up to this long ago (its upload, the
    /// attacker's download and render delay). A hit is judged against the victim's recorded position within this
    /// window that is closest to the attacker. 0: the current position only.
    unsigned rewindMs = 500;
    float toleranceM = 3.f;           ///< firearm latency allowance; plus each player's speed x latencyS
    float latencyS = 0.5f;
    int hitsPerSecond = 12;           ///< hit budget per attacker (refills continuously, holds one second)
    int victimDamagePerSecond = 100;  ///< player damage one victim takes from everyone together (refills; 0: no cap)
    int maxHitsPerReport = 8;
    unsigned spawnProtectionMs = 5000;  ///< after a respawn: no player damage either way (ends when the player hits)
    // Teleport protection (2026-12-15: a teleport sometimes left the player at 1 HP). After every teleport (an
    // admission somewhere else than the player was: the join, a respawn, a home; or the server seeing the player's
    // position jump: a door, a race respawn, a menu teleport) the player gets full health and takes no damage of any kind
    // for this long: no player hits, and the game's own damage reports (a fall after the placement) are not applied.
    unsigned teleportProtectionMs = 15000;  ///< 0: off
    float teleportDetectM = 50.f;           ///< a jump of the server's position at least this far counts as a teleport
    /// No heal to full within this long of another player's hit (a teleport out of a fight keeps its health; it still
    /// takes no damage while protected).
    unsigned teleportHealLockMs = 30000;
    // Regeneration (server-side only: the game's own recharge is switched off where this is on).
    bool regen = true;
    unsigned regenDelayMs = 8000;     ///< since the last damage
    unsigned regenIntervalMs = 1000;
    int regenPerTick = 2;
    int regenCapPercent = 50;         ///< of the maximum health
    // Death and respawn.
    unsigned respawnFallbackMs = 30000;  ///< a dead character no resource respawned is respawned by the server
    bool wantedClearOnDeath = true;
    std::vector<RespawnPoint> respawnPoints;  ///< hospitals and safe points: the nearest to the death wins
    bool respawnAtHome = true;                ///< the character's home counts as a safe point
    bool respawnHomeFirst = false;            ///< with a home, the home wins over the nearer respawn points (SixM Online)
    // Contact between players (0.2.43 fix, 2026-12-18; adapters/larp/player_contact.hpp). The server cannot see an
    // animation: each game keeps these moves off the other players' replicas, as "player.combat" tells it.
    bool playersTakedowns = false;  ///< takedowns, stealth kills, grapples, finishers, knockouts on another player
    bool playersPush = false;       ///< running, jumping or a punch may knock another player over (ragdoll)
    // Vehicle damage between players (0.2.43 review fix 8, 2026-12-18: as in GTA Online). The victim's game reports
    // a hit by another player's car ("combat-struck <entity> <generation> <permille>", judgeStruck): only the victim's
    // game sees its own body. On-foot contact never damages. 0.2.43 final review: off unless a server turns it on (the
    // SixM Online preset and mode do).
    bool vehicleHits = false;         ///< [combat] vehicle_hits
    float vehicleReachM = 12.f;       ///< attacker within this of the victim (plus speeds x latencyS)
    float vehicleMinSpeedMps = 2.f;   ///< the faster of the two at least this (a slow touch never hurts)
    // Momentum plausibility (2026-12-18 follow-up: car damage as in the real game, speed, mass and angle decide). The
    // amount is the victim game's own engine's loss; the server only caps it at what the closing speed (the two players'
    // speeds added, the most a head-on can be) and the car's mass make plausible (struckCapPermille).
    float vehicleKillMpsOnFoot = 15.f;  ///< a reference 1500 kg car this fast may kill a player on foot (54 km/h)
    float vehicleKillMpsSeated = 30.f;  ///< ... and an occupant of another car (108 km/h)
    float vehicleAllowance = 1.5f;      ///< slack over the plain ratio (the angle, a lighter victim, a second impact)
    // Crime witnesses (2026-12-18 follow-up: NPCs are shared, so a shared NPC sees a crime whoever's game runs it).
    // The game that owns a witnessing NPC reports a remote player's crime ("crime-witnessed", judgeWitness); the server
    // raises that player's stars (never adds: a raise to at least the level, as the game's own report would).
    // 0.2.43 final review: off unless a server turns it on (the SixM Online preset and mode do); the witness must be a
    // server NPC the reporter's game runs now, alive, within witnessNpcRangeM of the criminal, and the crime must agree with
    // what the server knows of the criminal (CrimeEvidence).
    bool witnessReports = false;      ///< [combat] witness_reports
    float witnessApartM = 150.f;      ///< the reporter (its NPC's owner, the nearest player) within this of the criminal
    float witnessNpcRangeM = 40.f;    ///< [combat.witness] npc_range_m: the witnessing NPC within this of the criminal
    unsigned witnessKillEvidenceMs = 10000;  ///< [combat.witness] kill_evidence_s: a killing needs the criminal's server-known
                                             ///< damage or kill this recently...
    float witnessSceneM = 60.f;       ///< ...this close to the witnessing NPC
    unsigned witnessCooldownMs = 10000;  ///< one raise per criminal and crime this often (several witnesses, one crime)
    unsigned witnessEvidenceMs = 3000;   ///< the criminal's own weapon state must agree this recently (shooting, melee)
    int witnessReporterPerMinute = 6;    ///< accepted reports per reporter per minute (several crimes, never a stream)
    int witnessStarsShooting = 1, witnessStarsMelee = 1, witnessStarsTheft = 1, witnessStarsKilling = 2, witnessStarsExplosion = 2;
    // Shared wanted level (audit 0.2.40 B2: with the occupants of the wanted player's vehicle only; standing close by
    // is not enough, so nobody can push stars onto strangers at a spawn point).
    bool wantedShare = true;
    bool wantedShareVehicle = true;   ///< occupants of the wanted player's vehicle, at any distance
    unsigned wantedChangeMinMs = 1000;  ///< one change of a player's own level per this long; a later report waits
    /// After the server changes a player's level (a share, a crew clear, a death), the reports its game sent before it
    /// showed the change are ignored for this long, until it reports the new level (audit 0.2.40 S2).
    unsigned wantedSettleMs = 3000;
    int wantedShareMinLevel = 1;      ///< an origin with fewer stars shares nothing
    int wantedShareDrop = 0;          ///< stars fewer than the origin's (never below one)
    int wantedShareMaxLevel = maxWanted;
    // Heal and armour items, used by command; a fresh stock with every respawn.
    std::vector<Item> items;
    unsigned itemCombatLockMs = 0;    ///< no item within this long of taking damage (0: any time)
    // NPC loot (0.2.42, [combat.loot]): a rise of the game's own wallet ("cash-observed") right after an NPC kill of the
    // player's is cash picked up from that NPC; the server credits it to the character's cash within these limits (a
    // modified game could report anything). The hour and day totals are the character's npc-loot grants in the economy
    // ledger, so a restart does not reset them.
    bool lootEnabled = true;
    bool lootRequireKill = true;          ///< false: any rise counts (only for a game whose kill reading fails in play)
    std::int64_t lootMaxPickup = 2000;    ///< dollars: a single rise above this is not loot (trainer money), ignored
    std::int64_t lootMaxHour = 10000;     ///< dollars a character may loot in a rolling hour
    std::int64_t lootMaxDay = 50000;      ///< dollars a character may loot in a rolling day (24 h)
    unsigned lootKillWindowMs = 60000;    ///< a rise counts this long after the game reported the kill
    int lootPickupsPerKill = 1;           ///< rises credited per NPC kill
    // PvP protection (0.2.43, F8 > Online > PvP Protection; PvpBook below): a player's own switch. While it is on, the
    // player takes no damage from other players and deals none to them; the world's damage (falls, fire, NPCs, traffic,
    // police, drowning) is unchanged. The menu policy's "pvp_protection" feature can block it per player.
    bool pvpProtection = true;              ///< players may switch it on ([combat] pvp_protection)
    bool pvpProtectionDefault = false;      ///< on for every character when it joins ([combat] pvp_protection_default)
    unsigned pvpProtectionCooldownMs = 30000;  ///< between two changes of a player's switch, either way
    unsigned pvpProtectionCombatMs = 15000;    ///< no switching on within this long of a hit between players (either side)
};

inline bool validItemName(const std::string &n) {
    if (n.empty() || n.size() > 32) return false;
    return std::all_of(n.begin(), n.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'; });
}

inline float distance(const Pose &a, const Pose &b) { return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z); }

// ---- Damage between players --------------------------------------------------------------------------------

enum class HitKind { firearm, melee };

/// One side of a hit as the server sees it.
struct Body {
    std::string session, character, instance;
    Pose pose{};
    float speedMps = 0;
    bool alive = false;
    std::uint64_t protectedUntil = 0;  ///< spawn protection (server ms)
    bool inVehicle = false;            ///< seated: a drive-by may shoot to the side or back
    bool supported = true;             ///< its client declared combat support ("combat-client 1"; audit 0.2.40 S5)
    bool pvpProtected = false;         ///< PvP protection on (PvpBook::on, and allowed by the menu policy)
    bool inOpponentView = true;  ///< reciprocal server replication, not a client assertion
};

struct HitVerdict {
    bool ok = false;
    std::string reason;  ///< why refused (stable words for logs and replies)
    int hits = 0, damage = 0;
    bool endAttackerProtection = false;
};

/// Hit budget per attacker: a token bucket of hitsPerSecond tokens that refills continuously. Per victim: a bucket of
/// victimDamagePerSecond damage, shared by every attacker.
class HitBudget {
  public:
    int take(const std::string &attacker, int wanted, int perSecond, std::uint64_t now) {
        auto &b = refill(buckets_[attacker], perSecond, now);
        const int granted = std::clamp(int(std::floor(b.tokens)), 0, wanted);
        b.tokens -= granted;
        return granted;
    }
    /// How much damage the victim may take now (whole points).
    int victimRoom(const std::string &victim, int perSecond, std::uint64_t now) {
        return std::max(0, int(std::floor(refill(victims_[victim], perSecond, now).tokens)));
    }
    void chargeVictim(const std::string &victim, int damage) { victims_[victim].tokens -= damage; }
    /// One swing per recovery: true (and the clock restarts) when the attacker may land another.
    bool swing(const std::string &attacker, unsigned recoveryMs, std::uint64_t now) {
        auto &last = swings_[attacker];
        if (last && now - std::min(now, last) < recoveryMs) return false;
        last = now;
        return true;
    }
    void forget(const std::string &session) { buckets_.erase(session); swings_.erase(session); victims_.erase(session); }

  private:
    struct Bucket { double tokens = 0; std::uint64_t at = 0; };
    static Bucket &refill(Bucket &b, int perSecond, std::uint64_t now) {
        if (!b.at) b.tokens = perSecond;
        else b.tokens = std::min<double>(perSecond, b.tokens + double(now - std::min(now, b.at)) * perSecond / 1000.0);
        b.at = std::max<std::uint64_t>(now, 1);
        return b;
    }
    std::map<std::string, Bucket> buckets_, victims_;
    std::map<std::string, std::uint64_t> swings_;
};

/// Each player's recent server positions, for lag compensation (Config::rewindMs). One sample per 50 ms, kept 1 s.
class PoseHistory {
  public:
    static constexpr std::uint64_t keepMs = 1000, everyMs = 50;
    void record(const std::string &session, const Pose &p, std::uint64_t now, float speedMps = 0) {
        auto &h = h_[session];
        if (!h.empty() && now >= h.back().first && now - h.back().first < everyMs) return;
        h.emplace_back(now, p);
        auto &sp = speeds_[session];
        sp.emplace_back(now, std::isfinite(speedMps) ? speedMps : 0.f);
        while (!h.empty() && (now < h.front().first || now - h.front().first > keepMs)) h.erase(h.begin());
        while (!sp.empty() && (now < sp.front().first || now - sp.front().first > keepMs)) sp.erase(sp.begin());
    }
    void forget(const std::string &session) { h_.erase(session); speeds_.erase(session); }
    /// The highest speed recorded within `windowMs` (a car that hit and stopped was fast a moment before the report).
    float peakSpeed(const std::string &session, unsigned windowMs, std::uint64_t now) const {
        const auto it = speeds_.find(session);
        float best = 0;
        if (it == speeds_.end()) return best;
        for (const auto &[at, sp] : it->second)
            if (at <= now && now - at <= windowMs) best = std::max(best, sp);
        return best;
    }
    /// Of `current` and the session's positions from the last `windowMs`, the one closest to `from`.
    Pose closest(const std::string &session, const Pose &current, const Pose &from, unsigned windowMs, std::uint64_t now) const {
        Pose best = current;
        if (!windowMs) return best;
        const auto it = h_.find(session);
        if (it == h_.end()) return best;
        float d = distance(current, from);
        for (const auto &[at, p] : it->second) {
            if (at > now || now - at > windowMs) continue;
            const float e = distance(p, from);
            if (e < d) { d = e; best = p; }
        }
        return best;
    }

  private:
    std::map<std::string, std::vector<std::pair<std::uint64_t, Pose>>> h_;
    std::map<std::string, std::vector<std::pair<std::uint64_t, float>>> speeds_;
};

inline int damagePerHit(const Config &c, HitKind kind, std::uint32_t weapon) {
    if (kind == HitKind::melee) return c.meleeDamage;
    const auto it = c.weaponDamage.find(weapon);
    return it == c.weaponDamage.end() ? c.firearmDamage : it->second;
}

/// Decides one hit report. `budget` is charged only for an accepted report.
inline HitVerdict judgeHit(const Config &c, const Body &attacker, const Body &victim, HitKind kind, std::uint32_t weapon, int hits,
                           HitBudget &budget, std::uint64_t now) {
    HitVerdict v;
    auto refuse = [&](const char *why) { v.reason = why; return v; };
    if (!c.enabled || !c.pvp) return refuse("pvp-off");
    if (hits < 1 || hits > c.maxHitsPerReport) return refuse("invalid-hits");
    if (attacker.session == victim.session || attacker.character == victim.character) return refuse("self");
    // Only between clients that take part in combat: an older client never reports hits, ignores the server's death
    // and keeps its game's recharge, so it neither deals nor takes player damage (audit 0.2.40 S5).
    if (!attacker.supported) return refuse("attacker-unsupported");
    if (!victim.supported) return refuse("victim-unsupported");
    if (!attacker.alive) return refuse("attacker-dead");
    if (!victim.alive) return refuse("victim-dead");
    if (attacker.instance != victim.instance) return refuse("other-instance");
    // PvP protection (0.2.43): a protected player takes no player damage, and deals none while protected (no abuse).
    if (attacker.pvpProtected) return refuse("attacker-pvp-protected");
    if (victim.pvpProtected) return refuse("victim-pvp-protected");
    if (victim.protectedUntil > now) return refuse("victim-protected");
    if (!attacker.inOpponentView) return refuse("attacker-out-of-view");
    // Reach: a firearm's range plus the latency tolerance; a swing about 2.5 m (audit 0.2.40 S3: 2.5 + 3 m before).
    const float speeds = (attacker.speedMps + victim.speedMps) * c.latencyS;
    const float reach = kind == HitKind::melee ? c.meleeRangeM + std::min(speeds, c.meleeSpeedAllowanceM) : c.firearmRangeM + c.toleranceM + speeds;
    if (distance(attacker.pose, victim.pose) > reach) return refuse("out-of-range");
    // Facing: clockwise heading from +Y, forward is (sin, cos). The cones allow for the latency of the heading too.
    const float h = attacker.pose.heading * 3.14159265f / 180.f;
    const float dx = victim.pose.x - attacker.pose.x, dy = victim.pose.y - attacker.pose.y;
    const float flat = std::hypot(dx, dy);
    auto facing = [&](float coneDeg) { return (dx * std::sin(h) + dy * std::cos(h)) >= flat * std::cos(coneDeg * 3.14159265f / 180.f); };
    if (kind == HitKind::melee) {
        if (flat > c.meleeFacingFreeM && c.meleeConeDeg < 180.f && !facing(c.meleeConeDeg)) return refuse("behind");
        hits = 1;  // one swing, one hit
    } else if (!attacker.inVehicle && c.firearmConeDeg < 180.f && flat > 2.f && !facing(c.firearmConeDeg)) {
        return refuse("facing-away");  // a player on foot shoots where it faces (audit 0.2.40 S3)
    }
    // Per victim: at most victimDamagePerSecond from everyone together (a weapon above the cap lands once per refill).
    const int perHit = damagePerHit(c, kind, weapon);
    const int cap = c.victimDamagePerSecond;
    if (cap > 0 && perHit > 0) {
        const int room = budget.victimRoom(victim.session, cap, now);
        hits = std::min(hits, perHit >= cap ? (room >= cap ? 1 : 0) : room / perHit);
        if (hits < 1) return refuse("victim-capped");
    }
    if (kind == HitKind::melee && !budget.swing(attacker.session, c.meleeRecoveryMs, now)) return refuse("too-fast");
    const int granted = budget.take(attacker.session, hits, c.hitsPerSecond, now);
    if (!granted) return refuse("too-fast");
    if (cap > 0 && perHit > 0) budget.chargeVictim(victim.session, granted * perHit);
    v.ok = true;
    v.hits = granted;
    v.damage = granted * perHit;
    v.endAttackerProtection = attacker.protectedUntil > now;
    return v;
}

/// 0.2.43 review fix 8: decides one "combat-struck" report: the victim's game says the attacker's car hit it and how much
/// of its health went (permille of its maximum). The attacker must be in a vehicle (on-foot contact never damages), near
/// the victim, and one of the two moving; PvP and spawn protection as for a hit. `victimMaxHealth`: the server's.
/// The amount is the victim's own loss (a modified game can only hurt itself), at least 1 and at most its maximum.
/// The most of a victim's health (permille) a car hit can plausibly take: none under vehicleMinSpeedMps of closing
/// speed, rising with the closing speed above it and with the car's mass, all of it from the kill speed on (lower for a
/// player on foot than for one sitting in a car). `massKg` 0: unknown (a 1500 kg car).
inline int struckCapPermille(const Config &c, float closingMps, float massKg, bool victimInVehicle) {
    if (!std::isfinite(closingMps) || closingMps < c.vehicleMinSpeedMps) return 0;
    const float mass = std::isfinite(massKg) && massKg > 0 ? std::clamp(massKg, 400.f, 40000.f) : 1500.f;
    const float factor = std::clamp(mass / 1500.f, 0.5f, 4.f);
    const float kill = std::max(c.vehicleMinSpeedMps + 1.f, victimInVehicle ? c.vehicleKillMpsSeated : c.vehicleKillMpsOnFoot);
    const float ratio = (closingMps - c.vehicleMinSpeedMps) / (kill - c.vehicleMinSpeedMps) * factor * c.vehicleAllowance;
    return std::clamp(int(std::ceil(ratio * 1000.f)), 1, 1000);
}

inline HitVerdict judgeStruck(const Config &c, const Body &attacker, const Body &victim, int permille, int victimMaxHealth, std::uint64_t now,
                              float massKg = 0, int victimHealth = -1) {
    HitVerdict v;
    auto refuse = [&](const char *why) { v.reason = why; return v; };
    if (!c.enabled || !c.pvp) return refuse("pvp-off");
    if (!c.vehicleHits) return refuse("vehicle-hits-off");
    if (permille < 1 || permille > 1000 || victimMaxHealth <= 0) return refuse("invalid-amount");
    if (attacker.session == victim.session || attacker.character == victim.character) return refuse("self");
    if (!attacker.supported) return refuse("attacker-unsupported");
    if (!victim.supported) return refuse("victim-unsupported");
    if (!attacker.alive) return refuse("attacker-dead");
    if (!victim.alive) return refuse("victim-dead");
    if (attacker.instance != victim.instance) return refuse("other-instance");
    if (attacker.pvpProtected) return refuse("attacker-pvp-protected");
    if (victim.pvpProtected) return refuse("victim-pvp-protected");
    if (victim.protectedUntil > now) return refuse("victim-protected");
    if (!attacker.inVehicle) return refuse("attacker-on-foot");
    if (std::max(attacker.speedMps, victim.speedMps) < c.vehicleMinSpeedMps) return refuse("too-slow");
    const float reach = c.vehicleReachM + (attacker.speedMps + victim.speedMps) * c.latencyS;
    if (distance(attacker.pose, victim.pose) > reach) return refuse("out-of-range");
    // The game's own amount, capped at what the momentum makes plausible ("clamped" in the reason when it was).
    const int cap = struckCapPermille(c, attacker.speedMps + victim.speedMps, massKg, victim.inVehicle);
    if (cap < 1) return refuse("too-slow");
    if (permille > cap) { permille = cap; v.reason = "clamped"; }
    v.ok = true;
    v.hits = 1;
    v.damage = std::clamp(int((static_cast<long long>(permille) * victimMaxHealth + 999) / 1000), 1, victimMaxHealth);
    // A hit that killed in the victim's game (permille 1000) kills here too when the momentum allows it, whatever health
    // the server still had: the kill is credited to the driver.
    if (permille == 1000 && victimHealth > 0) v.damage = std::max(v.damage, victimHealth);
    v.endAttackerProtection = attacker.protectedUntil > now;
    return v;
}

// ---- Crime witnesses (shared NPCs) -------------------------------------------------------------------------

/// What a witnessing NPC's game saw a remote player do (CombatObservation::witness `weapon`, "crime-witnessed").
// ---- A hit on another game's NPC, forwarded (npc.hit) ---------------------------------------------------------------
// 0.2.43 final review: the owner's game applied the attacker's weapon hash as reported. The server forwards only a hash it
// knows (its [combat.weapons] table, a [weapons] allowed list, or the weapon the attacker's own weapon state shows in hand
// or just before); anything else goes as 0 (the game's unarmed). The damage is capped per report.
inline constexpr int maxForwardedNpcDamage = 200;  ///< a full NPC's health: never more in one report
struct ForwardedNpcHit {
    std::uint32_t weapon = 0;
    int damage = 0;
};
inline ForwardedNpcHit forwardNpcHit(std::uint32_t reported, bool known, int damage) {
    return {known ? reported : 0u, std::clamp(damage, 0, maxForwardedNpcDamage)};
}

/// An explosion is the server's own word (GameplayCapabilities::explosionSeen): no client may report one.
enum class Crime { shooting = 1, melee = 2, theft = 3, killing = 4, explosion = 5 };
inline const char *crimeName(Crime k) {
    switch (k) {
        case Crime::shooting: return "shooting";
        case Crime::melee: return "assault";
        case Crime::theft: return "car theft";
        case Crime::killing: return "killing";
        case Crime::explosion: return "explosion";
    }
    return "crime";
}
inline int crimeStars(const Config &c, Crime k) {
    switch (k) {
        case Crime::shooting: return c.witnessStarsShooting;
        case Crime::melee: return c.witnessStarsMelee;
        case Crime::theft: return c.witnessStarsTheft;
        case Crime::killing: return c.witnessStarsKilling;
        case Crime::explosion: return c.witnessStarsExplosion;
    }
    return 0;
}
/// What the server knows behind one "crime-witnessed" report: the witnessing NPC (the shared world's) and the criminal's
/// own weapon state as the server last received it (weapons::Evidence), and its server-known violence (ViolenceLedger).
struct CrimeEvidence {
    // The witness (0.2.43 final review: the <npc> word was only logged; anyone could name anyone).
    bool shared = false;          ///< the server runs shared NPCs ([population] on, an NpcApi)
    bool npcFound = false;        ///< <npc> is a server NPC (a pedestrian, site NPC, clerk or officer)
    bool npcOwned = false;        ///< ... the reporter's game runs it now
    bool npcAlive = false;        ///< ... alive (a body sees nothing)
    std::string npcInstance;      ///< ... its instance (players' convention: "" the open world)
    Pose npcAt{};                 ///< ... where the server has it
    // The criminal's weapon state.
    bool known = false;           ///< its client sends weapon states
    std::uint64_t receivedMs = 0; ///< when the last one arrived
    bool armed = false;           ///< a weapon drawn or aimed
    bool melee = false;           ///< fighting hand to hand
    bool inVehicle = false;       ///< seated in a vehicle (a car theft: the witness game reports it once the thief sits in it)
    std::uint64_t lastShotMs = 0; ///< when a state last brought a shot (0 never): firing, not just holding a gun
    std::uint64_t lastAimMs = 0;  ///< when a state last said it was aiming (0 never)
    std::uint64_t lastPlayerMeleeMs = 0;  ///< its last accepted punch on another player ("combat-hit ... m"), 0 none
    /// Its latest server-accepted damage or kill (an NPC hit, an NPC kill credited, a player hit or run over) within
    /// witnessSceneM of the witnessing NPC (ViolenceLedger::latestNear), 0 none.
    std::uint64_t violenceMs = 0;
};

/// What each player did that the server accepted as damage or a kill (npc-hit, an NPC kill credited by its owner's game,
/// combat-hit, combat-struck): where and when, the last few per player, for a witnessed killing (judgeWitness).
class ViolenceLedger {
  public:
    static constexpr std::size_t keep = 16;
    static constexpr std::uint64_t keepMs = 60000;
    void record(const std::string &session, const Pose &where, const std::string &instance, std::uint64_t now) {
        auto &list = bySession_[session];
        while (!list.empty() && (list.size() >= keep || now < list.front().ms || now - list.front().ms > keepMs)) list.erase(list.begin());
        list.push_back({std::max<std::uint64_t>(now, 1), where, instance});
    }
    /// The latest within `windowMs` of `now`, within `rangeM` of `at` in `instance`; 0 none.
    std::uint64_t latestNear(const std::string &session, const Pose &at, const std::string &instance, float rangeM, std::uint64_t windowMs,
                             std::uint64_t now) const {
        const auto it = bySession_.find(session);
        if (it == bySession_.end()) return 0;
        std::uint64_t best = 0;
        for (const auto &e : it->second)
            if (e.instance == instance && now >= e.ms && now - e.ms <= windowMs && distance(e.where, at) <= rangeM) best = std::max(best, e.ms);
        return best;
    }
    void forget(const std::string &session) { bySession_.erase(session); }
    std::size_t sessions() const { return bySession_.size(); }

  private:
    struct Event {
        std::uint64_t ms{};
        Pose where{};
        std::string instance;
    };
    std::map<std::string, std::vector<Event>> bySession_;
};
struct WitnessVerdict {
    bool ok = false;
    std::string reason;
    int level = 0;  ///< the stars to raise the criminal to (at least)
};
/// One raise per criminal and crime per witnessCooldownMs, whoever reports it and however many NPCs saw it.
class WitnessBook {
  public:
    bool take(const std::string &criminal, Crime k, unsigned cooldownMs, std::uint64_t now) {
        auto &at = last_[{criminal, int(k)}];
        if (at && now >= at && now - at < cooldownMs) return false;
        at = std::max<std::uint64_t>(now, 1);
        return true;
    }
    /// At most `perMinute` accepted reports from one reporter in any minute (a client cannot keep framing others).
    bool reporterRoom(const std::string &reporter, int perMinute, std::uint64_t now) {
        auto &q = byReporter_[reporter];
        while (!q.empty() && (now < q.front() || now - q.front() >= 60000)) q.erase(q.begin());
        if (perMinute > 0 && int(q.size()) >= perMinute) return false;
        q.push_back(now);
        return true;
    }
    void forget(const std::string &session) {
        for (auto it = last_.begin(); it != last_.end();) it = it->first.first == session ? last_.erase(it) : std::next(it);
        byReporter_.erase(session);
    }

  private:
    std::map<std::pair<std::string, int>, std::uint64_t> last_;
    std::map<std::string, std::vector<std::uint64_t>> byReporter_;
};
/// Decides one "crime-witnessed" report: the reporter's game owns an NPC that saw `criminal` commit `crime`. The NPC must
/// be a server NPC the reporter's game runs now, alive, in the criminal's instance and within witnessNpcRangeM of it (0.2.43
/// final review: a client named any NPC). The criminal must be another living player in the same instance near the
/// reporter; a shooting must agree with its own weapon state (a shot or an aim just now, not a gun held), a punch too, a
/// killing with damage or a kill the server accepted from it near the NPC just now (not a car seat), and a punch on another
/// player (a fist fight) is never a crime. Charges the book only when accepted.
inline WitnessVerdict judgeWitness(const Config &c, const Body &reporter, const Body &criminal, Crime crime, const CrimeEvidence &e,
                                   WitnessBook &book, std::uint64_t now) {
    WitnessVerdict v;
    auto refuse = [&](const char *why) { v.reason = why; return v; };
    if (!c.enabled || !c.witnessReports) return refuse("witnesses-off");
    const int stars = crimeStars(c, crime);
    if (stars < 1) return refuse("no-stars");
    if (reporter.session == criminal.session || reporter.character == criminal.character) return refuse("self");
    if (!e.shared) return refuse("no-population");
    if (!e.npcFound) return refuse("no-such-npc");
    if (!e.npcOwned) return refuse("npc-not-yours");
    if (!e.npcAlive) return refuse("npc-dead");
    if (!reporter.supported || !criminal.supported) return refuse("unsupported");
    if (!criminal.alive) return refuse("criminal-dead");
    if (reporter.instance != criminal.instance || e.npcInstance != criminal.instance) return refuse("other-instance");
    if (distance(e.npcAt, criminal.pose) > c.witnessNpcRangeM) return refuse("npc-too-far");
    if (distance(reporter.pose, criminal.pose) > c.witnessApartM) return refuse("out-of-range");
    const bool fresh = e.known && now >= e.receivedMs && now - e.receivedMs <= c.witnessEvidenceMs;
    const auto recent = [&](std::uint64_t ms, std::uint64_t window) { return ms && now >= ms && now - ms <= window; };
    // A shot or an aim just now; holding a gun is no crime (a client without weapon states cannot back one).
    if (crime == Crime::shooting && !(e.known && (recent(e.lastShotMs, c.witnessEvidenceMs) || recent(e.lastAimMs, c.witnessEvidenceMs))))
        return refuse("no-shot");
    if (crime == Crime::melee) {
        if (e.lastPlayerMeleeMs && now >= e.lastPlayerMeleeMs && now - e.lastPlayerMeleeMs <= c.witnessEvidenceMs)
            return refuse("fist-fight");
        if (e.known && !(fresh && (e.melee || e.armed))) return refuse("no-melee");
    }
    if (crime == Crime::theft && e.known && !(fresh && e.inVehicle)) return refuse("not-in-a-car");  // just got in (a framed driver: no)
    // A killing: damage or a kill the server accepted from the criminal near the witness just now (a car seat is not one).
    if (crime == Crime::killing && !recent(e.violenceMs, c.witnessKillEvidenceMs)) return refuse("no-violence");
    if (!book.reporterRoom(reporter.session, c.witnessReporterPerMinute, now)) return refuse("reporter-limit");  // no harassing
    if (!book.take(criminal.session, crime, c.witnessCooldownMs, now)) return refuse("already-raised");
    v.ok = true;
    v.level = std::min(stars, maxWanted);
    return v;
}

// ---- Shared wanted level -----------------------------------------------------------------------------------

/// A playing character as the wanted pass sees it.
struct Participant {
    std::string session;
    Pose pose{};
    std::string instance, vehicle;  ///< vehicle: the vehicle id it sits in ("" on foot)
    bool alive = true;
    bool shielded = false;          ///< under spawn protection: given no stars
    bool supported = true;          ///< its client declared combat support: only such players share stars
};

/// A change of a session's effective wanted level, for its notice.
struct WantedChange {
    std::string session;
    int level = 0;             ///< the effective level now
    int was = 0;               ///< before
    std::string source;        ///< "own" (its game), "shared" (from origin), "cleared"
    std::string origin;        ///< the session it shares with ("" for own or cleared)
    std::string reason;        ///< for a clear: "escaped", "origin-cleared", "death", "left", "server"
};

class WantedBook {
  public:
    explicit WantedBook(const Config *config = nullptr) : c_(config) {}
    void setConfig(const Config *config) { c_ = config; }

    int level(const std::string &s) const {
        const auto it = s_.find(s);
        return it == s_.end() ? 0 : std::max(it->second.own, it->second.shared);
    }
    int own(const std::string &s) const {
        const auto it = s_.find(s);
        return it == s_.end() ? 0 : it->second.own;
    }
    // Server-raised crimes use a non-session origin. They need their own patrol.
    // A real passenger share must not multiply the driver's police units.
    int dispatchLevel(const std::string &s) const {
        const auto it = s_.find(s);
        if (it == s_.end()) return 0;
        const auto &w = it->second;
        return w.origin.starts_with('@') ? std::max(w.own, w.shared) : w.own;
    }
    std::string origin(const std::string &s) const {
        const auto it = s_.find(s);
        return it == s_.end() || !it->second.shared ? std::string{} : it->second.origin;
    }

    /// What the session's own game shows (0..5), at `now` (server ms). A level above what the server already gives
    /// it is its own crime; 0 means its game lost the police: its own stars end, and so do shared stars, for good
    /// (the origin's present wanted episode is not shared with it again). One change of a player's own level per
    /// wantedChangeMinMs: a report in between waits, and the latest one is applied by a later pass (share).
    /// Right after the server changed the session's level, a report of what its game showed before (the old stars
    /// after a clear, fewer stars after a share) is ignored until its game shows the change or wantedSettleMs pass.
    void observe(const std::string &s, int reported, std::uint64_t now = 0) { report(s, s_[s], std::clamp(reported, 0, maxWanted), now); }

    /// One pass over every playing character (four a second): reports that waited for the rate limit are applied,
    /// then each origin (own stars >= wantedShareMinLevel) shares with the alive players in its vehicle, in its
    /// instance, except protected players and players who lost the police during this wanted episode of the
    /// origin. No chains: only own stars spread.
    void share(const std::vector<Participant> &players, std::uint64_t now = 0) {
        for (auto &[s, w] : s_)
            if (w.pending >= 0 && !limited(w, now)) report(s, w, std::exchange(w.pending, -1), now);
        if (!c_ || !c_->wantedShare || !c_->wantedShareVehicle) return;
        for (const auto &o : players) {
            const int own = this->own(o.session);
            if (!o.alive || !o.supported || o.vehicle.empty() || own < std::max(1, c_->wantedShareMinLevel)) continue;
            const int target = std::clamp(own - std::max(0, c_->wantedShareDrop), 1, std::clamp(c_->wantedShareMaxLevel, 1, maxWanted));
            for (const auto &p : players) {
                if (p.session == o.session || !p.alive || !p.supported || p.shielded || p.instance != o.instance || p.vehicle != o.vehicle) continue;
                auto &w = s_[p.session];
                if (w.escapedFrom == o.session) continue;
                if (w.shared >= target && !w.origin.empty() && w.origin != o.session) continue;  // a higher origin holds it
                if (w.shared == target && w.origin == o.session) continue;
                const int before = std::max(w.own, w.shared);
                w.shared = target;
                w.origin = o.session;
                settle(w, before, now);
                emit(p.session, before, "");
            }
        }
    }

    /// A resource raised the session's level (online.robberies's alarm): given as a shared level whose origin is
    /// "@<label>" (never a session), so the player's game raises its stars as for a vehicle share and the server's police
    /// come. Never lowers. Its game losing the police ends it like any shared level (reported 0: "escaped"). True when
    /// the session has at least `level` now.
    bool raise(const std::string &s, int level, const std::string &label, std::uint64_t now = 0) {
        level = std::clamp(level, 0, maxWanted);
        auto &w = s_[s];
        const int before = std::max(w.own, w.shared);
        if (level <= before) return before >= level;
        w.shared = level;
        w.origin = "@" + label;
        w.pending = -1;
        settle(w, before, now);
        emit(s, before, "");
        return true;
    }

    /// The session's stars end at once (death, leaving, an operator): its own, any it shares, and every
    /// player's stars it was the origin of.
    void clear(const std::string &s, const std::string &reason, std::uint64_t now = 0) {
        const auto it = s_.find(s);
        if (it == s_.end()) return;
        const int before = std::max(it->second.own, it->second.shared);
        endOrigin(s, "origin-cleared", now);
        it->second.own = it->second.shared = 0;
        it->second.origin.clear();
        it->second.pending = -1;
        settle(it->second, before, now);
        emit(s, before, reason);
    }
    /// The session left: clear, and forget it.
    void forget(const std::string &s, std::uint64_t now = 0) {
        clear(s, "left", now);
        s_.erase(s);
        changes_.erase(std::remove_if(changes_.begin(), changes_.end(), [&](const WantedChange &c) { return c.session == s; }), changes_.end());
    }
    std::vector<WantedChange> takeChanges() { return std::exchange(changes_, {}); }

  private:
    struct State {
        int own = 0, shared = 0;
        std::string origin;
        std::string escapedFrom;      ///< lost the police while sharing this origin's present episode: not shared again
        int pending = -1;             ///< a report waiting for the rate limit (-1 none)
        std::uint64_t changedAt = 0;  ///< when a report last changed its own level (0 never)
        int staleLo = 1, staleHi = 0; ///< reports in this range are the game's view from before the server's change ...
        std::uint64_t settleUntil = 0;  ///< ... until then (0: none)
    };
    void report(const std::string &s, State &w, int reported, std::uint64_t now) {
        if (w.settleUntil) {
            if (now < w.settleUntil && reported >= w.staleLo && reported <= w.staleHi) return;  // from before the change
            w.settleUntil = 0;  // its game shows the change (or the window passed): believed again
        }
        if (limited(w, now)) {
            w.pending = reported;
            return;
        }
        w.pending = -1;
        apply(s, w, reported, now);
    }
    /// The server just moved the session's level from `before`: what its game still shows meanwhile is not news.
    void settle(State &w, int before, std::uint64_t now) {
        const int level = std::max(w.own, w.shared);
        if (!c_ || !c_->wantedSettleMs || level == before) return;
        w.staleLo = level > before ? 0 : level + 1;
        w.staleHi = level > before ? level - 1 : before;
        w.settleUntil = std::max<std::uint64_t>(now + c_->wantedSettleMs, 1);
    }
    bool limited(const State &w, std::uint64_t now) const {
        const unsigned gap = c_ ? c_->wantedChangeMinMs : 0;
        return gap && w.changedAt && now - std::min(now, w.changedAt) < gap;
    }
    void apply(const std::string &s, State &w, int reported, std::uint64_t now) {
        const int before = std::max(w.own, w.shared);
        if (reported == 0) {
            if (!before) return;
            if (w.own) endOrigin(s, "origin-cleared", now);
            w.own = 0;
            if (w.shared) {  // anyone can lose shared stars, next to the origin or not, and stays clear
                w.escapedFrom = w.origin;
                w.shared = 0;
                w.origin.clear();
            }
            w.changedAt = std::max<std::uint64_t>(now, 1);
            emit(s, before, "escaped");
        } else if (reported > before || (w.own && reported < w.own)) {  // its own crime, or its game lowered it
            w.own = reported;
            w.changedAt = std::max<std::uint64_t>(now, 1);
            emit(s, before, "");
        }
    }
    /// The origin's wanted episode ended: its sharers clear, and those who escaped it may share its next one.
    void endOrigin(const std::string &origin, const char *reason, std::uint64_t now) {
        for (auto &[s, w] : s_) {
            if (w.escapedFrom == origin) w.escapedFrom.clear();
            if (s != origin && w.shared && w.origin == origin) {
                const int before = std::max(w.own, w.shared);
                w.shared = 0;
                w.origin.clear();
                settle(w, before, now);
                emit(s, before, reason);
            }
        }
    }
    void emit(const std::string &s, int before, const std::string &reason) {
        const auto &w = s_[s];
        const int now = std::max(w.own, w.shared);
        if (now == before) return;
        WantedChange c{s, now, before, now == 0 ? "cleared" : w.own >= w.shared ? "own" : "shared",
                       now && w.shared > w.own ? w.origin : std::string{}, now == 0 ? (reason.empty() ? "server" : reason) : std::string{}};
        // One change per session per batch: the latest level, the first level it had.
        for (auto &old : changes_)
            if (old.session == s) {
                c.was = old.was;
                old = c;
                return;
            }
        changes_.push_back(std::move(c));
    }
    const Config *c_;
    std::map<std::string, State> s_;
    std::vector<WantedChange> changes_;
};

// ---- Regeneration, respawn points and items ------------------------------------------------------------------

/// How much health a regeneration tick adds now (0: none). `lastDamage` 0: never damaged.
inline int regenAmount(const Config &c, int health, int maxHealth, std::uint64_t lastDamage, std::uint64_t now) {
    if (!c.enabled || !c.regen || maxHealth <= 0 || health <= 0 || c.regenPerTick <= 0) return 0;
    if (lastDamage && now - std::min(now, lastDamage) < c.regenDelayMs) return 0;
    const int cap = std::clamp(maxHealth * std::clamp(c.regenCapPercent, 0, 100) / 100, 0, maxHealth);
    return health >= cap ? 0 : std::min(c.regenPerTick, cap - health);
}

/// PvP protection (0.2.43): each player's own switch, server-side. Turning it on is refused while the player is wanted
/// or within pvpProtectionCombatMs of a hit between players (dealt or taken), so it is no way out of a fight; every
/// change waits pvpProtectionCooldownMs after the last one (either way), so it cannot be flicked around a fight. Turning
/// it off is never refused for being wanted or fighting (it only makes the player vulnerable), only by the cooldown.
/// A character starts with pvpProtectionDefault and may change it at once; it keeps its state across reconnects.
struct PvpAnswer {
    bool ok = false;       ///< the switch is now as asked
    bool changed = false;  ///< it changed (ok and not already so)
    bool on = false;       ///< the switch after the request
    std::string reason;    ///< refused: "off", "cooldown", "wanted", "in-combat"
    std::uint64_t waitMs = 0;  ///< cooldown / in-combat: how long until it may change
};
class PvpBook {
  public:
    /// A character joined (activated; keyed by character id). The first time this server run, its switch starts at the
    /// server's default; a character that comes back (a reconnect, a character switch) keeps its switch, its cooldown
    /// and its last fight, so leaving is no way round the rules.
    void join(const Config &c, const std::string &s) {
        if (!e_.contains(s)) e_[s] = Entry{c.pvpProtection && c.pvpProtectionDefault, 0, 0};
    }
    void forget(const std::string &s) { e_.erase(s); }
    /// The switch (whether it counts also depends on the menu policy: the caller asks).
    bool on(const std::string &s) const { const auto it = e_.find(s); return it != e_.end() && it->second.on; }
    /// A hit between players was accepted: both sides fought now.
    void fought(const std::string &s, std::uint64_t now) {
        if (const auto it = e_.find(s); it != e_.end()) it->second.foughtAt = now ? now : 1;
    }
    /// Switched off by the server (the menu policy took the feature away, or PvP protection was switched off on the
    /// server). True when it was on. No cooldown: the player did not ask.
    bool forceOff(const std::string &s) {
        const auto it = e_.find(s);
        if (it == e_.end() || !it->second.on) return false;
        it->second.on = false;
        return true;
    }
    PvpAnswer request(const Config &c, const std::string &s, bool want, int wantedLevel, std::uint64_t now) {
        PvpAnswer a;
        auto it = e_.find(s);
        if (it == e_.end()) it = e_.emplace(s, Entry{false, 0, 0}).first;
        Entry &e = it->second;
        a.on = e.on;
        if (!c.pvpProtection) {
            if (want) { a.reason = "off"; return a; }
            e.on = a.on = false;  // nothing to switch off on such a server
            a.ok = true;
            return a;
        }
        if (want == e.on) { a.ok = true; return a; }
        if (e.changedAt && now - std::min(now, e.changedAt) < c.pvpProtectionCooldownMs) {
            a.reason = "cooldown";
            a.waitMs = c.pvpProtectionCooldownMs - (now - e.changedAt);
            return a;
        }
        if (want && wantedLevel > 0) { a.reason = "wanted"; return a; }
        if (want && e.foughtAt && now - std::min(now, e.foughtAt) < c.pvpProtectionCombatMs) {
            a.reason = "in-combat";
            a.waitMs = c.pvpProtectionCombatMs - (now - e.foughtAt);
            return a;
        }
        e.on = a.on = want;
        e.changedAt = now ? now : 1;
        a.ok = a.changed = true;
        return a;
    }

  private:
    struct Entry {
        bool on = false;
        std::uint64_t changedAt = 0, foughtAt = 0;
    };
    std::map<std::string, Entry> e_;
};

/// Spawn protection (audit 0.2.40 S4): it counts from when the player is back in the shared world, not from the
/// server's respawn decision. Where the server admits a respawned player again (runtime readiness with runtime
/// respawn), the death screen, the restart and the placement come first, so the protection waits for that
/// admission (at most admissionWaitMs, should it never come); elsewhere the player is back at once.
class SpawnShield {
  public:
    static constexpr unsigned admissionWaitMs = 120000;
    void respawned(const std::string &s, unsigned protectMs, bool awaitAdmission, std::uint64_t now) {
        if (!protectMs) { e_.erase(s); return; }
        e_[s] = {now + protectMs + (awaitAdmission ? admissionWaitMs : 0), awaitAdmission};
    }
    /// The player entered the shared world (every admission; only one after a respawn matters).
    void admitted(const std::string &s, unsigned protectMs, std::uint64_t now) {
        const auto it = e_.find(s);
        if (it == e_.end() || !it->second.awaiting) return;
        it->second = {now + protectMs, false};
    }
    std::uint64_t until(const std::string &s) const {
        const auto it = e_.find(s);
        return it == e_.end() ? 0 : it->second.until;
    }
    bool awaiting(const std::string &s) const {
        const auto it = e_.find(s);
        return it != e_.end() && it->second.awaiting;
    }
    /// It attacked someone, or left: no protection.
    void end(const std::string &s) { e_.erase(s); }

  private:
    struct Entry { std::uint64_t until = 0; bool awaiting = false; };
    std::map<std::string, Entry> e_;
};

/// Teleport protection (2026-12-15). The server's word on when a player was teleported and until when it is
/// protected. Two ways in: an admission somewhere else than the player was (server/main.cpp: the join, a respawn, a home
/// placement), and moved(): the server's own position of the player jumping farther than it could have travelled
/// between two passes (a home door, a race respawn, a menu teleport, the game's own respawn).
class TeleportGuard {
  public:
    /// Which sample of the game a position comes from (World: Marker::sampleMs, the server time it arrived, and
    /// sampleTime, its client time). Both 0: a position not from samples (the check time is all there is).
    struct Sample {
        std::uint64_t receivedMs = 0;
        std::int64_t clientMs = 0;
    };
    /// A position of a playing session (the 4 Hz pass). True when it jumped: at least `detectM` from the last one and
    /// farther than twice the distance its speed covers in the time between, plus 5 m.
    /// 0.2.43 r3 review (a Wi-Fi blip while driving read as a teleport): the time between is the time between the two
    /// game samples, not between two passes. During a gap the server's marker holds still and its speed reads 0, so the
    /// passes saw a car stand and then jump. Now a pass with no new sample and the marker held where it was judges and
    /// records nothing, so the last moving position stays the base; the next sample is judged against it over the whole
    /// gap (the longest of the gap by passes, by arrival time and by client time, so a late or bunched sample never
    /// shortens it) at the fastest speed seen since. A marker that moves with no new sample (reckoning on after a sample,
    /// or a passenger pinned to its car) is judged pass by pass as before. It only decides teleport protection (and its
    /// heal): a miss costs nothing, a false hit heals.
    // GCC: a nested struct's member initializers are not usable in a default argument of the enclosing class, so the
    // sample-less call is an overload.
    bool moved(const std::string &s, const Pose &p, float speedMps, float detectM, std::uint64_t now) {
        return moved(s, p, speedMps, detectM, now, Sample{});
    }
    bool moved(const std::string &s, const Pose &p, float speedMps, float detectM, std::uint64_t now, Sample sample) {
        const float speed = std::isfinite(speedMps) ? std::max(speedMps, 0.f) : 0.f;
        auto &t = last_[s];
        const bool sameSample = t.at && sample.receivedMs && sample.receivedMs == t.sample.receivedMs;
        if (sameSample && distance(t.pose, p) < .05f) return false;  // held: nothing new (a gap, or standing between samples)
        bool jump = false;
        if (t.at) {
            std::uint64_t gapMs = now - std::min(now, t.at);
            if (!sameSample && sample.receivedMs && t.sample.receivedMs)
                gapMs = std::max(gapMs, sample.receivedMs - std::min(sample.receivedMs, t.sample.receivedMs));
            if (!sameSample && sample.clientMs && t.sample.clientMs && sample.clientMs > t.sample.clientMs)
                gapMs = std::max(gapMs, std::uint64_t(sample.clientMs - t.sample.clientMs));
            const float travel = std::max(speed, t.speed) * (float(gapMs) / 1000.f) * 2.f + 5.f;
            jump = distance(t.pose, p) > std::max(detectM, travel);
        }
        t = {p, sameSample ? std::max(t.speed, speed) : speed, std::max<std::uint64_t>(now, 1), sample};
        return jump;
    }
    /// The session is not in the world (loading, dead with runtime respawn): its next position starts afresh.
    void lost(const std::string &s) { last_.erase(s); }
    /// Protected from now for `ms` (a later teleport extends it; 0 ms: nothing).
    void begin(const std::string &s, unsigned ms, std::uint64_t now) {
        if (!ms) return;
        auto &u = until_[s];
        u = std::max(u, now + ms);
    }
    std::uint64_t until(const std::string &s) const {
        const auto it = until_.find(s);
        return it == until_.end() ? 0 : it->second;
    }
    bool active(const std::string &s, std::uint64_t now) const { return until(s) > now; }
    /// It attacked someone: no protection.
    void end(const std::string &s) { until_.erase(s); }
    void forget(const std::string &s) { until_.erase(s); last_.erase(s); }

  private:
    struct Last { Pose pose{}; float speed = 0; std::uint64_t at = 0; Sample sample{}; };
    std::map<std::string, Last> last_;
    std::map<std::string, std::uint64_t> until_;
};

/// Whether a teleport heals to full: yes, unless another player hit the character within teleportHealLockMs
/// (`lastPlayerHit` 0: never). The protection itself applies either way.
inline bool teleportHeals(const Config &c, std::uint64_t lastPlayerHit, std::uint64_t now) {
    return !lastPlayerHit || !c.teleportHealLockMs || now - std::min(now, lastPlayerHit) >= c.teleportHealLockMs;
}

/// Where a character comes back: the nearest of the configured respawn points and its home to where it died, or its home
/// whatever the distance with respawnHomeFirst. Nothing when there is neither (the server's ordinary spawn then applies).
inline std::optional<Pose> respawnTarget(const Config &c, std::optional<Pose> died, std::optional<Pose> home) {
    std::vector<Pose> options;
    for (const auto &p : c.respawnPoints) options.push_back(p.pose);
    if (c.respawnAtHome && home && c.respawnHomeFirst) return *home;
    if (c.respawnAtHome && home) options.push_back(*home);
    if (options.empty()) return std::nullopt;
    if (!died) return options.front();
    return *std::min_element(options.begin(), options.end(), [&](const Pose &a, const Pose &b) { return distance(a, *died) < distance(b, *died); });
}

/// Item uses per character: a stock per life and a cooldown per item.
class ItemBook {
  public:
    struct Use { bool ok = false; std::string reason; const Item *item = nullptr; int left = 0; };
    Use use(const Config &c, const std::string &character, const std::string &name, std::uint64_t lastDamage, std::uint64_t now) {
        Use u;
        const auto it = std::find_if(c.items.begin(), c.items.end(), [&](const Item &i) { return i.name == name; });
        if (!c.enabled || it == c.items.end()) { u.reason = "unknown-item"; return u; }
        if (c.itemCombatLockMs && lastDamage && now - std::min(now, lastDamage) < c.itemCombatLockMs) { u.reason = "in-combat"; return u; }
        auto &s = stock_[character][name];
        if (s.used >= it->perLife) { u.reason = "none-left"; return u; }
        if (s.at && now - std::min(now, s.at) < it->cooldownMs) { u.reason = "cooldown"; return u; }
        ++s.used;
        s.at = now;
        u.ok = true;
        u.item = &*it;
        u.left = it->perLife - s.used;
        return u;
    }
    /// A use the vitals service refused (full health, dead): give it back.
    void refund(const std::string &character, const std::string &name) {
        auto &s = stock_[character][name];
        if (s.used) --s.used;
        s.at = 0;
    }
    int left(const Config &c, const std::string &character, const std::string &name) const {
        const auto it = std::find_if(c.items.begin(), c.items.end(), [&](const Item &i) { return i.name == name; });
        if (it == c.items.end()) return 0;
        const auto ch = stock_.find(character);
        if (ch == stock_.end()) return it->perLife;
        const auto s = ch->second.find(name);
        return s == ch->second.end() ? it->perLife : std::max(0, it->perLife - s->second.used);
    }
    void restock(const std::string &character) { stock_.erase(character); }

  private:
    struct Stock { int used = 0; std::uint64_t at = 0; };
    std::map<std::string, std::map<std::string, Stock>> stock_;
};

/// NPC loot (0.2.42): a rise of the game's own wallet ("cash-observed <dollars> [<kills> <ped epoch>]") right after an
/// NPC kill of the player's is cash picked up from that NPC (audit 0.2.42: before, any rise counted: an ATM, a saved
/// game, a story character switch, one's own dropped cash, the creator's body coming back with the wallet). Per
/// session: the baseline (the wallet reported last; the first report after a reset only sets it), the kill count and
/// ped epoch its game reported last, and the rises the latest kills allow for kill_window_s. The server adds the
/// hour/day limits from the economy ledger and grants (server/combat.cpp).
class LootBook {
  public:
    enum class Outcome { tooFrequent, baseline, noLoot, off, fromZero, noKillData, noKill, tooLarge, credit };
    struct Report {
        std::int64_t cash = 0;   ///< dollars
        int kills = -1;          ///< the game's NPC kill serial (0-65535); -1: a game that reports no kills
        int body = -1;           ///< the game's ped epoch (0-65535); -1 with kills
    };
    struct Decision {
        Outcome outcome = Outcome::baseline;
        std::int64_t from = 0, rise = 0;  ///< dollars
        std::string key;                  ///< credit: names this pickup in the grant's request key (baseline token, kills, wallet)
        /// fromZero, but this body's wallet really was empty: a pickup (with `key`) if the server's own cash is 0 too.
        bool emptyPocket = false;
        bool bodyReset = false;           ///< the report carried another ped epoch: a new baseline
    };
    /// A wallet that comes back late (a new body, a loading game; the game module waits 3 s before it pays one in,
    /// adapters/larp/wallet_seed.hpp) has done so well within this.
    static constexpr std::uint64_t kEmptyPocketMs = 10000;
    /// Part of every baseline token: tokens of different server runs never meet.
    void salt(std::uint64_t s) { salt_ = s; }
    Decision observe(const Config &c, const std::string &session, const Report &r, bool dead, std::uint64_t now) {
        Decision d;
        auto &s = seen_[session];
        if (s.at && now - std::min(now, s.at) < 400) { d.outcome = Outcome::tooFrequent; return d; }  // client: 1/s; jitter-safe
        s.at = std::max<std::uint64_t>(now, 1);
        if (s.killAt && now - std::min(now, s.killAt) > c.lootKillWindowMs) {  // the kills' window has passed
            s.allowance = 0;
            s.killAt = 0;
        }
        if (r.kills >= 0) {
            // New kills (a 16-bit serial; a lower count is a restarted game module: nothing new) allow pickups for the
            // window. Kills while dead, or before the session's first report, allow nothing.
            const int fresh = s.kills < 0 ? 0 : (r.kills - s.kills + 65536) % 65536;
            if (fresh > 0 && fresh <= 100 && !dead) {
                s.killAt = std::max<std::uint64_t>(now, 1);
                s.allowance = std::min(s.allowance + fresh * c.lootPickupsPerKill, 5 * c.lootPickupsPerKill);
            }
            s.kills = r.kills;
            // Another ped or model (a creator or appearance body, a story character switch or reload, a revival): the
            // wallet it shows is not this character's last one.
            if (s.body >= 0 && r.body != s.body) {
                d.bodyReset = s.known || s.allowance;
                clear(s);
            }
            s.body = r.body;
        }
        // Dead, or the first report after a reset: the wallet only sets the baseline.
        if (dead || !s.known) {
            if (dead) clear(s);
            else {
                s.known = true;
                s.token = std::to_string(salt_) + "." + std::to_string(++baselines_);
            }
            s.last = r.cash;
            s.zeroAt = dead || r.cash ? 0 : std::max<std::uint64_t>(now, 1);
            d.outcome = Outcome::baseline;
            return d;
        }
        const std::uint64_t emptySince = s.zeroAt;
        s.zeroAt = r.cash ? 0 : s.zeroAt ? s.zeroAt : std::max<std::uint64_t>(now, 1);
        d.from = s.last;
        d.rise = r.cash - s.last;
        s.last = r.cash;
        if (d.rise <= 0) { d.outcome = Outcome::noLoot; return d; }  // a purchase or a loss: the baseline moves, nothing taken
        if (!c.lootEnabled) { d.outcome = Outcome::off; return d; }
        // A wallet that read 0 (the creator's body has none) and comes back is not a pickup. One that has read 0 for a
        // while in this same body is an empty pocket: a rise after a kill made meanwhile is what that NPC dropped
        // (0.2.49, a server owner's report: every pickup at exactly $0 was lost). Always with a kill, whatever
        // lootRequireKill says, and only the caller knows the server's own cash.
        if (d.from == 0) {
            d.outcome = Outcome::fromZero;
            d.emptyPocket = emptySince && now - std::min(now, emptySince) >= kEmptyPocketMs && r.kills >= 0 && s.allowance > 0 &&
                            s.killAt > emptySince && d.rise <= c.lootMaxPickup;
            if (d.emptyPocket) d.key = keyOf(s, r);
            return d;
        }
        if (c.lootRequireKill) {
            if (r.kills < 0) { d.outcome = Outcome::noKillData; return d; }
            if (s.allowance <= 0 || !s.killAt || now - std::min(now, s.killAt) > c.lootKillWindowMs) {
                d.outcome = Outcome::noKill;
                return d;
            }
        }
        if (d.rise > c.lootMaxPickup) { d.outcome = Outcome::tooLarge; return d; }
        d.outcome = Outcome::credit;
        d.key = keyOf(s, r);
        return d;
    }
    /// Shared world v1 (server/npc_combat.hpp): a kill of a server NPC the server credits to `session` (once per entity
    /// id: the killer its owner's game named, who engaged or hit it lately). Counts as one fresh kill of the game's own;
    /// the game module never counts SixM's own peds itself (combat_host.inl), so a shared NPC's kill counts once.
    void serverKill(const Config &c, const std::string &session, std::uint64_t now) {
        auto &s = seen_[session];
        s.killAt = std::max<std::uint64_t>(now, 1);
        s.allowance = std::min(s.allowance + c.lootPickupsPerKill, 5 * c.lootPickupsPerKill);
    }
    /// A rise was credited: one pickup of the kills' allowance is used.
    void credited(const Config &c, const std::string &session) {
        const auto it = seen_.find(session);
        if (it != seen_.end() && c.lootRequireKill && it->second.allowance > 0) --it->second.allowance;
    }
    /// The next report only sets the baseline and earlier kills allow nothing. True when that changed anything.
    bool reset(const std::string &session) {
        const auto it = seen_.find(session);
        if (it == seen_.end()) return false;
        const bool had = it->second.known || it->second.allowance;
        clear(it->second);
        return had;
    }
    void forget(const std::string &session) { seen_.erase(session); }
    int allowance(const std::string &session) const {
        const auto it = seen_.find(session);
        return it == seen_.end() ? 0 : it->second.allowance;
    }
    /// Dollars that may still be credited, given the dollars credited in the last hour and day.
    static std::int64_t room(const Config &c, std::int64_t hour, std::int64_t day) {
        return std::max<std::int64_t>(0, std::min(c.lootMaxHour - hour, c.lootMaxDay - day));
    }

  private:
    struct Seen {
        bool known = false;
        std::int64_t last = 0;
        std::uint64_t at = 0, killAt = 0, zeroAt = 0;  ///< zeroAt: this body's wallet has read 0 since (0: it does not)
        std::string token;
        int kills = -1, body = -1, allowance = 0;
    };
    static std::string keyOf(const Seen &s, const Report &r) {
        return s.token + ":" + std::to_string(r.kills) + ":" + std::to_string(r.cash);
    }
    static void clear(Seen &s) {
        s.known = false;
        s.zeroAt = 0;
        s.allowance = 0;
        s.killAt = 0;
    }
    std::map<std::string, Seen> seen_;
    std::uint64_t salt_ = 0, baselines_ = 0;
};

/// 0.2.43 robbery earnings: a resource's claim on a session's wallet rises (msix.combat.claim_cash; online.robberies
/// renews it every tick for a crew member inside a place being robbed). While it holds, a rise of the game's wallet is
/// the robbery's, never NPC loot: before, the till after a kill of the clerk or a guard was credited at once as NPC loot
/// (outside the take: not split, not lost on arrest or death) and a rise with [combat.loot] off reached nobody.
class CashClaims {
  public:
    static constexpr std::uint64_t kMaxMs = 60000;  ///< the longest one claim lasts (it is renewed while it applies)
    /// Claims the session's rises for `ms` from now (0: releases the claim).
    void claim(const std::string &session, std::uint64_t ms, std::uint64_t now) {
        if (!ms) { until_.erase(session); return; }
        until_[session] = now + std::min<std::uint64_t>(ms, kMaxMs);
    }
    bool claimed(const std::string &session, std::uint64_t now) const {
        const auto it = until_.find(session);
        return it != until_.end() && now < it->second;
    }
    void forget(const std::string &session) { until_.erase(session); }
    std::size_t size() const { return until_.size(); }

  private:
    std::map<std::string, std::uint64_t> until_;
};

/// Where a rise of the game's wallet goes ("cash-observed", server/combat.cpp), from the loot book's outcome:
///   loot      credited as NPC loot (its limits, its request key);
///   resources told as sixm.wallet.rise {session, character_id, rise, outcome} (online.robberies' take);
///   nothing   no rise, a baseline, too frequent (the next report carries it: the wallet is absolute), or a wallet that
///             read $0 before (a body's wallet coming back, or SixM paying the body's wallet in: never anyone's take).
/// A claimed rise always goes to resources (outcome "claimed"); from $0 only when the character has no SixM cash, so
/// it cannot be SixM paying its own cash into the body (wallet_seed.hpp pays only a character that has some).
struct RiseRoute {
    enum Kind { nothing, loot, resources };
    Kind kind = nothing;
    const char *outcome = "";
};
inline RiseRoute routeRise(LootBook::Outcome o, bool claimed, bool noServerCash) {
    using O = LootBook::Outcome;
    switch (o) {
        case O::tooFrequent: case O::baseline: case O::noLoot: return {};
        case O::fromZero: return claimed && noServerCash ? RiseRoute{RiseRoute::resources, "claimed"} : RiseRoute{};
        case O::off: return {RiseRoute::resources, claimed ? "claimed" : "loot-off"};
        case O::noKillData: return {RiseRoute::resources, claimed ? "claimed" : "no-kill-data"};
        case O::noKill: return {RiseRoute::resources, claimed ? "claimed" : "no-kill"};
        case O::tooLarge: return {RiseRoute::resources, claimed ? "claimed" : "too-large"};
        case O::credit: return claimed ? RiseRoute{RiseRoute::resources, "claimed"} : RiseRoute{RiseRoute::loot, "credit"};
    }
    return {};
}

}  // namespace sixm::combat
