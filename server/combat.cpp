// SixM Online crime and combat on the gameplay server (feature/combat). The rules are in
// server/combat_rules.hpp; this file binds them to the vitals, vehicle and instance services, the server's
// positions and the players' notices. Every call is made on the server's main loop thread.
//
// A client takes part only after "combat-client 1" (audit 0.2.40 S5): a 0.2.39 client never reports hits, ignores the
// server's death and keeps its game's recharge, so it is left out of damage between players and of shared stars. A
// client declares itself only while its game shows the server's health, and only a server whose [ui] profile is
// "online" accepts it (audit 0.2.40 S1): elsewhere the server neither regenerates nor heals with items nor applies
// player damage, and the game keeps its own recharge.
//
// Notices (the existing UI event form, to the character's own session):
//   player.wanted   {level, was, source: own|shared|cleared, origin (display name, or a raise's label with label = true), reason}
//   player.died     {cause, deaths, killer (display name, "" when not another player)}   (extended)
//   player.respawned {location, health, armor, protected_ms}                              (extended)
//   player.hit      {victim (display name), damage, killed} to the attacker of an accepted hit
//   player.pvp_protection {enabled, available} the player's PvP protection (0.2.43): at activation and on every change
// Resource events: sixm.wanted.changed {session, character_id, level, was, source, origin_session, reason}
//                  sixm.wallet.rise {session, character_id, rise, outcome}: a rise of the game's wallet no NPC loot explains
//                  sixm.combat.hit {attacker_session, victim_session, attacker, victim, kind, damage, killed}
#include <chrono>
#include <random>
#include "server/arena_service.hpp"
#include "server/capabilities.hpp"
#include "server/npc_api.hpp"
#include "server/npc_rate.hpp"
#include "shared/heading.hpp"
#include "shared/npc_behaviour.hpp"
#include "shared/json.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <iostream>

