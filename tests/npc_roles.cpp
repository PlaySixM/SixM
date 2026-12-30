// Shared pedestrians (0.2.43): the game module's pure NPC rules (adapters/larp/npc_roles.hpp).
#include "adapters/larp/npc_roles.hpp"
#include "adapters/larp/ambient_rules.hpp"
#include "adapters/larp/place_readback.hpp"
#include "adapters/larp/teleport_curtain.hpp"
#include "adapters/larp/death_screen.hpp"
#include "adapters/larp/home_door.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstddef>
#include <cstring>
#include <functional>
#include <iostream>
#include <numbers>
#include <string>
#include <vector>

using namespace sixm;
using namespace sixm::larp;
using namespace sixm::larp::npc;

namespace {
int failures = 0;
void check(bool ok, const std::string &what) {
    if (!ok) {
        ++failures;
        std::cerr << "failed: " << what << "\n";
    }
}
WorldEntityV1 ped(std::uint64_t entity, float x, std::uint8_t role = WorldEntityV1::roleReplica, std::uint32_t look = 0) {
    WorldEntityV1 e{};
    e.entity = entity;
    e.generation = 1;
    e.kind = WorldEntityV1::kindNpcPed;
    e.role = role;
    e.model = 0x1234;
    e.look = look;
    e.x = x;
    return e;
}
WorldEntitiesV1 record(std::initializer_list<WorldEntityV1> list) {
    WorldEntitiesV1 r{};
    r.epoch = 7;
    r.writtenUs = 1000;
    for (const auto &e : list) r.entries[r.count++] = e;
    return r;
}
Held held(const WorldEntityV1 &e, std::uint8_t role = WorldEntityV1::roleReplica) {
    return {e.entity, e.generation, role, e.model, e.look, false};
}
Budget open(unsigned creates = 8) { return {0, 0, 64, 64, creates}; }

void roles() {
    check(effectiveRole(WorldEntityV1::roleOwner, true) == WorldEntityV1::roleOwner, "roles: owner with the handle export");
    check(effectiveRole(WorldEntityV1::roleOwner, false) == WorldEntityV1::roleReplica, "roles: owner without it is a copy");
    check(effectiveRole(WorldEntityV1::roleReplica, true) == WorldEntityV1::roleReplica, "roles: replica stays replica");
    const auto k = keyFor(9, 0);
    check(k.session == keySession && k.session && k.world && k.generation == 1 && k.entity == 9,
          "roles: key never zero (ViceHook refuses zero fields), own session");
    // v0: a role change is delete + re-create
    auto r = record({ped(1, 5, WorldEntityV1::roleOwner)});
    auto p = plan({held(r.entries[0], WorldEntityV1::roleReplica)}, r, {}, true, open());
    check(p.release.size() == 1 && p.release[0] == 1 && p.create.size() == 1 && p.create[0] == 0,
          "roles: replica -> owner releases and creates again");
    p = plan({held(r.entries[0], WorldEntityV1::roleReplica)}, r, {}, false, open());
    check(p.release.empty() && p.create.empty(), "roles: owner order without handle export keeps the replica");
    r.entries[0].role = WorldEntityV1::roleReplica;
    p = plan({held(r.entries[0], WorldEntityV1::roleOwner)}, r, {}, true, open());
    check(p.release.size() == 1 && p.create.size() == 1, "roles: owner -> replica releases and creates again");
    // generation, model and look changes re-create; gone entities go
    auto changed = r;
    changed.entries[0].generation = 2;
    p = plan({held(r.entries[0])}, changed, {}, true, open());
    check(p.release.size() == 1 && p.create.size() == 1, "roles: a new generation re-creates");
    changed = r;
    changed.entries[0].look = 3;
    p = plan({held(r.entries[0])}, changed, {}, true, open());
    check(p.release.size() == 1, "roles: a new look re-creates");
    p = plan({held(r.entries[0])}, record({}), {}, true, open());
    check(p.release.size() == 1 && p.create.empty(), "roles: an entity the record no longer has is released");
    p = plan({held(r.entries[0])}, r, {}, true, open());
    check(p.release.empty() && p.create.empty(), "roles: unchanged keeps");
}

void nearest() {
    auto r = record({ped(1, 80), ped(2, 10), ped(3, 40), ped(4, -20)});
    auto p = plan({}, r, {}, true, open());
    check(p.create.size() == 4 && r.entries[p.create[0]].entity == 2 && r.entries[p.create[1]].entity == 4 &&
              r.entries[p.create[2]].entity == 3 && r.entries[p.create[3]].entity == 1,
          "nearest: creations nearest first");
    p = plan({}, r, {}, true, open(1));
    check(p.create.size() == 1 && r.entries[p.create[0]].entity == 2, "nearest: per-pass cap takes the nearest");
    p = plan({}, r, {35, 0, 0, 0}, true, open(1));
    check(p.create.size() == 1 && r.entries[p.create[0]].entity == 3, "nearest: measured from the viewer");
    auto burst = record({ped(1, 2, WorldEntityV1::roleOwner), ped(2, 10), ped(3, 40), ped(4, 20)});
    burst.entries[2].kind = WorldEntityV1::kindPolicePed;
    burst.entries[3].state = 1;
    auto busy = open(1);
    busy.dressOpen = 0;
    p = plan({held(burst.entries[1])}, burst, {}, true, busy);
    check(p.release.empty() && p.evict.empty() && p.create.size() == 1 && p.create[0] == 2,
          "wardrobe backlog preserves residents and admits police ahead of waiting ambient owners");
    burst.entries[2].kind = WorldEntityV1::kindNpcPed;
    p = plan({}, burst, {}, true, busy);
    check(p.create.size() == 1 && p.create[0] == 3, "active encounters bypass the ambient dress queue");
    busy.dressOpen = 1;
    p = plan({}, burst, {}, true, busy);
    check(p.create.size() == 1 && p.create[0] == 0, "ambient owner admitted as soon as a dressing slot opens");
    busy.maxCreates = 4;
    p = plan({}, r, {}, true, busy);
    check(p.create.size() == 1 && p.create[0] == 1, "one remaining dress slot admits only the nearest ambient ped");
    // ViceHook limits
    p = plan({}, r, {}, true, {2, 10, 2, 64, 8});
    check(p.create.empty(), "nearest: two in flight already -> none");
    p = plan({}, r, {}, true, {1, 10, 2, 64, 8});
    check(p.create.size() == 1, "nearest: one in flight -> one more");
    p = plan({}, r, {}, true, {0, 63, 2, 64, 8});
    check(p.create.size() == 1, "nearest: live + in flight stay under max_live");
    std::vector<Held> mine{held(r.entries[0]), held(r.entries[1])};
    for (auto &h : mine) h.creating = true;
    p = plan(mine, r, {}, true, {0, 0, 2, 64, 8});
    check(p.release.empty() && p.create.empty(), "nearest: own pending creations count as in flight");
    // slots cap
    WorldEntitiesV1 many{};
    many.writtenUs = 1;
    for (unsigned i = 0; i < WorldEntitiesV1::capacity; ++i) many.entries[many.count++] = ped(i + 1, float(i));
    std::vector<Held> full;
    for (unsigned i = 0; i < maxSlots; ++i) full.push_back(held(many.entries[i]));
    p = plan(full, many, {}, true, {0, 0, 64, 200, 64});
    check(p.release.empty() && p.create.empty(), "nearest: no more than maxSlots NPC peds");
    // ignored entries
    auto odd = record({ped(5, 1), ped(5, 2), ped(6, 3)});
    odd.entries[2].kind = 1;
    auto none = record({ped(7, 1)});
    none.entries[0].model = 0;
    p = plan({}, odd, {}, true, open());
    check(p.create.size() == 1 && p.create[0] == 0, "nearest: duplicates and other kinds ignored");
    p = plan({}, none, {}, true, open());
    check(p.create.empty(), "nearest: no model -> nothing");
}

void report() {
    Cadence c{reportEveryMs};
    unsigned n = 0;
    for (std::uint64_t t = 1000; t < 3000; t += 16) n += c.due(t);
    check(n == 2000 / reportEveryMs && n == 16, "report: 8 Hz at 60 fps (" + std::to_string(n) + " in 2 s)");
    Cadence slow{reportEveryMs};
    n = 0;
    for (std::uint64_t t = 1000; t < 3000; t += 70) n += slow.due(t);
    check(n >= 14 && n <= 16, "report: 8 Hz wanted at 14 fps, no drift (" + std::to_string(n) + ")");
    Cadence gap{reportEveryMs};
    check(gap.due(1000) && !gap.due(1050) && !gap.due(1124) && gap.due(1125), "report: due on the period");
    check(gap.due(5000) && !gap.due(5050) && !gap.due(5124) && gap.due(5125), "report: after a gap, no burst");
    Cadence pose{poseEveryMs};
    n = 0;
    for (std::uint64_t t = 0; t < 1000; t += 7) n += pose.due(t + 1);
    check(n >= 19 && n <= 20, "report: poses read every 50 ms (" + std::to_string(n) + ")");

    std::vector<Owned> owned{{9, 44, {1, 2, 3, float(std::numbers::pi / 2)}, {1, 0, 0}, true, false},
                             {10, 45, {}, {}, false, true}};
    const auto r = npc::report(owned, 3);
    check(r.valid() && r.count == 2 && r.sequence == 3 && r.entries[0].entity == 9 && r.entries[0].grant == 44,
          "report: entity and grant echoed");
    check(std::abs(r.entries[0].heading - 90.f) < 1e-3f && r.entries[0].x == 1 && r.entries[0].vx == 1 && r.entries[0].created &&
              !r.entries[0].failed && r.entries[1].failed && !r.entries[1].created,
          "report: pose in degrees, created and failed flags");
    std::vector<Owned> lots(40, owned[0]);
    check(npc::report(lots, 1).count == OwnedReportV1::capacity, "report: at most 32 entries");
    const auto v = velocityOf({0, 0, 0, 0}, {1, 0, 0, 0}, 50);
    check(std::abs(v.x - 20.f) < 1e-3f, "report: velocity from two reads");
    check(velocityOf({0, 0, 0, 0}, {100, 0, 0, 0}, 50).x == 0, "report: an implausible jump has no velocity");
    check(velocityOf({}, {1, 0, 0, 0}, 0).x == 0, "report: no interval no velocity");
    // the heading convention both ways
    WorldEntityV1 e = ped(1, 0);
    e.heading = 270;
    check(std::abs(poseOf(e).radians + float(std::numbers::pi / 2)) < 1e-4f, "report: heading 270 -> -pi/2 (valid NativePose)");
    check(poseOf(e).valid(), "report: entry pose valid");
}

void gate() {
    Gate g;
    check(!g.rise(false) && g.rise(true) && !g.rise(true) && !g.rise(true), "gate: one CLEAR_AREA when it turns on");
    check(!g.rise(false) && !g.on && g.rise(true), "gate: off restores, on again clears again");
    auto r = record({});
    check(usable(r, 1000) && usable(r, 1000 + staleUs) && !usable(r, 1001 + staleUs), "gate: a stale record is not used");
    r.layout = 4;
    check(!usable(r, 1000), "gate: another layout is never read");
    r = record({});
    r.writtenUs = 0;
    check(!usable(r, 1000), "gate: never written is not used");
}

void stats() {
    Stats s;
    check(s.spawnP95() == 0 && s.errorMean() == 0, "stats: empty");
    for (unsigned i = 1; i <= 100; ++i) s.spawned(i * 10);
    check(s.spawnP95() == 950, "stats: p95 nearest rank (" + std::to_string(s.spawnP95()) + ")");
    s.error(.2f);
    s.error(.4f);
    s.error(NAN);
    check(std::abs(s.errorMean() - .3) < 1e-6 && std::abs(s.errorMax - .4f) < 1e-6f, "stats: error mean and max");
    s.reset();
    check(s.spawnMs.empty() && !s.errorFrames, "stats: reset");
}
/// 0.2.43 police and sites: officers are peds the game draws, police cars are not (R16); the state beats the intent on
/// every screen, the intent only on the owner; copies stop following while they hold a pose.
void police() {
    auto officer = ped(1, 5, WorldEntityV1::roleOwner);
    officer.kind = WorldEntityV1::kindPolicePed;
    auto car = ped(2, 6, WorldEntityV1::roleOwner);
    car.kind = 6;  // a car kind (cars travel in SixMWorldVehiclesV1): never a ped here
    auto other = ped(3, 7);
    other.kind = 10;  // unknown (9 is shared world v1's adopted robbery clerk, a ped: tests/shared_world_v1.cpp)
    const auto r = record({officer, car, other});
    const auto p = plan({}, r, {}, true, open());
    check(p.create.size() == 1 && p.create[0] == 0, "police: officers are created, police cars and unknown kinds are not");
    check(isPed(5) && isPed(8) && !isPed(6) && !isPed(7) && !isPed(0), "police: isPed (5 pedestrians, 8 officers)");
    const auto owner = WorldEntityV1::roleOwner, copy = WorldEntityV1::roleReplica;
    check(taskFor(owner, WorldEntityV1::intentChase, 0) == Task::chase, "police: owner chases");
    check(taskFor(copy, WorldEntityV1::intentChase, 0) == Task::none, "police: a copy only follows");
    check(taskFor(owner, WorldEntityV1::intentWander, 0) == Task::wander && taskFor(owner, WorldEntityV1::intentStand, 0) == Task::stand &&
              taskFor(owner, WorldEntityV1::intentGuard, 0) == Task::guard && taskFor(owner, WorldEntityV1::intentScenario, 0) == Task::scenario &&
              taskFor(owner, WorldEntityV1::intentWanderArea, 0) == Task::wanderArea && taskFor(owner, 0, 0) == Task::none,
          "sites: intents");
    check(taskFor(owner, WorldEntityV1::intentStand, 1) == Task::handsUp && taskFor(copy, 0, 1) == Task::handsUp, "sites: hands up everywhere");
    check(taskFor(copy, 0, 2) == Task::cower && taskFor(copy, 0, 4) == Task::dead, "sites: cower and dead everywhere");
    check(taskFor(owner, WorldEntityV1::intentStand, 3) == Task::flee && taskFor(copy, 0, 3) == Task::none, "sites: flee runs on the owner, copies follow");
    check(follows(0) && follows(3) && !follows(1) && !follows(2) && !follows(4), "sites: copies hold their pose while hands up, cowering, dead");
    check(renews(Task::chase) && renews(Task::guard) && !renews(Task::handsUp) && !renews(Task::wander), "police: chase renewed");
    // The channel fields that were padding keep the record layout (an older module reads the same size).
    static_assert(sizeof(WorldEntityV1) == 80 && offsetof(WorldEntityV1, state) == 15 && offsetof(WorldEntityV1, arg) == 28 &&
                  offsetof(WorldEntityV1, link) == 68);
}

/// Review fix 1 (wanted players saw almost no police): own NPCs and officers first, a copied pedestrian makes room.
void priorityOrder() {
    auto cop = [](std::uint64_t entity, float x, std::uint8_t role = WorldEntityV1::roleReplica) {
        auto e = ped(entity, x, role);
        e.kind = WorldEntityV1::kindPolicePed;
        return e;
    };
    // Free slots: officers and own NPCs before a nearer copy.
    auto r = record({ped(1, 2), cop(2, 90), ped(3, 80, WorldEntityV1::roleOwner)});
    auto p = plan({}, r, {}, true, open(1));
    check(p.create.size() == 1 && r.entries[p.create[0]].entity == 3 && p.evict.empty(), "priority: an own NPC first");
    p = plan({}, r, {}, false, open(1));
    check(p.create.size() == 1 && r.entries[p.create[0]].entity == 2, "priority: without the handle export, the officer first");
    p = plan({}, r, {}, true, open());
    check(p.create.size() == 3 && r.entries[p.create[0]].entity == 3 && r.entries[p.create[1]].entity == 2 &&
              r.entries[p.create[2]].entity == 1,
          "priority: own, police, then the copies");
    // Full slots: 32 copies held, an officer arrives far away: the farthest copy makes room.
    WorldEntitiesV1 full{};
    full.writtenUs = 1;
    std::vector<Held> heldAll;
    for (unsigned i = 0; i < maxSlots; ++i) {
        full.entries[full.count++] = ped(i + 1, float(i));
        heldAll.push_back(held(full.entries[i]));
    }
    full.entries[full.count++] = cop(100, 200);
    full.entries[full.count++] = ped(101, 0.5f);  // a nearer copy waiting: never makes room for itself
    p = plan(heldAll, full, {}, true, {0, 0, 2, 64, 1});
    check(p.evict.size() == 1 && p.evict[0] == maxSlots && p.release.empty(), "priority: the farthest copy makes room");
    check(p.create.size() == 1 && full.entries[p.create[0]].entity == 100, "priority: and the officer is created in its place");
    auto paused = Budget{0, 0, 2, 64, 1};
    paused.maxEvictions = 0;
    p = plan(heldAll, full, {}, true, paused);
    check(p.evict.empty() && p.create.empty(), "priority: none while the host pauses evictions (ViceHook retiring)");
    full.entries[maxSlots].kind = WorldEntityV1::kindNpcPed;  // the officer is a plain pedestrian now
    p = plan(heldAll, full, {}, true, {0, 0, 2, 64, 8});
    check(p.evict.empty() && p.create.empty(), "priority: a copy never makes room for another copy");
    full.entries[maxSlots].role = WorldEntityV1::roleOwner;  // this game's own NPC
    p = plan(heldAll, full, {}, true, {0, 0, 2, 64, 8});
    check(p.evict.size() == 1 && p.create.size() == 1 && full.entries[p.create[0]].entity == 100, "priority: an own NPC makes room too");
    auto crowded = full;
    for (unsigned i=0; i<maxSlots; ++i) crowded.entries[i].x = float(i) / 2.f;
    p = plan(heldAll,crowded,{},true,{0,0,2,64,8});
    check(p.evict.empty(), "a distant ordinary owner cannot pop a nearby pedestrian out");
    crowded.entries[maxSlots+1] = cop(102,10);
    p = plan(heldAll,crowded,{},true,{0,0,2,64,8});
    check(p.evict.size()==1 && p.create.size()==1 && crowded.entries[p.create.front()].entity==102,
          "a deferred distant owner cannot starve police");
    // One eviction per pass even with several officers waiting.
    full.entries[maxSlots] = cop(100, 200);
    full.entries[maxSlots + 1] = cop(101, 150);
    p = plan(heldAll, full, {}, true, {0, 0, 2, 64, 8});
    check(p.evict.size() == 1 && p.create.size() == 1 && full.entries[p.create[0]].entity == 101,
          "priority: one copy per pass, the nearest officer first");
    // ViceHook's live peds full (players): a copy makes room as well.
    auto few = record({ped(1, 1), ped(2, 50), cop(3, 30)});
    p = plan({held(few.entries[0]), held(few.entries[1])}, few, {}, true, {0, 64, 2, 64, 1});
    check(p.evict.size() == 1 && p.evict[0] == 2 && p.create.size() == 1 && few.entries[p.create[0]].entity == 3,
          "priority: live peds full -> the farthest copy goes");
    p = plan({held(few.entries[0]), held(few.entries[1])}, few, {}, true, {2, 62, 2, 64, 1});
    check(p.evict.empty() && p.create.empty(), "priority: in-flight full: nothing to gain, nothing released");
    // Never a held officer, own NPC or robbery clerk's copy; and own NPCs plus officers within maxPrioritySlots.
    WorldEntitiesV1 cops{};
    cops.writtenUs = 1;
    std::vector<Held> heldCops;
    for (unsigned i = 0; i < maxSlots; ++i) {
        auto e = i < maxPrioritySlots ? cop(i + 1, float(i)) : ped(i + 1, 1000.f + float(i));
        if (i == maxPrioritySlots) e.kind = kindAdoptedPed;
        cops.entries[cops.count++] = e;
        heldCops.push_back(held(e));
    }
    cops.entries[cops.count++] = cop(200, 5);
    p = plan(heldCops, cops, {}, true, {0, 0, 2, 200, 8});
    check(p.evict.empty() && p.create.empty(), "priority: own NPCs and officers stay within maxPrioritySlots");
    heldCops.erase(heldCops.begin());  // 29 officers held and a free slot: the free slot first, nothing released
    p = plan(heldCops, cops, {}, true, {0, 0, 2, 200, 8});
    check(p.evict.empty() && p.create.size() >= 1 && cops.entries[p.create[0]].entity == 1, "priority: a free slot is used first");
    // 29 officers, a robbery clerk's copy farthest away and two plain copies held; one more officer comes.
    WorldEntitiesV1 mixed{};
    mixed.writtenUs = 1;
    std::vector<Held> heldMixed;
    for (unsigned i = 0; i < maxSlots; ++i) {
        auto e = cop(i + 1, float(i));
        if (i == 29) e = ped(i + 1, 5000), e.kind = kindAdoptedPed;
        if (i == 30) e = ped(i + 1, 100);
        if (i == 31) e = ped(i + 1, 3000);
        mixed.entries[mixed.count++] = e;
        heldMixed.push_back(held(e));
    }
    mixed.entries[mixed.count++] = cop(200, 5);
    p = plan(heldMixed, mixed, {}, true, {0, 0, 2, 200, 8});
    check(p.evict.size() == 1 && p.evict[0] == 32 && p.create.size() == 1 && mixed.entries[p.create[0]].entity == 200,
          "priority: the clerk's copy stays, the farthest plain copy makes room");
}
}  // namespace


