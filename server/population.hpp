#pragma once
// Shared world (0.2.43 "shared sidewalk"): the server decides
// every pedestrian (where, which model, which outfit); the nearest player's game creates and walks it; everyone else
// sees a copy. Each game's own pedestrians are switched off in a shared instance, so every screen shows the same people.
//
// Pure rules over the entity registry (server/entity_registry.hpp): no clock, no randomness of its own (a seeded
// generator), so a server started with the same seed and the same players makes the same world (tests).
#include "server/entity_registry.hpp"
#include "server/winter_looks.hpp"
#include <cmath>
#include <algorithm>
#include <deque>
#include <optional>
#include <random>
#include <tuple>

namespace sixm::world {

// A spawn may be anywhere in the search ring. Keep every observer whose
// influence square could intersect it, including spectators and arrivals.
// Use an extra metre for float boundaries. Per-spot checks remain exact.
inline std::vector<Candidate> spawnObservers(const std::vector<Candidate> &players, const Candidate &p,
                                             float reach, float influence) {
    std::vector<Candidate> local;
    for (const auto &o : players)
        if (o.instance == p.instance && !beyondXY(o.position, p.position, reach + influence + 1.f))
            local.push_back(o);
    return local;
}

/// [population] keep_out: a place where the server puts nobody and no car (an admin's base, an arena, a roleplay set).
/// Asked when a spot is learned or configured, never per person: who walks or drives in is not removed.
struct KeepOut {
    Vec3 at{};
    float radius{};
};
inline bool keptOut(const std::vector<KeepOut> &places, Vec3 at) {
    return std::any_of(places.begin(), places.end(), [&](const KeepOut &k) { return distance(k.at, at) <= k.radius; });
}

// Static street data is usually grouped by neighbourhood. Reject entire
// distant blocks while preserving catalogue order (and seeded choices).
// Dynamic footprints and learned lanes remain independent of this index.
class SpotBlocks {
    static constexpr std::size_t width = 64;
    struct Bounds { Vec3 lo, hi; };
    std::vector<Bounds> blocks_;
    std::size_t count_{};
  public:
    template<class T, class Position> SpotBlocks(const std::vector<T> &spots, Position position) : count_(spots.size()) {
        for (std::size_t i = 0; i < spots.size(); ++i) {
            const Vec3 v = position(spots[i]);
            if (i % width == 0) blocks_.push_back({v, v});
            auto &b = blocks_.back();
            b.lo.x = std::min(b.lo.x, v.x);
            b.lo.y = std::min(b.lo.y, v.y);
            b.hi.x = std::max(b.hi.x, v.x);
            b.hi.y = std::max(b.hi.y, v.y);
        }
    }
    template<class T, class Visit>
    void visit(const std::vector<T> &spots, Vec3 at, float reach, Visit consider) const {
        if (spots.size() != count_) {
            for (const auto &spot : spots) consider(spot);
            return;
        }
        for (std::size_t first = 0; first < spots.size(); first += width) {
            const auto &b = blocks_[first / width];
            if (b.lo.x - at.x > reach || at.x - b.hi.x > reach ||
                b.lo.y - at.y > reach || at.y - b.hi.y > reach) continue;
            const auto end = std::min(first + width, spots.size());
            for (auto i = first; i < end; ++i) consider(spots[i]);
        }
    }
};

struct PedModel {
    std::uint64_t model{};
    std::uint32_t outfits{1};  ///< looks in the game's catalogue for this model (outfit index 0..outfits-1)
};

/// A place where the pedestrians are other people (0.2.43 military zones / sites with ambient models).
struct PopulationZone {
    std::string instance;
    Vec3 center{};
    float radius{};
    std::vector<PedModel> models;
};

struct PopulationConfig {
    bool enabled = false;
    std::size_t pedsPerArea = 12;      ///< cap of NPC peds within areaRadius of any player
    float areaRadius = 200.f;
    float spawnMin = 25.f;             ///< never closer than this to any player (not in someone's face)
    float spawnMax = 90.f;             ///< and within this of the player it is spawned for
    float despawnRadius = 140.f;       ///< no player within this...
    std::int64_t despawnAfterMs = 10000; ///< ...for this long: removed
    std::int64_t footprintKeepMs = 600000; ///< places players stood, kept 10 minutes
    float footprintSpacing = 6.f;      ///< one footprint per this many metres
    std::size_t footprintsPerInstance = 4000;
    std::size_t spawnsPerStep = 1;     ///< per player per step (2 Hz): about 2 new people a second around each player
    float clearance = 2.5f;            ///< no new pedestrian within this of another one (one spot, one person)
    float viewRange = 60.f;            ///< spawn out of every player's camera cone within this range, when a spot allows
    float viewHalfAngle = 60.f;        ///< degrees either side of a player's heading
    /// 0.2.43 world-sync fix: a person left
    /// behind kept its place in the area count (areaRadius 200 m around a player who spawns them 25-70 m away) and its
    /// game slot until no player was within despawnRadius for despawnAfterMs, so nothing spawned ahead. With recycleRadius
    /// set, a person no player needs (farther than recycleRadius from every player, and out of every player's
    /// recycleHalfAngle cone within despawnRadius) for recycleAfterMs goes. 0: off (the old rule only).
    float recycleRadius = 0.f;
    float recycleHalfAngle = 75.f;
    std::int64_t recycleAfterMs = 1500;
    /// 0.2.43 churn fix (two-client test 2026-12-18, one player at the Y Hotel door, one on its roof: 30-45 people
    /// destroyed and spawned a minute with both standing still, 105 people released and created again on one screen in 9
    /// minutes). A game shows viewCap NPC people at most (its 32 slots less headroom for police): the ones it runs
    /// wherever they are, and everyone else's within viewRadius (the viewer's interest leave radius). With viewCap set:
    ///  - nobody is spawned where it would put any player past viewCap (more people than its game shows were run by the
    ///    other game and swapped in and out of view: "released ... changed" and created again a second later);
    ///  - a person nobody needs (recycleRadius) goes only to make room for a spawn that viewCap blocks, while the area of
    ///    the player it is spawned for has fewer than recycleBelow x pedsPerArea people (otherwise every person who walked
    ///    85 m away went 1.5 s later, about one every two seconds around a player standing still).
    /// 0: off (recycling as before, no view limit).
    std::size_t viewCap = 0;
    float viewRadius = 150.f;
    float recycleBelow = .8f;
    /// A player moving faster than this (m/s) gets its new people ahead (within aheadHalfAngle of its heading) when a
    /// spot there allows, three times out of four: it meets them instead of leaving them behind.
    float aheadSpeed = 6.f;
    float aheadHalfAngle = 60.f;
    /// Area models (2026-12-18: the people the real game puts there): models the games saw in their own
    /// population near a place, learned per learnCell metres (learnModel); a spawn there picks from them once at least
    /// learnMin distinct ones were seen within learnKeepMs. Otherwise `models` (or a zone's).
    float learnCell = 250.f;
    std::size_t learnMin = 3;
    std::int64_t learnKeepMs = 1800000;
    /// 0.2.43 no dead zone (live test 2026-12-18: an empty circle around a still player, people popping in).
    /// spawnMin holds only for a spot some player could see: a spot out of every player's view may be as near as nearMin
    /// (the game itself puts people right behind you). 0: spawnMin for every spot (the old ring).
    float nearMin = 0.f;
    /// While fewer than nearShare of this director's people are within nearShareRadius of a player, its next spawn goes
    /// to a hidden spot within that radius when there is one (and may recycle a far person for it), so a player who stands
    /// still for minutes keeps people around it. 0: off.
    float nearShareRadius = 0.f;
    std::size_t nearShare = 0;
    /// A player slower than 1 m/s may turn its camera anywhere: its cone is this wide (0: viewHalfAngle).
    float stillHalfAngle = 0.f;
    /// Teleport prewarm: an arriving player's area fills this many people a step, near spots included (arrivalMin from
    /// it); its own view does not count while its game holds the screen dark (Candidate::curtain).
    std::size_t arrivalSpawnsPerStep = 10;
    float arrivalMin = 3.f;
    /// 0.2.43 one persistent world population (2026-12-18):
    /// with `persistent`,
    /// distance from players is never a reason to remove a person. Beyond what a game runs it is a dormant record (model,
    /// outfit, place, heading) and carries on from there when a game runs it again. No despawn, no recycling; only the
    /// world budget (maxKept) retires dormant ones, farthest from every player first, never one a game runs.
    bool persistent = false;
    std::size_t maxKept = 0;
    /// The world around each player is filled out to fillRadius (beyond fillMin: out of every game's view) with dormant
    /// people at the area's density, fillPerStep a step for a few players at a time, while the world budget has room
    /// (below 90 %): walking or driving on, a player meets people who were already there. 0: off.
    float fillRadius = 0.f, fillMin = 0.f;
    /// The fill's density: pedsPerArea per circle of this radius (0: areaRadius). The view's radius, so a game walking
    /// into filled streets is never sent more people than it shows.
    float fillArea = 0.f;
    std::size_t fillPerStep = 2, fillPlayersPerStep = 4;
    std::vector<PedModel> models;      ///< [online] ambient_ped_models with their outfit counts (required when enabled)
    std::vector<Vec3> spots;           ///< [population] spots: fixed spawn points in every instance, as lasting footprints
    std::vector<KeepOut> keepOut;
    std::vector<PopulationZone> zones; ///< inside one, a pedestrian is one of its models (the first zone that holds the spot)
};

/// What the director did this step, for the wire: spawn orders go to each entity's owner (from the registry), destroys to
/// every viewer.
struct PopulationStep {
    std::vector<EntityId> spawned;
    std::vector<EntityId> destroyed;
    std::vector<OwnerChange> owners;
};

class PopulationDirector {
  public:
    PopulationDirector(PopulationConfig config, std::uint64_t seed) : cfg_(std::move(config)), rng_(seed) {}
    const PopulationConfig &config() const { return cfg_; }

