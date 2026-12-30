#pragma once
// Shared pedestrians (0.2.43): the wire side
// of the entity registry. The server decides the pedestrians (PopulationDirector), the nearest capable player's game
// runs each (Registry, Policy::nearest), every other capable player within interest gets a copy (Interest, Scheduler).
//
// No sockets and no clock: the server (server/main.cpp) passes the players and the time and sends the records this
// returns; the tests (tests/entity_registry.cpp) drive it the same way. Records:
//   owner:  enter + tag 13 (identity) + tag 14 (grant, role 1, intent wander) = the spawn order; or `own` (role 1) when
//           it already sees the entity; `own` role 0 (the old grant) when it no longer runs it.
//   viewer: enter + tag 13 / pose / leaveScope / destroy, as for players (entity ids from World::allocate).
// Only sessions with populationCapability own or see NPCs; a viewer gets an entity only after its owner's first sample.
//
// 0.2.43 police and sites (server/police.hpp, server/population_sites.hpp): police units (officers: wire kind 8;
// police cars as NPC cars 6) owned by their wanted player (sticky) and site NPCs (fixed placements, nearest owner); tag 18
// (NpcBehaviour) carries what each does and the state every game applies, on enter and again on a pose when it
// changes. Resources reach the sites through NpcApi (server/npc_api.hpp).
// Shared world v1 (feature/shared-world-v1): NPC combat (server/npc_combat.hpp: engage claims, forwarded hits, body
// states, bodies removed together, loot once per entity), in-place hand-over (tag 254 on own), the robbery clerk the robber's
// game adopts (tag 13 kind 9, sticky to the robber) and crew dispatch notices (server/crew_dispatch.hpp). Each behind its
// own capability bit and switch; a client without the bit sees exactly what it saw before.
#include "protocol/codec.hpp"
#include "server/crew_dispatch.hpp"
#include "server/npc_api.hpp"
#include "server/npc_combat.hpp"
#include "server/npc_drivers.hpp"
#include "server/police.hpp"
#include "server/population_sites.hpp"
#include "server/population.hpp"
#include "server/sample_window.hpp"
#include "server/traffic.hpp"
#include "server/world_motion.hpp"
#include "shared/vehicle_look.hpp"
#include <iostream>
#include <functional>
#include <utility>

namespace sixm {

/// [population] in gameplay.toml (with [online] ambient_ped_models for the models).
struct PopulationSettings {
    bool enabled = false;
    /// [population] drivers: how many people may drive for the server's scripts at once (server/npc_drivers.hpp). Also with
    /// `enabled` off: then there is nothing else of this file (scriptsOnly), and the games keep their own street.
    std::size_t maxDrivers = 0;
    void scriptsOnly() {
        pedestrians = traffic.traffic = traffic.parked = persistent = robberyClerks = false;
        sites.clear();
        police = {}, combat = {}, crew = {};
    }
    bool pedestrians = true;          ///< [population] classes has "pedestrians" (absent classes: pedestrians only)
    world::PopulationConfig director;
    world::TrafficConfig traffic;     ///< classes "traffic" / "parked" (0.2.43 stages 5-6), off by default
    float ownerRadius = 90.f;
    float carGrantM = 140.f;  ///< persistent: a car goes to a game only this near its player (0: ownerRadius)
    std::size_t maxOwned = 12;
    /// Per game and class (0.2.43 fix): the owned reports hold 32 pedestrians and 32 cars.
    std::size_t maxOwnedPeds = 30, maxOwnedVehicles = 30;
    /// 0.2.43 r3 review: NPC people (police included) one game is sent at most: its 32 NPC slots
    /// (adapters/larp/npc_roles.hpp maxSlots). What it runs first, then police, then the rest, nearest first.
    std::size_t viewerPeds = 32;
    /// 0.2.43 world-sync fix (two-client test: cars near a player invisible): a game creates 32 server cars
    /// (adapters/larp/traffic_roles.hpp maxCars), its own first. With two players near each other it was sent up to 24
    /// moving + 20 parked + what it owns (30), so the other player's cars next to it were never created. Now it is sent
    /// at most viewerCars (0: no cap): what it runs, then the others nearest first (parked cars count 30 m further).
    std::size_t viewerCars = 32;
    /// A server car without its paint yet goes to other players' games only once its owner reported the paint, or
    /// lookWaitMs after the owner's first sample (so every copy is created in the paint everyone sees).
    std::int64_t lookWaitMs = 3000;
    /// Area models: the outfits a person model has in the creator catalogue (0: not a catalogue person, refused).
    std::function<std::uint32_t(std::uint64_t)> pedOutfits;
    /// The empty-world guard (0.2.43 fix): a player's game is told to drop its own pedestrians (world.state 0) only
    /// while the server's are really there: at least handoverPeds drawn pedestrians (an owner's sample arrived) within
    /// handoverRadius of it for handoverMs; back to the game's own when fewer than half of that stay for restoreMs.
    std::size_t handoverPeds = 6;
    float handoverRadius = 120.f;
    std::int64_t handoverMs = 2000, restoreMs = 8000;
    std::uint64_t seed = 0;  ///< 0: from the clock
    std::int64_t stillMs = 15000;  ///< a player who has not moved or turned this long may be shown all round by the idle camera (0: off)
    std::vector<world::SiteConfig> sites;  ///< [[population.sites]]
    world::WinterConfig winter;            ///< [population.winter]: warm looks while the server's weather is snow
    world::PoliceConfig police;            ///< [population.police] (vehicles: keys of policeVehicleNames)
    std::vector<std::string> policeVehicleNames;  ///< vehicle catalogue names, resolved by the caller
    world::NpcCombatConfig combat;         ///< [population.combat] (shared world v1)
    world::CrewConfig crew;                ///< [population.police] crew_dispatch / native_dispatch_off
    bool robberyClerks = false;            ///< [population] robbery_clerks
    bool handover = false;                 ///< [population] in_place_handover: tag 254, copies turned into owners in place
    std::int64_t clerkMaxMs = 900000;      ///< an adopted clerk goes after this long at the latest
    float clerkLeaveM = 200.f;             ///< ...or when its robber is this far from it
    /// 0.2.43 one persistent world population (2026-12-18):
    /// the server's people and cars are world state. Distance never removes one. The
    /// nearest player's game runs each within its view; beyond that the server walks it along its pavement and drives it
    /// along its lanes while a player is within activeRadius (server/world_motion.hpp; it never steps into a game's view
    /// by itself), and keeps it as a record (model, look, dress, place, heading) where it stopped farther out; a game that
    /// comes near runs it on from there (in-place hand-over). The world around each player is filled out to fillPedsM /
    /// fillCarsM at the street's density. Only the world budget (maxKeptPeds, maxKeptCars) retires one: a record no game
    /// runs, farthest from every player first. Off: the old despawn and recycling rules.
    bool persistent = false;
    std::size_t maxKeptPeds = 6000, maxKeptCars = 3000;  ///< every instance together (64 players spread out)
    /// 0.2.43.1 live: people within a player's enter radius beyond this many, that no game has in view, are retired
    /// (unseen surplus around busy places). 0: never.
    std::size_t crowdKeep = 36;
    /// 0.2.48: that also counts people seen earlier, and a person shown nearby keeps its place in the view. Off: as 0.2.47.
    bool steadyCrowd = true;
    std::size_t crowdSpare = 4;  ///< people round a player over crowdKeep before those seen earlier go too
    float fillPedsM = 0.f, fillCarsM = 0.f;
    /// NPC people stay in a viewer's view out to this (enter 20 m nearer); a game runs them within it. 0: 150.
    float pedViewM = 0.f;
    /// NPC cars stay in a viewer's view out to this (enter 30 m nearer). 0: 250.
    float carViewM = 0.f;
    /// Persistent world: people and cars no game runs carry on (walk their pavement, drive their lanes) while some player
    /// is within activeRadius of them (server/world_motion.hpp); beyond it they wait where they are.
    float activeRadius = 1000.f;
};

class PopulationWorld final : public NpcApi {
  public:
    /// One player this tick.
    struct Player {
        Id session{};
        world::Vec3 at{};
        float heading{};
        std::string instance;
        bool capable{};  ///< negotiated populationCapability (else never owns, never sees)
        bool active{};   ///< in the world with a live character
        /// World-sync audit: in the world at all (a character placed; dead included). A dead player keeps its view of the
        /// street (the death camera: nothing vanishes and comes back on respawn); only `active` ones run entities.
        bool inWorld{true};
        float rttMs{};
        int wanted{};    ///< the server's effective wanted level (police)
        Id entity{};     ///< the player's own ped entity (the police chase target)
        bool traffic{};  ///< negotiated trafficCapability too (owns and sees NPC and parked cars)
        bool peds{true}; ///< granted populationCapability (owns and sees pedestrians)
        bool drivers{};  ///< granted npcDriverCapability (owns and sees scripts' driven cars)
        // Shared world v1 bits this session was granted (protocol/codec.hpp).
        bool combat{};   ///< npcCombatCapability
        bool handover{}; ///< npcHandoverCapability: tag 254 on its own records
        bool clerks{};   ///< robberyClerkCapability: sees adopted clerks (kind 9)
        bool crew{};     ///< crewDispatchCapability: police.crew / police.dispatch notices
        float speed{};   ///< m/s (police arrests are on foot and still)
        bool onFoot{true};
        /// 0.2.43 teleport prewarm: negotiated prewarmCapability (its game holds the screen dark while it arrives).
        bool prewarm{};
        /// The seat its game reports in a shared car (tag 17) and when it came; empty while it sits in a SixM car.
        EnteringState seat;
        Id seatMs{};
        Id heardMs{};  ///< when its game was last heard at all: a client that got out just stops naming a seat
        // Set only for a recent server-accepted driver sample, never inferred from avatar speed.
        std::optional<world::Sample> drive;
    };
    struct Out {
        Id session{};
        Message record;
    };

    PopulationWorld(const PopulationSettings &s, std::function<Id()> allocate)
        : settings_(s), registry_(registryConfig(s)), director_(directorConfig(s), s.seed ? s.seed : std::uint64_t(millis()) | 1),
          traffic_(s.enabled ? trafficConfig(s) : world::TrafficConfig{}, s.seed ? s.seed : std::uint64_t(millis()) | 1),
          sites_(s.sites, (s.seed ? s.seed : std::uint64_t(millis())) * 31 + 7),
          police_(s.police, (s.seed ? s.seed : std::uint64_t(millis())) * 17 + 3), combat_(s.combat), crew_(s.crew),
          season_(s.winter), allocate_(std::move(allocate)) {
        director_.wear(&season_), traffic_.wear(&season_), sites_.wear(&season_), police_.wear(&season_);
        motion_.setActiveRadius(s.activeRadius);
        // A car the server drives comes in until a game takes it (carGrantM). Kept out of the whole view it stood at the
        // edge, and the street around a player only had the cars made there.
        motion_.setKeepOut(pedLeave(s) + 5.f, s.persistent && s.carGrantM > 0.f ? s.carGrantM - 20.f : carLeave(s) + 5.f);
    }
    PopulationWorld(const PopulationWorld &) = delete;  // the directors point at season_
    PopulationWorld &operator=(const PopulationWorld &) = delete;
    /// The server's weather is a snow weather (or not). True when people dress differently from now on.
    bool snow(bool on) { return season_.snow(on); }
    const world::Season &season() const { return season_; }
    std::size_t toRestyle() const { return director_.toRestyle() + traffic_.toRestyle(); }
    /// Shared world v1 switches (the server grants a bit only while its switch is on).
    bool npcCombat() const { return street() && settings_.combat.enabled; }
    bool robberyClerks() const { return pedestrians() && settings_.robberyClerks; }
    bool handover() const { return enabled() && settings_.handover; }
    bool crewDispatch() const { return street() && crew_.enabled(); }
    const world::NpcCombat &combat() const { return combat_; }

    bool pedestrians() const { return settings_.enabled && settings_.pedestrians && !settings_.director.models.empty(); }
    bool cars() const { return settings_.enabled && traffic_.enabled(); }
    bool street() const { return pedestrians() || cars(); }
    bool drivers() const { return settings_.maxDrivers != 0; }  ///< people may drive for scripts
    bool enabled() const { return street() || drivers(); }
    const world::TrafficDirector &traffic() const { return traffic_; }
    const world::Registry &registry() const { return registry_; }
    const world::PoliceDirector &police() const { return police_; }
    /// 0.2.43 fix: the wanted players the server's police caught since the last call (the caller clears their stars).
    std::vector<Id> takeArrests() { return std::exchange(arrests_, {}); }
    const world::SiteDirector &sites() const { return sites_; }
    /// Instances where the server runs the pedestrians (every one but players' homes and arenas).
    static bool populated(const std::string &instance) { return instance.rfind("home:", 0) != 0 && instance.rfind("arena:", 0) != 0; }
    /// The open world is "" on the wire side and "world" in gameplay.toml (sites) and in the registry: one name here.
    /// (0.2.43 fix: footprints and road spots were learned under "" while the director looked under "world", so a real
    /// game never got a pedestrian or a car; the headless tests used configured spots, which have no instance.)
    static std::string instanceName(const std::string &instance) { return instance.empty() ? std::string("world") : instance; }