/// 0.2.43 fix (empty world): the game's own people and cars fade out only as the server's appear, and come back (with one
/// refill) when the server's are gone; node heading units; spot filtering; the probe ring.
void handover() {
    Handover h;
    std::uint64_t t = 1000;
    h.update(0, 10, t);
    check(h.level == 0.f && h.density(.6f) == .6f, "handover: nothing from the server -> the game's own at the world density");
    for (int i = 0; i < 10; ++i) h.update(10, 10, t += 100);
    check(h.level > 0.f && h.level < .5f && h.density(.6f) > .3f, "handover: a full street arriving fades the game's own out gradually");
    for (int i = 0; i < 60; ++i) h.update(10, 10, t += 100);
    check(h.level == 1.f && h.density(.6f) == 0.f, "handover: a full server street -> the game's own off");
    for (int i = 0; i < 20; ++i) h.update(4, 10, t += 100);
    check(h.level == 1.f, "handover: a short dip (migration, re-creation) keeps the level");
    bool refill = false;
    for (int i = 0; i < 80; ++i) refill |= h.update(0, 10, t += 100);
    check(h.level == 0.f && refill && h.density(.6f) == .6f, "handover: the server's gone -> the game's own back, with one refill");
    check(!h.update(0, 10, t += 100), "handover: one refill only");
    Handover half;
    std::uint64_t u = 1000;
    for (int i = 0; i < 100; ++i) half.update(5, 10, u += 100);
    check(std::abs(half.level - .5f) < 1e-4f && std::abs(half.density(1.f) - .5f) < 1e-4f, "handover: half a street -> half the game's own");
    Handover none;
    std::uint64_t v = 1000;
    for (int i = 0; i < 100; ++i) none.update(3, 0, v += 100);
    check(none.level == 0.f, "handover: no full count -> never off");

    HeadingUnits deg, rad;
    deg.observe(1.f);
    check(!deg.known(), "units: one small reading proves nothing");
    deg.observe(271.f);
    check(deg.known() && deg.degrees() && deg.toDegrees(90.f) == 90.f, "units: a reading past 2 pi -> degrees");
    for (int i = 0; i < 20; ++i) rad.observe(float(i) * .3f);
    check(rad.known() && !rad.degrees() && std::abs(rad.toDegrees(3.14159265f) - 180.f) < 1e-3f, "units: 20 readings within 2 pi -> radians");

    struct P { float x, y; };
    P list[2] = {{10, 0}, {50, 50}};
    check(keepSpot(list, 2, 30, 0, 0, 0, 0, 0, 240, 70, 3), "spot: a new place near the player is kept");
    check(!keepSpot(list, 2, 11, 1, 0, 0, 0, 0, 240, 70, 3), "spot: on top of one already found -> dropped");
    check(!keepSpot(list, 0, 300, 0, 0, 0, 0, 0, 240, 70, 3), "spot: beyond the range -> dropped");
    check(!keepSpot(list, 0, 30, 0, 90, 0, 0, 0, 240, 70, 3), "spot: far above or below the player -> dropped");
    check(!keepSpot(list, 0, std::nanf(""), 0, 0, 0, 0, 0, 240, 70, 3) && !keepSpot(list, 0, 0, 0, 0, 5, 5, 0, 240, 70, 3),
          "spot: not finite, or the untouched out-value -> dropped");

    RoadScout focused, broad;
    focused.hint(70.f, 20.f, false);
    for (int i = 0; i < 64; ++i) {
        if (i == 16) focused.hint(-100.f, -20.f, true);
        float x{}, y{}, bx{}, by{};
        const auto before = focused.focusedQueries;
        focused.next(0, 0, x, y);
        broad.next(0, 0, bx, by);
        if (before == focused.focusedQueries)
            check(x == bx && y == by, "guided probes preserve the other three ring samples");
        else
            check(std::hypot(x - (i < 16 ? 70.f : -100.f), y - (i < 16 ? 20.f : -20.f)) <= 26.01f,
                  "fresh road observations take priority over parking hints");
    }
    check(focused.focusedQueries == 16 && focused.hits == 0, "search hints never count as observed road hits");
    focused.hint(51, 80, true);
    float tx{}, ty{};
    check(focused.next(-1000, -1000, tx, ty) && !focused.focusLeft && !focused.bayLeft,
          "teleport clears local lane search hints");
    RoadScout lanes;
    float lx{}, ly{};
    unsigned local{}, mid{}, outer{};
    for (int i = 0; i < 200; ++i) {
        check(!lanes.next(-33, 43, lx, ly), "stationary lane probe retained");
        const float d = std::hypot(lx + 33, ly - 43);
        check(d >= 9.999f && d <= 190.001f, "lane probe within stream radius");
        (d < 55 ? local : d < 110 ? mid : outer)++;
    }
    check(local == 50 && mid == 50 && outer == 100, "short streets sampled without losing wide coverage");
    for (int i = 0; i < 12; ++i) check(lanes.filter() == 0, "normal road filter first");
    for (int i = 0; i < 4; ++i) {
        check(lanes.filter() == 1, "fallback spans every ring");
        lanes.found(1);
    }
    check(lanes.filter() == 0 && lanes.alternateHits == 4, "ordinary roads still sampled");
    lanes.found(0);
    check(lanes.misses == 0 && lanes.hits == 5, "normal hit resets dry run");
    lanes.alternateUnavailable = true;
    for (int i = 0; i < 30; ++i) check(lanes.filter() == 0, "alternate unavailable keeps standard query");
    lanes.hits = 20;
    check(lanes.next(-2352, -5522, lx, ly) && lanes.hits == 0 && lanes.attempts == 1 &&
          std::hypot(lx + 2352, ly + 5522) <= 55.001f, "teleport drops old probes and restarts locally");
    Scout sc;
    float minD = 1e9f, maxD = 0, sx = 0, sy = 0;
    for (int i = 0; i < 2000; ++i) {
        float x{}, y{};
        sc.around(100, 200, 25, 110, x, y);
        const float d = std::hypot(x - 100, y - 200);
        minD = std::min(minD, d), maxD = std::max(maxD, d);
        sx += x - 100, sy += y - 200;
    }
    check(minD >= 25.f - 1e-3f && maxD <= 110.f + 1e-3f, "scout: probes stay on the ring");
    check(std::abs(sx / 2000) < 8 && std::abs(sy / 2000) < 8, "scout: probes spread all around the player");
}

