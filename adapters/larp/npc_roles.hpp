#pragma once
// Shared pedestrians (0.2.43), the
// game module's pure rules: which server entity the game shows as a copy (replica) or creates and walks itself (owner),
// which to create first, when to report, and the numbers of the stats line. No Windows or game headers: the game side is
// npc_host.inl, the headless tests tests/npc_roles.cpp.
//
// Frames (the contract with the client's relay, piece B): WorldEntityV1 and OwnedEntityReportV1 carry the game's own
// (native) frame, as RemotePlacementV8 does: x, y, z and vx, vy, vz in native units (PlacementConfig::native and
// nativeMotion on the client), heading in degrees with radians = heading * pi / 180 (NativePose::radians in degrees,
// the convention of ViceHook's remotePedReadPose). The client turns a report back with PlacementConfig::server(x, y, z,
// -heading) (its inverse of native()). The game module has no calibration of its own.
#include "native_pose.hpp"
#include "../../shared/world_entities_channel.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <optional>
#include <string_view>
#include <type_traits>
#include <vector>

namespace sixm::larp::npc {

static_assert(std::is_trivially_copyable_v<WorldEntityV1> && sizeof(WorldEntityV1) == 80);
static_assert(std::is_trivially_copyable_v<WorldEntitiesV1> && sizeof(WorldEntitiesV1) == 32 + 64 * 80);
static_assert(std::is_trivially_copyable_v<OwnedEntityReportV1> && sizeof(OwnedEntityReportV1) == 48);
static_assert(std::is_trivially_copyable_v<OwnedReportV1> && sizeof(OwnedReportV1) == 16 + 32 * 48);

/// ViceHook's reservation key for an NPC: its own session value, never a player's (players reserve with the viewer's
/// session), and ViceHook refuses zero fields (remote_peds.h reserve), so world and generation are at least 1.
struct Key { std::uint64_t session, entity, world, generation; };
inline constexpr std::uint64_t keySession = 0x4E50430000000001ull;  // "NPC" + 1
inline Key keyFor(std::uint64_t entity, std::uint32_t generation) {
    return {keySession, entity, 1, generation ? generation : 1u};
}

/// At most this many NPC peds at once in this game (OwnedReportV1 holds 32; players keep the rest of ViceHook's 64).
inline constexpr unsigned maxSlots = 32;
/// 0.2.43 review fix 1 (wanted players saw almost no police): this game's own NPCs and police officers take a copied
/// pedestrian's place when the slots or ViceHook's live peds are full, up to this many of the slots (the last two stay
/// for copies: a robbery clerk's copy, the pedestrians right next to the player).
inline constexpr unsigned maxPrioritySlots = 30;
/// ViceHook's defaults (core.cpp limits): two creations in flight, 64 live peds in all.
inline constexpr unsigned vhMaxInFlight = 2, vhMaxLive = 64;
/// 0.2.43 world-sync fix: what ViceHook really allows, from its ViceHook.remotepeds ("key = value" lines, as ViceHook's
/// bindResidentBackend reads them): in_flight (creations at once) and max_live. Its ticket table holds 64 entries (players,
/// NPCs, car drivers, retiring ones), so max_live counts no further than that. Missing or unreadable: the defaults.
struct VhLimits {
    unsigned inFlight{vhMaxInFlight}, maxLive{vhMaxLive};
};
inline constexpr unsigned vhTicketTable = 64;
inline VhLimits parseRemotePeds(const char *text, std::size_t size) {
    VhLimits l;
    std::size_t i = 0;
    while (i < size) {
        std::size_t end = i;
        while (end < size && text[end] != '\n') ++end;
        char key[32]{};
        std::size_t k = i, n = 0;
        while (k < end && (text[k] == ' ' || text[k] == '\t')) ++k;
        while (k < end && n + 1 < sizeof key && ((text[k] >= 'a' && text[k] <= 'z') || text[k] == '_')) key[n++] = text[k++];
        while (k < end && (text[k] == ' ' || text[k] == '\t')) ++k;
        if (k < end && text[k] == '=') {
            ++k;
            while (k < end && (text[k] == ' ' || text[k] == '\t')) ++k;
            unsigned v = 0, digits = 0;
            while (k < end && text[k] >= '0' && text[k] <= '9' && digits < 6) v = v * 10 + unsigned(text[k++] - '0'), ++digits;
            const std::string_view name(key, n);
            if (digits && name == "in_flight") l.inFlight = std::clamp(v ? v : 1u, 1u, 8u);
            else if (digits && name == "max_live") l.maxLive = std::clamp(v ? v : 1u, 1u, vhTicketTable);
        }
        i = end + 1;
    }
    return l;
}
/// A client record older than this is a client that stopped: everything goes.
inline constexpr std::uint64_t staleUs = 2000000;

inline NativePose poseOf(const WorldEntityV1 &e) {
    return {e.x, e.y, e.z, float(std::remainder(double(e.heading), 360.0) * std::numbers::pi / 180.0)};
}
inline float headingDegrees(float radians) { return float(double(radians) * 180.0 / std::numbers::pi); }

/// The server entities this game draws as peds: shared pedestrians and site NPCs (5), police officers (6). Police cars
/// (7) need a vehicle handle from ViceHook (R16) that this release does not have: their officers come on foot.
/// Shared world v1: a robbery clerk the robber's game adopted (protocol/codec.hpp entityAdoptedPed). The robber's game
/// runs its own native clerk (no ticket); every other game draws a copy and hides its own clerk there.
inline constexpr std::uint8_t kindAdoptedPed = 9;
inline bool isPed(std::uint8_t kind) {
    return kind == WorldEntityV1::kindNpcPed || kind == WorldEntityV1::kindPolicePed || kind == kindAdoptedPed;
}
/// An entry this game runs without a ViceHook ticket: its own adopted clerk.
inline bool bound(const WorldEntityV1 &e) { return e.kind == kindAdoptedPed && e.role == WorldEntityV1::roleOwner; }

/// What the game does with a live NPC ped (0.2.43 police and sites, shared/npc_behaviour.hpp). Shared world v1: engine
/// (the owner's own engine runs it: a fight's ragdoll or wound, nothing is given), ragdoll and down (a copy knocked over).
enum class Task : std::uint8_t { none, wander, chase, stand, scenario, guard, wanderArea, handsUp, cower, flee, dead, engine, ragdoll, down };
/// The state (every game) wins over the intent (owner only). A copy follows the owner's poses except while it holds a
/// pose of its own (hands up, cower, dead, down, ragdoll); fleeing copies keep following (the owner's game decides).
inline Task taskFor(std::uint8_t role, std::uint8_t intent, std::uint8_t state) {
    switch (state) {
    case 1: return Task::handsUp;
    case 2: return Task::cower;
    case 4: return Task::dead;
    case 3: if (role == WorldEntityV1::roleOwner) return Task::flee; break;
    case 5: return role == WorldEntityV1::roleOwner ? Task::engine : Task::down;
    case 6: return role == WorldEntityV1::roleOwner ? Task::engine : Task::ragdoll;
    default: break;
    }
    if (role != WorldEntityV1::roleOwner) return Task::none;
    switch (intent) {
    case WorldEntityV1::intentWander: return Task::wander;
    case WorldEntityV1::intentChase: return Task::chase;
    case WorldEntityV1::intentStand: return Task::stand;
    case WorldEntityV1::intentScenario: return Task::scenario;
    case WorldEntityV1::intentGuard: return Task::guard;
    case WorldEntityV1::intentWanderArea: return Task::wanderArea;
    default: return Task::none;
    }
}
/// Whether a copy keeps following the owner's poses in this state.
inline bool follows(std::uint8_t state) { return state == 0 || state == 3; }
/// Tasks the game gives again now and then (a chase ends when the target is out of reach; the game drops a guard).
inline bool renews(Task t) { return t == Task::chase || t == Task::guard || t == Task::flee || t == Task::ragdoll || t == Task::down; }
inline constexpr std::uint64_t renewEveryMs = 5000;
inline constexpr int bodyHoldMs(Task t) { return t == Task::down ? 10000 : 1500; }
inline bool repeatTask(Task t, bool applied, std::uint64_t elapsed) {
    if (!applied && (t == Task::dead || t == Task::down || t == Task::ragdoll)) return elapsed >= 250;
    return renews(t) && elapsed >= (t == Task::ragdoll ? 1000 : renewEveryMs);
}

// The channel omits replica intents. Only the owner may reject an ambient spawn on a lane.
inline bool streetWalker(const WorldEntityV1 &e) {
    return e.kind == WorldEntityV1::kindNpcPed && e.role == WorldEntityV1::roleOwner &&
           e.intent == WorldEntityV1::intentWander && e.state == 0;
}
inline bool offRoad(bool known, bool road) { return known && !road; }
inline constexpr int pavementFlags = 1 | 2 | 4 | 8;

// A successful native dispatch can still leave an idle ped after streaming or a reaction.
// Measure displacement across samples so ordinary pauses and low-speed walks keep their task.
inline bool closeWalker(NativePose a, NativePose b, float radius) {
    const float x = a.x - b.x, y = a.y - b.y;
    return std::abs(a.z - b.z) < 1.2f && x*x + y*y < radius*radius;
}
struct WanderWatch {
    NativePose anchor{};
    std::uint64_t next{}, sampled{}, resume{}, crowdedSince{}, checkAfter{}, lastCheck{};
    bool running{};
    static constexpr std::uint64_t stallMs = 6000;
    bool due(std::uint64_t now) const {
        return resume ? now >= resume : now >= next && (!running || sampled >= next);
    }
    // Only intervene after continuous tight crowding AND a stalled native task.
    // Moving groups, short stops and gaps in observation do not count.
    template<class Count> void proximity(std::uint64_t now, Count count) {
        if (!running || resume || now < checkAfter) return;
        checkAfter = now + 300;
        if (now - lastCheck > 750) crowdedSince = 0;
        lastCheck = now;
        if (count() < 2) crowdedSince = 0;
        else if (!crowdedSince) crowdedSince = now;
    }
    bool crowded(std::uint64_t now) const {
        return running && !resume && crowdedSince && now - crowdedSince >= 5000 &&
               now - lastCheck <= 500 && now - sampled <= 500 && due(now);
    }
    void detour(std::uint64_t now) {
        crowdedSince = 0;
        resume = now + 6000;
    }
    void attempt(std::uint64_t now, bool ok) {
        resume = crowdedSince = 0;
        running = ok;
        sampled = 0;
        next = now + (ok ? stallMs : 1000);
    }
    void defer(std::uint64_t now) { next = now + stallMs; }
    void reacting(std::uint64_t now) {
        resume = crowdedSince = 0;
        next = now + (running ? stallMs : 500);
    }
    void observe(std::uint64_t now, NativePose pose) {
        if (!running) return;
        if (!sampled || now - sampled > 500 || std::hypot(pose.x - anchor.x, pose.y - anchor.y) >= .5f) {
            anchor = pose;
            crowdedSince = 0;
            defer(now);
        }
        sampled = now;
    }
};

/// The role this game gives an entity: owner only when the server says so and this ViceHook can hand out the ped
/// (remotePedHandle); otherwise a copy.
inline std::uint8_t effectiveRole(std::uint8_t wanted, bool ownerAllowed) {
    return wanted == WorldEntityV1::roleOwner && ownerAllowed ? WorldEntityV1::roleOwner : WorldEntityV1::roleReplica;
}

/// Creation order (review fix 1): 0 this game's own NPC, 1 a police officer, 2 a robbery clerk's copy, 3 any other copy.
/// Ranks 0 and 1 are the priority ones: they may take a copied pedestrian's place (rankEvictable only).
inline unsigned rankOf(const WorldEntityV1 &e, bool ownerAllowed) {
    if (effectiveRole(e.role, ownerAllowed) == WorldEntityV1::roleOwner) return 0;
    if (e.kind == WorldEntityV1::kindPolicePed) return 1;
    if (e.kind == kindAdoptedPed) return 2;
    return 3;
}
inline constexpr unsigned rankEvictable = 3;
inline bool priority(unsigned rank) { return rank <= 1; }

/// Whether the record is usable now: our layout, an NPC count within capacity and fresh.
inline bool usable(const WorldEntitiesV1 &r, std::uint64_t nowUs) {
    if (!r.valid() || !r.writtenUs) return false;
    return nowUs >= r.writtenUs ? nowUs - r.writtenUs <= staleUs : r.writtenUs - nowUs < 1000000;  // one QPC clock
}

/// What the game has for an entity (one slot of npc_host.inl).
struct Held {
    std::uint64_t entity{};
    std::uint32_t generation{};
    std::uint8_t role{};
    std::uint64_t model{};
    std::uint32_t look{};
    bool creating{};  ///< submitted, not live yet (counts against in-flight)
    /// 0.2.43 churn fix: fading out after its entity left the record (fadeOutMs). It keeps its slot meanwhile and stays
    /// if the entity comes back unchanged (no release and creation again for a person that left view for a moment).
    bool leaving{};
};
/// What ViceHook allows now.
struct Budget {
    unsigned inFlight{};     ///< creations queued or running in ViceHook (all scripts' peds)
    unsigned live{};         ///< live peds in ViceHook (players' and NPCs')
    unsigned maxInFlight{vhMaxInFlight};
    unsigned maxLive{vhMaxLive};
    unsigned maxCreates{1};  ///< new creations this pass (per-frame cost cap)
    /// Review fix 1: copies this pass may release to make room for an own NPC or an officer. The host gives 0 for a
    /// moment after each one: ViceHook counts a released ped as live until it retires, and without the pause every pass
    /// in between would release one more for the same officer.
    unsigned maxEvictions{1};
    // The dresser processes one outfit at a time, after players. Limit new
    // ambient arrivals without releasing or hiding existing residents.
    unsigned dressOpen{maxSlots};
    static constexpr unsigned dressQueueLimit = 8;
};
struct Plan {
    std::vector<std::uint64_t> release;  ///< entities whose ped goes (gone, re-created by the server, role changed)
    /// 0.2.43 churn fix: the entities of `release` that are no longer in the record at all (the server destroyed them or
    /// took them out of this game's view), not changed: the host fades a live one out (fadeOutMs) before it goes.
    std::vector<std::uint64_t> gone;
    std::vector<std::size_t> create;     ///< indexes into the record's entries, nearest first
    /// Shared world v1 (in-place hand-over): entities whose live ped stays and switches role (entity, new role).
    std::vector<std::pair<std::uint64_t, std::uint8_t>> convert;
    /// Review fix 1: copied pedestrians released to make room for an own NPC or a police officer (farthest first). Not in
    /// `release`; the host releases them the same way (logged as making room).
    std::vector<std::uint64_t> evict;
};

/// The pass: release what the server no longer wants as it is held (v0: a live one's role change is delete and re-create), then
/// create the wanted entities that have no ped, within the slots and ViceHook's in-flight and live limits: this game's own
/// first, then police officers, then robbery clerks' copies, then the other copies, nearest first within each (review fix
/// 1: police are the server's newest entities and came last). When the slots or the live peds are full, an own NPC or an
/// officer takes the place of the farthest copied pedestrian (`evict`), while own NPCs and officers hold fewer than
/// maxPrioritySlots. Entries that are not NPC pedestrians, repeat an entity or carry no model are ignored, and so are this
/// game's own adopted clerks (bound(): no ticket). `inPlace` (shared world v1, npcHandoverCapability with
/// remotePedHandle): a live ped whose only change is its role is converted where it stands instead (no visible pop on a
/// hand-over).
inline Plan plan(const std::vector<Held> &held, const WorldEntitiesV1 &record, NativePose viewer, bool ownerAllowed, Budget b,
                 bool inPlace = false) {
    Plan p;
    const unsigned count = std::min<unsigned>(record.count, WorldEntitiesV1::capacity);
    auto wanted = [&](std::uint64_t entity) -> const WorldEntityV1 * {
        for (unsigned i = 0; i < count; ++i) {
            const auto &e = record.entries[i];
            if (e.entity == entity && isPed(e.kind) && e.model && !bound(e)) return &e;
        }
        return nullptr;
    };
    auto distance = [&](const WorldEntityV1 &e) {
        const float d = std::hypot(e.x - viewer.x, e.y - viewer.y, e.z - viewer.z);
        return std::isfinite(d) ? d : 1e9f;
    };
    struct Victim { float d; std::uint64_t entity; bool creating; };
    std::vector<Victim> victims;  // held copied pedestrians that may make room (rank 3)
    unsigned kept = 0, creating = 0, keptPriority = 0;
    for (const auto &h : held) {
        const auto *e = wanted(h.entity);
        if (!e) {
            if (h.leaving) {  // fading out already: it holds its slot until it goes
                ++kept;
                creating += h.creating;
                continue;
            }
            p.release.push_back(h.entity);
            p.gone.push_back(h.entity);
            continue;
        }
        if (e->generation != h.generation || e->model != h.model || e->look != h.look) {
            p.release.push_back(h.entity);
            continue;
        }
        bool converting = false;
        if (const auto role = effectiveRole(e->role, ownerAllowed); role != h.role) {
            // 0.2.43 world-sync fix: one not live yet is shown
            // nowhere, so it only changes role (no ticket lost, no new creation queued behind the others). A live one is
            // converted in place with the hand-over (v1), else deleted and re-created (v0).
            if (!inPlace && !h.creating) {
                p.release.push_back(h.entity);
                continue;
            }
            p.convert.push_back({h.entity, role});
            converting = true;
        }
        ++kept;
        creating += h.creating;
        const unsigned rank = rankOf(*e, ownerAllowed);
        if (priority(rank)) ++keptPriority;
        else if (rank == rankEvictable && !converting && e->kind == WorldEntityV1::kindNpcPed)
            victims.push_back({distance(*e), h.entity, h.creating});
    }
    struct Todo { unsigned rank; float d; std::size_t i; };
    std::vector<Todo> todo;
    for (unsigned i = 0; i < count; ++i) {
        const auto &e = record.entries[i];
        if (!isPed(e.kind) || !e.entity || !e.model || bound(e)) continue;
        bool first = true;
        for (unsigned j = 0; j < i; ++j) first &= record.entries[j].entity != e.entity;
        if (!first) continue;
        const bool have = std::any_of(held.begin(), held.end(), [&](const Held &h) { return h.entity == e.entity; });
        const bool going = std::find(p.release.begin(), p.release.end(), e.entity) != p.release.end();
        if (have && !going) continue;
        todo.push_back({rankOf(e, ownerAllowed), distance(e), i});
    }
    std::stable_sort(todo.begin(), todo.end(), [](const Todo &a, const Todo &b) { return a.rank != b.rank ? a.rank < b.rank : a.d < b.d; });
    unsigned inFlight = std::max(b.inFlight, creating), live = b.live;
    unsigned dressOpen = b.dressOpen;
    for (const auto &t : todo) {
        if (p.create.size() >= b.maxCreates || inFlight >= b.maxInFlight) break;
        const auto &candidate = record.entries[t.i];
        const bool ambientDress = candidate.kind == WorldEntityV1::kindNpcPed &&
                                  candidate.state == 0 && candidate.look != 0xFFFFFFFFu;
        if (ambientDress && !dressOpen) continue;
        if (kept >= maxSlots || live + inFlight >= b.maxLive) {
            // Full: only an own NPC or an officer makes room, by the farthest copied pedestrian (sorted by rank, so
            // nothing after a copy is a priority one either).
            if (!priority(t.rank) || keptPriority >= maxPrioritySlots || p.evict.size() >= b.maxEvictions || victims.empty())
                break;
            const auto farthest = std::max_element(victims.begin(), victims.end(), [](const Victim &a, const Victim &b) { return a.d < b.d; });
            // Avoid swapping a close, visible walker for an ordinary distant
            // simulation grant. Keep scanning for officers and other emergencies.
            if (!farthest->creating && farthest->d < 25.f && t.d > farthest->d + 5.f &&
                candidate.kind == WorldEntityV1::kindNpcPed && !candidate.state) continue;
            p.evict.push_back(farthest->entity);
            --kept;
            if (farthest->creating) inFlight -= inFlight ? 1 : 0;
            else live -= live ? 1 : 0;
            victims.erase(farthest);
            if (kept >= maxSlots || live + inFlight >= b.maxLive || inFlight >= b.maxInFlight) break;
        }
        if (ambientDress) --dressOpen;
        p.create.push_back(t.i);
        ++kept;
        ++inFlight;
        keptPriority += priority(t.rank);
    }
    return p;
}

/// A fixed cadence that never drifts and never bursts: due at most once per period, the next slot one period after the
/// last slot (or now, after a gap of more than one period).
struct Cadence {
    std::uint64_t periodMs{};
    std::uint64_t next{};
    bool due(std::uint64_t nowMs) {
        if (next && nowMs < next) return false;
        next = next && nowMs - next < periodMs ? next + periodMs : nowMs + periodMs;
        return true;
    }
};
/// 0.2.43 world-sync fix: owned people reported at 10 Hz (was 5): smoother copies on every other screen.
/// Now 8 times a second, and cars every 105 ms (traffic_roles.hpp): people and cars at 10 Hz each were exactly the 20
/// records a second a server before 0.2.46 takes from one game, so it dropped one of them about every second (a 200 ms
/// gap for every car or person this game runs; server/sample_window.hpp). 8 + 9.5 a second leaves that server room; a
/// person covers 16 cm between two reports. The pose is read on the pass that reports it (reportPass).
inline constexpr std::uint64_t poseEveryMs = 50, reportEveryMs = 125, statsEveryMs = 10000;
/// One pass of an owner host: whether to read the owned poses and whether to report them. A report always goes out
/// with poses read on the same pass: the two cadences are no longer multiples, and a report of a pose read up to 50 ms
/// earlier put every copy that far back, differently each time.
struct ReportPass {
    bool read{}, report{};
};
inline ReportPass reportPass(Cadence &reads, Cadence &reports, std::uint64_t nowMs) {
    ReportPass p;
    p.report = reports.due(nowMs);
    p.read = reads.due(nowMs) || p.report;
    return p;
}

/// The owner report: every owned entity this game holds, with the server's grant echoed and its last read pose.
struct Owned {
    std::uint64_t entity{}, grant{};
    NativePose pose{};
    Vec3f velocity{};
    bool created{}, failed{};
};
inline OwnedReportV1 report(const std::vector<Owned> &owned, std::uint64_t sequence) {
    OwnedReportV1 r{};
    r.sequence = sequence;
    for (const auto &o : owned) {
        if (r.count >= OwnedReportV1::capacity) break;
        auto &e = r.entries[r.count++];
        e.entity = o.entity;
        e.grant = o.grant;
        e.x = o.pose.x; e.y = o.pose.y; e.z = o.pose.z;
        e.heading = headingDegrees(o.pose.radians);
        e.vx = o.velocity.x; e.vy = o.velocity.y; e.vz = o.velocity.z;
        e.created = o.created;
        e.failed = o.failed;
    }
    return r;
}
/// The velocity between two pose reads (native units per second); zero without a usable interval or past maxSpeed.
inline Vec3f velocityOf(NativePose before, NativePose now, std::uint64_t dtMs, float maxSpeed = 40.f) {
    if (!dtMs || dtMs > 1000) return {};
    const float s = 1000.f / float(dtMs);
    Vec3f v{(now.x - before.x) * s, (now.y - before.y) * s, (now.z - before.z) * s};
    return std::hypot(v.x, v.y, v.z) <= maxSpeed ? v : Vec3f{};
}

/// 0.2.43 world-sync fix (two-client test: people dropping from the sky). Where to create a person: the server's
/// spot is learned from players and NPCs (root height) and from pavement probes (ground height); one learned mid-air or
/// under a surface made it fall from the sky or through the street. `ground`: the ground found under the spot
/// (probed from groundProbeUp above it; `found` false: not known). Far above the ground (or below it): one root
/// height above the ground; otherwise the spot as it is (it is on the ground already).
inline constexpr float pedRootAboveGround = 1.f, groundProbeNear = .5f, groundProbeUp = 3.f, airborneAbove = 1.4f, groundSearchDown = 60.f;  // airborneAbove 2.5 -> 1.4 (live test 15:30: people "dropping from slightly in the air")
inline bool usableGround(float requested, bool found, float ground) {
    return found && std::isfinite(requested) && std::isfinite(ground) &&
           ground <= requested + groundProbeUp + .01f && ground >= requested - groundSearchDown;
}
inline float spawnZ(float requested, bool found, float ground) {
    if (!usableGround(requested, found, ground)) return requested;
    if (ground < requested - airborneAbove || ground > requested + .3f) return ground + pedRootAboveGround;
    return requested;
}
/// A person placed to stand somewhere (a supplier, a clerk) goes back there: people walking into them push them metres
/// away (game test 12-24), and a talk leaves them turned round. Asked every checkMs by the game that runs them.
/// Off the post for maxOffMs at most: a counter or a wall in the way (the cafe clerk, driven 14 m off, walked against it
/// all day, 3 m short) ends with `place`, straight onto the post. At once after one failed walk when nobody would see it.
struct PostKeeper {
    enum class Do : std::uint8_t { nothing, walk, straight, turn, stand, place };
    static constexpr std::uint64_t checkMs = 2000, walkMs = 12000, turnMs = 1500, restMs = 60000, stuckMs = 4000, maxOffMs = 28000;
    static constexpr float awayM = 1.f, farM = 30.f, levelM = 2.f, turnedRad = .45f, straightM = 2.f, gainM = .5f;
    static constexpr unsigned maxTries = 3, maxFailed = 2;

