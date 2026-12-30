#pragma once
// Shared world (0.2.43): one server registry of every shared
// thing in the world (players, cars, NPCs, parked cars, police, pickups), each with a server id that is never reused,
// a spawn generation and an owner: the session whose game simulates it. Every other game draws a replica. The owner
// changes by claim (the player touches it: enters, rams, aims), by distance (with hysteresis), when the owner goes
// silent (lease) or leaves; with nobody eligible it goes dormant (held at its last pose by the server).
//
// Pure logic, no wire and no clock of its own (callers pass milliseconds), so the rules are tested headless
// (tests/entity_registry.cpp). The wire (enter/pose/own/release records) and the population director use it.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace sixm::world {

using EntityId = std::uint64_t;
using SessionId = std::uint64_t;

struct Vec3 {
    float x{}, y{}, z{};
};
inline bool beyondXY(Vec3 a, Vec3 b, float radius) {
    // Conservative broad phase only. Keep the exact 3D and camera tests at the boundary.
    return std::abs(a.x - b.x) > radius || std::abs(a.y - b.y) > radius;
}
// A double can square any finite float delta without overflow or underflow.
// Avoid scaled hypot in the inner spatial scans.
inline float distance(Vec3 a, Vec3 b) {
    const double x = double(a.x) - b.x, y = double(a.y) - b.y, z = double(a.z) - b.z;
    return float(std::sqrt(x*x + y*y + z*z));
}
inline float speedOf(Vec3 v) { return std::hypot(v.x, v.y, v.z); }

enum class Kind : std::uint8_t {
    playerPed, playerVehicle, streetVehicle, parkedVehicle, npcVehicle, npcPed, policePed, policeVehicle, pickup, object,
    count
};
inline constexpr std::size_t kindCount = std::size_t(Kind::count);
inline bool isVehicle(Kind k) {
    return k == Kind::playerVehicle || k == Kind::streetVehicle || k == Kind::parkedVehicle || k == Kind::npcVehicle ||
           k == Kind::policeVehicle;
}

/// Who may own an entity.
enum class Policy : std::uint8_t {
    playerBound,  ///< a player's own ped: its player, always
    driver,       ///< the session in the driver's seat (set by the seat logic); never moved by distance
    nearest,      ///< nearest eligible player, claims first (NPCs, traffic)
    sticky,       ///< stays with its owner until that owner leaves (police of a wanted player)
    none,         ///< server state only (pickups, objects)
    parked,       ///< dormant (server-held) until a player claims it (enters, hits it); then the claimer's until it
                  ///< leaves or goes silent, when it goes dormant again where it was left (parked cars)
};
/// Policies whose entity goes dormant (not to the nearest player) when its owner leaves or goes silent.
/// Sticky (police): held for its director to retire, never handed to another player.
inline bool dormantWithoutOwner(Policy p) { return p == Policy::driver || p == Policy::parked || p == Policy::sticky; }

/// Where an entity is and how it moves, as its owner last reported it.
struct Sample {
    Vec3 position{};
    float heading{};  ///< as the wire carries it (server frame degrees for population entities)
    Vec3 velocity{};  ///< m/s
    float pitch{}, roll{};  ///< degrees, vehicles only (traffic owners report them)
};

struct Entity {
    EntityId id{};
    std::uint32_t generation{1};  ///< bumps on re-creation (a viewer with an older one re-creates)
    Kind kind{};
    Policy policy{};
    std::uint64_t model{};  ///< catalogue model key
    std::uint64_t look{};   ///< appearance key (ped outfit index, vehicle paint record id)
    Sample sample{};
    std::string instance;
    SessionId owner{};   ///< 0: dormant / server-held
    std::uint64_t grant{};  ///< bumps on every owner change; samples naming an older grant are refused
    std::uint64_t poseVersion{}, stateVersion{};
    // A new owner needs the entity to generate its first sample. Other games
    // can start from a server-held pose or any previously accepted sample.
    bool poseReadyFor(SessionId viewer) const { return !owner || owner == viewer || poseVersion != 0; }
    std::int64_t sampledMs{};   ///< last accepted owner sample (or creation)
    std::int64_t migratedMs{};  ///< last owner change
    SessionId claimedBy{};
    std::int64_t claimedMs{};
    bool scripted{};  ///< a script's driven car (server/npc_drivers.hpp): only games that know those run or see it
    std::int64_t holdMs{};  ///< how long the last claim holds (0: RegistryConfig::claimHoldMs); a fought NPC longer
    bool dormant{};
    /// 0.2.43 world-sync fix: an accepted sample came since the last owner change. Until then the owner's game is still
    /// creating it (its report says created 0, the client sends nothing), so the lease is leaseCreateMs.
    bool sampled{};
    /// 0.2.43 world-sync fix: the owner that last lost it by silence, not given it again until stalledUntil (the dormant ->
    /// same owner -> dormant bounce of a two-client test: 415 car re-grants to the same game).
    SessionId betterOwner{};
    std::int64_t betterSinceMs{};
    SessionId stalled{};
    std::int64_t stalledUntil{};
    // Room pressure or missed creation leases can rotate grants. Remember
    // each rejection independently, without blocking an explicit player claim.
    std::vector<std::pair<SessionId, std::int64_t>> retryAfter;
    void deferOwner(SessionId session, std::int64_t now, std::int64_t duration) {
        std::erase_if(retryAfter, [&](const auto &r) { return r.second <= now || r.first == session; });
        if (retryAfter.size() >= 64) retryAfter.erase(retryAfter.begin());
        retryAfter.emplace_back(session, now + duration);
    }
};

