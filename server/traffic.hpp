#pragma once
// Shared traffic and parked cars (0.2.43 stages 5-6): the server
// decides every NPC car (where, which model, which paint, which driver in which clothes, how it drives) and every
// parked car; the nearest capable player's game drives each NPC car (Policy::nearest), parked cars stay dormant
// (server-held, Policy::parked) until a player claims one (enters it, hits it). Every other game shows a copy, so every
// screen shows the same cars in the same paint with the same drivers.
//
// Persistent worlds use configured spots, native lane and kerb reports, and NPC traffic observations.
// Legacy transient worlds also learn from player tracks. Pure rules over the entity registry,
// seeded randomness, no clock of its own (tests/entity_registry.cpp "traffic").
#include "server/entity_registry.hpp"
#include "server/population.hpp"
#include <cmath>
#include <algorithm>
#include <deque>
#include <random>

namespace sixm::world {

/// A place a car can stand: position and heading (server frame degrees, clockwise from +y, as player poses).
struct Spot {
    Vec3 at{};
    float heading{};
};

/// What the server chose for a car besides its model: the paint (vehicle_look.hpp canonical text, "" = none chosen),
/// the driver (NPC cars) and how it drives.
struct VehicleDress {
    std::uint64_t driverModel{};   ///< 0: no driver (parked cars)
    std::uint32_t driverOutfit{};
    float cruise{};                ///< m/s, TASK_VEHICLE_DRIVE_WANDER / SET_DRIVE_TASK_CRUISE_SPEED
    std::uint32_t style{};         ///< the game's driving style flags
    std::string look;              ///< canonical look text (shared/vehicle_look.hpp)
    bool entered{};                ///< a player claimed it by entering: the owner drives it, no AI intent
    bool jacked{};                 ///< ...and pulled its NPC driver out (the driver leaves and flees on every screen)
    bool lookReported{};           ///< the look came from an owner's read (first report wins, never replaced)
    bool winter{};                 ///< its driver was dressed for winter (server/winter_looks.hpp)
    bool scripted{};               ///< a script's car (server/npc_drivers.hpp): none of the street's rules apply to it
};

struct TrafficConfig {
    bool traffic = false;           ///< [population] classes has "traffic"
    bool parked = false;            ///< ... "parked"
    std::size_t carsPerArea = 16;   ///< NPC cars within areaRadius of any player
    std::size_t parkedPerArea = 24; ///< parked cars within areaRadius of any player
    float areaRadius = 200.f;
    /// 0.2.43 world-sync fix: parked cars are counted within this (0: areaRadius). A game shows 32 server cars, so they
    /// stand where they are seen (the street around the player), not spread over 200 m.
    float parkedAreaRadius = 0.f;
    /// As PopulationConfig::recycleRadius: a car no player needs (farther than this from every player and out of every
    /// player's recycleHalfAngle cone within despawnRadius) for recycleAfterMs goes, so a driver's area count and its
    /// game's slots free up for the cars ahead. Never a car a player entered. 0: off.
    float recycleRadius = 0.f;
    float recycleHalfAngle = 75.f;
    std::int64_t recycleAfterMs = 2000;
    float aheadSpeed = 8.f;         ///< a player faster than this (m/s) gets three of four new cars ahead when it can
    float spawnMin = 60.f;          ///< never closer than this to any player
    float spawnMax = 180.f;         ///< and within this of the player it is spawned for
    /// 0.2.43 traffic-zero fix (two-client test 2026-12-18: not one server car at the marina spawn, in any session
    /// since the world-sync fix): cars spawn only at learned lane and kerb spots, and the few the games find around the
    /// marina lie beyond car_spawn_max_m (150 m, 180 before). No car came, so none drove there to teach the lanes nearer,
    /// and the street stayed empty for good. When a player's ring (spawnMin..spawnMax) has no free spot, its spawns look
    /// out to wideRadius (0: the registry's owner radius; parked cars no further than the ring, beyond it no game shows
    /// them) and in to wideMin (below spawnMin only out of every player's view); those cars count for it within that
    /// radius and are not recycled while its ring stays empty (wideKeepMs).
    float wideMin = 25.f;
    float wideRadius = 0.f;
    std::int64_t wideKeepMs = 10000;
    float viewRange = 120.f;        ///< out of every player's camera cone within this range, when another spot allows
    float viewHalfAngle = 55.f;     ///< degrees either side of a player's heading
    float despawnRadius = 250.f;    ///< no player within this...
    std::int64_t despawnAfterMs = 10000;  ///< ...for this long: removed
    std::int64_t dormantKeepMs = 600000;  ///< an abandoned NPC car stays dormant this long
    std::size_t maxDormant = 64;          ///< per instance (the oldest dormant NPC cars go first)
    float roadSpeed = 5.f;          ///< a player moving faster than this is on a road
    float roadSpacing = 18.f;       ///< one road spot per this many metres
    float parkedSpacing = 7.f;      ///< one parked spot per this many metres
    std::size_t spotsPerInstance = 4000;
    std::int64_t parkAfterMs = 3000;  ///< a player who drove stands still this long: a parked spot
    std::int64_t droveWithinMs = 15000;
    float clearance = 6.f;          ///< no new car within this of another car
    std::size_t spawnsPerStep = 1;  ///< per player per class per step (2 Hz)
    float cruiseMin = 9.f, cruiseMax = 15.f;
    std::uint32_t style = 786603;   ///< GTA's "normal" driving style flags (PROBES.md R3)
    std::vector<std::uint64_t> models;   ///< ground cars from the vehicle catalogue (required)
    std::vector<PedModel> drivers;       ///< driver models with outfit counts (required for traffic)
    std::vector<std::string> looks;      ///< canonical looks the server picks from ("" in the list = the game's own)
    std::vector<Spot> roadSpots, parkedSpots;  ///< configured spots (lasting, every instance)
    std::vector<KeepOut> keepOut;
    /// Area models (2026-12-18): car models the games saw in their own traffic near a place (learnModel), per
    /// learnCell metres; a road spawn there picks from them once learnMin distinct ones were seen within learnKeepMs.
    float learnCell = 250.f;
    std::size_t learnMin = 3;
    std::int64_t learnKeepMs = 1800000;
    /// 0.2.43 no dead zone (as PopulationConfig): spawnMin holds only for a spot a player could see; one out of every
    /// player's view may be as near as nearMin (0: spawnMin for every spot, the old ring).
    float nearMin = 0.f;
    /// While fewer than nearShare moving cars are within nearShareRadius of a player, its next car goes to a hidden lane
    /// spot within that radius when there is one (cars keep passing a player who stands still). 0: off.
    float nearShareRadius = 0.f;
    std::size_t nearShare = 0;
    /// Persistent world: a player driving faster than aheadSpeed keeps this many moving cars on the road in front of it
    /// (aheadHalfAngle, aheadMin to spawnMax), up to that many above carsPerArea. carsPerArea counts every direction, so
    /// a full area of side streets and cars already passed left the road ahead empty.
    std::size_t aheadShare = 6;
    float aheadHalfAngle = 35.f, aheadMin = 110.f;
    float stillHalfAngle = 0.f;     ///< a player slower than 1 m/s: this cone (it may turn its camera; 0: viewHalfAngle)
    /// Teleport prewarm: an arriving player's area fills this many cars of each class a step, near spots included
    /// (arrivalMin from it); its own view does not count while its game holds the screen dark (Candidate::curtain).
    std::size_t arrivalSpawnsPerStep = 6;
    float arrivalMin = 8.f;
    /// 0.2.43 one persistent world population (2026-12-18):
    /// distance from players is never a
    /// reason to remove a car. No despawn, no recycling, no dormant timeout: a car no game runs is a record the server
    /// drives on along its lanes near players (server/world_motion.hpp; parked cars stay exactly where they are). maxKept
    /// is the world budget: over it, records farthest from every player go first, never one within keepClearM of a player,
    /// one a game runs or one a player entered.
    bool persistent = false;
    std::size_t maxKept = 0;
    /// The world around each player is filled with dormant cars out to fillRadius (moving cars beyond fillMin, parked ones
    /// beyond parkedFillMin: out of every game's view) at the area's density, a few players a step, below 90 % of the
    /// budget. 0: off.
    float fillRadius = 0.f, fillMin = 0.f, parkedFillMin = 0.f;
    /// The fill's densities: carsPerArea per circle of fillArea, parkedPerArea per circle of parkedFillArea (0: the area
    /// radii). The views' radii, so a game driving into filled streets is never sent more cars than it shows.
    float fillArea = 0.f, parkedFillArea = 0.f;
    std::size_t fillPerStep = 1, fillPlayersPerStep = 4;
};

class TrafficDirector {
  public:
    TrafficDirector(TrafficConfig config, std::uint64_t seed) : cfg_(std::move(config)), rng_(seed ^ 0x7AFF1Cull) {}
    const TrafficConfig &config() const { return cfg_; }
    bool enabled() const { return (cfg_.traffic || cfg_.parked) && !cfg_.models.empty(); }

