#pragma once
// Shared NPC damage, death and combat (ARCHITECTURE.md 2.13 v1, stage 7 "pedestrians v1"): an NPC someone fights is run
// by that player's game, so its own engine does the hit, the ragdoll and the death, and every other game is told the
// result as state. Pure rules over the entity registry (no clock, no wire), tested headless (tests/shared_world_v1.cpp).
//
//   engage  a player aims at, shoots or swings at a server NPC it sees as a copy: the NPC becomes theirs at once
//           (Registry::claim with a long hold: no distance migration and no other claim while the fight goes on).
//   hit     a second attacker, whose game only has a copy, reports its hits; the server checks them (server/combat.cpp,
//           the weapon-sync rules) and forwards the damage to the owner's game, which applies it.
//   body    the owner's game reports what its engine did: ragdoll, down, dead (with where the body lies and who killed
//           it). Dead is final: the body is pinned there (Policy::none: never migrated, never claimed), every game shows
//           it dead, and after bodyStayMs the server removes it for everyone at once.
//   loot    the killer named by the owner counts once per entity id, and only if that player engaged or hit it lately.
// NPCs stop being invincible only on games that negotiated npcCombatCapability and only while [population.combat] is on.
#include "server/entity_registry.hpp"
#include "shared/npc_behaviour.hpp"
#include <map>
#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace sixm::world {

struct NpcCombatConfig {
    bool enabled = false;              ///< [population.combat] enabled
    float engageRangeM = 120.f;        ///< aim / shot: the NPC within this of the attacker's server position
    float meleeEngageM = 6.f;          ///< melee
    std::int64_t holdMs = 10000;       ///< an engage (renewed by the owner's own engages) keeps the NPC with its attacker
    std::int64_t bodyStayMs = 60000;   ///< a body stays this long, then goes for everyone together
    std::size_t maxBodies = 24;        ///< per instance: the oldest body goes first beyond this
    std::int64_t killerWindowMs = 15000; ///< a killer the owner names must have engaged or hit the NPC this recently
};

enum class EngageReason : std::uint8_t { aim = 1, shot = 2, melee = 3 };

/// Body states on the wire (tag 18 state, shared/npc_behaviour.hpp): normal (alive), ragdoll, down, dead.
inline bool bodyState(std::uint8_t s) { return s == npcb::normal || s == npcb::ragdoll || s == npcb::down || s == npcb::dead; }

class NpcCombat {
  public:
    explicit NpcCombat(NpcCombatConfig config = {}) : cfg_(config) {}
    const NpcCombatConfig &config() const { return cfg_; }
    bool enabled() const { return cfg_.enabled; }
    /// The kinds a player can fight: pedestrians, site NPCs, adopted robbery clerks and police officers.
    static bool combatant(Kind k) { return k == Kind::npcPed || k == Kind::policePed; }

    struct Engage {
        bool ok{};                       ///< the attacker owns it now (or already did)
        const char *reason = "";         ///< why not (the attacker's hits then go through hit())
        std::optional<OwnerChange> change;
        SessionId owner{};               ///< who runs it after this
    };
    /// `atCapacity`: the attacker's game already runs as many pedestrians as it can report (0.2.43 merge: the per-class
    /// cap of the strict population, RegistryConfig::maxOwnedPeds; a claim beyond it left the NPC out of every report,
    /// frozen for everyone). Then it is not claimed: the attacker's hits go to the owner (hit()), and still count for loot.
    Engage engage(Registry &r, SessionId s, EntityId id, Vec3 at, const std::string &instance, EngageReason why, std::int64_t nowMs,
                  bool atCapacity = false) {
        Engage out;
        const Entity *e = r.find(id);
        if (!cfg_.enabled) return out.reason = "off", out;
        if (!e || !combatant(e->kind)) return out.reason = "unknown", out;
        out.owner = e->owner;
        if (dead(id)) return out.reason = "dead", out;
        if (e->instance != instance) return out.reason = "other-instance", out;
        const float reach = why == EngageReason::melee ? cfg_.meleeEngageM : cfg_.engageRangeM;
        if (distance(e->sample.position, at) > reach) return out.reason = "out-of-range", out;
        auto &f = fights_[id];
        f.instance = e->instance;
        f.hitters[s] = nowMs;
        if (atCapacity && e->owner != s) return out.reason = "at-capacity", out;
        out.change = r.claim(s, id, nowMs, cfg_.holdMs);
        const Entity *after = r.find(id);
        out.owner = after->owner;
        out.ok = after->owner == s;
        if (!out.ok) out.reason = e->policy == Policy::sticky ? "sticky" : after->owner ? "held" : "refused";
        return out;
    }