/// A player who could own entities, this tick.
struct Candidate {
    SessionId session{};
    Vec3 position{};
    std::string instance;
    float rttMs{};
    bool active{true};  ///< has a character, not loading, not paused
    bool vehicles{true};  ///< may own vehicle kinds (negotiated the traffic capability)
    float heading{};    ///< server frame degrees, clockwise from +y (camera cone of the population directors)
    bool peds{true};    ///< may own pedestrians (negotiated the population capability)
    bool drivers{};     ///< may own scripts' driven cars (negotiated the npc driver capability)
    float speed{};      ///< m/s (0.2.43 world-sync fix: the directors spawn ahead of a moving player)
    /// 0.2.43 teleport prewarm: the player is arriving in a new area (a teleport, a respawn, the join): its area is filled
    /// at once (PopulationConfig/TrafficConfig arrival*), near spots included.
    bool arriving{};
    /// ...and its game holds the screen dark meanwhile (prewarmCapability): its own view does not count for the spawn
    /// rules (it sees nothing pop in). An old client's arrival keeps every view rule.
    bool curtain{};
    bool dark() const { return arriving && curtain; }
    /// It has not moved or turned for a while: the game's idle camera may circle it, and a camera is never reported
    /// (`heading` is the character's). Nothing new appears near it, whatever the direction: no car within
    /// aroundM, nobody within aroundPedM. That one is nearer so that spawn_max_m = 70 (modes/online.toml) leaves a ring
    /// of 20 m to fill the street from.
    bool looksAround{};
    /// How near `at` is for the spawn rules. While the screen is dark a menu still holds the player over the place, so
    /// only the ground counts: a height would let someone be put right where they come down.
    float nearness(Vec3 at) const {
        return dark() ? std::hypot(at.x - position.x, at.y - position.y) : distance(position, at);
    }
    static constexpr float aroundM = 80.f, aroundPedM = 50.f;
};

struct RegistryConfig {
    float ownerRadius = 150.f;        ///< an owner must be this close (eligibility)
    float migrateFar = 250.f;         ///< owner further than this: migrate
    float migrateNear = 120.f;        ///< owner further than this and...
    float migrateRatio = 1.5f;        ///< ...this many times further than the best candidate: migrate
    std::int64_t migrateGapMs = 3000; ///< between two distance migrations of one entity
    /// 0.2.43 world-sync fix (two-client test 2026-12-18: 504 car and 117 pedestrian re-grants, most to the same
    /// game): 750 / 2000 ms was shorter than a 6-25 fps game's hitches and than its creation queue, so a car or person
    /// lost its owner while that game was still creating or showing it, went dormant and came back (each time a release
    /// and a re-creation on the owner's screen). An owner that really left loses everything at once (`left`).
    std::int64_t leaseMovingMs = 2500; ///< an owner silent this long on a moving entity loses it
    std::int64_t leaseIdleMs = 4000;   ///< ...on a still one
    std::int64_t leaseCreateMs = 10000; ///< ...on one it has not sampled since it got it (the game creates it meanwhile)
    std::int64_t stallMs = 5000;        ///< an owner that lost an entity by silence is not given it again this long
    std::int64_t claimHoldMs = 2000;  ///< a claim blocks other claims and distance migration this long
    std::size_t maxOwned = 40;        ///< per session
    /// Per session and class (0.2.43 fix): what one game can run and report (OwnedReportV1 / OwnedVehiclesReportV1 hold
    /// 32 each); beyond it the next nearest player runs the entity, or it is not spawned.
    std::size_t maxOwnedPeds = 1000, maxOwnedVehicles = 1000;
    float maxRttMs = 250.f;
    /// 0.2.43 persistence (2026-12-18): people (every non-vehicle kind) are run
    /// by a game only near its player: given within pedOwnerRadius, let go (dormant, kept as a record where they are)
    /// beyond pedMigrateFar, so a game's slots hold the people around it, not the ones it walked or drove away from.
    /// 0: ownerRadius / migrateFar, as vehicles.
    float pedOwnerRadius = 0.f;
    float pedMigrateFar = 0.f;
    /// A vehicle goes to a game only within this distance of its player (0: ownerRadius). A game can create a car only
    /// where its ground is streamed, about 150 m: one granted at 160-200 m was created in time 17 times of 100, stood
    /// still for the whole creation lease and went back. The owner keeps it out to migrateFar. Only for a world that moves
    /// what no game runs (persistent), or a car beyond it would stand.
    float vehicleGrantRadius = 0.f;
    /// A script's driven car: given within this of a player, kept out to that. Its game can only make it where the ground is
    /// there (about 150 m), and nothing moves it without a game, so it is kept longer than street cars, which others replace.
    float scriptedGrantRadius = 140.f, scriptedFar = 200.f;
    /// Fastest believable speed per kind (m/s): a sample implying more is refused (the next pose carries a correction).
    float maxSpeed[kindCount] = {12.f, 160.f, 160.f, 70.f, 70.f, 12.f, 12.f, 90.f, 0.f, 0.f};
};

enum class OwnerReason : std::uint8_t { spawn, claim, distance, lease, left, dormant, assigned, room, arrival, wake, radius, count };

/// One ownership change, for the wire: the new owner gets `own` (with the baseline sample), the old one `release`.
struct OwnerChange {
    EntityId entity{};
    SessionId from{}, to{};
    std::uint64_t grant{};
    OwnerReason reason{};
    bool grantsCurrentOwner(const Entity &e) const {
        return to && entity == e.id && to == e.owner && grant == e.grant;
    }
};

enum class SampleResult : std::uint8_t { accepted, unknown, notOwner, staleGrant, tooFast };

class Registry {
  public:
    explicit Registry(RegistryConfig config = {}) : cfg_(config) {}
    const RegistryConfig &config() const { return cfg_; }

    // A dormant entity can only wake on a game that admitted it in the previous
    // interest pass. A full viewer refusing it cannot pass it to another full viewer.
    void beginAdmissionSnapshot() {
        restrictTransfers_ = true;
        admitted_.clear();
    }
    void admit(EntityId id, SessionId session) { admitted_[id].push_back(session); }
    void withdraw(EntityId id, SessionId session) {
        if (auto it = admitted_.find(id); it != admitted_.end()) std::erase(it->second, session);
    }