    /// A player's accepted position (called about once a second per player, outside interiors): walkable ground.
    void footprint(const std::string &instance, Vec3 at, std::int64_t nowMs) {
        if (keptOut(cfg_.keepOut, at)) return;
        auto &list = feet_[instance];
        for (auto &f : list)
            if (distance(f.at, at) < cfg_.footprintSpacing) {
                f.ms = nowMs;
                return;
            }
        list.push_back({at, nowMs});
        while (list.size() > cfg_.footprintsPerInstance) list.pop_front();
    }

    /// One step (2-4 Hz): forget old footprints, remove pedestrians nobody is near (or nobody needs: recycleRadius),
    /// spawn where an area is short.
    PopulationStep step(Registry &r, const std::vector<Candidate> &players, std::int64_t nowMs) {
        PopulationStep out;
        if (!cfg_.enabled || cfg_.models.empty()) return out;
        for (auto it = recentStarts_.begin(); it != recentStarts_.end();) {
            auto &list = it->second;
            while (!list.empty() && (nowMs < list.front().ms || nowMs - list.front().ms >= 12000))
                list.pop_front();
            it = list.empty() ? recentStarts_.erase(it) : std::next(it);
        }
        for (auto &[inst, list] : feet_)
            while (!list.empty() && nowMs - list.front().ms > cfg_.footprintKeepMs) list.pop_front();
        for (auto it = learned_.begin(); it != learned_.end();) {
            std::erase_if(it->second, [&](const Learned &l) { return nowMs - l.ms > cfg_.learnKeepMs; });
            it = it->second.empty() ? learned_.erase(it) : std::next(it);
        }
        // Despawn.
        std::vector<EntityId> gone, spare;  // spare: nobody needs it (recycled on demand when viewCap is set)
        if (!cfg_.persistent) for (const auto &[id, e] : r.all()) {
            if (e.kind != Kind::npcPed || !mine_.count(id)) continue;  // site NPCs and police have their own rules
            bool near = false;
            for (const auto &p : players)
                if (p.instance == e.instance && distance(p.position, e.sample.position) <= cfg_.despawnRadius) near = true;
            auto &since = lonely_[id];
            if (near) since = 0;
            else if (!since) since = nowMs;
            else if (nowMs - since >= cfg_.despawnAfterMs) gone.push_back(id);
            if (cfg_.recycleRadius <= 0.f || e.policy != Policy::nearest || std::find(gone.begin(), gone.end(), id) != gone.end()) continue;
            const bool held = e.claimedBy && nowMs - e.claimedMs < (e.holdMs > 0 ? e.holdMs : r.config().claimHoldMs);
            auto &unneededSince = unneeded_[id];
            if (held || needed(e, players)) unneededSince = 0;
            else if (!unneededSince) unneededSince = nowMs;
            else if (nowMs - unneededSince >= cfg_.recycleAfterMs) {
                if (cfg_.viewCap) spare.push_back(id);  // on demand (below)
                else gone.push_back(id), ++recycled;
            }
        }
        for (const auto id : gone) {
            r.destroy(id);
            forget(id);
            out.destroyed.push_back(id);
        }
        // At capacity, reserve one distant dormant record per replacement. If all
        // records are protected, defer spawning instead of exceeding the cap.
        std::vector<std::pair<float, EntityId>> far;
        bool scanned = false;
        const auto capacityAvailable = [&]() {
            const auto countNow = mine_.size();
            if (!cfg_.maxKept || countNow < cfg_.maxKept) return true;
            if (scanned) return countNow - cfg_.maxKept < far.size();
            scanned = true;
            for (const auto id : mine_) {
                const Entity *e = r.find(id);
                if (!e || e->owner) continue;
                float nearest = 1e9f;
                for (const auto &p : players)
                    if (p.instance == e->instance) nearest = std::min(nearest, distance(p.position, e->sample.position));
                if (nearest > keepClearM) far.push_back({nearest, id});  // never one in or near any view
            }
            std::sort(far.begin(), far.end(), [](const auto &a, const auto &b) { return a.first < b.first || (a.first == b.first && a.second > b.second); });
            return countNow - cfg_.maxKept < far.size();
        };
        // View load (viewCap): what each player's game holds of the NPC people, as the server sends them (its own ones
        // wherever they are, everyone else's within viewRadius). Every player in the list, dead ones too (they still see
        // their street).
        std::vector<std::size_t> load(players.size());
        if (cfg_.viewCap)
            for (std::size_t i = 0; i < players.size(); ++i) load[i] = viewLoad(r, players[i]);
        const auto inView = [&](const Candidate &o, const Entity &e) {
            return e.owner == o.session || (o.instance == e.instance && distance(o.position, e.sample.position) <= cfg_.viewRadius);
        };
        const auto inViewAt = [&](const Candidate &o, const std::string &instance, Vec3 at) {
            return o.instance == instance && distance(o.position, at) <= cfg_.viewRadius;
        };
        // Spawn around each active player whose area is short (and every other player's around the spot too, so two
        // players near each other never see more than one area's worth: their games show 32 people at most).
        // Each player's count once per step (64 players: no O(players x entities) per spawn), kept up to date below.
        std::vector<std::size_t> count(players.size());
        for (std::size_t i = 0; i < players.size(); ++i)
            if (players[i].active) count[i] = countNear(r, players[i].instance, players[i].position);
        for (std::size_t pi = 0; pi < players.size(); ++pi) {
            const auto &p = players[pi];
            if (!p.active) continue;
            const std::size_t perStep = p.arriving ? std::max(cfg_.spawnsPerStep, cfg_.arrivalSpawnsPerStep) : cfg_.spawnsPerStep;
            for (std::size_t n = 0; n < perStep; ++n) {
                if (count[pi] >= cfg_.pedsPerArea || !capacityAvailable()) break;
                bool nearSpot = false;
                const auto spot = pick(r, p, players, &nearSpot);
                if (!spot) break;
                // A returning driver may be on the edge of a populated street.
                // Check the destination's own density too, as dormant fill does.
                if (cfg_.persistent && !p.arriving && !nearSpot) {
                    // A passing driver samples many overlapping circles. Leave the last
                    // tenth of an already busy street for walkers and local arrivals.
                    const auto reserve = p.speed > cfg_.aheadSpeed ? cfg_.pedsPerArea / 10 : 0;
                    if (countNear(r, p.instance, *spot) >= cfg_.pedsPerArea - reserve) break;
                }
                bool full = false;
                for (std::size_t oi = 0; oi < players.size(); ++oi) {
                    const auto &o = players[oi];
                    if (oi != pi && o.active && o.instance == p.instance && distance(o.position, *spot) <= cfg_.areaRadius &&
                        count[oi] >= cfg_.pedsPerArea)
                        full = true;
                }
                if (full) break;
                if (cfg_.viewCap) {
                    // Churn fix: no game is sent more people than it shows. The players whose view the spot is in (and
                    // the one it is spawned for, which may run it) must have room.
                    const auto blocked = [&] {
                        for (std::size_t oi = 0; oi < players.size(); ++oi)
                            if ((oi == pi || inViewAt(players[oi], p.instance, *spot)) && load[oi] >= cfg_.viewCap) return true;
                        return false;
                    };
                    // Persistent world: nobody is removed for room. A near-share or arrival spawn goes ahead and each
                    // game's view keeps its nearest (the wire's pedsOverBudget takes the farthest out of that view);
                    // any other spawn waits for room.
                    if (blocked() && !(cfg_.persistent && (nearSpot || p.arriving))) {
                        if (cfg_.persistent) break;
                        // Room by a person nobody needs, only while this area is short: one who walked away may stay
                        // (in view of nobody's camera cone, beyond recycleRadius) until its place is wanted. No dead zone:
                        // also for the near share of a player whose street around it emptied, and for an arrival.
                        if (float(count[pi]) >= cfg_.recycleBelow * float(cfg_.pedsPerArea) && !nearSpot && !p.arriving) break;
                        const Entity *victim = nullptr;
                        float farthest = -1.f;
                        for (const auto id : spare) {
                            const Entity *e = r.find(id);
                            if (!e) continue;
                            bool frees = true;  // in the view of every player that blocks the spot
                            for (std::size_t oi = 0; oi < players.size() && frees; ++oi)
                                if ((oi == pi || inViewAt(players[oi], p.instance, *spot)) && load[oi] >= cfg_.viewCap)
                                    frees = inView(players[oi], *e);
                            const float d = distance(e->sample.position, p.position);
                            if (frees && d > farthest) farthest = d, victim = e;
                        }
                        if (!victim) break;
                        const EntityId vid = victim->id;
                        for (std::size_t oi = 0; oi < players.size(); ++oi) {
                            if (inView(players[oi], *victim) && load[oi]) --load[oi];
                            if (players[oi].active && players[oi].instance == victim->instance &&
                                distance(players[oi].position, victim->sample.position) <= cfg_.areaRadius && count[oi])
                                --count[oi];
                        }
                        std::erase(spare, vid);
                        r.destroy(vid);
                        forget(vid);
                        out.destroyed.push_back(vid);
                        ++recycled;
                        if (blocked()) break;
                    }
                }
                // Persistent world: a game that runs as many people as it can lets its farthest unneeded one go (a dormant
                // record where it is, out of every view) for a near-share or arrival spawn.
                if (cfg_.persistent && (nearSpot || p.arriving) && r.ownedOfClass(p.session, false) >= r.config().maxOwnedPeds) {
                    EntityId victim = 0;
                    float farthest = -1.f;
                    if (const auto *own = r.ownedSet(p.session))
                        for (const auto id : *own)
                            if (const Entity *e = r.find(id); e && mine_.count(id) && e->policy == Policy::nearest && !needed(*e, players)) {
                                const float d = distance(e->sample.position, p.position);
                                if (d > farthest) farthest = d, victim = id;
                            }
                    if (victim) r.handOff(victim, p.session, players, nowMs, &out.owners, 30000), ++letGo;
                }
                const auto &models = modelsAt(p.instance, *spot, nowMs);
                const auto [model, outfit] = person(models);
                float heading = headingDegrees();
                // Nobody appears near a player who stands still: while few are there, the new ones come walking past.
                if (p.looksAround && !p.dark() && fewNear(r, p))
                    heading = std::remainder(float(std::atan2(p.position.x - spot->x, p.position.y - spot->y) * 180.0 / 3.14159265358979) + heading / 7.f, 360.f);
                const auto changesBefore = out.owners.size();
                const auto id = r.create(Kind::npcPed, Policy::nearest, model, outfit, {*spot, heading, {}}, p.instance, 0,
                                         nowMs, players, &out.owners);
                const SessionId owner = r.find(id)->owner;
                bool room = owner != 0;  // nobody can run it: don't keep a dormant pedestrian
                if (room && cfg_.viewCap && !(cfg_.persistent && (nearSpot || p.arriving)))  // churn fix: its owner's game holds it wherever it is: room there too
                    for (std::size_t oi = 0; oi < players.size(); ++oi)
                        if (players[oi].session == owner && load[oi] >= cfg_.viewCap) room = false;
                if (!room) {
                    r.destroy(id);
                    out.owners.resize(changesBefore);
                    break;
                }
                keep(id);
                out.spawned.push_back(id);
                if (cfg_.persistent) {
                    auto &recent = recentStarts_[p.instance];
                    if (recent.size() >= 512) recent.pop_front();
                    recent.push_back({*spot, nowMs});
                }
                for (std::size_t oi = 0; oi < players.size(); ++oi) {
                    if (players[oi].instance == p.instance && distance(players[oi].position, *spot) <= cfg_.areaRadius) ++count[oi];
                    if (cfg_.viewCap && (players[oi].session == owner || inViewAt(players[oi], p.instance, *spot))) ++load[oi];
                }
            }
        }
        fill(r, players, nowMs, out);
        // Only spend reservations after a successful spawn.
        while (mine_.size() > cfg_.maxKept && !far.empty()) {
            const auto id = far.back().second;
            far.pop_back();
            r.destroy(id);
            forget(id);
            out.destroyed.push_back(id);
            ++capped;

        }
        return out;
    }