    /// A player's accepted position, about once a second. Returns the speed estimate (m/s; 0 on the first call).
    float observe(SessionId session, const std::string &instance, Vec3 at, std::int64_t nowMs) {
        auto &m = motion_[session];
        float speed = 0;
        if (m.ms && m.instance == instance && nowMs > m.ms) {
            const float dt = float(nowMs - m.ms) / 1000.f;
            const float dx = at.x - m.at.x, dy = at.y - m.at.y;
            const float moved = std::hypot(dx, dy);
            speed = dt > 0 && dt < 3 ? moved / dt : 0;
            // Speed alone cannot distinguish a lane from a sprint, a shortcut or
            // a teleport, or a parking bay from a traffic light. Never feed these
            // guesses back into the persistent world's lane graph and parked pool.
            if (!cfg_.persistent && speed >= cfg_.roadSpeed && speed < 70.f) {
                m.heading = float(std::atan2(dx, dy) * 180.0 / 3.14159265358979);
                m.droveMs = nowMs;
                m.stillMs = 0;
                m.parked = false;
                learn(roads_[instance], {at, m.heading}, cfg_.roadSpacing, nowMs);
            } else if (!cfg_.persistent && speed < .5f) {
                if (!m.stillMs) m.stillMs = nowMs;
                if (!m.parked && m.droveMs && nowMs - m.droveMs <= cfg_.droveWithinMs && nowMs - m.stillMs >= cfg_.parkAfterMs) {
                    m.parked = true;
                    learn(kerbs_[instance], {at, m.heading}, cfg_.parkedSpacing, nowMs);
                }
            } else {
                m.stillMs = 0;
            }
        }
        m.at = at;
        m.ms = nowMs;
        m.instance = instance;
        return speed;
    }
    void forgetSession(SessionId s) {
        motion_.erase(s);
        for (auto &w : wideMs_) w.erase(s);
    }
    /// A lane the game or an NPC car showed (spotReport road, an NPC car driving): a road spot with its direction.
    void learnRoad(const std::string &instance, Spot s, std::int64_t nowMs) { learn(roads_[instance], s, cfg_.roadSpacing, nowMs); }
    /// A kerb the game showed (spotReport kerb): a parked spot, facing along the road.
    void learnKerb(const std::string &instance, Spot s, std::int64_t nowMs) { learn(kerbs_[instance], s, cfg_.parkedSpacing, nowMs); }
    std::size_t roadSpotsTotal() const { return total(roads_); }
    std::size_t parkedSpotsTotal() const { return total(kerbs_); }

