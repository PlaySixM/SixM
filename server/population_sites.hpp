#pragma once
// Shared sites (0.2.43): named places with
// fixed NPC placements (bank tellers and guards, soldiers at a military base). A site's NPCs exist while any player is
// within its activation radius, as shared entities (Policy::nearest: the nearest eligible player's game runs each,
// everyone else sees a copy, same ids for everyone), and go a while after the last player left. Resources add and
// remove extra NPCs at an active site and set states (hands up, cower, flee, dead) through the npcs.* Lua API
// (server/npc_api.hpp). A site may also name ambient models: the pedestrian director uses them for the people it spawns
// inside the site's radius (military zones: soldiers instead of shoppers).
//
// Pure rules over the entity registry, no clock and no randomness of its own (tests/police_sites.cpp).
#include "server/population.hpp"
#include "shared/npc_behaviour.hpp"

namespace sixm::world {

/// One fixed NPC of a site.
struct SiteNpc {
    std::uint64_t model{};
    std::int32_t outfit{-1};     ///< -1: random among `outfits`
    std::uint32_t outfits{1};    ///< the model's outfit count (for a random outfit)
    Vec3 at{};
    float heading{};             ///< degrees, as player poses
    std::uint8_t behaviour{npcb::stand};
    std::uint32_t arg{};         ///< scenario hash / wander radius
};

struct SiteConfig {
    std::string name;
    std::string instance{"world"};
    Vec3 center{};
    float radius = 120.f;                 ///< a player this close activates the site
    std::int64_t despawnAfterMs = 20000;  ///< no player within radius this long: its NPCs go
    std::vector<SiteNpc> npcs;
    std::vector<PedModel> ambientModels;  ///< pedestrians spawned inside radius use these (military zones)
    std::size_t maxExtras = 32;           ///< NPCs resources may add while it is active
};

/// What the sites did this step.
struct SiteStep {
    struct Spawn {
        EntityId id{};
        std::uint8_t behaviour{};
        std::uint32_t arg{};
    };
    std::vector<Spawn> spawned;
    std::vector<EntityId> destroyed;
    std::vector<OwnerChange> owners;
    std::vector<std::pair<std::string, bool>> activity;  ///< site name, active now (changes only)
};

class SiteDirector {
  public:
    void wear(const Season *s) { season_ = s; }  ///< what people wear now (server/winter_looks.hpp)
    SiteDirector(std::vector<SiteConfig> sites, std::uint64_t seed) : rng_(seed) {
        for (auto &s : sites) state_.push_back({std::move(s)});
    }
    std::size_t size() const { return state_.size(); }

    /// One step (2 Hz).
    SiteStep step(Registry &r, const std::vector<Candidate> &players, std::int64_t nowMs) {
        SiteStep out;
        for (auto &s : state_) {
            bool near = false;
            for (const auto &p : players)
                if (p.active && p.instance == s.cfg.instance && distance(p.position, s.cfg.center) <= s.cfg.radius) near = true;
            if (near) s.lonelySince = 0;
            if (!s.active && near) {
                s.active = true;
                out.activity.push_back({s.cfg.name, true});
                for (const auto &n : s.cfg.npcs) s.fixed.push_back({spawn(r, s, n, players, nowMs, out), n});
                continue;
            }
            if (s.active && !near) {
                if (!s.lonelySince) s.lonelySince = nowMs;
                else if (nowMs - s.lonelySince >= s.cfg.despawnAfterMs) {
                    for (const auto &[id, n] : s.fixed) retire(r, id, out);
                    for (const auto &[id, n] : s.extras) retire(r, id, out);
                    s.fixed.clear();
                    s.extras.clear();
                    s.active = false;
                    s.lonelySince = 0;
                    out.activity.push_back({s.cfg.name, false});
                }
            }
            // An NPC destroyed elsewhere (a resource's remove) is simply no longer listed.
            std::erase_if(s.fixed, [&](const auto &e) { return !r.find(e.first); });
            std::erase_if(s.extras, [&](const auto &e) { return !r.find(e.first); });
        }
        return out;
    }