    /// Persistent world: people let go to make room near a player (dormant records), since the start.
    std::uint64_t letGo{};

    /// A pedestrian this director spawned (not a site NPC, not police).
    bool spawned(EntityId id) const { return mine_.count(id) != 0; }
    /// The caller removed one of its pedestrians (0.2.43 r3: shed for a wanted player's police).
    void forget(EntityId id) {
        mine_.erase(id);
        lonely_.erase(id);
        unneeded_.erase(id);
        winterMade_.erase(id);
    }
    /// What people wear now (the world's; null: any look).
    void wear(const Season *s) { season_ = s; }
    /// The weather turned: everyone here who is dressed for the other one is made again, dressed for this one, at their
    /// own place, only while they are far from every player: the server does not know where a camera looks (the idle
    /// camera, a turned one), so no direction is safe. Those near a player keep their clothes. `may(id)`: nobody is
    /// busy with them.
    template <class May> void restyle(Registry &r, const std::vector<Candidate> &players, std::int64_t nowMs, May &&may, PopulationStep &out) {
        if (!season_) return;
        if (turn_ != season_->turn()) {
            turn_ = season_->turn();
            restyle_.clear();
            for (const auto id : mine_)
                if (const Entity *e = r.find(id); e && (season_->winter() ? !season_->isWarm(e->model, e->look) : winterMade_.count(id) != 0)) restyle_.push_back(id);
        }
        std::size_t live = 0, dormant = 0;
        for (std::size_t n = std::min(restyle_.size(), restyleScan); n && live < restyleLive && dormant < restyleDormant; --n) {
            const auto id = restyle_.front();
            restyle_.pop_front();
            const Entity *e = r.find(id);
            if (!e || !mine_.count(id)) continue;
            const auto at = e->sample;
            const std::string instance = e->instance;
            const bool held = e->claimedBy && nowMs - e->claimedMs < (e->holdMs > 0 ? e->holdMs : r.config().claimHoldMs);
            if (held || !may(id) || !farFromAll(at.position, instance, players)) {
                restyle_.push_back(id);  // later
                continue;
            }
            ++(e->owner ? live : dormant);
            std::uint64_t model = e->model;
            std::uint32_t outfit{};
            const auto &models = modelsAt(instance, at.position, nowMs);
            const auto looks = looksOf(model, models);  // 0: not one of this place's people (a winter's one)
            if (season_->winter() || !looks) std::tie(model, outfit) = person(models);
            else outfit = season_->look(model, looks, rng_);
            const bool ran = e->owner != 0;
            r.destroy(id);
            forget(id);
            out.destroyed.push_back(id);
            const auto next = r.create(Kind::npcPed, Policy::nearest, model, outfit, at, instance, 0, nowMs,
                                       ran ? players : std::vector<Candidate>{}, ran ? &out.owners : nullptr);
            keep(next);
            out.spawned.push_back(next);
            ++restyled;
        }
    }
    std::uint64_t restyled{};  ///< people dressed anew after the weather turned, since the start
    std::size_t toRestyle() const { return restyle_.size(); }
    static constexpr std::size_t restyleScan = 240, restyleLive = 2, restyleDormant = 60;  ///< a step
    /// Pedestrians removed because no player needed them (recycleRadius), since the start.
    std::uint64_t recycled{};
    /// Dormant records removed over maxKept, since the start.
    std::uint64_t capped{};
    static constexpr float keepClearM = 200.f;  ///< the world budget never retires a person this near a player
    /// People this director keeps now (run by a game or dormant records).
    std::size_t kept() const { return mine_.size(); }