    /// `pose`: where they are; `post`: where they were placed; `unseen`: no player would see them jump.
    /// walk: round what is in the way; straight: the last steps; stand: the walk or the turn is over, their own task again.
    Do step(std::uint64_t now, const NativePose &pose, const NativePose &post, bool unseen = false) {
        if (now < next_) return Do::nothing;
        const float away = std::hypot(pose.x - post.x, pose.y - post.y);
        const bool level = std::abs(pose.z - post.z) <= levelM, there = away <= awayM && level;
        if (!level && doing_ != Do::nothing) doing_ = Do::nothing, settling_ = false;
        if (doing_ == Do::walk && !there) {
            if (std::hypot(pose.x - x_, pose.y - y_) >= gainM) x_ = pose.x, y_ = pose.y, movedAt_ = now;
            if (now < until_ && now - movedAt_ < stuckMs) { next_ = now + 250; return Do::nothing; }
            if (from_ - away < gainM) ++failed_;
        }
        if (doing_ != Do::nothing) {
            if (doing_ == Do::walk && there && now < until_ && !settling_) {  // the last steps of the walk
                settling_ = true;
                next_ = now + 1000;
                return Do::nothing;
            }
            doing_ = Do::nothing;
            settling_ = false;
            next_ = now + checkMs;
            return Do::stand;
        }
        next_ = now + checkMs;
        if (!pose.valid() || !post.valid()) return Do::nothing;
        if (!level) return place(now);  // fell through a floor that was not there, or out of their room: no way to walk
        const bool turned = std::abs(std::remainder(pose.radians - post.radians, 2.f * std::numbers::pi_v<float>)) > turnedRad;
        if (there) {
            failed_ = places_ = 0;
            offSince_ = 0;
            if (!turned) { tries_ = 0; return Do::nothing; }
            if (tries_ >= maxTries) {  // they cannot turn: not all day
                tries_ = 0;
                next_ = now + restMs;
                return Do::nothing;
            }
            ++tries_;
            doing_ = Do::turn;
            next_ = now + turnMs;
            return doing_;
        }
        if (!offSince_) offSince_ = now;
        const bool walkable = away <= farM;  // not streets away
        const unsigned failed = failed_ + !walkable;
        if (failed >= maxFailed || (unseen && failed) || now - offSince_ >= (walkable ? maxOffMs : checkMs)) return place(now);
        if (!walkable) return Do::nothing;
        doing_ = Do::walk;
        until_ = now + walkMs;
        from_ = away;
        x_ = pose.x, y_ = pose.y, movedAt_ = now;
        next_ = now + 250;
        return away > straightM ? Do::walk : Do::straight;
    }
    bool busy() const { return doing_ != Do::nothing; }
    /// Someone talks to them, or they fight or fall: whatever they did for their post is over; asked again after a while.
    void interrupted(std::uint64_t now) {
        doing_ = Do::nothing;
        settling_ = false;
        offSince_ = 0;
        next_ = now + checkMs;
    }