    // One incremental grid shared by the director and interest queries. Candidates
    // include the edges of intersecting cells. Callers apply their own exact radii.
    template<class Visit>
    void nearby(const std::string &instance, Vec3 at, float radius, Visit visit) const {
        if (!std::isfinite(radius) || radius > 4096.f) {
            for (const auto &[id, e] : entities_) if (e.instance == instance) visit(e);
            return;
        }
        // Only the cells the radius reaches. It was always at least the 3 x 3 cells round `at` (192 m x 192 m): the few
        // metres in front of each walker (WorldMotion) read hundreds of entities, half of a full live server's tick.
        // Those few metres have a grid of their own (8 m cells): where people crowd, one 64 m cell holds a thousand of them.
        const float reach = std::max(radius, 0.f), size = reach <= fineReach ? fineSize : cellSize;
        const auto &cells = reach <= fineReach ? fine_ : cells_;
        const auto [x0, y0] = coordinates({at.x - reach, at.y - reach, 0.f}, size);
        const auto [x1, y1] = coordinates({at.x + reach, at.y + reach, 0.f}, size);
        for (int x = x0; x <= x1; ++x)
            for (int y = y0; y <= y1; ++y) {
                auto it = cells.find(pack(x, y));
                if (it == cells.end()) continue;
                for (const auto id : it->second)
                    if (const auto *e = find(id); e && e->instance == instance) visit(*e);
            }
    }

    /// A new entity. `owner` 0 with Policy::nearest picks the nearest eligible candidate (dormant when none).
    EntityId create(Kind kind, Policy policy, std::uint64_t model, std::uint64_t look, const Sample &at,
                    const std::string &instance, SessionId owner, std::int64_t nowMs,
                    const std::vector<Candidate> &candidates = {}, std::vector<OwnerChange> *changes = nullptr, bool scripted = false) {
        Entity e;
        e.scripted = scripted;
        e.id = ++nextId_;
        e.kind = kind;
        e.policy = policy;
        e.model = model;
        e.look = look;
        e.sample = at;
        e.instance = instance;
        e.sampledMs = e.migratedMs = nowMs;
        if (!owner && policy == Policy::nearest) owner = best(e, candidates, 0);
        auto &slot = entities_[e.id] = e;
        cells_[cell(at.position)].push_back(slot.id);
        fine_[cell(at.position, fineSize)].push_back(slot.id);
        setOwner(slot, owner, nowMs, OwnerReason::spawn, changes);
        return e.id;
    }

    bool destroy(EntityId id) {
        auto it = entities_.find(id);
        if (it == entities_.end()) return false;
        if (it->second.owner) releaseOwner(it->second);
        removeCell(cells_, id, cell(it->second.sample.position)), removeCell(fine_, id, cell(it->second.sample.position, fineSize));
        entities_.erase(it);
        return true;
    }

    const Entity *find(EntityId id) const {
        auto it = entities_.find(id);
        return it == entities_.end() ? nullptr : &it->second;
    }
    const std::unordered_map<EntityId, Entity> &all() const { return entities_; }
    /// What `s` runs of one class (vehicles, or everything else).
    std::size_t ownedOfClass(SessionId s, bool vehicles) const {
        // 0.2.43 persistent world (64 players, thousands of entities): counted as owners change, not by a scan.
        auto it = classCount_.find(s);
        return it == classCount_.end() ? 0 : it->second[vehicles ? 1 : 0];
    }
    /// What `s` runs (nullptr: nothing).
    const std::set<EntityId> *ownedSet(SessionId s) const {
        auto it = owned_.find(s);
        return it == owned_.end() ? nullptr : &it->second;
    }
    std::size_t ownedBy(SessionId s) const {
        auto it = owned_.find(s);
        return it == owned_.end() ? 0 : it->second.size();
    }

    /// The seat logic (Policy::driver) or the caller hands an entity to a session (0: dormant).
    void assign(EntityId id, SessionId owner, std::int64_t nowMs, std::vector<OwnerChange> *changes = nullptr) {
        if (auto it = entities_.find(id); it != entities_.end() && it->second.owner != owner)
            setOwner(it->second, owner, nowMs, owner ? OwnerReason::assigned : OwnerReason::dormant, changes);
    }

    /// A sample from `session` for `id` naming `grant`. Accepted samples move the entity and renew the lease.
    SampleResult submit(SessionId session, EntityId id, std::uint64_t grant, const Sample &s, std::int64_t nowMs) {
        auto it = entities_.find(id);
        if (it == entities_.end()) return SampleResult::unknown;
        auto &e = it->second;
        if (e.owner != session) return SampleResult::notOwner;
        if (grant != e.grant) return SampleResult::staleGrant;
        const float dt = std::max<float>(float(nowMs - e.sampledMs) / 1000.f, .05f);
        const float limit = cfg_.maxSpeed[std::size_t(e.kind)];
        if (limit > 0.f && (distance(s.position, e.sample.position) > limit * dt + 2.f || speedOf(s.velocity) > limit * 1.25f))
            return SampleResult::tooFast;
        relocate(e, s.position);
        e.sample = s;
        e.sampledMs = nowMs;
        e.sampled = true;
        ++e.poseVersion;
        return SampleResult::accepted;
    }

    // Only for an accepted server relocation. Ordinary samples always pass through submit().
    bool relocateDriven(SessionId session, EntityId id, const Sample &at, std::int64_t nowMs) {
        auto it = entities_.find(id);
        if (it == entities_.end()) return false;
        auto &e = it->second;
        if (!session || e.owner != session || e.claimedBy != session || e.policy != Policy::nearest ||
            (e.kind != Kind::npcVehicle && e.kind != Kind::parkedVehicle)) return false;
        relocate(e, at.position);
        e.sample = at;
        e.sample.velocity = {};
        e.sampledMs = e.claimedMs = nowMs;
        e.sampled = true;
        ++e.poseVersion;
        return true;
    }