/// 0.2.43 fix (two-client test 2026-12-18: a police car and a bus only one game had): only the server's entities
/// while it runs the population; the game's own only when it sent nothing for 10 s; what the sweep removes.
/// 0.2.43 world-sync fixes: where a person is created, its fade-in, area model reports, ViceHook's own limits.
void worldSync() {
    auto walker = ped(41, 0.f, WorldEntityV1::roleOwner);
    walker.intent = WorldEntityV1::intentWander;
    check(streetWalker(walker), "only an authoritative normal street walker needs pavement");
    walker.state = 3;
    check(!streetWalker(walker), "a fleeing pedestrian may cross a road");
    walker.state = 0;
    walker.intent = WorldEntityV1::intentWanderArea;
    check(!streetWalker(walker), "an authored wander area keeps its location");
    walker.intent = WorldEntityV1::intentWander;
    walker.role = WorldEntityV1::roleReplica;
    check(!streetWalker(walker), "never relocate a replica to a different pavement");
    check(!usableGround(10, false, 9) && !usableGround(10, true, NAN) && !usableGround(100, true, 20)
          && usableGround(11, true, 9), "street admission requires a usable ground hit");
    check(!offRoad(false, false) && !offRoad(true, true) && offRoad(true, false),
          "failed road checks and traffic lanes are unsafe pavement");
    WanderWatch watch;
    check(watch.due(1000), "issue first walk immediately");
    watch.attempt(1000, false);
    check(!watch.due(1999) && watch.due(2000), "failed assignment retries after backoff");
    watch.attempt(2000, true);
    watch.observe(3000, {0,0,1,0});
    for (unsigned t = 3100; t < 7000; t += 100) watch.observe(t, {0,0,1,0});
    watch.observe(7000, {1,0,1,0});
    for (unsigned t = 7100; t < 12999; t += 100) watch.observe(t, {1,0,1,0});
    check(!watch.due(12900), "walking keeps a successful task alive");
    watch.observe(12999, {1.1f,0,1,0});
    check(!watch.due(12999), "brief pauses do not interrupt the task");
    watch.observe(13000, {1,0,1,0});
    check(watch.due(13000), "a stationary owner gets a fresh walk despite pose jitter");
    watch.defer(13000);
    check(!watch.due(14000), "an engine reaction postpones recovery");
    check(!repeatTask(Task::ragdoll, true, 900) && repeatTask(Task::ragdoll, true, bodyHoldMs(Task::ragdoll)-200) &&
          repeatTask(Task::down, true, bodyHoldMs(Task::down)-200), "held body states renew before the native expires");
    check(!repeatTask(Task::dead, false, 100) && repeatTask(Task::dead, false, 250) &&
          !repeatTask(Task::dead, true, 20000), "retry failed death only, with backoff");
    check(closeWalker({0,0,1,0},{.4f,.4f,1,0},.85f) && !closeWalker({0,0,1,0},{0,0,4,0},.85f),
          "nearby overlapping walkers count only on this level");
    WanderWatch group;
    group.reacting(100);
    check(!group.due(200) && group.due(600), "first dispatch after handover waits for recovery");
    group.attempt(600,true);
    for (unsigned t=700; t<=6700; t+=100) {
        group.observe(t,{.01f,0,1,0});
        group.proximity(t,[]{return 2;});
        if (t<6700) check(!group.crowded(t),"a brief pause at a crossing is fine");
    }
    check(group.crowded(6700), "a persistently packed group needs a new path");
    group.detour(6700);
    for (unsigned t=6800; t<=12700; t+=100) group.observe(t,{float(t-6700)/1000,0,1,0});
    check(!group.due(12600) && group.due(12700), "leave the relief area even when moving");
    group.attempt(12700,true);
    for (unsigned t=12800; t<=20000; t+=100) {
        group.observe(t,{6,0,1,0});
        group.proximity(t,[&]{return t<16500 ? 1 : 2;});
    }
    check(group.due(20000) && !group.crowded(20000), "a passing third walker cannot trigger a detour");

    check(spawnZ(10.f, true, 9.f) == 10.f, "world-sync: a spot on the ground (root height) stays");
    check(spawnZ(9.05f, true, 9.f) == 9.05f, "world-sync: a pavement spot (ground height) stays");
    check(spawnZ(30.f, true, 9.f) == 10.f, "world-sync: a spot in the air goes down to the ground (no fall from the sky)");
    check(spawnZ(11.f, true, 9.f) == 10.f, "live test 15:30: 2 m above the ground (a server-moved record) goes down to it: no visible drop");
    check(spawnZ(7.f, true, 9.f) == 10.f, "world-sync: a spot just under the street (within the probe) comes up onto it");
    check(spawnZ(10.f, false, 0.f) == 10.f && spawnZ(10.f, true, NAN) == 10.f, "world-sync: no ground known: the spot as it is");
    check(spawnZ(100.f, true, 20.f) == 100.f, "world-sync: a ground far below (another level) is not this spot's");
    {   // Surfaces one above the other, as the game's probe sees them: the highest one below where it starts.
        auto standsAt = [](float spot, std::vector<float> surfaces) {
            float ground = NAN;
            const bool found = groundOf(spot, [&](float from, float &out) {
                bool any = false;
                for (const float s : surfaces)
                    if (s <= from && (!any || s > out)) out = s, any = true;
                return any;
            }, ground);
            return spawnZ(spot, found, ground);
        };
        check(standsAt(10.f, {9.f, 12.f}) == 10.f, "liquor-33: a person on the pavement under an awning stays on the pavement");
        check(standsAt(9.05f, {9.f, 11.9f}) == 9.05f, "a pavement-height spot under an awning stays too");
        check(standsAt(8.f, {9.f}) == 10.f, "a spot 1 m under the pavement comes up onto it");
        check(standsAt(8.f, {4.f, 9.f}) == 10.f, "and also with a tunnel further down");
        check(standsAt(30.f, {9.f}) == 10.f, "a spot in the air goes down to the ground");
        check(standsAt(10.f, {}) == 10.f, "no ground: the spot as it is");
    }
    check(fadeAlpha(0) > 0 && fadeAlpha(0) < 255 && fadeAlpha(fadeInMs / 2) > fadeAlpha(0) && fadeAlpha(fadeInMs) == 255 && fadeAlpha(fadeInMs * 3) == 255,
          "world-sync: the fade-in rises to 255 over fadeInMs");
    ReplicaStride sample;
    check(!sample.assist(1000000, 0), "no blend assist before travel");
    sample.accepted(1000000, true, -1);
    check(!sample.assist(1250000, 0) && !sample.assist(1500000, -1) && !sample.assist(1750000, 0) &&
          sample.assist(2000000, 0), "two independent stationary probes, unknown breaks the streak");
    check(!sample.holdCorrection(2150000, 2.2f), "a refused or skipped blend must not suppress movement corrections");
    sample.assisted(2000000);
    check(sample.holdCorrection(2150000, 2.2f) && !sample.holdCorrection(2150000, 2.5f) &&
          !sample.holdCorrection(2400000, 2.2f), "short bounded recovery cannot mask large errors");
    check(!sample.assist(2250000, 0) && !sample.assist(2500000, 0) && !sample.assist(3500000, 1) &&
          !sample.assist(3750000, 0), "cooldown and observed walking prevent repeated interventions");
    sample.accepted(4000000, false, -1);
    check(!sample.assist(4250000, 0), "stopped NPC has no residual assist");
    ReplicaStride stride;
    check(!stride.holdCorrection(1000000, .9f), "idle alignment still works");
    stride.accepted(1000000, true, -1);
    check(stride.holdCorrection(1100000, 1.6f) && !stride.holdCorrection(1100000, 2.1f),
          "a new travel task gets a short uninterrupted start unless far behind");
    check(!stride.holdCorrection(1600000, 1.6f) && stride.holdCorrection(1600000, .9f),
          "the walk owns small drift but sustained large drift gets corrected");
    check(!stride.accepted(1600000, true, 0) && stride.accepted(2100000, true, 0),
          "two observed misses trigger gait recovery");
    check(!stride.accepted(2400000, true, 0) && !stride.accepted(2800000, true, 0),
          "recovery cannot fire on every renewal");
    stride.accepted(3100000, true, 1);
    check(!stride.accepted(4500000, true, 0) && !stride.accepted(4800000, true, -1),
          "positive or unavailable observations interrupt a failure streak");
    stride.accepted(4900000, false, 0);
    check(!stride.holdCorrection(4900000, .8f), "a stop restores standing correction immediately");
    FirstGait gait;
    int polls = 0;
    auto walking = [&] { return ++polls >= 2; };
    check(gait.wait(1000, walking) && gait.wait(1050, walking) && !gait.wait(1100, walking) && polls == 2,
          "moving replica waits for a real gait and limits native polling");
    FirstGait unsupported;
    check(unsupported.wait(1000, [] { return false; }) && !unsupported.wait(2200, [] { return false; }) && unsupported.timedOut,
          "a missing gait read cannot permanently hide a replica");
    GroundCorrection correction;
    int probes = 0;
    auto probe = [&](NativePose at) { ++probes; return spawnZ(at.z, true, 9.f); };
    check(correction.walkingZ({0,0,14,0}, 1000000, probe) == 10.f, "a tall follow correction stays on the same ground as creation");
    check(correction.walkingZ({.2f,0,14,0}, 1090000, probe) == 10.f && probes == 1, "a quiet spot reuses its surface");
    correction.walkingZ({.2f,0,14,0}, 1300000, probe);
    correction.walkingZ({8,0,14,0}, 1310000, probe);
    correction.walkingZ({8,0,18,0}, 1320000, probe);
    check(probes == 4, "time, a new position or a different storey invalidates the ground sample");
    check(waitUnseen(true, 10.f, 0) && waitUnseen(true, 34.f, nearSeenMs - 1) && !waitUnseen(true, 34.f, nearSeenMs) && !waitUnseen(false, 10.f, 0) && !waitUnseen(true, 61.f, 0),
          "nobody of the street appears near the player while they look at the spot");
    check(waitUnseen(true, 50.f, 0) && !waitUnseen(true, 50.f, lateSeenMs) && !waitUnseen(true, NAN, 0),
          "farther out it waits a moment, then fades in; an unknown distance never keeps the street empty");
    check(lingerUnseen(true, 20.f, 0) && !lingerUnseen(true, 20.f, lingerUnseenMs) && !lingerUnseen(false, 20.f, 0) && !lingerUnseen(true, 5.f, 0),
          "a person that is there already never stays unseen for long, nor within reach");
    check(leaveAlpha(true, false, false, 0) == 0 && fadeOutAlpha(100, leaveAlpha(true, false, false, 0)) == 0,
          "releasing a still-undressed NPC cannot flash it on screen");
    check(leaveAlpha(false, true, false, 100) == fadeAlpha(100) && leaveAlpha(false, false, true, 0) == 255,
          "visible NPCs leave from their current alpha");
    ZoneSampler z;
    check(z.due(7, 1000) && !z.due(8, 1100) && z.due(8, 1700) && !z.due(7, 2400), "world-sync: one area report per 0.6 s, each model once");
    check(z.due(7, 1000 + ZoneSampler::repeatMs + 1) && !z.due(0, 999999), "world-sync: a model again after repeatMs; model 0 never");
    const char *cfg = "mission = 0\nfreeze = 0\nfreeze_origin = 0\nfallback = 0\nmax_live = 96\nin_flight = 3\n";
    const auto l = parseRemotePeds(cfg, std::strlen(cfg));
    check(l.inFlight == 3 && l.maxLive == vhTicketTable, "world-sync: ViceHook.remotepeds read (in_flight 3, max_live capped at its 64 tickets)");
    const auto d = parseRemotePeds("", 0);
    check(d.inFlight == vhMaxInFlight && d.maxLive == vhMaxLive, "world-sync: no file: ViceHook's defaults");
    const char *odd = "in_flight=0\r\nmax_live = 20\r\nin_flight = 99\n";
    const auto o = parseRemotePeds(odd, std::strlen(odd));
    check(o.inFlight == 8 && o.maxLive == 20, "world-sync: values clamped, CRLF lines read");
    // A not-live person changes role without re-creation, even without the hand-over (v0).
    WorldEntitiesV1 rec{};
    rec.count = 1;
    rec.entries[0].entity = 5, rec.entries[0].generation = 1, rec.entries[0].kind = 5, rec.entries[0].role = WorldEntityV1::roleOwner, rec.entries[0].model = 9;
    const auto p = plan({{5, 1, WorldEntityV1::roleReplica, 9, 0, true}}, rec, {}, true, {}, false);
    check(p.release.empty() && p.convert.size() == 1 && p.create.empty(), "world-sync: creating, its role changes in place");
}

/// 0.2.43 churn fix: a person whose entity left the record fades out and may come back without a new creation.
void postKeeping() {
    using K = PostKeeper;
    const NativePose post{100, 200, 10, 0.f};
    {
        K k;
        check(k.step(2000, {100.4f, 200, 10, .1f}, post) == K::Do::nothing && !k.busy(), "at the post and facing right: left alone");
        check(k.step(4000, {102, 200, 10, 0}, post) == K::Do::straight, "worn-out: pushed 2 m off, the supplier steps back");
        check(k.step(4100, {102, 200, 10, 0}, post) == K::Do::nothing && k.busy(), "one task, not one each frame");
        check(k.step(5000, {100.8f, 200, 10, 0}, post) == K::Do::nothing && k.busy(), "near: the walk may finish");
        check(k.step(6100, {100.1f, 200, 10, 1.5f}, post) == K::Do::stand && !k.busy(), "there: stands again");
        check(k.step(8200, {100.1f, 200, 10, 1.5f}, post) == K::Do::turn, "and takes the heading again");
        check(k.step(9800, {100.1f, 200, 10, .1f}, post) == K::Do::stand, "turned: stands");
        check(k.step(12000, {100.1f, 200, 10, .1f}, post) == K::Do::nothing && !k.busy(), "and is left alone");
    }
    {
        K k;
        check(k.step(2000, {100, 200, 10, 6.2f}, post) == K::Do::nothing, "a heading just under a full turn is the same heading");
    }
    // The person of these tests moves as `walk` says while they walk. The time until `place`, 0 = never (120 s).
    const auto placedAfter = [&](NativePose at, bool unseen, auto walk, unsigned *walks = nullptr) -> std::uint64_t {
        K k;
        for (std::uint64_t t = 2000; t < 122000; t += 50) {
            const auto what = k.step(t, at, post, unseen);
            if (walks) *walks += what == K::Do::walk || what == K::Do::straight;
            if (what == K::Do::place) return t - 2000 + 1;
            if (k.busy()) at = walk(at);
        }
        return 0;
    };
    const auto wall = [](NativePose p) { return p; };
    {   // the cafe clerk (12-24): driven 14 m off, walks, and a counter stops him 3 m short, every time
        unsigned walks = 0;
        const auto toCounter = [](NativePose p) { p.x = std::max(103.f, p.x - .07f); return p; };
        const auto seen = placedAfter({114, 200, 10, 0}, false, toCounter, &walks);
        check(seen && seen <= 30000 + 1, "stuck behind the counter: on the post within 30 s, got " + std::to_string(seen));
        check(walks >= 2, "after he tried to walk");
    }
    {
        unsigned walks = 0;
        const auto seen = placedAfter({103, 200, 10, 0}, false, wall, &walks);
        check(seen && walks == 2, "stuck twice: placed, got " + std::to_string(walks) + " walks");
        walks = 0;
        const auto hidden = placedAfter({103, 200, 10, 0}, true, wall, &walks);
        check(hidden && walks == 1 && hidden < seen, "nobody sees it: placed after the first walk that got nowhere");
        check(placedAfter({110, 200, 10, 0}, false, [](NativePose p) { p.x = std::max(100.f, p.x - .07f); return p; }) == 0,
              "a free way: he walks, nobody is placed");
        const auto detour = [n = 0](NativePose p) mutable { ++n; if (n < 60) p.y += .07f; else if (p.x > 100.f) p.x -= .07f; else p.y = std::max(200.f, p.y - .07f); return p; };
        check(placedAfter({103, 200, 10, 0}, false, detour) == 0, "a way round that leads further off first is no failure");
    }
    {
        unsigned walks = 0;
        check(placedAfter({103, 200, 14, 0}, false, wall, &walks) == 1 && placedAfter({100, 200, 7.9f, 0}, false, wall, &walks) == 1 && !walks,
              "more than 2 m above or below: put back at once, no walk");
        const auto street = placedAfter({140, 200, 10, 0}, false, wall);
        check(street && street < 6000, "streets away: placed, no walk");
        K k;
        check(k.step(2000, {110, 200, 10, 0}, post) == K::Do::walk && k.step(3000, {108, 200, 7, 0}, post) == K::Do::place,
              "falls on the way back: put back at once");
        check(placedAfter({140, 200, 10, 0}, true, wall) == 1, "at once when nobody sees it");
    }
    {   // thrown out again each time: three times, then a minute's rest
        K k;
        unsigned places = 0;
        for (std::uint64_t t = 2000; t < 60000; t += 100) places += k.step(t, {103, 200, 14, 0}, post) == K::Do::place;
        check(places == 3, "not placed all day, got " + std::to_string(places));
    }
    {   // a fight gives them their time again
        K k;
        for (std::uint64_t t = 2000; t < 60000; t += 1000) {
            check(k.step(t, {103, 200, 10, 0}, post) != K::Do::place, "not out of a fight");
            k.interrupted(t);
        }
    }
    {
        K k;
        check(k.step(2000, {103, 200, 10, 0}, post) == K::Do::walk, "walks");
        k.interrupted(2500);
        check(!k.busy() && k.step(3000, {103, 200, 10, 0}, post) == K::Do::nothing && k.step(4600, {103, 200, 10, 0}, post) == K::Do::walk,
              "a talk on the way ends the walk; it starts again after it");
    }
}