    /// One step (2 Hz): despawn, then spawn NPC cars and parked cars where an area is short.
    PopulationStep step(Registry &r, const std::vector<Candidate> &players, std::int64_t nowMs) {
        PopulationStep out;
        if (!enabled()) return out;
        for (auto it = learned_.begin(); it != learned_.end();) {
            std::erase_if(it->second, [&](const LearnedModel &l) { return nowMs - l.ms > cfg_.learnKeepMs; });
            it = it->second.empty() ? learned_.erase(it) : std::next(it);
        }
        std::vector<EntityId> gone;
        std::map<std::string, std::vector<std::pair<std::int64_t, EntityId>>> dormantCars;
        if (!cfg_.persistent) for (const auto &[id, e] : r.all()) {
            if ((e.kind != Kind::npcVehicle && e.kind != Kind::parkedVehicle) || e.scripted) continue;
            bool near = false;
            for (const auto &p : players)
                if (p.instance == e.instance && distance(p.position, e.sample.position) <= cfg_.despawnRadius) near = true;
            auto &since = lonely_[id];
            if (near) since = 0;
            else if (!since) since = nowMs;
            if (since && nowMs - since >= cfg_.despawnAfterMs && !cfg_.persistent) {
                gone.push_back(id);
                continue;
            }
            if (cfg_.recycleRadius > 0.f && !cfg_.persistent) {  // 0.2.43 world-sync fix: cars nobody needs make room for the ones ahead
                const auto d = dress_.find(id);
                const bool kept = (d != dress_.end() && d->second.entered) ||
                                  (e.claimedBy && nowMs - e.claimedMs < (e.holdMs > 0 ? e.holdMs : r.config().claimHoldMs));
                auto &spare = unneeded_[id];
                if (kept || needed(e, players, r, nowMs)) spare = 0;
                else if (!spare) spare = nowMs;
                else if (nowMs - spare >= cfg_.recycleAfterMs) {
                    gone.push_back(id);
                    ++recycled;
                    continue;
                }
            }
            if (e.kind == Kind::npcVehicle && !e.owner && !cfg_.persistent) {
                auto &d = dormantAt_[id];
                if (!d) d = nowMs;
                if (nowMs - d >= cfg_.dormantKeepMs) gone.push_back(id);
                else dormantCars[e.instance].push_back({d, id});
            } else {
                dormantAt_.erase(id);
            }
        }
        for (auto &[inst, list] : dormantCars)
            if (list.size() > cfg_.maxDormant) {
                std::sort(list.begin(), list.end());
                for (std::size_t i = 0; i < list.size() - cfg_.maxDormant; ++i) gone.push_back(list[i].second);
            }
        std::sort(gone.begin(), gone.end());
        gone.erase(std::unique(gone.begin(), gone.end()), gone.end());
        for (const auto id : gone) {
            r.destroy(id);
            forget(id);
            out.destroyed.push_back(id);
        }
        // Each player's counts once per step (64 players: no O(players x entities) per spawn), kept up to date below.
        std::vector<std::size_t> moving(players.size()), parked(players.size()), standing(players.size());
        for (std::size_t i = 0; i < players.size(); ++i)
            if (players[i].active && players[i].vehicles) {
                moving[i] = countNear(r, Kind::npcVehicle, players[i].instance, players[i].position);
                parked[i] = countNear(r, Kind::parkedVehicle, players[i].instance, players[i].position);
                // Waiting where no game runs them (a queue down the road): they must not use up the street round the player.
                if (r.config().vehicleGrantRadius > 0.f)
                    r.nearby(players[i].instance, players[i].position, areaOf(Kind::npcVehicle), [&](const Entity &e) {
                        const float d = distance(e.sample.position, players[i].position);
                        standing[i] += e.kind == Kind::npcVehicle && !e.owner && !e.sample.velocity.x && !e.sample.velocity.y &&
                                       d > r.config().vehicleGrantRadius && d <= areaOf(Kind::npcVehicle);
                    });
            }
        const auto othersFull = [&](Kind kind, std::size_t pi, Vec3 at) {
            const auto &counts = kind == Kind::parkedVehicle ? parked : moving;
            const std::size_t cap = kind == Kind::parkedVehicle ? cfg_.parkedPerArea : cfg_.carsPerArea;
            for (std::size_t oi = 0; oi < players.size(); ++oi) {
                const auto &o = players[oi];
                if (oi != pi && o.active && o.vehicles && o.instance == players[pi].instance && distance(o.position, at) <= areaOf(kind) &&
                    counts[oi] >= cap)
                    return true;
            }
            return false;
        };
        std::size_t carsNow = 0;
        if (cfg_.persistent && cfg_.maxKept)
            for (const auto &[id, e] : r.all()) carsNow += !e.scripted && (e.kind == Kind::npcVehicle || e.kind == Kind::parkedVehicle);
        // At capacity, reserve one distant dormant record per replacement. If all
        // records are protected, defer spawning instead of exceeding the cap.
        std::vector<std::pair<float, EntityId>> far;
        bool scanned = false;
        const auto capacityAvailable = [&]() {
            const auto countNow = carsNow;
            if (!cfg_.maxKept || countNow < cfg_.maxKept) return true;
            if (scanned) return countNow - cfg_.maxKept < far.size();
            scanned = true;
            for (const auto &[id, e] : r.all()) {
                if ((e.kind != Kind::npcVehicle && e.kind != Kind::parkedVehicle) || e.scripted) continue;
                const auto d = dress_.find(id);
                if (e.owner || (d != dress_.end() && d->second.entered)) continue;
                float nearest = 1e9f;
                for (const auto &p : players)
                    if (p.instance == e.instance) nearest = std::min(nearest, distance(p.position, e.sample.position));
                if (nearest > keepClearM) far.push_back({nearest, id});
            }
            std::sort(far.begin(), far.end(), [](const auto &a, const auto &b) { return a.first < b.first || (a.first == b.first && a.second > b.second); });
            return countNow - cfg_.maxKept < far.size();
        };
        // Traffic-zero fix: what each player has within the wide radius, counted only for a player whose ring is empty.
        std::vector<std::size_t> movingWide(players.size(), npos), parkedWide(players.size(), npos);
        const auto wideCount = [&](Kind kind, std::size_t pi) {
            auto &counts = kind == Kind::parkedVehicle ? parkedWide : movingWide;
            if (counts[pi] == npos) counts[pi] = countNear(r, kind, players[pi].instance, players[pi].position, wideReach(r, kind));
            return counts[pi];
        };
        const auto made = [&](Kind kind, const std::string &instance, Vec3 at) {
            auto &counts = kind == Kind::parkedVehicle ? parked : moving;
            auto &wideCounts = kind == Kind::parkedVehicle ? parkedWide : movingWide;
            for (std::size_t oi = 0; oi < players.size(); ++oi) {
                if (players[oi].instance != instance) continue;
                const float d = distance(players[oi].position, at);
                if (d <= areaOf(kind)) ++counts[oi];
                if (wideCounts[oi] != npos && d <= wideReach(r, kind)) ++wideCounts[oi];
            }
        };
        // A spot in the player's ring; none free there: one within the wide radius (the ring is marked empty, so the cars
        // within that radius stay), while fewer than `cap` cars of the class are within it. A ring with spots again while
        // that many are still there waits for them (no new mark: after wideKeepMs the ones nobody needs are recycled).
        bool wideSpot = false;
        const auto spotFor = [&](Kind kind, std::size_t pi, std::size_t cap) -> std::optional<Spot> {
            const auto &p = players[pi];
            auto &marks = wideMs_[kind == Kind::parkedVehicle];
            wideSpot = false;
            if (auto s = pick(r, p, players, kind == Kind::npcVehicle, false)) {
                const auto m = marks.find(p.session);
                if (m != marks.end() && nowMs - m->second <= cfg_.wideKeepMs && wideCount(kind, pi) >= cap) return std::nullopt;
                return s;
            }
            marks[p.session] = nowMs;
            if (wideCount(kind, pi) >= cap) return std::nullopt;
            auto s = pick(r, p, players, kind == Kind::npcVehicle, true);
            wideSpot = s.has_value();
            return s;
        };
        for (std::size_t pi = 0; pi < players.size(); ++pi) {
            const auto &p = players[pi];
            if (!p.active) continue;
            std::size_t perStep = p.arriving ? std::max(cfg_.spawnsPerStep, cfg_.arrivalSpawnsPerStep) : cfg_.spawnsPerStep;
            if (cfg_.persistent && p.speed > 20.f) perStep = std::max<std::size_t>(perStep, 4);  // the road ahead passes in seconds
            if (cfg_.traffic && p.vehicles && !cfg_.drivers.empty())
                for (std::size_t n = 0; n < perStep; ++n) {
                    // No dead zone: a street whose cars all drove off from around a still player gets one more near it
                    // (out of view) even with its area full, up to nearShare more.
                    bool nearOnly = false;
                    const bool aheadOnly = cfg_.persistent && !p.arriving && p.speed > cfg_.aheadSpeed &&
                                           moving[pi] < cfg_.carsPerArea + cfg_.aheadShare && carsAhead(r, p) < cfg_.aheadShare;
                    if (aheadOnly) {
                    } else if (moving[pi] >= cfg_.carsPerArea) {
                        // Cars the server drives in from outside fill the area count too: they never stop the near ones.
                        const std::size_t most = cfg_.persistent && !p.looksAround && r.config().vehicleGrantRadius > 0.f ? 2 * cfg_.carsPerArea
                                                                                                        : cfg_.carsPerArea + cfg_.nearShare;
                        if (!cfg_.nearShare || p.arriving || moving[pi] - std::min(moving[pi], standing[pi]) >= most ||
                            nearOrComing(r, p) >= nearWanted(p))
                            break;
                        nearOnly = true;
                    }
                    std::optional<Spot> spot;
                    if (aheadOnly) spot = pick(r, p, players, true, false, true);
                    if (!spot && aheadOnly && moving[pi] >= cfg_.carsPerArea) break;
                    if (!spot) spot = spotFor(Kind::npcVehicle, pi, cfg_.carsPerArea + (nearOnly ? cfg_.nearShare : 0));
                    if (!spot || !capacityAvailable() || othersFull(Kind::npcVehicle, pi, spot->at)) break;
                    if (nearOnly && distance(spot->at, p.position) > cfg_.nearShareRadius && !coming(p, spot->at, spot->heading)) break;
                    VehicleDress dress;
                    seat(dress);
                    dress.cruise = std::uniform_real_distribution<float>(cfg_.cruiseMin, cfg_.cruiseMax)(rng_);
                    dress.style = cfg_.style;
                    const auto id = make(r, Kind::npcVehicle, Policy::nearest, *spot, p.instance, players, nowMs, dress, out, false, &p);
                    if (!id) break;
                    wideSpawns += wideSpot;
                    ++carsNow;
                    made(Kind::npcVehicle, p.instance, spot->at);
                }
            if (cfg_.parked && p.vehicles)
                for (std::size_t n = 0; n < perStep; ++n) {
                    if (parked[pi] >= cfg_.parkedPerArea) break;
                    const auto spot = spotFor(Kind::parkedVehicle, pi, cfg_.parkedPerArea);
                    if (!spot || !capacityAvailable() || othersFull(Kind::parkedVehicle, pi, spot->at)) break;
                    if (!make(r, Kind::parkedVehicle, Policy::parked, *spot, p.instance, players, nowMs, {}, out)) break;
                    wideSpawns += wideSpot;
                    ++carsNow;
                    made(Kind::parkedVehicle, p.instance, spot->at);
                }
        }
        fill(r, players, nowMs, out, carsNow);
        // Only spend reservations after a successful spawn.
        while (carsNow > cfg_.maxKept && !far.empty()) {
            const auto id = far.back().second;
            far.pop_back();
            r.destroy(id);
            forget(id);
            out.destroyed.push_back(id);
            ++capped;
            --carsNow;
        }
        return out;
    }
    /// Persistent world: dormant cars made by fill(), since the start.
    std::uint64_t filled{};