    /// A resource's extra NPC at an active site: its id (0: no such site, not active, or full).
    EntityId add(const std::string &site, const SiteNpc &n, Registry &r, const std::vector<Candidate> &players, std::int64_t nowMs,
                 SiteStep &out) {
        auto *s = find(site);
        if (!s || !s->active || s->extras.size() >= s->cfg.maxExtras) return 0;
        const auto id = spawn(r, *s, n, players, nowMs, out);
        s->extras.push_back({id, n});
        return id;
    }
    /// Removes a site NPC (fixed or extra) now; a fixed one comes back the next time the site activates.
    bool remove(EntityId id, Registry &r, SiteStep &out) {
        for (auto &s : state_) {
            const bool fixed = std::erase_if(s.fixed, [&](const auto &e) { return e.first == id; }) != 0;
            const bool extra = std::erase_if(s.extras, [&](const auto &e) { return e.first == id; }) != 0;
            if (fixed || extra) {
                retire(r, id, out);
                return true;
            }
        }
        return false;
    }
    /// Where an NPC was placed (nullptr: not a site's).
    const SiteNpc *placement(EntityId id) const {
        for (const auto &s : state_)
            for (const auto *list : {&s.fixed, &s.extras})
                for (const auto &e : *list)
                    if (e.first == id) return &e.second;
        return nullptr;
    }
    /// The same person in a new body on the same spot (they fell through the world): the new id, 0 when not a site's.
    EntityId replace(EntityId id, Registry &r, const std::vector<Candidate> &players, std::int64_t nowMs, SiteStep &out) {
        for (auto &s : state_)
            for (auto *list : {&s.fixed, &s.extras})
                for (auto &e : *list) {
                    if (e.first != id) continue;
                    retire(r, id, out);
                    return e.first = spawn(r, s, e.second, players, nowMs, out);
                }
        return 0;
    }

    struct Info {
        std::string name, instance;
        Vec3 center{};
        float radius{};
        bool active{};
        std::vector<EntityId> npcs;  ///< fixed placements first (in config order), then extras
    };
    std::vector<Info> list() const {
        std::vector<Info> v;
        for (const auto &s : state_) v.push_back(info(s));
        return v;
    }
    std::optional<Info> site(const std::string &name) const {
        for (const auto &s : state_)
            if (s.cfg.name == name) return info(s);
        return std::nullopt;
    }
    /// The site an NPC belongs to ("" for none).
    std::string siteOf(EntityId id) const {
        for (const auto &s : state_) {
            for (const auto *list : {&s.fixed, &s.extras})
                for (const auto &e : *list)
                    if (e.first == id) return s.cfg.name;
        }
        return {};
    }
    /// Zones for the pedestrian director (sites with ambient models).
    std::vector<PopulationZone> zones() const {
        std::vector<PopulationZone> z;
        for (const auto &s : state_)
            if (!s.cfg.ambientModels.empty()) z.push_back({s.cfg.instance, s.cfg.center, s.cfg.radius, s.cfg.ambientModels});
        return z;
    }

  private:
    struct State {
        SiteConfig cfg;
        bool active{};
        std::int64_t lonelySince{};
        std::vector<std::pair<EntityId, SiteNpc>> fixed;
        std::vector<std::pair<EntityId, SiteNpc>> extras;
    };
    State *find(const std::string &name) {
        for (auto &s : state_)
            if (s.cfg.name == name) return &s;
        return nullptr;
    }
    static Info info(const State &s) {
        Info i{s.cfg.name, s.cfg.instance, s.cfg.center, s.cfg.radius, s.active, {}};
        for (const auto &e : s.fixed) i.npcs.push_back(e.first);
        for (const auto &e : s.extras) i.npcs.push_back(e.first);
        return i;
    }
    const Season *season_{};
    EntityId spawn(Registry &r, State &s, const SiteNpc &n, const std::vector<Candidate> &players, std::int64_t nowMs, SiteStep &out) {
        const std::uint32_t outfit =
            n.outfit >= 0 ? std::uint32_t(n.outfit)
                          : season_ ? season_->look(n.model, n.outfits, rng_) : Season{}.look(n.model, n.outfits, rng_);
        // Kept even with nobody eligible yet (dormant): the registry wakes it with the first player within owner range.
        const auto id = r.create(Kind::npcPed, Policy::nearest, n.model, outfit, {n.at, n.heading, {}}, s.cfg.instance, 0, nowMs,
                                 players, &out.owners);
        out.spawned.push_back({id, n.behaviour, n.arg});
        return id;
    }
    static void retire(Registry &r, EntityId id, SiteStep &out) {
        if (r.destroy(id)) out.destroyed.push_back(id);
    }

    std::vector<State> state_;
    std::mt19937_64 rng_;
};

}  // namespace sixm::world