    /// A player touched an entity (entered, about to ram it, aimed at it): it becomes theirs at once, unless it is
    /// bound to a player or sticky, or another player claimed it within claimHoldMs (first claim wins).
    /// `holdMs`: how long this claim holds (0: claimHoldMs); shared NPC combat holds a fought NPC for the whole fight.
    std::optional<OwnerChange> claim(SessionId session, EntityId id, std::int64_t nowMs, std::int64_t holdMs = 0) {
        auto it = entities_.find(id);
        if (it == entities_.end()) return std::nullopt;
        auto &e = it->second;
        if (e.policy == Policy::playerBound || e.policy == Policy::sticky || e.policy == Policy::none) return std::nullopt;
        if (isVehicle(e.kind) && !e.scripted && !vehicleOwners_.empty() && !vehicleOwners_.count(session)) return std::nullopt;
        if (e.claimedBy && e.claimedBy != session && nowMs - e.claimedMs < hold(e)) return std::nullopt;
        e.claimedBy = session;
        e.claimedMs = nowMs;
        e.holdMs = holdMs;
        if (e.owner == session) return std::nullopt;
        std::vector<OwnerChange> out;
        setOwner(e, session, nowMs, OwnerReason::claim, &out);
        return out.front();
    }

    /// Once a tick (2 Hz is enough): owners that left or went silent lose their entities, nearest-policy entities
    /// move to a much nearer player, dormant ones wake when a player comes near.
    std::vector<OwnerChange> update(const std::vector<Candidate> &candidates, std::int64_t nowMs) {
        std::vector<OwnerChange> out;
        std::unordered_set<SessionId> present;
        vehicleOwners_.clear();
        for (const auto &c : candidates) {
            present.insert(c.session);
            if (c.vehicles) vehicleOwners_.insert(c.session);
        }
        for (auto &[id, e] : entities_) {
            if (e.policy == Policy::playerBound || e.policy == Policy::none) continue;
            const bool claimed = e.claimedBy && nowMs - e.claimedMs < hold(e);
            if (e.owner && !present.count(e.owner)) {  // the owner left
                setOwner(e, dormantWithoutOwner(e.policy) ? 0 : best(e, candidates, 0, restrictTransfers_ ? nowMs : 0), nowMs, OwnerReason::left, &out);
                continue;
            }
            if (e.policy == Policy::sticky) continue;  // never moved by silence, distance or claims (police: its wanted player)
            if (e.owner) {
                const bool moving = speedOf(e.sample.velocity) > .3f;
                const std::int64_t lease = !e.sampled ? cfg_.leaseCreateMs : moving ? cfg_.leaseMovingMs : cfg_.leaseIdleMs;
                if (nowMs - e.sampledMs > lease) {  // silent owner
                    const SessionId silent = e.owner;
                    // A viewer which never created this replica should not get it
                    // back immediately when the next viewer also fails to create it.
                    if (restrictTransfers_ && !e.sampled && e.policy == Policy::nearest)
                        e.deferOwner(silent, nowMs, std::max(cfg_.stallMs, 2 * cfg_.leaseCreateMs));
                    setOwner(e, dormantWithoutOwner(e.policy) ? 0 : best(e, candidates, e.owner, nowMs), nowMs, OwnerReason::lease, &out);
                    e.stalled = silent;
                    e.stalledUntil = nowMs + cfg_.stallMs;
                    continue;
                }
            }
            if (e.policy != Policy::nearest || claimed) continue;
            if (!e.owner) {  // dormant: wake with the nearest eligible player (not the one that just went silent on it)
                if (const auto b = best(e, candidates, 0, nowMs)) setOwner(e, b, nowMs, OwnerReason::wake, &out);
                continue;
            }
            if (nowMs - e.migratedMs < cfg_.migrateGapMs) continue;
            const Candidate *cur = nullptr;
            for (const auto &c : candidates)
                if (c.session == e.owner) cur = &c;
            const float d0 = cur && cur->instance == e.instance ? distance(cur->position, e.sample.position) : 1e9f;
            const SessionId b = best(e, candidates, e.owner, restrictTransfers_ ? nowMs : 0);
            const Candidate *bc = nullptr;
            for (const auto &c : candidates)
                if (c.session == b) bc = &c;
            const float db = bc ? distance(bc->position, e.sample.position) : 1e9f;
            if (d0 > migrateFarOf(e)) setOwner(e, b, nowMs, restrictTransfers_ ? OwnerReason::radius : OwnerReason::distance, &out);
            else if (b && d0 > cfg_.migrateNear && d0 > cfg_.migrateRatio * db) {
                if (e.betterOwner != b) {
                    e.betterOwner = b;
                    e.betterSinceMs = nowMs;
                }
                // Only discretionary moves wait. A disconnect, teleport or lost lease still hands off promptly.
                if (!restrictTransfers_ || (nowMs - e.migratedMs >= 30000 && nowMs - e.betterSinceMs >= 10000))
                    setOwner(e, b, nowMs, OwnerReason::distance, &out);
            } else e.betterOwner = 0;
        }
        return out;
    }

    /// 0.2.43 r3 review (wanted players saw almost no server police): police are made for their wanted player whatever
    /// its game already runs (sticky), so police plus pedestrians could pass what one game shows (maxOwnedPeds of the
    /// non-vehicle class). Its pedestrians go instead, farthest from `at` first: to the nearest other player with room;
    /// those nobody can take and `removable` allows are returned (the caller removes them); the rest stay. Only
    /// Policy::nearest NPC people not held by a claim (a fight) move; police, sites' sticky NPCs and bodies never do.
    std::vector<EntityId> shedPeds(SessionId s, Vec3 at, const std::vector<Candidate> &candidates, std::int64_t nowMs,
                                   std::vector<OwnerChange> *changes, const std::function<bool(const Entity &)> &removable) {
        std::vector<EntityId> out;
        std::size_t n = ownedOfClass(s, false);
        if (n <= cfg_.maxOwnedPeds) return out;
        std::vector<std::pair<float, EntityId>> peds;
        if (auto it = owned_.find(s); it != owned_.end())
            for (const auto id : it->second) {
                const auto e = entities_.find(id);
                if (e == entities_.end() || e->second.kind != Kind::npcPed || e->second.policy != Policy::nearest) continue;
                if (e->second.claimedBy && nowMs - e->second.claimedMs < hold(e->second)) continue;
                peds.push_back({distance(e->second.sample.position, at), id});
            }
        std::sort(peds.begin(), peds.end(), [](const auto &a, const auto &b) { return a.first > b.first || (a.first == b.first && a.second > b.second); });
        for (const auto &[d, id] : peds) {
            if (n <= cfg_.maxOwnedPeds) break;
            auto &e = entities_.at(id);
            if (const SessionId b = best(e, candidates, s)) {
                setOwner(e, b, nowMs, OwnerReason::distance, changes);
                --n;
            } else if (removable && removable(e)) {
                out.push_back(id);
                --n;
            }
        }
        return out;
    }