    /// A player claimed `id` (entered it, hit it). Entering: the claimer drives it, no AI intent; it stays an NPC car
    /// (or a parked car) in the registry, so viewers keep the same copy.
    /// True when this claim jacked the car's NPC driver (first time only).
    bool claimed(EntityId id, bool entered) {
        auto it = dress_.find(id);
        if (it == dress_.end() || !entered) return false;
        it->second.entered = true;
        if (it->second.driverModel && !it->second.jacked) return it->second.jacked = true;
        return false;
    }
    /// The owner's read of its car's paint: kept when the car has no look yet (first report wins; a look chosen from
    /// car_looks or reported before is never replaced). `look` must be canonical (the caller parsed it).
    /// 0.2.43 world-sync fix (two-client test: a car red on one screen, yellow on the other): each accepted
    /// paint is also kept for its model (modelLooks), and the next cars of that model spawn with one of those looks, so
    /// every screen paints them from their enter (no first-read race between owner and copies).
    bool reportLook(EntityId id, const std::string &look, std::uint64_t model = 0) {
        auto it = dress_.find(id);
        if (it == dress_.end() || look.empty() || !it->second.look.empty()) return false;
        it->second.look = look;
        it->second.lookReported = true;
        if (model && (modelLooks_.count(model) || modelLooks_.size() < maxLookModels)) {
            auto &list = modelLooks_[model];
            if (std::find(list.begin(), list.end(), look) == list.end()) {
                if (list.size() >= maxLooksPerModel) list.erase(list.begin());
                list.push_back(look);
            }
        }
        return true;
    }
    static constexpr std::size_t maxLooksPerModel = 8, maxLookModels = 512;
    std::size_t modelLooks() const { return modelLooks_.size(); }
    /// Cars removed because no player needed them (recycleRadius), since the start.
    std::uint64_t recycled{};
    /// Dormant records removed over maxKept (persistence), since the start.
    std::uint64_t capped{};
    static constexpr float keepClearM = 300.f;  ///< the world budget never retires a car this near a player (every view)
    /// Persistent world: moving cars let go so a game at its car limit can be given new ones near it, since the start.
    std::uint64_t letGo{};
    /// Cars spawned beyond a player's ring because it had no free spot (traffic-zero fix: wideRadius), since the start.
    std::uint64_t wideSpawns{};
    /// A car model a game saw in its own traffic at `at` (the caller checked it is one of cfg.models).
    void learnModel(const std::string &instance, Vec3 at, std::uint64_t model, std::int64_t nowMs) {
        const auto key = cellKey(instance, at);
        if (!learned_.count(key) && learned_.size() >= maxLearnedCells) return;
        auto &list = learned_[key];
        for (auto &l : list)
            if (l.model == model) {
                l.ms = nowMs;
                return;
            }
        if (list.size() >= maxLearnedPerCell) list.erase(std::min_element(list.begin(), list.end(), [](const LearnedModel &a, const LearnedModel &b) { return a.ms < b.ms; }));
        list.push_back({model, nowMs});
    }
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
    void wear(const Season *s) { season_ = s; }
    /// The weather turned: the drivers of cars no game has (`unseen(id)`) change; the others once theirs is.
    template <class Unseen> void restyle(Unseen &&unseen) {
        if (!season_ || cfg_.drivers.empty()) return;
        if (turn_ != season_->turn()) {
            turn_ = season_->turn();
            restyle_.clear();
            for (const auto &[id, d] : dress_)
                if (d.driverModel && !d.scripted && (season_->winter() ? !season_->isWarm(d.driverModel, d.driverOutfit) : d.winter)) restyle_.push_back(id);
        }
        for (std::size_t n = std::min<std::size_t>(restyle_.size(), 200); n; --n) {
            const auto id = restyle_.front();
            restyle_.pop_front();
            const auto it = dress_.find(id);
            if (it == dress_.end() || it->second.entered || it->second.jacked) continue;
            if (!unseen(id)) restyle_.push_back(id);
            else seat(it->second), ++restyled;
        }
    }
    std::uint64_t restyled{};  ///< drivers changed after the weather turned, since the start
    std::size_t toRestyle() const { return restyle_.size(); }
    void add(EntityId id, VehicleDress dress) { dress_[id] = std::move(dress); }  ///< a car made elsewhere (npc_drivers.hpp)
    const VehicleDress *dress(EntityId id) const {
        auto it = dress_.find(id);
        return it == dress_.end() ? nullptr : &it->second;
    }
    void forget(EntityId id) {
        dress_.erase(id);
        lonely_.erase(id);
        dormantAt_.erase(id);
        unneeded_.erase(id);
    }
    /// Every lane spot of every instance (configured ones: "world"), as f(instance, spot).
    template <class F> void forEachLane(F &&f) const {
        for (const auto &[inst, list] : roads_)
            for (const auto &l : list) f(inst, l.spot);
        for (const auto &x : cfg_.roadSpots) f(std::string("world"), x);
    }
    /// Every road and kerb spot of `instance`, learned and configured (teleport prewarm: the ground near an arrival).
    template <class F> void forEachSpot(const std::string &instance, F &&f) const {
        for (const Spots *list : {&roads_, &kerbs_})
            if (auto it = list->find(instance); it != list->end())
                for (const auto &l : it->second) f(l.spot.at);
        for (const auto &x : cfg_.roadSpots) f(x.at);
        for (const auto &x : cfg_.parkedSpots) f(x.at);
    }
    std::size_t roadSpots(const std::string &instance) const { return sizeOf(roads_, instance); }
    std::size_t parkedSpots(const std::string &instance) const { return sizeOf(kerbs_, instance); }