namespace sixm {
namespace gp = msix::gameplay;
using msix::script::Value;

namespace {
const Value &cfield(const Value &table, std::string_view key) {
    static const Value nil;
    const Value *v = table.find(key);
    return v != nullptr ? *v : nil;
}
std::string ctext(const Value &t, std::string_view key, std::string fallback = {}) {
    const Value &v = cfield(t, key);
    return v.is_string() ? v.as_string() : fallback;
}
std::int64_t cint(const Value &t, std::string_view key, std::int64_t fallback, std::int64_t lo, std::int64_t hi) {
    const Value &v = cfield(t, key);
    return std::clamp<std::int64_t>(v.is_number() ? v.as_int(fallback) : fallback, lo, hi);
}
double cnum(const Value &t, std::string_view key, double fallback, double lo, double hi) {
    const Value &v = cfield(t, key);
    const double d = v.is_number() ? v.as_number(fallback) : fallback;
    return std::isfinite(d) ? std::clamp(d, lo, hi) : fallback;
}
bool cbool(const Value &t, std::string_view key, bool fallback) {
    const Value &v = cfield(t, key);
    return v.is_bool() ? v.as_bool() : fallback;
}
template <class T> bool parseWord(const std::string &w, T &out, int base = 10) {
    if constexpr (std::is_floating_point_v<T>) {
        (void)base;
        auto [p, ec] = std::from_chars(w.data(), w.data() + w.size(), out);
        return ec == std::errc{} && p == w.data() + w.size() && std::isfinite(out);
    } else {
        auto [p, ec] = std::from_chars(w.data(), w.data() + w.size(), out, base);
        return ec == std::errc{} && p == w.data() + w.size();
    }
}
Pose poseOf(const gp::Location &l) { return {float(l.x), float(l.y), float(l.heading), float(l.z)}; }
}  // namespace

void GameplayCapabilities::readCombat(const Value &cfg) {
    const Value &c = cfield(cfg, "combat");
    combat::Config k;
    k.enabled = cbool(c, "enabled", false);
    k.pvp = cbool(c, "pvp", true);
    k.pvpProtection = cbool(c, "pvp_protection", true);
    k.pvpProtectionDefault = cbool(c, "pvp_protection_default", false);
    k.pvpProtectionCooldownMs = unsigned(cint(c, "pvp_protection_cooldown_s", 30, 0, 3600) * 1000);
    k.pvpProtectionCombatMs = unsigned(cint(c, "pvp_protection_combat_s", 15, 0, 3600) * 1000);
    k.firearmDamage = int(cint(c, "firearm_damage", 20, 0, 1000));
    k.meleeDamage = int(cint(c, "melee_damage", 10, 0, 1000));
    k.firearmRangeM = float(cnum(c, "firearm_range_m", 150, 1, 2000));
    k.firearmConeDeg = float(cnum(c, "firearm_cone_deg", 100, 10, 180));
    k.meleeRangeM = float(cnum(c, "melee_range_m", 2.5, 0.5, 10));
    k.meleeRecoveryMs = unsigned(cint(c, "melee_recovery_ms", 700, 0, 10000));
    k.meleeConeDeg = float(cnum(c, "melee_cone_deg", 90, 10, 180));
    k.meleeFacingFreeM = float(cnum(c, "melee_facing_free_m", 1.5, 0, 5));
    k.rewindMs = unsigned(cnum(c, "rewind_ms", 500, 0, 1000));
    k.teleportProtectionMs = unsigned(cint(c, "teleport_protection_s", 15, 0, 120) * 1000);
    k.teleportDetectM = float(cnum(c, "teleport_detect_m", 50, 10, 10000));
    k.teleportHealLockMs = unsigned(cint(c, "teleport_heal_lock_s", 30, 0, 3600) * 1000);
    k.toleranceM = float(cnum(c, "tolerance_m", 3, 0, 50));
    k.hitsPerSecond = int(cint(c, "hits_per_second", 12, 1, 60));
    k.victimDamagePerSecond = int(cint(c, "victim_damage_per_second", 100, 0, 10000));
    k.spawnProtectionMs = unsigned(cint(c, "spawn_protection_s", 5, 0, 120) * 1000);
    k.regen = cbool(c, "regen", true);
    k.regenDelayMs = unsigned(cint(c, "regen_delay_s", 8, 0, 3600) * 1000);
    k.regenIntervalMs = unsigned(cint(c, "regen_interval_ms", 1000, 100, 60000));
    k.regenPerTick = int(cint(c, "regen_per_tick", 2, 0, 1000));
    k.regenCapPercent = int(cint(c, "regen_cap_percent", 50, 0, 100));
    k.respawnFallbackMs = unsigned(cint(c, "respawn_fallback_s", 30, 5, 3600) * 1000);
    k.respawnAtHome = cbool(c, "respawn_at_home", true);
    k.respawnHomeFirst = cbool(c, "respawn_home_first", false);
    k.playersTakedowns = cbool(c, "players_takedowns", false);
    k.playersPush = cbool(c, "players_push", false);
    // review fix 8: a car hitting another player hurts (GTA Online). 0.2.43 final review: off unless the server turns it
    // on (the SixM Online preset and mode do).
    k.vehicleHits = cbool(c, "vehicle_hits", false);
    k.vehicleReachM = float(cnum(c, "vehicle_reach_m", 12, 2, 50));
    k.vehicleMinSpeedMps = float(cnum(c, "vehicle_min_speed_mps", 2, 0, 30));
    k.vehicleKillMpsOnFoot = float(cnum(c, "vehicle_kill_mps_on_foot", 15, 3, 100));
    k.vehicleKillMpsSeated = float(cnum(c, "vehicle_kill_mps_seated", 30, 3, 150));
    k.witnessReports = cbool(c, "witness_reports", false);  // 0.2.43 final review: on in the SixM Online preset and mode only
    {
        const Value &w = cfield(c, "witness");
        k.witnessNpcRangeM = float(cnum(w, "npc_range_m", 40, 5, 150));
        k.witnessKillEvidenceMs = unsigned(cint(w, "kill_evidence_s", 10, 1, 60) * 1000);
        k.witnessStarsShooting = int(cint(w, "shooting", 1, 0, 5));
        k.witnessStarsMelee = int(cint(w, "assault", 1, 0, 5));
        k.witnessStarsTheft = int(cint(w, "car_theft", 1, 0, 5));
        k.witnessStarsKilling = int(cint(w, "killing", 2, 0, 5));
        k.witnessStarsExplosion = int(cint(w, "explosion", 2, 0, 5));
        k.witnessCooldownMs = unsigned(cint(w, "cooldown_s", 10, 1, 600) * 1000);
    }
    k.wantedClearOnDeath = cbool(c, "wanted_clear_on_death", true);
    k.itemCombatLockMs = unsigned(cint(c, "item_combat_lock_s", 0, 0, 600) * 1000);
    {
        const Value &l = cfield(c, "loot");
        k.lootEnabled = cbool(l, "enabled", true);
        k.lootRequireKill = cbool(l, "require_kill", true);
        k.lootMaxPickup = cint(l, "max_per_pickup", 2000, 0, 1000000);
        k.lootMaxHour = cint(l, "max_per_hour", 10000, 0, 10000000);
        k.lootMaxDay = cint(l, "max_per_day", 50000, 0, 100000000);
        k.lootKillWindowMs = unsigned(cint(l, "kill_window_s", 60, 1, 600) * 1000);
        k.lootPickupsPerKill = int(cint(l, "pickups_per_kill", 1, 1, 10));
        // The grant's request key carries a baseline token; this run's salt keeps tokens of different runs apart.
        std::random_device rd;
        loot_.salt((std::uint64_t(rd()) << 32) ^ rd());
    }
    if (const Value &w = cfield(c, "weapons"); w.is_map())
        for (const auto &e : w.as_map()) {
            std::uint32_t hash{};
            std::string key = e.key;
            if (key.starts_with("0x") || key.starts_with("0X")) key = key.substr(2);
            if (!parseWord(key, hash, 16) || !e.value.is_number())
                throw std::runtime_error("gameplay.toml [combat.weapons]: keys are weapon hashes \"0x1234ABCD\", values damage per hit");
            k.weaponDamage[hash] = int(std::clamp<std::int64_t>(e.value.as_int(0), 0, 1000));
        }
    if (const Value &points = cfield(c, "respawn_points"); points.is_array())
        for (const auto &p : points.as_array()) {
            const auto x = cfield(p, "x"), y = cfield(p, "y"), z = cfield(p, "z");
            if (!x.is_number() || !y.is_number() || !z.is_number())
                throw std::runtime_error("gameplay.toml [[combat.respawn_points]]: x, y and z are required");
            k.respawnPoints.push_back({ctext(p, "name", "respawn"),
                                       {float(x.as_number()), float(y.as_number()), normalHeading(cnum(p, "heading", 0, -720, 720)), float(z.as_number())}});
        }
    const Value &w = cfield(c, "wanted");
    k.wantedShare = cbool(w, "share", true);
    // 0.2.40 shared stars within a radius of the wanted player; anyone could push stars onto strangers that way
    // (audit 0.2.40 B2). Only vehicle occupants share now; an old radius_m is ignored.
    if (cnum(w, "radius_m", 0, 0, 1000) > 0)
        std::cout << "{\"event\":\"config_warning\",\"key\":\"combat.wanted.radius_m\",\"text\":\"ignored: stars are shared with vehicle occupants only\"}\n";
    k.wantedShareVehicle = cbool(w, "vehicle", true);
    k.wantedChangeMinMs = unsigned(cint(w, "min_change_ms", 1000, 0, 60000));
    k.wantedShareMinLevel = int(cint(w, "min_level", 1, 1, combat::maxWanted));
    k.wantedShareDrop = int(cint(w, "drop", 0, 0, combat::maxWanted - 1));
    k.wantedShareMaxLevel = int(cint(w, "max_level", combat::maxWanted, 1, combat::maxWanted));
    if (const Value &items = cfield(c, "items"); items.is_array())
        for (const auto &i : items.as_array()) {
            combat::Item item{ctext(i, "name"), int(cint(i, "health", 0, 0, 1000)), int(cint(i, "armor", 0, 0, 1000)),
                              int(cint(i, "per_life", 1, 1, 100)), unsigned(cint(i, "cooldown_s", 0, 0, 3600) * 1000)};
            if (!combat::validItemName(item.name) || (!item.health && !item.armor))
                throw std::runtime_error("gameplay.toml [[combat.items]]: a name (a-z, 0-9, _ and -) and health or armor are required");
            k.items.push_back(std::move(item));
        }
    combat_ = std::move(k);
    wanted_.setConfig(&combat_);

    // 0.2.43 weapon sync (server/weapon_rules.hpp, WEAPONS.md 3c): [weapons] which weapons other players are shown and
    // how fast they may fire; [combat] weapon_checks, the hit cross-check against that state (log only for now).
    weapons::Config wc;
    const Value &ws = cfield(cfg, "weapons");
    wc.enabled = cbool(ws, "enabled", true);
    wc.maxShotsPerSecond = int(cint(ws, "max_shots_per_second", 20, 1, 100));
    auto hashes = [&](const Value &list, const char *key, std::set<std::uint32_t> &out) {
        if (list.is_nil()) return;
        if (!list.is_array()) throw std::runtime_error(std::string("gameplay.toml [weapons] ") + key + ": a list of weapon hashes \"0x1234ABCD\"");
        for (const auto &e : list.as_array()) {
            std::uint32_t hash{};
            std::string word = e.is_string() ? e.as_string() : std::string();
            if (word.starts_with("0x") || word.starts_with("0X")) word = word.substr(2);
            if (!parseWord(word, hash, 16) || !hash)
                throw std::runtime_error(std::string("gameplay.toml [weapons] ") + key + ": a list of weapon hashes \"0x1234ABCD\"");
            out.insert(hash);
        }
    };
    if (const Value &allowed = cfield(ws, "allowed"); allowed.is_string()) {
        if (allowed.as_string() != "any") throw std::runtime_error("gameplay.toml [weapons] allowed: \"any\" or a list of weapon hashes");
    } else if (!allowed.is_nil()) {
        wc.allowAny = false;
        hashes(allowed, "allowed", wc.allowed);
    }
    hashes(cfield(ws, "deny"), "deny", wc.deny);
    if (const Value &pellets = cfield(ws, "pellets"); pellets.is_map())
        for (const auto &e : pellets.as_map()) {
            std::uint32_t hash{};
            std::string key = e.key;
            if (key.starts_with("0x") || key.starts_with("0X")) key = key.substr(2);
            if (!parseWord(key, hash, 16) || !e.value.is_number())
                throw std::runtime_error("gameplay.toml [weapons.pellets]: keys are weapon hashes \"0x1234ABCD\", values projectiles per shot");
            wc.pellets[hash] = int(std::clamp<std::int64_t>(e.value.as_int(1), 1, 32));
        }
    const std::string checks = ctext(c, "weapon_checks", "log");
    if (checks == "off") wc.checks = weapons::CheckMode::off;
    else if (checks == "log") wc.checks = weapons::CheckMode::log;
    else if (checks == "enforce") {
        // Enforcing refuses hits; 0.2.43 only logs, until the minimum client release sends weapon states (WEAPONS.md step 7).
        wc.checks = weapons::CheckMode::log;
        std::cout << "{\"event\":\"config_warning\",\"key\":\"combat.weapon_checks\",\"text\":\"enforce is not available yet: logging only\"}\n";
    } else
        throw std::runtime_error("gameplay.toml [combat] weapon_checks: \"off\", \"log\" or \"enforce\"");
    wc.aimConeDeg = float(cnum(c, "aim_cone_deg", 45, 5, 180));
    weapons_ = std::move(wc);
}

bool GameplayCapabilities::damageProtected(const std::string &session) const {
    const auto now = millis();
    return std::max<std::uint64_t>(shield_.until(session), teleport_.until(session)) > now;
}

int GameplayCapabilities::wantedLevel(const std::string &session) const { return wanted_.level(session); }
int GameplayCapabilities::dispatchWantedLevel(const std::string &session) const { return wanted_.dispatchLevel(session); }

/// What a raise without a label says: "Wanted: you are with a wanted crew".
static constexpr std::string_view kNoLabel = "a wanted crew";
bool GameplayCapabilities::raiseWanted(const std::string &session, int level, const std::string &label) {
    if (!combat_.enabled || !playing_.contains(session) || inArena(session)) return false;
    const bool ok = wanted_.raise(session, level, label.empty() ? std::string(kNoLabel) : label, millis());
    flushWanted();
    return ok;
}

bool GameplayCapabilities::explosionSeen(const std::string &session, const std::string &instance, float x, float y, float z) {
    const int stars = combat::crimeStars(combat_, combat::Crime::explosion);
    if (!combat_.enabled || !combat_.witnessReports || stars <= 0 || !npcApi_ || !playing_.contains(session) || deadSessions_.contains(session) || inArena(session)) return false;
    const auto witnesses = npcApi_->npcBodies(instance, x, y, z, combat_.witnessSceneM);
    const auto seer = std::find_if(witnesses.begin(), witnesses.end(), [](const NpcApi::Body &b) { return !b.car || std::hypot(b.vx, b.vy) > 1.f; });  // somebody on foot or driving
    if (seer == witnesses.end() || !witnessBook_.take(session, combat::Crime::explosion, combat_.witnessCooldownMs, millis())) return false;
    const bool raised = raiseWanted(session, stars, "witnessed explosion");
    std::cout << "{\"event\":\"crime_witnessed\",\"reporter\":\"\",\"criminal\":\"" << jsonEscape(session) << "\",\"crime\":\"explosion\",\"npc\":" << seer->entity
              << ",\"accepted\":true,\"raised\":" << (raised ? "true" : "false") << "}\n";
    return raised;
}

bool GameplayCapabilities::policeArrest(const std::string &session) {
    if (!combat_.enabled || !playing_.contains(session)) return false;
    const int level = wanted_.level(session);
    if (level <= 0) return false;
    wanted_.clear(session, "arrested", millis());
    flushWanted();
    resources_->emit("sixm.police.arrested", Value::map({{"session", session}, {"character_id", playing_.at(session)}, {"level", std::int64_t(level)}}));
    return true;
}

bool GameplayCapabilities::claimCash(const std::string &session, std::uint64_t ms) {
    if (!combat_.enabled || !playing_.contains(session)) return false;
    cashClaims_.claim(session, ms, millis());
    return true;
}

std::optional<Pose> GameplayCapabilities::respawnTarget(const std::string &session) const {
    const auto it = respawnTargets_.find(session);
    return it == respawnTargets_.end() ? std::nullopt : std::optional<Pose>(it->second);
}
void GameplayCapabilities::respawnAdmitted(const std::string &session, bool placed) {
    respawnTargets_.erase(session);
    if (!combat_.enabled) return;
    const bool respawned = shield_.awaiting(session);
    if (respawned) {
        shield_.admitted(session, combat_.spawnProtectionMs, millis());
        std::cout << "{\"event\":\"combat_protection\",\"session\":\"" << jsonEscape(session) << "\",\"ms\":" << combat_.spawnProtectionMs << "}\n";
    }
    teleport_.lost(session);  // its next position starts afresh: the admission itself is the teleport, if any
    if (placed || respawned) beginTeleportProtection(session, respawned ? "respawn" : "admission");
}

void GameplayCapabilities::beginTeleportProtection(const std::string &session, const char *why) {
    if (!combat_.enabled || inArena(session)) return;
    const auto playing = playing_.find(session);
    if (playing == playing_.end() || deadSessions_.contains(session)) return;
    const std::string &character = playing->second;
    // 0.2.43 final review: resources hear every teleport. why: admission, respawn, moved. "moved" is a guess from the
    // positions: never take anything from a player on it (0.2.43 r3: online.robberies no longer listens to this at all).
    if (resources_)
        resources_->emit("sixm.player.teleported", Value::map({{"session", session}, {"character_id", character}, {"why", std::string(why)}}));
    if (!combat_.teleportProtectionMs) return;
    const Id now = millis();
    teleport_.begin(session, combat_.teleportProtectionMs, now);
    // Full health, unless another player hit it lately: a teleport is no way out of a fight with full health.
    bool healed = false;
    const auto hit = lastPlayerHit_.find(character);
    if (combat::teleportHeals(combat_, hit == lastPlayerHit_.end() ? 0 : hit->second, now))
        if (auto v = vitals_->get(character); v && v.value().state == "alive" && v.value().health < v.value().max_health)
            healed = static_cast<bool>(vitals_->heal(character, v.value().max_health - v.value().health));
    const auto ms = std::int64_t(teleport_.until(session) - now);
    // The game keeps its player from harm for as long (a fall right after the placement left it at 1 HP).
    send(session, "player.protected", Value::map({{"ms", ms}, {"reason", "teleport"}}));
    std::cout << "{\"event\":\"teleport_protection\",\"session\":\"" << jsonEscape(session) << "\",\"why\":\"" << why << "\",\"ms\":" << ms
              << ",\"healed\":" << (healed ? "true" : "false") << "}\n";
}

void GameplayCapabilities::endProtection(const std::string &session) {
    shield_.end(session);
    if (!teleport_.active(session, millis())) return;
    teleport_.end(session);
    send(session, "player.protected", Value::map({{"ms", std::int64_t(0)}, {"reason", "attacked"}}));
}

void GameplayCapabilities::resendVitals(const std::string &session, const std::string &character) {
    if (auto v = vitals_->get(character)) send(session, "player.vitals", gp::to_value(v.value()));
}

std::string GameplayCapabilities::displayName(const std::string &session) const {
    if (const auto *ai = arenas_ ? arenas_->ai(session) : nullptr) return ai->name;
    if (!sessions_) return {};
    const auto info = sessions_->session(session);
    return info ? info->display_name : std::string{};
}

void GameplayCapabilities::sendWanted(const combat::WantedChange &c) {
    const auto character = playing_.count(c.session) ? playing_.at(c.session) : std::string{};
    // An origin "@<label>" is a resource's raise (raiseWanted), not a session: its label is shown.
    const bool labelled = c.origin.starts_with('@');
    const bool named = labelled && std::string_view(c.origin).substr(1) != kNoLabel;
    send(c.session, "player.wanted", Value::map({{"level", std::int64_t(c.level)}, {"was", std::int64_t(c.was)}, {"source", c.source},
                                                 {"origin", c.origin.empty() ? std::string{} : labelled ? c.origin.substr(1) : displayName(c.origin)},
                                                 {"label", named}, {"reason", c.reason}}));
    resources_->emit("sixm.wanted.changed", Value::map({{"session", c.session}, {"character_id", character}, {"level", std::int64_t(c.level)},
                                                        {"was", std::int64_t(c.was)}, {"source", c.source}, {"origin_session", labelled ? std::string{} : c.origin},
                                                        {"reason", c.reason}}));
    std::cout << "{\"event\":\"wanted\",\"session\":\"" << jsonEscape(c.session) << "\",\"level\":" << c.level << ",\"was\":" << c.was
              << ",\"source\":\"" << c.source << "\",\"origin\":\"" << jsonEscape(c.origin) << "\",\"reason\":\"" << c.reason << "\"}\n";
}

void GameplayCapabilities::flushWanted() {
    for (const auto &c : wanted_.takeChanges())
        if (playing_.contains(c.session)) sendWanted(c);
}

/// Vitals events that matter to combat: who died where, who came back where.
void GameplayCapabilities::combatEvent(std::string_view event, const Value &p) {
    if (!combat_.enabled) return;
    const std::string session = ctext(p, "session"), character = ctext(p, "character_id");
    const Id now = millis();
    if (event == "gameplay.player.damaged") {
        if (!character.empty()) lastDamaged_[character] = now;
    } else if (event == "gameplay.player.died") {
        if (!session.empty()) resetLoot(session, "death");
        if (!character.empty()) deadSince_[character] = now;
        if (pose_ && !session.empty())
            if (auto at = pose_(session)) {
                deathPose_[session] = at->pose;
                if (downedMode_ && !character.empty()) downedPositions_[character] = at->pose;
            }
        if (combat_.wantedClearOnDeath && !session.empty()) {
            wanted_.clear(session, "death", now);
            flushWanted();
        }
        if (inArena(session)) {  // killed by a resource (msix.vitals): the arena's death as any other
            const auto killer = sessions_->session_of_character(ctext(p, "source"));
            arenas_->died(session, killer ? *killer : std::string(), ctext(p, "cause"));
        }
    } else if (event == "gameplay.player.respawned") {
        if (!character.empty()) {
            deadSince_.erase(character);
            downedPositions_.erase(character);
            lastDamaged_.erase(character);
            if (!cbool(p, "revived", false)) items_.restock(character);
        }
        if (session.empty()) return;
        resetLoot(session, "respawn");
        if (const auto at = arenas_ ? arenas_->home(session) : std::nullopt) {  // whoever respawned them: they stay in the arena
            deathPose_.erase(session);
            if (!(runtimeAdmission_ && runtimeRespawn_)) deadSessions_.erase(session);
            respawnTargets_[session] = Pose{at->at.x, at->at.y, normalHeading(at->heading), at->at.z};
            return;
        }
        if (downedMode_) {
            const bool revived = cbool(p, "revived", false);
            deathPose_.erase(session);
            respawnTargets_.erase(session);
            deadSessions_.erase(session);
            shield_.respawned(session, combat_.spawnProtectionMs, runtimeAdmission_ && !revived, now);
            if (!revived) {
                // Use the location validated by msix.players.respawn, never
                // the usual nearest home or hospital for this mode.
                const auto &at = cfield(p, "location");
                if (at.is_map()) respawnTargets_[session] = Pose{
                    float(cnum(at, "x", 0, -1e9, 1e9)), float(cnum(at, "y", 0, -1e9, 1e9)),
                    float(normalHeading(cnum(at, "heading", 0, -360, 360))), float(cnum(at, "z", 0, -1e9, 1e9))};
            }
            return;
        }
        // Spawn protection from when it is back in the world: with runtime respawn on a server that admits players by
        // runtime readiness, that is its next admission (audit 0.2.40 S4).
        shield_.respawned(session, combat_.spawnProtectionMs, runtimeAdmission_ && runtimeRespawn_, now);
        // A respawn moves the player: teleport protection, from its admission where the server admits players by runtime
        // readiness (respawnAdmitted), from now otherwise.
        if (!(runtimeAdmission_ && runtimeRespawn_)) {
            deadSessions_.erase(session);  // vitals_changed (alive) may come after this event
            beginTeleportProtection(session, "respawn");
        }
        // Where it re-enters the shared world (server/main.cpp offers it as the spawn target).
        std::optional<Pose> home = home_ ? home_(session) : std::nullopt;
        std::optional<Pose> died;
        if (auto d = deathPose_.find(session); d != deathPose_.end()) died = d->second;
        if (auto target = combat::respawnTarget(combat_, died, home)) {
            respawnTargets_[session] = *target;
            std::cout << "{\"event\":\"combat_respawn_target\",\"session\":\"" << jsonEscape(session) << "\",\"x\":" << target->x << ",\"y\":"
                      << target->y << ",\"z\":" << target->z << ",\"died_known\":" << (died ? "true" : "false") << "}\n";
        }
        deathPose_.erase(session);
    }
}

void GameplayCapabilities::forgetCombat(const std::string &session) {
    wanted_.forget(session, millis());
    flushWanted();
    hitBudget_.forget(session);
    shield_.end(session);
    teleport_.forget(session);
    combatClients_.erase(session);
    deathPose_.erase(session);
    respawnTargets_.erase(session);
    wantedReportAt_.erase(session);
    hitReportAt_.erase(session);
    struckReportAt_.erase(session);
    witnessReportAt_.erase(session);
    playerMeleeAt_.erase(session);
    witnessBook_.forget(session);
    violence_.forget(session);
    npcLimits_.forget(session);
    loot_.forget(session);
    cashClaims_.forget(session);
    poseHistory_.forget(session);
    shotLedger_.forget(session);
    // PvP protection is kept by character (PvpBook::join): a reconnect keeps the switch, its cooldown and the last fight.
}

// ---- PvP protection (0.2.43) -----------------------------------------------------------------------------------

bool GameplayCapabilities::pvpProtected(const std::string &session) const {
    const auto playing = playing_.find(session);
    return playing != playing_.end() && !inArena(session) && combat_.enabled && combat_.pvpProtection && pvp_.on(playing->second) &&
           (!pvpAllowed_ || pvpAllowed_(session));
}

void GameplayCapabilities::sendPvp(const std::string &session, const char *why) {
    const bool available = combat_.enabled && combat_.pvpProtection && (!pvpAllowed_ || pvpAllowed_(session));
    auto data = Value::map({{"enabled", pvpProtected(session)}, {"available", available}});
    if (why) data = Value::map({{"enabled", pvpProtected(session)}, {"available", available}, {"why", std::string(why)}});
    send(session, "player.pvp_protection", data);
}

void GameplayCapabilities::pvpPolicyChanged(const std::string &session) {
    const auto playing = playing_.find(session);
    if (!combat_.enabled || playing == playing_.end()) return;
    if (pvpAllowed_ && !pvpAllowed_(session) && pvp_.forceOff(playing->second)) {
        std::cout << "{\"event\":\"pvp_protection\",\"session\":\"" << jsonEscape(session) << "\",\"enabled\":false,\"why\":\"menu-policy\"}\n";
        sendPvp(session, "menu-policy");  // the game says so to the player
        return;
    }
    sendPvp(session);  // available or not, as the policy says now
}

GameplayReply GameplayCapabilities::pvpProtection(const std::string &session, bool want) {
    if (!combat_.enabled) return {false, "Combat is off on this server: nobody can hurt you"};
    const auto playing = playing_.find(session);
    if (playing == playing_.end()) return {false, "Join the server's world first"};
    if (pvpAllowed_ && !pvpAllowed_(session)) return {false, "PvP Protection: Disabled on this server"};
    const auto a = pvp_.request(combat_, playing->second, want, wanted_.level(session), millis());
    auto seconds = [](std::uint64_t ms) { return std::to_string((ms + 999) / 1000); };
    if (!a.ok) {
        if (a.reason == "off") return {false, "PvP protection is off on this server"};
        if (a.reason == "cooldown") return {false, "PvP protection can be changed again in " + seconds(a.waitMs) + " s"};
        if (a.reason == "wanted") return {false, "Lose the police first: PvP protection can't be switched on while you're wanted"};
        if (a.reason == "in-combat") return {false, "You're in a fight: PvP protection can be switched on in " + seconds(a.waitMs) + " s"};
        return {false, "PvP protection was not changed"};
    }
    if (a.changed)
        std::cout << "{\"event\":\"pvp_protection\",\"session\":\"" << jsonEscape(session) << "\",\"enabled\":" << (a.on ? "true" : "false")
                  << ",\"why\":\"player\"}\n";
    sendPvp(session);
    if (!a.changed) return {true, a.on ? "PvP protection is already on" : "PvP protection is already off"};
    return {true, a.on ? "PvP protection on: other players can't hurt you, and you can't hurt them"
                       : "PvP protection off: other players can hurt you again"};
}

void GameplayCapabilities::resetLoot(const std::string &session, const char *why) {
    if (session.empty() || !loot_.reset(session)) return;
    std::cout << "{\"event\":\"npc_loot_reset\",\"session\":\"" << jsonEscape(session) << "\",\"why\":\"" << why << "\"}\n";
}

bool GameplayCapabilities::lootTotals(const std::string &character, const std::string &currency, std::int64_t &hour, std::int64_t &day) {
    hour = day = 0;
    auto *economy = services_->economy();
    const auto account = economy->account({"character", character}, currency, "cash");
    if (!account) return false;
    if (account.value().id.empty()) return true;  // no cash account yet: nothing credited
    // The ledger's times are the economy's clock: Unix milliseconds.
    const std::int64_t wall =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    constexpr std::size_t page = 1000;
    const auto lines = economy->ledger(account.value().id, page);
    if (!lines) return false;
    for (const auto &line : lines.value()) {  // newest first
        if (line.time < wall - 86400000) return true;
        if (line.actor != "server:npc-loot" || line.kind != "grant" || line.delta <= 0) continue;
        day += line.delta;
        if (line.time >= wall - 3600000) hour += line.delta;
    }
    return lines.value().size() < page;  // a full page all within the day: older lines of the day are not seen
}

void GameplayCapabilities::updateCombat() {
    if (!combat_.enabled) return;
    const Id now = millis();
    // Lag compensation: every player's server position, 20 times a second (PoseHistory).
    if (pose_ && combat_.rewindMs)
        for (const auto &[session, character] : playing_)
            if (const auto at = pose_(session)) poseHistory_.record(session, at->pose, now, at->speedMps);
    if (arenas_ && combat_.rewindMs)
        arenas_->eachAi([&](const arena::ai::Member &m) {
            poseHistory_.record(m.session, {m.origin.x, m.origin.y, normalHeading(m.heading), m.origin.z}, now, std::hypot(m.speed.x, m.speed.y, m.speed.z));
        });
    // Shared wanted level: four passes a second (vehicle occupants; reports held back by the rate limit).
    if (now >= nextWantedPass_) {
        nextWantedPass_ = now + 250;
        std::vector<combat::Participant> players;
        players.reserve(playing_.size());
        std::vector<std::string> jumped;
        for (const auto &[session, character] : playing_) {
            if (!pose_) break;
            const auto at = inArena(session) ? std::nullopt : pose_(session);
            if (!at) {  // not in the world (loading, dead with runtime respawn)
                teleport_.lost(session);
                continue;
            }
            // A jump of its position (a door, a race respawn, a menu teleport, the game's own respawn): a teleport.
            if (teleport_.moved(session, at->pose, at->speedMps, combat_.teleportDetectM, now, {at->sampleMs, at->sampleTime}) &&
                !deadSessions_.contains(session))
                jumped.push_back(session);
            const auto seat = vehicles_->seat_of(character);
            players.push_back({session, at->pose, instances_->of(character).instance, seat ? seat->vehicle_id : std::string{},
                               !deadSessions_.contains(session), shield_.until(session) > now, combatClients_.contains(session)});
        }
        wanted_.share(players, now);
        flushWanted();
        for (const auto &session : jumped) beginTeleportProtection(session, "moved");
    }
    // Regeneration and the respawn fallback: once per interval.
    if (now < nextRegen_) return;
    nextRegen_ = now + combat_.regenIntervalMs;
    for (const auto &[session, character] : playing_) {
        if (deadSessions_.contains(session)) {
            // Nobody respawned it (no lifecycle resource, or it failed): the server does, so a death never ends a session.
            const auto since = deadSince_.find(character);
            if (since == deadSince_.end()) deadSince_[character] = now;
            else if (now - since->second >= combat_.respawnFallbackMs) {
                deadSince_.erase(character);
                gp::Location where;
                if (!vitals_->spawn_points().empty()) where = vitals_->spawn_points().front().location;
                if (auto r = vitals_->respawn(character, where); r)
                    std::cout << "{\"event\":\"combat_respawn_fallback\",\"session\":\"" << jsonEscape(session) << "\"}\n";
            }
            continue;
        }
        if (inArena(session)) continue;
        if (!combatClients_.contains(session)) continue;  // its game would not show the server's health (S1)
        auto v = vitals_->get(character);
        if (!v || v.value().state != "alive") continue;
        const auto last = lastDamaged_.find(character);
        const int add = combat::regenAmount(combat_, int(v.value().health), int(v.value().max_health),
                                            last == lastDamaged_.end() ? 0 : last->second, now);
        if (add > 0) (void)vitals_->heal(character, add);
    }
}

// ---- Shared world v1: the server's NPCs in a fight (server/npc_combat.hpp, server/population_world.hpp) ------------------
// Notices: npc.hit {entity, attacker (player entity), weapon, damage, kind f|m} to the NPC's owner, for a hit another
// player's game reported on its copy. Log lines: npc_engage, npc_hit, npc_hit_refused, npc_body, npc_kill_credit.
GameplayReply GameplayCapabilities::npcCommand(const std::string &session, const std::vector<std::string> &words) {
    if (!npcApi_) return {false, "unsupported: this server runs no shared NPCs"};
    const auto playing = playing_.find(session);
    if (playing == playing_.end()) return {false, "no-character: choose a character first"};
    const std::string &character = playing->second;
    const Id now = millis();
    const std::string &name = words.front();
    std::uint64_t sessionId{};
    if (!parseWord(session, sessionId)) return {false, "unsupported"};
    const auto self = pose_ ? pose_(session) : std::nullopt;
    // The owner's body reports and releases need no position of the reporter (a death reported while its own game loads
    // must not be lost: 0.2.43 final review).
    if (!self && name != "npc-body" && name != "npc-release") return {false, "not in the world"};
    const std::string instance = instances_->of(character).instance;
    const bool alive = !deadSessions_.contains(session);
    const bool fight = name == "npc-engage" || name == "npc-hit";
    if (fight && !combat_.enabled) return {false, "combat is off on this server"};
    // 0.2.43 final review: limits per session and NPC (the parsed id) with bursts, over a bucket per session
    // (server/npc_rate.hpp); a state change to dead always passes. One npc-hit per session every 50 ms dropped the
    // second officer's hits of a flush, and one npc-body per NPC every 100 ms lost deaths.
    using L = combat::NpcReportLimits;
    if (name == "npc-zone") {  // npc-zone <p|c> <model hex> <x> <y> <z>: a person or car of the game's own population there
        std::uint64_t model{};
        float x{}, y{}, z{};
        const bool kindOk = words.size() == 6 && (words[1] == "p" || words[1] == "c");
        if (!kindOk || !parseWord(words[2], model, 16) || !parseWord(words[3], x) || !parseWord(words[4], y) || !parseWord(words[5], z))
            return {false, "usage: npc-zone <p|c> <model hex> <x> <y> <z>"};
        if (!npcLimits_.take(session, L::zone, 0, now)) return {false, "too frequent"};
        return npcApi_->npcZoneModel(sessionId, words[1] == "c", model, x, y, z) ? GameplayReply{true, "seen"} : GameplayReply{false, "refused"};
    }
    if (name == "npc-engage") {  // npc-engage <entity> <a|s|m>: the player aims at, shoots or swings at a server NPC's copy
        std::uint64_t entity{};
        if (words.size() != 3 || !parseWord(words[1], entity) || (words[2] != "a" && words[2] != "s" && words[2] != "m"))
            return {false, "usage: npc-engage <entity> <a|s|m>"};
        if (!npcLimits_.take(session, L::engage, entity, now)) return {false, "too frequent"};
        if (!alive) return {false, "dead"};
        const int reason = words[2] == "a" ? 1 : words[2] == "s" ? 2 : 3;
        const auto r = npcApi_->npcEngage(sessionId, entity, self->pose.x, self->pose.y, self->pose.z, instance, reason);
        if (r.error.empty() || npcLimits_.logDue(session, L::engage))
            std::cout << "{\"event\":\"npc_engage\",\"session\":\"" << jsonEscape(session) << "\",\"entity\":" << entity << ",\"reason\":\""
                  << words[2] << "\",\"accepted\":" << (r.error.empty() ? "true" : "false") << ",\"why\":\"" << jsonEscape(r.error) << "\"}\n";
        // Refused (another player holds the fight, a police officer, a clerk): the hits still count through npc-hit.
        return r.error.empty() ? GameplayReply{true, "engaged"} : GameplayReply{false, r.error};
    }
    if (name == "npc-hit") {  // npc-hit <entity> <weapon hex> <hits> <f|m>: a hit on a server NPC's copy
        std::uint64_t entity{};
        std::uint32_t weapon{};
        int hits{};
        if (words.size() != 5 || !parseWord(words[1], entity) || !parseWord(words[2], weapon, 16) || !parseWord(words[3], hits) ||
            (words[4] != "f" && words[4] != "m"))
            return {false, "usage: npc-hit <entity> <weapon hex> <hits> <f|m>"};
        if (!npcLimits_.take(session, L::hit, entity, now)) return {false, "too frequent"};
        const auto target = npcApi_->npcCombatTarget(entity);
        if (!target) return {false, "stale: no such NPC"};
        if (!target->alive) return {false, "dead"};
        const auto kind = words[4] == "m" ? combat::HitKind::melee : combat::HitKind::firearm;
        auto vitalsOf = [&](const std::string &c) { auto v = vitals_->get(c); return v && v.value().state == "alive"; };
        // The player-damage rules where they apply to an NPC: reach, facing, hits per report, the attacker's hit budget
        // and a damage budget per NPC. PvP protection, spawn protection and the PvP switch are about players: not here.
        // "combat-client" is about the player's own health shown in its game: not needed to hit an NPC (npcCombatCapability).
        const combat::Body attacker{session, character, instance, self->pose, self->speedMps, alive && vitalsOf(character), 0,
                                    static_cast<bool>(vehicles_->seat_of(character)), true, false};
        const std::string npc = "npc:" + std::to_string(entity);
        Pose at{};
        at.x = target->x, at.y = target->y, at.z = target->z;
        // 0.2.43 final review: the NPC's instance named as the attacker's is (instances_->of names the open world by the
        // default instance; NpcApi names it ""): every hit on an open-world NPC was refused as "other-instance".
        const combat::Body victim{npc, npc, target->instance.empty() ? instances_->default_instance() : target->instance, at, 0.f, true, 0,
                                  false, true, false};
        combat::HitVerdict verdict;
        if (combat_.pvp) verdict = combat::judgeHit(combat_, attacker, victim, kind, weapon, hits, hitBudget_, now);
        else {
            auto c = combat_;
            c.pvp = true;  // NPC damage does not depend on the PvP switch
            verdict = combat::judgeHit(c, attacker, victim, kind, weapon, hits, hitBudget_, now);
        }
        // The weapon-sync cross-check (WEAPONS.md, [combat] weapon_checks): logged as for hits on players.
        if (kind == combat::HitKind::firearm && self->weapon && weapons_.checks != weapons::CheckMode::off) {
            const auto &e = *self->weapon;
            const std::string finding = shotLedger_.check(weapons_, session, e, weapon, verdict.ok ? verdict.hits : hits,
                                                          target->x - self->pose.x, target->y - self->pose.y, now);
            if (!finding.empty() && (++weaponChecks_ <= 20 || weaponChecks_ % 50 == 1))
                std::cout << "{\"event\":\"weapon_check\",\"mode\":\"" << weapons::modeName(weapons_.checks) << "\",\"session\":\""
                          << jsonEscape(session) << "\",\"finding\":\"" << finding << "\",\"target\":\"npc\",\"hit_accepted\":"
                          << (verdict.ok ? "true" : "false") << ",\"logged\":" << weaponChecks_ << "}\n";
            if (verdict.ok && finding.empty()) shotLedger_.charge(weapons_, session, e, weapon, verdict.hits);
            if (verdict.ok && !finding.empty() && weapons_.checks == weapons::CheckMode::enforce) verdict = {false, finding};
        }
        if (!verdict.ok) {
            if (++hitRefusals_ <= 20 || hitRefusals_ % 50 == 1)
                std::cout << "{\"event\":\"npc_hit_refused\",\"session\":\"" << jsonEscape(session) << "\",\"entity\":" << entity
                          << ",\"reason\":\"" << verdict.reason << "\",\"refused\":" << hitRefusals_ << "}\n";
            return {false, verdict.reason};
        }
        violence_.record(session, at, victim.instance, now);  // crime witnesses: damage the server accepted (a killing)
        const auto owner = npcApi_->npcHitRoute(sessionId, entity);
        if (npcLimits_.logDue(session, L::hit))
            std::cout << "{\"event\":\"npc_hit\",\"session\":\"" << jsonEscape(session) << "\",\"entity\":" << entity << ",\"kind\":\""
                  << words[4] << "\",\"hits\":" << verdict.hits << ",\"damage\":" << verdict.damage << ",\"owner\":" << owner << "}\n";
        if (owner && verdict.damage > 0) {
            // 0.2.43 final review: only a weapon hash the server knows reaches the owner's game (else 0), the damage capped.
            const bool held = self->weapon && self->weapon->capable &&
                              (weapon == self->weapon->weapon || (weapon == self->weapon->previousWeapon && now <= self->weapon->previousUntil));
            const bool known = weapon && (held || combat_.weaponDamage.contains(weapon) || (!weapons_.allowAny && weapons_.allowed.contains(weapon)));
            const auto f = combat::forwardNpcHit(weapon, known, verdict.damage);
            send(std::to_string(owner), "npc.hit",
                 Value::map({{"entity", std::int64_t(entity)}, {"attacker", std::int64_t(npcApi_->playerEntityOf(sessionId))},
                             {"weapon", std::int64_t(f.weapon)}, {"damage", std::int64_t(f.damage)}, {"kind", std::string(words[4])}}));
        }
        return {true, owner ? "forwarded" : "hit"};
    }
    if (name == "npc-body") {  // npc-body <entity> <grant> <state> <x> <y> <z> <heading> <killer entity>: the owner's engine
        NpcApi::BodyReport q;
        q.session = sessionId;
        if (words.size() != 9 || !parseWord(words[1], q.entity) || !parseWord(words[2], q.grant) || !parseWord(words[3], q.state) ||
            !parseWord(words[4], q.x) || !parseWord(words[5], q.y) || !parseWord(words[6], q.z) || !parseWord(words[7], q.heading) ||
            !parseWord(words[8], q.killer))
            return {false, "usage: npc-body <entity> <grant> <state> <x> <y> <z> <heading> <killer entity>"};
        const bool clerk = q.state >= 1 && q.state <= 3;
        if (!clerk && !combat_.enabled) return {false, "combat is off on this server"};
        // A death is never dropped: the owner's game reports it once (BodyWatch) and it is final.
        if (!npcLimits_.take(session, L::body, q.entity, now, q.state == npcb::dead)) return {false, "too frequent"};
        const auto r = npcApi_->npcBody(q);
        if (r.died || r.credit || npcLimits_.logDue(session, L::body))  // a repeated or refused "dead" is throttled too
            std::cout << "{\"event\":\"npc_body\",\"session\":\"" << jsonEscape(session) << "\",\"entity\":" << q.entity << ",\"state\":"
                  << q.state << ",\"accepted\":" << (r.ok ? "true" : "false") << ",\"why\":\"" << jsonEscape(r.error) << "\",\"credit\":"
                  << r.credit << "}\n";
        if (!r.ok) return {false, r.error};
        if (r.credit) {  // loot: one NPC kill for the killer, once per entity id
            const std::string killer = std::to_string(r.credit);
            if (const auto kp = playing_.find(killer); kp != playing_.end()) {  // crime witnesses: a kill the server accepted
                Pose body{};
                body.x = q.x, body.y = q.y, body.z = q.z;
                violence_.record(killer, body, instances_->of(kp->second).instance, now);
            }
            if (combatClients_.contains(killer) && !deadSessions_.contains(killer)) {
                loot_.serverKill(combat_, killer, now);
                std::cout << "{\"event\":\"npc_kill_credit\",\"session\":\"" << jsonEscape(killer) << "\",\"entity\":" << q.entity
                          << ",\"allowance\":" << loot_.allowance(killer) << "}\n";
            }
            // Crime witnesses (2026-12-18 follow-up): an NPC another player's game runs was killed by this player: the
            // owner's engine saw it (the server credits the kill), so the killer gets the killing's stars, once per cooldown
            // (a raise to at least: its own game's report of the same crime never adds to it). The killer's own NPC: its own
            // game's law decides, as before.
            if (killer != session && combat_.witnessReports && playing_.contains(killer) && !deadSessions_.contains(killer) &&
                combat::crimeStars(combat_, combat::Crime::killing) > 0 &&
                witnessBook_.take(killer, combat::Crime::killing, combat_.witnessCooldownMs, now)) {
                const bool raised = raiseWanted(killer, combat::crimeStars(combat_, combat::Crime::killing), "witnessed killing");
                std::cout << "{\"event\":\"crime_witnessed\",\"reporter\":\"" << jsonEscape(session) << "\",\"criminal\":\"" << jsonEscape(killer)
                          << "\",\"crime\":\"killing\",\"npc\":" << q.entity << ",\"accepted\":true,\"raised\":" << (raised ? "true" : "false") << "}\n";
            }
        }
        return {true, r.died ? "dead" : "ok"};
    }
    if (name == "npc-adopt") {  // npc-adopt <site hex> <model hex> <x> <y> <z> <heading>: the robber's game took the clerk
        NpcApi::Adoption a;
        a.session = sessionId;
        if (words.size() != 7 || !parseWord(words[1], a.site, 16) || !parseWord(words[2], a.model, 16) || !parseWord(words[3], a.x) ||
            !parseWord(words[4], a.y) || !parseWord(words[5], a.z) || !parseWord(words[6], a.heading))
            return {false, "usage: npc-adopt <site hex> <model hex> <x> <y> <z> <heading>"};
        if (!npcLimits_.take(session, L::adopt, a.site, now)) return {false, "too frequent"};
        if (!alive) return {false, "dead"};
        const auto r = npcApi_->npcAdopt(a);
        if (r.error.empty() || npcLimits_.logDue(session, L::adopt))
            std::cout << "{\"event\":\"npc_adopt\",\"session\":\"" << jsonEscape(session) << "\",\"site\":\"" << words[1] << "\",\"entity\":"
                  << r.entity << ",\"why\":\"" << jsonEscape(r.error) << "\"}\n";
        return r.error.empty() ? GameplayReply{true, "adopted " + std::to_string(r.entity)} : GameplayReply{false, r.error};
    }
    if (name == "npc-release") {  // npc-release <entity>: the robber's game let its adopted clerk go
        std::uint64_t entity{};
        if (words.size() != 2 || !parseWord(words[1], entity)) return {false, "usage: npc-release <entity>"};
        if (!npcLimits_.take(session, L::release, entity, now)) return {false, "too frequent"};
        const auto r = npcApi_->npcRelease(sessionId, entity);
        return r.error.empty() ? GameplayReply{true, "released"} : GameplayReply{false, r.error};
    }
    return {false, "unknown npc command"};
}

bool GameplayCapabilities::powerStrike(const std::string &session, const std::string &victim, int damage, const char *kind) {
    const auto a = playing_.find(session), v = playing_.find(victim);
    if (a == playing_.end() || v == playing_.end() || a->second == v->second || deadSessions_.contains(victim)) return false;
    if (inArena(session) || inArena(victim)) {
        if (!arenas_->mayHurt(session, victim)) return false;
        if (combat_.enabled) arenaDamage(victim, session, damage, "power");
        return true;
    }
    if (!combat_.enabled) return !(ward_ && ward_(victim, damage, session));  // no health to lose here
    if (!combat_.pvp || pvpProtected(session) || pvpProtected(victim)) return false;
    const Id now = millis();
    if (std::max<std::uint64_t>(shield_.until(victim), teleport_.until(victim)) > now) return false;
    if (std::max<std::uint64_t>(shield_.until(session), teleport_.until(session)) > now) endProtection(session);
    const std::string attacker = a->second, hurt = v->second;
    lastPlayerHit_[hurt] = now;
    pvp_.fought(attacker, now);
    pvp_.fought(hurt, now);
    if (ward_ && ward_(victim, damage, session)) return false;
    if (combat_.victimDamagePerSecond > 0) damage = std::min(damage, hitBudget_.victimRoom(victim, combat_.victimDamagePerSecond, now));
    if (damage <= 0 || !combatClients_.contains(session) || !combatClients_.contains(victim)) return true;
    hitBudget_.chargeVictim(victim, damage);
    const auto r = vitals_->damage(gp::Actor{"player:" + session}, hurt, damage, kind == std::string_view("rocket") ? "weapon" : "melee", attacker);
    if (!r) return true;
    const bool killed = r.value().killed;
    send(session, "player.hit", Value::map({{"victim", displayName(victim)}, {"damage", std::int64_t(damage)}, {"killed", killed}}));
    resources_->emit("sixm.combat.hit", Value::map({{"attacker_session", session}, {"victim_session", victim}, {"attacker", attacker}, {"victim", hurt},
                                                    {"kind", std::string(kind)}, {"damage", std::int64_t(damage)}, {"killed", killed}}));
    return true;
}

GameplayReply GameplayCapabilities::combatCommand(const std::string &session, const std::vector<std::string> &words) {
    if (!combat_.enabled) return {false, "combat is off on this server"};
    const auto playing = playing_.find(session);
    if (playing == playing_.end()) return {false, "no-character: choose a character first"};
    const std::string &character = playing->second;
    const Id now = millis();
    const std::string &name = words.front();

    if (name == "combat-client") {  // combat-client <0|1>: this client takes part in combat (or no longer does)
        if (words.size() != 2 || (words[1] != "0" && words[1] != "1")) return {false, "usage: combat-client <0|1>"};
        if (words[1] == "0") {
            if (combatClients_.erase(session)) {
                wanted_.clear(session, "server", now);
                flushWanted();
            }
            return {true, "combat off"};
        }
        if (!healthShown_) return {false, "unsupported: this server's health is not shown in the game ([ui] profile \"online\")"};
        combatClients_.insert(session);
        resetLoot(session, "client");  // the client declares itself after leaving the world (death, loading, a new game)
        return {true, "combat on"};
    }

    if (name == "wanted-observed") {  // wanted-observed <0-5>: what this player's own game shows
        int level = -1;
        if (words.size() != 2 || !parseWord(words[1], level) || level < 0 || level > combat::maxWanted) return {false, "usage: wanted-observed <0-5>"};
        if (!combatClients_.contains(session)) return {false, "unsupported: combat-client 1 first"};
        auto &last = wantedReportAt_[session];
        if (last && now - last < 250) return {false, "too frequent"};
        last = now;
        if (deadSessions_.contains(session)) return {true, "dead"};
        if (inArena(session)) return {true, "arena"};
        wanted_.observe(session, level, now);
        flushWanted();
        return {true, "wanted " + std::to_string(wanted_.level(session))};
    }

    if (name == "cash-observed") {  // cash-observed <dollars> [<kills> <ped epoch>]: the game's own wallet (NPC loot, 0.2.42)
        long long cash = -1;
        int kills = -1, body = -1;
        const bool withKills = words.size() == 4;
        if ((words.size() != 2 && !withKills) || !parseWord(words[1], cash) || cash < 0 || cash > 2000000000LL ||
            (withKills && (!parseWord(words[2], kills) || kills < 0 || kills > 65535 || !parseWord(words[3], body) || body < 0 || body > 65535)))
            return {false, "usage: cash-observed <dollars> [<kills> <ped epoch>]"};
        if (!combatClients_.contains(session)) return {false, "unsupported: combat-client 1 first"};
        using O = combat::LootBook::Outcome;
        const auto d = loot_.observe(combat_, session, {cash, kills, body}, deadSessions_.contains(session), now);
        if (d.bodyReset)
            std::cout << "{\"event\":\"npc_loot_reset\",\"session\":\"" << jsonEscape(session) << "\",\"why\":\"body\"}\n";
        if (d.outcome == O::tooFrequent) return {false, "too frequent"};
        if (d.outcome == O::baseline) return {true, "baseline"};
        if (d.outcome == O::noLoot) return {true, "no loot"};  // a purchase or a loss: the baseline moves, nothing is taken
        auto logLoot = [&](const char *outcome, std::int64_t credited) {
            std::cout << "{\"event\":\"npc_loot\",\"session\":\"" << jsonEscape(session) << "\",\"character_id\":\""
                      << jsonEscape(character) << "\",\"from\":" << d.from << ",\"to\":" << cash << ",\"rise\":" << d.rise
                      << ",\"kills\":" << kills << ",\"credited\":" << credited << ",\"outcome\":\"" << outcome << "\"}\n";
        };
        // 0.2.43 robbery earnings (combat::routeRise): a rise this path does not credit, and every rise of a session a
        // resource claims (online.robberies: a crew member inside a place being robbed), is told to resources as
        // sixm.wallet.rise {session, character_id, rise, outcome}; the robbery counts it towards its take.
        const bool claimed = cashClaims_.claimed(session, now);
        // With [combat.loot] off the book says "off" before it looks at a wallet that read $0: still a rise from $0.
        O outcome = d.outcome == O::off && d.from == 0 ? O::fromZero : d.outcome;
        bool noServerCash = false;
        if ((claimed || d.emptyPocket) && outcome == O::fromZero && services_ && services_->economy()) {
            std::string cur = services_->economy()->config().default_currency;
            if (cur.empty()) cur = "USD";
            const auto acc = services_->economy()->account({"character", character}, cur, "cash");
            noServerCash = acc && acc.value().balance <= 0;
        }
        // Picked up with an empty pocket: loot like any other. With SixM cash the rise is that cash being paid in.
        if (!claimed && d.emptyPocket && noServerCash) outcome = O::credit;
        const auto route = combat::routeRise(outcome, claimed, noServerCash);
        if (route.kind == combat::RiseRoute::resources) {
            logLoot(route.outcome, 0);
            if (resources_ && d.rise > 0)
                resources_->emit("sixm.wallet.rise", Value::map({{"session", session}, {"character_id", character},
                                                                {"rise", std::int64_t(d.rise)}, {"outcome", std::string(route.outcome)}}));
            if (claimed) return {true, "claimed: a robbery's take"};
            if (d.outcome == O::off) return {true, "loot off"};
            if (d.outcome == O::noKillData) return {true, "ignored: this game does not report NPC kills"};
            // An ATM, a saved game, a trainer, one's own dropped cash: no NPC kill of the player's just before.
            if (d.outcome == O::noKill) return {true, "ignored: no NPC kill of yours just before"};
            return {true, "ignored: more than one pickup gives"};
        }
        // A wallet that read 0 (the creator's body has none) and comes back is not a pickup.
        if (outcome == O::fromZero) { logLoot("from-zero", 0); return {true, "ignored: the wallet read 0 before"}; }
        if (!services_ || !services_->economy()) { logLoot("no-economy", 0); return {true, "no economy"}; }
        std::string currency = services_->economy()->config().default_currency;
        if (currency.empty()) currency = "USD";
        // The limits count the character's npc-loot grants in the ledger: a restart does not reset them.
        std::int64_t hour = 0, day = 0;  // cents
        if (!lootTotals(character, currency, hour, day)) { logLoot("totals-unknown", 0); return {true, "loot limit unknown"}; }
        const std::int64_t credit = std::min(d.rise, combat::LootBook::room(combat_, hour / 100, day / 100));
        if (credit <= 0) { logLoot("capped", 0); return {true, "loot limit reached"}; }
        // The same baseline, kill count and wallet: the same pickup, whoever retried it (no time in the key).
        const std::string key = "npc-loot:" + character + ":" + d.key;
        auto r = services_->economy()->grant(gp::Actor{"server:npc-loot"}, {"character", character}, currency, "cash", credit * 100,
                                             "cash picked up from an NPC", key);
        if (!r && gp::reason_of(r.error()) == gp::reason::kRequestReused) { logLoot("duplicate", 0); return {true, "duplicate"}; }
        if (!r) { logLoot("refused", 0); return {false, "refused: the economy did not take it"}; }
        if (r.value().replayed) { logLoot("duplicate", 0); return {true, "duplicate"}; }
        loot_.credited(combat_, session);
        logLoot(credit < d.rise ? "partly" : "credited", credit);
        return {true, "loot +" + std::to_string(credit)};
    }

    if (name == "combat-hit") {  // combat-hit <entity> <generation> <weapon hex> <hits> <f|m>
        Id entity{}, generation{};
        std::uint32_t weapon{};
        int hits{};
        if (words.size() != 6 || !parseWord(words[1], entity) || !parseWord(words[2], generation) || !parseWord(words[3], weapon, 16) ||
            !parseWord(words[4], hits) || (words[5] != "f" && words[5] != "m"))
            return {false, "usage: combat-hit <entity> <generation> <weapon hex> <hits> <f|m>"};
        auto &last = hitReportAt_[session];
        if (last && now - last < 50) return {false, "too frequent"};
        last = now;
        const auto kind = words[5] == "m" ? combat::HitKind::melee : combat::HitKind::firearm;
        // The victim must be a player this attacker is shown now: same entity and visibility generation.
        if (!visible_ || !pose_) return {false, "unsupported"};
        const auto peers = visible_(session);
        const auto self = pose_(session);
        if (!peers || !self) return {false, "not in the world"};
        const auto found = std::find_if(peers->begin(), peers->end(), [&](const Gameplay::VisiblePlayer &v) {
            return v.entity == entity && v.generation == generation;
        });
        if (found == peers->end()) return {false, "stale: no visible player has this entity"};
        if (arena::ai::isId(found->session)) return arenaHitAi(session, *found, kind, weapon, hits);
        const std::string victimSession = std::to_string(found->session);
        const auto victimPlaying = playing_.find(victimSession);
        if (victimPlaying == playing_.end()) return {false, "victim not playing"};
        const std::string &victimCharacter = victimPlaying->second;
        // Inside an arena its rules say who may hurt whom, whatever the open world's are.
        const bool arena = inArena(session) || inArena(victimSession);
        if (arena && !arenas_->mayHurt(session, victimSession)) return {false, "arena"};
        std::optional<combat::Config> arenaRules;
        if (arena && !combat_.pvp) arenaRules = combat_, arenaRules->pvp = true;
        auto vitalsOf = [&](const std::string &c) { auto v = vitals_->get(c); return v && v.value().state == "alive"; };
        // Crowded or asymmetric views may omit the shooter on the victim's client.
        Id attackerEntity = 0;
        if (const auto shown = visible_(victimSession))
            for (const auto &v : *shown)
                if (std::to_string(v.session) == session) { attackerEntity = v.entity; break; }
        // Spawn protection and teleport protection alike.
        auto protectedOf = [&](const std::string &s) { return Id(std::max<std::uint64_t>(shield_.until(s), teleport_.until(s))); };
        const combat::Body attacker{session, character, instances_->of(character).instance, self->pose, self->speedMps,
                                    !deadSessions_.contains(session) && vitalsOf(character), protectedOf(session),
                                    static_cast<bool>(vehicles_->seat_of(character)), combatClients_.contains(session),
                                    pvpProtected(session), attackerEntity != 0};
        // The victim where the attacker was shown it (lag compensation, Config::rewindMs).
        const Pose victimPose = poseHistory_.closest(victimSession, found->pose, self->pose, combat_.rewindMs, now);
        const combat::Body victim{victimSession, victimCharacter, instances_->of(victimCharacter).instance, victimPose, found->speedMps,
                                  !deadSessions_.contains(victimSession) && vitalsOf(victimCharacter), protectedOf(victimSession),
                                  false, combatClients_.contains(victimSession), pvpProtected(victimSession)};
        const auto verdict = combat::judgeHit(arenaRules ? *arenaRules : combat_, attacker, victim, kind, weapon, hits, hitBudget_, now);
        const float apart = combat::distance(self->pose, victimPose);
        // 0.2.43 weapon sync: the hit cross-check against the attacker's weapon state ([combat] weapon_checks; logged only).
        // Firearm hits of clients that send weapon states; a hit refused for facing away is logged when the aim agrees.
        if (kind == combat::HitKind::firearm && self->weapon && weapons_.checks != weapons::CheckMode::off) {
            const auto &e = *self->weapon;
            const float dx = victimPose.x - self->pose.x, dy = victimPose.y - self->pose.y;
            const std::string finding = shotLedger_.check(weapons_, session, e, weapon, verdict.ok ? verdict.hits : hits, dx, dy, now);
            const bool aimWouldAccept = !verdict.ok && verdict.reason == "facing-away" && finding.empty() && (e.flags & WeaponState::aiming);
            if ((!finding.empty() || aimWouldAccept) && (++weaponChecks_ <= 20 || weaponChecks_ % 50 == 1)) {
                char hex[2][12];
                std::snprintf(hex[0], sizeof hex[0], "%08X", unsigned(weapon));
                std::snprintf(hex[1], sizeof hex[1], "%08X", unsigned(e.weapon));
                std::cout << "{\"event\":\"weapon_check\",\"mode\":\"" << weapons::modeName(weapons_.checks) << "\",\"session\":\""
                          << jsonEscape(session) << "\",\"finding\":\"" << (finding.empty() ? "aim_would_accept" : finding.c_str())
                          << "\",\"hit_accepted\":" << (verdict.ok ? "true" : "false") << ",\"reported\":\"" << hex[0] << "\",\"held\":\"" << hex[1]
                          << "\",\"shots\":" << e.shotsTotal << ",\"charged\":" << shotLedger_.chargedOf(session) << ",\"hits\":" << hits
                          << ",\"logged\":" << weaponChecks_ << "}\n";
            }
            if (verdict.ok) shotLedger_.charge(weapons_, session, e, weapon, verdict.hits);
        }
        if (!verdict.ok) {
            // The first refusals of a run are each logged (with the distance), then one in 50: evidence for the in-game check.
            if (++hitRefusals_ <= 20 || hitRefusals_ % 50 == 1)
                std::cout << "{\"event\":\"combat_hit_refused\",\"session\":\"" << jsonEscape(session) << "\",\"kind\":\"" << words[5]
                          << "\",\"reason\":\"" << verdict.reason << "\",\"distance_m\":" << apart << ",\"refused\":" << hitRefusals_ << "}\n";
            return {false, verdict.reason};
        }
        std::cout << "{\"event\":\"combat_hit\",\"session\":\"" << jsonEscape(session) << "\",\"victim\":\"" << jsonEscape(victimSession)
                  << "\",\"kind\":\"" << words[5] << "\",\"hits\":" << verdict.hits << ",\"damage\":" << verdict.damage << ",\"distance_m\":" << apart
                  << "}\n";
        if (verdict.endAttackerProtection) endProtection(session);
        if (!arena) lastPlayerHit_[victimCharacter] = now;
        if (kind == combat::HitKind::melee) playerMeleeAt_[session] = now;  // a fist fight: never a witnessed crime
        else if (!arena) violence_.record(session, victimPose, victim.instance, now);   // crime witnesses: a shot that landed
        // The victim's game plays its side of an ordinary punch or kick (a flinch towards the attacker's replica): the
        // attacker's entity as the victim is shown it (0.2.43 fix, adapters/larp/player_contact.hpp). No damage here.
        const bool warded = !arena && ward_ && ward_(victimSession, verdict.damage, session);
        if (kind == combat::HitKind::melee && !warded) {
            send(victimSession, "player.struck", Value::map({{"kind", "melee"}, {"entity", std::int64_t(attackerEntity)}}));
        }
        if (!arena) {
            pvp_.fought(character, now);  // PvP protection: no switching it on in the middle of a fight (by character)
            pvp_.fought(victimCharacter, now);
        }
        if (verdict.damage <= 0 || warded) return {true, "hit"};
        if (arena) {
            const bool killed = arenaDamage(victimSession, session, verdict.damage, kind == combat::HitKind::melee ? "melee" : "weapon", weapon);
            send(session, "player.hit", Value::map({{"victim", displayName(victimSession)}, {"damage", std::int64_t(verdict.damage)}, {"killed", killed}}));
            return {true, killed ? "killed" : "hit " + std::to_string(verdict.hits)};
        }
        auto r = vitals_->damage(gp::Actor{"player:" + session}, victimCharacter, verdict.damage, kind == combat::HitKind::melee ? "melee" : "weapon",
                                 character);
        if (!r) return {false, "declined"};
        const auto &done = r.value();
        send(session, "player.hit", Value::map({{"victim", displayName(victimSession)}, {"damage", std::int64_t(verdict.damage)},
                                                {"killed", done.killed}}));
        resources_->emit("sixm.combat.hit", Value::map({{"attacker_session", session}, {"victim_session", victimSession}, {"attacker", character},
                                                        {"victim", victimCharacter}, {"kind", kind == combat::HitKind::melee ? "melee" : "firearm"},
                                                        {"damage", std::int64_t(verdict.damage)}, {"killed", done.killed}}));
        return {true, done.killed ? "killed" : "hit " + std::to_string(verdict.hits)};
    }

    // combat-struck <entity> <generation> <permille> [<car mass kg>]: the victim's report (review fix 8). The permille is
    // the victim game's own engine's loss (1000: the hit killed); the mass is the attacker's car as the victim's game
    // reads it (_GET_ENTITY_MASS; absent: a 1500 kg car).
    if (name == "combat-struck") {
        Id entity{}, generation{};
        int permille{}, massKg{};
        if ((words.size() != 4 && words.size() != 5) || !parseWord(words[1], entity) || !parseWord(words[2], generation) ||
            !parseWord(words[3], permille) || (words.size() == 5 && !parseWord(words[4], massKg)))
            return {false, "usage: combat-struck <entity> <generation> <permille 1-1000> [<mass kg>]"};
        auto &last = struckReportAt_[session];
        if (last && now - last < 100) return {false, "too frequent"};
        last = now;
        if (!visible_ || !pose_) return {false, "unsupported"};
        // The attacker: the player this victim is shown as that entity and visibility generation.
        const auto peers = visible_(session);
        const auto self = pose_(session);
        if (!peers || !self) return {false, "not in the world"};
        const auto found = std::find_if(peers->begin(), peers->end(), [&](const Gameplay::VisiblePlayer &v) {
            return v.entity == entity && v.generation == generation;
        });
        if (found == peers->end()) return {false, "stale: no visible player has this entity"};
        if (arena::ai::isId(found->session)) return arenaStruckByAi(session, *found, permille, massKg);
        const std::string attackerSession = std::to_string(found->session);
        const auto attackerPlaying = playing_.find(attackerSession);
        if (attackerPlaying == playing_.end()) return {false, "attacker not playing"};
        const std::string &attackerCharacter = attackerPlaying->second;
        const bool arena = inArena(session) || inArena(attackerSession);
        if (arena && !arenas_->mayHurt(attackerSession, session)) return {false, "arena"};
        std::optional<combat::Config> arenaRules;
        if (arena && !combat_.pvp) arenaRules = combat_, arenaRules->pvp = true;
        auto vitalsOf = [&](const std::string &c) { auto v = vitals_->get(c); return v && v.value().state == "alive"; };
        auto protectedOf = [&](const std::string &s) { return Id(std::max<std::uint64_t>(shield_.until(s), teleport_.until(s))); };
        // In a vehicle: a SixM car's seat, or any car its game reports (weapon state flag inVehicle, 0.2.43 clients).
        const auto attackerPose = pose_(attackerSession);
        const bool attackerSeated = static_cast<bool>(vehicles_->seat_of(attackerCharacter)) ||
                                    (attackerPose && attackerPose->weapon && (attackerPose->weapon->flags & WeaponState::inVehicle));
        // Speeds: the highest of the last 1.5 s (a car that hit and stopped was fast a moment before the report arrived).
        const float attackerMps = std::max(found->speedMps, poseHistory_.peakSpeed(attackerSession, 1500, now));
        const float victimMps = std::max(self->speedMps, poseHistory_.peakSpeed(session, 1500, now));
        const combat::Body attacker{attackerSession, attackerCharacter, instances_->of(attackerCharacter).instance,
                                    attackerPose ? attackerPose->pose : found->pose, attackerMps,
                                    !deadSessions_.contains(attackerSession) && vitalsOf(attackerCharacter), protectedOf(attackerSession),
                                    attackerSeated, combatClients_.contains(attackerSession), pvpProtected(attackerSession)};
        const bool victimSeated = static_cast<bool>(vehicles_->seat_of(character)) || (self->weapon && (self->weapon->flags & WeaponState::inVehicle));
        const combat::Body victim{session, character, instances_->of(character).instance, self->pose, victimMps,
                                  !deadSessions_.contains(session) && vitalsOf(character), protectedOf(session),
                                  victimSeated, combatClients_.contains(session), pvpProtected(session)};
        const auto mine = vitals_->get(character);
        const int maxHealth = mine ? int(mine.value().max_health) : 0;
        const int health = mine ? int(mine.value().health) : -1;
        const auto verdict = combat::judgeStruck(arenaRules ? *arenaRules : combat_, attacker, victim, permille, maxHealth, now, float(massKg), health);
        const float apart = combat::distance(attacker.pose, victim.pose);
        if (!verdict.ok) {
            if (++hitRefusals_ <= 20 || hitRefusals_ % 50 == 1)
                std::cout << "{\"event\":\"combat_struck_refused\",\"session\":\"" << jsonEscape(session) << "\",\"reason\":\"" << verdict.reason
                          << "\",\"distance_m\":" << apart << ",\"refused\":" << hitRefusals_ << "}\n";
            return {false, verdict.reason};
        }
        std::cout << "{\"event\":\"combat_struck\",\"session\":\"" << jsonEscape(session) << "\",\"attacker\":\"" << jsonEscape(attackerSession)
                  << "\",\"permille\":" << permille << ",\"mass_kg\":" << massKg << ",\"closing_mps\":" << (attackerMps + victimMps)
                  << ",\"clamped\":" << (verdict.reason == "clamped" ? "true" : "false") << ",\"damage\":" << verdict.damage
                  << ",\"distance_m\":" << apart << "}\n";
        if (arena) {
            const bool killed = arenaDamage(session, attackerSession, verdict.damage, "vehicle");
            send(attackerSession, "player.hit", Value::map({{"victim", displayName(session)}, {"damage", std::int64_t(verdict.damage)}, {"killed", killed}}));
            return {true, killed ? "killed" : "struck " + std::to_string(verdict.damage)};
        }
        if (verdict.endAttackerProtection) endProtection(attackerSession);
        lastPlayerHit_[character] = now;
        violence_.record(attackerSession, victim.pose, victim.instance, now);  // crime witnesses: a player run over
        pvp_.fought(attackerCharacter, now);
        pvp_.fought(character, now);
        if (ward_ && ward_(session, verdict.damage, attackerSession)) {
            resendVitals(session, character);  // its game took it off already
            return {true, "warded"};
        }
        auto r = vitals_->damage(gp::Actor{"player:" + attackerSession}, character, verdict.damage, "vehicle", attackerCharacter);
        if (!r) return {false, "declined"};
        const auto &done = r.value();
        send(attackerSession, "player.hit", Value::map({{"victim", displayName(session)}, {"damage", std::int64_t(verdict.damage)},
                                                        {"killed", done.killed}}));
        resources_->emit("sixm.combat.hit", Value::map({{"attacker_session", attackerSession}, {"victim_session", session},
                                                        {"attacker", attackerCharacter}, {"victim", character}, {"kind", "vehicle"},
                                                        {"damage", std::int64_t(verdict.damage)}, {"killed", done.killed}}));
        return {true, done.killed ? "killed" : "struck " + std::to_string(verdict.damage)};
    }

    // crime-witnessed <entity> <generation> <crime 1-4> <npc>: an NPC this reporter's game owns saw the player shown as that
    // entity commit a crime (2026-12-18 follow-up: shared NPCs witness whoever's game runs them). judgeWitness checks
    // it against the criminal's own weapon state and raises its stars (to at least the crime's level; never added).
    if (name == "crime-witnessed") {
        Id entity{}, generation{}, npc{};
        int crimeCode{};
        if (words.size() != 5 || !parseWord(words[1], entity) || !parseWord(words[2], generation) || !parseWord(words[3], crimeCode) ||
            !parseWord(words[4], npc) || crimeCode < 1 || crimeCode > 4 || !npc)
            return {false, "usage: crime-witnessed <entity> <generation> <crime 1-4> <npc>"};
        auto &last = witnessReportAt_[session];
        if (last && now - last < 200) return {false, "too frequent"};
        last = now;
        if (!visible_ || !pose_) return {false, "unsupported"};
        // 0.2.43 final review: no shared NPCs, no witnesses (the <npc> must be one of the server's).
        if (!npcApi_ || !npcApi_->sharedNpcs()) return {false, "no-population"};
        const auto peers = visible_(session);
        const auto self = pose_(session);
        if (!peers || !self) return {false, "not in the world"};
        // Generation 0: any (the game's NPC events name the player's entity only).
        const auto found = std::find_if(peers->begin(), peers->end(), [&](const Gameplay::VisiblePlayer &v) {
            return v.entity == entity && (!generation || v.generation == generation);
        });
        if (found == peers->end()) return {false, "stale: no visible player has this entity"};
        const std::string criminalSession = std::to_string(found->session);
        const auto criminalPlaying = playing_.find(criminalSession);
        if (criminalPlaying == playing_.end()) return {false, "criminal not playing"};
        const std::string &criminalCharacter = criminalPlaying->second;
        auto vitalsOf = [&](const std::string &c) { auto v = vitals_->get(c); return v && v.value().state == "alive"; };
        const auto criminalPose = pose_(criminalSession);
        combat::CrimeEvidence e;
        e.shared = true;
        std::uint64_t sessionId{};
        const bool sessionNumber = parseWord(session, sessionId);
        if (const auto w = npcApi_->npcWitness(npc)) {
            e.npcFound = true;
            e.npcOwned = sessionNumber && w->owner == sessionId;
            e.npcAlive = w->alive;
            e.npcInstance = w->instance.empty() ? instances_->default_instance() : w->instance;
            e.npcAt.x = w->x, e.npcAt.y = w->y, e.npcAt.z = w->z;
        }
        if (criminalPose && criminalPose->weapon) {
            e.known = criminalPose->weapon->capable;
            e.receivedMs = criminalPose->weapon->receivedMs;
            e.armed = (criminalPose->weapon->flags & (WeaponState::drawn | WeaponState::aiming)) != 0;
            e.melee = (criminalPose->weapon->flags & WeaponState::melee) != 0;
            e.inVehicle = (criminalPose->weapon->flags & WeaponState::inVehicle) != 0;
            e.lastShotMs = criminalPose->weapon->lastShotMs;
            e.lastAimMs = criminalPose->weapon->lastAimMs;
        }
        if (e.npcFound)
            e.violenceMs = violence_.latestNear(criminalSession, e.npcAt, e.npcInstance, combat_.witnessSceneM, combat_.witnessKillEvidenceMs, now);
        if (const auto it = playerMeleeAt_.find(criminalSession); it != playerMeleeAt_.end()) e.lastPlayerMeleeMs = it->second;
        const combat::Body reporter{session, character, instances_->of(character).instance, self->pose, self->speedMps, true, 0, false,
                                    combatClients_.contains(session), false};
        const combat::Body criminal{criminalSession, criminalCharacter, instances_->of(criminalCharacter).instance,
                                    criminalPose ? criminalPose->pose : found->pose, found->speedMps,
                                    !deadSessions_.contains(criminalSession) && vitalsOf(criminalCharacter), 0, false,
                                    combatClients_.contains(criminalSession), false};
        const auto crime = combat::Crime(crimeCode);
        const auto verdict = combat::judgeWitness(combat_, reporter, criminal, crime, e, witnessBook_, now);
        std::cout << "{\"event\":\"crime_witnessed\",\"reporter\":\"" << jsonEscape(session) << "\",\"criminal\":\"" << jsonEscape(criminalSession)
                  << "\",\"crime\":\"" << combat::crimeName(crime) << "\",\"npc\":" << npc << ",\"accepted\":" << (verdict.ok ? "true" : "false")
                  << ",\"reason\":\"" << verdict.reason << "\",\"level\":" << verdict.level << "}\n";
        if (!verdict.ok) return {verdict.reason == "already-raised", verdict.reason};
        const bool raised = raiseWanted(criminalSession, verdict.level, std::string("witnessed ") + combat::crimeName(crime));
        return {true, raised ? "raised " + std::to_string(verdict.level) : "unchanged"};
    }

    if (name == "use-item") {  // use-item <name>: a heal or armour item from this life's stock
        if (words.size() != 2) return {false, "usage: use-item <name>"};
        if (!combatClients_.contains(session)) return {false, "unsupported: this game does not show the server's health"};
        if (deadSessions_.contains(session)) return {false, "dead"};
        if (inArena(session)) return {false, "not in an arena"};
        const auto last = lastDamaged_.find(character);
        const auto use = items_.use(combat_, character, words[1], last == lastDamaged_.end() ? 0 : last->second, now);
        if (!use.ok) return {false, use.reason};
        auto v = vitals_->get(character);
        if (!v || v.value().state != "alive") { items_.refund(character, words[1]); return {false, "dead"}; }
        const auto &cur = v.value();
        const bool healthFull = !use.item->health || cur.health >= cur.max_health;
        const bool armorFull = !use.item->armor || cur.armor >= cur.max_armor;
        if (healthFull && armorFull) { items_.refund(character, words[1]); return {false, "full"}; }
        if (use.item->health && !healthFull) (void)vitals_->heal(character, use.item->health);
        if (use.item->armor && !armorFull) (void)vitals_->set_armor(character, std::min<std::int64_t>(cur.max_armor, cur.armor + use.item->armor));
        return {true, words[1] + " used, " + std::to_string(use.left) + " left"};
    }
    if (name == "where") {  // the caller's own server position (server frame, metres, heading in degrees)
        const auto self = pose_ ? pose_(session) : std::nullopt;
        if (!self) return {false, "not in the world"};
        char line[160];
        std::snprintf(line, sizeof line, "x = %.2f  y = %.2f  z = %.2f  heading = %.1f  instance = %s", self->pose.x, self->pose.y, self->pose.z,
                      self->pose.heading, instances_->of(character).instance.c_str());
        return {true, line};
    }
    return {false, "unknown combat command"};
}

}  // namespace sixm