    /// A player's accepted position (about once a second, outside homes).
    void footprint(const std::string &instance, world::Vec3 at, std::int64_t nowMs) {
        if (pedestrians() && populated(instance)) director_.footprint(instanceName(instance), at, nowMs);
    }
    /// 0.2.43 teleport prewarm (2026-12-18):
    /// `session`'s player is about to be, or just was, put at `at` (a teleport, a respawn, a door, the
    /// join). For arrivalMs the server plans and runs its population as if it stood there: its area fills at once
    /// (arrivalSpawnsPerStep, near spots included), what it ran far away goes to the players still there (or, with nobody
    /// near, goes behind its dark screen), and its game is sent the destination's people and cars. `curtain`: its game
    /// holds the screen dark now (prewarmCapability), so its own view does not count for the spawn rules for
    /// arrivalDarkMs: the screen clears after 1.2 s when the street is there (adapters/larp/teleport_curtain.hpp), and
    /// until 0.2.48 people and cars went on appearing around the player for 5 s more. The height is taken from the
    /// nearest known spot (standsAt). The same arrival again (within arrivalKeepM) only keeps the window. Returns whether
    /// a new arrival began.
    bool arrive(Id session, const std::string &instanceIn, world::Vec3 at, float heading, bool curtain, std::int64_t nowMs) {
        if (!enabled() || !populated(instanceIn) || !std::isfinite(at.x) || !std::isfinite(at.y) || !std::isfinite(at.z)) return false;
        const auto instance = instanceName(instanceIn);
        if (auto it = arrivals_.find(session); it != arrivals_.end() && it->second.instance == instance && nowMs <= it->second.untilMs &&
                                               horizontal(it->second.at, at) <= arrivalKeepM) {
            auto &a = it->second;
            if (curtain) {
                a.darkUntilMs = std::max(a.darkUntilMs, nowMs + (a.curtain ? arrivalMoreDarkMs : arrivalDarkMs));
                if (!a.curtain) a.curtain = true, a.darkSinceMs = nowMs, landings_[session] = {instance, a.at};
            }
            return false;
        }
        const world::Vec3 ground{at.x, at.y, standsAt(instance, at)};
        Arrival a{instance, ground, std::isfinite(heading) ? heading : 0.f, nowMs, nowMs + arrivalMs, curtain, false, false};
        a.markerZ = at.z;
        a.darkSinceMs = nowMs, a.darkUntilMs = curtain ? nowMs + arrivalDarkMs : 0;
        arrivals_[session] = a;
        landings_.erase(session);
        if (curtain) landings_[session] = {instance, ground};
        ++arrivals;
        return true;
    }
    /// The height a player put at `at` will stand at. A menu teleport holds the player over the place while the ground
    /// loads, at heights of its own above the sea (40 m first, then 140, 8, 280, 450 and more), so 28 m over a street is as
    /// likely as 400: the nearest known spot's height then. A street, a bridge or a deck known at that height is kept, and
    /// so is a roof up to arrivalRoofM over the street.
    float standsAt(const std::string &instance, world::Vec3 at) const {
        float best = arrivalGroundM, ground = at.z;
        bool level = false;
        const auto look = [&](world::Vec3 q) {
            const float d = horizontal(q, at);
            if (d < best) best = d, ground = q.z;
            level |= d <= arrivalLevelM && std::abs(q.z - at.z) <= 3.f;
        };
        director_.forEachSpot(instance, look);
        traffic_.forEachSpot(instance, look);
        const float over = at.z - ground;
        return level || (over <= arrivalRoofM && over >= -arrivalSnapM) ? at.z : ground;
    }
    std::optional<world::Sample> streetDrive(Id session, const std::string &instance, world::Vec3 from,
                                             const EnteringState &seat, Id seatMs, Id now) const {
        const auto *e = drivenCar(session, instance, from, seat, seatMs, now);
        if (!e || std::int64_t(now) - e->sampledMs > 250) return {};
        return e->sample;
    }
    // Prewarm can precede an accepted player relocation by several ticks. Keep
    // the current driver's ticket through both migration and arrival handoff.
    // Never move a vehicle on a prewarm, a passenger report or a claim alone.
    bool prepareDriver(Id session, const std::string &instance, world::Vec3 from,
                       const EnteringState &seat, Id seatMs, Id now) {
        auto a = arrivals_.find(session);
        const auto *e = drivenCar(session, instance, from, seat, seatMs, now);
        if (!e || a == arrivals_.end() || a->second.instance != e->instance || a->second.handedOff) return false;
        registry_.claim(session, e->id, now);
        a->second.driven = e->id;
        return true;
    }
    bool relocateDriver(Id session, const std::string &instance, world::Vec3 from,
                        const EnteringState &seat, Id seatMs, Id now, world::Vec3 to, float heading) {
        const auto *e = drivenCar(session, instance, from, seat, seatMs, now);
        if (!e || !registry_.relocateDriven(session, e->id, {to, heading, {}}, now)) return false;
        sampledAt_[e->id] = now;
        return true;
    }
    /// Whether `session` is arriving now (tests, the stats line).
    bool arriving(Id session) const { return arrivals_.count(session) != 0; }
    /// Its arrival (the log line): where its area is planned, and since when (0: none).
    std::pair<world::Vec3, std::int64_t> arrival(Id session) const {
        const auto a = arrivals_.find(session);
        return a == arrivals_.end() ? std::pair<world::Vec3, std::int64_t>{} : std::pair{a->second.at, a->second.sinceMs};
    }
    static constexpr std::int64_t arrivalMs = 6000;
    static constexpr float arrivalJumpM = 100.f;  ///< a marker that moved this far (horizontally) in a tick: an arrival
    static constexpr float arrivalKeepM = 80.f;   ///< the same arrival while within this of it
    static constexpr float arrivalGroundM = 150.f; ///< the height of the nearest known spot within this...
    static constexpr float arrivalSnapM = 30.f;    ///< ...when the given height is further than this below it
    static constexpr float arrivalRoofM = 24.f;    ///< ...or this far above it
    static constexpr float arrivalLevelM = 40.f;   ///< a spot this near at the given height itself: that height is right
    /// The screen is surely dark this long after its game said so (it holds 1.2 s at least, and a new person takes the
    /// way there); this much longer when it says so again or lands; and up to arrivalSparseMs while the area has fewer
    /// than arrivalSparse people and cars (the game waits 3.5 s for those).
    static constexpr std::int64_t arrivalDarkMs = 1000, arrivalMoreDarkMs = 500, arrivalSparseMs = 2500;
    static constexpr std::size_t arrivalSparse = 6;
    std::uint64_t arrivals{}, arrivalHandOffs{}, arrivalReleases{};
    /// 0.2.43 no dead zone: a record that takes an NPC person or car off a game's screen within nearReleaseM of its player
    /// (destroy or leaveScope; never meant to happen outside an arrival). Drained by the caller (log lines); counted.
    struct NearRelease {
        Id session{}, entity{};
        const char *reason{};
        float distance{};
        bool car{};
        // 0.2.43.2 detail (why a near one left): the game's budget this tick, how many it ranked for it, other players
        // within crowdRange, and the player's speed.
        std::uint16_t budget{}, ranked{}, playersNear{};
        float speed{};
    };
    std::vector<NearRelease> nearReleases;
    std::uint64_t nearReleaseCount{};
    static constexpr float nearReleaseM = 80.f;

    /// A player's accepted position with its session (about once a second, outside homes): pedestrian footprints and,
    /// with cars on, road and kerb spots (a player moving at driving speed leaves no pedestrian footprint then).
    void observe(Id session, const std::string &instanceIn, world::Vec3 at, std::int64_t nowMs) {
        if (!enabled() || !populated(instanceIn)) return;
        const auto instance = instanceName(instanceIn);
        float speed = 0;
        if (cars()) speed = traffic_.observe(session, instance, at, nowMs);
        // 0.2.43 world-sync fix (two-client test: people dropping from the sky): a footprint only where the player
        // stood on something (its height steady since the last observation), never mid-jump, falling or flying.
        auto &z = lastZ_[session];
        const bool steady = z.ms && nowMs - z.ms <= 3000 && std::abs(at.z - z.z) <= 1.f;
        z = {at.z, nowMs};
        if (landings_.count(session)) return;  // held in the air over a teleport's destination is steady too
        if (pedestrians() && steady && (!cars() || speed < 4.f)) director_.footprint(instance, at, nowMs);
    }

    /// A spotReport from `session` whose player stands at `from` in `instance` (its accepted position): places its game
    /// showed for people (pavement), cars (lanes, with their direction) and parked cars (kerbs). Only spots within
    /// spotRange of the player count (a game sees what is around it, nothing more). Returns how many were learned.
    std::size_t spots(const std::string &instanceIn, world::Vec3 from, const std::vector<SpotReport> &list, std::int64_t nowMs) {
        if (!enabled() || !populated(instanceIn)) return 0;
        const auto instance = instanceName(instanceIn);
        std::size_t learned = 0;
        for (const auto &r : list) {
            const world::Vec3 at{r.x, r.y, r.z};
            if (std::hypot(at.x - from.x, at.y - from.y) > spotRange || std::abs(at.z - from.z) > spotHeight) {
                ++spotsRefused;
                continue;
            }
            if (r.kind == spotSidewalk && pedestrians()) director_.footprint(instance, at, nowMs);
            else if (r.kind == spotRoad && cars()) traffic_.learnRoad(instance, {at, std::remainder(r.heading, 360.f)}, nowMs);
            else if (r.kind == spotKerb && cars()) traffic_.learnKerb(instance, {at, std::remainder(r.heading, 360.f)}, nowMs);
            else continue;
            ++learned;
        }
        spotsAccepted += learned;
        return learned;
    }
    /// `session`'s game sent a street report (its script runs), whatever was in it.
    void streetHeard(Id session, std::int64_t nowMs) { streetHeard_[session] = nowMs; }
    static constexpr float spotRange = 250.f, spotHeight = 80.f;
    std::uint64_t spotsAccepted{}, spotsRefused{};
    /// Spots known now (every instance): pedestrian footprints, road spots, parked spots.
    std::size_t pedSpots() const { return director_.footprintsTotal(); }
    std::size_t roadSpots() const { return traffic_.roadSpotsTotal(); }
    std::size_t kerbSpots() const { return traffic_.parkedSpotsTotal(); }

    /// Whether `session`'s game should show only the server's pedestrians now (world.state pedestrians 0): the
    /// empty-world guard of tick(). False for a session the server has nothing for.
    bool suppressPeds(Id session) const {
        auto it = handover_.find(session);
        return it != handover_.end() && it->second.on;
    }
    /// Drawn server pedestrians within handoverRadius of `session`'s player at the last tick.
    std::size_t pedsAround(Id session) const {
        auto it = handover_.find(session);
        return it == handover_.end() ? 0 : it->second.near;
    }

    /// The wire entity id of a registry entity (0: none).
    Id wireId(world::EntityId id) const {
        auto it = wire_.find(id);
        return it == wire_.end() ? 0 : it->second;
    }