    /// A model a game saw in its own population at `at` (the caller checked it is a catalogue person with outfits).
    void learnModel(const std::string &instance, Vec3 at, PedModel m, std::int64_t nowMs) {
        const auto key = cellKey(instance, at);
        if (!learned_.count(key) && learned_.size() >= maxLearnedCells) return;
        auto &list = learned_[key];
        for (auto &l : list)
            if (l.model.model == m.model) {
                l.ms = nowMs;
                return;
            }
        if (list.size() >= maxLearnedPerCell) list.erase(std::min_element(list.begin(), list.end(), [](const Learned &a, const Learned &b) { return a.ms < b.ms; }));
        list.push_back({m, nowMs});
    }
    /// Distinct models learned in the cell of `at` (tests, the stats line).
    std::size_t learnedAt(const std::string &instance, Vec3 at) const {
        auto it = learned_.find(cellKey(instance, at));
        return it == learned_.end() ? 0 : it->second.size();
    }
    std::size_t learnedTotal() const {
        std::size_t n = 0;
        for (const auto &[c, l] : learned_) n += l.size();
        return n;
    }
    static constexpr std::size_t maxLearnedPerCell = 24, maxLearnedCells = 4096;

    /// Every footprint and fixed spot of every instance (fixed spots: "world"), as f(instance, at).
    template <class F> void forEachSpotAll(F &&f) const {
        for (const auto &[inst, list] : feet_)
            for (const auto &x : list) f(inst, x.at);
        for (const auto &x : cfg_.spots) f(std::string("world"), x);
    }
    /// Every footprint and fixed spot of `instance` (teleport prewarm: the ground height near an arrival).
    template <class F> void forEachSpot(const std::string &instance, F &&f) const {
        if (auto it = feet_.find(instance); it != feet_.end())
            for (const auto &x : it->second) f(x.at);
        for (const auto &x : cfg_.spots) f(x);
    }
    std::size_t footprints(const std::string &instance) const {
        auto it = feet_.find(instance);
        return it == feet_.end() ? 0 : it->second.size();
    }
    std::size_t footprintsTotal() const {
        std::size_t n = 0;
        for (const auto &[inst, list] : feet_) n += list.size();
        return n;
    }