  private:
    Do place(std::uint64_t now) {
        if (++places_ >= maxTries) places_ = 0, next_ = now + restMs;  // something throws them out again
        return Do::place;
    }
    Do doing_{Do::nothing};  // walk for both ways of walking
    bool settling_{};
    unsigned tries_{}, failed_{}, places_{};
    float from_{}, x_{}, y_{};
    std::uint64_t next_{}, until_{}, movedAt_{}, offSince_{};
};
/// A placed person stands frozen on the post until there is a reason to move. The cafe clerk (12-24) was made 1.4 s before
/// the game had the shop's interior, fell 19 m through the floor and died of it: nobody is let go before the ground under
/// the post is there. A new body, an owner change and a person put back all start over with that.
/// Nobody hangs there for ever either: with the place streamed in and no floor found for floorWaitMs they are let go under
/// protection. Who still stands on the post after trialMs has a floor; who does not is put back, and tried again later.
struct PostHold {
    enum class Do : std::uint8_t { nothing, freeze, seat, release, trial };
    enum class Ground : std::uint8_t { waiting, noFloor, there };  // the place streams in; it is there without a floor; all there
    static constexpr std::uint64_t calmMs = 3000, floorWaitMs = 5000, trialMs = 1500, maxWaitMs = 60000, settleMs = 400;
    static constexpr std::uint64_t unseenMs = 1000;  ///< nobody sees them yet: no need to wait for calmMs
    static constexpr float offM = .15f, liftedM = .5f;