    /// One server tick. `step`: run the director and ownership (2 Hz); interest and poses run every tick.
    /// `dueMs`: the time this tick was due (Server::step's tickMs, the same clock as nowMs); 0: worked out from the
    /// passes' own times (world::TickSchedule).
    std::vector<Out> tick(const std::vector<Player> &playersIn, std::int64_t nowMs, bool step, std::int64_t dueMs = 0) {
        std::vector<Out> out;
        if (!enabled()) return out;
        const std::int64_t scheduled = relaySchedule_.at(nowMs);
        // The time this tick was due: what its poses are for. A due time after now or over a second back is not one.
        const std::int64_t relayMs = dueMs > 0 && dueMs <= nowMs && nowMs - dueMs <= 1000 ? dueMs : scheduled;
        // The open world is "" on the wire side and "world" in gameplay.toml (sites): one name here.
        std::vector<Player> players = playersIn;
        for (auto &p : players)
            if (p.instance.empty()) p.instance = "world";
        // Interaction range is measured from the real player, never the six-second prewarm anchor.
        positions_.clear();
        for (const auto &p : players)
            if (p.capable && (p.traffic || p.drivers) && p.active) positions_[p.session] = {p.at, p.instance};
        arrivalsStep(players, nowMs);
        std::vector<world::Candidate> candidates;
        for (const auto &p : players)
            if (p.capable && p.active && populated(p.instance)) {
                candidates.push_back({p.session, p.at, p.instance, p.rttMs, true, p.traffic, p.heading, p.peds, p.drivers, p.speed});
                if (const auto a = arrivals_.find(p.session); a != arrivals_.end())
                    candidates.back().arriving = true, candidates.back().curtain = darkNow(a->second, nowMs);
                // Just put there and not a step taken: the player is looking at the place, in every direction.
                candidates.back().looksAround = still(p, nowMs) || (settings_.stillMs && landings_.count(p.session));
            }
        // Shared world v1: who is who (the owner names a killer by its player entity) and what each was granted.
        sessionOfEntity_.clear();
        players_.clear();
        for (const auto &p : players) {
            if (p.entity) sessionOfEntity_[p.entity] = p.session;
            players_[p.session] = p;
        }
        std::erase_if(still_, [&](const auto &s) { return !players_.count(s.first); });
        // Viewers that left: forget them (the registry hands their entities on in update()).
        for (auto it = viewers_.begin(); it != viewers_.end();) {
            bool present = false;
            for (const auto &p : players) present |= p.session == it->first && p.capable;
            if (present) ++it;
            else {
                scheduler_.forget(it->first);
                traffic_.forgetSession(it->first);
                combat_.forgetSession(it->first);
                handover_.erase(it->first);
                streetHeard_.erase(it->first);
                lastZ_.erase(it->first);
                it = viewers_.erase(it);
            }
        }
        candidates_ = candidates;
        nowMs_ = nowMs;
        // What resources did since the last tick (npcs.spawn / remove).
        takenCarsStep();
        if (step) strayStep();
        for (const auto id : pendingDestroyed_) destroyed(id, out, "resource");
        pendingDestroyed_.clear();
        for (const auto &c : pendingOwners_) ownerChange(c, out);
        pendingOwners_.clear();
        std::vector<world::Candidate> watchers;
        if (step || settings_.persistent) {
            // World-sync audit: a dead player still sees its street (the death camera): it keeps what its game runs while
            // that game reports (the lease decides), and its people and cars are not recycled; inactive, it is never given
            // a new one nor spawned for.
            watchers = candidates;
            for (const auto &p : players)
                if (p.capable && p.inWorld && !p.active && populated(p.instance))
                    watchers.push_back({p.session, p.at, p.instance, p.rttMs, false, p.traffic, p.heading, p.peds, p.drivers, 0.f}), watchers.back().looksAround = still(p, nowMs);
        }
        if (!step && settings_.persistent) moveUnrun(watchers, nowMs);
        if (step) {
            if (settings_.persistent) {
                registry_.beginAdmissionSnapshot();
                for (const auto &[session, viewer] : viewers_)
                    for (const auto &[id, gen] : viewer.generations) registry_.admit(id, session);
            }
            std::vector<world::OwnerChange> changes = registry_.update(watchers, nowMs);
            handOffArrivals(watchers, nowMs, changes, out);
            if (settings_.persistent) moveUnrun(watchers, nowMs);  // after the wakes above: never one a game just got
            auto s = director_.step(registry_, watchers, nowMs);
            director_.restyle(registry_, watchers, nowMs, [&](world::EntityId id) { return calm(id, nowMs); }, s);
            if (cars()) {
                traffic_.restyle([&](world::EntityId id) {
                    const auto *e = registry_.find(id);
                    return e && !e->owner && std::none_of(viewers_.begin(), viewers_.end(), [&](const auto &v) { return v.second.generations.count(id) != 0; });
                });
                auto t = traffic_.step(registry_, watchers, nowMs);
                s.spawned.insert(s.spawned.end(), t.spawned.begin(), t.spawned.end());
                s.destroyed.insert(s.destroyed.end(), t.destroyed.begin(), t.destroyed.end());
                s.owners.insert(s.owners.end(), t.owners.begin(), t.owners.end());
                carsSpawned += t.spawned.size();
            }
            for (const auto id : motion_.takeStranded()) {
                strandedCars += motion_.moveOn(registry_, id, watchers, world::TrafficDirector::keepClearM, nowMs);
            }
            for (const auto id : s.spawned) adopt(id);
            for (const auto id : s.destroyed) destroyed(id, out, "population");
            changes.insert(changes.end(), s.owners.begin(), s.owners.end());
            spawnedTotal += s.spawned.size();
            if (drivers()) driversStep(nowMs);
            // Sites.
            auto ss = sites_.step(registry_, candidates, nowMs);
            for (const auto &sp : ss.spawned) {
                adopt(sp.id);
                behave_[sp.id] = {sp.behaviour, npcb::normal, sp.arg, 0, 0, 1};
            }
            for (const auto id : ss.destroyed) destroyed(id, out, "site");
            changes.insert(changes.end(), ss.owners.begin(), ss.owners.end());
            spawnedTotal += ss.spawned.size();
            for (const auto &[name, on] : ss.activity) siteEvents.push_back({name, on});
            // Police.
            std::vector<world::WantedPlayer> wanted;
            for (const auto &p : players)
                wanted.push_back({p.session, p.at, p.heading, p.instance, p.wanted, p.capable && p.peds && p.active && populated(p.instance),
                                  p.entity, p.traffic, p.speed, p.onFoot});
            auto ps = police_.step(registry_, wanted, nowMs);
            arrests_.insert(arrests_.end(), ps.arrested.begin(), ps.arrested.end());
            for (const auto &sp : ps.spawned) {
                adopt(sp.id);
                if (sp.kind == world::Kind::policeVehicle) policeCars_[sp.id] = {sp.driverModel, sp.driverOutfit, {}};
                behave_[sp.id] = {std::uint8_t(sp.kind == world::Kind::policePed ? npcb::chase : npcb::none), npcb::normal, 0,
                                  sp.link ? wireId(sp.link) : 0, sp.target, 1};
            }
            for (const auto id : ps.destroyed) destroyed(id, out, "police");
            changes.insert(changes.end(), ps.owners.begin(), ps.owners.end());
            spawnedTotal += ps.spawned.size();
            // 0.2.43 r3 review (wanted players saw almost no server police): police and pedestrians share a game's NPC
            // slots. A player whose police took it past what its game runs (maxOwnedPeds) hands its farthest pedestrians
            // to another player, or they go; its police stay.
            for (const auto &p : players) {
                if (!p.capable || !p.active) continue;
                for (const auto id : registry_.shedPeds(p.session, p.at, candidates, nowMs, &changes,
                                                        [&](const world::Entity &e) { return director_.spawned(e.id); })) {
                    ++pedsShed;
                    if (settings_.persistent) {  // world state: let go where it is (the farthest of its people), not removed
                        registry_.handOff(id, p.session, {}, nowMs, &changes, roomStallMs);
                        continue;
                    }
                    registry_.destroy(id);
                    director_.forget(id);
                    destroyed(id, out, "shed");
                }
            }
            for (const auto &c : changes) ownerChange(c, out);
            // Shared world v1: bodies whose time is up go for everyone at once; adopted clerks whose robber left.
            for (const auto id : combat_.expire(registry_, nowMs)) {
                ++bodiesRemoved;
                destroyed(id, out, "body");
            }
            retireClerks(nowMs, out);
            if (crewDispatch()) crewNotices(players, nowMs, out);
        }
        ordersOut(out);
        if (npcCombat() && handover())
            for (const auto &p : players) anticipateContact(p, nowMs, out);
        handoverStep(players, nowMs);
        for (const auto &p : players) {
            if (!p.capable) continue;
            auto &v = viewers_[p.session];
            if (!p.inWorld || !populated(p.instance)) {  // left the world or went home: nothing in scope (dead: its street stays)
                for (const auto &[id, gen] : v.generations) out.push_back({p.session, record(Kind::leaveScope, p.session, id, gen)});
                v.generations.clear();
                v.scope.visible.clear();
                continue;
            }
            const std::uint32_t kinds = (p.traffic || p.drivers ? ~0u : ~vehicleKinds) &
                                        (p.peds ? ~0u : ~(1u << std::size_t(world::Kind::npcPed) | 1u << std::size_t(world::Kind::policePed)));
            // Ranking first and rejecting later left holes in a full street. In particular a
            // newly assigned car can spend multiple ticks waiting for its owner's first pose.
            const auto canEnter = [&](const world::Entity &e) {
                if (!p.clerks && adopted_.count(e.id)) return false;
                if (e.scripted ? !p.drivers : !p.traffic && world::isVehicle(e.kind)) return false;
                return e.poseReadyFor(p.session) &&
                       (e.owner == p.session || settings_.persistent || !waitingForLook(e, nowMs));
            };
            auto delta = interest_.update(registry_, p.at, p.instance, v.scope, 0, kinds, canEnter);
            std::set<world::EntityId> overBudget;  // no dead zone: why a near one left (logged)
            // 0.2.43 world-sync fix (64 players): ViceHook keeps 64 people in one game (other players, NPC people and car
            // drivers together). Beyond crowdFree other players near this one, each takes an NPC person's place (down to
            // crowdMinPeds), then a car's (down to crowdMinCars): players always come first.
            std::size_t crowd = 0;
            for (const auto &o : players)
                if (o.session != p.session && o.active && o.instance == p.instance && world::distance(o.at, p.at) <= crowdRange) ++crowd;
            const std::size_t playersNear = crowd;
            crowd = crowd > crowdFree ? crowd - crowdFree : 0;
            std::size_t rankedPeds = 0, rankedCars = 0;
            const std::size_t pedCut = settings_.viewerPeds > crowdMinPeds ? std::min(crowd, settings_.viewerPeds - crowdMinPeds) : 0;
            const std::size_t carCut = settings_.viewerCars > crowdMinCars ? std::min(crowd - pedCut, settings_.viewerCars - crowdMinCars) : 0;
            const std::size_t viewerPeds = settings_.viewerPeds - pedCut, viewerCars = settings_.viewerCars - carCut;
            // 0.2.43 r3 review: no more people than the game shows, police before copied pedestrians (pedsOverBudget).
            if (viewerPeds) {
                // People it runs beyond its view radius stay in its game too: they take slots of the budget.
                std::size_t ownedAway = 0;
                if (const auto *own = settings_.persistent ? nullptr : registry_.ownedSet(p.session))
                    for (const auto id : *own)
                        if (const auto *e = registry_.find(id);
                            e && (e->kind == world::Kind::npcPed || e->kind == world::Kind::policePed) && !v.scope.visible.count(id))
                            ++ownedAway;
                const std::size_t budget = viewerPeds > ownedAway ? viewerPeds - ownedAway : 0;
                const auto shownHere = [&](world::EntityId id) { return v.generations.count(id) != 0; };
                for (const auto &[id, gen] : v.scope.visible)
                    if (const auto *e = registry_.find(id); e && (e->kind == world::Kind::npcPed || e->kind == world::Kind::policePed)) ++rankedPeds;
                for (const auto id : settings_.persistent ? nearestFirst(p.session, p.at, v.scope.visible, shownHere, viewerPeds, false, candidates, nowMs, out)
                                                          : world::pedsOverBudget(registry_, p.session, p.at, v.scope.visible, shownHere, budget)) {
                    v.scope.visible.erase(id);
                    std::erase(delta.entered, id);
                    if (v.generations.count(id) && std::find(delta.left.begin(), delta.left.end(), id) == delta.left.end()) {
                        delta.left.push_back(id);
                        overBudget.insert(id);
                        ++pedsBumped;  // it was shown: out for a nearer or a police officer
                    }
                }
            }
            if (viewerCars && (p.traffic || p.drivers)) {
                std::size_t ownedAway = 0;
                if (const auto *own = settings_.persistent ? nullptr : registry_.ownedSet(p.session))
                    for (const auto id : *own)
                        if (const auto *e = registry_.find(id); e && world::isVehicle(e->kind) && !v.scope.visible.count(id)) ++ownedAway;
                const std::size_t budget = viewerCars > ownedAway ? viewerCars - ownedAway : 0;
                const auto shownHere = [&](world::EntityId id) { return v.generations.count(id) != 0; };
                for (const auto &[id, gen] : v.scope.visible)
                    if (const auto *e = registry_.find(id); e && world::isVehicle(e->kind)) ++rankedCars;
                for (const auto id : settings_.persistent ? nearestFirst(p.session, p.at, v.scope.visible, shownHere, viewerCars, true, candidates, nowMs, out)
                                                          : carsOverBudget(p.session, p.at, v.scope.visible, shownHere, budget)) {
                    v.scope.visible.erase(id);
                    std::erase(delta.entered, id);
                    if (v.generations.count(id) && std::find(delta.left.begin(), delta.left.end(), id) == delta.left.end()) {
                        delta.left.push_back(id);
                        overBudget.insert(id);
                        ++carsBumped;
                    }
                }
            }
            for (const auto id : delta.left) {
                const auto *e = registry_.find(id);
                if (e && e->owner == p.session) {  // an owner always keeps what it runs
                    v.scope.visible[id] = e->generation;
                    continue;
                }
                if (auto g = v.generations.find(id); g != v.generations.end()) {
                    out.push_back({p.session, record(Kind::leaveScope, p.session, id, g->second)});
                    registry_.withdraw(id, p.session);
                    v.generations.erase(g);
                    if (e && !arrivals_.count(p.session)) {  // an arrival's old street leaves behind its dark screen
                        const float d = world::distance(p.at, e->sample.position);
                        if (d <= nearReleaseM) {
                            const bool car = world::isVehicle(e->kind);
                            noteNear(p.session, id, overBudget.count(id) ? "over budget" : "interest", d, car);
                            if (!nearReleases.empty() && nearReleases.back().entity == wireId(id)) {
                                auto &n = nearReleases.back();
                                n.budget = std::uint16_t(car ? viewerCars : viewerPeds), n.ranked = std::uint16_t(car ? rankedCars : rankedPeds);
                                n.playersNear = std::uint16_t(playersNear), n.speed = p.speed;
                            }
                        }
                    }
                }
            }
            for (const auto id : delta.entered) {
                const auto *e = registry_.find(id);
                if (!e) continue;
                // Budget handling above can transfer ownership. Recheck the final state.
                if (!canEnter(*e)) {
                    v.scope.visible.erase(id);
                    continue;
                }
                enter(p.session, v, *e, out);
            }
            // What this session runs is always in its scope (an owner far from it still has it until migration).
            if (const auto *own = registry_.ownedSet(p.session))
                for (const auto id : *own)
                    if (const auto *e = registry_.find(id); e && !v.generations.count(id)) {
                        v.scope.visible[id] = e->generation;
                        enter(p.session, v, *e, out);
                    }
            for (const auto id : scheduler_.pick(p.session, registry_, p.at, v.scope)) {
                const auto *e = registry_.find(id);
                auto g = v.generations.find(id);
                if (!e || e->owner == p.session || g == v.generations.end()) continue;  // the owner draws its own
                if (const auto by = sampledBy_.find(id); by != sampledBy_.end() && !world::relayToViewer(*e, p.session, by->second)) continue;
                Message m = record(Kind::pose, p.session, id, g->second);
                place(m, *e, relayMs);  // where its owner's sample puts it at this tick (world_motion.hpp relayedSample)
                attachBehaviour(v, id, m);
                out.push_back({p.session, m});
            }
            // A changed state (npcs.set_state) reaches every viewer, the owner too, on a pose of its own.
            for (const auto &[id, gen] : v.generations) {
                auto b = behave_.find(id);
                if (b == behave_.end() || v.behaviourSent[id] == b->second.version) continue;
                const auto *e = registry_.find(id);
                if (!e) continue;
                Message m = record(Kind::pose, p.session, id, gen);
                place(m, *e, relayMs);
                attachBehaviour(v, id, m);
                out.push_back({p.session, m});
            }
        }
        // 0.2.43 live (SixM Online 16:38-17:15, 4 players: npc_near_release reason "interest" 451 times at 30-80 m): the
        // persistent world kept every person it ever made, so around the spawn the people grew past what a game is sent
        // (interest topK, viewer_peds) and the nearest-N edge moved with every step. A pedestrian that no game has in its
        // scope while a player is within its view radius is surplus nobody sees: it goes (unseen, so no pop for anyone).
        if (settings_.persistent && settings_.crowdKeep && nowMs - surplusCheckedMs_ >= 1000) {  // once a second (every entity x every player)
            surplusCheckedMs_ = nowMs;
            // Only a real crowd: more than crowdKeep people within a player's enter radius. Up to that, the world keeps
            // every person (persistence: the same people when you come back); over it, the unseen surplus farthest from
            // that player goes first, down to crowdKeep.
            // SixM Online 2026-12-26: someone seen once was never surplus, so round a busy square they gathered for hours
            // (about 10,000 in the world). A game gets the nearest 32: in such a crowd they all stood within 20-30 m, so
            // every step made some appear out of nothing in front of the player and took others away. Over crowdMost the ones
            // seen before go too, the longest unseen first; what nobody is shown can go at any distance.
            const std::size_t crowdKeep = std::max(settings_.crowdKeep, director_.config().pedsPerArea);
            const std::size_t crowdMost = crowdKeep + settings_.crowdSpare;
            std::set<world::EntityId> seen;
            for (const auto &[sid, v] : viewers_) {
                for (const auto &[id, gen] : v.scope.visible) seen.insert(id);
                for (const auto &[id, gen] : v.generations) seen.insert(id);
            }
            for (const auto id : seen)
                if (const auto l = lastShown_.find(id); l != lastShown_.end()) l->second = nowMs;
            const float reach = pedLeave(settings_);  // include the retention band outside the fill target
            std::set<world::EntityId> surplus;
            for (const auto &p : players) {
                if (!p.capable || !p.inWorld) continue;
                std::vector<std::pair<float, world::EntityId>> near, unseen;
                std::vector<std::pair<std::int64_t, world::EntityId>> before;  // seen before: how long ago
                registry_.nearby(p.instance, p.at, reach, [&](const world::Entity &e) {
                    const auto id = e.id;
                    if (e.kind != world::Kind::npcPed || !director_.spawned(id) || surplus.count(id)) return;
                    const float d = world::distance(p.at, e.sample.position);
                    if (d > reach) return;
                    near.push_back({d, id});
                    if (seen.count(id) || e.owner || combat_.dead(id) || adopted_.count(id)) return;
                    if (const auto l = lastShown_.find(id); l != lastShown_.end()) {
                        if (settings_.steadyCrowd && nowMs - l->second >= crowdForgetMs) before.push_back({l->second, id});
                        return;
                    }
                    if (nowMs - e.migratedMs < 30000) return;
                    float closest = d;
                    for (const auto &other : players)
                        if (other.instance == e.instance) closest = std::min(closest, world::distance(other.at, e.sample.position));
                    if (closest > std::max(80.f, director_.config().areaRadius)) unseen.push_back({closest, id});
                });
                if (near.size() <= crowdKeep) continue;
                std::sort(unseen.begin(), unseen.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
                std::size_t left = near.size();
                for (std::size_t i = 0; i < unseen.size() && left > crowdKeep; ++i, --left) surplus.insert(unseen[i].second);
                std::sort(before.begin(), before.end());
                for (std::size_t i = 0; i < before.size() && left > crowdMost; ++i, --left) surplus.insert(before[i].second);
            }
            for (const auto id : surplus) {
                ++surplusRetired;
                registry_.destroy(id);
                director_.forget(id);
                destroyed(id, out, "surplus");
            }
        }
        // Destroy diagnostics only concern entities sent to a viewer.
        lastSeen_.clear();
        for (const auto &[session, viewer] : viewers_)
            for (const auto &[id, gen] : viewer.generations)
                if (const auto *e = registry_.find(id)) {
                    auto &s = lastSeen_[id];
                    s.at = e->sample.position;
                    s.car = world::isVehicle(e->kind);
                    s.instance = std::hash<std::string>{}(e->instance);
                }
        playersAt_.clear();
        for (const auto &p : players)
            if (p.capable && p.inWorld && populated(p.instance))
                playersAt_.push_back({p.session, p.at, std::hash<std::string>{}(p.instance), arrivals_.count(p.session) != 0});
        return out;
    }

    /// An ownedSamples record from `session`; returns how many samples were accepted.
    std::size_t samples(Id session, const Message &m, std::int64_t nowMs) {
        std::size_t accepted = 0;
        if (!enabled()) return 0;
        for (const auto &s : m.owned) {
            auto it = reverse_.find(s.entity);
            if (it == reverse_.end()) {
                ++samplesByResult[std::size_t(world::SampleResult::unknown)];
                ++refused;
                continue;
            }
            if (combat_.dead(it->second)) continue;  // a body stays where it fell (pinned); late samples are dropped
            world::Sample sample{{s.x, s.y, s.z}, s.heading, {s.vx, s.vy, s.vz}};
            if (m.ownedAttitude) sample.pitch = s.pitch, sample.roll = s.roll;
            const auto r = registry_.submit(session, it->second, s.grant, sample, nowMs);
            ++samplesByResult[std::size_t(r)];
            if (r == world::SampleResult::accepted) {
                ++accepted;
                sampledAt_[it->second] = nowMs;
                sampledBy_[it->second] = session;
                if (drivers_.sampled(it->second, sample.position)) reordered_.insert(it->second);
                firstSampled_.try_emplace(it->second, nowMs);
                // World-sync audit (64 players, people at 10 Hz): a place learned from one NPC every learnEveryMs at most
                // (each learn scans the instance's spots).
                if (auto &l = learnedAt_[it->second]; nowMs - l >= learnEveryMs)
                    if (const auto *e = registry_.find(it->second)) l = nowMs, learn(*e, nowMs);
            } else {
                ++refused;
            }
        }
        samplesAccepted += accepted;
        return accepted;
    }

    /// A claim record from `session` (trafficCapability): the local player entered or hit a server car. Accepted when
    /// the car is within claimRange of the player's last position (wheelClaimRange when its game reports it at the wheel:
    /// its copy may have driven on from where the server has the car) and nobody claimed it in the last 2 s; the records
    /// (own role 1 to the claimer, role 0 to the old owner) go out at once.
    std::vector<Out> claim(Id session, const Message &m, std::int64_t nowMs) {
        std::vector<Out> out;
        if (!cars() && !drivers()) return out;
        auto it = reverse_.find(m.entity);
        auto at = positions_.find(session);
        const auto *e = it == reverse_.end() ? nullptr : registry_.find(it->second);
        if (!e || !world::isVehicle(e->kind) || at == positions_.end() || !mayRun(session, *e) || at->second.instance != e->instance ||
            world::distance(at->second.at, e->sample.position) > (m.reason == claimEntered && atWheel(session, m.entity, nowMs) ? wheelClaimRange : claimRange)) {
            ++claimsRefused;
            return out;
        }
        const auto change = registry_.claim(session, e->id, nowMs);
        // A losing claim must not evict the driver or alter the winning car.
        if (!change && (e->owner != session || e->claimedBy != session)) {
            ++claimsRefused;
            return out;
        }
        const bool jacked = traffic_.claimed(e->id, m.reason == claimEntered);
        if (jacked) {  // every screen: the driver is pulled out and flees (status carJacked)
            ++carsJacked;
            (void)drivers_.taken(e->id, session);
            carUpdate(*e, 0, out);
        }
        if (!change) {
            if (e->owner == session && m.reason == claimEntered) {  // already its owner: the intent changes (no AI driver)
                const auto v = viewers_.find(session);
                if (v != viewers_.end())
                    if (auto g = v->second.generations.find(e->id); g != v->second.generations.end()) {
                        Message own = record(Kind::own, session, e->id, g->second);
                        own.hasOwnership = true;
                        own.ownership = ownership(*e);
                        attachOrder(*e, own);
                        out.push_back({session, own});
                    }
            }
            ++claimsAccepted;  // a repeat or a renewal: still a claim (the hold renews)
            return out;
        }
        ++claimsAccepted;
        ownerChange(*change, out);
        return out;
    }

    std::array<std::uint64_t, std::size_t(world::OwnerReason::count)> changesByReason{};
    std::array<std::uint64_t, 5> samplesByResult{};
    std::uint64_t spawnedTotal{}, destroyedTotal{}, ownerChanges{}, samplesAccepted{}, refused{};
    /// ownedSamples records over a session's limit (server/sample_window.hpp): dropped and counted, nothing else.
    std::uint64_t sampleRecordsDropped{};
    world::TickSchedule relaySchedule_;  ///< the time each tick was due (late passes relay for that time)
    /// claim / carUpdate records over a session's limit (world::ClaimWindows): dropped and counted, nothing else.
    std::uint64_t claimRecordsDropped{}, paintRecordsDropped{};
    std::uint64_t supersededGrants{};
    /// 0.2.43 r3: pedestrians removed to make room for a player's police, and people taken out of a full view.
    std::uint64_t pedsShed{}, pedsBumped{}, surplusRetired{};
    std::int64_t surplusCheckedMs_{};
    /// Sites that turned active / inactive (the caller logs them and may tell resources), drained by the caller.
    std::vector<std::pair<std::string, bool>> siteEvents;
    std::uint64_t putBackTotal = 0;  ///< site people given a new body after an accident

    // NpcApi (server/npc_api.hpp): called by the npcs.* Lua functions between ticks.
    // Without the server's street ([population] enabled) only scripts' drivers answer.
    std::vector<SiteInfo> npcSites() const override {
        std::vector<SiteInfo> v;
        for (const auto &s : sites_.list()) {
            SiteInfo i{s.name, s.instance, s.center.x, s.center.y, s.center.z, s.radius, s.active, {}};
            for (const auto id : s.npcs) i.npcs.push_back(wireId(id));
            v.push_back(std::move(i));
        }
        return v;
    }
    std::vector<NpcInfo> npcList(const std::string &site) const override {
        std::vector<NpcInfo> v;
        for (const auto &s : sites_.list()) {
            if (!site.empty() && s.name != site) continue;
            for (const auto id : s.npcs) {
                const auto *e = registry_.find(id);
                if (!e) continue;
                NpcInfo n{wireId(id), s.name, e->model, std::uint32_t(e->look), "stand", "normal", e->sample.position.x,
                          e->sample.position.y, e->sample.position.z, e->sample.heading, e->owner};
                if (auto b = behave_.find(id); b != behave_.end()) {
                    n.behaviour = npcb::behaviourText(b->second.behaviour, b->second.arg);
                    n.state = npcb::stateName(b->second.state);
                }
                v.push_back(std::move(n));
            }
        }
        // Adopted robbery clerks (shared world v1): site "robbery:<site hash, 8 lower-case hex digits>", a teller ("stand").
        for (const auto &[id, a] : adopted_) {
            char name[24];
            std::snprintf(name, sizeof name, "robbery:%08x", unsigned(a.site));
            if (!site.empty() && site != name) continue;
            const auto *e = registry_.find(id);
            if (!e) continue;
            NpcInfo n{wireId(id), name, e->model, std::uint32_t(e->look), "stand", "normal", e->sample.position.x,
                      e->sample.position.y, e->sample.position.z, e->sample.heading, e->owner};
            if (auto b = behave_.find(id); b != behave_.end()) n.state = npcb::stateName(b->second.state);
            v.push_back(std::move(n));
        }
        return v;
    }
    Result npcSetState(std::uint64_t entity, const std::string &state) override {
        if (!street()) return {0, "population is off"};
        const auto st = npcb::parseState(state);
        if (!st) return {0, "state is normal, hands_up, cower, flee or dead"};
        auto it = reverse_.find(entity);
        const auto *e = it == reverse_.end() ? nullptr : registry_.find(it->second);
        if (!e || (e->kind != world::Kind::npcPed && e->kind != world::Kind::policePed)) return {0, "no such NPC"};
        const bool pedestrian = mine(e->id);
        auto &b = behave_[it->second];
        if (!b.version) b = {std::uint8_t(pedestrian ? npcb::wander : npcb::none), npcb::normal, 0, 0, 0, 0};
        if (b.state != *st) b.state = *st, ++b.version;
        return {entity, {}};
    }
    Result npcSpawn(const SpawnRequest &q) override {
        if (!street()) return {0, "population is off"};
        const auto parsed = npcb::parseBehaviour(q.behaviour);
        if (!parsed || parsed->behaviour == npcb::chase) return {0, "behaviour is stand, guard, wander, wander:<m> or scenario:<hash>"};
        if (!q.model) return {0, "a model is required"};
        const auto site = sites_.site(q.site);
        if (!site) return {0, "no such site"};
        if (!site->active) return {0, "the site is not active (no player within its radius)"};
        const world::Vec3 at{q.x, q.y, q.z};
        if (world::distance(at, site->center) > site->radius + 50.f) return {0, "outside the site"};
        world::SiteNpc n{q.model, q.outfit, std::uint32_t(std::max(1, q.outfit + 1)), at, q.heading, parsed->behaviour, parsed->arg};
        world::SiteStep ss;
        const auto id = sites_.add(q.site, n, registry_, candidates_, nowMs_, ss);
        if (!id) return {0, "the site is full"};
        for (const auto &sp : ss.spawned) {
            adopt(sp.id);
            behave_[sp.id] = {sp.behaviour, npcb::normal, sp.arg, 0, 0, 1};
        }
        pendingOwners_.insert(pendingOwners_.end(), ss.owners.begin(), ss.owners.end());
        ++spawnedTotal;
        return {wireId(id), {}};
    }
    Result npcRemove(std::uint64_t entity) override {
        if (!enabled()) return {0, "population is off"};
        auto it = reverse_.find(entity);
        if (it == reverse_.end()) return {0, "no such NPC"};
        if (drivers_.find(it->second)) {  // gone at once, or once nobody sits in it
            taken_.insert(it->second);
            drivers_.remove(it->second);
            return {entity, {}};
        }
        if (adopted_.count(it->second)) {  // an adopted robbery clerk (online.robberies at the end of the robbery)
            registry_.destroy(it->second);
            pendingDestroyed_.push_back(it->second);
            return {entity, {}};
        }
        world::SiteStep ss;
        if (!sites_.remove(it->second, registry_, ss)) return {0, "not a site NPC"};
        pendingDestroyed_.insert(pendingDestroyed_.end(), ss.destroyed.begin(), ss.destroyed.end());
        return {entity, {}};
    }

    // ---- Shared world v1: NPC combat and adopted robbery clerks (NpcApi, called by server/combat.cpp between ticks).
    std::optional<CombatTarget> npcCombatTarget(std::uint64_t entity) const override {
        if (!npcCombat()) return std::nullopt;
        auto it = reverse_.find(entity);
        const auto *e = it == reverse_.end() ? nullptr : registry_.find(it->second);
        if (!e || !world::NpcCombat::combatant(e->kind)) return std::nullopt;
        return CombatTarget{entity, e->sample.position.x, e->sample.position.y, e->sample.position.z,
                            e->instance == "world" ? std::string{} : e->instance, e->owner, !combat_.dead(e->id)};
    }
    Result npcEngage(std::uint64_t session, std::uint64_t entity, float x, float y, float z, const std::string &instance, int reason) override {
        if (!npcCombat()) return {0, "npc combat is off"};
        const auto pl = players_.find(session);
        if (pl == players_.end() || !pl->second.combat || !pl->second.peds || !pl->second.active) return {0, "unsupported"};
        if (reason < 1 || reason > 3) return {0, "invalid reason"};
        auto it = reverse_.find(entity);
        if (it == reverse_.end()) return {0, "no such NPC"};
        // 0.2.43 merge: never past what its game can run and report (the strict population's per-class cap).
        const bool full = registry_.ownedOfClass(session, false) >= settings_.maxOwnedPeds || registry_.ownedBy(session) >= settings_.maxOwned;
        const auto r = combat_.engage(registry_, session, it->second, {x, y, z}, instanceName(instance), world::EngageReason(reason), nowMs_, full);
        if (r.change) pendingOwners_.push_back(*r.change);
        if (!r.ok) {
            ++engagesRefused;
            return {0, r.reason};
        }
        ++engagesAccepted;
        return {entity, {}};
    }
    std::uint64_t npcHitRoute(std::uint64_t attacker, std::uint64_t entity) override {
        if (!npcCombat()) return 0;
        auto it = reverse_.find(entity);
        if (it == reverse_.end()) return 0;
        const auto r = combat_.hit(registry_, attacker, it->second, nowMs_);
        if (!r.forward) return 0;
        const auto o = players_.find(r.owner);
        if (o == players_.end() || !o->second.combat) return 0;  // an owner whose game takes no forwarded hits
        ++hitsForwarded;
        return r.owner;
    }
    BodyResult npcBody(const BodyReport &q) override {
        if (!npcCombat() && !robberyClerks()) return {false, "npc combat is off"};
        auto it = reverse_.find(q.entity);
        const auto *e = it == reverse_.end() ? nullptr : registry_.find(it->second);
        if (!e) return {false, "no such NPC"};
        if (q.state >= npcb::handsUp && q.state <= npcb::flee) {  // what the engine's robbery does with an adopted clerk
            if (!adopted_.count(e->id)) return {false, "only an adopted clerk reports hands_up, cower or flee"};
            if (e->owner != q.session || q.grant != e->grant) return {false, "not-owner"};
            setState(e->id, std::uint8_t(q.state));
            return {true, {}};
        }
        if (!npcCombat()) return {false, "npc combat is off"};
        if (q.state < 0 || q.state >= npcb::stateCount) return {false, "invalid-state"};
        world::SessionId killer = 0;
        if (q.killer)
            if (auto k = sessionOfEntity_.find(q.killer); k != sessionOfEntity_.end()) killer = k->second;
        if (q.state == npcb::dead && !q.killer && e->owner == q.session && q.grant == e->grant && !combat_.dead(e->id) &&
            !combat_.fought(e->id, nowMs_) && putBack(e->id, "died with no killer"))
            return {true, {}};
        const world::Sample at{{q.x, q.y, q.z}, q.heading, {}};
        const auto r = combat_.body(registry_, q.session, e->id, q.grant, std::uint8_t(q.state), at, killer, nowMs_);
        if (!r.ok) return {false, r.reason};
        if (r.changed) setState(e->id, std::uint8_t(q.state));
        deaths += r.died;
        killsCredited += r.credit != 0;
        return {true, {}, r.died, r.credit};
    }
    Result npcAdopt(const Adoption &a) override {
        if (!robberyClerks()) return {0, "robbery clerks are off"};
        const auto pl = players_.find(a.session);
        if (pl == players_.end() || !pl->second.clerks || !pl->second.peds || !pl->second.active || !populated(pl->second.instance))
            return {0, "unsupported"};
        if (!a.site || !a.model) return {0, "a site and a model are required"};
        const world::Vec3 at{a.x, a.y, a.z};
        if (!(std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z) && std::isfinite(a.heading)) ||
            world::distance(at, pl->second.at) > clerkReach)
            return {0, "too far from the robber"};
        std::size_t mineNow = 0;
        for (const auto &[id, c] : adopted_) {
            if (!registry_.find(id)) continue;
            if (c.site == a.site) return c.session == a.session ? Result{wireId(id), {}} : Result{0, "the clerk is already adopted"};
            mineNow += c.session == a.session;
        }
        if (mineNow >= 2) return {0, "too many adopted clerks"};
        const auto id = registry_.create(world::Kind::npcPed, world::Policy::sticky, a.model, unknownLook, {at, a.heading, {}},
                                         pl->second.instance, a.session, nowMs_);
        adopt(id);
        adopted_[id] = {a.site, a.session, nowMs_};
        behave_[id] = {npcb::stand, npcb::normal, a.site, 0, 0, 1};
        ++clerksAdopted;
        return {wireId(id), {}};
    }
    Result npcRelease(std::uint64_t session, std::uint64_t entity) override {
        auto it = reverse_.find(entity);
        const auto c = it == reverse_.end() ? adopted_.end() : adopted_.find(it->second);
        if (c == adopted_.end()) return {0, "not an adopted clerk"};
        if (c->second.session != session) return {0, "not yours"};
        registry_.destroy(it->second);
        pendingDestroyed_.push_back(it->second);
        return {entity, {}};
    }
    std::uint64_t playerEntityOf(std::uint64_t session) const override {
        const auto p = players_.find(session);
        return p == players_.end() ? 0 : p->second.entity;
    }
    bool sharedNpcs() const override { return street(); }
    bool npcZoneModel(std::uint64_t session, bool car, std::uint64_t model, float x, float y, float z) override {
        const std::uint32_t outfits = !car && settings_.pedOutfits ? settings_.pedOutfits(model) : 0;
        return zoneModel(session, car, model, x, y, z, outfits, nowMs_);
    }
    std::optional<Witness> npcWitness(std::uint64_t entity) const override {
        if (!enabled()) return std::nullopt;
        auto it = reverse_.find(entity);
        const auto *e = it == reverse_.end() ? nullptr : registry_.find(it->second);
        if (!e || !world::NpcCombat::combatant(e->kind)) return std::nullopt;
        return Witness{e->sample.position.x, e->sample.position.y, e->sample.position.z, e->instance == "world" ? std::string{} : e->instance,
                       e->owner, !combat_.dead(e->id)};
    }
    // ---- People who drive for a script (NpcApi: npcs.spawn with `vehicle`, npcs.drive, npcs.drivers).
    Result npcDriver(const DriverSpawn &q) override {
        if (!drivers()) return {0, "drivers are off ([population] drivers = 0)"};
        if (!q.vehicle || !q.model) return {0, "a vehicle and a model are required"};
        const auto instance = instanceName(q.instance);
        if (!populated(instance)) return {0, "not inside a home or an arena"};
        if (drivers_.count() >= settings_.maxDrivers) return {0, "limit: the server's " + std::to_string(settings_.maxDrivers) + " drivers ([population] drivers) are all there"};
        if (drivers_.count(q.resource) >= world::DriverDirector::perResource)
            return {0, "limit: at most " + std::to_string(world::DriverDirector::perResource) + " drivers per resource"};
        std::string error;
        const auto order = driverOrder(q.drive, error);
        if (!order) return {0, error};
        const world::Vec3 at{q.x, q.y, q.z};
        world::VehicleDress d;
        d.driverModel = q.model;
        d.driverOutfit = q.outfit >= 0 ? std::uint32_t(q.outfit)
                                       : season_.look(q.model, std::max<std::uint32_t>(1, settings_.pedOutfits ? settings_.pedOutfits(q.model) : 1), driverLooks_);
        d.cruise = order->speed;
        d.scripted = true;
        const auto id = registry_.create(world::Kind::npcVehicle, world::Policy::nearest, q.vehicle, 0, {at, q.heading, {}}, instance, 0,
                                         nowMs_, candidates_, &pendingOwners_, true);
        traffic_.add(id, std::move(d));
        drivers_.add(id, q.resource, q.starts, *order, at, nowMs_);
        adopt(id);
        ++spawnedTotal;
        return {wireId(id), {}};
    }
    Result npcDrive(std::uint64_t entity, const DriveRequest &q) override {
        const auto it = reverse_.find(entity);
        const auto *d = it == reverse_.end() ? nullptr : drivers_.find(it->second);
        if (!d || d->removed) return {0, "no such driver"};
        if (d->taken) return {0, "a player took the car"};
        if (d->wrecked) return {0, "the car is wrecked"};
        std::string error;
        const auto order = driverOrder(q, error);
        if (!order) return {0, error};
        (void)drivers_.give(it->second, *order, nowMs_);
        reordered_.insert(it->second);
        return {entity, {}};
    }
    std::vector<DriverInfo> npcDrivers() const override {
        std::vector<DriverInfo> v;
        for (const auto &[id, d] : drivers_.all()) {
            const auto *e = registry_.find(id);
            if (!e || d.removed) continue;
            const auto *dress = traffic_.dress(id);
            const auto &s = e->sample;
            v.push_back({wireId(id), e->model, dress ? dress->driverModel : 0, d.resource, world::orderName(d.order.kind),
                         e->instance == "world" ? std::string{} : e->instance, d.starts, s.position.x, s.position.y, s.position.z, s.heading,
                         std::hypot(s.velocity.x, s.velocity.y), e->owner, d.taken, d.wrecked});
        }
        return v;
    }
    std::vector<DriverEvent> npcDriverEvents() override {
        std::vector<DriverEvent> v;
        for (const auto &x : drivers_.events) {
            const auto *e = registry_.find(x.id);
            const auto *d = drivers_.find(x.id);
            if (e && d && !d->removed) v.push_back({wireId(x.id), d->resource, x.what, x.session, e->sample.position.x, e->sample.position.y, e->sample.position.z});
        }
        drivers_.events.clear();
        return v;
    }
    /// carUpdate carWrecked: the game that runs a script's car says it is a wreck. False: not its car.
    bool carWreck(Id session, const Message &m) {
        const auto it = reverse_.find(m.entity);
        const auto *e = it == reverse_.end() ? nullptr : registry_.find(it->second);
        if (!e || e->owner != session || !drivers_.wrecked(e->id)) return false;
        reordered_.insert(e->id);
        return true;
    }