/// The cafe clerk, 12-24: made before the shop's interior was there, he fell 19 m and died.
void postHold() {
    using H = PostHold;
    using G = H::Ground;
    unsigned asked = 0;
    G ground = G::waiting;
    const auto look = [&] { ++asked; return ground; };
    H h;
    check(h.step(1000, false, true, look) == H::Do::freeze && !h.firm(), "hold: made while the room streams in: frozen at once");
    check(h.step(1050, false, true, look) == H::Do::nothing && h.step(60000, false, true, look) == H::Do::nothing && h.frozen(),
          "hold: for as long as it takes");
    check(h.step(60050, true, true, look) == H::Do::nothing && !h.free(60050, look), "hold: a greeting does not let them fall");
    check(h.step(60100, false, false, look) == H::Do::seat, "hold: not on the post: put there");
    ground = G::there;
    check(!h.settled(61000) && h.step(61000, false, true, look) == H::Do::release && h.firm() && !h.settled(61000) && h.settled(61000 + H::settleMs),
          "hold: the floor is there: the feet settle, then they may be seen");
    check(h.step(61000 + H::calmMs - 1, false, true, look) == H::Do::nothing && h.step(61000 + H::calmMs, false, true, look) == H::Do::freeze,
          "hold: then they stand frozen");
    asked = 0;
    check(h.step(70000, false, true, look) == H::Do::nothing && !asked, "hold: no look at the ground while nothing happens");
    check(h.step(71000, true, true, look) == H::Do::release && h.step(71050, true, true, look) == H::Do::nothing, "hold: attacked: free");
    check(h.step(72000, false, false, look) == H::Do::nothing && h.step(80000, false, false, look) == H::Do::nothing,
          "hold: away from the post: not frozen there, the keeper walks them back");
    check(h.step(81000, false, true, look) == H::Do::freeze, "hold: back on it");
    ground = G::waiting;
    check(!h.free(82000, look) && !h.firm() && h.frozen(), "hold: the room streamed out: they stay");
    check(h.step(82050, true, true, look) == H::Do::nothing, "hold: also when attacked");
    ground = G::there;
    check(h.step(83000, false, true, look) == H::Do::release, "hold: the room is back");
    h.placed();
    check(!h.firm() && h.frozen() && !h.settled(90000), "hold: put on the post: the floor proves itself again");
    h = {};
    ground = G::waiting;
    check(h.step(1, true, false, look) == H::Do::seat, "hold: a new owner without the floor holds them too");
}

/// Washed Ashore, 12-24: let go, she did not come down, and three calm seconds later she was frozen 1 m up for good.
void postHeight() {
    using H = PostHold;
    using S = H::Stance;
    const auto there = [] { return H::Ground::there; };
    const auto let = [&](H &h) { h.step(1000, false, true, there); return h.step(1050, false, true, there); };
    H h;
    let(h);
    const std::uint64_t calm = 1000 + H::calmMs;
    check(!h.settled(2000, .94f) && !h.settled(2000, -.4f) && h.settled(2000, .05f), "height: a new body is not shown in the air or in the floor");
    check(h.step(calm - 50, false, true, there, {.94f}) == H::Do::nothing, "height: time to come down");
    check(h.step(calm, false, true, there, {.94f}) == H::Do::seat && h.frozen() && h.firm() && h.lifted(), "height: still 0.94 m up: onto the floor, not frozen there");
    check(h.step(calm + 50, false, true, there) == H::Do::nothing, "height: once");
    for (const float off : {0.f, .1f, -.14f}) {
        H n;
        let(n);
        check(n.step(calm, false, true, there, {off}) == H::Do::freeze && !n.lifted(), "height: on a kerb or a step they are frozen as they stand");
    }
    H kerb;
    let(kerb);
    check(kerb.step(calm, false, true, there, {.3f}) == H::Do::seat && !kerb.lifted(), "height: a little off is put right and still turns to players");
    H head;
    let(head);
    check(head.step(calm, false, true, there, {1.7f, false, true}) == H::Do::nothing && !head.frozen(), "height: on a player's head: neither frozen nor pushed into them");
    check(head.step(calm + 1000, false, true, there, {0.f}) == H::Do::freeze, "height: the player left, they came down");
    H fresh;
    let(fresh);
    check(fresh.step(1900, true, true, there, {.94f, true}) == H::Do::nothing && fresh.step(2000, true, true, there, {.94f, true}) == H::Do::seat,
          "height: not shown yet: after a second, whatever goes on around");
    H owner;
    const auto waiting = [] { return H::Ground::waiting; };
    check(owner.step(1, false, true, waiting, {.94f}) == H::Do::seat, "height: a new owner does not hold them in the air either");
}

/// 12-24, Washed Ashore: the clerk who has to stay frozen did not look at who greeted her.
void frozenTurn() {
    const float pi = std::numbers::pi_v<float>;
    const auto near = [&](float a, float b) { return std::abs(std::remainder(a - b, 2 * pi)) < .03f; };
    check(near(FrozenTurn::towards(0, 0, 0, 5), 0) && near(FrozenTurn::towards(0, 0, -5, 0), pi / 2) && near(FrozenTurn::towards(0, 0, 5, 0), -pi / 2),
          "frozen turn: headings as a pose has them");
    FrozenTurn t;
    float h = pi - .2f;
    check(!t.step(1000, h, h), "frozen turn: nobody there, nothing moves");
    t.look(-pi + .8f, 5000);  // across the seam: 1 rad to the left, not 5.3 to the right
    float most = 0, was = h;
    for (std::uint64_t now = 1016; now < 2000; now += 16)
        if (const auto n = t.step(now, h, pi - .2f)) most = std::max(most, std::abs(*n - was)), was = h = *n;
    check(near(h, -pi + .8f) && most > 0 && most < .06f, "frozen turn: the short way round, a little each frame");
    check(!t.step(4000, h, pi - .2f), "frozen turn: looks at them");
    for (std::uint64_t now = 5000; now < 6000; now += 16)
        if (const auto n = t.step(now, h, pi - .2f)) h = *n;
    check(near(h, pi - .2f), "frozen turn: back to the post's heading");
    check(!t.step(7000, 0.f, pi - .2f), "frozen turn: done, the heading is not held for ever");
}

/// 12-24: between Wasted and the server's place the game showed a skyline and a hospital for 4 s.
void deathScreen() {
    namespace d = sixm::larp::death;
    using C = d::Curtain;
    check(d::offerPlaces(true, false, 900, 800) && !d::offerPlaces(true, false, 700, 800) && !d::offerPlaces(false, false, 900, 800) &&
              !d::offerPlaces(true, true, 900, 800) && !d::offerPlaces(true, false, 900, 0),
          "death: a placement follows: an offer from any distance, newer than the death, not taken yet");
    check(d::cardShows(false, 1, 1000, 0, 5000) && !d::cardShows(false, 1, 1000, 4000, 5000) && !d::cardShows(false, 1, 1000, 0, 31001) &&
              !d::cardShows(false, 0, 0, 0, 5000) && !d::cardShows(true, 1, 1000, 0, 5000), "death: the card until the respawn, not while waiting for a medic");
    check(d::clearsHud(false, true, false) && d::clearsHud(false, false, true) && !d::clearsHud(false, false, false) && !d::clearsHud(true, true, true),
          "death: the red picture has no objective, clock, cash or bar; roleplay's downed keeps them");

    // The log of 07:17, from the death at 0: black 4000-12200, a skyline until 13600, black until 15500, the hospital, placed at 16000.
    struct Out { std::uint64_t from{}, to{}; unsigned begins{}; bool wasted{}, glimpse{}; C::End end{}; };
    const auto run = [](auto change) {
        C c;
        Out o;
        for (std::uint64_t t = 0; t <= 60000; t += 50) {
            d::Input in;
            in.now = 100000 + t;
            in.live = true;
            in.deathStamp = 100000;
            in.dead = t < 12000;
            in.black = (t >= 4000 && t < 12200) || (t >= 13600 && t < 15500);
            in.places = t >= 8000 && t < 16000;
            in.placedAt = t >= 16000 ? 116000 : 0;
            in.teleport = t >= 16050 && t < 18000;
            change(in, t);
            const float dark = c.step(in);
            if (c.began()) o.from = t, ++o.begins;
            if (c.ended() != C::End::none) o.to = t, o.end = c.ended();
            o.wasted = o.wasted || (dark > 0 && in.dead && !in.black);
            o.glimpse = o.glimpse || (t >= 4000 && t < 18000 && dark < 1 && !in.black && !in.teleport);
        }
        return o;
    };
    const auto normal = run([](d::Input &, std::uint64_t) {});
    check(normal.begins == 1 && normal.from == 8000 && normal.to == 16050 && normal.end == C::End::placed && !normal.glimpse && !normal.wasted,
          "death: black from the game's black to the server's place, no picture between, never over Wasted");
    const auto own = run([](d::Input &in, std::uint64_t) { in.places = false; in.placedAt = 0; in.teleport = false; });
    check(!own.begins, "death: the game's own respawn has no curtain");
    check(!run([](d::Input &in, std::uint64_t) { in.downedMode = true; }).begins, "death: nor has roleplay's downed state");
    check(!run([](d::Input &in, std::uint64_t) { in.dead = in.black = false; }).begins, "death: nor somebody whose game never died");
    const auto lost = run([](d::Input &in, std::uint64_t) { in.placedAt = 0; in.teleport = false; in.places = true; });
    check(lost.begins == 1 && lost.end == C::End::timeout && lost.to == 12200 + C::maxHoldMs, "death: a placement that never comes: 8 s after the first picture at most, once");
    const auto near_ = run([](d::Input &in, std::uint64_t) { in.teleport = false; });
    check(near_.end == C::End::near_ && near_.to == 16000 + C::handOverMs, "death: placed close by, without a teleport curtain");
    const auto left = run([](d::Input &in, std::uint64_t t) { in.live = t < 10000; });
    check(left.end == C::End::session && left.to == 10000, "death: the session ended");
    const auto late = run([](d::Input &in, std::uint64_t t) { in.places = t >= 14000 && t < 16000; });
    check(late.begins == 1 && late.from == 14000, "death: the server's word comes late: from then on");
}

/// 12-24: every placed person hung in the air, because no floor was ever found.
void postFloors() {
    using H = PostHold;
    using G = H::Ground;
    // The game's own way to answer: the height through the reference, the yes as the result.
    // A real call, like the native: nothing for the compiler to fold away.
    static float from, height;
    static bool (*volatile native)(float, float &) = [](float f, float &out) { from = f; out = height; return true; };
    const auto over = [](float ground) { height = ground; return [](float f, float &out) { return native(f, out); }; };
    const auto near_ = postFloor(10, over(9.03f));
    check(near_.found && near_.ground == 9.03f && std::abs(near_.stand - 10.03f) < .001f && from > 10, "floor: the height the probe wrote is the one judged");
    check(postFloor(10, over(8.1f)).found && !postFloor(10, over(-9)).found && postFloor(10, over(-9)).stand == 10 && !postFloor(10, over(11.5f)).found,
          "floor: one 19 m down is not theirs, and they are not stood on it");
    const auto none = postFloor(10, [](float, float &out) { out = 9; return false; });
    check(!none.found && none.stand == 10, "floor: a height without a yes is none");
    check(!postFloor(10, [](float, float &) { return true; }).found, "floor: a yes without a height is none");

    // The host's loop: 50 ms a step; `floorAt` is where a person who is let go comes to stand (NAN: nowhere).
    struct Run { bool firm{}; std::uint64_t firmAt{}; unsigned trials{}; };
    const auto run = [](G ground, bool stands, std::uint64_t ms) {
        H h;
        Run r;
        bool onPost = true, loose = false;
        for (std::uint64_t t = 1000; t < 1000 + ms && !r.firm; t += 50) {
            const auto what = h.step(t, false, onPost, [&] { return ground; });
            if (what == H::Do::trial) ++r.trials, loose = true;
            if (what == H::Do::seat) onPost = true, loose = false;
            else if (loose && !stands) onPost = false;
            if (h.firm()) r.firm = true, r.firmAt = t - 1000;
        }
        return r;
    };
    const auto stands = run(G::noFloor, true, 60000);
    check(stands.firm && stands.trials == 1 && stands.firmAt >= H::floorWaitMs && stands.firmAt < 8000,
          "floor: none found with the room there: let go after 5 s, and who stands is free");
    const auto falls = run(G::noFloor, false, 600000);
    check(!falls.firm && falls.trials >= 5 && falls.trials <= 15, "floor: who falls is put back and tried again, less and less often, got " +
          std::to_string(falls.trials));
    check(run(G::waiting, false, 600000).trials == 0, "floor: never while the room streams in");
    H h;
    for (std::uint64_t t = 1000; !h.firm() && t < 20000; t += 50) h.step(t, false, true, [] { return G::noFloor; });
    h.step(30000, false, true, [] { return G::noFloor; });
    check(h.frozen() && h.free(31000, [] { return G::noFloor; }), "floor: one that was proven that way counts for a greeting");
}