    /// How they stand. `off`: how far their middle is from standing on the floor there (0: not known); `unseen`: not shown yet;
    /// `taken`: a player is on the post.
    struct Stance {
        float off{};
        bool unseen{}, taken{};
        bool level() const { return !(std::abs(off) > offM); }
    };

    /// `reason`: attended, attacked, frightened (or the server gave them a state); `onPost`: within a step of it;
    /// `ground()`: asked only when the answer counts.
    /// freeze: as they stand; seat: on the post itself, frozen; release: free; trial: free, still protected.
    /// Never frozen in the air (Washed Ashore, 12-24: she stood 1 m up for good): off the floor they are seated on it.
    template <class Look> Do step(std::uint64_t now, bool reason, bool onPost, Look ground, const Stance &s = {}) {
        if (reason) reasonAt_ = now;
        if (!firm_) {
            const Ground g = ground();
            if (g == Ground::there) return firm(now, false);
            if (trialAt_) {
                if (onPost && now - trialAt_ < trialMs) return Do::nothing;
                if (onPost) return firm(now, true);
                trialAt_ = 0, noFloorAt_ = now;  // no floor indeed
                waitMs_ = std::min(waitMs_ * 2, maxWaitMs);
                frozen_ = true;
                return Do::seat;
            }
            if (g == Ground::waiting) noFloorAt_ = 0;
            else if (!noFloorAt_) noFloorAt_ = now;
            else if (now - noFloorAt_ >= waitMs_ && onPost) {
                trialAt_ = now;
                frozen_ = false;
                return Do::trial;
            }
            if (frozen_ && onPost) return Do::nothing;
            frozen_ = true;
            return onPost && s.level() ? Do::freeze : Do::seat;
        }
        if (s.unseen && !frozen_ && onPost && !s.level() && now - firmAt_ >= unseenMs) return s.taken ? Do::nothing : lower(s);
        if (reason) return frozen_ && free(now, ground) ? Do::release : Do::nothing;
        if (frozen_ || !onPost || now - reasonAt_ < calmMs) return Do::nothing;
        if (!s.level()) return s.taken ? Do::nothing : lower(s);  // on a player's head: once they step aside
        frozen_ = true;
        return Do::freeze;
    }
    /// They have to move now (walk back, turn). False: the ground is not there, they stay as they are.
    template <class Look> bool free(std::uint64_t now, Look ground) {
        if (!firm_) return false;
        if (frozen_) {
            const Ground g = ground();
            if (g != Ground::there && !(g == Ground::noFloor && proven_)) { firm_ = false; return false; }  // streamed out meanwhile
        }
        frozen_ = false;
        reasonAt_ = now;
        return true;
    }
    /// Thrown or carried: free, and not put back before they have been calm for a while.
    void thrown(std::uint64_t now) { frozen_ = false, reasonAt_ = now; }
    /// Put on the post, frozen: the ground there has to prove itself again.
    void placed() { firm_ = proven_ = false, frozen_ = true, trialAt_ = noFloorAt_ = 0; }
    /// Before this nothing may hurt them: a fall is not a death.
    bool firm() const { return firm_; }
    bool frozen() const { return frozen_; }
    /// Their feet are on the floor: a new body may be seen (before, it hangs there in the pose of a fall).
    bool settled(std::uint64_t now, float off = 0) const { return firm_ && now - firmAt_ >= settleMs && Stance{off}.level(); }
    /// Something there lifts whoever is let go: they stay frozen on the floor and turn frozen (FrozenTurn); a hit lets them go.
    bool lifted() const { return lifted_; }