    /// 0.2.43 persistent world: the server moves an entity no game runs (server/world_motion.hpp). Only a dormant one.
    bool hold(EntityId id, const Sample &s, std::int64_t nowMs) {
        auto it = entities_.find(id);
        if (it == entities_.end() || it->second.owner) return false;
        relocate(it->second, s.position);
        it->second.sample = s;
        it->second.sampledMs = nowMs;
        ++it->second.poseVersion;
        return true;
    }
    /// The nearest eligible candidate for `id` other than `exclude` (0: none), without changing anything.
    SessionId bestFor(EntityId id, SessionId exclude, const std::vector<Candidate> &candidates, std::int64_t nowMs) const {
        auto it = entities_.find(id);
        return it == entities_.end() ? 0 : best(it->second, candidates, exclude, nowMs);
    }
    /// 0.2.43 teleport prewarm: `id`, run by `from`, goes to the nearest other eligible candidate now (its owner left for a
    /// new area); with nobody eligible it goes dormant where it is (held, still shown to everyone who has it). Never a
    /// sticky, bound or claimed one. Returns the new owner (0: dormant or untouched).
    /// `stallMs`: `from` is not given it again for this long (0: stallMs of the config, as a silent owner).
    SessionId handOff(EntityId id, SessionId from, const std::vector<Candidate> &candidates, std::int64_t nowMs,
                      std::vector<OwnerChange> *changes, std::int64_t stallMs = 0, OwnerReason reason = OwnerReason::room) {
        auto it = entities_.find(id);
        if (it == entities_.end() || it->second.owner != from || it->second.policy != Policy::nearest) return 0;
        auto &e = it->second;
        if (e.claimedBy && e.claimedBy != from && nowMs - e.claimedMs < hold(e)) return 0;
        const SessionId b = best(e, candidates, from, nowMs);
        setOwner(e, b, nowMs, reason, changes);
        if (restrictTransfers_ && reason == OwnerReason::room && stallMs > 0 && from)
            e.deferOwner(from, nowMs, stallMs);
        e.stalled = from;
        e.stalledUntil = nowMs + (stallMs > 0 ? stallMs : cfg_.stallMs);
        return b;
    }

    /// Shared NPC combat: a body stays where it fell. Server state from then on (Policy::none: never migrated, never
    /// claimed); the owner keeps it (its game shows the real body); the sample is fixed and goes to viewers once more.
    bool pin(EntityId id, const Sample &at, std::int64_t nowMs) {
        auto it = entities_.find(id);
        if (it == entities_.end()) return false;
        auto &e = it->second;
        e.policy = Policy::none;
        relocate(e, at.position);
        e.sample = at;
        e.sample.velocity = {};
        e.sampledMs = nowMs;
        e.claimedBy = 0;
        ++e.poseVersion;
        return true;
    }

  private:
    std::int64_t hold(const Entity &e) const { return e.holdMs > 0 ? e.holdMs : cfg_.claimHoldMs; }
    float ownerRadiusOf(const Entity &e) const { return !isVehicle(e.kind) && cfg_.pedOwnerRadius > 0.f ? cfg_.pedOwnerRadius : cfg_.ownerRadius; }
    float grantRadiusOf(const Entity &e) const {
        if (e.scripted) return cfg_.scriptedGrantRadius;
        return isVehicle(e.kind) && cfg_.vehicleGrantRadius > 0.f ? std::min(cfg_.vehicleGrantRadius, ownerRadiusOf(e)) : ownerRadiusOf(e);
    }
    float migrateFarOf(const Entity &e) const { return e.scripted ? cfg_.scriptedFar : !isVehicle(e.kind) && cfg_.pedMigrateFar > 0.f ? cfg_.pedMigrateFar : cfg_.migrateFar; }
    /// The nearest eligible candidate for `e` other than `exclude` (0: none). With `nowMs`, not the owner that went silent
    /// on it within stallMs (Entity::stalled).
    SessionId best(const Entity &e, const std::vector<Candidate> &candidates, SessionId exclude, std::int64_t nowMs = 0) const {
        SessionId pick = 0;
        const std::vector<SessionId> *eligible = nullptr;
        if (restrictTransfers_ && e.grant && e.policy == Policy::nearest) {
            const auto found = admitted_.find(e.id);
            if (found == admitted_.end() || found->second.empty()) return 0;
            eligible = &found->second;
        }
        float bestD = grantRadiusOf(e);
        for (const auto &c : candidates) {
            if (c.session == exclude || !c.active || c.instance != e.instance || c.rttMs > cfg_.maxRttMs) continue;
            if (eligible && std::find(eligible->begin(), eligible->end(), c.session) == eligible->end()) continue;
            if (nowMs && e.stalled == c.session && nowMs < e.stalledUntil) continue;
            if (nowMs && std::any_of(e.retryAfter.begin(), e.retryAfter.end(),
                    [&](const auto &r) { return r.first == c.session && nowMs < r.second; })) continue;
            if (e.scripted ? !c.drivers : isVehicle(e.kind) ? !c.vehicles : !c.peds) continue;
            if (ownedBy(c.session) >= cfg_.maxOwned) continue;
            if (ownedOfClass(c.session, isVehicle(e.kind)) >= (isVehicle(e.kind) ? cfg_.maxOwnedVehicles : cfg_.maxOwnedPeds)) continue;
            const float d = distance(c.position, e.sample.position);
            if (d <= bestD) bestD = d, pick = c.session;
        }
        return pick;
    }