  private:
    struct Learned {
        Spot spot;
        std::int64_t ms;
    };
    struct Motion {
        Vec3 at{};
        std::int64_t ms{}, droveMs{}, stillMs{};
        float heading{};
        bool parked{};
        std::string instance;
    };
    using Spots = std::unordered_map<std::string, std::deque<Learned>>;

    static std::size_t total(const Spots &s) {
        std::size_t n = 0;
        for (const auto &[inst, list] : s) n += list.size();
        return n;
    }
    static std::size_t sizeOf(const Spots &s, const std::string &instance) {
        auto it = s.find(instance);
        return it == s.end() ? 0 : it->second.size();
    }
    void learn(std::deque<Learned> &list, Spot s, float spacing, std::int64_t nowMs) {
        if (keptOut(cfg_.keepOut, s.at)) return;
        for (auto &l : list)
            if (distance(l.spot.at, s.at) < spacing) {
                l.ms = nowMs;
                return;
            }
        list.push_back({s, nowMs});
        while (list.size() > cfg_.spotsPerInstance) list.pop_front();
    }
    std::size_t uniform(std::size_t n) { return std::uniform_int_distribution<std::size_t>(0, n ? n - 1 : 0)(rng_); }

    /// The farthest moving car `p` drives that is behind it (out of its view) and beyond spawnMin goes to another player
    /// or the server (dormant: WorldMotion drives it on), not back to `p` for 30 s. False: none.
    bool letGoCar(Registry &r, const Candidate &p, const std::vector<Candidate> &players, std::int64_t nowMs, PopulationStep &out) {
        const auto *own = r.ownedSet(p.session);
        if (!own) return false;
        EntityId victim = 0;
        float farthest = cfg_.spawnMin;
        for (const auto id : *own) {
            const Entity *e = r.find(id);
            if (!e || e->kind != Kind::npcVehicle || e->policy != Policy::nearest || e->scripted) continue;
            if (const auto d = dress_.find(id); d == dress_.end() || d->second.entered) continue;
            if (e->claimedBy && nowMs - e->claimedMs < (e->holdMs > 0 ? e->holdMs : r.config().claimHoldMs)) continue;
            if (seen(e->sample.position, p)) continue;
            const float d = distance(e->sample.position, p.position);
            if (d > farthest) farthest = d, victim = id;
        }
        if (!victim) return false;
        r.handOff(victim, p.session, players, nowMs, &out.owners, 30000);
        ++letGo;
        return true;
    }