  private:
    Do lower(const Stance &s) {
        lifted_ = lifted_ || s.off > liftedM;
        frozen_ = true;
        return Do::seat;
    }
    Do firm(std::uint64_t now, bool proven) {
        firm_ = true, proven_ = proven, frozen_ = false;
        firmAt_ = reasonAt_ = now;  // free for calmMs: the feet settle on the floor
        trialAt_ = noFloorAt_ = 0;
        waitMs_ = floorWaitMs;
        return Do::release;
    }
    bool firm_{}, frozen_{}, proven_{}, lifted_{};
    std::uint64_t reasonAt_{}, firmAt_{}, noFloorAt_{}, trialAt_{}, waitMs_{floorWaitMs};
};
/// Somebody who has to stay frozen (PostHold::lifted) turns by their heading alone, no task: to the player they deal with, and
/// back to the post's heading afterwards. A body turns, it does not snap.
struct FrozenTurn {
    static constexpr float radPerS = 3.f, doneRad = .02f;
    /// The heading from (x, y) towards (tx, ty), as a pose has it: 0 is +y, counter-clockwise.
    static float towards(float x, float y, float tx, float ty) { return std::atan2(x - tx, ty - y); }
    void look(float radians, std::uint64_t until) { to_ = radians, until_ = until; }
    /// The next heading, or nothing when they stand right. `post`: the heading of their place.
    std::optional<float> step(std::uint64_t now, float radians, float post) {
        const float dt = at_ && now > at_ ? std::min(float(now - at_) / 1000.f, .1f) : 0.f;
        at_ = now;
        if (!until_) return std::nullopt;
        const bool back = now >= until_;
        const float left = std::remainder((back ? post : to_) - radians, 2.f * std::numbers::pi_v<float>);
        if (!(std::abs(left) > doneRad)) {
            if (back) until_ = 0;
            return std::nullopt;
        }
        return radians + std::clamp(left, -radPerS * dt, radPerS * dt);
    }