  private:
    /// Persistent world: dormant people out to fillRadius around a few players a step (round robin), at the area's
    /// density over the band fillMin..fillRadius, beyond fillMin of every player (out of every game's view), while the
    /// world budget is below 90 %.
    void fill(Registry &r, const std::vector<Candidate> &players, std::int64_t nowMs, PopulationStep &out) {
        if (!cfg_.persistent || cfg_.fillRadius <= cfg_.fillMin || players.empty()) return;
        const float area = std::max(cfg_.fillArea > 0.f ? cfg_.fillArea : cfg_.areaRadius, 1.f);
        const auto target = std::size_t(float(cfg_.pedsPerArea) * (cfg_.fillRadius * cfg_.fillRadius - cfg_.fillMin * cfg_.fillMin) / (area * area));
        for (std::size_t k = 0; k < std::min(cfg_.fillPlayersPerStep, players.size()); ++k) {
            const auto &p = players[fillNext_++ % players.size()];
            if (!p.active) continue;
            if (cfg_.maxKept && mine_.size() * 10 >= cfg_.maxKept * 9) return;
            std::size_t have = 0;
            std::vector<Vec3> people;
            const float spacing = cfg_.clearance * 2;
            const float reach = cfg_.fillRadius + cfg_.clearance;
            r.nearby(p.instance, p.position, reach, [&](const Entity &e) {
                if (e.kind != Kind::npcPed && e.kind != Kind::policePed) return;
                const float d = distance(e.sample.position, p.position);
                if (d > reach) return;
                people.push_back(e.sample.position);
                have += e.kind == Kind::npcPed && mine_.count(e.id) && d >= cfg_.fillMin && d <= cfg_.fillRadius;
            });
            const auto observers = spawnObservers(players, p, cfg_.fillRadius, cfg_.fillMin);
            std::vector<Vec3> ok;
            if (cfg_.fillPerStep && have < target) {
                const auto consider = [&](Vec3 at) {
                    if (beyondXY(at, p.position, cfg_.fillRadius)) return;
                    const float d = distance(at, p.position);
                    if (d < cfg_.fillMin || d > cfg_.fillRadius) return;
                    for (const auto &o : observers)
                        if (distance(o.position, at) < cfg_.fillMin) return;
                    for (const auto &q : people)
                        if (!beyondXY(q, at, spacing) && distance(q, at) < spacing) return;
                    ok.push_back(at);
                };
                if (auto it = feet_.find(p.instance); it != feet_.end())
                    for (const auto &f : it->second) consider(f.at);
                blocks_.visit(cfg_.spots, p.position, cfg_.fillRadius, consider);
            }
            // Only the newly occupied spot changes eligibility within this batch.
            for (std::size_t n = 0; n < cfg_.fillPerStep && have < target && !ok.empty(); ++n) {
                if (cfg_.maxKept && mine_.size() * 10 >= cfg_.maxKept * 9) break;
                // The street's own density, wherever its spots are: never more than pedsPerArea within fillArea of the
                // spot (a single street's spots would otherwise take a whole circle's worth).
                std::optional<Vec3> chosen;
                for (int tries = 0; tries < 8 && !chosen; ++tries) {
                    const Vec3 c = ok[std::uniform_int_distribution<std::size_t>(0, ok.size() - 1)(rng_)];
                    std::size_t around = 0;
                    for (const auto &q : people) around += distance(q, c) <= area;
                    if (around < cfg_.pedsPerArea) chosen = c;
                }
                if (!chosen) break;
                const Vec3 at = *chosen;
                const auto &models = modelsAt(p.instance, at, nowMs);
                const auto [model, outfit] = person(models);
                const float heading = headingDegrees();
                const auto id = r.create(Kind::npcPed, Policy::nearest, model, outfit, {at, heading, {}}, p.instance, 0, nowMs, {}, nullptr);
                keep(id);
                out.spawned.push_back(id);
                people.push_back(at);
                ++have, ++filled;
                if (n + 1 < cfg_.fillPerStep && have < target)
                    std::erase_if(ok, [&](Vec3 q) { return distance(q, at) < spacing; });
            }
        }
    }
    std::size_t fillNext_{};
  public:
    /// Persistent world: dormant people made by fill(), since the start.
    std::uint64_t filled{};
  private:
    struct Foot {
        Vec3 at;
        std::int64_t ms;
    };