    // ---- Street business (NpcApi: npcs.near, street_car, take_car).
    std::vector<NearPed> npcNear(std::uint64_t session, float radius) const override {
        std::vector<NearPed> v;
        const auto pl = players_.find(session);
        if (!enabled() || pl == players_.end() || !pl->second.active || !(radius > 0.f)) return v;
        const std::string where = instanceName(pl->second.instance);
        registry_.nearby(where, pl->second.at, radius, [&](const world::Entity &e) {
            const float d = world::distance(pl->second.at, e.sample.position);
            if (d > radius || e.kind != world::Kind::npcPed || !director_.spawned(e.id) || !mine(e.id) || combat_.dead(e.id)) return;
            if (e.claimedBy && nowMs_ - e.claimedMs < 10000) return;  // in a fight
            if (const auto b = behave_.find(e.id); b != behave_.end() && b->second.state != npcb::normal) return;
            v.push_back({wireId(e.id), e.model, e.sample.position.x, e.sample.position.y, e.sample.position.z, d});
        });
        std::sort(v.begin(), v.end(), [](const NearPed &a, const NearPed &b) { return a.distance < b.distance; });
        if (v.size() > 8) v.resize(8);
        return v;
    }
    std::optional<StreetCar> npcStreetCar(std::uint64_t session) const override {
        const auto pl = players_.find(session);
        if (!cars() || pl == players_.end() || !pl->second.active) return std::nullopt;
        const auto &p = pl->second;
        const auto *e = drivenCar(session, p.instance, p.at, p.seat, p.seatMs, Id(nowMs_), true);
        if (!e || e->scripted || taken_.count(e->id)) return std::nullopt;
        const auto &s = e->sample;
        return StreetCar{wireId(e->id), e->model, e->kind == world::Kind::parkedVehicle, s.position.x, s.position.y, s.position.z,
                         s.heading, std::hypot(s.velocity.x, s.velocity.y)};
    }
    /// Taken once. It leaves the street when nobody sits in it: a car is never removed under a player.
    Result npcTakeCar(std::uint64_t session, std::uint64_t entity) override {
        const auto car = npcStreetCar(session);
        if (!car || car->entity != entity) return {0, "not a street car this session drives"};
        taken_.insert(reverse_.at(entity));
        return {entity, {}};
    }
    // ---- Super strength (NpcApi npcBodies, npcBodyOf, npcHand).
    std::vector<Body> npcBodies(const std::string &instance, float x, float y, float z, float radius) const override {
        std::vector<Body> v;
        if (!enabled() || !(radius > 0.f)) return v;
        registry_.nearby(instanceName(instance), {x, y, z}, radius, [&](const world::Entity &e) {
            if (world::distance({x, y, z}, e.sample.position) > radius) return;
            if (auto b = throwable(e)) v.push_back(std::move(*b));
        });
        return v;
    }
    std::optional<Body> npcBodyOf(std::uint64_t entity) const override {
        auto it = reverse_.find(entity);
        const auto *e = it == reverse_.end() ? nullptr : registry_.find(it->second);
        return e ? throwable(*e) : std::nullopt;
    }
    bool npcHand(std::uint64_t session, std::uint64_t entity, std::int64_t holdMs) override {
        auto it = reverse_.find(entity);
        const auto *e = it == reverse_.end() ? nullptr : registry_.find(it->second);
        const auto pl = players_.find(session);
        if (!e || !throwable(*e) || pl == players_.end() || !pl->second.active || !mayRun(session, *e)) return false;
        const bool car = world::isVehicle(e->kind);
        if (e->owner != session && (registry_.ownedBy(session) >= settings_.maxOwned ||
                                    registry_.ownedOfClass(session, car) >= (car ? settings_.maxOwnedVehicles : settings_.maxOwnedPeds))) return false;
        const auto change = registry_.claim(session, e->id, nowMs_, holdMs);
        if (!change && (e->owner != session || e->claimedBy != session)) return false;
        if (car) (void)traffic_.claimed(e->id, false);
        if (change) pendingOwners_.push_back(*change);
        return true;
    }
    bool npcBanish(std::uint64_t entity) override {
        const auto body = npcBodyOf(entity);
        if (!body || body->car) return false;
        const auto id = reverse_.at(entity);
        registry_.destroy(id);
        director_.forget(id);
        pendingDestroyed_.push_back(id);
        return true;
    }
    /// An adopted clerk's look: the robber's game cannot read a native ped's outfit, so every copy keeps the model's own
    /// clothes (OutfitHost dresses nothing for it).
    static constexpr std::uint32_t unknownLook = 0xFFFFFFFFu;
    static constexpr float clerkReach = 25.f;  ///< an adopted clerk this close to its robber's server position
    bool adopted(world::EntityId id) const { return adopted_.count(id) != 0; }
    std::uint64_t engagesAccepted{}, engagesRefused{}, hitsForwarded{}, deaths{}, killsCredited{}, bodiesRemoved{}, clerksAdopted{},
        crewNoticesSent{};
    std::uint64_t carsSpawned{}, claimsAccepted{}, claimsRefused{}, looksAccepted{}, looksRefused{}, carsJacked{};