  private:
    float to_{};
    std::uint64_t until_{}, at_{};
};
/// The floor under a person placed at `z` (their middle, pedRootAboveGround over it): a step lower or higher at most.
/// `probe(from, ground)` looks down from `from`, writes the height and says whether it found one, as in groundOf.
/// The probe runs before the height is read: as two arguments of one call MSVC copied the height first (12-24: everybody
/// hung in the air).
struct PostFloor {
    bool found{};
    float ground{NAN};  ///< what the probe saw, also when it is not theirs
    float stand{};      ///< the height to stand at: on the floor, else the post's own
};
template <class Probe> PostFloor postFloor(float z, Probe probe) {
    PostFloor f;
    f.stand = z;
    const bool hit = probe(z + groundProbeNear, f.ground);
    f.found = hit && std::isfinite(f.ground) && std::abs(z - pedRootAboveGround - f.ground) <= 1.3f;
    if (f.found) f.stand = f.ground + pedRootAboveGround;
    return f;
}
/// The ground a spot belongs to. `probe(from, ground)` looks down from `from`: true when it found one. First from just
/// above the spot: what is within reach there is its floor, and an awning, a balcony or a low roof overhead is not (in the
/// game, 12-24: people meant for the pavement stood on an awning). Only with no floor there from groundProbeUp, for a spot
/// under the pavement or in mid-air. False: not known.
template <class Probe> bool groundOf(float requested, Probe probe, float &ground) {
    if (float near_ = NAN; probe(requested + groundProbeNear, near_) && usableGround(requested, true, near_) &&
                           near_ >= requested - airborneAbove && near_ <= requested + groundProbeNear + .01f) {
        ground = near_;
        return true;
    }
    float far_ = NAN;
    if (!probe(requested + groundProbeUp, far_) || !usableGround(requested, true, far_)) return false;
    ground = far_;
    return true;
}
/// Reuse a successful surface correction only locally. A missed probe must not pin stale height.
struct GroundCorrection {
    NativePose last{};
    std::uint64_t atUs{};
    float height{};

