// SixM Arcade: what an arena (server/arena_service.hpp) needs of the players' health, instances and cars, and what keeps the
// open world's rules (stars, protections, respawns, regeneration) away from the players inside.
#include "server/arena_service.hpp"
#include "server/capabilities.hpp"
#include "shared/heading.hpp"
#include <iostream>

namespace sixm {
namespace gp = msix::gameplay;
using msix::script::Value;

bool GameplayCapabilities::inArena(const std::string &session) const { return arenas_ && arenas_->inside(session); }

/// Damage inside an arena: a last hit is the arena's business (arena.died, and what the resource answers), never a death of
/// the character with its hospital, its loot and its respawn. True: that was the last one.
bool GameplayCapabilities::arenaDamage(const std::string &victim, const std::string &by, int damage, const char *cause, std::uint32_t weapon) {
    const auto playing = playing_.find(victim);
    if (!inArena(victim) || playing == playing_.end() || damage <= 0) return false;
    const auto v = vitals_->get(playing->second);
    if (!v || v.value().state != "alive") return false;
    const std::string character = playing->second;
    if (!by.empty()) arenas_->hurt(by, victim, damage);
    if (damage - std::min<std::int64_t>(v.value().armor, std::int64_t(damage) * armorShare_ / 100) < v.value().health) {
        (void)vitals_->damage(gp::Actor{by.empty() ? "game:" + victim : "player:" + by}, character, damage, cause);
        return false;
    }
    if (!arenas_->died(victim, by, cause, weapon)) return false;  // is down already
    arenaHealth(victim, 1000, 0);
    std::cout << "{\"event\":\"arena_died\",\"session\":\"" << victim << "\",\"killer\":\"" << by << "\",\"cause\":\"" << cause << "\"}\n";
    return true;
}

/// Of a thousand; below 0: as it is.
void GameplayCapabilities::arenaHealth(const std::string &session, int health, int armour) {
    const auto playing = playing_.find(session);
    if (playing == playing_.end()) return;
    const std::string character = playing->second;
    const auto got = vitals_->get(character);
    if (!got || got.value().state != "alive") return;
    const auto &v = got.value();
    const std::int64_t armourNow = armour < 0 ? v.armor : v.max_armor * std::min(armour, 1000) / 1000;
    if (health >= 0) {
        const auto want = std::max<std::int64_t>(1, v.max_health * std::min(health, 1000) / 1000);
        if (want > v.health) (void)vitals_->heal(character, want - v.health);
        if (want < v.health) {
            (void)vitals_->set_armor(character, 0);
            (void)vitals_->damage(gp::Actor{"server:arena"}, character, v.health - want, "arena");
        }
    }
    if (const auto after = vitals_->get(character); after && after.value().armor != armourNow) (void)vitals_->set_armor(character, armourNow);
    resendVitals(session, character);
}

/// "vitals-observed" of a player inside: the game's own damage (a fall) counts where the rules say so. A death the game
/// had always does: it is the arena's.
GameplayReply GameplayCapabilities::arenaObserved(const std::string &session, int permille) {
    const auto character = playing_.at(session);
    const auto v = vitals_->get(character);
    if (!v || v.value().state != "alive") return {false, "not alive"};
    if (permille > 0) {
        auto &last = healthReportAt_[session];
        const Id now = millis();
        if (last && now - last < 500) return {false, "too frequent"};
        last = now;
    }
    const auto rules = arenas_->rules(session);
    const std::int64_t target = (std::int64_t(permille) * v.value().max_health + 999) / 1000;
    if (permille == 0) {
        if (arenas_->died(session, {}, "game")) arenaHealth(session, 1000, 0);
        return {true, "arena"};
    }
    if (target >= v.value().health) return {true, "unchanged"};
    if (rules && rules->fallDamage) arenaDamage(session, {}, int(v.value().health - target), "fall");
    else resendVitals(session, character);
    return {true, "arena"};
}

// ---- AI players (server/arena_ai.hpp) ----

/// A shot or blow of an AI player that hit. What a person can take in a second bounds it, as with everybody else's.
void GameplayCapabilities::arenaStrike(const std::string &by, const std::string &whom, std::uint32_t weapon, bool melee) {
    if (!combat_.enabled) return;
    int damage = combat::damagePerHit(combat_, melee ? combat::HitKind::melee : combat::HitKind::firearm, weapon);
    if (damage <= 0) return;
    const char *cause = melee ? "melee" : "weapon";
    if (arenas_->ai(whom)) return void(arenas_->wound(whom, by, damage, cause, weapon));
    if (!playing_.contains(whom) || deadSessions_.contains(whom)) return;
    if (combat_.victimDamagePerSecond > 0) {
        damage = std::min(damage, hitBudget_.victimRoom(whom, combat_.victimDamagePerSecond, millis()));
        if (damage <= 0) return;
        hitBudget_.chargeVictim(whom, damage);
    }
    if (melee)
        if (const auto *m = arenas_->ai(by)) send(whom, "player.struck", Value::map({{"kind", "melee"}, {"entity", std::int64_t(m->entity)}}));
    (void)arenaDamage(whom, by, damage, cause, weapon);
}

/// "combat-hit" on an AI player: judged as on a person, its health is the arena's.
GameplayReply GameplayCapabilities::arenaHitAi(const std::string &session, const Gameplay::VisiblePlayer &whom, combat::HitKind kind, std::uint32_t weapon, int hits) {
    const auto *m = arenas_ ? arenas_->aiById(whom.session) : nullptr;
    const auto self = pose_(session);
    const auto playing = playing_.find(session);
    if (!m || !self || playing == playing_.end() || !arenas_->mayHurt(session, m->session)) return {false, "arena"};
    const auto now = millis();
    const std::string victim = m->session, &character = playing->second;
    const auto alive = vitals_->get(character);
    auto rules = combat_;
    rules.pvp = true;
    const combat::Body attacker{session, character, instances_->of(character).instance, self->pose, self->speedMps,
                                !deadSessions_.contains(session) && alive && alive.value().state == "alive", 0,
                                static_cast<bool>(vehicles_->seat_of(character)), combatClients_.contains(session), false, true};
    // Where the attacker was shown it: moved on for the way there and back, the same way as with people.
    const Pose at = poseHistory_.closest(victim, whom.pose, self->pose, combat_.rewindMs, now);
    const combat::Body body{victim, victim, m->instance, at, whom.speedMps, true, 0, false, true, false};
    const auto verdict = combat::judgeHit(rules, attacker, body, kind, weapon, hits, hitBudget_, now);
    if (!verdict.ok) {
        if (++hitRefusals_ <= 20 || hitRefusals_ % 50 == 1)
            std::cout << "{\"event\":\"combat_hit_refused\",\"session\":\"" << session << "\",\"victim\":\"" << victim << "\",\"reason\":\"" << verdict.reason
                      << "\",\"distance_m\":" << combat::distance(self->pose, at) << ",\"refused\":" << hitRefusals_ << "}\n";
        return {false, verdict.reason};
    }
    if (verdict.damage <= 0) return {true, "hit"};
    const std::string name = m->name;
    const bool killed = arenas_->wound(victim, session, verdict.damage, kind == combat::HitKind::melee ? "melee" : "weapon", weapon);
    send(session, "player.hit", Value::map({{"victim", name}, {"damage", std::int64_t(verdict.damage)}, {"killed", killed}}));
    return {true, killed ? "killed" : "hit " + std::to_string(verdict.hits)};
}

/// "combat-struck" by an AI player's car: the hurt player's own report, judged as with a person at the wheel.
GameplayReply GameplayCapabilities::arenaStruckByAi(const std::string &session, const Gameplay::VisiblePlayer &by, int permille, int massKg) {
    const auto *m = arenas_ ? arenas_->aiById(by.session) : nullptr;
    const auto self = pose_(session);
    const auto playing = playing_.find(session);
    if (!m || !self || playing == playing_.end() || !arenas_->mayHurt(m->session, session)) return {false, "arena"};
    const auto now = millis();
    const std::string attackerSession = m->session, &character = playing->second;
    const auto mine = vitals_->get(character);
    if (!mine || mine.value().state != "alive") return {false, "not alive"};
    auto rules = combat_;
    rules.pvp = true;
    const combat::Body attacker{attackerSession, attackerSession, m->instance, by.pose, std::max(by.speedMps, poseHistory_.peakSpeed(attackerSession, 1500, now)),
                                true, 0, !m->vehicle.empty(), true, false};
    const combat::Body victim{session, character, instances_->of(character).instance, self->pose, std::max(self->speedMps, poseHistory_.peakSpeed(session, 1500, now)),
                              !deadSessions_.contains(session), 0, static_cast<bool>(vehicles_->seat_of(character)), combatClients_.contains(session), false};
    const auto verdict = combat::judgeStruck(rules, attacker, victim, permille, int(mine.value().max_health), now, float(massKg), int(mine.value().health));
    if (!verdict.ok) return {false, verdict.reason};
    const bool killed = arenaDamage(session, attackerSession, verdict.damage, "vehicle");
    return {true, killed ? "killed" : "struck " + std::to_string(verdict.damage)};
}

/// The body others draw for it, told like a person's.
void GameplayCapabilities::lookOfAi(const std::string &viewer, const Gameplay::VisiblePlayer &ai, std::set<std::string> &current) {
#ifdef SIXM_GAMEPLAY_APPEARANCE
    const auto *m = arenas_ ? arenas_->aiById(ai.session) : nullptr;
    if (!m) return;
    const std::string model(arena::ai::looks[std::size_t(m->look)].model);
    current.insert(m->session);
    auto &sent = appearanceSent_[viewer][m->session];
    if (sent.entity == ai.entity && sent.generation == ai.generation) return;
    sent = {ai.entity, ai.generation, model, 1};
    sendDocument(viewer, "peer.appearance",
                 Value::map({{"session", std::to_string(ai.session)}, {"entity", std::to_string(ai.entity)}, {"generation", std::to_string(ai.generation)},
                             {"selection", 1}, {"runtime_model", model}, {"runtime_revision", 1}, {"revision", 1}, {"catalogue", catalogueTag()}}),
                 Value::map({{"schema", 2}, {"model", model}}));
#else
    (void)viewer, (void)ai, (void)current;
#endif
}

void GameplayCapabilities::arenaCrossed(const std::string &session, bool in) {
    if (!combat_.enabled) return;
    const auto now = millis();
    if (in) {
        wanted_.clear(session, "server", now);
        flushWanted();
        shield_.end(session);
        teleport_.forget(session);
        shotLedger_.forget(session);
    } else if (pose_ && pose_(session)) beginTeleportProtection(session, "arena");
    resetLoot(session, "arena");
    if (!playing_.contains(session)) return;
    if (!combat_.pvp) sendCombat(session);
    sendPvp(session);
}

void GameplayCapabilities::arenaHost(arena::ServiceHost &h) {
    const auto who = [this](const std::string &session) {
        const auto it = playing_.find(session);
        return it == playing_.end() ? std::string() : it->second;
    };
    h.stay = [this, who](const std::string &session) {
        const auto at = instances_->of(who(session));
        return arena::Service::Stay{at.instance, at.interior_id, at.property_id};
    };
    h.move = [this, who](const std::string &session, const arena::Service::Stay &to) {
        const auto character = who(session);
        if (character.empty()) return false;
        const auto done = to.instance.empty() || to.instance == instances_->default_instance()
                              ? instances_->return_to_world(character)
                              : instances_->place(character, to.instance, to.interior, std::nullopt, to.property);
        if (!done) std::cout << "{\"event\":\"arena_move_failed\",\"session\":\"" << session << "\",\"why\":\"" << done.error().message() << "\"}\n";
        return bool(done);
    };
    h.health = [this](const std::string &session, int health, int armour) { arenaHealth(session, health, armour); };
    h.armour = [this, who](const std::string &session) {
        const auto v = vitals_->get(who(session));
        return v && v.value().max_armor > 0 ? int(v.value().armor * 1000 / v.value().max_armor) : 0;
    };
    h.revive = [this, who](const std::string &session, const arena::Where &at) {
        if (!deadSessions_.contains(session)) return false;
        const auto done = vitals_->respawn(who(session), gp::Location{at.at.x, at.at.y, at.at.z, normalHeading(at.heading), {}});
        if (done) respawnTargets_[session] = Pose{at.at.x, at.at.y, normalHeading(at.heading), at.at.z};
        return bool(done);
    };
    h.crossed = [this](const std::string &session, bool in) { arenaCrossed(session, in); };
    h.car = [this, who](const std::string &resource, const std::string &session, const std::string &model, const std::string &instance,
                        const arena::Where &at, std::string &why) -> std::optional<arena::Service::CarRef> {
        const auto character = who(session);
        if (vehicles_->seat_of(character)) (void)vehicles_->leave(character, "arena");
        const gp::Location where{at.at.x, at.at.y, at.at.z, normalHeading(at.heading), instance};
        auto made = vehicles_->spawn_temporary(gp::Actor{"resource:" + resource}, gp::Owner{"character", character}, model, where, {character, 0}, "",
                                               Value::map({{"resource", Value(resource)}, {"arena", Value(true)}}));
        if (!made) return why = made.error().message(), std::nullopt;
        const auto id = made.value().id;
        if (const auto seat = vehicles_->enter(id, made.value().generation, character, 0); !seat) {
            why = seat.error().message();
            (void)vehicles_->despawn(id, "spawn_failed");
            return std::nullopt;
        }
        lastStream_ = 0;
        return arena::Service::CarRef{id, made.value().generation};
    };
    h.aiCar = [this](const std::string &resource, const std::string &model, const std::string &instance, const arena::Where &at,
                     std::string &why) -> std::optional<arena::Service::CarRef> {
        auto made = vehicles_->spawn_temporary(gp::Actor{"resource:" + resource}, gp::Owner{"arena", resource}, model,
                                               gp::Location{at.at.x, at.at.y, at.at.z, normalHeading(at.heading), instance}, {}, "",
                                               Value::map({{"resource", Value(resource)}, {"arena", Value(true)}}));
        if (!made) return why = made.error().message(), std::nullopt;
        // Its driver sits in no seat of the car service: locked, or somebody could take the wheel.
        (void)vehicles_->set_locked(made.value().id, true);
        lastStream_ = 0;
        return arena::Service::CarRef{made.value().id, made.value().generation};
    };
    h.carAt = [this](const arena::Service::CarRef &car, const std::string &instance, const arena::Where &at) {
        (void)vehicles_->move(car.id, car.spawn, gp::Location{at.at.x, at.at.y, at.at.z, normalHeading(at.heading), instance});
    };
    h.strike = [this](const std::string &by, const std::string &whom, std::uint32_t weapon, bool melee) { arenaStrike(by, whom, weapon, melee); };
    h.armourShare = int(armorShare_);
    for (const auto &a : services_->characters().config().attributes) {
        if (a.max <= 0 || a.max > 100000) continue;
        if (a.name == vitals_->config().health_attribute) h.mostHealth = int(a.max);
        if (a.name == vitals_->config().armor_attribute) h.mostArmour = int(a.max);
    }
    h.uncar = [this](const std::string &id) {
        if (const auto car = vehicles_->get(id); car && car.value().state == "spawned") (void)vehicles_->despawn(id, "arena");
        lastStream_ = 0;
    };
    h.carEntity = [this](const std::string &id) -> std::uint64_t {
        const auto it = vehicleEntities_.find(id);
        return it == vehicleEntities_.end() ? 0 : it->second.entity;
    };
}

}  // namespace sixm