    /// A carUpdate from `session`: its game's read of the paint of a car it owns. First report wins: accepted only from
    /// the current owner, for a car without a look, as a valid non-empty look; then sent to every viewer of the car.
    std::vector<Out> carLook(Id session, const Message &m) {
        std::vector<Out> out;
        auto it = reverse_.find(m.entity);
        const auto *e = it == reverse_.end() ? nullptr : registry_.find(it->second);
        auto look = vlook::parse(m.text);
        // 0.2.43 fix: state slots (radio, siren) are the server's to set on its cars, never a paint report.
        if (look) {
            vlook::put(*look, vlook::radioSlot, 0);
            vlook::put(*look, vlook::sirenSlot, 0);
        }
        bool accepted = false;
        const auto pc = e ? policeCars_.find(e->id) : policeCars_.end();
        // 0.2.43 world-sync fix: a parked car waits dormant (no owner), so nobody ever read its paint and every screen
        // showed its own pick. A dormant one takes the first report of a game that has it in view (within lookRange).
        bool reporter = e && e->owner == session;
        if (e && !e->owner && e->kind == world::Kind::parkedVehicle) {
            const auto v = viewers_.find(session);
            const auto at = positions_.find(session);
            reporter = v != viewers_.end() && v->second.generations.count(e->id) && at != positions_.end() &&
                       at->second.instance == e->instance && world::distance(at->second.at, e->sample.position) <= lookRange;
        }
        if ((cars() || pc != policeCars_.end() || (e && e->scripted)) && e && world::isVehicle(e->kind) && reporter && look && look->hasPaint()) {
            if (pc != policeCars_.end()) {
                // 0.2.43 fix (two-client test 2026-12-18): a police car's paint was never shared (it has no traffic
                // dress): each game showed its own pick. First owner report wins, as for traffic.
                if (pc->second.look.empty()) pc->second.look = vlook::format(*look), accepted = true;
            } else {
                accepted = traffic_.reportLook(e->id, vlook::format(*look), e->model);
            }
        }
        if (!accepted) {
            ++looksRefused;
            return out;
        }
        ++looksAccepted;
        // Parked cars have no exclusive reporter. Confirm the canonical choice to both viewers.
        carUpdate(*e, e->kind == world::Kind::parkedVehicle ? 0 : session, out);
        return out;
    }
    static constexpr float claimRange = 30.f;
    static constexpr float wheelClaimRange = 150.f;
    /// `session`'s game says its player sits at the wheel of this car (tag 17).
    bool atWheel(Id session, Id car, std::int64_t nowMs) const {
        const auto p = players_.find(session);
        return p != players_.end() && p->second.seat.car == car && p->second.seat.seat == -1 &&
               p->second.seat.flags == enteringSeated && p->second.seatMs && nowMs - std::int64_t(p->second.seatMs) <= 2000;
    }
    static constexpr float lookRange = 200.f;  ///< a dormant parked car's paint from a game this close to it
    static constexpr float crowdRange = 250.f;  ///< other players a game shows (interest: players within 250 m)
    static constexpr std::size_t crowdFree = 10, crowdMinPeds = 8, crowdMinCars = 12;
    std::uint64_t carsBumped{};                ///< cars taken out of a full view (viewerCars), since the start
    std::uint64_t handedForRoom{};             ///< persistent world: run entities handed on to make room in a full view
    std::uint64_t strandedCars{};              ///< cars holding others up at the end of the known lanes, moved to another street out of everyone's sight
    std::uint64_t unrunMoved{};                ///< persistent world: moves of people and cars no game runs (WorldMotion)
    static constexpr std::int64_t roomStallMs = 30000;  ///< ...not given back to that game for this long
    std::uint64_t zoneModelsAccepted{}, zoneModelsRefused{};

    /// Area models (2026-12-18: the people and cars the real game puts there). `session`'s game saw a person
    /// (`car` false) or a car of `model` in its own population at (x, y, z), server frame. Accepted only within
    /// zoneRange of its player, for a catalogue person with outfits (`outfits`) or one of the traffic's car models;
    /// then the spawns in that area pick from what the games saw there.
    bool zoneModel(Id session, bool car, std::uint64_t model, float x, float y, float z, std::uint32_t outfits, std::int64_t nowMs) {
        const auto pl = players_.find(session);
        const world::Vec3 at{x, y, z};
        bool ok = enabled() && model && pl != players_.end() && pl->second.capable && pl->second.active && populated(pl->second.instance) &&
                  std::isfinite(x) && std::isfinite(y) && std::isfinite(z) && world::distance(pl->second.at, at) <= zoneRange;
        if (ok && car) {
            const auto &models = traffic_.config().models;
            ok = cars() && std::find(models.begin(), models.end(), model) != models.end();
            if (ok) traffic_.learnModel(instanceName(pl->second.instance), at, model, nowMs);
        } else if (ok) {
            ok = pedestrians() && outfits > 0;
            if (ok) director_.learnModel(instanceName(pl->second.instance), at, {model, outfits}, nowMs);
        }
        ++(ok ? zoneModelsAccepted : zoneModelsRefused);
        return ok;
    }
    static constexpr float zoneRange = 150.f;
    std::size_t learnedPedModels() const { return director_.learnedTotal(); }
    std::size_t learnedCarModels() const { return traffic_.learnedTotal(); }
    std::size_t carModelLooks() const { return traffic_.modelLooks(); }
    std::uint64_t pedsRecycled() const { return director_.recycled; }
    std::uint64_t carsRecycled() const { return traffic_.recycled; }
    /// Persistence: dormant records removed over the caps (maxKeptPeds / maxKeptCars), since the start.
    std::uint64_t keptCapped() const { return director_.capped + traffic_.capped; }
    /// Persistent world: dormant people and cars made to fill the world around players, since the start.
    std::uint64_t pedsFilled() const { return director_.filled; }
    std::uint64_t carsFilled() const { return traffic_.filled; }
    std::uint64_t pedsLetGo() const { return director_.letGo; }
    /// Cars spawned beyond a player's empty ring (traffic-zero fix), since the start.
    std::uint64_t carsWide() const { return traffic_.wideSpawns; }