    /// Persistent world: dormant cars in lanes and at kerbs out to fillRadius around a few players a step (round robin),
    /// beyond every player's fillMin (moving) / parkedFillMin (parked), at the area densities over the band.
    void fill(Registry &r, const std::vector<Candidate> &players, std::int64_t nowMs, PopulationStep &out, std::size_t total) {
        if (!cfg_.persistent || cfg_.fillRadius <= 0.f || players.empty()) return;
        for (std::size_t k = 0; k < std::min(cfg_.fillPlayersPerStep, players.size()); ++k) {
            const auto &p = players[fillNext_++ % players.size()];
            if (!p.active || !p.vehicles) continue;
            for (const bool road : {true, false}) {
                if (road ? !cfg_.traffic || cfg_.drivers.empty() : !cfg_.parked) continue;
                const Kind kind = road ? Kind::npcVehicle : Kind::parkedVehicle;
                const float inner = road ? cfg_.fillMin : cfg_.parkedFillMin;
                const float influence = std::max({inner, cfg_.viewRange, 80.f});
                const float area = std::max(road ? (cfg_.fillArea > 0.f ? cfg_.fillArea : areaOf(kind)) : (cfg_.parkedFillArea > 0.f ? cfg_.parkedFillArea : areaOf(kind)), 1.f);
                if (cfg_.fillRadius <= inner) continue;
                const auto target = std::size_t(float(road ? cfg_.carsPerArea : cfg_.parkedPerArea) *
                                                (cfg_.fillRadius * cfg_.fillRadius - inner * inner) / (area * area));
                std::size_t have = 0;
                std::vector<Vec3> cars;
                const float spacing = cfg_.clearance * 2;
                const float reach = cfg_.fillRadius + cfg_.clearance;
                r.nearby(p.instance, p.position, reach, [&](const Entity &e) {
                    if (!isVehicle(e.kind)) return;
                    const float d = distance(e.sample.position, p.position);
                    if (d > reach) return;
                    cars.push_back(e.sample.position);
                    have += e.kind == kind && d >= inner;
                });
                if (cfg_.maxKept && total * 10 >= cfg_.maxKept * 9) return;
                const auto observers = spawnObservers(players, p, cfg_.fillRadius, influence);
                // Preserve a few lanes in the direction of travel before the
                // circular background budget is consumed behind a fast driver.
                // Only rank already qualified, out-of-sight street samples.
                const bool driving = road && !p.arriving && p.speed > cfg_.aheadSpeed;
                const float radians = p.heading * .01745329252f;
                const float fx = std::sin(radians), fy = std::cos(radians);
                const auto downStreet = [&](Vec3 at) {
                    const float dx = at.x - p.position.x, dy = at.y - p.position.y;
                    const float ahead = dx*fx + dy*fy;
                    return ahead >= inner && ahead <= inner + area && std::abs(dx*fy - dy*fx) <= .45f * area;
                };
                std::size_t forward = 0;
                if (driving) for (const auto &c : cars) forward += downStreet(c);
                std::vector<Spot> ok, approach;
                if (cfg_.fillPerStep && have < target) {
                    const auto consider = [&](const Spot &s) {
                        if (beyondXY(s.at, p.position, cfg_.fillRadius)) return;
                        const float d = distance(s.at, p.position);
                        if (d < inner || d > cfg_.fillRadius) return;
                        for (const auto &o : observers)
                            if (!beyondXY(o.position, s.at, influence) &&
                                (distance(o.position, s.at) < inner ||
                                (o.looksAround && !o.dark() && distance(o.position, s.at) <= Candidate::aroundM) ||
                                (!o.dark() && (!road || distance(o.position, s.at) <= 80.f)
                                    && seen(s.at, o)))) return;
                        for (const auto &c : cars)
                            if (!beyondXY(c, s.at, spacing) && distance(c, s.at) < spacing) return;
                        ok.push_back(s);
                        if (driving && forward < std::min<std::size_t>(4, cfg_.carsPerArea) &&
                            d > cfg_.viewRange && downStreet(s.at)) approach.push_back(s);
                    };
                    const Spots &learned = road ? roads_ : kerbs_;
                    if (auto it = learned.find(p.instance); it != learned.end())
                        for (const auto &l : it->second) consider(l.spot);
                    (road ? roadBlocks_ : parkedBlocks_).visit(road ? cfg_.roadSpots : cfg_.parkedSpots, p.position, cfg_.fillRadius, consider);
                }
                for (std::size_t n = 0; n < cfg_.fillPerStep && have < target && !ok.empty(); ++n) {
                    if (cfg_.maxKept && total * 10 >= cfg_.maxKept * 9) return;
                    // The street's own density wherever its lanes are: never more of the class than its per-area count
                    // within the fill's area of the spot.
                    std::optional<Spot> chosen;
                    const std::size_t cap = road ? cfg_.carsPerArea : cfg_.parkedPerArea;
                    for (int tries = 0; tries < 8 && !chosen; ++tries) {
                        const auto &pool = tries < 4 && !approach.empty() ? approach : ok;
                        const Spot c = pool[uniform(pool.size())];
                        std::size_t around = 0;
                        for (const auto &q : cars) around += distance(q, c.at) <= area;
                        if (around < cap) chosen = c;
                    }
                    if (!chosen) break;
                    const Spot s = *chosen;
                    if (driving && downStreet(s.at)) ++forward;
                    VehicleDress dress;
                    if (road) {
                        seat(dress);
                        dress.cruise = std::uniform_real_distribution<float>(cfg_.cruiseMin, cfg_.cruiseMax)(rng_);
                        dress.style = cfg_.style;
                    }
                    if (!make(r, kind, road ? Policy::nearest : Policy::parked, s, p.instance, {}, nowMs, dress, out, true)) break;
                    cars.push_back(s.at);
                    ++have, ++filled, ++total;
                    if (n + 1 < cfg_.fillPerStep && have < target) {
                        const auto occupied = [&](const Spot &q) { return distance(q.at, s.at) < spacing; };
                        std::erase_if(ok, occupied);
                        if (forward >= std::min<std::size_t>(4, cfg_.carsPerArea)) approach.clear();
                        else std::erase_if(approach, occupied);
                    }
                }
            }
        }
    }
    std::size_t fillNext_{};

    // Use a horizontal footprint on the same deck. Slightly inconsistent height
    // reads must not let two cars occupy the same space. Also reserve the next
    // 750 ms of a moving car's path while the new vehicle streams in. The path
    // check only runs for a final candidate, inside the existing model query.
    static bool overlaps(Vec3 car, Vec3 at) {
        const float x = at.x - car.x, y = at.y - car.y;
        return std::abs(at.z - car.z) < 3.f && x*x + y*y < 7.f*7.f;
    }
    static bool blocked(const Sample &car, Vec3 at) {
        const float x = at.x - car.position.x, y = at.y - car.position.y;
        if (std::abs(at.z - car.position.z) >= 3.f) return false;
        if (overlaps(car.position, at)) return true;
        const float vx = car.velocity.x, vy = car.velocity.y;
        const float toward = x*vx + y*vy;
        if (toward <= 0.f) return false;
        const float t = std::min(.75f, toward / std::max(1.f, vx*vx + vy*vy));
        const float dx = x - t*vx, dy = y - t*vy;
        return dx*dx + dy*dy < 4.f*4.f;
    }
    EntityId make(Registry &r, Kind kind, Policy policy, const Spot &spot, const std::string &instance,
                  const std::vector<Candidate> &players, std::int64_t nowMs, VehicleDress dress, PopulationStep &out,
                  bool dormant = false, const Candidate *driver = nullptr) {
        std::vector<std::uint64_t> here;
        if (auto it = learned_.find(cellKey(instance, spot.at)); it != learned_.end()) {  // the area's own cars
            for (const auto &l : it->second)
                if (nowMs - l.ms <= cfg_.learnKeepMs) here.push_back(l.model);

        }
        const auto &pool = here.size() >= std::max<std::size_t>(1, cfg_.learnMin) ? here : cfg_.models;
        std::unordered_map<std::uint64_t, unsigned> nearbyModels;
        std::unordered_map<std::string, unsigned> nearbyLooks;
        bool occupied = false;
        r.nearby(instance, spot.at, 125.f, [&](const Entity &e) {  // blocked() looks 0.75 s ahead of the fastest cars
            if (!isVehicle(e.kind)) return;
            const float gap = distance(e.sample.position, spot.at);
            if (blocked(e.sample, spot.at)) occupied = true;
            if (gap > 75.f) return;
            ++nearbyModels[e.model];
            if (const auto d = dress_.find(e.id); d != dress_.end() && !d->second.look.empty())
                ++nearbyLooks[d->second.look];
        });
        if (occupied) return 0;
        // Farther than a game is given cars (RegistryConfig::vehicleGrantRadius) the server drives it until one is near.
        const float grant = cfg_.persistent ? r.config().vehicleGrantRadius : 0.f;
        const bool serverDriven = kind == Kind::npcVehicle && grant > 0.f && driver && distance(spot.at, driver->position) > grant;
        // Only release an existing car to make room after its replacement
        // passes the final occupancy check. A blocked lane must not cause churn.
        if (cfg_.persistent && driver && !serverDriven && r.ownedOfClass(driver->session, true) >= r.config().maxOwnedVehicles &&
            !letGoCar(r, *driver, players, nowMs, out)) return 0;
        const auto varied = [&](const auto &choices, const auto &counts) {
            const auto start = uniform(choices.size());
            auto best = start;
            unsigned least = ~0u;
            for (std::size_t i = 0; i < choices.size(); ++i) {
                const auto j = (i + start) % choices.size();
                const auto found = counts.find(choices[j]);
                if (found == counts.end()) return j;
                if (found->second < least) least = found->second, best = j;
            }
            return best;
        };
        const auto model = pool[varied(pool, nearbyModels)];
        if (!cfg_.looks.empty()) dress.look = cfg_.looks[varied(cfg_.looks, nearbyLooks)];
        else if (auto it = modelLooks_.find(model); it != modelLooks_.end() && !it->second.empty())
            dress.look = it->second[varied(it->second, nearbyLooks)], dress.lookReported = true;
        Sample at{spot.at, spot.heading, {}};
        const auto id = r.create(kind, policy, model, 0, at, instance, 0, nowMs, players, &out.owners);
        if (kind == Kind::npcVehicle && !r.find(id)->owner && !dormant && !serverDriven) {  // nobody can drive it: don't keep a dormant car
            r.destroy(id);
            return 0;
        }
        dress_[id] = std::move(dress);
        out.spawned.push_back(id);
        return id;
    }