    void setOwner(Entity &e, SessionId to, std::int64_t nowMs, OwnerReason why, std::vector<OwnerChange> *out) {
        const SessionId from = e.owner;
        if (from) releaseOwner(e);
        e.betterOwner = 0;
        e.owner = to;
        e.dormant = !to;
        ++e.grant;
        e.migratedMs = nowMs;
        e.sampledMs = nowMs;  // the new owner's lease starts now
        e.sampled = false;    // ...as a creation lease (leaseCreateMs) until its first sample
        if (to) owned_[to].insert(e.id), ++ownedCount(to, isVehicle(e.kind));
        if (!to) e.sample.velocity = {};  // held at rest
        if (out && (from || to)) out->push_back({e.id, from, to, e.grant, why});
    }

    // Both indexes should scale with current owners, not lifetime connections.
    void releaseOwner(const Entity &e) {
        auto it = owned_.find(e.owner);
        it->second.erase(e.id);
        if (it->second.empty()) {
            owned_.erase(it);
            classCount_.erase(e.owner);
        } else --ownedCount(e.owner, isVehicle(e.kind));
    }
    std::size_t &ownedCount(SessionId s, bool vehicles) { return classCount_[s][vehicles ? 1 : 0]; }
    std::unordered_map<SessionId, std::array<std::size_t, 2>> classCount_;  ///< [vehicles]: what each session runs
    using Cells = std::unordered_map<std::uint64_t, std::vector<EntityId>>;
    static constexpr float cellSize = 64.f, fineSize = 8.f, fineReach = 16.f;
    static std::pair<int, int> coordinates(Vec3 at, float size = cellSize) {
        const auto axis = [size](float v) {
            return std::isfinite(v) ? int(std::floor(std::clamp(v / size, -1.e8f, 1.e8f))) : 0;
        };
        return {axis(at.x), axis(at.y)};
    }
    static std::uint64_t pack(int x, int y) {
        return (std::uint64_t(std::uint32_t(x)) << 32) | std::uint32_t(y);
    }
    static std::uint64_t cell(Vec3 p, float size = cellSize) {
        const auto [x, y] = coordinates(p, size);
        return pack(x, y);
    }
    static void removeCell(Cells &cells, EntityId id, std::uint64_t key) {
        auto it = cells.find(key);
        if (it == cells.end()) return;
        std::erase(it->second, id);
        if (it->second.empty()) cells.erase(it);
    }
    void relocate(const Entity &e, Vec3 to) {
        const auto old = cell(e.sample.position, fineSize), next = cell(to, fineSize);
        if (old == next) return;  // nor another large one: they are made of whole small ones
        fine_[next].push_back(e.id);
        removeCell(fine_, e.id, old);
        const auto from = cell(e.sample.position), into = cell(to);
        if (from == into) return;
        cells_[into].push_back(e.id);
        removeCell(cells_, e.id, from);
    }
    Cells cells_, fine_;
    bool restrictTransfers_{};
    std::unordered_map<EntityId, std::vector<SessionId>> admitted_;
    RegistryConfig cfg_;
    EntityId nextId_{};
    std::unordered_map<EntityId, Entity> entities_;
    std::unordered_map<SessionId, std::set<EntityId>> owned_;
    std::unordered_set<SessionId> vehicleOwners_;  ///< last update()'s candidates that may own vehicles (empty: no filter)
};

// ---------------------------------------------------------------------------------------------------------------------
// Interest (ARCHITECTURE.md 2.6): a uniform grid, per-class radii with enter/leave hysteresis and a top-K per class,
// nearest first, so a viewer is never sent more than its game can draw.

struct ClassInterest {
    float enter{}, leave{};
    std::size_t topK{};
    float retainShownWithin{};  ///< Protect close existing views before the final mixed-class budget.
};

struct InterestConfig {
    ClassInterest perKind[kindCount] = {
        {250, 275, 31},  // playerPed
        {400, 440, 24},  // playerVehicle
        {400, 440, 24},  // streetVehicle
        {150, 170, 24},  // parkedVehicle
        {220, 250, 16},  // npcVehicle
        {120, 140, 24},  // npcPed
        {300, 330, 12},  // policePed
        {300, 330, 12},  // policeVehicle
        {150, 170, 16},  // pickup
        {150, 170, 16},  // object
    };
};

/// What one viewer has in scope.
struct ViewerScope {
    std::map<EntityId, std::uint32_t> visible;  ///< entity -> generation sent
};

struct ScopeDelta {
    std::vector<EntityId> entered, left;
};

class Interest {
  public:
    explicit Interest(InterestConfig config = {}) : cfg_(config) {}

    /// Updates one viewer's scope: candidates within each class's enter radius join (nearest first, up to topK per
    /// class); visible ones stay until beyond the leave radius or pushed out by a nearer one over topK. `self`: the
    /// viewer's own entities (its ped), never sent to it.
    /// `kinds`: bit (1 << Kind) set for each kind this viewer may be sent (a client without the traffic capability gets
    /// no vehicles).
    ScopeDelta update(const Registry &r, Vec3 at, const std::string &instance, ViewerScope &scope, EntityId self = 0,
                      std::uint32_t kinds = ~0u) const {
        return update(r, at, instance, scope, self, kinds, [](const Entity &) { return true; });
    }