  private:
    /// A server car without its paint whose owner sampled it less than lookWaitMs ago (not shown to others yet).
    bool waitingForLook(const world::Entity &e, std::int64_t nowMs) const {
        if (e.kind != world::Kind::npcVehicle || !settings_.lookWaitMs) return false;
        const auto *d = traffic_.dress(e.id);
        if (!d || !d->look.empty()) return false;
        const auto f = firstSampled_.find(e.id);
        return f == firstSampled_.end() ? e.owner != 0 : nowMs - f->second < settings_.lookWaitMs;
    }
    /// Persistent world, no dead zone (live test: cars and people vanishing near the player when a game's view
    /// was full): a game's view keeps its `budget` nearest people (`cars` false; police first) or cars, by distance only
    /// (one already shown counts 20 m nearer, a parked car 30 m further), what it runs included. One it runs that falls
    /// outside (it is among the farthest here) goes to another player who may run it, or to the server (WorldMotion moves
    /// it on), not back to this game for roomStallMs; one that may not move (police, the car the player is in, a clerk)
    /// stays and the farthest one it does not run makes way instead. Returns the ids to drop.
    std::vector<world::EntityId> nearestFirst(Id viewer, world::Vec3 at, const std::map<world::EntityId, std::uint32_t> &visible,
                                              const std::function<bool(world::EntityId)> &shown, std::size_t budget, bool cars,
                                              const std::vector<world::Candidate> &candidates, std::int64_t nowMs, std::vector<Out> &out) {
        struct Ranked { int tier; float d; world::EntityId id; bool owned; };
        std::vector<Ranked> list;
        // The visible map and owner set are each unique. Only their intersection
        // needs deduplication, without allocating a third tree for every viewer.
        const auto add = [&](const world::Entity &e) {
            if (cars ? !world::isVehicle(e.kind) : (e.kind != world::Kind::npcPed && e.kind != world::Kind::policePed)) return;
            const auto *d = traffic_.dress(e.id);
            const bool held = e.claimedBy && nowMs - e.claimedMs < (e.holdMs > 0 ? e.holdMs : registry_.config().claimHoldMs);
            const bool entered = (e.owner == viewer && d && d->entered) || held;
            const float distance = world::distance(at, e.sample.position);
            // Preserve a visible street when a full view admits another car. Never
            // let the parked penalty evict a nearby car in favour of a distant one.
            const bool visibleBefore = shown && shown(e.id);
            // A server step can move a displayed walker over the boundary just
            // before ranking. Let the viewer receive that departure pose first.
            const bool close = distance <= nearReleaseM ||
                (visibleBefore && e.kind == world::Kind::npcPed && e.sampledMs == nowMs &&
                 motion_.walkedFromNear(e.id, at, nearReleaseM, nowMs));
            const bool police = e.kind == world::Kind::policePed || e.kind == world::Kind::policeVehicle;
            const int tier = entered ? 0 : police || e.scripted ? 1 : close && visibleBefore ? 2 : close ? 3 : 4;
            // Retain the visible edge under pressure, but allow a close newcomer to displace a distant one.
            // At the distant edge, prefer keeping an admitted simulator over
            // an equally distant copy. Never change near, police or claim tiers.
            const bool runningHere = tier == 4 && e.owner == viewer && visible.count(e.id);
            const float retained = visibleBefore ? (close ? 35.f : runningHere ? 40.f : 20.f) : 0.f;
            list.push_back({tier, distance + (!close && e.kind == world::Kind::parkedVehicle ? parkedFurther : 0.f) - retained,
                            e.id, e.owner == viewer});
        };
        for (const auto &[id, gen] : visible)
            if (const auto *e = registry_.find(id)) add(*e);
        if (const auto *own = registry_.ownedSet(viewer))
            for (const auto id : *own)
                if (!visible.contains(id))
                    if (const auto *e = registry_.find(id)) add(*e);
        std::vector<world::EntityId> drop;
        if (list.size() <= budget) return drop;
        std::sort(list.begin(), list.end(), [](const Ranked &a, const Ranked &b) {
            return a.tier != b.tier ? a.tier < b.tier : a.d != b.d ? a.d < b.d : a.id < b.id;
        });
        std::size_t kept = std::min(budget, list.size());
        for (std::size_t i = budget; i < list.size(); ++i) {
            const auto &r = list[i];
            registry_.withdraw(r.id, viewer);
            if (r.owned) {
                std::vector<world::OwnerChange> ch;
                const auto *e = registry_.find(r.id);
                const bool movable = e && e->policy == world::Policy::nearest && r.tier;
                if (movable) {
                    // To another player who may run it, else let go: a dormant record where it is (it is the farthest
                    // here), not given back to this game for roomStallMs.
                    registry_.handOff(r.id, viewer, candidates, nowMs, &ch, roomStallMs);
                    for (const auto &c : ch) ownerChange(c, out);
                    drop.push_back(r.id);
                    ++handedForRoom;
                    continue;
                }
                // It stays here: the farthest kept one this game does not run makes way.
                for (std::size_t k = kept; k-- > 0;)
                    if (!list[k].owned && list[k].tier) {
                        registry_.withdraw(list[k].id, viewer);
                        drop.push_back(list[k].id);
                        list[k].owned = true;  // taken
                        break;
                    }
                continue;
            }
            drop.push_back(r.id);
        }
        return drop;
    }
    static constexpr float parkedFurther = 30.f;
    /// The cars over a viewer's budget (viewerCars): what it runs stays, then the others nearest first (parked ones
    /// parkedFurther further); one already shown counts 20 m nearer so the edge does not flicker. Returns the ids to drop.
    std::vector<world::EntityId> carsOverBudget(Id viewer, world::Vec3 at, const std::map<world::EntityId, std::uint32_t> &visible,
                                                const std::function<bool(world::EntityId)> &shown, std::size_t budget) const {
        struct Ranked { int tier; float d; world::EntityId id; };
        std::vector<Ranked> cars;
        for (const auto &[id, gen] : visible) {
            const auto *e = registry_.find(id);
            if (!e || !world::isVehicle(e->kind)) continue;
            // World-sync audit: one order by distance for the others' cars (a parked car 10 m away never gives way to a
            // moving one 200 m away), parked cars counted parkedFurther metres further.
            const int tier = e->owner == viewer ? 0 : 1;
            cars.push_back({tier, world::distance(at, e->sample.position) + (e->kind == world::Kind::parkedVehicle ? parkedFurther : 0.f) -
                                      (shown && shown(id) ? 20.f : 0.f), id});
        }
        std::vector<world::EntityId> drop;
        if (cars.size() <= budget) return drop;
        std::sort(cars.begin(), cars.end(), [](const Ranked &a, const Ranked &b) {
            return a.tier != b.tier ? a.tier < b.tier : a.d != b.d ? a.d < b.d : a.id < b.id;
        });
        for (std::size_t i = budget; i < cars.size(); ++i)
            if (cars[i].tier) drop.push_back(cars[i].id);
        return drop;
    }
    static float horizontal(world::Vec3 a, world::Vec3 b) { return std::hypot(a.x - b.x, a.y - b.y); }
    /// Persistent world: the people and cars no game runs within the active radius walk and drive on (each once a second,
    /// a share of them every tick; the spot grids are rebuilt every 5 s from what the games reported).
    void moveUnrun(const std::vector<world::Candidate> &watchers, std::int64_t nowMs) {
        if (!motionAt_ || nowMs - motionAt_ >= 1000) {
            motionAt_ = nowMs;
            std::erase_if(sampledAt_, [&](const auto &kv) { return nowMs - kv.second > 60000; });  // bounded (handover only)
            std::erase_if(sampledBy_, [&](const auto &kv) { return !sampledAt_.count(kv.first); });
        }
        // Never both in one tick: with a learned city each is several milliseconds.
        if (!pavementAt_ || nowMs - pavementAt_ >= 5000) {
            if (!pavementAt_) lanesAt_ = nowMs - 5000 + 500;
            pavementAt_ = nowMs;
            motion_.pavement.clear();
            director_.forEachSpotAll([&](const std::string &inst, world::Vec3 at) { motion_.pavement.add(inst, at); });
        } else if (nowMs - lanesAt_ >= 5000) {
            lanesAt_ = nowMs;
            motion_.lanes.clear();
            traffic_.forEachLane([&](const std::string &inst, const world::Spot &s) { motion_.lanes.add(inst, s.at, s.heading); });
        }
        unrunMoved += motion_.stepShare(registry_, watchers, nowMs, 1000,
                                   [&](const world::Entity &e) { return director_.spawned(e.id) && mine(e.id) && !combat_.dead(e.id); },
                                   [&](const world::Entity &e) -> float {
                                       const auto *d = traffic_.dress(e.id);
                                       return d && !d->entered && !d->jacked && !d->scripted ? (d->cruise > 0.f ? d->cruise : 11.f) : 0.f;
                                   });
    }
    world::WorldMotion motion_{world::MotionConfig{}, 99};
    std::int64_t motionAt_{}, pavementAt_{}, lanesAt_{};
    std::unordered_set<world::EntityId> taken_;  ///< street cars a resource took (sold): waiting for everyone to get out
    /// Whether this player is in, getting into or getting out of that car, as far as its game last said. An old report
    /// still counts while nothing newer came: a silent player (lag, a loading screen) is not out. Out is a report that
    /// names no seat there, or a game that is heard and has named none for 2 s.
    static bool uses(const Player &p, Id car) {
        return car && p.seat.car == car && p.seat.flags && !(p.heardMs > p.seatMs && p.heardMs - p.seatMs > 2000);
    }
    void takenCarsStep() {
        for (auto it = taken_.begin(); it != taken_.end();) {
            const auto *e = registry_.find(*it);
            bool seated = false;
            const Id w = e ? wireId(*it) : 0;
            for (const auto &[session, p] : players_) seated |= uses(p, w);
            if (seated) { ++it; continue; }
            if (e) {
                registry_.destroy(*it);
                traffic_.forget(*it);
                pendingDestroyed_.push_back(*it);
            }
            it = taken_.erase(it);
        }
    }
    const world::Entity *drivenCar(Id session, const std::string &instance, world::Vec3 from,
                                   const EnteringState &seat, Id seatMs, Id now, bool parked = false) const {
        if (!session || !seat.car || seat.flags != enteringSeated || seat.seat != -1 ||
            !seatMs || now < seatMs || now - seatMs > 1000) return nullptr;
        const auto wire = reverse_.find(seat.car);
        if (wire == reverse_.end()) return nullptr;
        const auto *e = registry_.find(wire->second);
        if (!e || (e->policy != world::Policy::nearest && !(parked && e->policy == world::Policy::parked)) || e->owner != session || e->claimedBy != session ||
            (e->kind != world::Kind::npcVehicle && e->kind != world::Kind::parkedVehicle) ||
            e->instance != instanceName(instance) || !e->sampled || std::int64_t(now) < e->sampledMs ||
            std::int64_t(now) - e->sampledMs > 2000 || world::distance(from, e->sample.position) > claimRange) return nullptr;
        const auto *d = traffic_.dress(e->id);
        return d && d->entered ? e : nullptr;
    }
    struct Arrival {
        std::string instance;
        world::Vec3 at{};
        float heading{};
        std::int64_t sinceMs{}, untilMs{};
        bool curtain{}, handedOff{}, reached{};
        bool ran{};  ///< the player was active since (a respawn's arrival begins while the server still has it dead)
        world::EntityId driven{};
        float markerZ{};  ///< the height `at` was worked out from (the prewarm's, then the player's own)
        std::int64_t darkSinceMs{}, darkUntilMs{};
    };
    std::map<Id, Arrival> arrivals_;
    /// A player its game teleported (prewarm), until it takes a step there.
    struct Landing {
        std::string instance;
        world::Vec3 at{};
        bool reached{};
    };
    std::map<Id, Landing> landings_;
    bool darkNow(const Arrival &a, std::int64_t nowMs) const {
        if (!a.curtain || nowMs <= a.darkUntilMs) return a.curtain;
        if (nowMs - a.darkSinceMs > arrivalSparseMs) return false;
        std::size_t n = 0;
        registry_.nearby(a.instance, a.at, 120.f, [&](const world::Entity &e) { n += e.owner && world::distance(e.sample.position, a.at) <= 120.f; });
        return n < arrivalSparse;
    }
    /// Whether the player still stands where its teleport put it: its first place there, whatever the height does.
    static bool standsThere(Landing &l, const Player &p, bool arriving) {
        if (!p.capable || !p.inWorld || p.instance != l.instance) return false;
        if (!l.reached) {
            if (horizontal(l.at, p.at) > arrivalKeepM) return arriving;  // on its way
            l.reached = true, l.at = p.at;
        }
        return horizontal(l.at, p.at) < 1.f;
    }
    struct LastPlace {
        world::Vec3 at{};
        std::string instance;
        bool placed{};
    };
    std::map<Id, LastPlace> lastPlace_;
    struct Seen3 {
        world::Vec3 at{};
        std::size_t instance{};  ///< hash of the instance name (per tick for thousands of entities: no string copies)
        bool car{};
    };
    std::unordered_map<world::EntityId, std::int64_t> lastShown_;  ///< people some game has had, and when last
    std::unordered_map<world::EntityId, Seen3> lastSeen_;
    struct PlayerAt {
        Id session{};
        world::Vec3 at{};
        std::size_t instance{};  ///< hash, as Seen3
        bool arriving{};
    };
    std::vector<PlayerAt> playersAt_;  ///< last tick's players in the world (near-release log)
    void noteNear(Id session, world::EntityId id, const char *reason, float d, bool car) {
        ++nearReleaseCount;
        if (nearReleases.size() < 256) nearReleases.push_back({session, wireId(id), reason, d, car});
    }
    /// Teleport prewarm: arrivals the server sees itself (a player new in the world, a marker that jumped arrivalJumpM: a
    /// relocation, a respawn, a server move; old clients too, without the dark screen), then each arriving player is placed
    /// at its arrival until the window ends, it reached the spot and moved on, or it left the instance.
    void arrivalsStep(std::vector<Player> &players, std::int64_t nowMs) {
        for (auto &p : players) {
            auto &l = lastPlace_[p.session];
            const bool placed = p.capable && p.inWorld && p.active && populated(p.instance);
            if (placed && (!l.placed || l.instance != p.instance || horizontal(l.at, p.at) > arrivalJumpM))
                arrive(p.session, p.instance, p.at, p.heading, false, nowMs);  // dark only when its game says so (prewarm)
            l = {p.at, p.instance, placed};
            const auto a = arrivals_.find(p.session);
            if (auto it = landings_.find(p.session); it != landings_.end() && !standsThere(it->second, p, a != arrivals_.end()))
                landings_.erase(it);
            if (a == arrivals_.end()) continue;
            a->second.ran |= p.active;
            if (!a->second.ran && a->second.curtain)  // not let in yet: nothing is made for it, and its screen waits
                a->second.darkSinceMs = nowMs, a->second.darkUntilMs = std::max(a->second.darkUntilMs, nowMs + arrivalMoreDarkMs);
            const float off = horizontal(a->second.at, p.at);
            if (off <= 15.f && std::abs(p.at.z - a->second.markerZ) > 3.f) {  // held at another height, or it came down
                auto &to = a->second;
                to.markerZ = p.at.z;
                to.at.z = standsAt(to.instance, p.at);
                if (to.curtain && nowMs <= to.darkUntilMs) to.darkUntilMs = std::max(to.darkUntilMs, nowMs + arrivalMoreDarkMs);
            }
            if (off <= arrivalKeepM) a->second.reached = true;
            if (nowMs > a->second.untilMs || !p.capable || !p.inWorld || !populated(p.instance) || p.instance != a->second.instance ||
                (a->second.reached && off > arrivalKeepM)) {
                arrivals_.erase(a);
                continue;
            }
            p.at = a->second.at;
            p.heading = a->second.heading;
            p.speed = 0;
        }
        for (auto it = arrivals_.begin(); it != arrivals_.end();) {  // players that left
            bool present = false;
            for (const auto &p : players) present |= p.session == it->first;
            it = present ? std::next(it) : arrivals_.erase(it);
        }
        std::erase_if(landings_, [&](const auto &l) {
            return std::none_of(players.begin(), players.end(), [&](const Player &p) { return p.session == l.first; });
        });
        for (auto it = lastPlace_.begin(); it != lastPlace_.end();) {
            bool present = false;
            for (const auto &p : players) present |= p.session == it->first;
            it = present ? std::next(it) : lastPlace_.erase(it);
        }
    }
    /// Teleport prewarm: what an arriving player ran beyond the owner radius of its arrival goes now (its game no longer
    /// shows that street): to the nearest other player who may run it, so nothing vanishes for the players still there
    /// (in-place hand-over); with nobody near it at all (viewers' interest), the server's own person or car goes behind the
    /// arriving player's dark screen; anything else stays dormant where it is (as with a silent owner).
    void handOffArrivals(const std::vector<world::Candidate> &watchers, std::int64_t nowMs, std::vector<world::OwnerChange> &changes,
                         std::vector<Out> &out) {
        for (auto &[session, a] : arrivals_) {
            if (a.handedOff) continue;
            a.handedOff = true;
            const auto *own = registry_.ownedSet(session);
            if (!own) continue;
            const std::vector<world::EntityId> ids(own->begin(), own->end());
            for (const auto id : ids) {
                const auto *e = registry_.find(id);
                if (!e || e->policy != world::Policy::nearest) continue;
                if (e->instance == a.instance && (id == a.driven ||
                    world::distance(e->sample.position, a.at) <= registry_.config().ownerRadius)) continue;
                bool watched = false;  // another player's game may show it
                for (const auto &w : watchers)
                    if (w.session != session && w.instance == e->instance && world::distance(w.position, e->sample.position) <= handOffWatchM)
                        watched = true;
                const auto *d = traffic_.dress(id);
                const bool ours = (e->kind == world::Kind::npcPed && director_.spawned(id) && mine(id)) ||
                                  (e->kind == world::Kind::npcVehicle && d && !d->entered && !e->scripted);
                if (!watched && ours && !settings_.persistent) {  // persistent world: kept as a dormant record instead
                    registry_.destroy(id);
                    director_.forget(id);
                    traffic_.forget(id);
                    destroyed(id, out, "arrival");
                    ++arrivalReleases;
                    continue;
                }
                registry_.handOff(id, session, watchers, nowMs, &changes, 0, world::OwnerReason::arrival);
                ++arrivalHandOffs;
            }
        }
    }
    static constexpr float handOffWatchM = 250.f;  ///< beyond every interest radius of people and cars
    struct LastZ {
        float z{};
        std::int64_t ms{};
    };
    std::map<Id, LastZ> lastZ_;
    std::map<world::EntityId, std::int64_t> firstSampled_;
    std::unordered_map<world::EntityId, std::int64_t> learnedAt_;
    static constexpr std::int64_t learnEveryMs = 2000;
    /// Where the server's own NPCs go teaches it the place (0.2.43 fix): a walking pedestrian is on pavement, an NPC car
    /// driving on its own is in a lane (heading from its velocity). The next people and cars come there too.
    void learn(const world::Entity &e, std::int64_t nowMs) {
        const float speed = std::hypot(e.sample.velocity.x, e.sample.velocity.y);
        if (e.kind == world::Kind::npcPed && mine(e.id) && speed < 3.f && std::abs(e.sample.velocity.z) < .5f && pedestrians()) {
            director_.footprint(e.instance, e.sample.position, nowMs);
        } else if (e.kind == world::Kind::npcVehicle && speed >= 5.f && speed < 40.f &&
                   std::abs(e.sample.velocity.z) < 2.f && std::abs(e.sample.roll) < 15.f &&
                   std::abs(e.sample.pitch) < 15.f && cars()) {
            const auto *d = traffic_.dress(e.id);
            if (d && !d->entered && !e.scripted)
                traffic_.learnRoad(e.instance, {e.sample.position, float(std::atan2(e.sample.velocity.x, e.sample.velocity.y) * 180.0 / 3.14159265358979)},
                                   nowMs);
        }
    }
    struct Handover {
        bool on{};
        std::size_t near{};
        std::int64_t enoughSince{}, shortSince{};
    };
    // Give an approaching driver the visible walker in place before contact. The
    // native engine still decides collision and injury. A near miss grants no hit or loot.
    void anticipateContact(const Player &p, std::int64_t now, std::vector<Out> &out) {
        if (!p.drive || !p.capable || !p.active || !p.inWorld || !p.combat || !p.peds ||
            !p.traffic || !p.handover || p.onFoot || arrivals_.count(p.session)) return;
        const auto v = viewers_.find(p.session);
        if (v == viewers_.end()) return;
        const auto &car = *p.drive;
        const auto vel = car.velocity;
        const float speed = std::hypot(vel.x, vel.y);
        if (!(speed >= 3.f && speed <= 120.f && std::abs(vel.z) < 10.f &&
              world::distance(p.at,car.position) < 6.f)) return;
        const auto full = [&] { return registry_.ownedOfClass(p.session,false) >= settings_.maxOwnedPeds ||
                                       registry_.ownedBy(p.session) >= settings_.maxOwned; };
        if (full()) return;
        const float reach = std::min(18.f, 2.5f + speed * .32f);
        std::vector<std::pair<float,world::EntityId>> path;
        for (const auto &[id, gen] : v->second.generations) {
            const auto *e = registry_.find(id);
            if (!e || e->kind != world::Kind::npcPed || !e->owner || e->owner == p.session ||
                e->instance != p.instance || e->policy != world::Policy::nearest ||
                !e->sampled || now - e->sampledMs > 350 || !director_.spawned(id) || !mine(id)) continue;
            const auto pos = e->sample.position;
            const float x = pos.x-car.position.x, y = pos.y-car.position.y;
            const float ahead = (x*vel.x + y*vel.y) / speed;
            if (ahead > 0.f && ahead < reach && std::abs(x*vel.y-y*vel.x) < 1.35f*speed &&
                std::abs(pos.z-car.position.z-vel.z*(ahead/speed)) < 1.65f)
                path.emplace_back(ahead,id);
        }
        std::sort(path.begin(),path.end());
        unsigned count = 0;
        for (const auto &[ahead,id] : path) {
            if (count >= 2 || full()) break;
            if (auto change = registry_.claim(p.session,id,now,2500)) {
                ownerChange(*change,out);
                ++count;
            }
        }
    }
    /// Count nearby server pedestrians before switching local population on or off.
    void handoverStep(const std::vector<Player> &players, std::int64_t nowMs) {
        // Drawn people now (an owner's game created it and still reports it; a silent or dormant one is not there): once
        // a tick, not per player over the whole registry (persistent world: thousands of records).
        struct Drawn { const std::string *instance; world::Vec3 at; };
        std::vector<Drawn> drawn;
        std::map<Id, std::int64_t> sampledFrom;  // when each game last reported somebody it runs
        for (const auto &[id, t] : sampledAt_) {
            if (const auto by = sampledBy_.find(id); by != sampledBy_.end()) sampledFrom[by->second] = std::max(sampledFrom[by->second], t);
            if (nowMs - t > sampleFreshMs) continue;
            const auto *e = registry_.find(id);
            if (e && (e->kind == world::Kind::npcPed || e->kind == world::Kind::policePed)) drawn.push_back({&e->instance, e->sample.position});
        }
        for (const auto &p : players) {
            if (!p.capable) continue;
            auto &h = handover_[p.session];
            std::size_t near = 0;
            if (p.inWorld && p.peds && populated(p.instance) && pedestrians())
                for (const auto &d : drawn)
                    if (*d.instance == p.instance && world::distance(d.at, p.at) <= settings_.handoverRadius) ++near;
            h.near = near;
            const bool enough = near >= settings_.handoverPeds, few = near * 2 < settings_.handoverPeds;
            if (!p.inWorld || !p.peds || !populated(p.instance)) {  // home, loading: the game's own again at once (dead: kept)
                h = {false, near, 0, 0};
                continue;
            }
            // A game that stands still (loading, a long hitch) reports nobody, its own people included: that says nothing
            // about the street. Seen on SixM Online: two 10 s freezes, two flips to the game's own street and back.
            // Standing still sends no movement, so its people and its street reports count too; a game that sends no street
            // reports cannot be told apart from one that stands still, and goes by the numbers alone.
            const auto street = streetHeard_.find(p.session);
            const std::int64_t heard = std::max({std::int64_t(p.heardMs), street == streetHeard_.end() ? 0 : street->second, sampledFrom[p.session]});
            if (street != streetHeard_.end() && nowMs - heard > gameSilentMs && nowMs - heard <= gameGoneMs) {
                h.enoughSince = h.shortSince = 0;
                continue;
            }
            if (enough) {
                h.shortSince = 0;
                if (!h.enoughSince) h.enoughSince = nowMs;
                if (!h.on && nowMs - h.enoughSince >= settings_.handoverMs) h.on = true;
            } else {
                h.enoughSince = 0;
                if (few) {
                    if (!h.shortSince) h.shortSince = nowMs;
                    if (h.on && nowMs - h.shortSince >= settings_.restoreMs) h.on = false;
                } else {
                    h.shortSince = 0;
                }
            }
        }
    }
    std::map<Id, Handover> handover_;
    std::map<world::EntityId, std::int64_t> sampledAt_;  ///< last accepted owner sample per entity
    std::map<world::EntityId, Id> sampledBy_;            ///< ...and whose it was (world::relayToViewer)
    static constexpr std::int64_t sampleFreshMs = 3000;
    static constexpr std::int64_t gameSilentMs = 2500;  ///< a running game reports the street once a second
    static constexpr std::int64_t gameGoneMs = 60000;   ///< silent this long: the numbers decide again
    std::map<Id, std::int64_t> streetHeard_;  ///< a session's last street report
    struct Viewer {
        world::ViewerScope scope;
        std::map<world::EntityId, Id> generations;  ///< wire generation per entity this viewer was sent
        Id nextGeneration{};
        std::map<world::EntityId, std::uint64_t> behaviourSent;  ///< tag 18 version this viewer has
    };
    /// Tag 18 of an entity (police, site NPCs, NPCs a resource set a state on).
    struct Behave {
        std::uint8_t behaviour{}, state{};
        std::uint32_t arg{};
        Id link{}, target{};
        std::uint64_t version{};
    };
    /// A pedestrian nobody is busy with: not hurt or dead, not fleeing, hands up or cowering.
    bool calm(world::EntityId id, std::int64_t nowMs) const {
        return mine(id) && combat_.state(id) == npcb::normal && !combat_.fought(id, nowMs);
    }
    /// Whether `p` has stood where it is, facing the same way, for settings_.stillMs (Candidate::looksAround).
    bool still(const Player &p, std::int64_t nowMs) {
        auto &s = still_[p.session];
        if (!s.sinceMs || s.instance != p.instance || world::distance(s.at, p.at) > 0.5f || std::abs(std::remainder(p.heading - s.heading, 360.f)) > 10.f)
            s = {p.at, p.heading, p.instance, nowMs ? nowMs : 1};
        return settings_.stillMs && nowMs - s.sinceMs >= settings_.stillMs;
    }
    bool mine(world::EntityId id) const {
        if (!sites_.siteOf(id).empty()) return false;
        const auto b = behave_.find(id);
        // Recovery keeps a versioned normal record for viewers. It must not
        // permanently disqualify this walker from street simulation.
        return b == behave_.end() || (b->second.state == npcb::normal && b->second.behaviour == npcb::wander &&
                                      director_.spawned(id));
    }
    // ---- Site people who fell through a floor their owner's game had not streamed in yet (0.2.46) ---------------------
    /// A placed person nobody touched died, or lies below their floor: a new one on the same spot at once, with a new id.
    /// A shop is not closed for that. Three times a minute; then what happens to them counts.
    bool putBack(world::EntityId id, const char *why) {
        const auto *n = sites_.placement(id);
        if (!n || (n->behaviour != npcb::stand && n->behaviour != npcb::scenario)) return false;
        const auto site = sites_.siteOf(id);
        auto &times = putBack_[site];
        std::erase_if(times, [&](std::int64_t t) { return nowMs_ - t >= 60000; });
        if (times.size() >= 3) return false;
        world::SiteStep ss;
        const auto now = sites_.replace(id, registry_, candidates_, nowMs_, ss);
        if (!now) return false;
        times.push_back(nowMs_);
        for (const auto &sp : ss.spawned) {
            adopt(sp.id);
            behave_[sp.id] = {sp.behaviour, npcb::normal, sp.arg, 0, 0, 1};
        }
        pendingOwners_.insert(pendingOwners_.end(), ss.owners.begin(), ss.owners.end());
        pendingDestroyed_.insert(pendingDestroyed_.end(), ss.destroyed.begin(), ss.destroyed.end());
        combat_.forget(id);
        stray_.erase(id);
        ++spawnedTotal, ++putBackTotal;
        std::cout << "{\"event\":\"npc_put_back\",\"site\":\"" << site << "\",\"entity\":" << wireId(id) << ",\"new\":" << wireId(now)
                  << ",\"reason\":\"" << why << "\"}\n";
        return true;
    }
    /// More than 3 m under or over their spot for 5 s, calm and untouched (their game puts them back itself in 2 s).
    void strayStep() {
        std::vector<world::EntityId> gone;
        for (const auto &s : sites_.list())
            for (const auto id : s.npcs) {
                const auto *n = sites_.placement(id);
                const auto *e = registry_.find(id);
                const auto b = behave_.find(id);
                if (!n || !e || std::abs(e->sample.position.z - n->at.z) <= 3.f || (b != behave_.end() && b->second.state != npcb::normal) ||
                    combat_.fought(id, nowMs_)) {
                    stray_.erase(id);
                    continue;
                }
                const auto since = stray_.try_emplace(id, nowMs_).first->second;
                if (nowMs_ - since >= 5000) gone.push_back(id);
            }
        for (const auto id : gone) putBack(id, "fell");
        std::erase_if(stray_, [this](const auto &x) { return !registry_.find(x.first); });
    }
    std::map<std::string, std::vector<std::int64_t>> putBack_;
    std::map<world::EntityId, std::int64_t> stray_;
    void adopt(world::EntityId id) {
        wire_[id] = allocate_();
        reverse_[wire_[id]] = id;
    }
    void destroyed(world::EntityId id, std::vector<Out> &out, const char *reason = "removed") {
        const Id w = wireId(id);
        if (!w) return;
        if (const auto at = lastSeen_.find(id); at != lastSeen_.end()) {
            // No dead zone: a removal near a player that sees it (not one arriving: its screen is dark) is logged.
            for (const auto &p : playersAt_) {
                if (p.arriving || p.instance != at->second.instance) continue;
                const auto v = viewers_.find(p.session);
                if (v == viewers_.end() || !v->second.generations.count(id)) continue;
                if (const float d = world::distance(p.at, at->second.at); d <= nearReleaseM) noteNear(p.session, id, reason, d, at->second.car);
            }
            lastSeen_.erase(at);
        }
        for (auto &[session, v] : viewers_) {
            v.behaviourSent.erase(id);
            if (auto g = v.generations.find(id); g != v.generations.end()) {
                Message m{Kind::destroy};
                m.session = session;
                m.entity = w;
                m.generation = g->second;
                out.push_back({session, m});
                v.generations.erase(g);
                v.scope.visible.erase(id);
            }
        }
        behave_.erase(id);
        motion_.forget(id);
        policeCars_.erase(id);
        drivers_.forget(id);
        combat_.forget(id);
        lastShown_.erase(id);
        adopted_.erase(id);
        sampledAt_.erase(id);
        sampledBy_.erase(id);
        firstSampled_.erase(id);
        learnedAt_.erase(id);
        reverse_.erase(w);
        wire_.erase(id);
        ++destroyedTotal;
    }
    /// A state every game applies (tag 18), as npcs.set_state does.
    void setState(world::EntityId id, std::uint8_t st) {
        const bool pedestrian = mine(id);
        auto &b = behave_[id];
        if (!b.version) b = {std::uint8_t(pedestrian ? npcb::wander : npcb::none), npcb::normal, 0, 0, 0, 0};
        if (b.state != st) b.state = st, ++b.version;
    }
    /// Adopted clerks go when their robber left, went far, or after clerkMaxMs (and when the robbery ends: npcRelease or
    /// online.robberies through npcs.remove).
    void retireClerks(std::int64_t nowMs, std::vector<Out> &out) {
        std::vector<world::EntityId> gone;
        for (const auto &[id, c] : adopted_) {
            const auto *e = registry_.find(id);
            if (!e) { gone.push_back(id); continue; }
            const auto pl = players_.find(c.session);
            const bool away = e->owner != c.session || pl == players_.end() || !pl->second.active ||
                              instanceName(pl->second.instance) != e->instance ||
                              world::distance(pl->second.at, e->sample.position) > settings_.clerkLeaveM;
            if (away || nowMs - c.sinceMs >= settings_.clerkMaxMs) gone.push_back(id);
        }
        for (const auto id : gone) {
            registry_.destroy(id);
            destroyed(id, out);
            adopted_.erase(id);
        }
    }
    /// Crew dispatch notices (police.crew {crew, stars, dispatch_off}) to the capable players whose view changed.
    void crewNotices(const std::vector<Player> &players, std::int64_t nowMs, std::vector<Out> &out) {
        std::vector<world::CrewPlayer> list;
        for (const auto &p : players)
            list.push_back({p.session, p.entity, p.at.x, p.at.y, p.at.z, p.instance, p.active ? p.wanted : 0, p.crew && p.capable});
        const auto policeFor = [&](world::SessionId s) {
            const auto p = players_.find(s);
            return police_.enabled() && p != players_.end() && p->second.capable && p->second.peds && p->second.active &&
                   p->second.wanted > 0 && populated(p->second.instance);
        };
        for (const auto &[session, v] : crew_.step(list, nowMs, policeFor)) {
            std::string text = "{\"t\":\"event\",\"name\":\"police.crew\",\"script\":false,\"data\":{\"crew\":[";
            for (std::size_t i = 0; i < v.crew.size(); ++i) text += (i ? "," : "") + std::to_string(v.crew[i]);
            text += "],\"stars\":" + std::to_string(v.stars) + ",\"dispatch_off\":" + (v.dispatchOff ? "true" : "false") + "}}";
            Message m{Kind::notice};
            m.session = session;
            m.text = std::move(text);
            out.push_back({session, std::move(m)});
            ++crewNoticesSent;
        }
    }
    void attachBehaviour(Viewer &v, world::EntityId id, Message &m) const {
        auto b = behave_.find(id);
        if (b == behave_.end()) return;
        m.hasBehaviour = true;
        m.behaviour = {b->second.behaviour, b->second.state, b->second.arg, b->second.link, b->second.target};
        v.behaviourSent[id] = b->second.version;
    }
    /// The owner's intent byte (tag 14): the behaviour, or wander for the shared pedestrians.
    std::uint8_t intentOf(world::EntityId id) const {
        auto b = behave_.find(id);
        return b == behave_.end() || b->second.behaviour == npcb::none ? std::uint8_t(npcb::wander) : b->second.behaviour;
    }