    template<class Probe>
    float walkingZ(NativePose target, std::uint64_t nowUs, Probe probe) {
        if (atUs && nowUs >= atUs && nowUs - atUs < 250000 &&
            std::hypot(target.x - last.x, target.y - last.y, target.z - last.z) < .5f)
            return height;
        height = probe(target);
        last = target;
        atUs = height != target.z ? nowUs : 0;
        return height;
    }
};

/// 0.2.43 world-sync fix ("NPCs pop in out of nowhere"): a person or car appears with a fade (alpha 0 -> 255 over
/// fadeInMs), as GTA Online's network fade, instead of at once. The alpha `sinceMs` into the fade (255: done).
inline constexpr std::uint64_t fadeInMs = 700;
inline int fadeAlpha(std::uint64_t sinceMs, std::uint64_t fadeMs = fadeInMs) {
    if (!fadeMs || sinceMs >= fadeMs) return 255;
    return int(51 + (255 - 51) * sinceMs / fadeMs);  // from 20%: a first frame is never fully invisible
}
/// 0.2.48 (2026-12-26): where the player looks, only this game knows. The server
/// keeps new people out of a cone before the player's body; the camera often looks elsewhere, and a person that comes
/// into a full view late can be any distance away. As cars (traffic::deferVisible): a person of the street is not made
/// where the player sees the spot. From openSeenM a fade is hardly noticed; down to lateSeenM only after lateSeenMs;
/// nearer it waits until the player looks away or something stands between, nearSeenMs at the longest: the server may have
/// given it to this game, and it stands still for the others until this game runs it (its lease ends after 10 s).
inline constexpr float openSeenM = 60.f, lateSeenM = 35.f;
inline constexpr std::uint64_t lateSeenMs = 2000, nearSeenMs = 7000;
inline bool waitUnseen(bool seen, float metres, std::uint64_t waitedMs) {
    if (!seen || !std::isfinite(metres)) return false;
    return metres < openSeenM && waitedMs < (metres >= lateSeenM ? lateSeenMs : nearSeenMs);
}
/// One the player has just seen and this game let go of (ViceHook lost it, another role) comes back in plain sight.
inline constexpr std::uint64_t seenBeforeMs = 5000;
/// One that is made already (its clothes took seconds, or the player turned round meanwhile) is still unseen: the fade
/// starts once the player looks elsewhere, after lingerUnseenMs at the latest. It is there for bullets and bumps, so it never
/// stays unseen for longer, nor within reach.
inline constexpr std::uint64_t lingerUnseenMs = 2500;
inline bool lingerUnseen(bool seen, float metres, std::uint64_t waitedMs) {
    return seen && std::isfinite(metres) && metres > 6.f && metres < lateSeenM && waitedMs < lingerUnseenMs;
}
/// 0.2.43 churn fix (two-client test 2026-12-18: 390 + 249 people the server removed and 150 + 203 taken out of
/// a full view, each gone from the screen at once): a person whose entity left the record fades out over fadeOutMs, from
/// the alpha it had (`fromAlpha`, below 255 while it was still fading in), then goes. 0: gone.
// Replica follow trace 2026-12-19: 3013 nudges in 3351 frames, 367/376 travel
// renewals without gait. Let the task take its first stride before moving the root.
// The drive observation describes the previous command, never the one just sent.
struct ReplicaStride {
    std::uint64_t started{}, recovered{};
    unsigned misses{};
    std::uint64_t lastAttempt{}, lastAssist{};
    unsigned stalls{};
    // Only independent in-flight reads count. Task renewals sample a different moment.
    bool assist(std::uint64_t nowUs, int gait) {
        if (gait != 0 || !started) { stalls = 0; return false; }
        if (++stalls < 2 || (lastAttempt && nowUs - lastAttempt < 1500000)) return false;
        lastAttempt = nowUs;
        stalls = 0;
        return true;
    }
    // Invalid handles, occupied seats or failed calls earn no movement grace.
    void assisted(std::uint64_t nowUs) {
        if (started && lastAttempt == nowUs) lastAssist = nowUs;
    }
    bool holdCorrection(std::uint64_t nowUs, float distance) const {
        // Leave a short window for the first stride. Do not defer large corrections.
        return started && (distance < 1.2f || (distance < 2.f && nowUs - started < 450000) ||
                           (lastAssist && nowUs - lastAssist < 350000 && distance < 2.4f));
    }
    bool accepted(std::uint64_t nowUs, bool travel, int priorGait) {
        if (!travel || !started) {
            started = travel ? nowUs : 0;
            stalls = 0;
            lastAttempt = lastAssist = 0;
            misses = 0;
            return false;
        }
        misses = priorGait == 0 ? misses + 1 : 0;
        if (misses < 2 || (recovered && nowUs - recovered < 2000000)) return false;
        recovered = started = nowUs;
        misses = 0;
        return true;
    }
};

// A moving pedestrian may be ready to render before the travel task actually starts.
// Poll briefly on the gameplay thread. Never permanently hide a stalled or unsupported replica.
struct FirstGait {
    std::uint64_t started{}, checked{};
    bool timedOut{};
    template<class Observe>
    bool wait(std::uint64_t now, Observe observe) {
        if (!started) started = now;
        if (now - started >= 1200) { timedOut = true; return false; }
        if (checked && now - checked < 100) return true;
        checked = now;
        return !observe();
    }
};
inline int leaveAlpha(bool held, bool fading, bool faded, std::uint64_t sinceMs) {
    if (held) return 0;
    return faded || !fading ? 255 : fadeAlpha(sinceMs);
}
inline constexpr std::uint64_t fadeOutMs = 700;
inline int fadeOutAlpha(std::uint64_t sinceMs, int fromAlpha = 255, std::uint64_t fadeMs = fadeOutMs) {
    fromAlpha = std::clamp(fromAlpha, 0, 255);
    if (!fadeMs || sinceMs >= fadeMs) return 0;
    return int(fromAlpha - std::uint64_t(fromAlpha) * sinceMs / fadeMs);
}
/// The fade-in time that fadeAlpha() turns into `alpha`: a person that comes back while fading out fades in again from
/// where it is, without a jump.
inline std::uint64_t fadeInSince(int alpha, std::uint64_t fadeMs = fadeInMs) {
    if (alpha <= 51) return 0;
    if (alpha >= 255) return fadeMs;
    return std::uint64_t(alpha - 51) * fadeMs / std::uint64_t(255 - 51);
}

/// Area models (2026-12-18): the game's own people and cars near the player, as the server learns the area's
/// models from them. One report per model per repeatMs, at most one every everyMs in all.
class ZoneSampler {
  public:
    static constexpr std::uint64_t everyMs = 600, repeatMs = 120000;
    static constexpr std::size_t most = 96;
    bool due(std::uint64_t model, std::uint64_t nowMs) {
        if (!model || (last_ && nowMs - last_ < everyMs)) return false;
        for (auto &r : recent_)
            if (r.model == model) {
                if (nowMs - r.at < repeatMs) return false;
                r.at = nowMs, last_ = nowMs;
                return true;
            }
        if (recent_.size() >= most) recent_.erase(recent_.begin());
        recent_.push_back({model, nowMs});
        last_ = nowMs;
        return true;
    }