    /// Exclude unavailable entrants before either the per-kind or combined view budget.
    /// A live copy keeps its slot through an ownership change until normal range or budget removal.
    template<class CanEnter>
    ScopeDelta update(const Registry &r, Vec3 at, const std::string &instance, ViewerScope &scope, EntityId self,
                      std::uint32_t kinds, CanEnter canEnter) const {
        float reach = 0;
        for (std::size_t k = 0; k < kindCount; ++k)
            if ((kinds >> k & 1u) && cfg_.perKind[k].topK)
                reach = std::max(reach, std::max(cfg_.perKind[k].enter, cfg_.perKind[k].leave));
        std::vector<std::pair<float, const Entity *>> perKind[kindCount];
        r.nearby(instance, at, reach, [&](const Entity &e) {
            if (e.id == self || !(kinds >> std::size_t(e.kind) & 1u)) return;
            const auto &ci = cfg_.perKind[std::size_t(e.kind)];
            // The grid includes whole boundary cells and other kinds can have
            // much larger radii. Reject those before looking up viewer history.
            if (!ci.topK || beyondXY(at, e.sample.position, std::max(ci.enter, ci.leave))) return;
            const float d = distance(at, e.sample.position);
            if (d > std::max(ci.enter, ci.leave)) return;
            const auto current = scope.visible.find(e.id);
            const bool seen = current != scope.visible.end();
            if (d <= (seen ? ci.leave : ci.enter) && ((seen && current->second == e.generation) || canEnter(e)))
                perKind[std::size_t(e.kind)].push_back({seen && ci.retainShownWithin > 0.f && d <= ci.retainShownWithin ? d - ci.leave : d, &e});
        });
        std::map<EntityId, std::uint32_t> next;
        for (std::size_t k = 0; k < kindCount; ++k) {
            auto &v = perKind[k];
            const auto limit = std::min<std::size_t>(v.size(), cfg_.perKind[k].topK);
            // next is ordered by id. Only membership matters, with id breaking distance ties.
            if (limit < v.size())
                std::nth_element(v.begin(), v.begin() + limit, v.end(), [](const auto &a, const auto &b) {
                    return a.first < b.first || (a.first == b.first && a.second->id < b.second->id);
                });
            for (std::size_t i = 0; i < limit; ++i) next[v[i].second->id] = v[i].second->generation;
        }
        ScopeDelta out;
        for (const auto &[id, gen] : next) {
            auto it = scope.visible.find(id);
            if (it == scope.visible.end() || it->second != gen) out.entered.push_back(id);
        }
        for (const auto &[id, gen] : scope.visible)
            if (!next.count(id)) out.left.push_back(id);
        scope.visible = std::move(next);
        return out;
    }

  private:
    InterestConfig cfg_;
};

/// 0.2.43 r3 review (wanted players saw almost no server police): a game shows at most `budget` NPC people (its 32 NPC
/// slots, police included), nearest first, and police spawn farther out (70-160 m) than pedestrians (25-70 m), so they
/// lost every slot. Of the people (npcPed, policePed) in a viewer's `visible` scope: what the viewer runs stays (its game
/// must have them), then police nearest first, then the others nearest first, until `budget`. One already `shown` counts
/// shownBonusM nearer so the edge does not flicker. Returns the ids to drop from the scope.
/// 0.2.43 churn fix (two-client test 2026-12-18, one player on a roof 72 m above the other: 31-48 people a minute
/// taken out of a full view and shown again): 10 m was less than the spread of the people below a viewer on a roof (72-100
/// m away), so every few steps of theirs swapped one out (a release and a re-creation on that screen). 20 m.
inline std::vector<EntityId> pedsOverBudget(const Registry &r, SessionId viewer, Vec3 at, const std::map<EntityId, std::uint32_t> &visible,
                                            const std::function<bool(EntityId)> &shown, std::size_t budget) {
    constexpr float shownBonusM = 20.f;
    struct Ranked { int tier; float d; EntityId id; };
    std::vector<Ranked> people;
    for (const auto &[id, gen] : visible) {
        const Entity *e = r.find(id);
        if (!e || (e->kind != Kind::npcPed && e->kind != Kind::policePed)) continue;
        const int tier = e->owner == viewer ? 0 : e->kind == Kind::policePed ? 1 : 2;
        people.push_back({tier, distance(at, e->sample.position) - (shown && shown(id) ? shownBonusM : 0.f), id});
    }
    std::vector<EntityId> drop;
    if (people.size() <= budget) return drop;
    std::sort(people.begin(), people.end(), [](const Ranked &a, const Ranked &b) {
        return a.tier != b.tier ? a.tier < b.tier : a.d != b.d ? a.d < b.d : a.id < b.id;
    });
    for (std::size_t i = budget; i < people.size(); ++i)
        if (people[i].tier) drop.push_back(people[i].id);
    return drop;
}

// ---------------------------------------------------------------------------------------------------------------------
// Send scheduling (ARCHITECTURE.md 2.6-2.7): every visible entity accumulates priority each tick by class weight and
// urgency (near, fast); each viewer gets entities in priority order until its byte budget for the tick is spent. A sent
// entity resets to 0, so far and slow things are sent less often but never starve.

struct SchedulerConfig {
    std::size_t budgetBytes = 1300;  ///< per viewer per tick (~40 KB/s at 30 Hz)
    std::size_t poseBytes[kindCount] = {26, 32, 32, 28, 28, 20, 20, 28, 16, 16};
    float weight[kindCount] = {4.f, 3.f, 3.f, .05f, 1.5f, 1.f, 2.f, 2.f, .2f, .2f};
};

class Scheduler {
  public:
    explicit Scheduler(SchedulerConfig config = {}) : cfg_(config) {}