void churn() {
    auto r = record({ped(1, 5), ped(2, 10)});
    auto p = plan({held(r.entries[0]), held(r.entries[1])}, record({ped(2, 10)}), {}, true, open());
    check(p.release == std::vector<std::uint64_t>{1} && p.gone == std::vector<std::uint64_t>{1} && p.create.empty(),
          "churn: an entity gone from the record is released and marked gone (the host fades it out)");
    auto changed = record({ped(1, 5)});
    changed.entries[0].generation = 2;
    p = plan({held(r.entries[0])}, changed, {}, true, open());
    check(p.release.size() == 1 && p.gone.empty() && p.create.size() == 1, "churn: a new generation is changed, not gone");
    Held leaving = held(r.entries[0]);
    leaving.leaving = true;
    p = plan({leaving, held(r.entries[1])}, record({ped(2, 10)}), {}, true, open());
    check(p.release.empty() && p.gone.empty() && p.create.empty(), "churn: one fading out is not released again");
    p = plan({leaving}, r, {}, true, open());
    check(p.release.empty() && p.create.size() == 1 && r.entries[p.create[0]].entity == 2,
          "churn: it comes back unchanged: kept (no creation for it), the others still created");
    p = plan({leaving}, changed, {}, true, open());
    check(p.release.size() == 1 && p.gone.empty() && p.create.size() == 1, "churn: it comes back changed: released and created again");
    // One fading out still holds its slot: with the slots full no creation passes it.
    std::vector<Held> full;
    WorldEntitiesV1 most{};
    most.epoch = 7, most.writtenUs = 1000;
    for (unsigned i = 0; i < maxSlots; ++i) {
        auto h = held(ped(100 + i, float(i)));
        h.leaving = i == 0;
        full.push_back(h);
        if (i) most.entries[most.count++] = ped(100 + i, float(i));
    }
    most.entries[most.count++] = ped(999, 1);
    p = plan(full, most, {}, true, open());
    check(p.create.empty() && p.release.empty(), "churn: a fading slot counts until it is gone");
    check(fadeOutAlpha(0) == 255 && fadeOutAlpha(fadeOutMs / 2) < 255 && fadeOutAlpha(fadeOutMs / 2) > 0 && fadeOutAlpha(fadeOutMs) == 0,
          "churn: the fade-out falls from 255 to 0 over fadeOutMs");
    check(fadeOutAlpha(0, 120) == 120 && fadeOutAlpha(fadeOutMs / 2, 120) <= 60, "churn: from the alpha it had (still fading in)");
    for (const int a : {60, 128, 200, 254})
        check(std::abs(fadeAlpha(fadeInSince(a)) - a) <= 1, "churn: coming back fades in from the alpha it has (" + std::to_string(a) + ")");
    check(fadeInSince(0) == 0 && fadeInSince(255) == fadeInMs, "churn: fade-in time bounds");
}

void ambientStrict() {
    using namespace sixm::larp::ambient;
    ResidentWindow window;
    sixm::WorldEntitiesV1 record{};
    record.epoch = 7; record.count = 1; record.writtenUs = 1000;
    check(!window.pause(record,7,10,true,true) && window.pause(record,7,11,true,false) && window.holding &&
          !window.pause(record,7,3011,true,false) && !window.holding, "bounded hold across an interrupted world feed");
    check(!window.pause(record,7,3100,true,true) && !window.pause(record,7,3101,false,false) &&
          !window.pause(record,7,3102,true,false), "withdrawal clears the hold");
    window.pause(record,7,3200,true,true);
    check(!window.pause(record,8,3201,true,false), "never carry handles to a new session");
    window.pause(record,7,3300,true,true);
    record.count = 0;
    check(!window.pause(record,7,3301,true,false), "empty roster retires immediately");
    ArrivalParking parkingWindow;
    check(!parkingWindow.active(1,true),"no offline suppression");
    parkingWindow.begin(500);
    check(parkingWindow.active(501,true) && !parkingWindow.active(5500,true),"parking hold expires even without shared traffic");
    parkingWindow.begin(6000);
    check(!parkingWindow.active(6001,false) && !parkingWindow.active(6002,true),"permit loss clears the parking hold");
    check(!recentCarPose(0, 20) && !recentCarPose(1000, 50) && recentCarPose(1000, 1500) &&
          !recentCarPose(1000, 1501), "stale or pending tickets do not count as near cars");
    check(std::abs(roadDegrees(1.5707963f) - 90.f) < .001f && std::abs(roadDegrees(-1.5707963f) + 90.f) < .001f,
          "ambient road headings use degrees before frame conversion");
    check(!probeParking(0,0,1,false) && !probeParking(3,3,1,false), "no probe outside the list");
    for (unsigned n = 1; n <= 64; ++n) {
        unsigned visited[64]{};
        for (unsigned sweep = 1; sweep <= (n+2)/3; ++sweep) {
            unsigned fast = 0, regular = 0;
            for (unsigned i = 0; i < n; ++i) {
                if (probeParking(i,n,sweep,false)) ++visited[i], ++fast;
                if (probeParking(i,n,sweep,true)) ++regular;
            }
            check(fast == std::min(n,3u) && regular == 1, "bounded parking probes during join and play");
        }
        for (unsigned i = 0; i < n; ++i) check(visited[i] != 0, "join survey covers the entire list");
    }
    check(parkingCandidate(.01f, 1.f, true, true) && !parkingCandidate(.2f, 0, true, true)
          && !parkingCandidate(0, 5, true, true) && !parkingCandidate(0, 0, false, true)
          && !parkingCandidate(0, 0, true, false), "reject rolling, multilevel, airborne or wrecked parking samples");
    check(waterAtSurface(true, 0.f, 0.f) && waterAtSurface(true, 12.f, 11.f) &&
          !waterAtSurface(true, 0.f, 2.f) && !waterAtSurface(false, 0.f, -1.f) && !waterAtSurface(true, NAN, 0.f),
          "reject streets at or below water while preserving bridges and dry land");
    Strict movingGate{}, parkedGate{};
    updateCars(movingGate, parkedGate, true, true, 10, 0, 100);
    check(movingGate.on && !parkedGate.on, "drivers cannot suppress empty parking");
    updateCars(movingGate, parkedGate, true, true, 0, 4, 101);
    check(movingGate.on && parkedGate.on, "temporary loss holds traffic during grace");
    updateCars(movingGate, parkedGate, true, true, 3, 4, 10100);
    check(!movingGate.on && parkedGate.on, "parking does not sustain moving traffic");
    updateCars(movingGate, parkedGate, false, false, 12, 12, 10101);
    check(!movingGate.on && !parkedGate.on, "both gates relinquished on leave");
    check(!sweepVehicle(false,true,true,true) && !sweepVehicle(false,true,false,false)
          && sweepVehicle(false,true,false,true) && !sweepVehicle(true,false,false,true)
          && sweepVehicle(true,false,true,true), "parked and moving traffic are independent at red lights");
    check(!replacementReady(false,false,true,false) && !replacementReady(true,true,false,true)
          && !replacementReady(true,false,false,false) && replacementReady(true,false,true,false)
          && replacementReady(true,false,false,true), "blocked, hidden or driverless traffic never suppresses the street");
    check(!outOfSightForSweep(true, true, 10000, true) && !outOfSightForSweep(false, false, 10000, false) &&
          !outOfSightForSweep(false, true, 1600, true) && !outOfSightForSweep(false, true, 400, false) &&
          outOfSightForSweep(false, true, 1681, true) && outOfSightForSweep(false, true, 441, false),
          "sweep: protect incoming cars, nearby pedestrians and unreadable projections");
    Strict s;
    std::uint64_t t = 1000;
    check(!s.update(true, 0, t) && !s.on && s.density(.7f) == .7f, "strict: granted but nothing sent yet -> the game's own");
    s.update(true, 1, t += 50);
    check(s.on && s.density(.7f) == 0.f, "strict: the first server entity -> the game's own off at once (no fade)");
    for (int i = 0; i < 90; ++i) s.update(true, 0, t += 100);
    check(s.on, "strict: a gap shorter than 10 s (re-creation, a stream gap) keeps it off");
    bool refill = false;
    for (int i = 0; i < 20; ++i) refill |= s.update(true, 0, t += 100);
    check(!s.on && refill && s.density(1.f) == 1.f, "strict: nothing for 10 s -> the game's own back, with one refill");
    check(!s.update(true, 0, t += 100), "strict: one refill only");
    s.update(true, 3, t += 100);
    check(s.on, "strict: server entities again -> off again");
    check(s.update(false, 3, t += 100) && !s.on, "strict: the server no longer asks -> the game's own at once");

    Facts street{false, false, false, false, true, 6};
    check(localAmbient(street), "sweep: a street car or ped of the game's own (type 6) goes");
    for (std::uint32_t type : {1u, 2u, 3u, 4u, 5u}) {
        Facts f = street;
        f.type = type;
        check(localAmbient(f), "sweep: every random ambient type goes");
    }
    for (std::uint32_t type : {0u, 7u, 8u, 9u, 10u}) {
        Facts f = street;
        f.type = type;
        check(!localAmbient(f), "sweep: unknown, mission, replay and tool entities stay");
    }
    Facts ours = street;
    ours.script = true;
    check(!localAmbient(ours), "sweep: SixM's (ViceHook's) entities stay");
    Facts mine = street;
    mine.player = true;
    check(!localAmbient(mine), "sweep: the player and the car the player uses stay");
    Facts staff = street;
    staff.scenario = true;
    check(!localAmbient(staff), "sweep: scenario peds (shop staff) stay");
    Facts aboard = street;
    aboard.scriptAboard = true;
    check(!localAmbient(aboard), "sweep: a car with a SixM ped in it stays");
    Facts unread = street;
    unread.known = false;
    check(!localAmbient(unread), "sweep: nothing is removed on a failed read");

    // 0.2.43 review fix 1: a shop's clerk out of its scenario (a robbery started, or another player's alarm) is not
    // street population: a ped at a robbery site or inside stays, and stays spared after it left the counter.
    Facts clerk = street;
    clerk.site = true;
    check(!localAmbient(clerk), "sweep: a ped at a robbery site or inside a shop stays (out of its scenario too)");
    SiteSpared spared;
    spared.spare(0x11, 0x22, 1000);
    check(spared.spared(0x11, 0x22, 1000 + 60000) && !spared.spared(0x11, 0x23, 2000), "sweep: a clerk seen at the site stays spared when it runs");
    check(!spared.spared(0x11, 0x22, 1000 + SiteSpared::keepMs), "sweep: spared for keepMs after it was last seen there");
    spared.spare(0x11, 0x22, 200000);
    check(spared.spared(0x11, 0x22, 200000 + SiteSpared::keepMs - 1), "sweep: seen again at the site renews it");
    spared.prune(200000 + SiteSpared::keepMs);
    check(spared.size() == 0, "sweep: old entries are pruned");
    spared.spare(0, 0, 1);
    check(spared.size() == 0, "sweep: an empty reference is never spared");
    for (unsigned i = 0; i < SiteSpared::most + 10; ++i) spared.spare(i + 1, 0, 5);
    check(spared.size() == SiteSpared::most && spared.spared(SiteSpared::most + 10, 0, 6), "sweep: the list is bounded (oldest dropped)");
    // 0.2.43 review fix 2: trains, carriages and coupled vehicles are never deleted (a deleted carriage crashes the game).
    Facts train = street;
    train.train = true;
    check(!localAmbient(train), "sweep: a train, a carriage or a vehicle with a trailer stays");
    // 0.2.43 review fix 6: without server police the game's own cops stay (the only police then).
    Facts cop = street;
    cop.law = true;
    check(!localAmbient(cop), "sweep: the game's own cop stays while the server runs no police");

    // Crime stays the game's to judge: shared NPCs near the player hear events while it commits one, for 10 s.
    WitnessWindow w;
    check(!w.update(false, 0, 1000) && !w.verdict(1000), "witness: no crime -> NPCs stay deaf");
    check(w.update(true, 0, 2000) && w.starsBefore == 0, "witness: a shot or a jacking opens the window (stars before kept)");
    check(w.update(false, 0, 11999) && !w.update(false, 1, 12000), "witness: open 10 s after the last crime, then deaf again");
    check(!w.verdict(5999) && w.verdict(6000) && !w.verdict(9000), "witness: one verdict line 4 s after the crime");
    w.update(true, 1, 13000);
    w.update(true, 1, 15000);
    check(w.update(false, 1, 24999) && w.starsBefore == 1, "witness: each crime extends the window; stars before from its start");

    // 2026-12-18 follow-up: an NPC this game owns witnesses another player's crime (the remote-owned witness).
    ReplicaDeeds d;
    d.ownedNpcM = 12.f;
    d.shooting = true;
    check(remoteCrime(d) == crimeShooting, "remote witness: another player shoots near an NPC this game owns: reported");
    d.ownedNpcM = -1.f;
    check(remoteCrime(d) == crimeNone, "remote witness: no owned NPC near: this game saw nothing (the NPC's owner reports it)");
    d.ownedNpcM = remoteWitnessRangeM + 1.f;
    check(remoteCrime(d) == crimeNone, "remote witness: out of the witness range");
    ReplicaDeeds fist;
    fist.ownedNpcM = 3.f;
    fist.meleeOnPlayer = true;
    check(remoteCrime(fist) == crimeNone, "remote witness: a fist fight between players is no crime");
    fist.meleeOnNpc = true;
    check(remoteCrime(fist) == crimeNone, "remote witness: a brawl that is also with a player stays a fist fight");
    ReplicaDeeds assault;
    assault.ownedNpcM = 3.f;
    assault.meleeOnNpc = true;
    check(remoteCrime(assault) == crimeAssault, "remote witness: punching an NPC is an assault");
    assault.killedNpc = true;
    check(remoteCrime(assault) == crimeKilling, "remote witness: the most serious crime wins");
    TheftWatch tw;
    check(!tw.seated(7, 1000), "theft: seated without a jacking is no theft");
    tw.jacking(7, 1000);
    check(tw.seated(7, 3000) && !tw.seated(7, 3100), "theft: a jacking, then seated: once");
    tw.jacking(8, 1000);
    check(!tw.seated(8, 1000 + TheftWatch::theftWindowMs + 1), "theft: seated long after: not this jacking");
    WitnessThrottle th;
    check(th.due(7, crimeShooting, 1000) && !th.due(7, crimeShooting, 3999) && th.due(7, crimeShooting, 4000), "throttle: one report per 3 s");
    check(th.due(7, crimeTheft, 1000) && th.due(9, crimeShooting, 1000) && !th.due(9, crimeNone, 1000), "throttle: per replica and crime");
    RemoteCrimeSpots spots;
    spots.add(100.f, 0.f, 0.f, 1000);
    check(spots.around(130.f, 0.f, 0.f, 2000) && !spots.around(100.f + remoteWitnessRangeM + 1.f, 0.f, 0.f, 2000),
          "remote witness: owned NPCs near a remote crime hear events (they react; their poses sync the reaction)");
    check(!spots.around(100.f, 0.f, 0.f, 1000 + WitnessWindow::witnessWindowMs), "remote witness: deaf again after the window");
    spots.prune(1000 + WitnessWindow::witnessWindowMs);
    check(spots.size() == 0, "remote witness: old spots pruned");
    for (int i = 0; i < 40; ++i) spots.add(float(i), 0, 0, 5000);
    check(spots.size() == RemoteCrimeSpots::most, "remote witness: bounded");
}