    static constexpr std::size_t npos = std::size_t(-1);
    float areaOf(Kind kind) const { return kind == Kind::parkedVehicle && cfg_.parkedAreaRadius > 0.f ? cfg_.parkedAreaRadius : cfg_.areaRadius; }
    /// How far a player's spawns look when its ring has no free spot: wideRadius (0: the owner radius), never beyond the
    /// owner radius (the player must be able to run the car) or despawnRadius, never short of the ring itself. Parked
    /// cars: the ring (a game is shown parked cars within 150 m: interest; one further out would only stand unseen).
    float wideReach(const Registry &r, Kind kind) const {
        const float owner = r.config().ownerRadius, ring = std::min(cfg_.spawnMax, owner);
        if (kind == Kind::parkedVehicle) return ring;
        return std::max(std::min({cfg_.wideRadius > 0.f ? cfg_.wideRadius : owner, owner, cfg_.despawnRadius}), ring);
    }
    std::size_t countNear(const Registry &r, Kind kind, const std::string &instance, Vec3 at, float radius = 0.f) const {
        std::size_t n = 0;
        const float area = radius > 0.f ? radius : areaOf(kind);
        r.nearby(instance, at, area, [&](const Entity &e) {
            if (e.kind == kind && distance(e.sample.position, at) <= area) ++n;
        });
        return n;
    }
    /// Whether some player needs `e` (recycleRadius; within the wide radius of a player whose ring was empty lately).
    bool needed(const Entity &e, const std::vector<Candidate> &players, const Registry &r, std::int64_t nowMs) const {
        const auto &wideMs = wideMs_[e.kind == Kind::parkedVehicle];
        for (const auto &p : players) {
            if (p.instance != e.instance) continue;
            const float d = distance(p.position, e.sample.position);
            if (d <= cfg_.recycleRadius) return true;
            if (const auto w = wideMs.find(p.session); w != wideMs.end() && nowMs - w->second <= cfg_.wideKeepMs && d <= wideReach(r, e.kind))
                return true;
            if (d > cfg_.despawnRadius) continue;
            const float bearing = float(std::atan2(e.sample.position.x - p.position.x, e.sample.position.y - p.position.y) * 180.0 / 3.14159265358979);
            if (std::abs(std::remainder(bearing - p.heading, 360.f)) <= cfg_.recycleHalfAngle) return true;
        }
        return false;
    }
    std::string cellKey(const std::string &instance, Vec3 at) const {
        const float c = cfg_.learnCell > 1.f ? cfg_.learnCell : 250.f;
        return instance + '#' + std::to_string(int(std::floor(at.x / c))) + ',' + std::to_string(int(std::floor(at.y / c)));
    }
    /// Whether `at` is in a player's camera cone (within viewRange, within viewHalfAngle of its heading).
    bool seen(Vec3 at, const Candidate &o) const {
        const float dx = at.x - o.position.x, dy = at.y - o.position.y;
        const float d = std::hypot(dx, dy);
        if ((d > cfg_.viewRange && (!cfg_.persistent || d > 80.f)) || d < 1.f) return d < 1.f;
        const float bearing = float(std::atan2(dx, dy) * 180.0 / 3.14159265358979);
        const float half = o.speed < 1.f && cfg_.stillHalfAngle > 0.f ? cfg_.stillHalfAngle : cfg_.viewHalfAngle;
        return std::abs(std::remainder(bearing - o.heading, 360.f)) <= half;
    }
    /// The ring's inner edge for a spot out of player `o`'s view (nearMin, or spawnMin without it); arrivalMin while its
    /// game holds the screen dark.
    float hiddenFloor(const Candidate &o) const {
        if (o.dark()) return std::max(cfg_.arrivalMin, cfg_.clearance);
        return cfg_.nearMin > 0.f ? std::min(cfg_.nearMin, cfg_.spawnMin) : cfg_.spawnMin;
    }
    // Match the local handoff's coveredBay. Four distinct records in this
    // band let clients replace the local lot while the screen is still dark.
    bool inFront(const Candidate &p, Vec3 at) const {
        const float bearing = float(std::atan2(at.x - p.position.x, at.y - p.position.y) * 180.0 / 3.14159265358979);
        return std::abs(std::remainder(bearing - p.heading, 360.f)) <= cfg_.aheadHalfAngle;
    }
    std::size_t carsAhead(const Registry &r, const Candidate &p) const {
        std::size_t n = 0;
        r.nearby(p.instance, p.position, cfg_.spawnMax, [&](const Entity &e) {
            n += e.kind == Kind::npcVehicle && e.instance == p.instance && distance(e.sample.position, p.position) <= cfg_.spawnMax &&
                 inFront(p, e.sample.position);
        });
        return n;
    }
    /// Nothing appears near a player who stands still (Candidate::looksAround): its street gets cars that drive in from
    /// beyond aroundM, in a lane that leads past it.
    bool coming(const Candidate &p, Vec3 at, float heading) const {
        if (!p.looksAround) return false;
        const float a = heading * .01745329252f, dx = p.position.x - at.x, dy = p.position.y - at.y;
        const float along = dx * std::sin(a) + dy * std::cos(a), aside = std::abs(dx * std::cos(a) - dy * std::sin(a));
        return along > 0.f && along <= 2 * Candidate::aroundM && aside <= cfg_.nearShareRadius / 2;
    }
    /// Those still on their way count too, so two more; the area's own cap stays, so a player who drives off meets as many
    /// cars as before.
    std::size_t nearWanted(const Candidate &p) const { return p.looksAround ? std::max<std::size_t>(cfg_.nearShare, 4) + 2 : cfg_.nearShare; }
    std::size_t nearOrComing(const Registry &r, const Candidate &p) const {
        std::size_t n = 0;
        r.nearby(p.instance, p.position, std::max(cfg_.nearShareRadius, 2.5f * Candidate::aroundM), [&](const Entity &e) {
            n += e.kind == Kind::npcVehicle && e.instance == p.instance &&
                 (distance(e.sample.position, p.position) <= cfg_.nearShareRadius || coming(p, e.sample.position, e.sample.heading));
        });
        return n;
    }
    static bool arrivalBay(Vec3 at, Vec3 viewer) {
        const float x = at.x - viewer.x, y = at.y - viewer.y;
        return x*x + y*y > 36.f && x*x + y*y <= 3600.f && std::abs(at.z - viewer.z) < 2.f;
    }
    /// A spot between spawnMin and spawnMax of `p`, at least spawnMin from every player of its instance and clear of
    /// other cars; out of every player's view when such a spot exists. `wide` (its ring had none): between wideMin and
    /// wideReach, and nearer than spawnMin to a player only out of that player's view.
    std::optional<Spot> pick(const Registry &r, const Candidate &p, const std::vector<Candidate> &players, bool road, bool wide = false,
                             bool aheadOnly = false) {
        std::vector<Spot> hidden, shown, ahead, near;
        // Only where this player may run it (a car nobody may run is not made): within the registry's owner radius.
        // Parked cars: within their own area (a game is shown parked cars within 150 m; one counted nowhere would make
        // room for another, and another).
        float reach = wide ? wideReach(r, road ? Kind::npcVehicle : Kind::parkedVehicle) : std::min(cfg_.spawnMax, r.config().ownerRadius);
        if (!road && cfg_.parkedAreaRadius > 0.f) reach = std::min(reach, std::max(cfg_.parkedAreaRadius, hiddenFloor(p) + cfg_.clearance));
        const float wideNearest = std::min(cfg_.spawnMin, std::max(cfg_.wideMin, cfg_.clearance));
        std::vector<Vec3> cars;  // the vehicles that could be within clearance of a spot in reach (once, not per spot)
        const bool prewarmLot = cfg_.persistent && !road && p.dark();
        std::size_t nearNow = 0, bays = 0;
        const float checkRange = reach + std::max(cfg_.clearance, 8.f);
        r.nearby(p.instance, p.position, checkRange, [&](const Entity &e) {
            if (isVehicle(e.kind) && e.instance == p.instance && distance(e.sample.position, p.position) <= checkRange) {
                cars.push_back(e.sample.position);
                if (prewarmLot && e.kind == Kind::parkedVehicle && arrivalBay(e.sample.position, p.position)) ++bays;
                if (e.kind == Kind::npcVehicle && cfg_.nearShareRadius > 0.f && (distance(e.sample.position, p.position) <= cfg_.nearShareRadius || coming(p, e.sample.position, e.sample.heading)))
                    ++nearNow;
            }
        });
        const bool nearShort = road && !p.arriving && nearNow < nearWanted(p);
        const float influence = std::max({80.f, cfg_.viewRange, cfg_.spawnMin, cfg_.arrivalMin, cfg_.clearance});
        const auto observers = spawnObservers(players, p, reach, influence);
        const auto consider = [&](const Spot &s) {
            if (beyondXY(s.at, p.position, reach)) return;
            const float d = distance(s.at, p.position);
            if (d > reach || (aheadOnly && (d < cfg_.aheadMin || !inFront(p, s.at)))) return;
            bool inView = false;
            for (const auto &o : observers) {
                if (beyondXY(o.position, s.at, influence)) continue;
                const float od = o.nearness(s.at);
                const bool dark = o.dark();
                // Out of view: down to nearMin (wide: wideMin); never nearer than that. Seen: spawnMin.
                const float floor = dark ? hiddenFloor(o) : wide ? std::min(wideNearest, hiddenFloor(o)) : hiddenFloor(o);
                if (od < floor) return;
                if (o.looksAround && !dark && od <= Candidate::aroundM) return;
                const bool sees = !dark && seen(s.at, o);
                // With players facing opposite directions all learned lanes can be
                // inside an estimated cone. Keep distant moving traffic in the
                // simulation; each game checks its actual camera before creation.
                if (sees && (od < cfg_.spawnMin || (cfg_.persistent && (!road || od <= 80.f)))) return;
                inView |= sees;
            }
            for (const auto &c : cars)
                if (distance(c, s.at) < cfg_.clearance || overlaps(c, s.at)) return;
            (inView ? shown : hidden).push_back(s);
            if (prewarmLot && bays < 4 && !inView && arrivalBay(s.at, p.position)) near.push_back(s);
            if (nearShort && ((!inView && d <= cfg_.nearShareRadius) || coming(p, s.at, s.heading))) near.push_back(s);
            // Ahead of the player (within 70 degrees of its heading) and out of view: where it is going next.
            const float bearing = float(std::atan2(s.at.x - p.position.x, s.at.y - p.position.y) * 180.0 / 3.14159265358979);
            if (!inView && !p.arriving && std::abs(std::remainder(bearing - p.heading, 360.f)) <= 70.f) ahead.push_back(s);
        };
        const Spots &learned = road ? roads_ : kerbs_;
        if (auto it = learned.find(p.instance); it != learned.end())
            for (const auto &l : it->second) consider(l.spot);
        (road ? roadBlocks_ : parkedBlocks_).visit(road ? cfg_.roadSpots : cfg_.parkedSpots, p.position, reach, consider);
        // No dead zone: cars keep passing a player whose street around it emptied (a hidden lane nearby first).
        if (!near.empty()) return near[uniform(near.size())];
        // Half of the hidden spawns ahead of the player when it can (a driver meets the traffic instead of leaving it);
        // three of four for a player driving faster than aheadSpeed (0.2.43 world-sync fix: cars behind it are recycled).
        if (!ahead.empty() && std::uniform_int_distribution<int>(0, 3)(rng_) < (p.speed > cfg_.aheadSpeed ? 3 : 2))
            return ahead[uniform(ahead.size())];
        auto &from = hidden.empty() ? shown : hidden;
        if (from.empty()) return std::nullopt;
        return from[uniform(from.size())];
    }