    struct Learned {
        PedModel model;
        std::int64_t ms;
    };
    std::string cellKey(const std::string &instance, Vec3 at) const {
        const float c = cfg_.learnCell > 1.f ? cfg_.learnCell : 250.f;
        return instance + '#' + std::to_string(int(std::floor(at.x / c))) + ',' + std::to_string(int(std::floor(at.y / c)));
    }
    bool farFromAll(Vec3 at, const std::string &instance, const std::vector<Candidate> &players) const {
        const float far = std::max(Candidate::aroundM, cfg_.viewRange);
        return std::none_of(players.begin(), players.end(), [&](const Candidate &o) { return o.instance == instance && distance(o.position, at) <= far; });
    }
    void keep(EntityId id) {
        mine_.insert(id);
        if (season_ && season_->winter()) winterMade_.insert(id);
    }
    /// Someone out of `models` (modelsAt), dressed for the weather. A zone keeps its own people.
    std::pair<std::uint64_t, std::uint32_t> person(const std::vector<PedModel> &models) {
        static const Season any;
        const Season &s = season_ ? *season_ : any;
        const bool street = &models == &cfg_.models || &models == &scratch_;
        return street ? s.passerBy(models, rng_) : s.person(models, rng_);
    }
    std::uint32_t looksOf(std::uint64_t model, const std::vector<PedModel> &models) const {
        for (const auto *list : {&models, &cfg_.models})
            for (const auto &m : *list)
                if (m.model == model) return std::max(1u, m.outfits);
        return 0;
    }
    /// A configured zone's models, else the models the games saw around here (learnModel), else the configured pool.
    const std::vector<PedModel> &modelsAt(const std::string &instance, Vec3 at, std::int64_t nowMs = 0) {
        for (const auto &z : cfg_.zones)
            if (!z.models.empty() && z.instance == instance && distance(z.center, at) <= z.radius) return z.models;
        if (auto it = learned_.find(cellKey(instance, at)); it != learned_.end()) {
            scratch_.clear();
            for (const auto &l : it->second)
                if (!nowMs || nowMs - l.ms <= cfg_.learnKeepMs) scratch_.push_back(l.model);
            if (scratch_.size() >= std::max<std::size_t>(1, cfg_.learnMin)) return scratch_;
        }
        return cfg_.models;
    }
    /// Whether some player needs `e` (recycleRadius): close to one, or in one's wide cone within despawnRadius.
    bool needed(const Entity &e, const std::vector<Candidate> &players) const {
        for (const auto &p : players) {
            if (p.instance != e.instance) continue;
            const float d = distance(p.position, e.sample.position);
            if (d <= cfg_.recycleRadius) return true;
            if (d > std::min(cfg_.despawnRadius, std::max(cfg_.viewRadius, cfg_.recycleRadius))) continue;  // only what it could see
            const float bearing = float(std::atan2(e.sample.position.x - p.position.x, e.sample.position.y - p.position.y) * 180.0 / 3.14159265358979);
            if (std::abs(std::remainder(bearing - p.heading, 360.f)) <= cfg_.recycleHalfAngle) return true;
        }
        return false;
    }