/// 0.2.43 teleport prewarm: the screen stays dark after a teleport until the destination's collision and the server's
/// people and cars there are in (adapters/larp/teleport_curtain.hpp); never past maxHoldMs; walking and driving never.
void curtainRules() {
    using namespace sixm::larp::curtain;
    {
        ambient::ParkingSurvey survey;
        for (int i=0; i<6; ++i) survey.observe(7,1000+i,10,0,0);
        for (int i=1; i<3; ++i) survey.observe(7,1200,10.f+8*i,0,0);
        check(!survey.ready(7,1300,0,0,0), "repeated bay cannot start parking prewarm");
        survey.observe(7,1400,34,0,0);
        check(survey.ready(7,1500,0,0,0), "four distinct local parking samples");
        check(!survey.ready(7,1500,0,0,5) && !survey.ready(8,1500,0,0,0) &&
              !survey.ready(7,1500,120,0,0) && !survey.ready(7,4500,0,0,0), "different floor, world, street or stale survey");
        Curtain c;
        Input in{1500,true,0,0,0,true,false,false,0,0};
        in.parkingSurvey = true;
        check(!c.step(in), "a survey without server support never covers a join");
        in.parkingSession = 7;
        in.now += 600;
        check(!c.step(in), "do not cover on an observation gap");
        in.now += 50;
        in.x += .075f;
        check(!c.step(in), "do not start a survey cover while walking");
        in.now += 50;
        check(c.step(in)==1.f && c.preparingParking(7) && !c.preparingParking(8), "cover an empty first join before asking for parked cars");
        in.now += minHoldMs;
        in.parkingSurvey = false;
        in.parkingSession = 0;
        in.population = true;
        in.live = 10;
        check(c.step(in)==1.f && !c.ended() && !c.preparingParking(7), "pedestrians alone cannot end a parking wait immediately");
        in.parkingArrival = true;
        in.pending = 4;
        in.now += 300;
        check(c.step(in)==1.f && !c.ended(), "stay covered during ticket creation");
        in.now += 500;
        in.pending = 0;
        in.live += 4;
        in.parkingArrival = false;
        c.step(in);
        check(!c.ended(), "ticket count alone does not mean the lot is shown");
        in.parkingReady = true;
        in.now += 50;
        c.step(in);
        check(c.ended() && c.why() == Why::ready && !c.preparingParking(7), "stop reporting as soon as the lot is ready");
        in.now += sparseAfterMs;
        c.step(in);
        check(!c.preparingParking(7) && c.count()==1, "one bounded cover per session");
        in.parkingReady = false;
        in.parkingSurvey = true;
        in.parkingSession = 7;
        in.now += 16;
        check(!c.step(in), "same session cannot re-arm on a second survey");
        in.parkingSession = 8;
        in.population = false;
        in.now += 16;
        check(c.step(in)==1.f && c.preparingParking(8), "fresh session in the same process can prepare");
        in.now += sparseAfterMs;
        c.step(in);
        check(c.ended() && !c.preparingParking(8), "missing replacement stream releases the screen");
    }
    {
        Curtain c;
        Input in{1000,true,0,0,0,true,true,false,4,0};
        check(c.step(in)==0.f,"no curtain on a normal first observation");
        in.parkingArrival = true;
        check(c.step(in)==1.f && c.began(),"shared parking prepares even without coordinate jump");
        in.now += maxHoldMs;
        c.step(in);
        in.now += sixm::larp::curtain::fadeInMs;
        check(c.step(in)==0.f && c.count()==1,"no repeated parking blackout");
        in.available = false;
        c.step(in);
        in.available = true;
        check(c.step(in)==0.f,"interrupted capture does not rearm parking");
        Curtain later;
        in.parkingArrival = false;
        later.step(in);
        in.now += 20000;
        in.parkingArrival = true;
        check(later.step(in)==0.f,"driving to a new lot later cannot black out the screen");
    }
    const auto frames = [](Curtain &c, Input in, std::uint64_t until, float &dark, const std::function<void(Input &)> &change = {}) {
        for (; in.now <= until; in.now += 16) {
            if (change) change(in);
            dark = c.step(in);
        }
        return in;
    };
    {
        Curtain c;
        Input in{1000, true, 0, 0, 0, true, true, false, 0, 10};
        float dark = 0;
        in = frames(c, in, 20000, dark, [](Input &i) { i.x += 60.f * .016f; });  // driving at 60 m/s
        check(c.count() == 0 && dark == 0.f, "curtain: driving fast is no teleport");
    }
    {
        Curtain c;
        Input in{1000, true, 0, 0, 0, true, true, false, 0, 0};
        float dark = 0;
        in = frames(c, in, 1500, dark);
        in.x = 2000, in.y = 2000, in.z = 40;  // the menu holds the player 40 m over the spot
        in.collisionLoaded = false;
        dark = c.step(in);
        check(c.began() && dark == 1.f, "curtain: a jump darkens the screen at once");
        in = frames(c, in, in.now + 2000, dark, [](Input &i) { i.z = i.now % 700 < 350 ? 140.f : 8.f; });  // heights, no ground yet
        check(dark == 1.f, "curtain: dark while the ground streams in");
        in.z = 1, in.collisionLoaded = true, in.pending = 12, in.live = 3;
        in = frames(c, in, in.now + 1000, dark);
        check(dark == 1.f, "curtain: dark while the server's people are still being created");
        in.pending = 0, in.live = 18;
        in = frames(c, in, in.now + 700, dark);
        check(c.phase() != Phase::holding && c.why() == Why::ready, "curtain: clears once they are created and placed");
        in = frames(c, in, in.now + 600, dark);
        check(dark == 0.f && !c.held(), "curtain: faded back in");
        check(c.heldMs() < maxHoldMs, "curtain: held less than the limit when ready");
    }
    {
        // The teleport of 12-24 (module log): ms after the jump and how many people and cars of the new street
        // were live. The server goes on adding: 3 were being created at the limit, and at no time none.
        const std::pair<unsigned, unsigned> street[] = {{1467, 1}, {2382, 2}, {2468, 4}, {2533, 5}, {2627, 6}, {2794, 9}, {3299, 10},
                                                        {4194, 11}, {4526, 12}, {5293, 13}, {5427, 14}, {5825, 15}, {5926, 16}};
        const auto clearAfter = [&](unsigned creating) {
            Curtain c;
            Input in{1000, true, 0, 0, 0, true, true, false, 0, 30};
            float dark = 0;
            in = frames(c, in, 1500, dark);
            in.x = -1622;
            const auto jumped = in.now;
            frames(c, in, jumped + 9000, dark, [&](Input &i) {
                i.live = 0, i.pending = creating;
                for (const auto &[ms, n] : street) if (i.now >= jumped + ms) i.live = n;
            });
            check(c.why() != Why::timeout && c.count() == 1, "curtain: a street that is never finished does not hold the screen until the limit");
            return c.heldMs();
        };
        const auto few = clearAfter(3), more = clearAfter(5);
        check(few >= 2600 && few < 2700, "curtain: 6 live and 3 being created: most of the street is there (" + std::to_string(few) + ")");
        check(more >= 3299 && more < 3400, "curtain: 5 being created: 10 live (" + std::to_string(more) + ")");
        check(clearAfter(0) == few, "curtain: nobody being created still needs six there");
        check(!mostlyThere(0, 0) && !mostlyThere(5, 3) && mostlyThere(6, 3), "curtain: mostly there is two of three");
        Curtain quiet;  // two people and a third on the way: enough for a quiet street, after sparseAfterMs
        Input in{1000, true, 0, 0, 0, true, true, false, 1, 2};
        float dark = 0;
        in = frames(quiet, in, 1100, dark);
        in.x = 900;
        in = frames(quiet, in, in.now + 5000, dark);
        check(quiet.why() == Why::sparse && quiet.heldMs() >= sparseAfterMs && quiet.heldMs() < sparseAfterMs + 50, "curtain: a quiet street does not wait for its last person");
    }
    {
        Curtain c;  // a laggy client or a server that never sends: the teleport still finishes
        Input in{1000, true, 0, 0, 0, false, true, false, 30, 0};
        float dark = 0;
        in = frames(c, in, 1100, dark);
        in.x = 5000;
        in = frames(c, in, in.now + 7000, dark);
        check(c.why() == Why::timeout && c.heldMs() >= maxHoldMs && c.heldMs() < maxHoldMs + 50 && !c.held(), "curtain: never past maxHoldMs");
    }
    {
        Curtain c;  // an apartment: no street to wait for
        Input in{1000, true, 0, 0, 0, true, true, true, 5, 0};
        float dark = 0;
        in = frames(c, in, 1100, dark);
        in.x = 900;
        in = frames(c, in, in.now + 2000, dark);
        check(c.why() == Why::interior && c.heldMs() <= minHoldMs + 50, "curtain: an interior clears after the minimum");
    }
    {
        Curtain c;  // water: nothing comes, the street is quiet
        Input in{1000, true, 0, 0, 0, true, true, false, 0, 0};
        float dark = 0;
        in = frames(c, in, 1100, dark);
        in.x = -3000;
        in = frames(c, in, in.now + 5000, dark);
        check(c.why() == Why::sparse && c.heldMs() >= sparseAfterMs && c.heldMs() < maxHoldMs, "curtain: a quiet place clears after sparseAfterMs");
    }
    {
        Curtain c;  // story mode or a server without population: a teleport is not darkened at all
        Input in{1000, true, 0, 0, 0, true, false, false, 0, 0};
        float dark = 0;
        in = frames(c, in, 1100, dark);
        in.y = 3000;
        in = frames(c, in, in.now + 2500, dark);
        check(c.count() == 0 && dark == 0.f, "curtain: without server population no curtain");
    }
    {
        Curtain c;  // the character goes (death camera, loading): the curtain never stays dark
        Input in{1000, true, 0, 0, 0, true, true, false, 9, 0};
        float dark = 0;
        in = frames(c, in, 1100, dark);
        in.x = 700;
        dark = c.step(in);
        in.available = false;
        in = frames(c, in, in.now + 1000, dark);
        check(dark == 0.f, "curtain: no character, no dark screen");
    }
}