    static constexpr std::uint32_t vehicleKinds = 1u << std::size_t(world::Kind::npcVehicle) | 1u << std::size_t(world::Kind::parkedVehicle) |
                                                  1u << std::size_t(world::Kind::playerVehicle) | 1u << std::size_t(world::Kind::streetVehicle) |
                                                  1u << std::size_t(world::Kind::policeVehicle);
    struct Seen {
        world::Vec3 at;
        std::string instance;
    };
    std::map<Id, Seen> positions_;  ///< traffic-capable players' positions this tick (claim range)

    static world::RegistryConfig registryConfig(const PopulationSettings &s) {
        world::RegistryConfig c;
        c.ownerRadius = s.ownerRadius;
        c.maxOwned = s.maxOwned;
        c.maxOwnedPeds = s.maxOwnedPeds;
        c.maxOwnedVehicles = s.maxOwnedVehicles;
        // Persistence: a game runs the people around it (given within the view, let go just beyond it), so the ones it
        // left behind wait as dormant records instead of filling its 32 slots (and being recycled to make room).
        if (s.persistent) {
            c.leaseMovingMs = 3500;
            c.pedOwnerRadius = std::min(c.ownerRadius, pedLeave(s) - 15.f);
            c.pedMigrateFar = pedLeave(s) + 2.f;
            c.vehicleGrantRadius = s.carGrantM;  // farther out the server drives it (moveUnrun)
            c.migrateFar = (s.carGrantM > 0.f ? std::min(s.carGrantM + 15.f, c.ownerRadius) : c.ownerRadius) + 15.f;  // cars: a game drives the ones around it, not the ones it left behind
        }
        // Police officers ride in their cars: an officer's samples move at car speed.
        c.maxSpeed[std::size_t(world::Kind::policePed)] = c.maxSpeed[std::size_t(world::Kind::policeVehicle)];
        return c;
    }
    static world::PopulationConfig directorConfig(const PopulationSettings &s) {
        auto c = s.director;
        c.enabled = s.enabled && s.pedestrians;
        // 0.2.43 churn fix: never more people around a player than its game is sent (viewerPeds less viewHeadroom for a
        // wanted player's first officers), counted out to the people's interest leave radius.
        if (s.viewerPeds && !c.viewCap) c.viewCap = s.viewerPeds > viewHeadroom + 1 ? s.viewerPeds - viewHeadroom : s.viewerPeds;
        c.viewRadius = pedLeave(s);
        // No dead zone: a person nobody is near goes only beyond what any game is shown of it.
        c.despawnRadius = std::max(c.despawnRadius, pedLeave(s) + 10.f);
        if (s.persistent) {
            c.persistent = true;
            c.maxKept = s.maxKeptPeds;
            c.fillRadius = s.fillPedsM;
            c.fillMin = pedLeave(s) + 10.f;
            c.fillArea = pedLeave(s);
        }
        for (const auto &site : s.sites)
            if (!site.ambientModels.empty()) c.zones.push_back({site.instance, site.center, site.radius, site.ambientModels});
        return c;
    }