    /// What `p`'s game holds of the NPC people (viewCap): the ones it runs, wherever they are, and every other one within
    /// viewRadius (police and site people too: they take the same slots).
    std::size_t viewLoad(const Registry &r, const Candidate &p) const {
        std::size_t n = 0;
        r.nearby(p.instance, p.position, cfg_.viewRadius, [&](const Entity &e) {
            if ((e.kind == Kind::npcPed || e.kind == Kind::policePed) && e.owner != p.session &&
                distance(e.sample.position, p.position) <= cfg_.viewRadius) ++n;
        });
        if (const auto *owned = r.ownedSet(p.session))
            for (auto id : *owned)
                if (const auto *e = r.find(id); e && (e->kind == Kind::npcPed || e->kind == Kind::policePed)) ++n;
        return n;
    }

    std::size_t countNear(const Registry &r, const std::string &instance, Vec3 at) const {
        std::size_t n = 0;
        r.nearby(instance, at, cfg_.areaRadius, [&](const Entity &e) {
            if (e.kind == Kind::npcPed && mine_.count(e.id) && distance(e.sample.position, at) <= cfg_.areaRadius) ++n;
        });
        return n;
    }

    /// Whether `at` is in a player's camera cone (within viewRange, within viewHalfAngle of its heading).
    bool seen(Vec3 at, const Candidate &o) const {
        const float dx = at.x - o.position.x, dy = at.y - o.position.y;
        const float d = std::hypot(dx, dy);
        if (d > cfg_.viewRange && (!cfg_.persistent || d > 80.f)) return false;
        const float bearing = float(std::atan2(dx, dy) * 180.0 / 3.14159265358979);
        const float half = o.speed < 1.f && cfg_.stillHalfAngle > 0.f ? cfg_.stillHalfAngle : cfg_.viewHalfAngle;
        return std::abs(std::remainder(bearing - o.heading, 360.f)) <= half;
    }
    /// How near a spot may be to player `o`: arrivalMin while its game holds the screen dark (an arrival), nearMin when
    /// out of its view (0: spawnMin), spawnMin when it could see the spot.
    float floorFor(const Candidate &o) const {
        if (o.dark()) return std::max(cfg_.arrivalMin, cfg_.clearance);
        return cfg_.nearMin > 0.f ? std::min(cfg_.nearMin, cfg_.spawnMin) : cfg_.spawnMin;
    }
  public:
    /// Whether a new person at `at` is allowed by every player of `instance` (no dead zone, never seen popping in): not
    /// nearer than floorFor(o) to any player, not nearer than spawnMin to a player that could see it. `inView`: some
    /// player (whose screen is not held dark) could see it.
    bool allowedAt(Vec3 at, const std::string &instance, const std::vector<Candidate> &players, bool *inView = nullptr) const {
        const float influence = std::max({80.f, cfg_.viewRange, cfg_.spawnMin, cfg_.arrivalMin, cfg_.clearance});
        bool any = false;
        for (const auto &o : players) {
            if (o.instance != instance) continue;
            if (beyondXY(o.position, at, influence)) continue;
            const float od = o.nearness(at);
            if (od < floorFor(o)) return false;
            const bool dark = o.dark();
            if (o.looksAround && !dark && od <= Candidate::aroundPedM) return false;
            const bool sees = !dark && seen(at, o);
            if (sees && (od < cfg_.spawnMin || (cfg_.persistent && od <= 80.f))) return false;
            any |= sees;
        }
        if (inView) *inView = any;
        return true;
    }
  private:
    // Both live creation and distant fill write the same degree-based wire pose.
    float headingDegrees() { return std::uniform_real_distribution<float>(-180.f, 180.f)(rng_); }