/// 0.2.47: every path that places the player shows one dark screen. The screen is all that is black together: the teleport
/// curtain, the death curtain, a door's fade and the game's own black. Times of the join are ViceHook.log's of 12-24.
struct DoorGame {
    sixm::door::Pt to{};
    bool moved{};
    int interior{};
    sixm::door::Collision collision(const sixm::door::Pt &) { return sixm::door::Collision::ready; }
    void focus(const sixm::door::Pt &) {}
    void clearFocus() {}
    int interiorAt(const sixm::door::Pt &) { return 5; }
    bool interiorValid(int) { return true; }
    bool ready(int) { return true; }
    void pin(int) {}
    void unpin(int) {}
    std::uint32_t nameHash(int, sixm::door::Pt &) { return 0; }
    bool floorBelow(const sixm::door::Pt &from, double, double &z) { z = from.z - 2; return true; }
    std::uint32_t roomOfPlayer() { return 0; }
    int activateSets(int, const std::uint32_t *, int count, int &v) { return v = count; }
    bool place(const sixm::door::Pt &p) { to = p, moved = true; return true; }
    int interiorOfPlayer() { return interior; }
    void log(const char *) {}
};
struct Scene {
    curtain::Curtain curtain;
    curtain::PlaceWatch place;
    death::Curtain death;
    sixm::door::Machine<DoorGame> doors;
    DoorGame game;
    sixm::door::Spec spec;
    curtain::Input in;   ///< the player and the street; a script changes it
    death::Input dying;
    std::uint64_t start = 100000, sequence{};
    bool oldRule{};      ///< before 0.2.47: a placement is not told to the curtain
    // What the player saw.
    unsigned blacks{};
    std::uint64_t darkFrom{}, darkTo{};
    bool changing{};     ///< the clothes changed, or a body was missing, in a visible picture after the placement began
    float dark{};
    Scene() { in.available = in.collisionLoaded = true; }
    void frame(std::uint64_t t) {
        in.now = start + t;
        if (game.moved) in.x = float(game.to.x), in.y = float(game.to.y), in.z = float(game.to.z), game.moved = false;
        if (spec.usable()) {
            sixm::door::Me me;
            me.available = in.available, me.mayMove = true, me.interval = 1, me.sequence = ++sequence;
            me.x = in.x, me.y = in.y, me.z = in.z;
            doors.step(game, spec, me, in.now);
            in.interior = std::abs(in.x - spec.inside.x) < 5 && std::abs(in.y - spec.inside.y) < 5;
            game.interior = in.interior ? 5 : 0;
        }
        in.place = in.available && !oldRule ? place.look(in.now, in.x, in.y, in.z) : curtain::Placing{};
        in.dark = death.held();
        in.doorFading = doors.phase() == sixm::door::Machine<DoorGame>::Phase::fadeOut;
        float now = curtain.step(in);
        dying.now = in.now;
        dying.teleport = curtain.phase() == curtain::Phase::holding;
        now = std::max({now, death.step(dying), doors.fade(in.now), dying.black ? 1.f : 0.f});
        if (now >= 1.f && dark < 1.f) ++blacks, darkFrom = darkFrom ? darkFrom : t;
        if (now < 1.f && dark >= 1.f) darkTo = t;
        changing = changing || (darkFrom && now < 1.f && (in.dress == curtain::Dress::waiting || !in.available));
        dark = now;
    }
    template <class F> void run(std::uint64_t from, std::uint64_t to, F &&script) {
        for (auto t = from; t < to; t += 16) script(t), frame(t);
    }
};
/// The game under a far placement, stepped by the module's own order of calls (FarSteps). A setter before `takesAt` returns
/// and changes nothing. The ground is loaded from `groundAt` on, but for `goneFrom` to `backAt`.
struct FirstLoad {
    std::uint64_t takesAt{}, groundAt{}, goneFrom{~0ull}, backAt{~0ull};
    float run{};              ///< metres a second the player walks on from the place, as a held key does
    std::uint64_t readMs = 48;
    sixm::larp::FarSteps steps;
    std::uint64_t sequence{}, nextRead{}, doneAt{}, arrivedAt{}, now{}, holdsAt{};
    float x{-2352.7f}, readX{-2352.7f}, z{}, readZ{};
    bool frozen{}, dropped{};  ///< dropped: free to fall at the place while the ground there is not loaded
    unsigned told{};
    static constexpr float placeX = 1960;
    const sixm::larp::PlaceReadback &read() const { return steps.read(); }
    // FarSteps' game
    bool focus() { return true; }
    sixm::larp::Collision ground() const {
        return now >= groundAt && !(now >= goneFrom && now < backAt) ? sixm::larp::Collision::ready : sixm::larp::Collision::waiting;
    }
    bool hold() { x = placeX, z = 1, frozen = true, holdsAt = now; return true; }
    void release() { frozen = false; }
    bool place() {
        if (now >= takesAt) x = placeX, z = 0, arrivedAt = arrivedAt ? arrivedAt : now;
        return true;
    }
    bool turn() { return true; }
    void tried() {}
    void missed() { ++told; }
    void frame(std::uint64_t t) {
        const auto passed = now ? t - now : 0;
        now = t;
        if (arrivedAt && !frozen) x += run * float(passed) / 1000;
        if (now >= nextRead) nextRead = now + readMs, readX = x, readZ = z, ++sequence;
        if (!doneAt) {
            const auto out = steps.step(*this, now, sequence, {readX - placeX, 0, readZ});
            if (out == sixm::larp::FarSteps::Out::done) {
                doneAt = now;
                if (steps.held()) release();  // SharedSpawn::finishFar
            }
        }
        dropped = dropped || (!frozen && std::abs(x - placeX) < 50 && ground() != sixm::larp::Collision::ready && (doneAt || holdsAt));
    }
};
void placeReadback() {
    using R = sixm::larp::PlaceReadback;
    {   // 12-24: the first setter 454 ms after the body; the story lets go of the player by 1421 ms.
        FirstLoad g;
        g.takesAt = 1421;
        for (std::uint64_t t = 454; t < 8000 && !g.doneAt; t += 16) g.frame(t);
        check(g.readX == FirstLoad::placeX && g.doneAt, "placed: done is said when the player was read at the place");
        check(g.arrivedAt < 1421 + R::retryMs + 100 && g.doneAt < g.arrivedAt + 250, "placed: set again within a quarter of a second, not after 6 s (" +
              std::to_string(g.arrivedAt) + ", " + std::to_string(g.doneAt) + ")");
        check(g.read().tries() >= 4 && g.told == g.read().tries() - 1, "placed: each try that did not take is told once");
    }
    {   // A game that never lets go: never done, and not a setter every frame.
        FirstLoad g;
        g.takesAt = ~0ull;
        for (std::uint64_t t = 454; t < 30454; t += 16) g.frame(t);
        check(!g.doneAt && g.read().tries() > 30 && g.read().tries() < 50, "placed: a setter that never takes is never done (" + std::to_string(g.read().tries()) + ")");
    }
    {   // Moved back after one reading at the place: not done, told as such, set again.
        const sixm::larp::FromPlace story{900, 0, 0};
        R r;
        check(r.step(1000, 5, {900, 0, 0}) == R::Step::set, "placed: the first setter");
        r.submitted(1000, 5, story);
        check(r.step(1010, 5, {900, 0, 0}) == R::Step::wait && !r.missed(), "placed: the reading from before the setter says nothing");
        check(r.step(1050, 6, {0, 0, 0}) == R::Step::wait, "placed: one reading is not enough");
        check(r.step(1066, 6, {0, 0, 0}) == R::Step::wait, "placed: the same reading does not count twice");
        check(r.step(1100, 7, {900, 0, 0}) == R::Step::wait && r.missed() && r.putBack(), "placed: the game moved the player back");
        check(r.step(1300, 8, {900, 0, 0}) == R::Step::set && !r.missed(), "placed: and it is set again");
        r.submitted(1300, 8, story);
        check(r.step(1350, 9, {0.3, 0.2, -0.1}) == R::Step::wait && r.step(1450, 11, {0.3, 0.2, -0.1}) == R::Step::done && r.sinceFirst(1450) == 450, "placed: there");
        R floor;
        floor.submitted(1000, 1, story);
        check(floor.step(1050, 2, {0, 0, 30}) == R::Step::wait && floor.step(1300, 3, {0, 0, 30}) == R::Step::set, "placed: another floor is not the place");
        R turned;
        turned.submitted(1000, 1, story);
        turned.again();
        check(turned.step(1050, 2, {0, 0, 1}) == R::Step::set && turned.step(1200, 3, {0, 0, 1}) == R::Step::set, "placed: held over the place is not put there");
        R silent;
        silent.submitted(1000, 1, story);
        check(silent.step(9000, 1, {900, 0, 0}) == R::Step::wait, "placed: without a reading nothing is set again");
    }
    {   // The ground is there for the first try, which the story ignores, and gone for the ones after it. The player is held
        // over the place meanwhile: that is no arrival, and nobody is let go of over missing ground.
        FirstLoad g;
        g.takesAt = 1421, g.groundAt = 454, g.goneFrom = 600, g.backAt = 9000;
        for (std::uint64_t t = 16; t < 20000 && !g.doneAt; t += 16) g.frame(t);
        check(g.holdsAt > 4000 && g.holdsAt < 4100, "placed: held over a place that loads for more than 4 s");
        check(g.doneAt > 9000 && g.doneAt < 9400 && !g.dropped && !g.frozen && g.z == 0.f,
              "placed: no done and no letting go while the ground there is not loaded (" + std::to_string(g.doneAt) + ")");
    }
    {   // The same with the ground lost between the setter that took and the reading that says so.
        FirstLoad g;
        g.groundAt = 454, g.goneFrom = 470, g.backAt = 3000;
        for (std::uint64_t t = 16; t < 20000 && !g.doneAt; t += 16) g.frame(t);
        check(g.doneAt >= 3000 && g.doneAt < 3300, "placed: done waits for the ground (" + std::to_string(g.doneAt) + ")");
    }
    // The game never takes the setter, and the player stands a few metres from the place all along: at home already is no home.
    for (const float stands : {3.f, 8.f, 14.f}) {
        for (const std::uint64_t frameMs : {16, 333, 500, 1000}) {
            FirstLoad g;
            g.takesAt = ~0ull, g.groundAt = 454, g.x = g.readX = FirstLoad::placeX - stands;
            for (std::uint64_t t = frameMs; t < 30000 && !g.doneAt; t += frameMs) g.frame(t);
            check(!g.doneAt && g.read().tries() > 10, "placed: a player who stands " + std::to_string(int(stands)) + " m away was not put there, at " +
                  std::to_string(frameMs) + " ms a picture (done at " + std::to_string(g.doneAt) + ")");
        }
        for (const std::uint64_t frameMs : {16, 333, 500}) {  // and one who was, and runs on
            FirstLoad g;
            g.groundAt = 454, g.run = 7, g.x = g.readX = FirstLoad::placeX - stands;
            for (std::uint64_t t = frameMs; t < 30000 && !g.doneAt; t += frameMs) g.frame(t);
            check(g.doneAt && g.read().tries() == 1, "placed: put there from " + std::to_string(int(stands)) + " m away and running on, at " + std::to_string(frameMs) + " ms a picture");
        }
    }
    {   // The keys held still.
        sixm::larp::StillKeys k;
        bool wanted = true;
        const auto hold = [&](std::uint64_t now, bool dark, bool player = true) { return k.hold(now, player, dark, [&] { return wanted; }); };
        check(!hold(900, true), "still: nothing before the first setter");
        k.step(1000);
        check(hold(1016, true) && hold(1016, false) && hold(1999, true) && !hold(2000, true) && !hold(2016, true), "still: over a second after the last step");
        for (std::uint64_t t = 5000; t < 20000; t += 50) k.step(t);
        check(hold(20016, true) && !hold(20016, false), "still: a setter that never takes holds the keys in the dark, not once the picture is back");
        check(hold(20032, true), "still: (the picture's state is asked each frame)");
        wanted = false;
        check(!hold(20048, true), "still: ends when the client has taken the answer");
        wanted = true;
        check(!hold(20064, true), "still: and stays ended");
        k.step(21000);
        check(hold(21016, false) && !hold(21032, true, false) && !hold(21048, true), "still: a new placement holds again; no player, no hold");
        k.step(22000), k.stop();
        check(!hold(22016, true), "still: a cutscene, a refusal");
    }
    for (const std::uint64_t frameMs : {16, 333, 500}) {  // a key held all the time, down to two pictures a second
        FirstLoad g;
        g.groundAt = 454, g.run = 7, g.readMs = 48;
        for (std::uint64_t t = frameMs; t < 30000 && !g.doneAt; t += frameMs) g.frame(t);
        check(g.doneAt && g.doneAt < 454 + 4 * frameMs + 200 && g.read().tries() == 1,
              "placed: a player who runs on from the place was put there, at " + std::to_string(frameMs) + " ms a picture (" + std::to_string(g.read().tries()) + " tries)");
    }
}
void oneBlack() {
    using curtain::Dress;
    const auto at = [](std::uint64_t t, std::uint64_t when) { return t >= when && t < when + 16; };
    // The join. 0: the story world at the save; 90 the placement loads; 450 the setter, which does not move the player; 6150
    // the client's second try; 6480 placed; 6700 admitted; 7190 the new body; 8600 dressed; 8200 the street's records.
    const auto join = [&](Scene &s, std::uint64_t session, std::uint64_t t, std::uint64_t t0) {
        const auto u = t - t0;
        if (t < t0) return;
        if (u >= 90 && u < 450) s.place.run(session, 1960, 1569, 4);
        if (at(u, 450)) s.place.submitted(s.start + t);
        if (u >= 6150 && u < 6480) s.place.run(session, 1960, 1569, 4);
        if (at(u, 6480)) s.place.submitted(s.start + t), s.in.x = 1960, s.in.y = 1569, s.in.z = 4;
        s.in.admitted = u >= 6700 && !(u >= 7190 && u < 7350);
        s.in.available = !(u >= 7190 && u < 7320);
        s.in.dress = !s.in.admitted || u < 6900 ? Dress::unknown : u < 8600 ? Dress::waiting : Dress::done;
        s.in.population = u >= 8200;
        s.in.parkingSession = u >= 8200 ? session : 0;
        s.in.parkingArrival = u >= 9360 && u < 11000;
        s.in.pending = u >= 8200 && u < 11000 ? 4 : 0;
        s.in.live = u >= 11000 ? 20 : u >= 10000 ? 8 : 0;
    };
    {
        Scene s;
        s.in.x = -2352, s.in.y = -5522;
        s.run(0, 30000, [&](std::uint64_t t) { join(s, 7, t, 0); });
        check(s.blacks == 1 && s.darkFrom < 120 && !s.changing, "one black: a join is dark from the placement on, once, and nobody sees the clothes change");
        check(s.darkTo >= 10000 && s.darkTo < 10100 && s.curtain.why() == curtain::Why::ready, "one black: a join clears when most of the street is there");
        Scene old;
        old.oldRule = true;
        old.in.x = -2352, old.in.y = -5522;
        old.run(0, 30000, [&](std::uint64_t t) { join(old, 7, t, 0); });
        check(old.darkFrom > 9000, "one black: (without the placement the picture stays until the first lot, as in the recording)");
        // Off to another server: a new session, another epoch of the lots.
        s.in.x = -2352, s.in.y = -5522, s.in.population = false, s.in.parkingSession = 0, s.in.live = 0;
        s.curtain.step(s.in);
        s.blacks = 0, s.darkFrom = 0, s.changing = false;
        s.run(30016, 70000, [&](std::uint64_t t) { join(s, 8, t, 40000); });
        check(s.blacks == 1 && s.darkFrom < 40120 && !s.changing, "one black: joining after leaving another server");
    }
    // The join of 12-24, with the module's own second setter. Times from the module log: 0 is the body's first reading
    // (35:55.488), the ground is there at 454; from the arrival on: admitted 160, the new body 640 (not before 3 s after the
    // first reading, creator_host.inl), dressed 1400 after it, the street as counted. The street may wait for the new body
    // (`withBody`) or not: the log does not say, so both. Two to four people are being created all the time.
    const std::pair<unsigned, unsigned> street[] = {{3270, 2}, {3570, 3}, {3635, 4}, {4701, 6}, {4848, 8}, {4920, 9}, {5019, 10}, {5475, 11}, {5763, 12},
                                                    {5953, 13}, {6019, 14}, {6319, 15}, {6687, 16}, {6841, 17}, {6924, 18}, {7253, 19}, {8218, 20}};
    for (const std::uint64_t takesAt : {700, 1421}) {
        for (const bool withBody : {false, true}) {
            Scene s;
            FirstLoad g;
            g.takesAt = takesAt, g.groundAt = 454;
            s.in.x = g.x, s.in.y = 0;
            s.run(0, 30000, [&](std::uint64_t t) {
                if (t >= 90 && !g.doneAt) {
                    s.place.run(7, FirstLoad::placeX, 0, 0, g.steps.loading());
                    g.frame(t);
                    if (g.doneAt) s.place.submitted(s.start + t, true);
                }
                if (!g.arrivedAt) return;
                s.in.x = g.x;
                const auto arrived = g.arrivedAt, body = std::max<std::uint64_t>(arrived + 640, 3000);
                s.in.available = !(t >= body && t < body + 130);
                s.in.admitted = t >= arrived + 160 && !(t >= body && t < body + 160);
                s.in.dress = !s.in.admitted ? Dress::unknown : t < body + 1400 ? Dress::waiting : Dress::done;
                const auto from = withBody ? body - 640 : arrived;
                s.in.population = t >= from + 1640;
                s.in.live = 0;
                for (const auto &[ms, n] : street) if (t >= from + ms) s.in.live = n;
                s.in.pending = !s.in.population ? 0 : s.in.live < 20 ? 4 : 2;
            });
            const auto black = s.darkTo - s.darkFrom;
            const std::string said = " (setter takes at " + std::to_string(takesAt) + (withBody ? ", street after the body: " : ": ") + std::to_string(black) + " ms black)";
            if (std::getenv("SIXM_TEST_TIMES")) std::cout << "join 10:35" << said << " why " << curtain::text(s.curtain.why()) << "\n";
            check(s.blacks == 1 && s.darkFrom < 120 && !s.changing && s.dark == 0.f, "one black: the join of 10:35" + said);
            check(black < 7600 && (withBody || s.curtain.why() == curtain::Why::ready), "one black: the join of 10:35 is short" + said);
        }
    }
    {   // Start Inside: the street door, dressed and the street there at once; the server's move 2.5 s later.
        Scene s;
        s.spec.entrance = {true, 1960, 1569, 4, 0};
        s.spec.inside = {true, 2100, 1700, 60, 0};
        s.in.x = -2352;
        s.run(0, 20000, [&](std::uint64_t t) {
            if (t >= 90 && t < 450) s.place.run(7, 1960, 1569, 4);
            if (at(t, 450)) s.place.submitted(s.start + t), s.in.x = 1960, s.in.y = 1569, s.in.z = 4;
            s.in.admitted = t >= 700;
            s.in.dress = s.in.admitted ? Dress::done : Dress::unknown;
            s.in.population = t >= 900, s.in.live = t >= 1000 ? 20 : 0;
            s.in.homeDoor = std::abs(s.in.x - 1960) < 5;
            if (at(t, 3300)) s.spec.moveSerial = 1, s.spec.moveTo = 1, s.spec.moveStamp = s.start + t;
        });
        check(s.blacks == 1 && s.darkFrom < 120 && s.in.interior && s.dark == 0.f, "one black: a join that goes on into the home");
        // Out of the home and in again by the door.
        for (const bool out : {true, false}) {
            const std::uint64_t t0 = out ? 20016 : 50016;
            s.blacks = 0;
            s.run(t0, t0 + 25000, [&](std::uint64_t t) {
                if (at(t, t0 + 1008)) {
                    sixm::door::Me me;
                    me.available = me.mayMove = true, me.interval = 1, me.x = s.in.x, me.y = s.in.y, me.z = s.in.z;
                    check(s.doors.press(s.spec, me, s.start + t), "one black: the door opens");
                }
                s.in.pending = !s.in.interior && t < t0 + 5000 ? 6 : 0;
            });
            check(s.blacks == 1 && s.in.interior == !out && s.dark == 0.f, out ? "one black: leaving the home" : "one black: entering the home");
        }
    }
    {   // F8: the menu holds the player at several heights over the spot; the old street's records go and the new ones come.
        Scene s;
        s.in.population = true, s.in.live = 20, s.in.admitted = true;
        s.run(0, 20000, [&](std::uint64_t t) {
            if (at(t, 1008)) s.in.x = 3000;
            s.in.z = t >= 1008 && t < 3000 ? (t % 700 < 350 ? 140.f : 8.f) : 1.f;
            s.in.collisionLoaded = t < 1008 || t >= 3000;
            s.in.population = t < 1100 || t >= 2500;
            s.in.live = t < 1008 || t >= 4000 ? 20 : 0;
        });
        check(s.blacks == 1 && s.darkFrom < 1040 && s.dark == 0.f, "one black: a teleport from the menu");
    }
    // A death: Wasted, the game's black, the server's place far away; `again`: killed at the hospital before it.
    const auto die = [&](bool again) {
        Scene s;
        s.in.population = s.in.admitted = true, s.in.live = 20;
        const std::uint64_t shift = again ? 14000 : 0;
        s.run(0, 60000, [&](std::uint64_t t) {
            auto &d = s.dying;
            d.live = true;
            d.deathStamp = s.start + (again && t >= 14000 ? 14000 : 0);
            const auto u = again && t >= 14000 ? t - 14000 : t;
            d.dead = u < 12000;
            d.black = (u >= 4000 && u < 12200) || (u >= 13600 && u < 15500);
            const auto v = t - shift;
            d.places = u >= 8000 && !(t >= shift && v >= 17500);
            s.in.available = !d.dead && !d.black;
            if (t < shift) return;
            if (v >= 15600 && v < 17500) s.place.run(7, 2000, 0, 0);  // the place loads
            if (at(v, 17500)) s.place.submitted(s.start + t), s.dying.placedAt = s.start + t, s.in.x = 2000;
            s.in.dress = v >= 17600 && v < 20500 ? Dress::waiting : Dress::done;  // the saved look goes on again
            s.in.pending = v >= 17500 && v < 19500 ? 5 : 0;
        });
        return s;
    };
    const auto once = die(false), twice = die(true);
    check(once.blacks == 1 && !once.changing && once.dark == 0.f, "one black: a death, from the game's black to the street of the server's place, dressed");
    check(twice.blacks == 1 && !twice.changing && twice.dark == 0.f, "one black: killed again inside the death curtain: the same black until the server's place (" + std::to_string(twice.blacks) + ")");
    {   // The second death and then no place at all.
        death::Curtain c;
        death::Input d;
        std::uint64_t to = 0;
        unsigned begins = 0;
        for (std::uint64_t t = 0; t < 120000; t += 50) {
            d.now = 100000 + t, d.live = d.places = true, d.deathStamp = t < 5000 ? 100000 : 105000, d.dead = t < 4000 || (t >= 5000 && t < 17000);
            c.step(d);
            begins += c.began();
            if (c.ended() != death::Curtain::End::none) to = t;
        }
        check(begins == 1 && to == 17000 + death::Curtain::maxHoldMs && c.again(), "one black: a second death without a place: 8 s after they stand up at most (" + std::to_string(begins) + ", " + std::to_string(to) + ")");
    }
    {   // The survey of an empty lot (four free bays, no shared cars yet) is asked for under the same black.
        Scene s;
        unsigned asked = 0;
        s.run(0, 30000, [&](std::uint64_t t) {
            if (t >= 96 && t < 480) s.place.run(7, 3000, 0, 0);
            if (at(t, 480)) s.place.submitted(s.start + t), s.in.x = 3000;
            s.in.admitted = t >= 700, s.in.population = t >= 900, s.in.live = t >= 1000 ? 20 : 0;
            s.in.parkingSession = t >= 900 ? 9 : 0, s.in.parkingSurvey = t >= 1100 && t < 3000, s.in.parkingReady = t >= 3000;
            asked += s.curtain.preparingParking(9);
        });
        check(s.blacks == 1 && asked > 20 && s.darkTo >= 3000 && s.darkTo < 3050, "one black: the first lot is prepared under the placement's black");
    }
    for (const bool lateSession : {false, true}) {  // the first shared lot comes only after the picture is back
        Scene s;
        if (lateSession) s.in.parkingSession = 8;  // the server before this one
        s.run(0, 20000, [&](std::uint64_t t) {
            if (at(t, 96)) s.place.run(7, 3000, 0, 0), s.place.submitted(s.start + t), s.in.x = 3000;
            s.in.admitted = t >= 300, s.in.population = t >= 400, s.in.live = t >= 500 ? 20 : 0;
            if (t >= 5008) s.in.parkingSession = 9;
            s.in.parkingArrival = t >= 5200 && t < 7000, s.in.pending = s.in.parkingArrival ? 3 : 0;
        });
        check(s.blacks == 1 && s.darkTo < 2000, "one black: a lot that comes after the picture is back does not darken it again");
    }
    // Nobody is stuck on black, whatever never comes; and what timed out does not go dark again.
    const auto stuck = [&](auto script) {
        Scene s;
        s.run(0, 60000, script(s));
        return s;
    };
    const auto noGround = stuck([&](Scene &s) { return [&](std::uint64_t t) {
        if (t >= 96 && t < 30000) s.place.run(7, 3000, 0, 0);
        if (at(t, 30000)) s.place.submitted(s.start + t), s.in.x = 3000;
        s.in.population = true, s.in.admitted = true;
    }; });
    check(noGround.blacks == 1 && noGround.darkTo <= 96 + curtain::maxPlaceMs + 32 && noGround.dark == 0.f, "one black: a place that does not load: 15 s at most, and not dark again on arrival");
    const auto never = stuck([&](Scene &s) { return [&](std::uint64_t t) {
        if (at(t, 96)) s.place.run(7, 3000, 0, 0), s.place.submitted(s.start + t), s.in.x = 3000;
        s.in.dress = Dress::waiting, s.in.pending = 9;
    }; });
    const auto held = stuck([&](Scene &s) { return [&](std::uint64_t t) {  // loaded, and the game never takes the setter
        if (t >= 96 && t < 30000) s.place.run(7, 3000, 0, 0, t < 480);
        s.in.population = true, s.in.admitted = true;
    }; });
    check(held.blacks == 1 && held.darkTo <= 96 + curtain::maxBlackMs + 32 && held.dark == 0.f, "one black: a player the game does not let go of: 10 s at most");
    // The place loads for 10 to 15 s, and the game lets go of the player a second after that: dressed 2 s after the arrival.
    for (const std::uint64_t loads : {9000, 10500, 12000, 14900}) {
        for (const std::uint64_t later : {0, 1000}) {
            Scene s;
            FirstLoad g;
            g.groundAt = loads, g.takesAt = loads + later;
            s.in.x = g.x;
            s.run(0, 40000, [&](std::uint64_t t) {
                if (t >= 96 && !g.doneAt) {
                    s.place.run(7, FirstLoad::placeX, 0, 0, g.steps.loading());
                    g.frame(t);
                    if (g.doneAt) s.place.submitted(s.start + t, true);
                }
                s.in.x = g.x;
                if (!g.doneAt) return;
                s.in.admitted = t >= g.doneAt + 160;
                s.in.dress = !s.in.admitted ? Dress::unknown : t < g.doneAt + 2000 ? Dress::waiting : Dress::done;
                s.in.population = t >= g.doneAt + 1000, s.in.live = 0, s.in.pending = 4;
            });
            check(s.blacks == 1 && !s.changing && s.dark == 0.f && s.darkTo >= g.doneAt + 2000 && s.darkTo < 20000,
                  "one black: a place that loads for " + std::to_string(loads) + " ms: dark until the player is there and dressed (" + std::to_string(s.darkTo) + ")");
        }
    }
    const auto lateHeld = stuck([&](Scene &s) { return [&](std::uint64_t t) {  // loaded after 14 s, and the game never takes the setter
        if (t >= 96 && t < 40000) s.place.run(7, 3000, 0, 0, t < 14096);
        s.in.population = true, s.in.admitted = true;
    }; });
    check(lateHeld.blacks == 1 && lateHeld.darkTo <= 14096 + curtain::leastHoldMs + 64 && lateHeld.dark == 0.f, "one black: ...and nobody is stuck when they never get there");
    const auto slow = stuck([&](Scene &s) { return [&](std::uint64_t t) {  // six seconds of loading, and a street that never comes
        if (t >= 96 && t < 6096) s.place.run(7, 3000, 0, 0);
        if (at(t, 6096)) s.place.submitted(s.start + t), s.in.x = 3000;
        s.in.population = s.in.admitted = t > 6400, s.in.pending = 9;
    }; });
    check(slow.blacks == 1 && slow.darkTo > 6096 + curtain::leastHoldMs && slow.darkTo <= 96 + curtain::maxBlackMs + 64, "one black: a slow place shortens the wait for the street: 10 s in all (" + std::to_string(slow.darkTo) + ")");
    check(never.blacks == 1 && never.darkTo <= 96 + curtain::maxHoldMs + 64 && never.dark == 0.f, "one black: no admission, no clothes, no street: 6 s after the arrival");
    const auto bare = stuck([&](Scene &s) { return [&](std::uint64_t t) {
        if (at(t, 96)) s.place.run(7, 3000, 0, 0), s.place.submitted(s.start + t), s.in.x = 3000;
        s.in.admitted = t > 300;
    }; });
    check(bare.blacks == 1 && bare.curtain.why() == curtain::Why::noPopulation && bare.darkTo <= 96 + curtain::sparseAfterMs + 64,
          "one black: a server without population or looks: 3.5 s after the arrival");
    const auto lost = stuck([&](Scene &s) { return [&](std::uint64_t t) {
        if (at(t, 96)) s.place.run(7, 3000, 0, 0), s.place.submitted(s.start + t), s.in.x = 3000;
        s.in.available = t < 500;
    }; });
    check(lost.darkTo <= 500 + curtain::gapMs + 32, "one black: no player for longer than a new body takes: no dark screen");
    {   // Put right by a few metres in a session that runs: no curtain. The first place of a session, however near: one.
        Scene s;
        s.in.population = s.in.admitted = true, s.in.live = 20;
        s.run(0, 30000, [&](std::uint64_t t) {
            if (at(t, 96)) s.place.run(7, 1, 0, 0), s.place.submitted(s.start + t);
            if (t >= 15008 && t < 15200) s.place.run(7, 12, 0, 0);
            if (at(t, 15200)) s.place.submitted(s.start + t), s.in.x = 12;
        });
        check(s.blacks == 1 && s.darkTo < 3000, "one black: the first place of a session, however near; a later one 12 m away is not darkened");
    }
}

int main(int argc, char **argv) {
    const std::string which = argc > 1 ? argv[1] : "";
    if (which.empty() || which == "roles") roles();
    if (which.empty() || which == "nearest") nearest();
    if (which.empty() || which == "report") report();
    if (which.empty() || which == "gate") gate();
    if (which.empty() || which == "stats") stats();
    if (which.empty() || which == "police") police();
    if (which.empty() || which == "priority") priorityOrder();
    if (which.empty() || which == "handover") handover();
    if (which.empty() || which == "ambient") ambientStrict();
    if (which.empty() || which == "world-sync") worldSync();
    if (which.empty() || which == "post") postKeeping();
    if (which.empty() || which == "post") postHold();
    if (which.empty() || which == "post") postFloors();
    if (which.empty() || which == "post") postHeight(), frozenTurn();
    if (which.empty() || which == "death") deathScreen();
    if (which.empty() || which == "churn") churn();
    if (which.empty() || which == "curtain") curtainRules();
    if (which.empty() || which == "placed") placeReadback();
    if (which.empty() || which == "one-black") oneBlack();
    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "npc-roles ok\n";
    return 0;
}