    TrafficConfig cfg_;
    SpotBlocks roadBlocks_{cfg_.roadSpots, [](const Spot &s) { return s.at; }};
    SpotBlocks parkedBlocks_{cfg_.parkedSpots, [](const Spot &s) { return s.at; }};
    std::mt19937_64 rng_;
    Spots roads_, kerbs_;
    std::unordered_map<SessionId, Motion> motion_;
    /// A driver, dressed for the weather.
    void seat(VehicleDress &dress) {
        static const Season any;
        std::tie(dress.driverModel, dress.driverOutfit) = (season_ ? *season_ : any).passerBy(cfg_.drivers, rng_);
        dress.winter = season_ && season_->winter();
    }
    const Season *season_{};
    std::uint64_t turn_{};
    std::deque<EntityId> restyle_;
    std::unordered_map<EntityId, VehicleDress> dress_;
    std::unordered_map<EntityId, std::int64_t> lonely_, dormantAt_, unneeded_;
    std::unordered_map<SessionId, std::int64_t> wideMs_[2];  ///< [parked]: when the player's ring last had no free spot
    struct LearnedModel {
        std::uint64_t model;
        std::int64_t ms;
    };
    std::unordered_map<std::string, std::vector<LearnedModel>> learned_;
    std::unordered_map<std::uint64_t, std::vector<std::string>> modelLooks_;
};

}  // namespace sixm::world