    /// A footprint or spot within spawnMax of `p`, allowed by allowedAt and clear of other pedestrians; out of every
    /// player's view when such a spot exists (nobody sees a person pop in). `nearSpot`: it serves p's near share.
    std::optional<Vec3> pick(const Registry &r, const Candidate &p, const std::vector<Candidate> &players, bool *nearSpot = nullptr) {
        std::vector<Vec3> hidden, shown, ahead, near;
        std::vector<Vec3> people;
        std::size_t nearNow = 0;
        r.nearby(p.instance, p.position, cfg_.spawnMax + cfg_.clearance, [&](const Entity &e) {
            if ((e.kind == Kind::npcPed || e.kind == Kind::policePed) && e.instance == p.instance &&
                distance(e.sample.position, p.position) <= cfg_.spawnMax + cfg_.clearance) {
                people.push_back(e.sample.position);
                if (e.kind == Kind::npcPed && mine_.count(e.id) && cfg_.nearShareRadius > 0.f &&
                    distance(e.sample.position, p.position) <= cfg_.nearShareRadius)
                    ++nearNow;
            }
        });
        // A fast driver leaves the near-share circle in a few seconds. Refilling
        // it behind them seeds the same street again on every return trip and
        // bypasses the destination density check intended for a lasting world.
        const bool drivingPast = cfg_.persistent && !p.arriving && p.speed > cfg_.aheadSpeed;
        const bool nearShort = !drivingPast && !p.arriving && cfg_.nearShare && nearNow < cfg_.nearShare;
        const float reach = std::min(cfg_.spawnMax, r.config().ownerRadius);  // where this player may run it
        // At crossings an NPC walks clear almost immediately. Remember successful
        // starts independently of current poses, including across owner changes.
        // Filter once per viewer, not once per candidate point on the map.
        constexpr float startSpacing = 6.f;
        std::vector<Vec3> recent;
        if (cfg_.persistent && !p.dark()) {
            if (const auto it = recentStarts_.find(p.instance); it != recentStarts_.end())
                for (const auto &start : it->second)
                    if (!beyondXY(start.at, p.position, reach + startSpacing)) recent.push_back(start.at);
        }
        const auto observers = spawnObservers(players, p, reach, std::max({80.f, cfg_.viewRange, cfg_.spawnMin, cfg_.arrivalMin, cfg_.clearance}));
        const auto consider = [&](Vec3 at) {
            if (beyondXY(at, p.position, reach)) return;
            const float d = distance(at, p.position);
            if (d > reach) return;
            bool inView = false;
            if (!allowedAt(at, p.instance, observers, &inView)) return;
            for (const auto &start : recent)
                if (!beyondXY(start, at, startSpacing) && distance(start, at) < startSpacing) return;
            for (const auto &q : people)
                if (distance(q, at) < cfg_.clearance) return;
            if (!inView && p.speed > cfg_.aheadSpeed && !p.arriving) {
                const float bearing = float(std::atan2(at.x - p.position.x, at.y - p.position.y) * 180.0 / 3.14159265358979);
                const float angle = std::abs(std::remainder(bearing - p.heading, 360.f));
                if (drivingPast && d <= cfg_.nearShareRadius && angle > 90.f) return;
                if (angle <= cfg_.aheadHalfAngle) ahead.push_back(at);
            }
            (inView ? shown : hidden).push_back(at);
            if (nearShort && !inView && d <= cfg_.nearShareRadius) near.push_back(at);
        };
        if (auto it = feet_.find(p.instance); it != feet_.end())
            for (const auto &f : it->second) consider(f.at);
        blocks_.visit(cfg_.spots, p.position, reach, consider);
        const auto any = [&](const std::vector<Vec3> &v) { return v[std::uniform_int_distribution<std::size_t>(0, v.size() - 1)(rng_)]; };
        // No dead zone: the street right around the player first while it is short there (out of everyone's view).
        if (!near.empty()) {
            if (nearSpot) *nearSpot = true;
            return any(near);
        }
        // Moving fast: where it is going (people behind it would be recycled at once).
        if (!ahead.empty() && std::uniform_int_distribution<int>(0, 3)(rng_)) return any(ahead);
        auto &from = hidden.empty() ? shown : hidden;
        if (from.empty()) return std::nullopt;
        if (!p.looksAround) return any(from);
        if (fewNear(r, p)) {  // on its way to the street right around the player: that one's share
            if (nearSpot && !p.dark()) *nearSpot = true;
            return any(from);
        }
        const Vec3 a = any(from), b = any(from);  // the farther of two: less to see
        return distance(a, p.position) < distance(b, p.position) ? b : a;
    }
    /// Fewer people right around `p` than belong there (nearShare; without one a quarter of the street).
    bool fewNear(const Registry &r, const Candidate &p) const {
        std::size_t n = 0;
        const float radius = cfg_.nearShareRadius > 0.f ? cfg_.nearShareRadius : 40.f;
        r.nearby(p.instance, p.position, radius, [&](const Entity &e) { n += e.kind == Kind::npcPed && distance(e.sample.position, p.position) <= radius; });
        return n < (cfg_.nearShare ? cfg_.nearShare : cfg_.pedsPerArea / 4);
    }

    PopulationConfig cfg_;
    SpotBlocks blocks_{cfg_.spots, [](Vec3 at) { return at; }};
    std::mt19937_64 rng_;
    std::unordered_map<std::string, std::deque<Foot>> feet_, recentStarts_;
    std::unordered_map<EntityId, std::int64_t> lonely_, unneeded_;
    const Season *season_{};
    std::uint64_t turn_{};
    std::deque<EntityId> restyle_;             ///< still dressed for the other weather
    std::unordered_set<EntityId> winterMade_;  ///< dressed for winter
    std::unordered_set<EntityId> mine_;  ///< the pedestrians this director spawned (not site NPCs)
    std::unordered_map<std::string, std::vector<Learned>> learned_;  ///< area models per cell (learnModel)
    std::vector<PedModel> scratch_;
};

}  // namespace sixm::world