    /// The entities (from `visible`) to send `viewer` this tick, highest priority first, within the budget. Only
    /// entities whose pose changed since they were last sent to this viewer gain priority.
    std::vector<EntityId> pick(SessionId viewer, const Registry &r, Vec3 at, const ViewerScope &scope) {
        auto &acc = accum_[viewer];
        std::vector<std::pair<float, EntityId>> ranked;
        for (const auto &[id, gen] : scope.visible) {
            const Entity *e = r.find(id);
            if (!e) continue;
            // The viewer simulates these locally. Charging them against its wire
            // budget can block a remote pose, then mark an unsent pose delivered.
            if (viewer && e->owner == viewer) {
                acc.erase(id);
                continue;
            }
            auto &a = acc[id];
            if (e->poseVersion == a.sentVersion) continue;  // nothing new
            const float d = std::max(distance(at, e->sample.position), 5.f);
            const float urgency = (1.f + speedOf(e->sample.velocity) / 10.f) * (60.f / d);
            a.priority += cfg_.weight[std::size_t(e->kind)] * urgency;
            ranked.push_back({a.priority, id});
        }
        std::sort(ranked.begin(), ranked.end(), [](const auto &x, const auto &y) { return x.first > y.first || (x.first == y.first && x.second < y.second); });
        std::vector<EntityId> out;
        std::size_t used = 0;
        for (const auto &[p, id] : ranked) {
            const Entity *e = r.find(id);
            const std::size_t bytes = cfg_.poseBytes[std::size_t(e->kind)];
            if (used + bytes > cfg_.budgetBytes) continue;
            used += bytes;
            auto &a = acc[id];
            a.priority = 0;
            a.sentVersion = e->poseVersion;
            out.push_back(id);
        }
        // Forget entities that left this viewer's scope.
        for (auto it = acc.begin(); it != acc.end();)
            it = scope.visible.count(it->first) ? std::next(it) : acc.erase(it);
        return out;
    }
    void forget(SessionId viewer) {
        accum_.erase(viewer);
        due_.erase(viewer);
    }

    // ---- Smooth sync D (DESIGN-SMOOTH-SYNC 3D): players and their cars, per viewer, by distance and speed ----------
    /// One entity in a viewer's scope this tick.
    struct Candidate {
        EntityId id{};
        Kind kind{};
        float distance{};          ///< metres from the viewer's interest origin
        float speed{};             ///< m/s
        std::uint64_t version{};   ///< changes whenever its pose changes
        bool air{};                ///< an aircraft (every tick it moved)
        bool urgent{};             ///< goes out now whatever its rate (a relocation's teleport)
        std::size_t bytes{};       ///< what its pose costs this viewer (0: cfg poseBytes of its kind)
    };
    /// How often an entity goes to a viewer: every tick within nearM, faster than fastMps or in the air; every second
    /// tick within midM; midHz.. within farM (10 Hz); beyondHz further (5 Hz). Unchanged: heartbeatHz (1 Hz).
    struct Rates {
        float nearM = 60.f, midM = 150.f, farM = 400.f, fastMps = 15.f;
        unsigned farHz = 10, beyondHz = 5, heartbeatHz = 1;
    };
    static std::uint64_t intervalTicks(const Rates &r, float distance, float speed, bool air, unsigned hz) {
        if (!hz) return 1;
        if (air || speed > r.fastMps || !(distance > r.nearM)) return 1;
        if (distance <= r.midM) return 2;
        return std::max<std::uint64_t>(1, (hz + (distance <= r.farM ? r.farHz : r.beyondHz) - 1) / (distance <= r.farM ? r.farHz : r.beyondHz));
    }
    /// The candidates whose pose goes to `viewer` on `tick` (`hz` ticks a second): every candidate due at its rate (a
    /// changed pose at its interval, an unchanged one at the heartbeat) gains priority (class weight x urgency) each tick
    /// it waits; the highest go first until `budgetBytes` is spent (0: cfg budgetBytes). A sent one starts again from
    /// 0, so a crowd sends far and slow entities less often but none starves. Urgent ones go first.
    std::vector<EntityId> pickDue(SessionId viewer, const std::vector<Candidate> &candidates, unsigned hz, std::uint64_t tick,
                                  const Rates &rates, std::size_t budgetBytes = 0) {
        auto &acc = due_[viewer];
        std::vector<std::pair<float, const Candidate *>> ranked;
        const std::uint64_t heartbeat = std::max<std::uint64_t>(1, hz / std::max(1u, rates.heartbeatHz));
        for (const auto &c : candidates) {
            auto &a = acc[c.id];
            if (!a.seen) a = {0.f, c.version - 1, tick > heartbeat ? tick - heartbeat : 0, true};  // new: due at once
            const std::uint64_t since = tick > a.sentTick ? tick - a.sentTick : 0;
            const bool changed = c.version != a.sentVersion;
            const bool due = c.urgent || (changed ? since >= intervalTicks(rates, c.distance, c.speed, c.air, hz) : since >= heartbeat);
            if (!due) continue;
            const float d = std::max(c.distance, 5.f);
            a.priority += cfg_.weight[std::size_t(c.kind)] * (1.f + c.speed / 10.f) * (60.f / d);
            ranked.push_back({c.urgent ? std::numeric_limits<float>::infinity() : a.priority, &c});
        }
        std::sort(ranked.begin(), ranked.end(), [](const auto &x, const auto &y) {
            return x.first > y.first || (x.first == y.first && x.second->id < y.second->id);
        });
        std::vector<EntityId> out;
        std::size_t used = 0;
        const std::size_t budget = budgetBytes ? budgetBytes : cfg_.budgetBytes;
        for (const auto &[p, c] : ranked) {
            const std::size_t bytes = c->bytes ? c->bytes : cfg_.poseBytes[std::size_t(c->kind)];
            if (!c->urgent && used + bytes > budget) continue;
            used += bytes;
            auto &a = acc[c->id];
            a.priority = 0;
            a.sentVersion = c->version;
            a.sentTick = tick;
            out.push_back(c->id);
        }
        // Forget entities no longer among the candidates (left the viewer's scope).
        if (acc.size() > candidates.size()) {
            std::unordered_set<EntityId> present;
            for (const auto &c : candidates) present.insert(c.id);
            for (auto it = acc.begin(); it != acc.end();) it = present.count(it->first) ? std::next(it) : acc.erase(it);
        }
        return out;
    }

  private:
    struct Acc {
        float priority{};
        std::uint64_t sentVersion{};
    };
    struct DueAcc {
        float priority{};
        std::uint64_t sentVersion{}, sentTick{};
        bool seen{};
    };
    SchedulerConfig cfg_;
    std::unordered_map<SessionId, std::unordered_map<EntityId, Acc>> accum_;
    std::unordered_map<SessionId, std::unordered_map<EntityId, DueAcc>> due_;
};

}  // namespace sixm::world