    static world::TrafficConfig trafficConfig(const PopulationSettings &s) {
        auto t = s.traffic;
        if (s.persistent) {
            t.persistent = true;
            t.maxKept = s.maxKeptCars;
            t.fillRadius = s.fillCarsM;
            // Out of every game's view: moving cars beyond the owner radius and the view (interest leave), parked ones
            // beyond theirs.
            t.fillMin = std::max(s.ownerRadius, carLeave(s)) + 10.f;
            t.parkedFillMin = 180.f;
            t.fillArea = carLeave(s);  // npcVehicle interest leave radius
            t.parkedFillArea = 170.f;  // parkedVehicle interest leave radius
        }
        return t;
    }

    Message record(Kind kind, Id session, world::EntityId id, Id generation) const {
        Message m{kind};
        m.session = session;
        m.entity = wireId(id);
        m.generation = generation;
        return m;
    }
    /// `nowMs` (a pose record): the sample carried on to the tick's time; 0: as it is.
    static void place(Message &m, const world::Entity &e, std::int64_t nowMs = 0) {
        const auto at = world::relayedSample(e, nowMs).position;
        m.position.x = at.x;
        m.position.y = at.y;
        m.position.z = at.z;
        m.position.heading = e.sample.heading;
        if (world::isVehicle(e.kind)) {  // tag 5: attitude and velocity (viewers steer their copy with it)
            m.hasVehicle = true;
            m.vehicle.motion = {std::clamp(e.sample.pitch, -180.f, 180.f), std::clamp(e.sample.roll, -180.f, 180.f),
                                e.sample.velocity.x, e.sample.velocity.y, e.sample.velocity.z, 0.f};
            if (!valid(m.vehicle.motion)) m.vehicle.motion = {};
        }
    }
    /// Tag 13 kinds: 5 pedestrian / site NPC, 6 NPC car (police cars too: traffic's car path), 7 parked car, 8 police officer.
    static std::uint8_t wireKind(world::Kind k) {
        switch (k) {
        case world::Kind::npcVehicle: case world::Kind::policeVehicle: return entityNpcVehicle;
        case world::Kind::parkedVehicle: return entityParkedVehicle;
        case world::Kind::policePed: return entityPolicePed;
        default: return entityPed;
        }
    }
    /// Tag 13: kind 5 NPC pedestrian, 6 police officer, 7 police car (WorldEntityV1 kinds; the registry's Kind values);
    /// 9 a robbery clerk the robber's game adopted (shared world v1).
    EntityIdentity identity(const world::Entity &e) const {
        return {adopted_.count(e.id) ? entityAdoptedPed : wireKind(e.kind), e.model, std::uint32_t(e.look), e.generation};
    }
    /// Tag 14 for the owner: pedestrians wander; NPC cars drive_wander unless a player entered it; parked cars none.
    Ownership ownership(const world::Entity &e) const {
        Ownership o{e.grant, 1, intentOf(e.id)};
        if (e.kind == world::Kind::policeVehicle) {
            o.intent = intentDriveChase;  // its driving officer chases the owner's own player (the wanted one)
        } else if (e.kind == world::Kind::npcVehicle) {
            const auto *d = traffic_.dress(e.id);
            if (e.scripted) o.intent = d && !d->entered ? intentDriveOrder : 0;
            else if (d && !d->entered) o.intent = intentDriveWander, o.cruise = d->cruise, o.style = d->style;
            else o.intent = 0;
        } else if (e.kind == world::Kind::parkedVehicle) {
            o.intent = 0;
        }
        return o;
    }
    /// carUpdate (paint and state) of `e` to every viewer that has it, but `except`.
    void carUpdate(const world::Entity &e, Id except, std::vector<Out> &out) const {
        const auto *d = traffic_.dress(e.id);
        const auto pc = policeCars_.find(e.id);
        if (!d && pc == policeCars_.end()) return;
        for (const auto &[session, v] : viewers_) {
            if (session == except) continue;
            auto g = v.generations.find(e.id);
            if (g == v.generations.end()) continue;
            Message m = record(Kind::carUpdate, session, e.id, g->second);
            m.status = d && d->jacked ? carJacked : 0;
            m.text = d ? d->look : policeLook(pc->second.look);
            out.push_back({session, m});
        }
    }
    /// A police car's look on every screen: its first owner's paint and the siren on (vlook::sirenSlot; 0.2.43 fix: the
    /// siren was only on the owner's screen, where the chasing driver switched it on).
    static std::string policeLook(const std::string &paint) {
        auto look = vlook::parse(paint);
        if (!look) look = vlook::Look{};
        vlook::put(*look, vlook::sirenSlot, 1);
        return vlook::format(*look);
    }
    void dress(Message &m, const world::Entity &e) const {
        if (!world::isVehicle(e.kind)) return;
        const auto *d = traffic_.dress(e.id);
        m.hasDress = true;
        if (d) m.dress = {d->driverModel, d->driverOutfit, d->look};
        else if (auto pc = policeCars_.find(e.id); pc != policeCars_.end())
            m.dress = {pc->second.driverModel, pc->second.driverOutfit, policeLook(pc->second.look)};
    }

    void enter(Id session, Viewer &v, const world::Entity &e, std::vector<Out> &out) {
        if (settings_.persistent && e.kind == world::Kind::npcPed) lastShown_[e.id] = nowMs_;
        const Id gen = v.generations[e.id] = ++v.nextGeneration;
        Message m = record(Kind::enter, session, e.id, gen);
        place(m, e);
        m.hasIdentity = true;
        m.identity = identity(e);
        dress(m, e);
        if (e.owner == session) {
            m.hasOwnership = true;
            m.ownership = ownership(e);
        }
        attachOrder(e, m);
        v.behaviourSent.erase(e.id);
        attachBehaviour(v, e.id, m);
        out.push_back({session, m});
        if (const auto *d = traffic_.dress(e.id); d && d->jacked) {  // a jacked car's state follows its enter
            Message u = record(Kind::carUpdate, session, e.id, gen);
            u.status = carJacked;
            u.text = d->look;
            out.push_back({session, u});
        }
    }

    // ---- People who drive for a script (server/npc_drivers.hpp).
    /// Whether `session`'s game may run `e` at all: a script's car only one that knows them.
    bool mayRun(Id session, const world::Entity &e) const {
        const auto p = players_.find(session);
        if (p == players_.end()) return false;
        return e.scripted ? p->second.drivers : world::isVehicle(e.kind) ? p->second.traffic : p->second.peds;
    }
    void attachOrder(const world::Entity &e, Message &m) const {
        if (!e.scripted) return;
        m.hasDriveOrder = true;
        m.driveOrder = drivers_.wire(e.id);
    }
    void driversStep(std::int64_t nowMs) {
        for (const auto id : drivers_.step(registry_, [&](world::SessionId s, const std::string &instance) -> std::optional<world::Vec3> {
                 const auto p = players_.find(s);
                 if (p == players_.end() || !p->second.inWorld || instanceName(p->second.instance) != instance) return std::nullopt;
                 return p->second.at;
             }, nowMs))
            reordered_.insert(id);
    }
    /// New orders to the games that run the cars: `own` with the grant they have (one still to be sent has it on its enter).
    void ordersOut(std::vector<Out> &out) {
        for (const auto id : reordered_) {
            const auto *e = registry_.find(id);
            const auto v = e && e->owner ? viewers_.find(e->owner) : viewers_.end();
            if (v == viewers_.end()) continue;
            const auto g = v->second.generations.find(id);
            if (g == v->second.generations.end()) continue;
            Message m = record(Kind::own, e->owner, id, g->second);
            m.hasOwnership = true;
            m.ownership = ownership(*e);
            attachOrder(*e, m);
            out.push_back({e->owner, m});
        }
        reordered_.clear();
    }
    /// What the script asked for as an order; `error` when it makes no sense.
    std::optional<world::DriverOrder> driverOrder(const DriveRequest &q, std::string &error) const {
        world::DriverOrder o;
        o.style = drive::byName(q.style);
        if (o.style == drive::styleCount) return error = "style is careful, normal, fast or reckless", std::nullopt;
        o.speed = q.speed == 0.f ? drive::info(o.style).speed : q.speed;
        if (!(o.speed >= drive::minSpeed && o.speed <= drive::maxSpeed)) return error = "speed is 1 to 60 (m/s)", std::nullopt;
        if (!(q.arriveM >= 5.f && q.arriveM <= 200.f)) return error = "arrive_m is 5 to 200", std::nullopt;
        o.arriveM = q.arriveM;
        o.at = {q.x, q.y, q.z};
        if (q.order == "stop") o.kind = world::DriverOrder::stop;
        else if (q.order == "to") o.kind = world::DriverOrder::to;
        else if (q.order == "wander") o.kind = world::DriverOrder::wander;
        else if (q.order == "flee") {
            o.kind = world::DriverOrder::flee;
            if (q.from) {
                const auto p = players_.find(q.from);
                if (p == players_.end() || !p->second.inWorld) return error = "no such player to flee from", std::nullopt;
                o.from = q.from, o.at = p->second.at;
            }
        } else return error = "order is to, wander, flee or stop", std::nullopt;
        return o;
    }

    std::optional<Body> throwable(const world::Entity &e) const {
        const bool car = e.kind == world::Kind::npcVehicle || e.kind == world::Kind::parkedVehicle;
        if (!car && (e.kind != world::Kind::npcPed || !director_.spawned(e.id) || adopted_.count(e.id) || combat_.dead(e.id))) return std::nullopt;
        const auto wire = wireId(e.id);
        if (car && (taken_.count(e.id) || std::any_of(players_.begin(), players_.end(), [&](const auto &p) { return uses(p.second, wire); }))) return std::nullopt;
        const auto &s = e.sample;
        return Body{wire, car, s.position.x, s.position.y, s.position.z, s.velocity.x, s.velocity.y, s.velocity.z,
                    e.instance == "world" ? std::string{} : e.instance, e.owner};
    }
    void ownerChange(const world::OwnerChange &c, std::vector<Out> &out) {
        ++ownerChanges;
        ++changesByReason[std::size_t(c.reason)];
        const auto *e = registry_.find(c.entity);
        if (!e) return;
        if (c.from)
            if (auto v = viewers_.find(c.from); v != viewers_.end())
                if (auto g = v->second.generations.find(c.entity); g != v->second.generations.end()) {
                    Message m = record(Kind::own, c.from, c.entity, g->second);
                    m.hasOwnership = true;
                    m.ownership = {c.grant - 1 ? c.grant - 1 : 1, 0, 0, 0.f, 0};
                    out.push_back({c.from, m});
                }
        // The director can make room after a wake in the same step. Keep
        // the revocation above, but never send the final owner's grant to
        // a superseded recipient, even if the owner cycled back.
        if (c.to && !c.grantsCurrentOwner(*e)) {
            ++supersededGrants;
            return;
        }
        if (c.to)
            if (auto v = viewers_.find(c.to); v != viewers_.end())
                if (auto g = v->second.generations.find(c.entity); g != v->second.generations.end()) {
                    Message m = record(Kind::own, c.to, c.entity, g->second);
                    place(m, *e);
                    m.position = {};
                    m.hasVehicle = false;
                    m.hasIdentity = true;
                    m.identity = identity(*e);
                    dress(m, *e);
                    m.hasOwnership = true;
                    m.ownership = ownership(*e);
                    attachOrder(*e, m);
                    attachBehaviour(v->second, c.entity, m);
                    // Shared world v1: the new owner's game turns the copy it shows into the owned one in place, from the
                    // last accepted sample (tag 254), instead of creating it again.
                    if (const auto pl = players_.find(c.to); pl != players_.end() && pl->second.handover) {
                        const auto &s = e->sample;
                        m.hasHandover = true;
                        m.handover = {s.position.x, s.position.y, s.position.z, s.heading, s.velocity.x, s.velocity.y, s.velocity.z};
                    }
                    out.push_back({c.to, m});
                }
        // A new owner that does not see it yet gets the enter (with tag 14) from tick()'s owned pass.
    }

    PopulationSettings settings_;
    world::Registry registry_;
    world::PopulationDirector director_;
    world::TrafficDirector traffic_;
    world::SiteDirector sites_;
    world::PoliceDirector police_;
    world::NpcCombat combat_;
    world::CrewDispatch crew_;
    std::map<Id, Id> sessionOfEntity_;  ///< player entity -> session, this tick
    std::map<Id, Player> players_;      ///< session -> this tick's player
    struct Clerk {
        std::uint32_t site{};
        Id session{};
        std::int64_t sinceMs{};
    };
    std::map<world::EntityId, Clerk> adopted_;  ///< robbery clerks adopted by their robber's game
    std::map<world::EntityId, Behave> behave_;
    struct PoliceCar {
        std::uint64_t driverModel{};  ///< the driving officer
        std::uint32_t driverOutfit{};
        std::string look;             ///< canonical paint from its first owner's read ("" none yet)
    };
    std::map<world::EntityId, PoliceCar> policeCars_;
    world::DriverDirector drivers_;              ///< scripts' drivers
    std::set<world::EntityId> reordered_;        ///< ...whose game must hear a new order
    std::mt19937_64 driverLooks_{std::random_device{}()};
    std::vector<Id> arrests_;
    std::vector<world::Candidate> candidates_;
    std::int64_t nowMs_{};
    std::vector<world::EntityId> pendingDestroyed_;
    std::vector<world::OwnerChange> pendingOwners_;
    static float pedLeave(const PopulationSettings &s) { return s.pedViewM > 0.f ? s.pedViewM : 150.f; }  ///< NPC people's view
    static float carLeave(const PopulationSettings &s) { return s.carViewM > 0.f ? s.carViewM : 250.f; }  ///< NPC cars' view
    static constexpr std::int64_t crowdForgetMs = 20000;  ///< a person seen earlier is surplus once unseen this long
    static constexpr std::size_t viewHeadroom = 2;    ///< view slots the director leaves free (police, a clerk)
    /// 0.2.43 fix: a full street per player (game channels: 64 pedestrians incl. police, 48 cars incl. parked).
    static world::InterestConfig interestConfig(const PopulationSettings &s) {
        world::InterestConfig c;
        c.perKind[std::size_t(world::Kind::npcPed)] = {pedLeave(s) - 20.f, pedLeave(s), 64};  // 0.2.43.1: was 40; the per-viewer cut (viewer_peds, 20 m for one shown) decides, so the nearest-40 edge no longer takes near people off screens
        c.perKind[std::size_t(world::Kind::npcVehicle)] = {carLeave(s) - 30.f, carLeave(s), 32};  // world-sync fix: viewerCars decides (was 24)
        c.perKind[std::size_t(world::Kind::parkedVehicle)] = {150, 170, 20};
        // Persistent views rank retained cars and occupied seats together below.
        // A smaller preliminary top-K was dropping cars at 45 m before that
        // ranking could protect them. This does not change the transmitted cap.
        // The same for people: one a game shows nearby is never dropped for one it does not show yet.
        if (s.persistent && s.viewerPeds && s.steadyCrowd) c.perKind[std::size_t(world::Kind::npcPed)].retainShownWithin = nearReleaseM;
        if (s.persistent && s.viewerCars) {
            for (auto kind : {world::Kind::npcVehicle, world::Kind::parkedVehicle}) {
                auto &interest = c.perKind[std::size_t(kind)];
                interest.topK = std::max(interest.topK, std::size_t(s.viewerCars));
                interest.retainShownWithin = nearReleaseM;
            }
        }
        return c;
    }
    world::Interest interest_{interestConfig(settings_)};
    /// 0.2.43 world-sync fix: 2000 bytes a tick per player for the NPCs' poses (40 KB/s at 20 Hz; was 1300): 32 people
    /// reported at 10 Hz and 32 cars at 10 Hz fit with police and a crowd, so none waits a tick for its turn.
    static world::SchedulerConfig schedulerConfig() {
        world::SchedulerConfig c;
        c.budgetBytes = 2000;
        return c;
    }
    world::Scheduler scheduler_{schedulerConfig()};
    struct Still {
        world::Vec3 at{};
        float heading{};
        std::string instance;
        std::int64_t sinceMs{};
    };
    std::map<Id, Still> still_;  ///< since when each player has not moved or turned
    world::Season season_;  ///< what people wear now (server/winter_looks.hpp)
    std::function<Id()> allocate_;
    std::map<Id, Viewer> viewers_;
    std::map<world::EntityId, Id> wire_;
    std::map<Id, world::EntityId> reverse_;
};

}  // namespace sixm