  private:
    struct Recent { std::uint64_t model, at; };
    std::vector<Recent> recent_;
    std::uint64_t last_{};
};

/// The population gate: true once on the frame it turns on (the one CLEAR_AREA), the state kept until it turns off.
struct Gate {
    bool on{};
    bool rise(bool wanted) {
        const bool r = wanted && !on;
        on = wanted;
        return r;
    }
};

/// 0.2.43 fix (empty world): the hand-over from the game's own people (or cars) to the server's, gradual and reversible.
/// `level` 0: the game's own at their density; 1: only the server's. It follows the share of a full street the server's
/// make here now (live / full): up as they are created (at most riseFullS for 0 -> 1), and, once they have been short for
/// holdMs (not a migration or a re-creation), down to that share again within fallFullS, so the game's own come back
/// when the server reports nothing or its entities cannot be created. The street is never empty.
struct Handover {
    float level{};
    std::uint64_t lastMs{}, lowSince{};
    bool wasFull{};  ///< the level reached refillFrom since it was last 0 (the game refills its street when it drops to 0)
    static constexpr std::uint64_t holdMs = 3000;
    static constexpr float riseFullS = 4.f, fallFullS = 3.f, refillFrom = .5f;
    /// One pass: `live` server entities shown here now, `full` how many make a full street. True on the pass the level
    /// comes back to 0 after it was at least refillFrom (the moment to refill the game's own population at once).
    bool update(unsigned live, unsigned full, std::uint64_t nowMs) {
        const float target = full ? std::min(1.f, float(live) / float(full)) : 0.f;
        const float dt = lastMs && nowMs > lastMs ? std::min(1.f, float(nowMs - lastMs) / 1000.f) : 0.f;
        lastMs = nowMs;
        if (target >= level) {
            lowSince = 0;
            level = std::min(target, level + dt / riseFullS);
        } else {
            if (!lowSince) lowSince = nowMs;
            if (nowMs - lowSince >= holdMs) level = std::max(target, level - dt / fallFullS);
        }
        if (level >= refillFrom) wasFull = true;
        if (level <= 0.f && wasFull) {
            wasFull = false;
            return true;
        }
        return false;
    }
    /// The game's own density this frame: `nominal` (the world-state value, 1 without one) scaled down by the level.
    float density(float nominal) const { return std::max(0.f, nominal) * (1.f - level); }
};

/// The units of a heading the game returns from a node query (GET_CLOSEST_VEHICLE_NODE_WITH_HEADING): GTA V's are
/// degrees, this build's entity headings are radians. Degrees as soon as one reading is beyond 2 pi; radians when 20
/// readings (roads in every direction) all stayed within it. IN-GAME CHECK: which one GTA VI's node query returns.
struct HeadingUnits {
    unsigned seen{};
    float widest{};
    void observe(float h) {
        if (!std::isfinite(h)) return;
        ++seen;
        widest = std::max(widest, std::abs(h));
    }
    bool known() const { return widest > 6.3f || seen >= 20; }
    bool degrees() const { return widest > 6.3f; }
    /// The native heading in degrees (the convention of WorldEntityV1 / SpotV1).
    float toDegrees(float h) const { return degrees() ? h : h * 180.f / std::numbers::pi_v<float>; }
};

/// Where to look for spots next (0.2.43 fix): points spread evenly over a ring around the player, from a fixed
/// sequence (no randomness of the game's own, so the probing is the same on every run).
struct Scout {
    std::uint32_t seed = 0x9E3779B9u;
    float next01() {
        seed = seed * 1664525u + 1013904223u;
        return float(seed >> 8) / 16777216.f;
    }
    /// A point between minR and maxR of (x, y) (uniform over the ring's area).
    void around(float x, float y, float minR, float maxR, float &outX, float &outY) {
        const float a = next01() * 2.f * std::numbers::pi_v<float>;
        const float r = std::sqrt(minR * minR + (maxR * maxR - minR * minR) * next01());
        outX = x + r * std::cos(a);
        outY = y + r * std::sin(a);
    }
};
/// An area-uniform 40..190 m sweep almost never visits a short loaded street.
/// Split the same query budget between local, middle and outer rings. After a
/// long jump start locally again. Query points are never sent as lane positions.
struct RoadScout {
    Scout sequence{};
    unsigned phase{}, attempts{}, hits{};
    float lastX{}, lastY{};
    unsigned misses{}, alternateQueries{}, alternateHits{};
    bool alternateUnavailable{};
    // Probe around observed streets, without turning a parked vehicle or a
    // proposed coordinate into a lane. The game must return a real road node.
    float focusX{}, focusY{}, bayX{}, bayY{};
    unsigned focusLeft{}, bayLeft{}, focusedQueries{};
    void hint(float x, float y, bool lane) {
        if (!std::isfinite(x) || !std::isfinite(y) || (x == 0.f && y == 0.f)) return;
        if (lane) { focusX = x; focusY = y; focusLeft = 12; }
        else { bayX = x; bayY = y; bayLeft = 4; }
    }
    // Give both node filters a complete ring sweep on sparse maps, using
    // the existing one-query budget. A normal road hit ends the fallback.
    int filter() {
        const bool alternate = !alternateUnavailable && misses >= 12 && ((misses - 12) / 4) % 2 == 0;
        ++misses;
        if (alternate) ++alternateQueries;
        return alternate ? 1 : 0;
    }
    void found(int mode) {
        ++hits;
        if (mode == 1) ++alternateHits;
        else misses = 0;
    }
    bool next(float px, float py, float &x, float &y) {
        const bool moved = attempts && std::hypot(px-lastX, py-lastY) > 240.f;
        if (moved) phase = attempts = hits = misses = alternateQueries = alternateHits = 0;
        if (moved) focusLeft = bayLeft = focusedQueries = 0;
        lastX = px;
        lastY = py;
        ++attempts;
        const unsigned ring = phase++ % 4;
        if (ring == 0) sequence.around(px, py, 10.f, 55.f, x, y);
        else if (ring == 2) sequence.around(px, py, 55.f, 110.f, x, y);
        else sequence.around(px, py, 110.f, 190.f, x, y);
        // Use at most one in four existing calls, rotating through all rings.
        // Keep the broad sweep even when one node is found over and over.
        if ((attempts - 1) % 4 == ((attempts - 1) / 16) % 4 && (focusLeft || bayLeft)) {
            const bool lane = focusLeft != 0;
            if (lane) --focusLeft; else --bayLeft;
            const float angle = 2.39996323f * float(focusedQueries % 997);
            const float radius = float(8 + 6 * (focusedQueries % 4));
            const float fx = (lane ? focusX : bayX) + radius * std::cos(angle);
            const float fy = (lane ? focusY : bayY) + radius * std::sin(angle);
            ++focusedQueries;
            const auto d = std::hypot(fx - px, fy - py);
            if (d >= 10.f && d <= 190.f) { x = fx; y = fy; }
        }
        return moved;
    }
};
/// A spot the game found, kept when it is a real place: finite, within `range` of where it was asked and of the player
/// (`px`, `py`, `pz`; height within `height`), and not on top of one already in `list` (within `spacing`).
template <class List>
inline bool keepSpot(const List &list, unsigned count, float x, float y, float z, float px, float py, float pz, float range,
                     float height, float spacing) {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return false;
    if (std::hypot(x - px, y - py) > range || std::abs(z - pz) > height) return false;
    if (x == 0.f && y == 0.f) return false;  // an untouched out-value
    for (unsigned i = 0; i < count; ++i)
        if (std::hypot(list[i].x - x, list[i].y - y) < spacing) return false;
    return true;
}

/// The 10 s stats line: replica error (metres, sampled per followed frame) and creation time (ms) p95.
struct Stats {
    double errorSum{};
    unsigned errorFrames{};
    float errorMax{};
    std::vector<std::uint32_t> spawnMs;
    void error(float m) {
        if (!std::isfinite(m)) return;
        errorSum += m;
        ++errorFrames;
        errorMax = std::max(errorMax, m);
    }
    void spawned(std::uint64_t ms) {
        if (spawnMs.size() < 4096) spawnMs.push_back(std::uint32_t(std::min<std::uint64_t>(ms, 0xFFFFFFFFu)));
    }
    double errorMean() const { return errorFrames ? errorSum / errorFrames : 0.0; }
    /// Nearest-rank p95 (0 without samples).
    std::uint32_t spawnP95() const {
        if (spawnMs.empty()) return 0;
        auto v = spawnMs;
        std::sort(v.begin(), v.end());
        const std::size_t rank = (v.size() * 95 + 99) / 100;
        return v[std::max<std::size_t>(rank, 1) - 1];
    }
    void reset() { *this = {}; }
};

}  // namespace sixm::larp::npc