    struct Route {
        bool forward{};          ///< send the damage to `owner`'s game
        SessionId owner{};
        const char *reason = "";
    };
    /// A hit the server accepted from `attacker` on `id` (server/combat.cpp checked reach, facing, budget and weapon).
    Route hit(const Registry &r, SessionId attacker, EntityId id, std::int64_t nowMs) {
        Route out;
        const Entity *e = r.find(id);
        if (!cfg_.enabled) return out.reason = "off", out;
        if (!e || !combatant(e->kind)) return out.reason = "unknown", out;
        if (dead(id)) return out.reason = "dead", out;
        auto &f = fights_[id];
        f.instance = e->instance;
        f.hitters[attacker] = nowMs;
        out.owner = e->owner;
        if (!e->owner) return out.reason = "dormant", out;
        if (e->owner == attacker) return out.reason = "own", out;  // its own game already applied it
        out.forward = true;
        return out;
    }

    struct Body {
        bool ok{};
        const char *reason = "";
        bool changed{};          ///< the state every game shows changed
        bool died{};             ///< this report killed it
        SessionId credit{};      ///< the killer the server credits (once per entity id); 0: nobody
    };
    /// The owner's game reports what its engine did. `killer`: the session it names (0: unknown / not a player).
    Body body(Registry &r, SessionId s, EntityId id, std::uint64_t grant, std::uint8_t state, const Sample &where, SessionId killer,
              std::int64_t nowMs) {
        Body out;
        const Entity *e = r.find(id);
        if (!cfg_.enabled) return out.reason = "off", out;
        if (!e || !combatant(e->kind)) return out.reason = "unknown", out;
        if (e->owner != s) return out.reason = "not-owner", out;
        if (grant != e->grant) return out.reason = "stale-grant", out;
        if (!bodyState(state)) return out.reason = "invalid-state", out;
        auto &f = fights_[id];
        f.instance = e->instance;
        if (f.state == npcb::dead) return out.reason = "dead", out;  // final: a body does not get up
        out.ok = true;
        if (f.state == state) return out;
        f.state = state;
        out.changed = true;
        if (state != npcb::dead) return out;
        out.died = true;
        f.deadAt = nowMs;
        Sample pinned = where;
        pinned.velocity = {};
        // The body stays where the owner's engine left it (within the speed envelope of its last sample; a wild position
        // keeps the last accepted one).
        if (distance(pinned.position, e->sample.position) > 10.f) pinned.position = e->sample.position;
        r.pin(id, pinned, nowMs);
        if (killer && !credited_.count(id)) {
            const auto h = f.hitters.find(killer);
            if (h != f.hitters.end() && nowMs - h->second <= cfg_.killerWindowMs) {
                credited_.insert(id);
                out.credit = killer;
            }
        }
        return out;
    }

    /// Bodies whose time is up, and the oldest beyond maxBodies per instance: removed from the registry (the caller sends
    /// the destroys, the same moment for every viewer).
    std::vector<EntityId> expire(Registry &r, std::int64_t nowMs) {
        std::vector<EntityId> out;
        std::map<std::string, std::vector<std::pair<std::int64_t, EntityId>>> perInstance;
        for (const auto &[id, f] : fights_) {
            if (f.state != npcb::dead) continue;
            if (nowMs - f.deadAt >= cfg_.bodyStayMs) out.push_back(id);
            else perInstance[f.instance].push_back({f.deadAt, id});
        }
        for (auto &[inst, list] : perInstance) {
            if (list.size() <= cfg_.maxBodies) continue;
            std::sort(list.begin(), list.end());
            for (std::size_t i = 0; i + cfg_.maxBodies < list.size(); ++i) out.push_back(list[i].second);
        }
        std::sort(out.begin(), out.end());
        for (const auto id : out) {
            r.destroy(id);
            forget(id);
        }
        return out;
    }

    void forget(EntityId id) {
        fights_.erase(id);
        credited_.erase(id);
    }
    /// A session that left: its engagements no longer count for loot.
    void forgetSession(SessionId s) {
        for (auto &[id, f] : fights_) f.hitters.erase(s);
    }
    std::uint8_t state(EntityId id) const {
        const auto it = fights_.find(id);
        return it == fights_.end() ? std::uint8_t(npcb::normal) : it->second.state;
    }
    /// Somebody engaged or hit it lately.
    bool fought(EntityId id, std::int64_t nowMs) const {
        const auto it = fights_.find(id);
        if (it == fights_.end()) return false;
        for (const auto &[s, at] : it->second.hitters)
            if (nowMs - at <= cfg_.killerWindowMs) return true;
        return false;
    }
    bool dead(EntityId id) const { return state(id) == npcb::dead; }
    std::size_t bodies() const {
        std::size_t n = 0;
        for (const auto &[id, f] : fights_) n += f.state == npcb::dead;
        return n;
    }

  private:
    struct Fight {
        std::map<SessionId, std::int64_t> hitters;  ///< session -> its last engage or hit
        std::uint8_t state{};
        std::int64_t deadAt{};
        std::string instance;
    };
    NpcCombatConfig cfg_;
    std::unordered_map<EntityId, Fight> fights_;
    std::unordered_set<EntityId> credited_;
};

}  // namespace sixm::world
