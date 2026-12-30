// Shared world (0.2.43): the server entity registry, interest and send scheduling (server/entity_registry.hpp).
#include "server/entity_registry.hpp"
#include "server/population.hpp"
#include "server/population_world.hpp"
#include "server/traffic.hpp"
#include "adapters/larp/traffic_roles.hpp"
#include <algorithm>
#include "protocol/codec.hpp"
#include "shared/host_profile.hpp"
#include <set>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <random>
#include <chrono>
#include <string>

using namespace sixm::world;

namespace {
int failures = 0;
void check(bool ok, const std::string &what) {
    if (!ok) {
        ++failures;
        std::cerr << "failed: " << what << "\n";
    }
}
Sample at(float x, float y, Vec3 v = {}) { return {{x, y, 0}, 0, v}; }
Candidate player(SessionId s, float x, float y, std::string instance = "world") { return {s, {x, y, 0}, std::move(instance), 40, true}; }

/// A new NPC goes to the nearest eligible player; none in range: dormant.
void spawn() {
    Registry r;
    std::vector<OwnerChange> ch;
    const auto e = r.create(Kind::npcPed, Policy::nearest, 1, 7, at(0, 0), "world", 0, 0, {player(1, 100, 0), player(2, 30, 0)}, &ch);
    check(r.find(e)->owner == 2 && ch.size() == 1 && ch[0].to == 2 && ch[0].reason == OwnerReason::spawn, "spawn: nearest player owns");
    check(r.find(e)->look == 7 && r.find(e)->generation == 1, "spawn: look and generation kept");
    const auto far = r.create(Kind::npcPed, Policy::nearest, 1, 0, at(0, 0), "world", 0, 0, {player(1, 400, 0)});
    check(r.find(far)->owner == 0 && r.find(far)->dormant, "spawn: nobody within ownerRadius -> dormant");
    const auto other = r.create(Kind::npcPed, Policy::nearest, 1, 0, at(0, 0), "world", 0, 0, {player(1, 5, 0, "home:1")});
    check(r.find(other)->owner == 0, "spawn: a player in another instance never owns");
    Candidate lag = player(3, 5, 0);
    lag.rttMs = 400;
    const auto lagged = r.create(Kind::npcPed, Policy::nearest, 1, 0, at(0, 0), "world", 0, 0, {lag});
    check(r.find(lagged)->owner == 0, "spawn: a player over maxRttMs never owns");
}

/// Samples: only the owner, only the current grant, only believable speeds.
void samples() {
    Registry r;
    const auto e = r.create(Kind::npcPed, Policy::nearest, 1, 0, at(0, 0), "world", 0, 0, {player(1, 10, 0)});
    const auto g = r.find(e)->grant;
    check(r.submit(2, e, g, at(1, 0), 100) == SampleResult::notOwner, "sample: another session refused");
    check(r.submit(1, e, g + 1, at(1, 0), 100) == SampleResult::staleGrant, "sample: wrong grant refused");
    check(r.submit(1, e, g, at(1, 0, {1.5f, 0, 0}), 500) == SampleResult::accepted, "sample: owner's walk accepted");
    check(r.find(e)->poseVersion == 1 && r.find(e)->sample.position.x == 1, "sample: moves the entity");
    check(r.submit(1, e, g, at(60, 0), 600) == SampleResult::tooFast, "sample: a ped 59 m in 0.1 s refused");
    check(r.submit(1, 999, g, at(1, 0), 600) == SampleResult::unknown, "sample: unknown entity");
}

/// Claims: first wins for claimHoldMs; never for player-bound or sticky entities.
void claims() {
    Registry r;
    const auto e = r.create(Kind::npcVehicle, Policy::nearest, 1, 0, at(0, 0), "world", 0, 0, {player(1, 10, 0), player(2, 20, 0)});
    const auto g0 = r.find(e)->grant;
    auto c = r.claim(2, e, 1000);
    check(c && c->from == 1 && c->to == 2 && c->reason == OwnerReason::claim && r.find(e)->grant == g0 + 1, "claim: takes the car at once, new grant");
    check(!r.claim(1, e, 1500), "claim: a second claim within claimHoldMs is refused");
    check(r.submit(1, e, g0, at(1, 0), 1500) == SampleResult::notOwner, "claim: the old owner's samples refused");
    check(r.claim(1, e, 3100).has_value(), "claim: after claimHoldMs another player may claim");
    const auto me = r.create(Kind::playerPed, Policy::playerBound, 1, 0, at(0, 0), "world", 5, 0);
    check(!r.claim(1, me, 4000) && r.find(me)->owner == 5, "claim: a player's own ped can't be claimed");
    const auto cop = r.create(Kind::policePed, Policy::sticky, 1, 0, at(0, 0), "world", 5, 0);
    check(!r.claim(1, cop, 4000), "claim: sticky police can't be claimed");
}

/// The owner leaves, goes silent or walks away: ownership moves; nobody left: dormant; dormant wakes.
void migration() {
    Registry r;
    {
        Registry batch;
        const auto id = batch.create(Kind::npcPed, Policy::nearest, 1, 0, at(0,0), "world", 1, 0);
        std::vector<OwnerChange> changes;
        batch.handOff(id, 1, {player(2, 1, 0)}, 1000, &changes);
        batch.handOff(id, 2, {player(3, 2, 0)}, 1000, &changes);
        check(changes.size() == 2 && !changes.front().grantsCurrentOwner(*batch.find(id)) &&
              changes.back().grantsCurrentOwner(*batch.find(id)), "migration: only the last owner gets a grant in a batch");
        batch.handOff(id, 3, {player(2, 1, 0)}, 7000, &changes);
        check(changes.size() == 3 && !changes.front().grantsCurrentOwner(*batch.find(id)) &&
              changes.back().grantsCurrentOwner(*batch.find(id)), "migration: returning to the same player invalidates old grants");
        batch.handOff(id, 2, {}, 7000, &changes);
        check(changes.size() == 4 && !changes.back().grantsCurrentOwner(*batch.find(id)), "migration: dormancy has no recipient");
    }
    {
        Registry shared;
        const auto id = shared.create(Kind::npcPed, Policy::nearest, 1, 0, at(0, 0), "world", 1, 0);
        const std::vector<Candidate> viewers{player(1, 130, 0), player(2, 10, 0)};
        shared.beginAdmissionSnapshot();
        shared.admit(id, 1);
        shared.admit(id, 2);
        for (int t = 1000; t <= 30000; t += 1000) {
            shared.submit(1, id, shared.find(id)->grant, at(0, 0), t);
            shared.update(viewers, t);
            check(shared.find(id)->owner == (t < 30000 ? 1 : 2), "migration: stable owner until sustained advantage");
        }
        shared.withdraw(id, 1);
        shared.handOff(id, 2, viewers, 31000, nullptr);
        check(!shared.find(id)->owner, "migration: a full viewer cannot get the rejected entity");
        shared.admit(id, 1);
        shared.update(viewers, 31500);
        check(shared.find(id)->owner == 1, "migration: dormant entity wakes on admission");
    }
    const auto e = r.create(Kind::npcPed, Policy::nearest, 1, 0, at(0, 0, {1.2f, 0, 0}), "world", 0, 0, {player(1, 10, 0), player(2, 40, 0)});
    {
        Registry full;
        const auto id = full.create(Kind::npcPed, Policy::nearest, 1, 0, at(0,0), "world", 1, 0);
        const std::vector<Candidate> around{player(1,1,0),player(2,2,0),player(3,3,0)};
        full.beginAdmissionSnapshot();
        for (int i=1; i<=3; ++i) full.admit(id, i);
        for (int i=1; i<=3; ++i) {
            check(full.find(id)->owner == SessionId(i), "room: each full viewer gets one turn");
            full.handOff(id, i, around, 1000*i, nullptr, 30000);
        }
        full.update(around, 30999);
        check(!full.find(id)->owner, "room: rotating rejection must not clear earlier cooldowns");
        full.update(around, 31000);
        check(full.find(id)->owner == 1, "room: first eligible viewer wakes on expiry");
    }
    {
        Registry stalled;
        const auto id = stalled.create(Kind::npcPed, Policy::nearest, 1, 0, at(0,0), "world", 1, 0);
        const std::vector<Candidate> pair{player(1,1,0), player(2,2,0)};
        stalled.beginAdmissionSnapshot();
        stalled.admit(id,1);
        stalled.admit(id,2);
        stalled.update(pair,10500);
        check(stalled.find(id)->owner == 2, "creation: let a fresh viewer take over");
        stalled.update(pair,21000);
        stalled.update(pair,30499);
        check(!stalled.find(id)->owner, "creation: both unresponsive viewers stay deferred");
        stalled.update(pair,30500);
        check(stalled.find(id)->owner == 1, "creation: retry first viewer after cooldown");
    }
    // Owner 1 disconnects.
    auto ch = r.update({player(2, 40, 0)}, 100);
    check(ch.size() == 1 && ch[0].from == 1 && ch[0].to == 2 && ch[0].reason == OwnerReason::left, "migration: owner left -> nearest other");
    // 0.2.43 world-sync fix: owner 2 has not sampled it yet (its game creates it): the creation lease (10 s) holds.
    ch = r.update({player(2, 40, 0), player(3, 20, 0)}, 3000);
    check(ch.empty(), "migration: an owner still creating it keeps it (leaseCreateMs)");
    // Owner 2 samples it once, then goes silent on a moving entity for > 2500 ms; player 3 is near.
    check(r.submit(2, e, r.find(e)->grant, at(0, 0, {1.2f, 0, 0}), 3000) == SampleResult::accepted, "migration: owner 2 samples");
    ch = r.update({player(2, 40, 0), player(3, 20, 0)}, 5400);
    check(ch.empty(), "migration: within the lease nothing happens (a 6 fps game's hitch)");
    ch = r.update({player(2, 40, 0), player(3, 20, 0)}, 5600);
    check(ch.size() == 1 && ch[0].to == 3 && ch[0].reason == OwnerReason::lease, "migration: silent owner (lease) -> another player");
    // The silent owner is not given it back within stallMs, even when it is the only one left.
    {
        Registry q;
        const auto x = q.create(Kind::npcPed, Policy::nearest, 1, 0, at(0, 0, {1.2f, 0, 0}), "world", 0, 0, {player(1, 10, 0)});
        q.submit(1, x, q.find(x)->grant, at(0, 0, {1.2f, 0, 0}), 100);
        auto c2 = q.update({player(1, 10, 0)}, 2700);
        check(c2.size() == 1 && c2[0].to == 0, "migration: the only owner silent -> dormant");
        c2 = q.update({player(1, 10, 0)}, 3200);
        check(c2.empty() && !q.find(x)->owner, "migration: not back to the silent owner within stallMs");
        c2 = q.update({player(1, 10, 0)}, 7800);
        check(c2.size() == 1 && c2[0].to == 1, "migration: back to it after stallMs");
    }
    // Owner 3 walks 300 m away; player 2 is still near.
    const auto g = r.find(e)->grant;
    r.submit(3, e, g, at(0.5f, 0, {1.2f, 0, 0}), 5650);
    ch = r.update({player(2, 40, 0), player(3, 300, 0)}, 5700);
    check(ch.empty(), "migration: no distance move within migrateGapMs of the last change");
    r.submit(3, e, g, at(1, 0, {1.2f, 0, 0}), 8500);
    ch = r.update({player(2, 40, 0), player(3, 300, 0)}, 9000);
    check(ch.size() == 1 && ch[0].to == 2 && ch[0].reason == OwnerReason::distance, "migration: owner > migrateFar -> nearer player");
    // Hysteresis: owner at 125 m, best candidate at 100 m (not 1.5x better): stays.
    r.submit(2, e, r.find(e)->grant, at(1, 0, {1.2f, 0, 0}), 12000);
    ch = r.update({player(2, 126, 0), player(4, 101, 0)}, 12300);
    check(ch.empty(), "migration: 125 m vs 100 m stays (hysteresis)");
    // Everyone leaves: dormant, velocity cleared.
    ch = r.update({}, 12400);
    check(ch.size() == 1 && ch[0].to == 0 && r.find(e)->dormant && speedOf(r.find(e)->sample.velocity) == 0, "migration: nobody -> dormant at rest");
    // A player comes near: it wakes with them.
    ch = r.update({player(9, 30, 0)}, 13000);
    check(ch.size() == 1 && ch[0].to == 9 && !r.find(e)->dormant, "migration: dormant wakes with a nearby player");
}

/// A car under Policy::driver never moves by distance; its driver leaving makes it dormant.
void driver() {
    Registry r;
    const auto car = r.create(Kind::streetVehicle, Policy::driver, 1, 0, at(0, 0), "world", 4, 0);
    auto ch = r.update({player(4, 500, 0), player(5, 5, 0)}, 100);
    check(ch.empty() && r.find(car)->owner == 4, "driver: no distance migration");
    ch = r.update({player(5, 5, 0)}, 200);
    check(ch.size() == 1 && ch[0].to == 0 && r.find(car)->dormant, "driver: driver left -> dormant");
    r.assign(car, 5, 300);
    check(r.find(car)->owner == 5, "driver: next driver assigned");
}

/// maxOwned spreads entities across players.
void caps() {
    RegistryConfig cfg;
    cfg.maxOwned = 2;
    Registry r(cfg);
    for (int i = 0; i < 3; ++i) r.create(Kind::npcPed, Policy::nearest, 1, 0, at(0, 0), "world", 0, 0, {player(1, 5, 0), player(2, 50, 0)});
    check(r.ownedBy(1) == 2 && r.ownedBy(2) == 1, "caps: a full owner is skipped for the next nearest");
}

/// Interest: radii, hysteresis, instance, top-K nearest first, generation change re-enters.
void interest() {
    // An owner's newly allocated entity has no safe pose for a spectator yet.
    // It must not evict a ready vehicle or pedestrian before the first sample.
    for (auto kind : {Kind::npcVehicle, Kind::parkedVehicle, Kind::npcPed, Kind::policeVehicle}) {
        Registry street;
        InterestConfig config;
        config.perKind[std::size_t(kind)] = {150, 170, 1, 80};
        Interest view(config);
        ViewerScope witness, driver;
        const auto prior = street.create(kind, Policy::none, 1, 0, at(90,0), "world", 0, 0);
        view.update(street, {}, "world", witness);
        const auto incoming = street.create(kind, Policy::nearest, 1, 0, at(25,0), "world", 17, 0);
        auto observe = [&](ViewerScope &scope, SessionId session) {
            return view.update(street, {}, "world", scope, 0, ~0u,
                               [session](const Entity &e) { return e.poseReadyFor(session); });
        };
        check(observe(driver, 17).entered == std::vector<EntityId>{incoming},
              "interest: owner can produce the first sample");
        street.assign(prior, 19, 1);
        check(!street.find(prior)->poseReadyFor(18), "interest: reassigned dormant car awaits a first sample");
        auto distant = witness;
        const auto outOfRange = view.update(street, {300,0,0}, "world", distant, 0, ~0u,
                                            [](const Entity &e) { return e.poseReadyFor(18); });
        check(outOfRange.left == std::vector<EntityId>{prior} && distant.visible.empty(),
              "interest: pending handover does not retain out-of-range replicas");
        for (int tick = 0; tick < 10; ++tick) {
            const auto waiting = observe(witness, 18);
            check(waiting.entered.empty() && waiting.left.empty() && witness.visible.count(prior),
                  "interest: a pending owner sample cannot displace ready traffic");
        }
        check(street.submit(17, incoming, street.find(incoming)->grant, at(24,0), 550) == SampleResult::accepted,
              "interest: incoming pose accepted");
        const auto swap = observe(witness, 18);
        check(swap.left == std::vector<EntityId>{prior} && swap.entered == std::vector<EntityId>{incoming},
              "interest: ready replacement enters on the same tick the prior one leaves");
        const auto stable = observe(witness, 18);
        check(stable.left.empty() && stable.entered.empty(), "interest: no repeated replacement");
    }
    {
        Registry street;
        InterestConfig config;
        config.perKind[std::size_t(Kind::npcVehicle)] = {150, 170, 1, 80};
        Interest view(config);
        ViewerScope scope;
        const auto car = street.create(Kind::npcVehicle, Policy::none, 1, 0, at(51,0), "world", 0, 0);
        view.update(street, {}, "world", scope);
        const auto closer = street.create(Kind::npcVehicle, Policy::none, 1, 0, at(15,0), "world", 0, 0);
        check(view.update(street, {}, "world", scope).left.empty() && scope.visible.count(car),
              "interest: preserve a nearby shown vehicle at a full per-class limit");
        view.update(street, {-30,0,0}, "world", scope);
        check(scope.visible.size() == 1 && scope.visible.count(closer), "interest: release protection expires beyond 80 m");
    }
    Registry r;
    InterestConfig ic;
    ic.perKind[std::size_t(Kind::npcPed)] = {120, 140, 3};
    Interest in(ic);
    std::vector<EntityId> peds;
    for (int i = 0; i < 5; ++i) peds.push_back(r.create(Kind::npcPed, Policy::none, 1, 0, at(10.f * float(i + 1), 0), "world", 0, 0));
    const auto far = r.create(Kind::npcPed, Policy::none, 1, 0, at(130, 0), "world", 0, 0);
    const auto other = r.create(Kind::npcPed, Policy::none, 1, 0, at(5, 0), "home:1", 0, 0);
    ViewerScope vs;
    auto d = in.update(r, {0, 0, 0}, "world", vs);
    check(d.entered.size() == 3 && vs.visible.count(peds[0]) && vs.visible.count(peds[2]) && !vs.visible.count(peds[3]),
          "interest: top-K nearest first");
    check(!vs.visible.count(far) && !vs.visible.count(other), "interest: beyond enter radius and other instances excluded");
    d = in.update(r, {0, 0, 0}, "world", vs);
    check(d.entered.empty() && d.left.empty(), "interest: steady scope sends nothing");
    // Viewer moves so ped 0 is at 135 m: inside leave (140) but over enter (120): stays only if within top-K.
    Interest in2;
    Registry r2;
    const auto p = r2.create(Kind::npcPed, Policy::none, 1, 0, at(0, 0), "world", 0, 0);
    ViewerScope v2;
    in2.update(r2, {100, 0, 0}, "world", v2);
    check(v2.visible.count(p) == 1, "interest: in at 100 m");
    in2.update(r2, {135, 0, 0}, "world", v2);
    check(v2.visible.count(p) == 1, "interest: still in at 135 m (leave radius 140)");
    d = in2.update(r2, {145, 0, 0}, "world", v2);
    check(!v2.visible.count(p) && d.left.size() == 1, "interest: out at 145 m");
    d = in2.update(r2, {130, 0, 0}, "world", v2);
    check(!v2.visible.count(p), "interest: not back at 130 m (enter radius 120)");
    Registry grid;
    const auto mover = grid.create(Kind::npcPed, Policy::nearest, 1, 0, at(-1024, 0), "world", 1, 0);
    ViewerScope scope;
    check(grid.submit(1, mover, grid.find(mover)->grant, at(0, 0), 100000) == SampleResult::accepted &&
          in2.update(grid, {}, "world", scope).entered.size() == 1, "interest: reindex accepted cross-cell moves");
    grid.assign(mover, 0, 100001);
    check(!grid.ownedSet(1) && !grid.ownedOfClass(1, false), "last handoff retires the old owner index");
    grid.assign(mover, 2, 100002);
    grid.destroy(mover);
    check(!grid.ownedSet(2) && !grid.ownedOfClass(2, false), "destroy retires the last owner index");
    Registry tied;
    for (int i = 0; i < 32; ++i)
        tied.create(Kind::npcPed, Policy::none, 1, 0, at(i % 2 ? 10.f : -10.f, 0), "world", 0, 0);
    ViewerScope chosen;
    in.update(tied, {}, "world", chosen);
    check(chosen.visible.size() == 3 && chosen.visible.count(1) && chosen.visible.count(2) && chosen.visible.count(3),
          "interest: equal distances at the cap favor lowest ids");
    check(in.update(tied, {}, "world", chosen).entered.empty(), "interest: tied residents do not churn");
    check(in2.update(grid, {}, "world", scope).left.size() == 1, "interest: destroy clears spatial membership");
    // self excluded
    ViewerScope v3;
    in2.update(r2, {0, 0, 0}, "world", v3, p);
    check(v3.visible.empty(), "interest: the viewer's own entity is never sent to it");
}

/// Scheduler: within budget, changed only, nothing starves.
void scheduler() {
    {
        Registry street;
        SchedulerConfig config;
        config.budgetBytes = 28; // One car pose.
        Scheduler scheduler(config);
        ViewerScope scope;
        auto add = [&](float x, SessionId driver) {
            const auto id = street.create(Kind::npcVehicle, Policy::nearest, 1, 0, at(x,0), "world", driver, 0);
            scope.visible[id] = street.find(id)->generation;
            street.submit(driver, id, street.find(id)->grant, at(x,0), 100);
            return id;
        };
        const auto own = add(5,1), remote = add(50,2);
        check(scheduler.pick(1,street,{},scope) == std::vector<EntityId>{remote},
              "scheduler: local traffic must not consume the observer's last pose slot");
        check(scheduler.pick(2,street,{},scope) == std::vector<EntityId>{own},
              "scheduler: ownership exclusion is per viewer");
        street.assign(own,2,150);
        check(scheduler.pick(1,street,{},scope) == std::vector<EntityId>{own},
              "scheduler: previous owner can receive the last pose on handover");
    }
    Registry r;
    SchedulerConfig sc;
    sc.budgetBytes = 3 * 20;  // three NPC peds per tick
    Scheduler s(sc);
    ViewerScope vs;
    std::vector<EntityId> ids;
    for (int i = 0; i < 6; ++i) {
        const auto e = r.create(Kind::npcPed, Policy::nearest, 1, 0, at(10.f + 20.f * float(i), 0), "world", 0, 0, {player(1, 0, 0)});
        ids.push_back(e);
        vs.visible[e] = 1;
    }
    std::map<EntityId, int> sent;
    for (int tick = 0; tick < 20; ++tick) {
        for (const auto e : ids) r.submit(1, e, r.find(e)->grant, r.find(e)->sample, 100 * (tick + 1));
        const auto pick = s.pick(7, r, {0, 0, 0}, vs);
        check(pick.size() <= 3, "scheduler: budget respected");
        for (const auto e : pick) ++sent[e];
    }
    check(sent[ids[0]] > sent[ids[5]], "scheduler: nearer entities sent more often");
    check(sent[ids[5]] > 0, "scheduler: the farthest still gets sent (no starvation)");
    const auto again = s.pick(7, r, {0, 0, 0}, vs);
    const auto again2 = s.pick(7, r, {0, 0, 0}, vs);
    check(again2.size() <= again.size(), "scheduler: an unchanged pose gains nothing");
}

/// Population director: footprints, spawn distances, area cap, catalogue models and outfits, owner, despawn, seed.
PopulationConfig popConfig() {
    PopulationConfig c;
    c.enabled = true;
    c.pedsPerArea = 4;
    c.models = {{0x2D0764B63AE0CB7EULL, 30}, {0x2A183FEB65E84A8CULL, 12}};
    return c;
}
void walkFeet(PopulationDirector &d, std::int64_t now) {
    for (int x = -120; x <= 120; x += 6)
        for (int y = -12; y <= 12; y += 6) d.footprint("world", {float(x), float(y), 0}, now);
}
void population() {
    {
        Registry street;
        auto c = popConfig();
        c.persistent = true;
        c.spawnMax = 80;
        c.fillMin = 100;
        c.fillRadius = 300;
        c.fillArea = 30;
        c.fillPerStep = 6;
        c.maxKept = 2;
        c.spots = {{0,-120,0}, {0,-121,0}, {0,-180,0}, {0,-230,0}};
        PopulationDirector background(c, 9);
        background.step(street, {player(1,0,0)}, 1000);
        check(street.all().size() == 2, "population: fill respects capacity inside a batch");
        for (const auto &[a, first] : street.all())
            for (const auto &[b, second] : street.all())
                if (a < b) check(distance(first.sample.position, second.sample.position) >= 2*c.clearance,
                                 "population: fill reserves each new spot before the next pick");
    }
    Registry r;
    PopulationDirector d(popConfig(), 42);
    walkFeet(d, 0);
    check(d.footprints("world") > 100, "population: footprints kept, spaced");
    const std::vector<Candidate> one = {player(1, 0, 0)};
    for (int i = 0; i < 10; ++i) d.step(r, one, 500 * i);
    std::size_t peds = 0;
    for (const auto &[id, e] : r.all()) {
        if (e.kind != Kind::npcPed) continue;
        ++peds;
        const float dist = distance(e.sample.position, {0, 0, 0});
        check(dist >= 25.f && dist <= 90.f, "population: spawned 25-90 m from the player");
        check((e.model == 0x2D0764B63AE0CB7EULL && e.look < 30) || (e.model == 0x2A183FEB65E84A8CULL && e.look < 12),
              "population: model from the catalogue, outfit valid for it");
        check(e.owner == 1, "population: the nearby player owns it");
    }
    check(peds == 4, "population: capped at pedsPerArea");
    // Both live spawns and the persistent world use degrees. A radian value
    // here makes every new walker face within four degrees of north.
    unsigned directions = 0;
    for (unsigned seed = 1; seed <= 24; ++seed) {
        Registry street;
        PopulationDirector live(popConfig(), seed);
        walkFeet(live, 0);
        for (int step = 0; step < 5; ++step) live.step(street, one, step * 500);
        for (const auto &[id, e] : street.all()) {
            const float h = e.sample.heading;
            check(std::isfinite(h) && std::abs(h) <= 180.f, "population: bounded heading in degrees");
            if (std::abs(h) > 10.f && std::abs(h) < 170.f)
                directions |= 1u << ((h > 0.f ? 2u : 0u) + (std::abs(h) > 90.f ? 1u : 0u));
        }
    }
    check(directions == 15u, "population: new walkers cover all four quadrants");
    // A second player 10 m away: nothing spawns within 25 m of either.
    const std::vector<Candidate> two = {player(1, 0, 0), player(2, 10, 0)};
    Registry r2;
    PopulationDirector d2(popConfig(), 42);
    walkFeet(d2, 0);
    for (int i = 0; i < 10; ++i) d2.step(r2, two, 500 * i);
    for (const auto &[id, e] : r2.all())
        check(distance(e.sample.position, {0, 0, 0}) >= 25.f && distance(e.sample.position, {10, 0, 0}) >= 25.f,
              "population: never within spawnMin of any player");
    // Same seed, same players: the same world.
    Registry r3;
    PopulationDirector d3(popConfig(), 42);
    walkFeet(d3, 0);
    for (int i = 0; i < 10; ++i) d3.step(r3, one, 500 * i);
    bool same = r3.all().size() == r.all().size();
    for (const auto &[id, e] : r3.all()) {
        const Entity *o = r.find(id);
        same = same && o && o->model == e.model && o->look == e.look && o->sample.position.x == e.sample.position.x &&
               o->sample.heading == e.sample.heading;
    }
    check(same, "population: deterministic with a fixed seed");
    // Player leaves: after despawnAfterMs with nobody near, they're removed.
    PopulationStep s = d.step(r, {}, 6000);
    s = d.step(r, {}, 15000);
    check(s.destroyed.empty(), "population: not before despawnAfterMs");
    s = d.step(r, {}, 16500);
    check(s.destroyed.size() == 4 && r.all().empty(), "population: removed after 10 s with nobody near");
    // Disabled or no models: nothing.
    PopulationConfig off = popConfig();
    off.enabled = false;
    Registry r4;
    PopulationDirector d4(off, 1);
    walkFeet(d4, 0);
    check(d4.step(r4, one, 0).spawned.empty(), "population: disabled spawns nothing");
}
/// Golden bytes of the shared-pedestrian records (protocol/codec.cpp): enter with tags 13 and 14, own, ownedSamples.
std::string hex(const sixm::Bytes &b) {
    static const char *d = "0123456789abcdef";
    std::string out;
    for (auto c : b) out += d[c >> 4], out += d[c & 15];
    return out;
}
void codec() {
    using namespace sixm;
    Message e{sixm::Kind::enter};
    e.session = 1, e.entity = 2, e.generation = 3, e.tick = 4;
    e.position.x = 1.f, e.position.y = 2.f;
    e.hasIdentity = true;
    e.identity = {5, 0x2D0764B63AE0CB7Eull, 7, 1};
    e.hasOwnership = true;
    e.ownership = {9, 1, 1};
    const auto eb = encode(e);
    check(hex(eb) == "04" "0100000000000000" "0200000000000000" "0300000000000000" "0400000000000000"
                     "0000803f" "00000040" "00000000" "0000000000000000"
                     "0d1100" "05" "7ecbe03ab664072d" "07000000" "01000000"
                     "0e0a00" "0900000000000000" "01" "01",
          "codec: enter + tag 13 + tag 14 golden bytes (" + hex(eb) + ")");
    const auto ed = decode(eb);
    check(ed.hasIdentity && ed.identity.kind == 5 && ed.identity.model == 0x2D0764B63AE0CB7Eull && ed.identity.look == 7 &&
              ed.identity.generation == 1 && ed.hasOwnership && ed.ownership.grant == 9 && ed.ownership.role == 1 &&
              ed.ownership.intent == 1 && ed.entity == 2 && ed.position.y == 2.f,
          "codec: enter round trip");
    Message o{sixm::Kind::own};
    o.session = 1, o.entity = 2, o.generation = 3;
    o.hasOwnership = true;
    o.ownership = {4, 0, 0};
    check(hex(encode(o)) == "28" "0100000000000000" "0200000000000000" "0300000000000000" "0e0a00" "0400000000000000" "00" "00",
          "codec: own golden bytes");
    Message bad{sixm::Kind::own};
    bad.session = 1;
    bool threw = false;
    try { (void)encode(bad); } catch (const ProtocolError &) { threw = true; }
    check(threw, "codec: own without tag 14 refused");
    Message s{sixm::Kind::ownedSamples};
    s.session = 1;
    s.owned.push_back({2, 3, 1.f, 2.f, 0.f, 0.f, 0.f, 0.f, 0.f});
    const auto sb = encode(s);
    check(hex(sb) == "29" "0100000000000000" "01" "0200000000000000" "0300000000000000" "0000803f" "00000040"
                     "00000000" "00000000" "00000000" "00000000" "00000000",
          "codec: ownedSamples golden bytes");
    const auto sd = decode(sb);
    check(sd.owned.size() == 1 && sd.owned[0].entity == 2 && sd.owned[0].grant == 3 && sd.owned[0].y == 2.f, "codec: samples round trip");
    sixm::Bytes zero = sb;
    zero[9] = 0;  // count 0
    threw = false;
    try { (void)decode(zero); } catch (const ProtocolError &) { threw = true; }
    check(threw, "codec: empty ownedSamples refused");
    // An older peer's view: tag 13 on a pose is an unknown tag (skipped), as every pre-0.2.43 decoder skips 13 and 14.
    Message p{sixm::Kind::pose};
    p.session = 1, p.entity = 2, p.generation = 3, p.tick = 4;
    auto pb = encode(p);
    pb.insert(pb.end(), {13, 2, 0, 0xAA, 0xBB});
    const auto pd = decode(pb);
    check(!pd.hasIdentity && pd.entity == 2, "codec: unknown-tag rule keeps other records readable");
    // A player's enter is unchanged (no tag 13/14 bytes).
    Message plain{sixm::Kind::enter};
    plain.session = 1, plain.entity = 2, plain.generation = 3, plain.tick = 4;
    check(encode(plain).size() == 1 + 4 * 8 + 3 * 4 + 8, "codec: player enter unchanged");
}

/// server/population_world.hpp end to end without sockets: 3 capable players and 1 legacy one; owners answer their spawn
/// orders with samples; the others see the same model and outfit; an owner leaving hands its people on, same ids.
void wire() {
    using namespace sixm;
    PopulationSettings ps;
    ps.enabled = true;
    ps.seed = 42;
    ps.director.models = {{0x2D0764B63AE0CB7Eull, 5}, {0x2A183FEB65E84A8Cull, 3}};
    for (int i = 0; i < 16; ++i) {
        const float a = float(i) * 0.3927f;
        ps.director.spots.push_back({50.f * std::cos(a), 50.f * std::sin(a), 0.f});
    }
    Id next = 1000;
    PopulationWorld w(ps, [&] { return ++next; });
    auto pl = [](Id s, float x, bool capable) {
        PopulationWorld::Player p;
        p.session = s, p.at = {x, 0, 0}, p.instance = "world", p.capable = capable, p.active = true;
        return p;
    };
    std::vector<PopulationWorld::Player> players = {pl(1, 0, true), pl(2, 10, true), pl(3, 20, true), pl(4, 5, false)};
    struct Seen { Id grant{}; std::uint64_t model{}; std::uint32_t look{}; bool owner{}; world::Vec3 at{}; };
    std::map<Id, std::map<Id, Seen>> seen;  // session -> entity -> what it knows
    std::size_t legacyRecords = 0, owns = 0;
    std::int64_t now = 0;
    auto run = [&](int ticks) {
        for (int t = 0; t < ticks; ++t, now += 50) {
            for (auto &out : w.tick(players, now, now % 500 == 0)) {
                const auto &m = out.record;
                if (out.session == 4) ++legacyRecords;
                auto &book = seen[out.session];
                if (m.kind == sixm::Kind::enter) {
                    check(m.hasIdentity && m.identity.kind == 5, "wire: enter carries identity");
                    book[m.entity] = {m.hasOwnership ? m.ownership.grant : 0, m.identity.model, m.identity.look,
                                      m.hasOwnership && m.ownership.role == 1, {m.position.x, m.position.y, 0}};
                } else if (m.kind == sixm::Kind::own) {
                    ++owns;
                    auto &b = book[m.entity];
                    b.owner = m.ownership.role == 1;
                    if (b.owner) b.grant = m.ownership.grant;
                } else if (m.kind == sixm::Kind::pose) {
                    book[m.entity].at = {m.position.x, m.position.y, 0};
                } else if (m.kind == sixm::Kind::leaveScope || m.kind == sixm::Kind::destroy) {
                    book.erase(m.entity);
                }
            }
            if (t % 4 == 0)  // owners report at 5 Hz: walk 1 m/s along x
                for (auto &[session, book] : seen) {
                    Message s{sixm::Kind::ownedSamples};
                    s.session = session;
                    for (auto &[entity, b] : book)
                        if (b.owner) {
                            b.at.x += .2f;
                            s.owned.push_back({entity, b.grant, b.at.x, b.at.y, 0, 0, 1, 0, 0});
                        }
                    if (!s.owned.empty()) w.samples(session, s, now);
                }
        }
    };
    run(200);  // 10 s
    check(legacyRecords == 0, "wire: the legacy client gets nothing");
    std::size_t owned = 0;
    for (auto &[session, book] : seen)
        for (auto &[entity, b] : book) owned += b.owner;
    check(owned >= 6 && owned <= 12, "wire: owners run the pedestrians (" + std::to_string(owned) + ")");
    check(w.samplesAccepted > 0 && w.refused == 0, "wire: samples accepted with their grants");
    // Every capable player sees every pedestrian with the same model and outfit (all within 120 m).
    std::set<Id> ids;
    for (const auto &[eid, e] : w.registry().all()) ids.insert(w.wireId(eid));
    bool same = !ids.empty();
    for (Id s : {1, 2, 3})
        for (Id id : ids) {
            const auto *e = [&]() -> const world::Entity * {
                for (const auto &[eid, en] : w.registry().all()) if (w.wireId(eid) == id) return &en;
                return nullptr;
            }();
            auto it = seen[s].find(id);
            same = same && e && it != seen[s].end() && it->second.model == e->model && it->second.look == e->look;
        }
    check(same, "wire: identical model/outfit on every capable screen");
    // npcs.near: the grid's answer is the one a look at every person would give.
    for (const float reach : {15.f, 60.f, 500.f}) {
        std::vector<float> all;
        for (const auto &[eid, e] : w.registry().all())
            if (const float d = world::distance(players[0].at, e.sample.position); e.kind == world::Kind::npcPed && d <= reach) all.push_back(d);
        std::sort(all.begin(), all.end());
        const auto near = w.npcNear(1, reach);
        bool alike = near.size() == std::min<std::size_t>(8, all.size()) && (reach < 60.f || !near.empty());
        for (std::size_t i = 0; alike && i < near.size(); ++i) alike = std::abs(near[i].distance - all[i]) < .01f;
        check(alike, "near: the nearest of all people in reach, nearest first (" + std::to_string(near.size()) + "/" + std::to_string(all.size()) + ")");
    }
    // Poses reach viewers: a viewer's copy follows the owner's walk.
    bool moved = false;
    for (Id id : ids)
        for (Id s : {1, 2, 3})
            if (auto it = seen[s].find(id); it != seen[s].end() && !it->second.owner && it->second.at.x != 0) moved = true;
    check(moved, "wire: viewers get the owner's poses");
    // Owner 1 disconnects: its people go to 2 or 3 with the same entity ids.
    std::set<Id> wasOne;
    for (auto &[entity, b] : seen[1]) if (b.owner) wasOne.insert(entity);
    players.erase(players.begin());
    seen.erase(1);
    run(40);  // 2 s
    std::size_t moved1 = 0;
    for (Id id : wasOne)
        for (Id s : {2, 3})
            if (auto it = seen[s].find(id); it != seen[s].end() && it->second.owner) ++moved1;
    check(!wasOne.empty() && moved1 == wasOne.size(), "wire: owner disconnect re-owns the same ids (" + std::to_string(moved1) + "/" +
                                                           std::to_string(wasOne.size()) + ")");
    check(owns > 0, "wire: own records sent");
    check(legacyRecords == 0, "wire: the legacy client still gets nothing");
    // Stale grant refused.
    Message stale{sixm::Kind::ownedSamples};
    stale.session = 2;
    stale.owned.push_back({*ids.begin(), 1, 0, 0, 0, 0, 0, 0, 0});
    const auto before = w.refused;
    w.samples(2, stale, now);
    check(w.refused == before + 1, "wire: a stale or foreign grant is refused");
}

/// Parked policy: dormant until claimed; the claimer owns it; claims by vehicle-less clients refused; the owner leaving
/// or going silent leaves it dormant where it was (never handed to the nearest).
void parkedPolicy() {
    Registry r;
    std::vector<OwnerChange> ch;
    const auto id = r.create(Kind::parkedVehicle, Policy::parked, 7, 0, at(10, 0), "world", 0, 0, {player(1, 0, 0)}, &ch);
    check(r.find(id)->dormant && !r.find(id)->owner, "parked: created dormant even with a player near");
    auto c = player(1, 0, 0), legacy = player(2, 5, 0);
    legacy.vehicles = false;
    r.update({c, legacy}, 500);
    check(!r.find(id)->owner, "parked: not woken by distance");
    check(!r.claim(2, id, 600), "parked: a client without cars cannot claim");
    const auto got = r.claim(1, id, 700);
    check(got && got->to == 1 && r.find(id)->owner == 1, "parked: the claimer owns it");
    check(r.submit(1, id, r.find(id)->grant, {{14, 0, 0}, 90, {4, 0, 0}, 2, -1}, 900) == SampleResult::accepted, "parked: owner samples");
    check(r.find(id)->sample.pitch == 2 && r.find(id)->sample.roll == -1, "parked: attitude kept");
    // Silent (moving lease 2500 ms): dormant where it was, not handed to the nearest player.
    const auto changes = r.update({c, player(3, 15, 0)}, 3500);
    check(!r.find(id)->owner && r.find(id)->dormant && r.find(id)->sample.position.x == 14, "parked: silent owner -> dormant in place");
    check(!changes.empty() && changes.front().to == 0, "parked: one dormant change");
    // NPC cars only go to vehicle-capable players.
    const auto car = r.create(Kind::npcVehicle, Policy::nearest, 9, 0, at(3, 0), "world", 0, 3000, {legacy, player(4, 40, 0)}, &ch);
    check(r.find(car)->owner == 4, "parked: an NPC car skips a client without cars");
    auto pedOnly = player(5, 1, 0);
    pedOnly.peds = false;
    const auto ped = r.create(Kind::npcPed, Policy::nearest, 9, 0, at(0, 0), "world", 0, 3000, {pedOnly, player(6, 30, 0)}, &ch);
    check(r.find(ped)->owner == 6, "parked: a pedestrian skips a client without pedestrians");
}

void crossing() {
    Registry r;
    WorldMotion motion;
    motion.setKeepOut(0,0);
    motion.pavement.add("world", {0,0,0}, 0);
    std::vector<EntityId> ids;
    for (int i = 0; i < 8; ++i) {
        const float a = i * .78539816f;
        ids.push_back(r.create(Kind::npcPed, Policy::nearest, 1, 0,
                               at(9*std::cos(a), 9*std::sin(a)), "world", 0, 0));
    }
    const auto step = [&](int tick) {
        motion.step(r, {player(1,100,0)}, .25f, tick*250,
                    [](const Entity &){return true;}, [](const Entity &){return 0.f;});
    };
    float closest = 99;
    for (int tick = 1; tick <= 80; ++tick) {
        step(tick);
        for (auto a : ids) for (auto b : ids) if (a < b)
            closest = std::min(closest, distance(r.find(a)->sample.position,r.find(b)->sample.position));
    }
    check(closest >= 1.1f, "crossing: eight paths to one spot cannot pile up");
    for (auto id : ids) {
        const auto &s = r.find(id)->sample;
        check(distance(s.position, {}) < 5 && !s.velocity.x && !s.velocity.y,
              "crossing: walkers advance but never extrapolate through a stop");
    }
    motion.pavement.add("world", {10,0,0}, 0);
    for (int tick = 81; tick <= 100; ++tick) step(tick);
    check(std::any_of(ids.begin(), ids.end(), [&](EntityId id){return r.find(id)->sample.position.x > 5;}),
          "crossing: walkers can leave once another route opens");
    Registry street;
    WorldMotion walking;
    const auto walker = street.create(Kind::npcPed, Policy::nearest, 1, 0, at(79.26f, 0), "world", 0, 0);
    walking.pavement.add("world", {90, 0, 0});
    walking.step(street, {player(1,0,0)}, 1.f, 1000,
                 [](const Entity &){return true;}, [](const Entity &){return 0.f;});
    check(street.find(walker)->sample.position.x > 80 && walking.walkedFromNear(walker, {}, 80, 1000),
          "crossing: an outward step at the view boundary keeps the previous near position for its delivery tick");
    check(!walking.walkedFromNear(walker, {-1,0,0}, 80, 1000) && !walking.walkedFromNear(walker, {}, 80, 1050),
          "crossing: a different viewer and the next tick use their own distances");
    street.claim(1, walker, 1100);
    street.handOff(walker, 1, {}, 1200, nullptr);
    street.hold(walker, at(250, 0), 1300);
    walking.step(street, {player(1,0,0)}, 1.f, 2000,
                 [](const Entity &){return true;}, [](const Entity &){return 0.f;});
    check(street.find(walker)->sample.position.x == 250,
          "crossing: a returning walker never follows a previous grant's waypoint across blocks");
}

/// Registry::nearby gives everyone within the radius (as a look at every entity does) and reads only the cells it reaches.
void nearby() {
    Registry r;
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> place(-400.f, 400.f), shift(-90.f, 90.f);
    std::vector<EntityId> ids;
    for (int i = 0; i < 3000; ++i)
        ids.push_back(r.create(Kind::npcPed, Policy::nearest, 1, 0, at(place(rng), place(rng)), i % 7 ? "world" : "home:1", 0, 0));
    std::size_t wrong = 0, twice = 0, outside = 0;
    const auto compare = [&](Vec3 p, float radius) {
        std::set<EntityId> got, want;
        r.nearby("world", p, radius, [&](const Entity &e) {
            twice += !got.insert(e.id).second;
            outside += std::abs(e.sample.position.x - p.x) > radius + 64.f || std::abs(e.sample.position.y - p.y) > radius + 64.f;
        });
        for (const auto &[id, e] : r.all())
            if (e.instance == "world" && std::hypot(e.sample.position.x - p.x, e.sample.position.y - p.y) <= radius) want.insert(id);
        wrong += !std::includes(got.begin(), got.end(), want.begin(), want.end());
    };
    for (int round = 0; round < 4; ++round) {
        for (float radius : {0.f, .5f, 2.15f, 8.f, 15.9f, 16.f, 16.1f, 63.9f, 64.f, 64.1f, 110.f, 200.f, 400.f}) {
            for (int i = 0; i < 40; ++i) compare({place(rng), place(rng), 0}, radius);
            for (float edge : {-128.f, -64.f, -8.f, 0.f, 24.f, 64.f}) compare({edge, edge, 0}, radius), compare({edge - .01f, edge + .01f, 0}, radius);
            compare(r.find(ids[std::size_t(round) * 71 + 1])->sample.position, radius);
        }
        for (std::size_t i = std::size_t(round) * 700; i < ids.size(); i += 9)  // some go
            if (i % 71 != 1) r.destroy(ids[i]);
        std::erase_if(ids, [&](EntityId id) { return !r.find(id); });
        for (auto id : ids) {  // they move, over cell borders too
            auto s = r.find(id)->sample;
            s.position.x += shift(rng), s.position.y += shift(rng);
            r.hold(id, s, 1000 * (round + 1));
        }
    }
    check(!wrong && !twice, "nearby: everyone within the radius, once each (" + std::to_string(wrong) + " wrong, " + std::to_string(twice) + " twice)");
    check(!outside, "nearby: only the cells the radius reaches are read (" + std::to_string(outside) + " from beyond)");
}

/// The unrun world moves a share per tick (stepShare): everyone once a round, by their own time, never all in one tick.
void motionShares() {
    Registry r;
    WorldMotion motion;
    motion.setKeepOut(0, 0);
    std::vector<EntityId> ids;
    for (int i = 0; i < 1000; ++i) {
        const float y = float(i % 40) * 20.f, x = float(i / 40) * 20.f;
        ids.push_back(r.create(Kind::npcVehicle, Policy::nearest, 1, 0, at(x, y), "world", 0, 0));
    }
    for (int x = 0; x < 25; ++x)
        for (int y = 0; y < 60; ++y) motion.lanes.add("world", {x * 20.f, y * 20.f + 10.f, 0}, 0);
    std::map<EntityId, float> start;
    for (auto id : ids) start[id] = r.find(id)->sample.position.y;
    std::size_t most = 0, total = 0;
    const auto run = [&](std::int64_t from, std::int64_t to, int every) {
        for (std::int64_t ms = from; ms < to; ms += every) {
            std::size_t looked = 0;
            motion.stepShare(r, {player(1, 5000, 0)}, ms, 1000, [](const Entity &) { return false; },
                             [&](const Entity &) { ++looked; return 5.f; });
            most = std::max(most, looked), total += looked;
        }
    };
    motion.setActiveRadius(1e6f);
    run(1000, 2000, 50);
    check(total == 1000 && most <= 100, "shares: every entity once a round, at most a tenth of them in one tick");
    total = most = 0;
    run(2000, 11000, 50);
    check(total == 9000 && most <= 100, "shares: the same every round");
    float least = 1e9f, farthest = 0;
    for (auto id : ids) {
        const float went = r.find(id)->sample.position.y - start[id];
        least = std::min(least, went), farthest = std::max(farthest, went);
    }
    check(least > 40.f && farthest < 56.f, "shares: ten rounds at 5 m/s move each about 50 m, " + std::to_string(least) + " to " + std::to_string(farthest));
    total = most = 0;
    run(14000, 15000, 50);  // three seconds without a tick
    check(most <= 100 && total == 1000, "shares: a late tick is made up over the next ones, not in one");
}

/// Traffic director: road spots from driving players (heading of travel), kerb spots after a drive, caps per area,
/// spawn 60-180 m out of view when possible, models/driver/outfit/look chosen by the server, despawn, dormant expiry.
void traffic() {
    {
        Registry street;
        WorldMotion motion;
        motion.setKeepOut(0, 0);
        motion.lanes.add("world", {0, 20, 0}, 0);
        motion.lanes.add("world", {250, 20, 0}, 0);
        const auto car = street.create(Kind::npcVehicle, Policy::nearest, 1, 0, at(0, 0), "world", 0, 0);
        auto advance = [&](int ms) {
            motion.step(street, {player(1, 100, 0)}, .5f, ms,
                        [](const Entity &) { return false; }, [](const Entity &) { return 12.f; });
        };
        advance(1000);
        check(street.find(car)->sample.position.y > 0, "traffic: car starts on the original lane");
        street.claim(1, car, 1100);
        street.handOff(car, 1, {}, 1200, nullptr);
        street.hold(car, at(250, 0), 1300);
        advance(2000);
        const auto resumed = street.find(car)->sample;
        check(resumed.position.x == 250 && resumed.position.y > 0 && resumed.velocity.x == 0,
              "traffic: returned car continues locally instead of cutting back to its former lane");
    }
    {
        Registry r;
        WorldMotion motion;
        motion.setKeepOut(0, 0);
        motion.lanes.add("world", {0, 20, 0}, 0);
        const auto rear = r.create(Kind::npcVehicle, Policy::nearest, 1, 0, {{0,0,0},0,{0,12,0}}, "world", 0, 0);
        const auto front = r.create(Kind::npcVehicle, Policy::nearest, 2, 0, {{0,9,0},0,{0,12,0}}, "world", 0, 0);
        for (int tick = 1; tick <= 80; ++tick) {
            motion.step(r, {player(1,100,0)}, .1f, tick*100, [](const Entity &){return false;}, [](const Entity &){return 12.f;});
            check(distance(r.find(front)->sample.position,r.find(rear)->sample.position) >= 7.f,
                  "traffic: followers never stack at lane end");
        }
        check(r.find(front)->sample.position.y > 17.f && r.find(front)->sample.velocity.y == 0 &&
              r.find(rear)->sample.velocity.y == 0, "traffic: no extrapolation through a stopped queue");
    }
    TrafficConfig cfg;
    cfg.traffic = cfg.parked = true;
    cfg.carsPerArea = 5;
    cfg.parkedPerArea = 4;
    cfg.models = {0x65A46D35B8A9CFADull, 0x1111222233334444ull};
    cfg.drivers = {{0x2D0764B63AE0CB7Eull, 4}};
    cfg.looks = {"FDB508CB:00000005"};
    cfg.spawnsPerStep = 2;
    {
        auto c = cfg;
        c.persistent = true;
        c.parked = false;
        c.spawnsPerStep = 0;
        c.fillMin = 100;
        c.fillRadius = 300;
        c.fillArea = 30;
        c.fillPerStep = 6;
        c.maxKept = 2;
        for (float y : {-120.f, -121.f, -180.f, -230.f}) c.roadSpots.push_back({{0,y,0}, 0});
        TrafficDirector background(c, 9);
        Registry street;
        auto driver = player(1,0,0);
        driver.vehicles = true;
        background.step(street, {driver}, 1000);
        check(street.all().size() == 2, "traffic: fill respects capacity inside a batch");
        for (const auto &[a, first] : street.all())
            for (const auto &[b, second] : street.all())
                if (a < b) check(distance(first.sample.position, second.sample.position) >= 2*c.clearance,
                                 "traffic: dormant batch leaves room for every car");
    }
    {
        // Cover both the ordinary picker and the distant world filler.
        auto visible = cfg;
        visible.persistent = true;
        visible.spawnMax = 140.f;
        visible.viewRange = 120.f;
        visible.roadSpots.push_back({{0, 75, 0}, 0});
        visible.parkedSpots.push_back({{5, 95, 0}, 0});
        auto observer = player(1, 0, 0);
        observer.heading = 0;
        observer.vehicles = true;
        for (const auto radius : {0.f, 350.f}) {
            visible.fillRadius = radius;
            visible.fillMin = visible.parkedFillMin = 70.f;
            Registry street;
            TrafficDirector test(visible, 7);
            test.step(street, {observer}, 40000);
            check(street.all().empty(), "traffic: no visible fallback through normal or dormant fill");
            observer.heading = 180;
            test.step(street, {observer}, 42000);
            check(!street.all().empty(), "traffic: street fills after camera turns away");
            observer.heading = 0;
        }
    }
    TrafficDirector d(cfg, 7);
    // A player drives north along x = 0 at 15 m/s for 30 s, then parks.
    std::int64_t now = 1000;
    for (int i = 0; i < 30; ++i, now += 1000) d.observe(1, "world", {0, float(i) * 15.f, 0}, now);
    check(d.roadSpots("world") >= 12, "traffic: road spots learned (" + std::to_string(d.roadSpots("world")) + ")");
    for (int i = 0; i < 5; ++i, now += 1000) d.observe(1, "world", {2, 450, 0}, now);
    check(d.parkedSpots("world") == 1, "traffic: one kerb spot after the drive stops");
    // Walking slowly makes no spots.
    TrafficDirector walk(cfg, 7);
    for (int i = 0; i < 30; ++i) walk.observe(2, "world", {float(i) * 1.5f, 0, 0}, 1000 + i * 1000);
    check(walk.roadSpots("world") == 0 && walk.parkedSpots("world") == 0, "traffic: walking leaves no road spots");
    // Kerb spots along the road too (configured).
    for (int i = 0; i < 20; ++i) d.observe(9, "world", {}, now);  // unused session
    TrafficConfig c2 = cfg;
    for (int i = 0; i < 30; ++i) c2.parkedSpots.push_back({{9, float(i) * 15.f, 0}, 0});
    TrafficDirector d2(c2, 11);
    for (int i = 0; i < 30; ++i) d2.observe(1, "world", {0, float(i) * 15.f, 0}, 1000 + i * 1000);
    Registry r;
    // Player at y=225 facing north (+y): spots ahead within 120 m are in view.
    Candidate p = player(1, 0, 225);
    p.heading = 0;
    std::set<EntityId> seen;
    for (int step = 0; step < 20; ++step) {
        const auto s = d2.step(r, {p}, 40000 + step * 500);
        for (const auto id : s.spawned) seen.insert(id);
    }
    std::size_t cars = 0, parked = 0;
    bool far = true, hiddenFirst = true, dressed = true;
    for (const auto &[id, e] : r.all()) {
        const float dist = distance(e.sample.position, p.position);
        far = far && dist >= 60 && dist <= 180;
        if (e.kind == Kind::npcVehicle) {
            ++cars;
            check(e.owner == 1, "traffic: the car is driven by the nearest player");
            const auto *dr = d2.dress(id);
            dressed = dressed && dr && dr->driverModel == 0x2D0764B63AE0CB7Eull && dr->driverOutfit < 4 && dr->cruise >= 9 &&
                      dr->cruise <= 15 && dr->style == 786603 && dr->look == "FDB508CB:00000005";
        } else if (e.kind == Kind::parkedVehicle) {
            ++parked;
            check(!e.owner && e.dormant, "traffic: parked cars dormant");
        }
        // In view = ahead (y > 225) within 120 m: hidden spots behind exist, so nothing ahead within 120 m.
        if (e.sample.position.y > 225 && e.sample.position.y - 225 < 120) hiddenFirst = false;
        check(e.model == 0x65A46D35B8A9CFADull || e.model == 0x1111222233334444ull, "traffic: a catalogue model");
    }
    check(cars == 5, "traffic: NPC car cap per area (" + std::to_string(cars) + ")");
    check(parked == 4, "traffic: parked cap per area (" + std::to_string(parked) + ")");
    check(far, "traffic: spawned 60-180 m away");
    check(hiddenFirst, "traffic: spawned out of view when a hidden spot exists");
    check(dressed, "traffic: model, driver, outfit, cruise, style and look chosen by the server");
    // Spaced: no two cars within clearance.
    bool spaced = true;
    for (const auto &[a, ea] : r.all())
        for (const auto &[b, eb] : r.all())
            if (a < b && distance(ea.sample.position, eb.sample.position) < cfg.clearance) spaced = false;
    check(spaced, "traffic: cars keep clear of each other");
    // Nobody can drive: no NPC car is kept.
    Registry r2;
    auto legacy = player(3, 0, 225);
    legacy.vehicles = false;
    const auto s2 = d2.step(r2, {legacy}, 90000);
    check(s2.spawned.empty() && r2.all().empty(), "traffic: no cars for a client without cars");
    // Claim on enter: the claimer owns it, the dress says entered (no AI intent).
    EntityId parkedId = 0;
    for (const auto &[id, e] : r.all()) if (e.kind == Kind::parkedVehicle) parkedId = id;
    auto claimed = r.claim(1, parkedId, 50000);
    d2.claimed(parkedId, true);
    check(claimed && r.find(parkedId)->owner == 1, "traffic: entering a parked car claims it");
    // Everybody leaves: after despawnAfterMs everything goes.
    const auto gone1 = d2.step(r, {player(1, 5000, 5000)}, 60000);
    const auto gone2 = d2.step(r, {player(1, 5000, 5000)}, 71000);
    check(r.all().empty() && gone1.destroyed.size() + gone2.destroyed.size() == cars + parked, "traffic: despawned with nobody near");
    // Abandoned NPC car: dormant, then gone after dormantKeepMs.
    TrafficConfig c3 = c2;
    c3.dormantKeepMs = 5000;
    c3.parked = false;
    TrafficDirector d3(c3, 5);
    for (int i = 0; i < 30; ++i) d3.observe(1, "world", {0, float(i) * 15.f, 0}, 1000 + i * 1000);
    Registry r3;
    d3.step(r3, {p}, 1000);
    check(!r3.all().empty(), "traffic: a car spawned");
    const auto carId = r3.all().begin()->first;
    r3.assign(carId, 0, 1500);  // its owner left: dormant
    d3.step(r3, {p}, 2000);
    check(r3.find(carId) != nullptr, "traffic: a dormant car stays a while");
    const auto later = d3.step(r3, {p}, 8000);
    check(!r3.find(carId) && std::find(later.destroyed.begin(), later.destroyed.end(), carId) != later.destroyed.end(),
          "traffic: a dormant car goes after dormantKeepMs");
}

/// Tag 14 drive intent (18 bytes), tag 15 dress, tag 16 attitude and the claim record: golden bytes and refusals.
void trafficCodec() {
    using namespace sixm;
    auto hexOf = [](const Bytes &b) {
        static const char *d = "0123456789abcdef";
        std::string s;
        for (unsigned char c : b) s += d[c >> 4], s += d[c & 15];
        return s;
    };
    Message own{sixm::Kind::own};
    own.session = 1, own.entity = 2, own.generation = 3;
    own.hasOwnership = true;
    own.ownership = {9, 1, intentDriveWander, 12.5f, 786603};
    own.hasDress = true;
    own.dress = {0x2D0764B63AE0CB7Eull, 3, "FDB508CB:00000005"};
    const auto bytes = encode(own);
    check(hexOf(bytes) ==
              "28" "0100000000000000" "0200000000000000" "0300000000000000"
              "0e1200" "0900000000000000" "01" "02" "00004841" "ab000c00"
              "0f1d00" "7ecbe03ab664072d" "03000000" "4644423530384342" "3a3030303030303035",
          "codec: own with drive intent and dress, golden bytes " + hexOf(bytes));
    const auto back = decode(bytes);
    check(back.ownership.intent == intentDriveWander && back.ownership.cruise == 12.5f && back.ownership.style == 786603 &&
              back.hasDress && back.dress.driverModel == 0x2D0764B63AE0CB7Eull && back.dress.driverOutfit == 3 &&
              back.dress.look == "FDB508CB:00000005",
          "codec: drive intent and dress round trip");
    // Pedestrian tag 14 stays 10 bytes.
    Message ped = own;
    ped.ownership = {9, 1, intentWander};
    ped.hasDress = false;
    check(encode(ped).size() == 25 + 3 + 10, "codec: a pedestrian's tag 14 is unchanged");
    // A wander intent with 18 bytes, or a drive intent with 10, is refused.
    Bytes bad = encode(ped);
    bad[25 + 3 + 9] = intentDriveWander;
    bool threw = false;
    try { (void)decode(bad); } catch (const std::exception &) { threw = true; }
    check(threw, "codec: drive intent needs 18 bytes");
    // Dress with a bad look character.
    Bytes badLook = bytes;
    badLook.back() = 'x';
    threw = false;
    try { (void)decode(badLook); } catch (const std::exception &) { threw = true; }
    check(threw, "codec: a dress look is look text only");
    // ownedSamples with attitude.
    Message s{sixm::Kind::ownedSamples};
    s.session = 4;
    s.owned.push_back({5, 6, 1, 2, 3, 90, 7, 0, 0, 2.5f, -1.f});
    s.ownedAttitude = true;
    const auto sb = encode(s);
    check(sb.size() == 1 + 8 + 1 + 44 + 3 + 8, "codec: attitude adds 3 + 8 bytes per sample");
    check(hexOf(Bytes(sb.end() - 11, sb.end())) == "100800" "00002040" "000080bf", "codec: tag 16 golden bytes");
    const auto sback = decode(sb);
    check(sback.ownedAttitude && sback.owned[0].pitch == 2.5f && sback.owned[0].roll == -1.f, "codec: attitude round trip");
    // Old server: tag 16 is an unknown tag, skipped; samples still decode (decoded here without the tag).
    Message plain = s;
    plain.ownedAttitude = false;
    check(encode(plain).size() == sb.size() - 11, "codec: samples without attitude unchanged");
    // Claim.
    Message c{sixm::Kind::claim};
    c.session = 1, c.entity = 77, c.generation = 2, c.reason = claimEntered;
    const auto cb = encode(c);
    check(hexOf(cb) == "2a" "0100000000000000" "4d00000000000000" "0200000000000000" "0100000000000000", "codec: claim golden bytes");
    check(decode(cb).entity == 77 && decode(cb).reason == claimEntered, "codec: claim round trip");
    c.reason = 3;
    threw = false;
    try { (void)decode(encode(c)); } catch (const std::exception &) { threw = true; }
    check(threw, "codec: a claim reason is 1 or 2");
    // A car enter: identity kind 6, tag 5 motion, dress.
    Message e{sixm::Kind::enter};
    e.session = 1, e.entity = 2, e.generation = 1, e.tick = 5;
    e.hasVehicle = true;
    e.vehicle.motion = {1, 2, 3, 4, 5, 0};
    e.hasIdentity = true;
    e.identity = {entityNpcVehicle, 0x65A46D35B8A9CFADull, 0, 1};
    e.hasDress = true;
    e.dress = {0x2D0764B63AE0CB7Eull, 1, ""};
    const auto eb = decode(encode(e));
    check(eb.hasVehicle && eb.vehicle.motion.vx == 3 && eb.identity.kind == entityNpcVehicle && eb.hasDress && eb.dress.look.empty(),
          "codec: car enter round trip");
}

/// population_world end to end with cars: 3 car-capable players, 1 pedestrian-only (legacy for cars); same cars, paint,
/// drivers on every capable screen; viewers get poses with velocity and attitude; entering claims; owner hand-over.
void trafficWire() {
    using namespace sixm;
    PopulationSettings ps;
    ps.enabled = true;
    ps.pedestrians = false;
    ps.seed = 9;
    ps.director.models = {{0x2D0764B63AE0CB7Eull, 5}};
    ps.traffic.traffic = ps.traffic.parked = true;
    ps.traffic.models = {0x65A46D35B8A9CFADull};
    ps.traffic.drivers = ps.director.models;
    ps.traffic.looks = {"FDB508CB:00000005", "FDB508CB:00000009"};
    ps.traffic.carsPerArea = 6;
    ps.traffic.parkedPerArea = 6;
    ps.ownerRadius = 200;
    for (int i = 0; i < 24; ++i) {
        const float a = float(i) * 0.2618f;
        ps.traffic.roadSpots.push_back({{100.f * std::cos(a), 100.f * std::sin(a), 0}, float(i * 15)});
        ps.traffic.parkedSpots.push_back({{90.f * std::cos(a), 90.f * std::sin(a), 0}, float(i * 15)});
    }
    Id next = 5000;
    PopulationWorld w(ps, [&] { return ++next; });
    check(w.cars() && !w.pedestrians(), "traffic wire: cars only");
    auto pl = [](Id s, float x, bool cars) {
        PopulationWorld::Player p;
        p.session = s, p.at = {x, 0, 0}, p.instance = "world", p.capable = true, p.active = true, p.traffic = cars, p.peds = false;
        return p;
    };
    std::vector<PopulationWorld::Player> players = {pl(1, 0, true), pl(2, 10, true), pl(3, 20, true), pl(4, 5, false)};
    struct Seen { Id grant{}; std::uint64_t model{}, driver{}; std::uint32_t outfit{}; std::string look; std::uint8_t kind{}, intent{};
                  bool owner{}; float x{}, vx{}, pitch{}; };
    std::map<Id, std::map<Id, Seen>> seen;
    std::size_t legacyRecords = 0;
    std::int64_t now = 0;
    auto run = [&](int ticks) {
        for (int t = 0; t < ticks; ++t, now += 50) {
            for (auto &out : w.tick(players, now, now % 500 == 0)) {
                const auto &m = out.record;
                (void)encode(m);  // every record encodes
                if (out.session == 4) ++legacyRecords;
                auto &book = seen[out.session];
                if (m.kind == sixm::Kind::enter) {
                    check(m.hasIdentity && m.hasDress && m.hasVehicle, "traffic wire: a car enter has identity, dress, tag 5");
                    auto &b = book[m.entity];
                    b = {m.hasOwnership ? m.ownership.grant : 0, m.identity.model, m.dress.driverModel, m.dress.driverOutfit, m.dress.look,
                         m.identity.kind, m.hasOwnership ? m.ownership.intent : std::uint8_t(0), m.hasOwnership && m.ownership.role == 1,
                         m.position.x};
                } else if (m.kind == sixm::Kind::own) {
                    auto &b = book[m.entity];
                    b.owner = m.ownership.role == 1;
                    if (b.owner) b.grant = m.ownership.grant, b.intent = m.ownership.intent;
                } else if (m.kind == sixm::Kind::pose) {
                    auto &b = book[m.entity];
                    b.x = m.position.x;
                    if (m.hasVehicle) b.vx = m.vehicle.motion.vx, b.pitch = m.vehicle.motion.pitch;
                } else if (m.kind == sixm::Kind::leaveScope || m.kind == sixm::Kind::destroy) {
                    book.erase(m.entity);
                }
            }
            if (t % 2 == 0)  // owners at 10 Hz: NPC cars drive 10 m/s along x
                for (auto &[session, book] : seen) {
                    Message s{sixm::Kind::ownedSamples};
                    s.session = session;
                    s.ownedAttitude = true;
                    for (auto &[entity, b] : book)
                        if (b.owner && b.kind == entityNpcVehicle) {
                            b.x += 1.f;
                            s.owned.push_back({entity, b.grant, b.x, 0, 0, 90, 10, 0, 0, 3, 0});
                        }
                    if (!s.owned.empty()) w.samples(session, s, now);
                }
        }
    };
    run(100);  // 5 s
    check(legacyRecords == 0, "traffic wire: a client without cars gets no car records");
    std::size_t cars = 0, parked = 0;
    for (const auto &[eid, e] : w.registry().all()) (e.kind == world::Kind::npcVehicle ? cars : parked) += 1;
    check(cars == 6 && parked == 6, "traffic wire: caps (" + std::to_string(cars) + " cars, " + std::to_string(parked) + " parked)");
    // Same cars, paint and drivers on every capable screen.
    bool same = true, ownersDrive = true;
    for (const auto &[eid, e] : w.registry().all()) {
        const Id id = w.wireId(eid);
        const auto *dress = w.traffic().dress(eid);
        for (Id s : {1, 2, 3}) {
            auto it = seen[s].find(id);
            same = same && dress && it != seen[s].end() && it->second.model == e.model && it->second.driver == dress->driverModel &&
                   it->second.outfit == dress->driverOutfit && it->second.look == dress->look;
            if (it != seen[s].end() && it->second.owner && e.kind == world::Kind::npcVehicle) ownersDrive = ownersDrive && it->second.intent == intentDriveWander;
        }
    }
    check(same, "traffic wire: identical model, paint, driver and outfit on every capable screen");
    check(ownersDrive, "traffic wire: owners get drive_wander");
    bool moved = false;
    for (Id s : {1, 2, 3})
        for (auto &[id, b] : seen[s])
            if (!b.owner && b.kind == entityNpcVehicle && b.vx == 10 && b.pitch == 3) moved = true;
    check(moved, "traffic wire: viewers get velocity and attitude");
    // Player 3 enters a parked car: it becomes theirs (no AI intent), first claim wins.
    Id parkedWire = 0;
    for (const auto &[eid, e] : w.registry().all())
        if (e.kind == world::Kind::parkedVehicle && world::distance(e.sample.position, {20, 0, 0}) <= 30) parkedWire = w.wireId(eid);
    if (!parkedWire) {  // move player 3 next to one
        for (const auto &[eid, e] : w.registry().all())
            if (e.kind == world::Kind::parkedVehicle) { parkedWire = w.wireId(eid); players[2].at = e.sample.position; break; }
        run(2);
    }
    Message c{sixm::Kind::claim};
    c.session = 3, c.entity = parkedWire, c.reason = claimEntered;
    auto outs = w.claim(3, c, now);
    bool ownTo3 = false;
    for (auto &o : outs) ownTo3 |= o.session == 3 && o.record.kind == sixm::Kind::own && o.record.ownership.role == 1 && o.record.ownership.intent == 0;
    check(ownTo3, "traffic wire: entering a parked car makes it the claimer's");
    Message c2 = c;
    c2.session = 1;
    players[0].at = players[2].at;
    run(1);
    const auto beforeLostClaim = w.claimsRefused;
    const auto lostClaim = w.claim(1, c2, now);
    check(lostClaim.empty() && w.claimsRefused == beforeLostClaim + 1, "traffic wire: losing claim refused without a driver update");
    bool still3 = false;
    for (const auto &[eid, e] : w.registry().all()) if (w.wireId(eid) == parkedWire) still3 = e.owner == 3;
    check(still3, "traffic wire: the first claim wins");
    players[0].at = {0, 0, 0};
    Message far = c;
    far.session = 2;
    const auto refusedBefore = w.claimsRefused;
    (void)w.claim(2, far, now);
    check(w.claimsRefused == refusedBefore + 1, "traffic wire: a claim from too far is refused");
    // ...but not one from the car's own wheel: this copy had driven on from where the server has the car (every claim was
    // refused, and nobody else saw the car taken).
    Id drivenOff = 0;
    for (const auto &[eid, e] : w.registry().all())
        if (e.kind == world::Kind::parkedVehicle && !e.claimedBy) {
            drivenOff = w.wireId(eid), players[1].at = e.sample.position, players[1].at.x += 70;
            break;
        }
    far.entity = drivenOff;
    players[1].seat = {drivenOff, 0, enteringSeated}, players[1].seatMs = Id(now);
    run(1);
    check(w.claim(2, far, now).empty(), "traffic wire: a passenger that far away does not take it");
    players[1].seat.seat = -1, players[1].seatMs = Id(now);
    run(1);
    bool ownTo2 = false;
    for (const auto &o : w.claim(2, far, now)) ownTo2 |= o.session == 2 && o.record.kind == sixm::Kind::own && o.record.ownership.role == 1;
    check(drivenOff && ownTo2, "traffic wire: the player at the wheel of the copy gets the car");
    players[1].seat = {}, players[1].seatMs = 0, players[1].at = {10, 0, 0};
    // Owner 1 leaves: its NPC cars go to 2 or 3, same ids.
    std::set<Id> wasOne;
    for (auto &[entity, b] : seen[1]) if (b.owner && b.kind == entityNpcVehicle) wasOne.insert(entity);
    players.erase(players.begin());
    seen.erase(1);
    run(40);
    std::size_t handed = 0;
    for (Id id : wasOne)
        for (Id s : {2, 3})
            if (auto it = seen[s].find(id); it != seen[s].end() && it->second.owner) ++handed;
    check(handed == wasOne.size(), "traffic wire: owner hand-over keeps the cars (" + std::to_string(handed) + "/" + std::to_string(wasOne.size()) + ")");
    check(legacyRecords == 0, "traffic wire: still nothing for the client without cars");
}

/// First owner's paint wins: only the owner, only a car without a look, valid looks only; viewers get carUpdate, later
/// enters carry it, a later owner cannot change it; a jack claim marks the driver jacked on every screen; tag 17.
void trafficPaint() {
    using namespace sixm;
    PopulationSettings ps;
    ps.enabled = true;
    ps.pedestrians = false;
    ps.seed = 3;
    ps.director.models = {{0x2D0764B63AE0CB7Eull, 2}};
    ps.traffic.traffic = ps.traffic.parked = true;
    ps.traffic.models = {0x65A46D35B8A9CFADull};
    ps.traffic.drivers = ps.director.models;
    ps.traffic.carsPerArea = 2;
    ps.traffic.parkedPerArea = 2;
    ps.ownerRadius = 200;
    for (int i = 0; i < 12; ++i) {
        const float a = float(i) * 0.5236f;
        ps.traffic.roadSpots.push_back({{25.f * std::cos(a), 25.f * std::sin(a), 0}, 0});
        ps.traffic.parkedSpots.push_back({{22.f * std::cos(a) + 3, 22.f * std::sin(a), 0}, 0});
    }
    ps.traffic.spawnMin = 20;
    Id next = 7000;
    PopulationWorld w(ps, [&] { return ++next; });
    auto pl = [](Id s, float x) {
        PopulationWorld::Player p;
        p.session = s, p.at = {x, 0, 0}, p.instance = "world", p.capable = true, p.active = true, p.traffic = true, p.peds = false;
        return p;
    };
    std::vector<PopulationWorld::Player> players = {pl(1, 0), pl(2, 2)};
    std::map<Id, std::map<Id, std::string>> paint;  // session -> entity -> paint
    std::map<Id, std::set<Id>> jacked;
    std::map<Id, std::map<Id, bool>> owner;
    std::map<Id, std::map<Id, Id>> grants;
    std::int64_t now = 0;
    auto take = [&](const std::vector<PopulationWorld::Out> &outs) {
        for (const auto &o : outs) {
            const auto &m = o.record;
            (void)decode(encode(m));
            if (m.kind == sixm::Kind::enter) {
                paint[o.session][m.entity] = m.dress.look;
                owner[o.session][m.entity] = m.hasOwnership && m.ownership.role == 1;
                if (m.hasOwnership) grants[o.session][m.entity] = m.ownership.grant;
            } else if (m.kind == sixm::Kind::carUpdate) {
                if (!m.text.empty()) paint[o.session][m.entity] = m.text;
                if (m.status & carJacked) jacked[o.session].insert(m.entity);
            } else if (m.kind == sixm::Kind::own) {
                owner[o.session][m.entity] = m.ownership.role == 1;
                if (m.ownership.role == 1) grants[o.session][m.entity] = m.ownership.grant;
            }
        }
    };
    auto run = [&](int ticks) {
        for (int t = 0; t < ticks; ++t, now += 50) {
            take(w.tick(players, now, now % 500 == 0));
            if (t % 2 == 0)
                for (auto &[session, book] : owner) {
                    Message s{sixm::Kind::ownedSamples};
                    s.session = session;
                    for (auto &[entity, own] : book)
                        if (own) {
                            Id eid = 0;
                            for (const auto &[id, e] : w.registry().all()) if (w.wireId(id) == entity) eid = id;
                            const auto *e = w.registry().find(eid);
                            if (e) s.owned.push_back({entity, grants[session][entity], e->sample.position.x, e->sample.position.y, 0, 0, 0, 0, 0});
                        }
                    if (!s.owned.empty()) w.samples(session, s, now);
                }
        }
    };
    run(40);
    Id carId = 0, ownerSession = 0, other = 0;
    for (const auto &[session, book] : owner)
        for (const auto &[entity, own] : book)
            if (own && !carId) carId = entity, ownerSession = session;
    other = ownerSession == 1 ? 2 : 1;
    check(carId && paint[ownerSession][carId].empty(), "paint: no look before a report");
    auto report = [&](Id session, const std::string &look) {
        Message m{sixm::Kind::carUpdate};
        m.session = session, m.entity = carId, m.text = look;
        const auto outs = w.carLook(session, m);
        take(outs);
        return outs.size();
    };
    check(report(other, "FDB508CB:00000002") == 0 && w.looksRefused == 1, "paint: a non-owner's report is refused");
    check(report(ownerSession, "FDB5:XYZ") == 0 && report(ownerSession, "") == 0, "paint: invalid looks refused");
    // 0.2.43 world-sync fix: the other game gets the car only with its paint (no copy in the game's own pick first).
    check(!paint[other].count(carId), "paint: other games wait for the first paint (lookWaitMs)");
    check(report(ownerSession, "fdb508cb:7") <= 1, "paint: the owner's read accepted");
    run(1);
    check(paint[other][carId] == "FDB508CB:00000007", "paint: the owner's read reaches viewers (canonical), on their enter");
    check(report(ownerSession, "FDB508CB:00000008") == 0, "paint: the first report wins");
    // A new viewer gets it on enter.
    players.push_back(pl(3, 4));
    run(20);
    check(paint[3][carId] == "FDB508CB:00000007", "paint: a later viewer gets it on enter");
    // Hand-over: a later owner cannot change it.
    players.erase(std::remove_if(players.begin(), players.end(), [&](const auto &p) { return p.session == ownerSession; }), players.end());
    owner.erase(ownerSession);
    run(20);
    Id newOwner = 0;
    for (const auto &[session, book] : owner) if (book.count(carId) && book.at(carId)) newOwner = session;
    check(newOwner != 0, "paint: the car was handed over");
    const auto refused = w.looksRefused;
    if (newOwner) report(newOwner, "FDB508CB:00000009");
    check(w.looksRefused == refused + 1, "paint: a later owner cannot change it");
    // The first local read of an unowned parked car may originate on either
    // client. Both games must converge even when they started in different paints.
    Id parked = 0;
    for (const auto &[id,e] : w.registry().all())
        if (!e.owner && e.kind == world::Kind::parkedVehicle && paint[players[0].session].count(w.wireId(id)) &&
            paint[players[1].session].count(w.wireId(id))) { parked = w.wireId(id); break; }
    check(parked != 0, "paint: two viewers have the same dormant parked car");
    Message firstPaint{sixm::Kind::carUpdate};
    firstPaint.entity = parked;
    firstPaint.text = "FDB508CB:0000000B";
    firstPaint.session = players[0].session;
    const auto beforePaint = w.looksAccepted;
    take(w.carLook(9999, firstPaint));
    check(w.looksAccepted == beforePaint, "paint: an absent viewer cannot nominate paint");
    take(w.carLook(firstPaint.session, firstPaint));
    check(paint[firstPaint.session][parked]==firstPaint.text, "paint: confirm the accepted choice to the parked reporter");
    check(w.looksAccepted == beforePaint+1 && paint[players[1].session][parked] == firstPaint.text,
          "paint: the other viewer receives the parked car colour");
    firstPaint.session = players[1].session;
    firstPaint.text = "FDB508CB:0000000C";
    take(w.carLook(firstPaint.session, firstPaint));
    check(w.looksAccepted == beforePaint+1, "paint: a racing read cannot replace the winner");
    // Jack: a claim by entering marks the driver jacked for every viewer, once.
    const Id jacker = newOwner == 3 ? (players[0].session == 3 ? players[1].session : players[0].session) : 3;
    for (auto &p : players) if (p.session == jacker) p.at = {0, 0, 0};
    Id npcCar = 0;
    for (const auto &[id, e] : w.registry().all())
        if (e.kind == world::Kind::npcVehicle) { npcCar = w.wireId(id); for (auto &p : players) if (p.session == jacker) p.at = e.sample.position; }
    run(2);
    Message c{sixm::Kind::claim};
    c.session = jacker, c.entity = npcCar, c.reason = claimEntered;
    const auto outs = w.claim(jacker, c, now);
    take(outs);
    bool ownJacker = false;
    for (const auto &o : outs) ownJacker |= o.session == jacker && o.record.kind == sixm::Kind::own && o.record.ownership.role == 1;
    std::size_t sawJack = 0;
    for (const auto &p : players) sawJack += jacked[p.session].count(npcCar);
    check(npcCar && (ownJacker || owner[jacker][npcCar]) && sawJack >= 1 && w.carsJacked == 1, "paint: a jack moves ownership and marks the driver jacked");
    take(w.claim(jacker, c, now + 100));
    check(w.carsJacked == 1, "paint: jacked once");
    // Tag 17 golden bytes and bounds.
    Message in{sixm::Kind::intent};
    in.session = 1, in.entity = 2, in.grant = 3;
    in.hasEntering = true;
    in.entering = {77, -1, std::uint8_t(enteringEntering | enteringJacking)};
    const auto b = encode(in);
    const Bytes tail(b.end() - 13, b.end());
    check(tail == Bytes{17, 10, 0, 77, 0, 0, 0, 0, 0, 0, 0, 0xFF, 3}, "paint: tag 17 golden bytes");
    const auto back = decode(b);
    check(back.hasEntering && back.entering == in.entering, "paint: tag 17 round trip");
    Bytes bad = b;
    bad.back() = 16;
    bool threw = false;
    try { (void)decode(bad); } catch (const std::exception &) { threw = true; }
    check(threw, "paint: tag 17 flags bounded");
    Message u{sixm::Kind::carUpdate};
    u.session = 1, u.entity = 5, u.status = 4;
    threw = false;
    try { (void)decode(encode(u)); } catch (const std::exception &) { threw = true; }
    check(threw, "paint: car update status bounded");

    // Dev took a traffic car, then jumped 2.38 km to Heat. The destination
    // prewarm ran an ownership tick before the avatar relocation was accepted.
    run(4);
    Id internal = 0;
    for (const auto &[id, e] : w.registry().all()) if (w.wireId(id) == npcCar) internal = id;
    const auto *car = w.registry().find(internal);
    check(car && car->owner == jacker, "the jacked car still belongs to the driver");
    const auto from = car->sample.position;
    const auto grant = car->grant;
    const world::Vec3 to{from.x+2380, from.y, from.z};
    const EnteringState driver{npcCar,-1,enteringSeated}, passenger{npcCar,0,enteringSeated};
    const Id stamp = now;
    check(w.arrive(jacker, "", to, 0, true, now), "remote destination prewarm");
    check(!w.prepareDriver(jacker,"",from,passenger,stamp,stamp) &&
          !w.prepareDriver(jacker,"",from,driver,stamp-1001,stamp) &&
          !w.prepareDriver(jacker,"",to,driver,stamp,stamp) &&
          !w.prepareDriver(999,"",from,driver,stamp,stamp), "only a nearby, current driver can retain the ticket");
    check(w.prepareDriver(jacker,"",from,driver,stamp,stamp), "hold the driver's ticket");
    take(w.tick(players,now,true));
    car = w.registry().find(internal);
    check(car && car->owner==jacker && car->grant==grant && world::distance(car->sample.position,from)<.01f,
          "prewarm cannot move or hand off a driven car");
    now += 350;
    check(!w.relocateDriver(jacker,"",from,passenger,stamp,now,to,90) &&
          !w.relocateDriver(jacker,"interior",from,driver,stamp,now,to,90) &&
          !w.relocateDriver(jacker,"",from,{},stamp,now,to,90), "passenger, wrong instance and exit cannot move a car");
    check(w.relocateDriver(jacker,"",from,driver,stamp,now,to,90), "accepted driver relocation carries car");
    for (auto &p : players) p.at = to;
    take(w.tick(players,now,true));
    car = w.registry().find(internal);
    check(car && car->owner==jacker && car->grant==grant && world::distance(car->sample.position,to)<.01f &&
          car->sample.heading==90 && car->sample.velocity.x==0, "same car and grant at destination with no stale velocity");
    // Street business (npcs.street_car, take_car): the server's own state decides, once.
    {
        sixm::NpcApi &api = w;
        decltype(&players[0]) mine = nullptr, other = nullptr;
        for (auto &p : players) (p.session == jacker ? mine : other) = &p;
        const auto seated = [&](auto &p, EnteringState s, Id at) { p.seat = s, p.seatMs = at; take(w.tick(players, now, true)); };
        seated(*mine, driver, now);
        const auto sc = api.npcStreetCar(jacker);
        check(sc && sc->entity == npcCar && sc->model == car->model && !sc->parked, "street car: the jacked car, by its driver");
        check(!api.npcStreetCar(other->session) && !api.npcStreetCar(999), "street car: nobody else's");
        check(!api.npcTakeCar(other->session, npcCar).error.empty() && !api.npcTakeCar(jacker, npcCar + 1).error.empty(), "take: not another player, not another car");
        seated(*mine, passenger, now);
        check(!api.npcStreetCar(jacker), "street car: a passenger has none");
        seated(*mine, {}, 0);
        check(!api.npcStreetCar(jacker), "street car: no seat (a SixM garage or spawned car leaves it empty), none");
        seated(*mine, driver, now - 1500);
        check(!api.npcStreetCar(jacker), "street car: an old seat report does not count");
        seated(*mine, {npcCar + 100000, -1, enteringSeated}, now);
        check(!api.npcStreetCar(jacker), "street car: an entity the shared street does not have is refused");
        seated(*other, driver, now);
        check(!api.npcStreetCar(other->session), "street car: naming another player's car is refused");
        seated(*other, {}, 0);
        seated(*mine, driver, now);
        check(api.npcTakeCar(jacker, npcCar).error.empty(), "take: sold");
        check(!api.npcTakeCar(jacker, npcCar).error.empty() && !api.npcStreetCar(jacker), "take: never twice");
        take(w.tick(players, now, true));
        check(w.registry().find(internal), "take: not removed under its driver");
        // Silent players: a seat report ages while its game says nothing at all. Only news that they are out counts.
        const auto held = [&](const char *what) { take(w.tick(players, now, true)); check(w.registry().find(internal), what); };
        mine->seat = driver, mine->seatMs = now - 4000, mine->heardMs = now - 4000;
        held("take: not removed under a driver whose game went silent 4 s ago");
        mine->seat = {}, mine->seatMs = 0, mine->heardMs = now;
        other->seat = passenger, other->seatMs = now - 4000, other->heardMs = now - 4000;
        held("take: nor under a silent passenger");
        other->seat = {npcCar, 0, enteringEntering}, other->seatMs = other->heardMs = now;
        held("take: nor while someone gets in");
        other->seat = {npcCar, 0, enteringExiting};
        held("take: nor while someone gets out");
        other->seatMs = now - 1500;
        held("take: a game heard without a seat for 1.5 s may be a hitch");
        other->seat = {}, other->seatMs = 0, other->heardMs = 0;
        seated(*mine, driver, now);
        check(w.npcNear(jacker, 30).size() <= 8 && w.npcNear(999, 30).empty(), "near: bounded, nobody for an unknown player");
        mine->active = false;
        seated(*mine, driver, now);
        check(!api.npcStreetCar(jacker) && api.npcNear(jacker, 30).empty(), "street car, near: nothing for a dead player");
        mine->active = true;
    }
    Message late{sixm::Kind::ownedSamples};
    late.session=jacker;
    late.owned.push_back({npcCar,grant,from.x,from.y,from.z,0,0,0,0});
    const auto refusedBeforeLate = w.refused;
    w.samples(jacker,late,now+50);
    check(w.refused==refusedBeforeLate+1, "late origin sample cannot undo a driver teleport");
    // A client that got out just stops naming a seat: heard for more than 2 s without one, it is out.
    for (auto &p : players) p.seatMs = now - 3000, p.heardMs = now;
    check(w.traffic().dress(internal), "take: the sold car's traffic record is there until then");
    take(w.tick(players,now,true));
    take(w.tick(players,now,true));
    check(!w.registry().find(internal), "take: the sold car is gone once its driver got out");
    check(!w.traffic().dress(internal), "take: and its traffic record with it");
}
}  // namespace


/// 0.2.43 fix (empty world, Testing server 12-17: population_stats npcs 0, cars 0, spawned 0, samples 0 for a whole
/// session). The real server's open world is "" on the wire; positions learned under "" were looked up under "world", so
/// no pedestrian and no car ever spawned there. The headless tests had configured spots (no instance) and never saw it.
/// Then: spots reported by the game, learning from the NPCs, the per-class owned caps and the empty-world guard.
namespace openworld {
sixm::PopulationSettings settings() {
    using namespace sixm;
    PopulationSettings ps;
    ps.enabled = true;
    ps.seed = 5;
    ps.director.models = {{0x2D0764B63AE0CB7Eull, 5}, {0x2A183FEB65E84A8Cull, 3}};
    ps.director.pedsPerArea = 24;
    ps.director.spawnsPerStep = 3;
    ps.traffic.traffic = ps.traffic.parked = true;
    ps.traffic.models = {0x65A46D35B8A9CFADull};
    ps.traffic.drivers = ps.director.models;
    ps.traffic.carsPerArea = 12;
    ps.traffic.parkedPerArea = 8;
    ps.traffic.spawnsPerStep = 2;
    ps.ownerRadius = 200;
    ps.maxOwned = 64;
    return ps;
}
sixm::PopulationWorld::Player player(sixm::Id s, sixm::world::Vec3 at, std::string instance = "") {
    sixm::PopulationWorld::Player p;
    p.session = s, p.at = at, p.instance = std::move(instance), p.capable = p.active = p.traffic = p.peds = true;
    return p;
}
std::size_t count(const sixm::PopulationWorld &w, sixm::world::Kind k) {
    std::size_t n = 0;
    for (const auto &[id, e] : w.registry().all()) n += e.kind == k;
    return n;
}
/// The owners' games: every owned entity reports where it is (5 Hz), as a real game does once it created it.
struct Games {
    std::map<sixm::Id, std::map<sixm::Id, std::pair<sixm::Id, sixm::world::Vec3>>> owned;  // session -> entity -> grant, at
    std::map<sixm::Id, sixm::world::Vec3> where;  // entity -> where the server last placed it
    bool answer = true;
    void take(const std::vector<sixm::PopulationWorld::Out> &out) {
        for (const auto &o : out) {
            const auto &m = o.record;
            if (m.kind == sixm::Kind::enter || m.kind == sixm::Kind::pose) where[m.entity] = {m.position.x, m.position.y, m.position.z};
            if ((m.kind == sixm::Kind::enter || m.kind == sixm::Kind::own) && m.hasOwnership) {
                if (m.ownership.role == 1) {
                    auto &e = owned[o.session][m.entity];
                    e.first = m.ownership.grant;
                    e.second = where[m.entity];
                } else {
                    owned[o.session].erase(m.entity);
                }
            } else if (m.kind == sixm::Kind::destroy) {
                owned[o.session].erase(m.entity);
            }
        }
    }
    void report(sixm::PopulationWorld &w, std::int64_t now) {
        if (!answer) return;
        for (auto &[session, list] : owned) {
            sixm::Message m{sixm::Kind::ownedSamples};
            m.session = session;
            for (auto &[entity, g] : list) {
                if (m.owned.size() == sixm::maxOwnedSamples) break;
                m.owned.push_back({entity, g.first, g.second.x, g.second.y, g.second.z, 0, 0, 0, 0});
            }
            if (!m.owned.empty()) w.samples(session, m, now);
        }
    }
};
}  // namespace openworld

void openWorld() {
    using namespace sixm;
    using namespace openworld;
    // spotReport on the wire: round trip; an unknown spot kind, a non-finite spot or an empty record is refused.
    {
        Message m{sixm::Kind::spotReport};
        m.session = 4;
        m.spots = {{spotSidewalk, 1.5f, -2.f, 30.f, 0.f}, {spotRoad, 100, 50, 29, 270}, {spotKerb, 104, 50, 29, 270}};
        const auto back = decode(encode(m));
        check(back.kind == sixm::Kind::spotReport && back.session == 4 && back.spots.size() == 3 && back.spots[1].kind == spotRoad &&
                  back.spots[1].heading == 270.f && back.spots[0].x == 1.5f, "spot codec: round trip");
        auto bad = encode(m);
        bad[1 + 8 + 1] = 9;  // kind, session (u64), count (u8), then the first spot's kind
        bool refused = false;
        try { (void)decode(bad); } catch (const std::exception &) { refused = true; }
        check(refused, "spot codec: an unknown spot kind is refused");
        Message empty{sixm::Kind::spotReport};
        bool emptyRefused = false;
        try { (void)encode(empty); } catch (const std::exception &) { emptyRefused = true; }
        check(emptyRefused, "spot codec: an empty report is refused");
        check(compat::describe(spotCapability | trafficCapability) == "traffic,spots", "spot capability has a name");
    }
    // A player walks 80 m in the open world ("" as the real server's markers have it), observed once a second.
    {
        PopulationWorld w(settings(), [n = Id(100)]() mutable { return ++n; });
        Games games;
        std::int64_t now = 0;
        std::vector<PopulationWorld::Player> players = {player(1, {0, 0, 0})};
        for (int t = 0; t < 1600; ++t, now += 50) {  // 80 s at 1 m/s
            players[0].at = {float(now) / 1000.f, 0, 0};
            if (now % 1000 == 0) w.observe(1, "", players[0].at, now);
            games.take(w.tick(players, now, now % 500 == 0));
            if (t % 4 == 0) games.report(w, now);
        }
        check(w.pedSpots() > 5, "open world: footprints learned under the open world's name (" + std::to_string(w.pedSpots()) + ")");
        check(count(w, world::Kind::npcPed) > 0, "open world: a walking player gets pedestrians (none before the fix)");
        // Then it drives 12 m/s for 25 s along y: road spots, cars behind and ahead.
        for (int t = 0; t < 500; ++t, now += 50) {
            players[0].at = {80.f, float(t) * .6f, 0};
            players[0].heading = 0;
            if (now % 1000 == 0) w.observe(1, "", players[0].at, now);
            games.take(w.tick(players, now, now % 500 == 0));
            if (t % 4 == 0) games.report(w, now);
        }
        check(w.roadSpots() > 5 && count(w, world::Kind::npcVehicle) > 0, "open world: a driving player gets traffic (" +
                                                                              std::to_string(count(w, world::Kind::npcVehicle)) + ")");
        check(w.samplesAccepted > 0, "open world: the owner's samples are accepted");
    }
    // Spots from the game: a player who just arrived (no footprints, no drive) stands still and its game reports the
    // pavement, lanes and kerbs around it: a full street within seconds. A spot 400 m away is refused.
    {
        PopulationWorld w(settings(), [n = Id(500)]() mutable { return ++n; });
        Games games;
        std::int64_t now = 0;
        const world::Vec3 at{1000, -400, 12};
        std::vector<PopulationWorld::Player> players = {player(7, at)};
        std::vector<SpotReport> far = {{spotSidewalk, at.x + 400, at.y, at.z, 0}};
        check(w.spots("", at, far, 0) == 0 && w.spotsRefused == 1, "spots: one 400 m from the player is refused");
        unsigned round = 0;
        for (int t = 0; t < 400; ++t, now += 50) {  // 20 s
            if (now % 1000 == 0) {
                std::vector<SpotReport> list;
                for (int i = 0; i < 16; ++i, ++round) {
                    const float a = float(round) * 2.39996f, r = 30.f + float(round * 7 % 51), rr = 70.f + float(round * 13 % 100);
                    list.push_back({spotSidewalk, at.x + r * std::cos(a), at.y + r * std::sin(a), at.z, 0});
                    if (i % 2 == 0) {
                        list.push_back({spotRoad, at.x + rr * std::cos(a), at.y + rr * std::sin(a), at.z, float(round * 37 % 360)});
                        list.push_back({spotKerb, at.x + rr * std::cos(a) + 4, at.y + rr * std::sin(a), at.z, 0});
                    }
                }
                w.spots("", at, list, now);
            }
            games.take(w.tick(players, now, now % 500 == 0));
            if (t % 4 == 0) games.report(w, now);
        }
        const auto peds = count(w, world::Kind::npcPed), cars = count(w, world::Kind::npcVehicle), parked = count(w, world::Kind::parkedVehicle);
        check(peds >= 20, "spots: a full sidewalk around a player standing still (" + std::to_string(peds) + ")");
        check(cars >= 8, "spots: traffic around it (" + std::to_string(cars) + ")");
        check(parked >= 4, "spots: parked cars at the kerbs (" + std::to_string(parked) + ")");
        // Every pedestrian stands clear of the others (one spot, one person).
        bool clear = true;
        for (const auto &[a, ea] : w.registry().all())
            for (const auto &[b, eb] : w.registry().all())
                if (a < b && ea.kind == world::Kind::npcPed && eb.kind == world::Kind::npcPed && world::distance(ea.sample.position, eb.sample.position) < 1.f &&
                    !ea.poseVersion && !eb.poseVersion)
                    clear = false;
        check(clear, "spots: no two new pedestrians on one spot");
        // The owner's game runs at most 30 of each class (its owned reports hold 32).
        std::size_t ownedPeds = 0, ownedCars = 0;
        for (const auto &[id, e] : w.registry().all())
            if (e.owner == 7) (world::isVehicle(e.kind) ? ownedCars : ownedPeds) += 1;
        check(ownedPeds <= 30 && ownedCars <= 30, "spots: per-class owned caps");
        check(w.suppressPeds(7), "guard: the game's own pedestrians go once the server's are drawn around the player");
    }
    // The empty-world guard: no samples (the game cannot create them, or the client sends nothing) -> the game keeps its
    // own pedestrians, whatever the server spawned; samples -> after handoverMs they go; samples stop -> they come back.
    {
        PopulationWorld w(settings(), [n = Id(900)]() mutable { return ++n; });
        Games games;
        games.answer = false;
        std::int64_t now = 0;
        const world::Vec3 at{0, 0, 0};
        std::vector<PopulationWorld::Player> players = {player(3, at, "world")};
        std::vector<SpotReport> list;
        for (int i = 0; i < 40; ++i) list.push_back({spotSidewalk, 30.f + float(i % 10) * 6.f, float(i / 10) * 8.f - 12.f, 0, 0});
        bool everOn = false;
        for (int t = 0; t < 200; ++t, now += 50) {  // 10 s, nothing reported back
            if (now % 1000 == 0) w.spots("world", at, list, now);
            games.take(w.tick(players, now, now % 500 == 0));
            everOn |= w.suppressPeds(3);
        }
        check(w.spawnedTotal > 0 && !everOn && w.pedsAround(3) == 0, "guard: spawned but never sampled -> the game keeps its own pedestrians");
        games.answer = true;
        std::int64_t onAt = 0;
        for (int t = 0; t < 200 && !onAt; ++t, now += 50) {
            if (now % 1000 == 0) w.spots("world", at, list, now);
            games.take(w.tick(players, now, now % 500 == 0));
            if (t % 4 == 0) games.report(w, now);
            if (w.suppressPeds(3)) onAt = now;
        }
        check(onAt != 0, "guard: sampled pedestrians around the player -> the server's only");
        // The player's whole game freezes for 12 s (nothing from it at all), then runs again and makes its people anew.
        games.answer = false;
        w.streetHeard(3, now);
        bool flipped = false;
        std::size_t least = 99;
        for (int t = 0; t < 240; ++t, now += 50) {
            games.take(w.tick(players, now, now % 500 == 0));
            flipped |= !w.suppressPeds(3);
            least = std::min(least, w.pedsAround(3));
        }
        check(least == 0 && !flipped, "guard: a frozen game keeps the shared street");
        for (int t = 0; t < 120; ++t, now += 50) {
            w.streetHeard(3, now);  // stands still: no movement, only its street reports
            games.answer = t >= 80;  // 4 s until they stand there again
            if (now % 1000 == 0) w.spots("world", at, list, now);
            games.take(w.tick(players, now, now % 500 == 0));
            if (t % 4 == 0) games.report(w, now);
            flipped |= !w.suppressPeds(3);
        }
        check(!flipped && w.pedsAround(3) >= 3, "guard: ...and after the freeze, while it makes its people again");
        onAt = now;
        games.answer = false;
        std::int64_t offAt = 0;
        for (int t = 0; t < 400 && !offAt; ++t, now += 50) {
            w.streetHeard(3, now);  // the game runs, but shows none of the server's people
            games.take(w.tick(players, now, now % 500 == 0));
            if (!w.suppressPeds(3)) offAt = now;
        }
        check(offAt != 0 && offAt - onAt >= 8000, "guard: the server's go silent -> the game's own come back after restoreMs");
    }
}

/// 0.2.43 world-sync fixes (two-client test 2026-12-18): recycling, spawning ahead, one area's worth for players
/// near each other, the area's own models, paints per model, a game's car budget, area model reports, footprints.
Candidate moving(SessionId s, float x, float y, float heading, float speed) {
    auto c = player(s, x, y);
    c.heading = heading, c.speed = speed;
    return c;
}
bool neededBy(const Entity &e, const std::vector<Candidate> &players, float radius, float half, float despawn) {
    for (const auto &p : players) {
        const float d = distance(p.position, e.sample.position);
        if (d <= radius) return true;
        const float bearing = float(std::atan2(e.sample.position.x - p.position.x, e.sample.position.y - p.position.y) * 180.0 / 3.14159265358979);
        if (d <= despawn && std::abs(std::remainder(bearing - p.heading, 360.f)) <= half) return true;
    }
    return false;
}
void worldSync() {
    // Recycling: a person nobody needs goes after recycleAfterMs; off (0) keeps the old rule.
    {
        auto cfg = popConfig();
        cfg.pedsPerArea = 8;
        cfg.recycleRadius = 100.f;  // beyond spawnMax (90): never spawned where it would be recycled at once
        Registry r;
        PopulationDirector d(cfg, 3);
        walkFeet(d, 0);
        for (int i = 0; i < 10; ++i) d.step(r, {player(1, 0, 0)}, 500 * i);
        const auto before = r.all().size();
        check(before == 8, "world-sync: people spawned (" + std::to_string(before) + ")");
        check(d.recycled == 0, "world-sync: nothing recycled while the player stands among its people");
        const std::vector<Candidate> east = {moving(1, 130, 0, 90, 20)};  // drove 130 m east, facing east
        std::size_t unneeded = 0;
        for (const auto &[id, e] : r.all()) unneeded += !neededBy(e, east, 100, 75, cfg.despawnRadius);
        auto st = d.step(r, east, 6000);
        check(st.destroyed.empty(), "world-sync: nothing recycled at once");
        st = d.step(r, east, 7600);
        check(st.destroyed.size() >= unneeded && unneeded > 0 && d.recycled >= unneeded, "world-sync: people behind recycled after 1.5 s (" +
                                                                                    std::to_string(st.destroyed.size()) + "/" + std::to_string(unneeded) + ")");
        for (const auto &[id, e] : r.all())
            check(neededBy(e, east, 100, 75, cfg.despawnRadius) || std::find(st.spawned.begin(), st.spawned.end(), id) != st.spawned.end(),
                  "world-sync: every person left is needed (near, or in the player's view)");
        Registry r0;
        auto off = popConfig();
        off.pedsPerArea = 8;
        PopulationDirector d0(off, 3);
        walkFeet(d0, 0);
        for (int i = 0; i < 10; ++i) d0.step(r0, {player(1, 0, 0)}, 500 * i);
        d0.step(r0, east, 6000);
        const auto st0 = d0.step(r0, east, 7600);
        check(st0.destroyed.empty() && d0.recycled == 0, "world-sync: recycleRadius 0 keeps the old rule");
        // A dead (inactive) player still sees its street: nothing recycled around it, nothing spawned for it.
        Registry r1;
        PopulationDirector d1(cfg, 3);
        walkFeet(d1, 0);
        for (int i = 0; i < 10; ++i) d1.step(r1, {player(1, 0, 0)}, 500 * i);
        const auto alive = r1.all().size();
        auto dead = player(1, 0, 0);
        dead.active = false;
        for (int i = 0; i < 6; ++i) d1.step(r1, {dead}, 6000 + 1000 * i);
        check(r1.all().size() == alive && d1.recycled == 0, "world-sync: a dead player's street stays (watchers)");
    }
    // Ahead: a fast player gets most new people in front of it.
    {
        auto cfg = popConfig();
        cfg.pedsPerArea = 40;
        cfg.spawnsPerStep = 3;
        cfg.clearance = .5f;
        Registry r;
        PopulationDirector d(cfg, 11);
        for (int x = -90; x <= 90; x += 5)
            for (int y = -90; y <= 90; y += 5) d.footprint("world", {float(x), float(y), 0}, 0);
        const std::vector<Candidate> fast = {moving(1, 0, 0, 90, 20)};
        for (int i = 0; i < 8; ++i) d.step(r, fast, 500 * i);
        std::size_t ahead = 0, all = 0;
        for (const auto &[id, e] : r.all()) {
            ++all;
            const float bearing = float(std::atan2(e.sample.position.x, e.sample.position.y) * 180.0 / 3.14159265358979);
            ahead += std::abs(std::remainder(bearing - 90.f, 360.f)) <= 60.f;
        }
        check(all >= 12 && ahead * 2 > all, "world-sync: a fast player meets its people ahead (" + std::to_string(ahead) + "/" + std::to_string(all) + ")");
    }
    // An NPC can walk clear of a crossing long before the street empties.
    // Do not let successive clients refill the same origin every half second.
    {
        auto cfg = popConfig();
        cfg.persistent = true;
        cfg.nearMin = 10; cfg.nearShare = 2; cfg.nearShareRadius = 40;
        cfg.spots = {{-20,0,0}, {-23,0,0}};
        Registry r;
        PopulationDirector d(cfg, 11);
        const auto first = d.step(r, {moving(1,0,0,90,0)}, 500);
        check(first.spawned.size()==1, "world-sync: a crossing is not a burst spawn point");
        r.destroy(first.spawned.front());
        d.forget(first.spawned.front());
        check(d.step(r,{moving(2,0,0,90,0)},1000).spawned.empty(), "world-sync: crossing cooldown shared across clients");
        auto elsewhere = moving(3,0,0,90,0);
        elsewhere.instance = "elsewhere";
        check(d.step(r,{elsewhere},1500).spawned.size()==1, "world-sync: cooldown isolated by world");
        check(d.step(r,{moving(1,0,0,90,0)},16000).spawned.size()==1, "world-sync: a vacant crossing can recover");
    }
    // A fast pass must not repopulate the near ring behind the driver.
    {
        auto cfg = popConfig();
        cfg.persistent = true;
        cfg.nearMin = 10; cfg.nearShare = 2; cfg.nearShareRadius = 40;
        cfg.spots = {{-20, 0, 0}};
        Registry r;
        PopulationDirector d(cfg, 11);
        d.step(r, {moving(1, 0, 0, 90, 30)}, 500);
        check(r.all().empty(), "world-sync: no near-share refill behind a fast driver");
        d.step(r, {moving(1, 0, 0, 90, 0)}, 1000);
        check(!r.all().empty(), "world-sync: stationary players still receive the near share");
    }
    // Two players near each other: one area's worth (their games show 32 people each, not 32 + 32).
    {
        Registry r;
        PopulationDirector d(popConfig(), 5);
        walkFeet(d, 0);
        for (int i = 0; i < 12; ++i) d.step(r, {player(1, 0, 0), player(2, 30, 0)}, 500 * i);
        check(r.all().size() == 4, "world-sync: players near each other share one area's people (" + std::to_string(r.all().size()) + ")");
    }
    // The area's own models: once the games saw learnMin of them in a cell, spawns there pick from them.
    {
        auto cfg = popConfig();
        cfg.pedsPerArea = 10;
        Registry r;
        PopulationDirector d(cfg, 9);
        walkFeet(d, 0);
        const std::set<std::uint64_t> local = {0xAAAA000000000001ull, 0xAAAA000000000002ull, 0xAAAA000000000003ull};
        for (const auto m : local)
            for (const float x : {-60.f, 60.f})
                for (const float y : {-6.f, 6.f}) d.learnModel("world", {x, y, 0}, {m, 5}, 0);
        check(d.learnedAt("world", {60, 0, 0}) == 3 && d.learnedTotal() == 12, "world-sync: area models kept per cell");
        for (int i = 0; i < 8; ++i) d.step(r, {player(1, 0, 0)}, 500 * i);
        bool allLocal = !r.all().empty();
        for (const auto &[id, e] : r.all()) allLocal = allLocal && local.count(e.model) && e.look < 5;
        check(allLocal, "world-sync: people are the area's own models, outfits valid for them");
        Registry r2;
        PopulationDirector d2(cfg, 9);
        walkFeet(d2, 0);
        d2.learnModel("world", {60, 0, 0}, {0xAAAA000000000001ull, 5}, 0);
        for (int i = 0; i < 4; ++i) d2.step(r2, {player(1, 0, 0)}, 500 * i);
        bool pool = !r2.all().empty();
        for (const auto &[id, e] : r2.all()) pool = pool && (e.model == 0x2D0764B63AE0CB7EULL || e.model == 0x2A183FEB65E84A8CULL);
        check(pool, "world-sync: fewer than learnMin area models: the configured pool");
        d.step(r, {player(1, 0, 0)}, cfg.learnKeepMs + 10000);
        check(d.learnedTotal() == 0, "world-sync: area models forgotten after learnKeepMs");
    }
    // Traffic: recycling, one area's worth, a paint kept per model, the area's own car models.
    {
        TrafficConfig cfg;
        cfg.traffic = true;
        cfg.carsPerArea = 4;
        cfg.models = {0x1111000000000001ull};
        cfg.drivers = {{0x2D0764B63AE0CB7Eull, 4}};
        cfg.spawnMin = 20;
        cfg.spawnMax = 120;
        cfg.recycleRadius = 135;  // beyond spawnMax (120)
        for (int i = 0; i < 40; ++i) cfg.roadSpots.push_back({{float(i * 6 - 120), 0, 0}, 90});
        Registry r;
        TrafficDirector d(cfg, 4);
        for (int i = 0; i < 6; ++i) d.step(r, {player(1, 0, 0), player(2, 10, 0)}, 500 * i);
        std::size_t cars = 0;
        for (const auto &[id, e] : r.all()) cars += e.kind == Kind::npcVehicle;
        check(cars == 4, "world-sync: two players near each other share one area's cars (" + std::to_string(cars) + ")");
        EntityId first = 0;
        for (const auto &[id, e] : r.all()) if (!first) first = id;
        check(d.dress(first) && d.dress(first)->look.empty() && d.reportLook(first, "FDB508CB:0000000A", r.find(first)->model),
              "world-sync: the first paint of a model is reported");
        check(d.modelLooks() == 1, "world-sync: the paint kept for its model");
        // Recycling: both players drive 300 m away facing away: every car goes after recycleAfterMs.
        const std::vector<Candidate> gone = {moving(1, 0, 200, 0, 25), moving(2, 10, 200, 0, 25)};
        d.step(r, gone, 4000);
        auto st = d.step(r, gone, 6100);
        check(st.destroyed.size() == 4 && d.recycled == 4, "world-sync: cars nobody needs recycled (" + std::to_string(st.destroyed.size()) + ")");
        for (int i = 0; i < 6; ++i) d.step(r, {player(1, 0, 0)}, 7000 + 500 * i);
        bool painted = false;
        for (const auto &[id, e] : r.all())
            if (e.kind == Kind::npcVehicle) painted = d.dress(id) && d.dress(id)->look == "FDB508CB:0000000A" && d.dress(id)->lookReported;
        check(painted, "world-sync: new cars of that model spawn in a paint the games saw (no first-read race)");
        // The area's own car models.
        cfg.models = {0x1111000000000001ull, 0x2222000000000002ull, 0x3333000000000003ull, 0x4444000000000004ull};
        cfg.recycleRadius = 0;
        Registry r2;
        TrafficDirector d2(cfg, 8);
        for (const auto m : {0x2222000000000002ull, 0x3333000000000003ull, 0x4444000000000004ull})
            for (const float x : {-60.f, 60.f}) d2.learnModel("world", {x, 0, 0}, m, 0);
        for (int i = 0; i < 6; ++i) d2.step(r2, {player(1, 0, 0)}, 500 * i);
        bool local = !r2.all().empty();
        for (const auto &[id, e] : r2.all()) local = local && e.model != 0x1111000000000001ull;
        check(local, "world-sync: cars are the area's own models");
    }
    // Parked cars counted within parkedAreaRadius.
    {
        TrafficConfig cfg;
        cfg.parked = true;
        cfg.parkedPerArea = 3;
        cfg.parkedAreaRadius = 60;
        cfg.models = {0x1111000000000001ull};
        cfg.spawnMin = 20;
        cfg.spawnMax = 150;
        for (int i = 0; i < 40; ++i) cfg.parkedSpots.push_back({{float(i * 7 - 140), 5, 0}, 90});
        Registry r;
        TrafficDirector d(cfg, 6);
        for (int i = 0; i < 20; ++i) d.step(r, {player(1, 0, 0)}, 500 * i);
        std::size_t within = 0;
        for (const auto &[id, e] : r.all()) within += distance(e.sample.position, {0, 0, 0}) <= 60.f;
        check(within == 3, "world-sync: parked cars capped within parkedAreaRadius (" + std::to_string(within) + ")");
    }
}

/// The wire side: a game's car budget, paint before the copy, area model reports, steady footprints.
/// 0.2.43 churn fix (two-client test 2026-12-18, one player at the Y Hotel door and one on its roof 72 m above).
std::size_t loadOf(const Registry &r, const Candidate &p, float radius = 150.f) {
    std::size_t n = 0;
    for (const auto &[id, e] : r.all())
        if ((e.kind == Kind::npcPed || e.kind == Kind::policePed) &&
            (e.owner == p.session || (e.instance == p.instance && distance(e.sample.position, p.position) <= radius)))
            ++n;
    return n;
}
void churn() {
    // No game is sent more people than it shows: three players (one on a roof above another, one 100 m away), the
    // Online preset's numbers. Without viewCap one of them holds far more than its 32 slots (the swapping of the test).
    const auto stacked = [](std::size_t viewCap, std::size_t &most, std::size_t &total) {
        auto cfg = popConfig();
        cfg.pedsPerArea = 30;
        cfg.areaRadius = 70;
        cfg.spawnMin = 25;
        cfg.spawnMax = 65;
        cfg.spawnsPerStep = 3;
        cfg.clearance = 1.f;
        cfg.viewCap = viewCap;
        RegistryConfig rc;
        rc.ownerRadius = 200;
        rc.maxOwnedPeds = 30;
        Registry r(rc);
        PopulationDirector d(cfg, 21);
        for (int x = -120; x <= 220; x += 3)
            for (int y = -30; y <= 30; y += 3) d.footprint("world", {float(x), float(y), 0}, 0);
        auto roof = player(2, 0, 0);
        roof.position.z = 72;
        const std::vector<Candidate> players = {player(1, 0, 0), roof, player(3, 100, 0)};
        most = 0;
        for (int i = 0; i < 40; ++i) {
            d.step(r, players, 500 * i);
            for (const auto &p : players) most = std::max(most, loadOf(r, p));
        }
        total = r.all().size();
    };
    std::size_t most = 0, total = 0;
    stacked(30, most, total);
    check(most <= 30 && total >= 30, "churn: every game holds at most viewCap people (" + std::to_string(most) + ", " +
                                         std::to_string(total) + " in all)");
    stacked(0, most, total);
    check(most > 32, "churn: without viewCap a game was sent more than its 32 slots (" + std::to_string(most) + ")");

    // Recycling on demand: a person nobody needs stays while the player's area is mostly full; it goes only for a spawn
    // the view cap blocks while the area is short.
    const auto walk = [](std::size_t viewCap, std::size_t &westLeft, std::uint64_t &recycled, std::size_t &peds) {
        auto cfg = popConfig();
        cfg.pedsPerArea = 10;
        cfg.areaRadius = 70;
        cfg.spawnMin = 25;
        cfg.spawnMax = 65;
        cfg.spawnsPerStep = 3;
        cfg.recycleRadius = 85;
        cfg.viewCap = viewCap;
        for (int i = 0; i < 4; ++i) cfg.spots.push_back({-60.f, float(i * 4 - 6), 0});     // behind the player
        for (int i = 0; i < 8; ++i) cfg.spots.push_back({60.f, float(i * 4 - 14), 0});     // ahead of it
        Registry r;
        PopulationDirector d(cfg, 5);
        auto here = moving(1, 0, 0, 90, 0);
        for (int i = 0; i < 8; ++i) d.step(r, {here}, 500 * i);
        peds = r.all().size();
        const auto standing = d.recycled;
        auto there = moving(1, 30, 0, 90, 1);  // a few steps east, facing east: the people at x = -60 are 90 m behind
        for (int i = 0; i < 20; ++i) d.step(r, {there}, 4000 + 500 * i);
        westLeft = 0;
        for (const auto &[id, e] : r.all()) westLeft += e.sample.position.x < -50.f;
        recycled = d.recycled - standing;
    };
    std::size_t westLeft = 0, peds = 0;
    std::uint64_t recycled = 0;
    walk(10, westLeft, recycled, peds);
    check(peds == 10, "churn: the area filled (" + std::to_string(peds) + ")");
    check(recycled == 2 && westLeft == 2,
          "churn: only the people whose places were wanted went; the rest stay (" + std::to_string(recycled) + " recycled, " +
              std::to_string(westLeft) + " behind)");
    walk(0, westLeft, recycled, peds);
    check(westLeft == 0 && recycled == 4, "churn: without viewCap every person nobody needs went (" + std::to_string(recycled) + ")");
}

void worldSyncWire() {
    using sixm::Id;
    using sixm::Message;
    using sixm::PopulationSettings;
    using sixm::PopulationWorld;
    PopulationSettings ps;
    ps.enabled = true;
    ps.director.models = {{0x2D0764B63AE0CB7EULL, 30}};
    ps.director.spots = {};
    ps.traffic.traffic = ps.traffic.parked = true;
    ps.traffic.carsPerArea = 8;
    ps.traffic.parkedPerArea = 6;
    ps.traffic.models = {0x65A46D35B8A9CFADull};
    ps.traffic.drivers = {{0x2D0764B63AE0CB7Eull, 4}};
    ps.traffic.spawnMin = 20;
    ps.traffic.spawnsPerStep = 2;
    for (int i = 0; i < 24; ++i) {
        const float a = float(i) * 0.2618f;
        ps.traffic.roadSpots.push_back({{40.f * std::cos(a), 40.f * std::sin(a), 0}, 0});
        ps.traffic.parkedSpots.push_back({{35.f * std::cos(a) + 2, 35.f * std::sin(a), 0}, 0});
    }
    ps.viewerCars = 5;
    ps.pedOutfits = [](std::uint64_t m) { return m == 0x13BB5F7616899F6DULL ? 7u : 0u; };
    Id next = 9000;
    PopulationWorld w(ps, [&] { return ++next; });
    auto pl = [](Id s, float x) {
        PopulationWorld::Player p;
        p.session = s, p.at = {x, 0, 0}, p.instance = "world", p.capable = true, p.active = true, p.traffic = true, p.peds = true;
        return p;
    };
    std::vector<PopulationWorld::Player> players = {pl(1, 0), pl(2, 5)};
    std::map<Id, std::map<Id, bool>> owner;
    std::map<Id, std::map<Id, Id>> grants;
    std::map<Id, std::set<Id>> cars;  // session -> vehicles it has now
    std::map<Id, std::size_t> most;
    std::int64_t now = 0;
    auto take = [&](const std::vector<PopulationWorld::Out> &outs) {
        for (const auto &o : outs) {
            const auto &m = o.record;
            if (m.kind == sixm::Kind::enter && m.hasIdentity && (m.identity.kind == sixm::entityNpcVehicle || m.identity.kind == sixm::entityParkedVehicle))
                cars[o.session].insert(m.entity);
            if (m.kind == sixm::Kind::leaveScope || m.kind == sixm::Kind::destroy) cars[o.session].erase(m.entity);
            if (m.kind == sixm::Kind::enter) {
                owner[o.session][m.entity] = m.hasOwnership && m.ownership.role == 1;
                if (m.hasOwnership) grants[o.session][m.entity] = m.ownership.grant;
            } else if (m.kind == sixm::Kind::own) {
                owner[o.session][m.entity] = m.ownership.role == 1;
                if (m.ownership.role == 1) grants[o.session][m.entity] = m.ownership.grant;
            }
        }
        for (const auto &[s, set] : cars) most[s] = std::max(most[s], set.size());
    };
    auto run = [&](int ticks) {
        for (int t = 0; t < ticks; ++t, now += 50) {
            take(w.tick(players, now, now % 500 == 0));
            if (t % 2) continue;
            for (auto &[session, book] : owner) {
                Message s{sixm::Kind::ownedSamples};
                s.session = session;
                for (auto &[entity, own] : book) {
                    if (!own) continue;
                    for (const auto &[id, e] : w.registry().all())
                        if (w.wireId(id) == entity) s.owned.push_back({entity, grants[session][entity], e.sample.position.x, e.sample.position.y, 0, 0, 0, 0, 0});
                    if (s.owned.size() >= 30) break;
                }
                if (!s.owned.empty()) w.samples(session, s, now);
            }
        }
    };
    run(200);
    std::size_t owned2 = 0;
    for (const auto &[e, own] : owner[2]) owned2 += own && cars[2].count(e);
    check(most[2] <= ps.viewerCars + owned2 && most[1] <= ps.viewerCars + 8, "world-sync wire: a game is sent at most viewerCars cars (" +
                                                                         std::to_string(most[2]) + ", owns " + std::to_string(owned2) + ")");
    std::size_t carsMade = 0;
    for (const auto &[id, e] : w.registry().all()) carsMade += isVehicle(e.kind);
    // 0.2.43 prewarm: the join is an arrival (its street fills at once), so cars over the budget are mostly never sent
    // rather than sent and taken back: either way more cars exist than a game is sent.
    check(w.carsBumped > 0 || carsMade > ps.viewerCars || w.registry().all().size() <= ps.viewerCars, "world-sync wire: cars over the budget stay out of the view (" + std::to_string(w.carsBumped) + " bumped, " + std::to_string(carsMade) + " cars, most " + std::to_string(most[1]) + "/" + std::to_string(most[2]) + ")");
    // A dead player keeps its street in view (nothing vanishes during the death camera); out of the world: cleared.
    const auto had = cars[2].size();
    players[1].active = false;
    run(20);
    check(had > 0 && cars[2].size() >= had / 2, "world-sync wire: a dead player keeps its cars in view (" + std::to_string(cars[2].size()) + "/" +
                                                    std::to_string(had) + ")");
    players[1].inWorld = false;
    run(2);
    check(cars[2].empty(), "world-sync wire: out of the world: nothing in view");
    players[1].active = players[1].inWorld = true;
    run(20);
    // Area model reports: near the player and a catalogue person / one of the traffic's models only.
    const auto learned = w.learnedPedModels();
    check(w.npcZoneModel(1, false, 0x13BB5F7616899F6DULL, 30, 0, 0) && w.learnedPedModels() == learned + 1, "world-sync wire: a catalogue person seen near the player is learned");
    check(!w.npcZoneModel(1, false, 0x1234ULL, 30, 0, 0), "world-sync wire: a person without catalogue outfits is refused");
    check(!w.npcZoneModel(1, false, 0x13BB5F7616899F6DULL, 400, 0, 0), "world-sync wire: a report far from the player is refused");
    check(w.npcZoneModel(1, true, 0x65A46D35B8A9CFADull, 10, 10, 0) && !w.npcZoneModel(1, true, 0x77ull, 10, 10, 0),
          "world-sync wire: only the traffic's car models are learned");
    check(!w.npcZoneModel(99, false, 0x13BB5F7616899F6DULL, 0, 0, 0), "world-sync wire: an unknown session is refused");
    // Footprints only where the player stood on something.
    const auto feet = w.pedSpots();
    w.observe(1, "", {500, 500, 50}, now);
    w.observe(1, "", {500, 500, 40}, now + 1000);  // falling
    check(w.pedSpots() == feet, "world-sync wire: no footprint while the height changes (falling, flying)");
    w.observe(1, "", {500, 500, 40.2f}, now + 2000);
    check(w.pedSpots() == feet + 1, "world-sync wire: a footprint once the height is steady");
}

/// 0.2.43 traffic-zero fix (two-client test 2026-12-18: server_cars=0 at the marina spawn, in every session since
/// the world-sync fix). The games find the marina's lanes and kerbs only 150-180 m out; the Online preset's ring is
/// 50-150 m (car_spawn_*_m), so no server car ever came, none drove there to teach the lanes nearer, and the street stayed
/// empty. The Online preset's numbers.
TrafficConfig onlineTraffic() {
    TrafficConfig cfg;
    cfg.traffic = cfg.parked = true;
    cfg.carsPerArea = 20;
    cfg.parkedPerArea = 12;
    cfg.spawnsPerStep = 2;
    cfg.models = {0x1111000000000001ull};
    cfg.drivers = {{0x2D0764B63AE0CB7Eull, 4}};
    cfg.spawnMin = 50;
    cfg.spawnMax = 150;
    cfg.areaRadius = 150;
    cfg.parkedAreaRadius = 90;
    cfg.recycleRadius = 165;
    cfg.despawnAfterMs = 10000;
    return cfg;
}
RegistryConfig onlineRegistry() {
    RegistryConfig c;
    c.ownerRadius = 200;  // owner_radius_m
    c.maxOwnedVehicles = 22;  // max_owned_cars
    return c;
}
/// Spots on a ring of `radius` m around the origin, from `fromDeg` to `toDeg` (bearing clockwise from +y), every `stepDeg`.
std::vector<Spot> ringSpots(float radius, float fromDeg, float toDeg, float stepDeg, float z = 0) {
    std::vector<Spot> out;
    for (float a = fromDeg; a <= toDeg + .01f; a += stepDeg) {
        const float rad = a * 3.14159265f / 180.f;
        out.push_back({{radius * std::sin(rad), radius * std::cos(rad), z}, a + 90.f});
    }
    return out;
}
struct CarCount {
    std::size_t moving{}, parked{}, beyond{};
};
CarCount carsAround(const Registry &r, Vec3 at, float radius) {
    CarCount n;
    for (const auto &[id, e] : r.all()) {
        if (e.kind != Kind::npcVehicle && e.kind != Kind::parkedVehicle) continue;
        if (distance(e.sample.position, at) > radius) ++n.beyond;
        else ++(e.kind == Kind::npcVehicle ? n.moving : n.parked);
    }
    return n;
}
void trafficZero() {
    // Both players at the marina spawn, facing north; the only lanes and kerbs the games found are east, 160-178 m out.
    const std::vector<Candidate> marina = {player(1, 0, 0), player(2, 4, 3)};
    auto cfg = onlineTraffic();
    for (const float radius : {160.f, 170.f, 178.f}) {
        for (const auto &s : ringSpots(radius, 50, 130, 8)) cfg.roadSpots.push_back(s);
        for (const auto &s : ringSpots(radius + 3, 54, 126, 12)) cfg.parkedSpots.push_back(s);
    }
    // The live bug: the ring alone (wide radius no wider than it) never makes a car there, however long.
    {
        auto old = cfg;
        old.wideRadius = old.spawnMax;
        old.wideMin = old.spawnMin;
        Registry r(onlineRegistry());
        TrafficDirector d(old, 3);
        for (int i = 0; i < 60; ++i) d.step(r, marina, 500 * i);
        const auto n = carsAround(r, {0, 0, 0}, 1000);
        check(n.moving == 0 && n.parked == 0, "traffic-zero: the ring alone leaves the marina without a car (the live bug)");
    }
    Registry r(onlineRegistry());
    TrafficDirector d(cfg, 3);
    std::size_t spawned = 0, destroyed = 0;
    for (int i = 0; i < 60; ++i) {
        const auto st = d.step(r, marina, 500 * i);
        spawned += st.spawned.size();
        destroyed += st.destroyed.size();
    }
    auto n = carsAround(r, {0, 0, 0}, 200);
    check(n.moving > 0, "traffic-zero: cars come to the marina (" + std::to_string(n.moving) + ")");
    check(n.parked == 0, "traffic-zero: no parked car beyond the ring (a game is shown parked cars within 150 m)");
    check(n.beyond == 0 && n.moving <= cfg.carsPerArea, "traffic-zero: within the owner radius and the area cap");
    check(d.wideSpawns == n.moving, "traffic-zero: counted as wide spawns");
    check(destroyed == 0 && d.recycled == 0 && spawned == n.moving + n.parked,
          "traffic-zero: beyond car_recycle_m but kept while the ring is empty (no spawn-recycle churn: " + std::to_string(destroyed) + ")");
    bool owned = true;
    for (const auto &[id, e] : r.all())
        if (e.kind == Kind::npcVehicle) owned = owned && (e.owner == 1 || e.owner == 2);
    check(owned, "traffic-zero: every car has a player to drive it");
    // The cars teach the lanes nearer (an NPC car driving): the ring has spots again, the next cars spawn there, and the
    // far ones no player needs are recycled once the ring has been full for wideKeepMs.
    for (const auto &s : ringSpots(100, 0, 350, 10)) d.learnRoad("world", s, 30000);
    const auto wideBefore = d.wideSpawns;
    for (int i = 0; i < 40; ++i) d.step(r, marina, 30000 + 500 * i);
    std::size_t ring = 0;
    for (const auto &[id, e] : r.all())
        if (e.kind == Kind::npcVehicle && distance(e.sample.position, {0, 0, 0}) <= 150.f) ++ring;
    check(ring > 0 && d.wideSpawns == wideBefore, "traffic-zero: with spots in the ring again it is used, not the wide radius");
    check(d.recycled > 0, "traffic-zero: the far cars go once the ring is no longer empty");

    // Lanes only nearer than spawnMin (30-40 m): used behind the players, never in front of them (no car appearing in view).
    {
        auto near = onlineTraffic();
        near.roadSpots = ringSpots(35, 150, 210, 15);  // south, behind both
        for (const auto &s : ringSpots(35, -30, 30, 15)) near.roadSpots.push_back(s);  // north, in view
        near.parkedSpots = ringSpots(40, 160, 200, 20);
        for (const auto &s : ringSpots(40, -20, 20, 20)) near.parkedSpots.push_back(s);
        Registry r2(onlineRegistry());
        TrafficDirector d2(near, 5);
        for (int i = 0; i < 10; ++i) d2.step(r2, {player(1, 0, 0)}, 500 * i);
        std::size_t behind = 0, ahead = 0, parkedBehind = 0, parkedAhead = 0;
        for (const auto &[id, e] : r2.all()) {
            (e.sample.position.y < 0 ? behind : ahead) += e.kind == Kind::npcVehicle;
            (e.sample.position.y < 0 ? parkedBehind : parkedAhead) += e.kind == Kind::parkedVehicle;
        }
        check(behind > 0 && ahead == 0 && parkedBehind > 0 && parkedAhead == 0,
              "traffic-zero: spots nearer than the ring only out of view (" + std::to_string(behind) + "+" + std::to_string(parkedBehind) +
                  " behind, " + std::to_string(ahead) + "+" + std::to_string(parkedAhead) + " in view)");
        // Never within wideMin of anyone, nor nearer than the ring in another player's view.
        auto close = onlineTraffic();
        close.parked = false;
        close.roadSpots = {{{0, -15, 0}, 0}, {{0, -35, 0}, 0}};
        Registry r3(onlineRegistry());
        TrafficDirector d3(close, 5);
        Candidate other = player(2, 0, -70);  // 35 m south of the second spot, facing north: it sees it
        for (int i = 0; i < 10; ++i) d3.step(r3, {player(1, 0, 0), other}, 500 * i);
        std::size_t made = 0;
        for (const auto &[id, e] : r3.all()) made += e.kind == Kind::npcVehicle;
        check(made == 0, "traffic-zero: not within wideMin of a player, nor nearer than the ring in another player's view");
    }
    // A city street (spots in the ring): the wide radius is never used.
    {
        auto city = onlineTraffic();
        city.roadSpots = ringSpots(100, 0, 350, 10);
        city.parkedSpots = ringSpots(70, 5, 355, 10);
        Registry r4(onlineRegistry());
        TrafficDirector d4(city, 9);
        for (int i = 0; i < 30; ++i) d4.step(r4, {player(1, 0, 0)}, 500 * i);
        check(d4.wideSpawns == 0 && carsAround(r4, {0, 0, 0}, 150).moving > 0, "traffic-zero: a street with spots in the ring never goes wide");
    }
    // The wire side with the Online preset's owner radius (200 m): both games at the marina are given cars to drive.
    {
        using sixm::Id;
        using sixm::PopulationSettings;
        using sixm::PopulationWorld;
        PopulationSettings ps;
        ps.enabled = true;
        ps.pedestrians = false;
        ps.director.models = {{0x2D0764B63AE0CB7EULL, 30}};
        ps.traffic = cfg;
        ps.ownerRadius = 200;
        ps.maxOwned = 64;
        ps.maxOwnedVehicles = 22;
        Id next = 9000;
        PopulationWorld w(ps, [&] { return ++next; });
        auto pl = [](Id s, float x, float y) {
            PopulationWorld::Player p;
            p.session = s, p.at = {x, y, 0}, p.instance = "", p.capable = true, p.active = true, p.traffic = true, p.peds = true;
            return p;
        };
        const std::vector<PopulationWorld::Player> players = {pl(1, 0, 0), pl(2, 4, 3)};
        std::map<Id, std::set<Id>> given;  // session -> server cars it was sent
        for (int i = 0; i < 40; ++i)
            for (const auto &o : w.tick(players, 500 * i, true))
                if (o.record.kind == sixm::Kind::enter && o.record.hasIdentity && o.record.identity.kind == sixm::entityNpcVehicle)
                    given[o.session].insert(o.record.entity);
        check(w.carsWide() > 0 && !given[1].empty() && !given[2].empty(),
              "traffic-zero wire: both games at the marina get server cars (" + std::to_string(given[1].size()) + " / " +
                  std::to_string(given[2].size()) + ")");
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// 0.2.43 teleport prewarm, no dead zone and persistence (2026-12-18). A headless world at the Online preset's
// numbers: PopulationWorld over a street grid, every owner's game walking its people (1.2 m/s, turning now and then) and
// driving its cars along their lanes, reporting at 10 Hz. Each record that takes an entity off a game's screen (destroy,
// leaveScope) is measured against that game's real player position.
struct WorldSim {
    using Id = sixm::Id;
    sixm::PopulationSettings ps;
    Id next = 9000;
    std::unique_ptr<sixm::PopulationWorld> w;
    std::vector<sixm::PopulationWorld::Player> players;
    std::map<Id, std::map<Id, Id>> grants;     // session -> entity it runs -> grant
    std::map<Id, std::set<Id>> shown;          // session -> entities its game has
    std::map<Id, Vec3> lastPos;          // wire entity -> where it was last tick
    std::map<Id, bool> isCar;
    std::map<Id, float> course;                // wire entity -> walking/driving heading (degrees)
    struct Release { Id session, entity; float d; bool destroy, car; std::int64_t ms; };
    std::vector<Release> releases;
    std::map<Id, std::vector<std::pair<Id, Vec3>>> entered;  // session -> (entity, where) of every enter
    std::map<Id, std::uint64_t> models;        // wire entity -> model (identity)
    std::set<Id> destroyedIds;
    std::int64_t now = 0;
    std::mt19937 rng{7};
    std::function<bool(Id)> steer;             // optional: the test moves this entity itself
    std::map<Id, Vec3> forced;                 // entity -> where the test puts it this tick
    bool straight{};                           // people keep walking their way (and so away) instead of milling about
    std::function<bool(Id, Id)> made;          // optional: whether `session`'s game has created `entity` yet

    static sixm::PopulationSettings online() {
        sixm::PopulationSettings s;
        s.enabled = true;
        s.ownerRadius = 200;
        s.maxOwned = 64;
        s.maxOwnedPeds = 30;
        s.maxOwnedVehicles = 22;
        s.viewerPeds = 32;
        s.viewerCars = 32;
        s.handover = true;
        auto &d = s.director;
        d.models = {{0x2D0764B63AE0CB7EULL, 30}, {0x2A183FEB65E84A8CULL, 12}};
        d.pedsPerArea = 30;
        d.spawnsPerStep = 3;
        d.spawnMin = 40, d.spawnMax = 90, d.nearMin = 10, d.nearShare = 10, d.nearShareRadius = 40;
        d.areaRadius = 100, d.recycleRadius = 110, d.viewRange = 100, d.stillHalfAngle = 100;
        d.clearance = 2.5f;
        auto &t = s.traffic;
        t.traffic = t.parked = true;
        t.carsPerArea = 20, t.parkedPerArea = 12, t.spawnsPerStep = 2;
        t.models = {0x1111000000000001ull, 0x1111000000000002ull};
        t.drivers = {{0x2D0764B63AE0CB7Eull, 4}};
        t.spawnMin = 80, t.spawnMax = 190, t.nearMin = 20, t.nearShare = 4, t.nearShareRadius = 60;
        t.areaRadius = 190, t.parkedAreaRadius = 160, t.recycleRadius = 215, t.viewRange = 200, t.stillHalfAngle = 90;
        s.persistent = true;
        s.maxKeptPeds = 10000, s.maxKeptCars = 4000;
        s.crowdKeep = 0;  // these scenarios check persistence; the crowd trim (0.2.43.1) is off
        s.fillPedsM = 400, s.fillCarsM = 500;
        s.pedViewM = 110;
        s.seed = 11;
        return s;
    }
    /// Streets every `block` m in x and y within `half` m of (cx, cy): pavement every 8 m on both sides, a lane each way
    /// every 18 m, kerbs every 12 m.
    void streets(float cx, float cy, float half, float block = 100.f) {
        for (float a = -half; a <= half + .1f; a += block)
            for (float b = -half; b <= half + .1f; b += 8.f) {
                for (const float side : {-8.f, 8.f}) {
                    ps.director.spots.push_back({cx + b, cy + a + side, 0});
                    ps.director.spots.push_back({cx + a + side, cy + b, 0});
                }
                if (std::fmod(b + half, 18.f) < 8.f) {
                    ps.traffic.roadSpots.push_back({{cx + b, cy + a - 2, 0}, 90});
                    ps.traffic.roadSpots.push_back({{cx + b, cy + a + 2, 0}, -90});
                    ps.traffic.roadSpots.push_back({{cx + a + 2, cy + b, 0}, 0});
                    ps.traffic.roadSpots.push_back({{cx + a - 2, cy + b, 0}, 180});
                }
                if (std::fmod(b + half, 24.f) < 8.f) {
                    ps.traffic.parkedSpots.push_back({{cx + b, cy + a + 5, 0}, 90});
                    ps.traffic.parkedSpots.push_back({{cx + a - 5, cy + b, 0}, 0});
                }
            }
    }
    /// One street along y = `y` from x0 to x1: pavement both sides every 8 m, a lane each way every 18 m, kerbs every 24 m.
    void avenue(float x0, float x1, float y) {
        for (float x = x0; x <= x1; x += 8.f) {
            ps.director.spots.push_back({x, y - 8, 0});
            ps.director.spots.push_back({x, y + 8, 0});
            if (std::fmod(x - x0, 18.f) < 8.f) {
                ps.traffic.roadSpots.push_back({{x, y - 2, 0}, 90});
                ps.traffic.roadSpots.push_back({{x, y + 2, 0}, -90});
            }
            if (std::fmod(x - x0, 24.f) < 8.f) ps.traffic.parkedSpots.push_back({{x, y + 5, 0}, 90});
        }
    }
    void start() { w = std::make_unique<sixm::PopulationWorld>(ps, [this] { return ++next; }); }
    void add(Id s, float x, float y, float heading = 0) {
        sixm::PopulationWorld::Player p;
        p.session = s, p.at = {x, y, 0}, p.heading = heading, p.instance = "", p.capable = true, p.active = true;
        p.traffic = p.peds = p.handover = true;
        players.push_back(p);
    }
    sixm::PopulationWorld::Player &pl(Id s) {
        for (auto &p : players)
            if (p.session == s) return p;
        return players.front();
    }
    Vec3 posOf(Id wire) const {
        for (const auto &[id, e] : w->registry().all())
            if (w->wireId(id) == wire) return e.sample.position;
        return {NAN, NAN, NAN};
    }
    std::vector<double> populationMs;
    int dumped = 0;
    double serverSeconds = 0;               // time spent in PopulationWorld::tick and samples
    std::map<std::string, std::size_t> serverReasons;  // the server's own near-release reasons
    void tick() {
        const bool step = now % 500 == 0;
        const auto t0 = std::chrono::steady_clock::now();
        const auto outs = w->tick(players, now, step);
        populationMs.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count());
        serverSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        for (const auto &n : w->nearReleases) ++serverReasons[std::string(n.car ? "car " : "ped ") + n.reason];
        w->nearReleases.clear();
        for (const auto &o : outs) {
            const auto &m = o.record;
            const Id s = o.session;
            if (m.kind == sixm::Kind::enter) {
                shown[s].insert(m.entity);
                entered[s].push_back({m.entity, {m.position.x, m.position.y, m.position.z}});
                if (m.hasIdentity) {
                    models[m.entity] = m.identity.model;
                    isCar[m.entity] = m.identity.kind == sixm::entityNpcVehicle || m.identity.kind == sixm::entityParkedVehicle;
                    if (!course.count(m.entity)) course[m.entity] = m.position.heading;
                }
                if (m.hasOwnership && m.ownership.role == 1) grants[s][m.entity] = m.ownership.grant;
            } else if (m.kind == sixm::Kind::own) {
                if (m.ownership.role == 1) {
                    grants[s][m.entity] = m.ownership.grant;
                    for (const auto &[id, e] : w->registry().all())  // it drives on the way it was going
                        if (w->wireId(id) == m.entity) { course[m.entity] = e.sample.heading; break; }
                } else grants[s].erase(m.entity);
            } else if (m.kind == sixm::Kind::leaveScope || m.kind == sixm::Kind::destroy) {
                if (m.kind == sixm::Kind::destroy) destroyedIds.insert(m.entity);
                shown[s].erase(m.entity);
                grants[s].erase(m.entity);
                const auto at = lastPos.find(m.entity);
                const auto &me = pl(s).at;
                if (at != lastPos.end()) {
                    releases.push_back({s, m.entity, distance(at->second, me), m.kind == sixm::Kind::destroy, isCar[m.entity], now});
                    if (releases.back().d <= 80 && std::getenv("SIXM_DUMP") && !dumped++) {
                        std::size_t k[16] = {}, dorm[16] = {}, mine[16] = {};
                        for (const auto &[id, e] : w->registry().all())
                            if (distance(e.sample.position, me) <= 110) ++k[int(e.kind)], dorm[int(e.kind)] += !e.owner, mine[int(e.kind)] += e.owner == s;
                        std::printf("dump t=%lld session %llu: within 110 m: npcPed %zu (dormant %zu, own %zu), npcCar %zu (dormant %zu, own %zu), parked %zu (own %zu), shown %zu\n",
                                    (long long)now, (unsigned long long)s, k[int(Kind::npcPed)], dorm[int(Kind::npcPed)], mine[int(Kind::npcPed)],
                                    k[int(Kind::npcVehicle)], dorm[int(Kind::npcVehicle)], mine[int(Kind::npcVehicle)], k[int(Kind::parkedVehicle)],
                                    mine[int(Kind::parkedVehicle)], shown[s].size());
                    }
                }
            }
        }
        if (now % 100 == 0) samples(0.1f);
        lastPos.clear();
        for (const auto &[id, e] : w->registry().all()) lastPos[w->wireId(id)] = e.sample.position;
        now += 50;
    }
    void samples(float dt) {
        std::uniform_real_distribution<float> turn(-25.f, 25.f), chance(0.f, 1.f);
        std::map<Id, const Entity *> byWire;
        for (const auto &[id, x] : w->registry().all()) byWire[w->wireId(id)] = &x;
        for (auto &[session, book] : grants) {
            sixm::Message m{sixm::Kind::ownedSamples};
            m.session = session;
            for (auto &[entity, grant] : book) {
                const auto found = byWire.find(entity);
                if (found == byWire.end()) continue;
                if (made && !made(session, entity)) continue;  // nothing to report before its game has it
                Vec3 at = found->second->sample.position;
                float &h = course[entity];
                const bool car = isCar[entity];
                float speed = car ? 10.f : 1.2f;
                if (car) {
                    if (found->second->kind == Kind::parkedVehicle) speed = 0;
                } else if (!straight && chance(rng) < .02f) {
                    h += turn(rng) * 4;
                }
                Vec3 v{speed * std::sin(h * 3.14159265f / 180.f), speed * std::cos(h * 3.14159265f / 180.f), 0};
                if (auto f = forced.find(entity); f != forced.end()) {
                    v = {(f->second.x - at.x) / dt, (f->second.y - at.y) / dt, 0};
                    at = f->second;
                } else {
                    at.x += v.x * dt, at.y += v.y * dt;
                }
                m.owned.push_back({entity, grant, at.x, at.y, at.z, h, v.x, v.y, v.z});
                if (m.owned.size() >= 30) {
                    const auto t0 = std::chrono::steady_clock::now();
                    w->samples(session, m, now);
                    serverSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                    m.owned.clear();
                }
            }
            if (!m.owned.empty()) {
                const auto t0 = std::chrono::steady_clock::now();
                w->samples(session, m, now);
                serverSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            }
        }
        forced.clear();
    }
    void run(std::int64_t ms, const std::function<void()> &each = {}) {
        const auto until = now + ms;
        while (now < until) {
            if (each) each();
            tick();
        }
    }
    /// Server people / moving cars of `kind` within [from, to) m of `at`.
    std::size_t around(Kind kind, Vec3 at, float from, float to) const {
        std::size_t n = 0;
        for (const auto &[id, e] : w->registry().all()) {
            if (e.kind != kind) continue;
            const float d = distance(e.sample.position, at);
            n += d >= from && d < to;
        }
        return n;
    }
    std::size_t releasesWithin(float m, std::int64_t since = 0) const {
        std::size_t n = 0;
        for (const auto &r : releases) n += r.d <= m && r.ms >= since;
        return n;
    }
    std::string worst(float m, std::int64_t since = 0) const {
        std::string why;
        for (const auto &[k, n] : serverReasons) why += " [" + k + ": " + std::to_string(n) + "]";
        for (const auto &r : releases)
            if (r.d <= m && r.ms >= since)
                return " (first: entity " + std::to_string(r.entity) + (r.car ? " car" : " ped") + (r.destroy ? " destroyed" : " left") + " at " +
                       std::to_string(int(r.d)) + " m, t=" + std::to_string(r.ms / 1000) + " s)" + why;
        return why;
    }
};

/// One game's car creation as traffic_host.inl does it: ground streamed about 150 m out, two in flight, 300 ms apart,
/// 350 ms each, own cars first, then the nearest, and the camera rule. Without it the simulator takes every car a game
/// is sent as shown, which hid that the road ahead of a driver stayed empty.
struct GameCars {
    using Id = sixm::Id;
    bool anyDistance{};  ///< the rule before: nothing on screen, however far
    static constexpr float groundM = 150.f, halfViewDeg = 35.f;
    std::set<Id> live;
    std::map<Id, std::int64_t> flying, retry, since;
    std::int64_t nextSubmit{};
    static bool onScreen(Vec3 me, float heading, Vec3 at) {
        const float bearing = float(std::atan2(at.x - me.x, at.y - me.y) * 180.0 / 3.14159265358979);
        return std::abs(std::remainder(bearing - heading, 360.f)) <= halfViewDeg;
    }
    void step(const WorldSim &sim, Id session, Vec3 me, float heading, float speed = 0) {
        namespace traffic = sixm::larp::traffic;
        const auto shown = sim.shown.find(session);
        if (shown == sim.shown.end()) return;
        const auto gone = [&](Id id) { return !shown->second.count(id); };
        std::erase_if(live, gone);
        std::erase_if(flying, [&](const auto &f) {
            if (gone(f.first)) return true;
            if (sim.now < f.second) return false;
            live.insert(f.first);
            return true;
        });
        std::erase_if(since, [&](const auto &f) { return gone(f.first); });
        const auto book = sim.grants.find(session);
        std::vector<std::pair<float, Id>> todo;
        for (const auto id : shown->second) {
            const auto car = sim.isCar.find(id);
            const auto at = sim.lastPos.find(id);
            if (car == sim.isCar.end() || !car->second || at == sim.lastPos.end() || live.count(id) || flying.count(id)) continue;
            if (const auto r = retry.find(id); r != retry.end() && sim.now < r->second) continue;
            todo.push_back({distance(me, at->second) - (book != sim.grants.end() && book->second.count(id) ? 1e6f : 0.f), id});
        }
        std::sort(todo.begin(), todo.end());
        for (std::size_t i = 0; i < todo.size() && i < 3 && flying.size() < 2; ++i) {
            const Id id = todo[i].second;
            const Vec3 at = sim.lastPos.at(id);
            const float d = distance(me, at);
            const bool seen = onScreen(me, heading, at);
            const auto first = seen ? since.try_emplace(id, sim.now).first->second : sim.now;
            if (anyDistance ? seen : traffic::deferVisible(seen, d, std::uint64_t(sim.now - first), false, speed)) { retry[id] = sim.now + 750; continue; }
            if (d > groundM) { retry[id] = sim.now + traffic::streamRetryMs({at.x, at.y, at.z, 0}, {me.x, me.y, me.z, 0}); continue; }
            if (!traffic::paced(std::uint64_t(sim.now), std::uint64_t(nextSubmit), false, true)) break;
            nextSubmit = sim.now + 300;
            flying[id] = sim.now + 350;
            break;
        }
    }
};
struct RoadView {
    double ahead{};     ///< moving cars created and in front within 200 m, on average
    double empty{};     ///< share of the time with none
    double stuck{};     ///< moving cars within 200 m given to a game that has not created them (they stand), on average
    std::size_t leases{};  ///< cars taken back because the game never created them
    double world{}, sent{}, budget{};  ///< in front within 150 m: in the world, sent to the game; cars sent in all
};
/// A player drives a street grid at `mps` for two minutes.
RoadView driveAndLook(float mps, bool oldRule, float grantRadius) {
    using sixm::Id;
    WorldSim sim;
    sim.ps = WorldSim::online();
    sim.ps.carGrantM = grantRadius;
    if (grantRadius <= 0.f) sim.ps.traffic.aheadShare = 0;  // as 0.2.45
    sim.streets(1500, 0, 1700);
    sim.start();
    sim.add(1, 0, 0, 90);
    GameCars game{oldRule};
    sim.made = [&](Id, Id id) { return !sim.isCar[id] || game.live.count(id) != 0; };
    const auto each = [&](float speed) {
        auto &p = sim.pl(1);
        p.at.x += speed * .05f, p.speed = speed, p.onFoot = speed < 1.f;
        game.step(sim, 1, p.at, p.heading, speed);
    };
    sim.run(20000, [&] { each(0.f); });
    RoadView v;
    std::size_t n = 0;
    const auto before = sim.w->changesByReason[std::size_t(OwnerReason::lease)];
    sim.run(120000, [&] {
        each(mps);
        if (sim.now % 500) return;
        const auto &p = sim.pl(1);
        std::size_t ahead = 0, stuck = 0;
        for (const auto &[id, e] : sim.w->registry().all()) {
            const float d = distance(e.sample.position, p.at);
            if (e.kind != Kind::npcVehicle || d > 200.f) continue;
            const Id wire = sim.w->wireId(id);
            const bool front = GameCars::onScreen(p.at, p.heading, e.sample.position);
            ahead += game.live.count(wire) && front;
            v.world += front && d <= 150.f, v.sent += front && d <= 150.f && sim.shown[1].count(wire);
            stuck += e.owner == 1 && !e.sampled;
        }
        for (const auto id : sim.shown[1]) v.budget += sim.isCar[id];
        ++n, v.ahead += double(ahead), v.empty += ahead == 0, v.stuck += double(stuck);
    });
    v.ahead /= double(n), v.empty = 100 * v.empty / double(n), v.stuck /= double(n);
    v.world /= double(n), v.sent /= double(n), v.budget /= double(n);
    v.leases = sim.w->changesByReason[std::size_t(OwnerReason::lease)] - before;
    return v;
}
void roadAhead() {
    for (const float mps : {0.f, 12.f, 25.f, 40.f}) {
        const auto was = driveAndLook(mps, true, 0.f), server = driveAndLook(mps, true, 140.f), is = driveAndLook(mps, false, 140.f);
        for (const auto &[name, v] : {std::pair{"before", was}, {"server only", server}, {"server + game", is}})
            std::printf("road-ahead %2.0f m/s %-13s cars in front %.1f, none %.0f%% of the time, standing %.1f, given back %zu; within 150 m in front: world %.1f sent %.1f; cars sent %.1f\n",
                        mps, name, v.ahead, v.empty, v.stuck, v.leases, v.world, v.sent, v.budget);
        const auto speed = std::to_string(int(mps)) + " m/s";
        if (mps == 12.f || mps == 25.f) {
            check(was.empty > 40, "road-ahead: the old rules leave the road ahead empty at " + speed + " (the check catches it)");
            check(is.empty <= 5 && is.ahead >= 2, "road-ahead: cars in front at " + speed);
        }
        check(is.empty <= std::max(was.empty, 1.) && is.stuck < was.stuck && is.leases == 0, "road-ahead: nothing given to a game that cannot create it, " + speed);
    }
}
/// A player who stays put keeps a street with traffic: cars the server drives queued up from the edge of the world it keeps
/// going back to the player's own street, filled its count, and after 7 minutes nothing drove there any more.
void streetStays() {
    using sixm::Id;
    WorldSim sim;
    sim.ps = WorldSim::online();
    sim.streets(0, 0, 1700);
    sim.start();
    sim.add(1, 0, 0, 90);
    GameCars game{false};
    sim.made = [&](Id, Id id) { return !sim.isCar[id] || game.live.count(id) != 0; };
    std::size_t least = 999;
    for (int minute = 1; minute <= 15; ++minute) {
        std::size_t looks = 0, sum = 0, standing = 0;
        sim.run(60000, [&] {
            game.step(sim, 1, sim.pl(1).at, 90);
            if (sim.now % 1000) return;
            ++looks;
            standing = 0;
            for (const auto &[id, e] : sim.w->registry().all()) {
                const float d = distance(e.sample.position, sim.pl(1).at);
                if (e.kind != Kind::npcVehicle) continue;
                sum += d < 120.f;
                standing += d < 260.f && !e.owner && !e.sample.velocity.x && !e.sample.velocity.y;
            }
        });
        const auto mean = sum / std::max<std::size_t>(1, looks);
        if (minute > 1) least = std::min(least, mean);
        if (minute % 3 == 0) std::printf("  minute %2d: %zu cars within 120 m, %zu standing out to 260 m, %zu entities, %llu stuck ones moved on\n", minute, mean, standing,
                                         sim.w->registry().all().size(), (unsigned long long)sim.w->strandedCars);
    }
    check(least >= 8, "street-stays: a player standing still keeps traffic (least minute " + std::to_string(least) + " cars within 120 m)");
}
/// Cars the server drives: past a parked car and never onto it, no turning to and fro at the end of a one-way street, and
/// no queue behind one that reached the edge of the world the server keeps going.
void motionLanes() {
    const auto place = [](float x, float y, float heading = 0) { Sample s; s.position = {x, y, 0}; s.heading = heading; return s; };
    const auto watcher = [](float x) { Candidate c; c.session = 1; c.position = {x, 0, 0}; c.instance = "world"; return c; };
    const auto none = [](const Entity &) { return false; };
    const auto ten = [](const Entity &) { return 10.f; };
    for (float where = 95; where < 106; where += 1) {
        Registry r; WorldMotion m; m.setKeepOut(0, 0); m.setActiveRadius(1e6f);
        for (int y = 0; y <= 400; y += 18) m.lanes.add("world", {0, float(y), 0}, 0);
        r.create(Kind::parkedVehicle, Policy::parked, 1, 0, place(1.5f, where), "world", 0, 0);
        const auto car = r.create(Kind::npcVehicle, Policy::nearest, 1, 0, place(0, 20), "world", 0, 0);
        float nearest = 1e9f;
        for (std::int64_t ms = 1000; ms <= 40000; ms += 1000) {
            m.step(r, {watcher(5000)}, 1.f, ms, none, ten);
            const auto p = r.find(car)->sample.position;
            nearest = std::min(nearest, std::hypot(p.x - 1.5f, p.y - where));
        }
        check(r.find(car)->sample.position.y > 200, "motion-lanes: a parked car by the lane does not hold the street");
        check(nearest >= 4.4f, "motion-lanes: never stands in the parked car (" + std::to_string(nearest) + " m)");
    }
    {
        Registry r; WorldMotion m; m.setKeepOut(0, 0); m.setActiveRadius(1e6f);
        for (int y = 0; y <= 180; y += 18) m.lanes.add("world", {0, float(y), 0}, 0);
        const auto car = r.create(Kind::npcVehicle, Policy::nearest, 1, 0, place(0, 100), "world", 0, 0);
        EntityId second{};
        int reversals = 0; float last = 0; bool stranded = false, early = false;
        for (std::int64_t ms = 1000; ms <= 90000; ms += 1000) {
            if (ms == 60000) second = r.create(Kind::npcVehicle, Policy::nearest, 1, 0, place(0, 100), "world", 0, 0);
            m.step(r, {watcher(5000)}, 1.f, ms, none, ten);
            const float h = r.find(car)->sample.heading;
            reversals += ms > 1000 && std::abs(std::remainder(h - last, 360.f)) > 150;
            last = h;
            for (const auto id : m.takeStranded()) stranded |= id == car, early |= ms < 60000 || id == second;
        }
        check(reversals == 0, "motion-lanes: no turning to and fro where a one-way street ends");
        check(!early, "motion-lanes: one that holds nobody up stays in the world");
        check(stranded, "motion-lanes: reported as stranded once another waits behind it");
        const auto near = watcher(100);
        m.lanes.clear();
        check(!m.moveOn(r, car, {watcher(5000)}, 300.f, 91000), "motion-lanes: with no other lane it stays");
        for (int y = 0; y <= 180; y += 18) m.lanes.add("world", {600, float(y), 0}, 0);
        check(!m.moveOn(r, car, {near}, 300.f, 91000), "motion-lanes: never moved near a player");
        check(m.moveOn(r, car, {watcher(5000)}, 300.f, 91000) && r.find(car) && r.find(car)->sample.position.x == 600.f,
              "motion-lanes: else the same car goes on in another street");
    }
    for (const bool twoWay : {false, true}) {
        Registry r; WorldMotion m; m.setKeepOut(0, 0); m.setActiveRadius(300.f);
        for (int y = 0; y <= 600; y += 18) {
            m.lanes.add("world", {0, float(y), 0}, 0);
            if (twoWay) m.lanes.add("world", {-4, float(y), 0}, 180);
        }
        std::vector<EntityId> cars;
        std::size_t back = 0, queuedSum = 0, looks = 0;
        std::map<EntityId, float> drove;
        std::map<EntityId, Vec3> was;
        for (std::int64_t ms = 1000; ms <= 600000; ms += 1000) {
            if (ms % 5000 == 0 && cars.size() < 40) cars.push_back(r.create(Kind::npcVehicle, Policy::nearest, 1, 0, place(0, 170), "world", 0, 0));
            m.step(r, {watcher(0)}, 1.f, ms, none, ten);
            std::size_t queued = 0;
            for (const auto id : cars) {
                const auto &s = r.find(id)->sample;
                queued += s.position.x > -2.f && s.position.y > 175 && s.position.y < 280 && !s.velocity.x && !s.velocity.y;
                back += twoWay && s.position.y < 100;
            }
            if (ms <= 300000) continue;
            ++looks, queuedSum += queued;
            for (const auto id : cars) {
                const auto at = r.find(id)->sample.position;
                if (was.count(id)) drove[id] += distance(at, was[id]);
                was[id] = at;
            }
        }
        float least = 1e9f;
        for (const auto &[id, m] : drove) least = std::min(least, m);
        std::printf("  edge of the active world, %s street, minutes 5 to 10: %.1f waiting before it, the slowest car drove %.0f m\n", twoWay ? "two-way" : "one-way",
                    double(queuedSum) / double(looks), least);
        check(double(queuedSum) / double(looks) <= 3, "motion-lanes: no queue grows back from the edge");
        check(!twoWay || least > 200, "motion-lanes: with a lane back every car keeps going");
        check(!twoWay || back > 0, "motion-lanes: with a lane back they turn round there");
    }
}

/// No dead zone: a player standing still for 5 minutes keeps people within 0-40 m and cars passing within 0-60 m, and
/// nothing within 80 m of it is ever taken off its screen. The old ring (no nearMin, no near share) leaves the near
/// street empty: the same check fails on it.
std::pair<std::size_t, std::size_t> stillFor5(bool oldRing, std::size_t &nearReleases, std::string &why, std::size_t &minCars) {
    WorldSim sim;
    sim.ps = WorldSim::online();
    if (oldRing) {
        sim.ps.director.nearMin = 0, sim.ps.director.nearShare = 0;
        sim.ps.traffic.nearMin = 0, sim.ps.traffic.nearShare = 0;
        sim.ps.stillMs = 0;  // 0.2.46: nor cars that drive in past a player who stands still
    }
    sim.streets(0, 0, 400);
    sim.start();
    sim.add(1, 3, 3, 45);
    sim.run(30000);  // the street fills
    std::size_t minPeds = 1000, minNear = 1000;
    minCars = 1000;
    const auto t0 = sim.now;
    sim.run(300000, [&] {
        if (sim.now % 1000) return;
        minPeds = std::min(minPeds, sim.around(Kind::npcPed, {3, 3, 0}, 0, 40));
        minNear = std::min(minNear, sim.around(Kind::npcPed, {3, 3, 0}, 0, 80));
        minCars = std::min(minCars, sim.around(Kind::npcVehicle, {3, 3, 0}, 0, 60) + sim.around(Kind::parkedVehicle, {3, 3, 0}, 0, 60) * 0);
    });
    nearReleases = sim.releasesWithin(80, t0);
    why = sim.worst(80, t0);
    return {minPeds, minNear};
}
void deadZone() {
    using sixm::Id;
    std::size_t near = 0, minCars = 0;
    std::string why;
    if (!std::getenv("SIXM_SKIP_STILL")) {
    const auto [peds40, peds80] = stillFor5(false, near, why, minCars);
    check(peds40 > 0, "dead-zone: a still player always has people within 40 m for 5 minutes (min " + std::to_string(peds40) + ")");
    check(minCars > 0, "dead-zone: cars always pass within 60 m of a still player (min " + std::to_string(minCars) + ")");
    check(near == 0, "dead-zone: nothing within 80 m of a still player taken off its screen in 5 minutes (" + std::to_string(near) + why + ")");
    std::size_t nearOld = 0, carsOld = 0;
    std::string whyOld;
    const auto [old40, old80] = stillFor5(true, nearOld, whyOld, carsOld);
    check(carsOld == 0, "dead-zone: the old ring (no near spawns out of view) leaves the street around a still player without cars at "
                        "times: the check catches it (min " + std::to_string(carsOld) + ")");
    std::printf("dead-zone: still 5 min: people within 40 m min %zu (old ring %zu), within 80 m min %zu, cars within 60 m min %zu (old %zu), "
                "near releases %zu\n", peds40, old40, peds80, minCars, carsOld, near);
    }

    // Driving fast (25 m/s east along a street, 2 minutes): there are always cars ahead and nothing near goes.
    {
        WorldSim sim;
        sim.ps = WorldSim::online();
        sim.streets(1500, 0, 1700);
        sim.start();
        sim.add(1, 0, 0, 90);
        sim.run(20000);
        std::size_t minAhead = 1000;
        const auto t0 = sim.now;
        sim.run(120000, [&] {
            auto &p = sim.pl(1);
            p.at.x += 25.f * .05f;
            p.speed = 25.f;
            p.onFoot = false;
            if (sim.now % 1000) return;
            std::size_t ahead = 0;
            for (const auto &[id, e] : sim.w->registry().all())
                if (e.kind == Kind::npcVehicle && e.sample.position.x > p.at.x && e.sample.position.x - p.at.x < 220 &&
                    std::abs(e.sample.position.y - p.at.y) < 120)
                    ++ahead;
            minAhead = std::min(minAhead, ahead);
        });
        check(minAhead > 0, "dead-zone: driving at 25 m/s there are always cars ahead (min " + std::to_string(minAhead) + ")");
        check(sim.releasesWithin(80, t0) == 0, "dead-zone: driving, nothing within 80 m taken off the screen" + sim.worst(80, t0));
        std::printf("dead-zone: driving 25 m/s 2 min: cars ahead min %zu, near releases %zu\n", minAhead, sim.releasesWithin(80, t0));
    }
    // Two players together, then one walks 400 m away and back: no release near either.
    {
        WorldSim sim;
        sim.ps = WorldSim::online();
        sim.streets(0, 0, 600);
        sim.start();
        sim.add(1, 0, 0, 0);
        sim.add(2, 4, 0, 180);
        sim.run(60000);
        const auto t0 = sim.now;
        sim.run(80000, [&] {
            auto &p = sim.pl(2);
            p.at.x += 5.f * .05f, p.speed = 5, p.heading = 90;
        });  // 400 m east
        sim.run(30000);
        const auto apart = sim.releasesWithin(80, t0);
        const auto t1 = sim.now;
        sim.run(80000, [&] {
            auto &p = sim.pl(2);
            p.at.x -= 5.f * .05f, p.speed = 5, p.heading = -90;
        });
        sim.run(30000);
        check(apart == 0, "dead-zone: two players together and apart, no release within 80 m of either" + sim.worst(80, t0));
        // Walking back into the other player's full street, two streets' people meet: each game keeps its 32 nearest, the
        // farthest of the rest leave its view (never one within 60 m).
        check(sim.releasesWithin(60, t1) == 0, "dead-zone: two crowds meeting, nobody within 60 m leaves either view" + sim.worst(60, t1));
        float nearest = 1e9f;
        for (const auto &r : sim.releases)
            if (r.ms >= t0) nearest = std::min(nearest, r.d);
        std::printf("dead-zone: two players apart: near releases %zu; walking back into the other's street: %zu within 80 m (nearest %.0f m)\n",
                    apart, sim.releasesWithin(80, t1), nearest);
    }
    // 64 players spread out (8 x 8, 600 m apart), 2 minutes: no near release, everyone has people around, caps kept.
    if (!std::getenv("SIXM_SKIP_64")) {
        WorldSim sim;
        sim.ps = WorldSim::online();
        for (int i = 0; i < 8; ++i)
            for (int j = 0; j < 8; ++j) sim.streets(600.f * i, 600.f * j, 120, 60);
        sim.start();
        for (int i = 0; i < 64; ++i) sim.add(Id(i + 1), 600.f * float(i / 8) + 3, 600.f * float(i % 8) + 3, float(i * 37 % 360));
        const auto started = std::chrono::steady_clock::now();
        sim.run(120000);
        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        std::size_t emptiest = 1000;
        for (const auto &p : sim.players) emptiest = std::min(emptiest, sim.around(Kind::npcPed, p.at, 0, 90));
        check(sim.releasesWithin(80) == 0, "dead-zone: 64 players spread out, no release within 80 m" + sim.worst(80));
        check(emptiest >= 10, "dead-zone: 64 players spread out, everyone has people around (least " + std::to_string(emptiest) + ")");
        check(sim.w->registry().all().size() <= sim.ps.maxKeptPeds + sim.ps.maxKeptCars, "dead-zone: 64 players within the kept caps");
        check(sim.serverSeconds < 60.0, "dead-zone: 64 players, the server's population work keeps up (" + std::to_string(sim.serverSeconds) + " s for 120 s)");
        std::sort(sim.populationMs.begin(), sim.populationMs.end());
        std::printf("64 spread population only p99 %.2f ms, max %.2f ms\n",
                    sim.populationMs.at((sim.populationMs.size()*99-1)/100), sim.populationMs.back());
        std::printf("dead-zone: 64 players 2 min: least people within 90 m %zu, entities %zu, near releases %zu, server work %.1f s for 120 s "
                    "simulated (whole test %.1f s)\n", emptiest, sim.w->registry().all().size(), sim.releasesWithin(80), sim.serverSeconds, secs);
    }
}

/// Teleport prewarm: the destination's people and cars exist (and are sent to the player's game) before the player's
/// position gets there; the origin's are handed to the player still there (nothing vanishes for it) and the area the
/// arriving player left is not filled again behind it; an old client (no prewarm) gets a fast fill too, with every view
/// rule; no churn.
void prewarm() {
    using sixm::Id;
    WorldSim sim;
    sim.ps = WorldSim::online();
    sim.streets(0, 0, 300);
    sim.streets(2000, 2000, 300);
    sim.start();
    sim.add(1, 0, 0, 0);
    sim.add(2, 10, 0, 0);  // stays at the origin
    sim.run(40000);
    const auto originPeds = sim.around(Kind::npcPed, {0, 0, 0}, 0, 90);
    const auto beforeIds = [&] {
        std::set<EntityId> s;
        for (const auto &[id, e] : sim.w->registry().all())
            if (distance(e.sample.position, {0, 0, 0}) < 150) s.insert(id);
        return s;
    }();
    // The game says where it is about to put the player (prewarm); its avatar is still at the origin.
    check(sim.w->arrive(1, "", {2000, 2000, 0}, 0, true, sim.now), "prewarm: a new arrival begins");
    check(!sim.w->arrive(1, "", {2010, 2005, 0}, 0, true, sim.now), "prewarm: the same arrival again only keeps it");
    const auto t0 = sim.now;
    sim.run(2000);  // 2 s: the avatar has not moved yet
    const auto there = sim.around(Kind::npcPed, {2000, 2000, 0}, 0, 90), carsThere = sim.around(Kind::npcVehicle, {2000, 2000, 0}, 0, 200);
    std::size_t sentThere = 0, nearThere = 0;
    for (const auto e : sim.shown[1]) {
        const auto at = sim.posOf(e);
        if (std::isfinite(at.x) && distance(at, {2000, 2000, 0}) < 150) ++sentThere;
        if (std::isfinite(at.x) && distance(at, {2000, 2000, 0}) < 25) ++nearThere;
    }
    check(there >= 20 && carsThere >= 6, "prewarm: within 2 s the destination has its people and cars before the player is there (" +
                                             std::to_string(there) + " people, " + std::to_string(carsThere) + " cars)");
    check(sentThere >= 20, "prewarm: the arriving game was sent them already (" + std::to_string(sentThere) + ")");
    check(nearThere > 0, "prewarm: behind the dark screen near spots are filled too (" + std::to_string(nearThere) + " within 25 m)");
    // Origin: player 2 still there sees nothing vanish; the origin's people stay.
    check(sim.releasesWithin(80, t0) == 0 || [&] {
              for (const auto &r : sim.releases)
                  if (r.ms >= t0 && r.d <= 80 && r.session == 2) return false;
              return true;
          }(), "prewarm: the player left at the origin loses nothing near it" + sim.worst(80, t0));
    std::size_t kept = 0;
    for (const auto id : beforeIds) kept += sim.w->registry().find(id) != nullptr;
    check(kept == beforeIds.size(), "prewarm: the origin's people and cars all stay (" + std::to_string(kept) + "/" + std::to_string(beforeIds.size()) + ")");
    check(sim.around(Kind::npcPed, {0, 0, 0}, 0, 90) >= originPeds - 2, "prewarm: the origin's street is still full for the player there");
    // The avatar arrives (relocation): nothing is created again, no churn.
    sim.pl(1).at = {2000, 2000, 0};
    const auto destroyedBefore = sim.w->destroyedTotal;
    std::set<EntityId> atArrival;
    for (const auto &[id, e] : sim.w->registry().all()) atArrival.insert(id);
    sim.run(20000);
    std::size_t newNear = 0;  // made after the arrival within the area (the world fill beyond it is dormant records)
    for (const auto &[id, e] : sim.w->registry().all())
        newNear += !atArrival.count(id) && e.kind == Kind::npcPed && distance(e.sample.position, {2000, 2000, 0}) < 90.f;
    check(sim.w->destroyedTotal - destroyedBefore == 0, "prewarm: no churn after the arrival (" + std::to_string(sim.w->destroyedTotal - destroyedBefore) + " destroyed)");
    check(newNear <= 3, "prewarm: the area was already full (" + std::to_string(newNear) + " people made within 90 m after)");
    check(sim.releasesWithin(80, sim.now - 20000) == 0, "prewarm: after the arrival nothing near goes" + sim.worst(80, sim.now - 20000));
    std::printf("prewarm: 2 s after the prewarm %zu people and %zu cars at the destination, %zu sent, %zu within 25 m; after arrival %zu made within 90 m, %llu destroyed\n",
                there, carsThere, sentThere, nearThere, newNear, (unsigned long long)(sim.w->destroyedTotal - destroyedBefore));

    // An old client (no prewarm): the server sees the jump itself; the area fills quickly, every view rule kept.
    WorldSim old;
    old.ps = WorldSim::online();
    old.streets(0, 0, 200);
    old.streets(3000, 0, 300);
    old.start();
    old.add(1, 0, 0, 0);
    old.run(20000);
    old.pl(1).at = {3000, 0, 0};
    old.run(3000);
    check(old.w->arrivals >= 2, "prewarm: an old client's jump is an arrival too");
    const auto oldThere = old.around(Kind::npcPed, {3000, 0, 0}, 0, 90);
    bool viewKept = true;
    for (const auto &[id, e] : old.w->registry().all())
        if (e.kind == Kind::npcPed && distance(e.sample.position, {3000, 0, 0}) < 10.f - .01f) viewKept = false;
    check(oldThere >= 20, "prewarm: an old client's arrival fills within 3 s (" + std::to_string(oldThere) + ")");
    check(viewKept, "prewarm: without the dark screen nobody is put within nearMin of it");
    // Kerosene holds the player 40-850 m above the spot while the ground loads: the arrival takes the ground's height.
    WorldSim high;
    high.ps = WorldSim::online();
    high.streets(0, 0, 200);
    high.start();
    high.add(1, 500, 500, 0);
    high.run(1000);
    high.w->arrive(1, "", {0, 0, 450}, 0, true, high.now);
    high.pl(1).at = {0, 0, 450};
    high.run(3000);
    check(high.around(Kind::npcPed, {0, 0, 0}, 0, 90) >= 20, "prewarm: a player held high over the spot still gets the street below");
}

/// 0.2.49 (a server owner: people and cars pop in after a far teleport, up to nine from one spot). The street is made
/// behind the dark screen, at the height the player will stand at, and nothing appears round them once it is clear.
void landing() {
    using sixm::Id;
    {   // The height: spots on a street at 11.6 m, on a bridge at 40 m.
        WorldSim s;
        s.ps = WorldSim::online();
        for (int i = 0; i < 10; ++i) s.ps.director.spots.push_back({float(i) * 8, 0, 11.6f});
        for (int i = 0; i < 10; ++i) s.ps.director.spots.push_back({1000 + float(i) * 8, 20, 11.6f});
        s.ps.traffic.roadSpots.push_back({{1000, 0, 40}, 0});
        s.start();
        const auto z = [&](float x, float at) { return s.w->standsAt("world", {x, 0, at}); };
        check(z(0, 40) == 11.6f, "held 28 m over open ground: planned on the ground");
        check(z(0, 140) == 11.6f && z(0, 450) == 11.6f && z(0, 11.9f) == 11.9f && z(0, 8) == 8, "and higher; its own height near it");
        check(z(0, 31.6f) == 31.6f, "a roof 20 m up stays a roof");
        check(z(1000, 40) == 40 && z(1000, 12) == 12, "a bridge 28 m over the street stays the bridge, the street under it the street");
        check(z(5000, 40) == 40, "nothing known there: as given");
    }
    // The whole way: prewarm in the air, the marker follows half a second later, 0.9 s in it stands on the ground.
    WorldSim sim;
    sim.ps = WorldSim::online();
    sim.streets(0, 0, 200);
    sim.streets(3000, 0, 300);
    sim.start();
    sim.add(1, 0, 0, 0);
    sim.run(20000);
    std::set<EntityId> known;
    std::size_t dark = 0, near = 0, late = 0;
    float nearest = 1e9f;
    const Vec3 to{3000, 0, 0};
    std::int64_t t0 = 0, clearMs = 1200;
    std::map<std::pair<int, int>, int> starts;  // people made on one spot
    const auto made = [&](const std::function<void()> &move = {}) {
        return [&, move] {
            for (const auto &[id, e] : sim.w->registry().all()) {
                if (!known.insert(id).second || !t0) continue;
                const float d = distance(e.sample.position, to);
                if (d > 200) continue;
                if (e.kind == Kind::npcPed) ++starts[{int(std::lround(e.sample.position.x)), int(std::lround(e.sample.position.y))}];
                if (sim.now - t0 <= clearMs) ++dark, near += d < 25;
                else ++late, nearest = std::min(nearest, d - (e.kind == Kind::npcPed ? 0.f : 30.f));  // 50 m a person, 80 m a car
            }
            if (sim.now % 1000 == 0) sim.w->observe(1, "", sim.pl(1).at, sim.now);
            if (move) move();
        };
    };
    sim.run(1000, made());
    // A footprint at 28.4 m would make that height a known one (a bridge).
    const auto inTheAir = [&](float x) { return sim.w->standsAt("world", {x, 0, 28.4f}) != 0; };
    t0 = sim.now;
    check(sim.w->arrive(1, "", {3000, 0, 28.4f}, 0, true, sim.now), "landing: an arrival");
    check(sim.w->arrival(1).first.z == 0 && sim.w->arrival(1).second == t0, "landing: planned on the ground, and known to the log");
    sim.run(15000, made([&] {
        if (sim.now - t0 == 500) sim.pl(1).at = {3000, 0, 28.4f};
        if (sim.now - t0 == 900) sim.pl(1).at = to;
    }));
    check(dark >= 20 && near > 0, "landing: the street is made behind the dark screen (" + std::to_string(dark) + ", " + std::to_string(near) + " within 25 m)");
    check(!late || nearest > 48, "landing: nothing appears round the player after it (" + std::to_string(late) + " made, nearest " + std::to_string(nearest) + ")");
    int most = 0;
    for (const auto &[at, n] : starts) most = std::max(most, n);
    check(most <= 2, "landing: never one after another from the same spot (" + std::to_string(most) + ")");
    // Held in the air for long: no footprint there; from the first step on they count again (here a roof).
    sim.w->arrive(1, "", {0, 0, 28.4f}, 0, true, sim.now);
    sim.pl(1).at = {0, 0, 28.4f};
    sim.run(9000, made());
    check(!inTheAir(0), "landing: no footprint in the air");
    sim.pl(1).at = {3, 1, 28.4f};
    sim.run(3000, made());
    check(inTheAir(0), "landing: walking there, the player leaves footprints again");
    // A place nobody has been to: its game reports the pavement 1.6 s in, still dark (it waits 3.5 s for an empty street).
    std::vector<sixm::SpotReport> pavement;
    for (int i = -10; i <= 10; ++i) pavement.push_back({sixm::spotSidewalk, 9000.f + float(i) * 6, 8, 0, 0});
    sim.w->arrive(1, "", {9000, 0, 0}, 0, true, sim.now);
    sim.pl(1).at = {9000, 0, 0};
    sim.run(1600);
    sim.w->spots("", sim.pl(1).at, pavement, sim.now);
    sim.run(900);
    check(sim.around(Kind::npcPed, {9000, 0, 0}, 0, 40) > 0, "landing: an empty place still fills behind the dark screen");
    // A respawn: the prewarm comes while the server still has the player dead.
    WorldSim back;
    back.ps = WorldSim::online();
    back.streets(0, 0, 200);
    back.streets(3000, 0, 300);
    back.start();
    back.add(1, 0, 0, 0);
    back.run(2000);
    back.pl(1).active = false;
    back.run(2000);
    back.w->arrive(1, "", {3000, 0, 0}, 0, true, back.now);
    back.run(2000);
    back.pl(1).active = true;
    back.pl(1).at = {3000, 0, 0};
    back.run(1000);
    check(back.around(Kind::npcPed, {3000, 0, 0}, 0, 25) > 0, "landing: a player let in later still gets its street in the dark");
    std::printf("landing: %zu made in the dark (%zu within 25 m), %zu later, nearest of those %.0f m (a car counts 30 m less), most from one spot %d\n",
                dark, near, late, double(nearest), most);
}

/// Overlapping views used to transfer the same discarded entity every server tick.
void crowded() {
    // Keep boundary observers, even when inactive, without scanning another instance.
    Candidate focus{1, {}, "online"};
    Candidate edge{2, {180, 0, 0}, "online"};
    edge.active = false;
    auto nearby = spawnObservers({focus, edge, Candidate{3, {}, "other"}, Candidate{4, {190, 0, 0}, "online"}},
                                 focus, 100.f, 80.f);
    check(nearby.size() == 2 && nearby.back().session == 2, "spawn observers protect the edge of another street");
    std::vector<Vec3> spots(129, {300, 0, 0});
    spots[63] = {-100, 0, 0};
    spots[128] = {0, 100, 0};
    SpotBlocks index(spots, [](Vec3 at) { return at; });
    std::vector<Vec3> found;
    index.visit(spots, {}, 100.f, [&](Vec3 v) { if (!beyondXY(v, {}, 100.f)) found.push_back(v); });
    check(found.size() == 2 && found[0].x == -100 && found[1].y == 100,
          "street bounds include both edges and partial blocks in catalogue order");
    std::mt19937 gen(117);
    std::uniform_real_distribution<float> coord(-1000.f, 1000.f);
    for (int trial = 0; trial < 50; ++trial) {
        std::vector<Vec3> street;
        for (int j = 0; j < trial * 9; ++j)
            street.push_back({float(j / 64) * 200.f, coord(gen), 0});
        const Vec3 centre{coord(gen), coord(gen), 0};
        const float radius = 150.f;
        SpotBlocks bounds(street, [](Vec3 v) { return v; });
        std::vector<float> reference, actual;
        for (auto v : street) if (distance(v, centre) <= radius) reference.push_back(v.y);
        bounds.visit(street, centre, radius, [&](Vec3 v) {
            if (distance(v, centre) <= radius) actual.push_back(v.y);
        });
        check(actual == reference, "indexed street preserves the exact ordered set of candidates");
    }
    auto cfg = popConfig();
    cfg.persistent = true;
    cfg.viewRange = 35.f;
    PopulationDirector director(cfg, 42);
    Candidate observer{1, {}, "online"};
    check(!director.allowedAt({0, 60, 0}, "online", {observer}), "persistent: no visible spawn beyond short view config");
    observer.arriving = observer.curtain = true;
    check(director.allowedAt({0, 60, 0}, "online", {observer}), "persistent: arrival screen hides the spawn");
    check(!director.allowedAt({0, 60, 0}, "online", {observer, Candidate{2, {}, "online"}}), "persistent: second observer still protects the street");
    WorldSim sim;
    sim.ps = WorldSim::online();
    sim.ps.crowdKeep = 40;
    sim.streets(0, 0, 400, 50);
    sim.start();
    for (int i = 1; i <= 12; ++i) sim.add(i, float(i), 0);
    sim.run(15000);
    const auto before = sim.w->ownerChanges;
    const auto room = sim.w->handedForRoom;
    std::map<EntityId, std::uint64_t> grants;
    for (const auto &[id, e] : sim.w->registry().all()) grants[id] = e.grant;
    sim.run(60000, [&] {
        auto &driver = sim.pl(12);
        driver.at.x = 100.f * std::sin(float(sim.now) * .00025f);
        driver.onFoot = false;
        driver.speed = 25;
    });
    std::uint64_t worst = 0;
    for (const auto &[id, e] : sim.w->registry().all())
        if (grants.count(id)) worst = std::max(worst, e.grant - grants.at(id));
    std::cout << "crowded: changes " << sim.w->ownerChanges - before << " room " << sim.w->handedForRoom - room
              << " worst " << worst << " near " << sim.releasesWithin(80, 15000) << " seconds " << sim.serverSeconds << "\n";
    check(worst < 10, "crowded: an offscreen NPC must not rotate between full viewers every few seconds");
    check(sim.releasesWithin(80, 15000) == 0, "crowded: distant owner retention must never displace a nearby entity");
}
/// What nine players hanging round one busy square see (measured on SixM Online): people
/// taken off a screen a few metres away and the same people going back and forth between two games for minutes.
struct SquareView {
    double nearLeft{}, veryNearLeft{};  ///< per player and minute: people taken off a screen within 80 m / within 40 m
    double back{};                      ///< ...of all distances that came back to the same screen within 30 s
    double popped{};                    ///< per player and minute: new on a screen within 60 m, in front of the player
    double changes{}, shortRuns{};      ///< per minute: owner changes; runs of under 12 s
    std::size_t crowd{}, packed{};      ///< most people within 110 m / 10 m of a player at any time
    double shownPeds{};                 ///< people on a screen, on average
    double street{};                    ///< people within 60 m, on average
};
SquareView square(int minutes, int count, const std::function<void(sixm::PopulationSettings &)> &change = {}) {
    using sixm::Id;
    WorldSim sim;
    sim.ps = WorldSim::online();
    sim.ps.crowdKeep = 40;
    const bool dense = std::getenv("SIXM_SQUARE_DENSE") != nullptr;
    if (std::getenv("SIXM_SQUARE_OLD")) sim.ps.steadyCrowd = false;
    if (const char *k = std::getenv("SIXM_SQUARE_KEEP")) sim.ps.crowdKeep = std::size_t(std::atoi(k));
    if (const char *k = std::getenv("SIXM_SQUARE_SPARE")) sim.ps.crowdSpare = std::size_t(std::atoi(k));
    if (change) change(sim.ps);
    sim.streets(0, 0, dense ? 420.f : 900.f, dense ? 60.f : 90.f);
    sim.start();
    std::mt19937 rng(26);
    std::uniform_real_distribution<float> unit(0.f, 1.f);
    struct Walk { float tx{}, ty{}, speed{}; std::int64_t idleUntil{}; bool drives{}; };
    std::map<Id, Walk> walk;
    for (int i = 1; i <= count; ++i) {
        sim.add(Id(i), 120.f * unit(rng) - 60.f, 120.f * unit(rng) - 60.f, 360.f * unit(rng));
        walk[Id(i)].drives = i % (dense ? 2 : 4) == 0;
    }
    // A game makes its people one after another, nearest first, and has nothing to report on one before.
    std::map<Id, std::set<Id>> live;
    std::map<Id, std::int64_t> nextMade;
    sim.made = [&](Id s, Id id) { return sim.isCar[id] || live[s].count(id) != 0; };
    SquareView v;
    std::map<std::pair<Id, Id>, std::int64_t> leftAt;
    std::map<std::pair<Id, Id>, float> left;
    std::map<Id, std::size_t> seenEnters;
    std::size_t releases = 0, samples = 0;
    std::map<EntityId, std::pair<std::uint64_t, std::int64_t>> run;  // entity -> grant, since
    std::uint64_t shortRuns = 0, back = 0, popped = 0;
    struct Hold { Id owner{}, before{}; std::int64_t sinceMs{}; };
    std::map<EntityId, Hold> hold;
    std::map<std::string, std::pair<int, int>> kinds;  // which hand-overs: how many, and straight back within 20 s
    std::int64_t started = 0;
    std::uint64_t changesAt = 0;
    const auto each = [&] {
        for (auto &p : sim.players) {
            auto &w = walk[p.session];
            const float dx = w.tx - p.at.x, dy = w.ty - p.at.y, d = std::hypot(dx, dy);
            if (sim.now < w.idleUntil) { p.speed = 0; }
            else if (d < 3.f || w.speed <= 0.f) {
                const float reach = w.drives ? (dense ? 400.f : 500.f) : 90.f;
                w.tx = reach * (2 * unit(rng) - 1), w.ty = reach * (2 * unit(rng) - 1);
                w.speed = w.drives ? (dense ? 22.f : 14.f) : unit(rng) < .5f ? 1.6f : 5.f;
                if (unit(rng) < .4f) w.idleUntil = sim.now + 4000 + std::int64_t(20000 * unit(rng));
                p.speed = 0;
            } else {
                p.at.x += dx / d * w.speed * .05f, p.at.y += dy / d * w.speed * .05f;
                p.heading = float(std::atan2(dx, dy) * 180.0 / 3.14159265358979), p.speed = w.speed;
            }
            p.onFoot = !w.drives;
            auto &have = live[p.session];
            const auto &on = sim.shown[p.session];
            std::erase_if(have, [&](Id id) { return !on.count(id); });
            if (sim.now >= nextMade[p.session]) {
                Id best = 0;
                float near = 1e9f;
                for (const auto id : on)
                    if (const auto at = sim.lastPos.find(id); !sim.isCar[id] && !have.count(id) && at != sim.lastPos.end())
                        if (const float far = distance(at->second, p.at); far < near) near = far, best = id;
                if (best) have.insert(best), nextMade[p.session] = sim.now + 200;
            }
        }
        if (!started) return;
        for (; releases < sim.releases.size(); ++releases) {
            const auto &r = sim.releases[releases];
            if (r.car) continue;
            leftAt[{r.session, r.entity}] = r.ms, left[{r.session, r.entity}] = r.d;
            v.nearLeft += r.d <= 80, v.veryNearLeft += r.d <= 40;
        }
        for (auto &[s, list] : sim.entered) {
            auto &from = seenEnters[s];
            for (; from < list.size(); ++from) {
                const auto &[id, at] = list[from];
                if (sim.isCar[id]) continue;
                if (const auto l = leftAt.find({s, id}); l != leftAt.end() && sim.now - l->second <= 30000) {
                    ++back;
                    const float d = distance(at, sim.pl(s).at);
                    auto &k = kinds[std::string("BACK ") + (walk[s].drives ? "driver " : "walker ") + (sim.now - l->second <= 5000 ? "<5s " : "<30s ") +
                                    (d <= 60 ? "to <60 m" : d <= 80 ? "to <80 m" : "to 80+ m")];
                    ++k.first, k.second += left[{s, id}] <= 95;
                }
                const auto &p = sim.pl(s);
                popped += distance(at, p.at) <= 60.f && GameCars::onScreen(p.at, p.heading, at);
            }
        }
        if (sim.now % 500 == 0)
            for (const auto &[id, e] : sim.w->registry().all()) {
                if (e.kind != Kind::npcPed) continue;
                auto &h = hold[id];
                if (h.owner == e.owner) continue;
                float near = 1e9f;
                for (const auto &p : sim.players) near = std::min(near, distance(p.at, e.sample.position));
                const bool back = e.owner && e.owner == h.before && sim.now - h.sinceMs < 20000;
                const char *way = !h.owner ? "0>A" : !e.owner ? "A>0" : "A>B";
                const auto drives = [&](Id s) { return s && walk[s].drives; };
                auto &k = kinds[std::string(near <= 40 ? "near " : near <= 80 ? "mid " : "far ") + way + (drives(h.owner) || drives(e.owner) ? " driver" : "")];
                ++k.first, k.second += back;
                h.before = h.owner, h.owner = e.owner, h.sinceMs = sim.now;
            }
        if (sim.now % 1000) return;
        for (const auto &[id, e] : sim.w->registry().all()) {
            if (e.kind != Kind::npcPed) continue;
            auto &[grant, since] = run[id];
            if (grant && grant != e.grant && sim.now - since < 12000) ++shortRuns;
            if (grant != e.grant) grant = e.grant, since = sim.now;
        }
        for (const auto &p : sim.players) {
            v.crowd = std::max(v.crowd, sim.around(Kind::npcPed, p.at, 0, 110));
            v.packed = std::max(v.packed, sim.around(Kind::npcPed, p.at, 0, 10));
            v.street += double(sim.around(Kind::npcPed, p.at, 0, 60));
            for (const auto id : sim.shown[p.session]) v.shownPeds += !sim.isCar[id];
            ++samples;
        }
    };
    sim.run(120000, each);
    started = sim.now, changesAt = sim.w->ownerChanges, releases = sim.releases.size();
    for (auto &[s, list] : sim.entered) seenEnters[s] = list.size();
    sim.run(std::int64_t(minutes) * 60000, each);
    const double pm = double(minutes) * count;
    v.nearLeft /= pm, v.veryNearLeft /= pm, v.back = double(back) / pm, v.popped = double(popped) / pm;
    v.changes = double(sim.w->ownerChanges - changesAt) / minutes, v.shortRuns = double(shortRuns) / minutes;
    v.street /= double(samples), v.shownPeds /= double(samples);
    std::printf("square: %d players %d min: left <80 m %.2f, <40 m %.2f, back in 30 s %.2f, popped %.2f (per player and minute); owner changes %.0f, short runs %.0f a minute; "
                "crowd %zu, within 10 m %zu; shown %.1f, street %.1f; people %zu; reasons",
                count, minutes, v.nearLeft, v.veryNearLeft, v.back, v.popped, v.changes, v.shortRuns, v.crowd, v.packed, v.shownPeds, v.street, sim.w->registry().all().size());
    const char *names[] = {"spawn", "claim", "distance", "lease", "left", "dormant", "assigned", "room", "arrival", "wake", "radius"};
    for (std::size_t i = 0; i < 11; ++i) if (sim.w->changesByReason[i]) std::printf(" %s %llu", names[i], (unsigned long long)sim.w->changesByReason[i]);
    for (const auto &[k, n] : sim.serverReasons) std::printf(" [%s %zu]", k.c_str(), n);
    std::printf(" server %.1f s\n", sim.serverSeconds);
    for (const auto &[k, n] : kinds) std::printf("  hand-over %-16s %.1f a minute, back within 20 s %.1f\n", k.c_str(), double(n.first) / minutes, double(n.second) / minutes);
    return v;
}
void busySquare() {
    if (const char *m = std::getenv("SIXM_SQUARE_MIN")) {  // by hand: any length, SIXM_SQUARE_DENSE, _OLD, _KEEP, _SPARE
        const char *n = std::getenv("SIXM_SQUARE_PLAYERS");
        square(std::atoi(m), n ? std::atoi(n) : 9);
        return;
    }
    const auto now = square(4, 9);
    check(now.nearLeft < .05 && now.popped < .05, "a busy square: nobody is taken off a screen nearby or put there in view");
    check(now.crowd <= 70 && now.packed <= 12 && now.street >= 9, "...no crowd gathers, and the street stays full");
    // A person a game shows nearby keeps its place, however many it does not show yet stand nearer.
    InterestConfig c;
    c.perKind[std::size_t(Kind::npcPed)] = {90, 110, 64, 80.f};
    Interest interest(c);
    Registry r;
    const auto person = [&](float x) { return r.create(Kind::npcPed, Policy::nearest, 1, 0, {{x, 0, 0}, 0, {}}, "", 0, 0, {}, nullptr); };
    ViewerScope scope;
    std::vector<EntityId> shown;
    for (int i = 0; i < 32; ++i) shown.push_back(person(40.f + float(i)));
    interest.update(r, {}, "", scope);
    for (int i = 0; i < 100; ++i) person(5.f + float(i) * .2f);
    const auto change = interest.update(r, {}, "", scope);
    check(change.left.empty() && std::all_of(shown.begin(), shown.end(), [&](EntityId id) { return scope.visible.count(id) != 0; }),
          "a crowd that arrives never pushes out the people a player is looking at");
}
/// Persistence: one person followed by a player for an hour across the city is never released; a player who drives
/// 10 km away, stays 10 minutes and comes back finds the same people and cars (ids, models, looks; parked cars exactly
/// in place, the others where they were left), nothing new in their place.
void persistence() {
    using sixm::Id;
    {
        WorldSim sim;
        sim.ps = WorldSim::online();
        sim.avenue(-200, 5400, 0);
        sim.start();
        sim.add(1, 0, 0, 90);
        sim.run(30000);
        EntityId target = 0;
        float best = 1e9f;
        for (const auto &[id, e] : sim.w->registry().all())
            if (e.kind == Kind::npcPed && e.owner == 1 && distance(e.sample.position, {0, 0, 0}) < best)
                best = distance(e.sample.position, {0, 0, 0}), target = id;
        const Id wire = sim.w->wireId(target);
        Vec3 at = sim.posOf(wire);
        bool lost = false;
        std::int64_t lostAt = 0;
        const auto steerTo = [&](Vec3 goal) {  // the person walks at 1.4 m/s towards the goal, the player 3 m behind it
            const float dx = goal.x - at.x, dy = goal.y - at.y, d = std::hypot(dx, dy);
            if (d > .1f) at.x += dx / d * 1.4f * .05f, at.y += dy / d * 1.4f * .05f;
            sim.forced[wire] = at;
            auto &p = sim.pl(1);
            p.at = {at.x - 3, at.y, 0};
            p.heading = 90, p.speed = 1.4f;
            if (!lost && (!sim.w->registry().find(target) || !sim.shown[1].count(wire))) lost = true, lostAt = sim.now;
        };
        sim.run(20000, [&] { steerTo({at.x, 8, 0}); });  // onto the pavement
        sim.run(3600000, [&] { steerTo({at.x + 10, 8, 0}); });
        check(!lost && sim.w->registry().find(target), "persistence: a person followed for an hour across the city is never released (" +
                                                          (lost ? "lost at " + std::to_string(lostAt / 1000) + " s" : std::string("kept")) + ")");
        const auto end = sim.posOf(wire);
        check(end.x > 4500, "persistence: it walked across the city (" + std::to_string(int(end.x)) + " m)");
        check(sim.releasesWithin(80) == 0, "persistence: walking across the city with it, nothing near taken off the screen" + sim.worst(80));
        std::printf("persistence: followed one person 1 h, %d m: %s, near releases %zu, world %zu entities\n", int(end.x), lost ? "LOST" : "kept",
                    sim.releasesWithin(80), sim.w->registry().all().size());
    }
    {
        WorldSim sim;
        sim.ps = WorldSim::online();
        sim.streets(0, 0, 500);
        sim.avenue(0, 10000, 0);
        sim.streets(10000, 0, 300);
        sim.start();
        sim.add(1, 3, 3, 90);
        sim.run(90000);
        struct Was { std::uint64_t model, look; Vec3 at; Kind kind; };
        std::map<EntityId, Was> was;
        for (const auto &[id, e] : sim.w->registry().all())
            if (distance(e.sample.position, {0, 0, 0}) < 300.f) was[id] = {e.model, e.look, e.sample.position, e.kind};
        // Drive 10 km east at 30 m/s, stay 10 minutes, come back.
        std::map<EntityId, Vec3> leftAt;
        sim.run(334000, [&] {
            auto &p = sim.pl(1);
            if (p.at.x < 10000) p.at.x += 30.f * .05f;
            p.speed = 30, p.heading = 90, p.onFoot = false;
        });
        for (const auto &[id, v] : was)
            if (const auto *e = sim.w->registry().find(id)) leftAt[id] = e->sample.position;
        sim.run(600000, [&] { sim.pl(1).speed = 0; });
        bool movedWhileAway = false;
        for (const auto &[id, v] : leftAt)
            if (const auto *e = sim.w->registry().find(id); e && distance(e->sample.position, v) > .01f) movedWhileAway = true;
        sim.run(334000, [&] {
            auto &p = sim.pl(1);
            if (p.at.x > 3) p.at.x -= 30.f * .05f;
            p.speed = 30, p.heading = -90, p.onFoot = false;
        });
        const auto back = sim.now;
        sim.run(5000, [&] { sim.pl(1).speed = 0; });
        std::size_t same = 0, parkedExact = 0, parkedTotal = 0, shownAgain = 0, atLast = 0, near = 0;
        for (const auto &[id, v] : was) {
            parkedTotal += v.kind == Kind::parkedVehicle;
            const auto *e = sim.w->registry().find(id);
            if (!e || e->model != v.model || e->look != v.look) continue;
            ++same;
            if (v.kind == Kind::parkedVehicle) parkedExact += distance(e->sample.position, v.at) < .01f;
            const Id wire = sim.w->wireId(id);
            for (auto it = sim.entered[1].rbegin(); it != sim.entered[1].rend(); ++it)
                if (it->first == wire) {
                    ++shownAgain;
                    if (leftAt.count(id) && distance(it->second, leftAt[id]) < 1.f) ++atLast;
                    break;
                }
            near += distance(e->sample.position, v.at) < 60.f;
        }
        std::size_t newHere = 0, wasHere = 0, stillHere = 0;
        for (const auto &[id, e] : sim.w->registry().all())
            if (!was.count(id) && distance(e.sample.position, {0, 0, 0}) < 90.f && e.kind == Kind::npcPed) ++newHere;
        for (const auto &[id, v] : was) {
            if (v.kind != Kind::npcPed) continue;
            wasHere += distance(v.at, {0, 0, 0}) < 90.f;
            if (const auto *e = sim.w->registry().find(id)) stillHere += distance(e->sample.position, {0, 0, 0}) < 90.f;
        }
        check(same == was.size(), "persistence: 10 km away for 10 minutes and back: every person and car is the same one (" + std::to_string(same) +
                                      "/" + std::to_string(was.size()) + ")");
        check(parkedExact == parkedTotal, "persistence: parked cars exactly in place (" + std::to_string(parkedExact) + "/" + std::to_string(parkedTotal) + ")");
        check(!movedWhileAway, "persistence: while nobody runs them they stay where they were left (carry on from there)");
        // Every one of them is still there; new people only at the street's edge (made ahead of the player driving back in,
        // where its area was short), never replacing them: at most 5 or the ones who walked off.
        check(newHere <= 5 + (wasHere > stillHere ? wasHere - stillHere : 0),
              "persistence: nothing new in their place (" + std::to_string(newHere) + " new people within 90 m, " + std::to_string(wasHere) + " were, " +
                  std::to_string(stillHere) + " still are)");
        check(sim.releasesWithin(80, back) == 0, "persistence: after coming back nothing near goes" + sim.worst(80, back));
        std::printf("persistence: 10 km away 10 min and back: %zu/%zu same ids, models and looks; parked %zu/%zu exact; %zu within 60 m of where "
                    "they were; %zu shown again (%zu entered where left); %zu new people within 90 m; world %zu entities (filled %llu + %llu)\n",
                    same, was.size(), parkedExact, parkedTotal, near, shownAgain, atLast, newHere, sim.w->registry().all().size(),
                    (unsigned long long)sim.w->pedsFilled(), (unsigned long long)sim.w->carsFilled());
    }
}

/// 0.2.43 marina fix (Testing 37f8309, density 1.0: two players at the Vice Dock marina, server cars 0 for 15 minutes,
/// the game's own traffic 22-24 cars around them): the scouts' node probes gave the server no lane it could use there, so
/// no car came. The game module now reports the lanes its own traffic drives on (NpcHost::laneSample) with the spots.
/// Here: the reports a game at the marina sends, without (pavement only, the live case) and with its own cars' lanes.
void marina() {
    // All the observed spaces are in front of the first player. Waiting for
    // visible server cars before reporting a covered join would deadlock.
    for (bool watching : {false,true}) {
        WorldSim lot;
        lot.ps = WorldSim::online();
        lot.start();
        lot.add(1,0,0,0);
        if (watching) lot.add(2,2,0,0);
        lot.run(500);
        std::vector<sixm::SpotReport> bays;
        for (int i=0; i<6; ++i) bays.push_back({sixm::spotKerb, float(i*9-22), 22.f, 0.f, 90.f});
        lot.w->spots("",{0,0,0},bays,lot.now);
        lot.run(1000);
        check(lot.shown[1].empty(), "marina: no visible parking before the opaque frame");
        lot.w->arrive(1,"",{0,0,0},0,true,lot.now);
        lot.run(1500);
        if (watching) {
            check(lot.shown[1].empty() && lot.shown[2].empty(), "marina: a second observer still vetoes visible spawns");
            lot.w->arrive(2,"",{2,0,0},0,true,lot.now);
            lot.run(1500);
        } else {
            lot.add(2,2,0,0);
            lot.run(500);
        }
        const auto parked = lot.around(Kind::parkedVehicle,{0,0,0},0,60);
        check(parked==6 && lot.shown[1].size()==6 && lot.shown[2]==lot.shown[1],
              "marina: both games receive the same six parked IDs (" + std::to_string(parked) + ")");
        std::printf("marina: observer=%d parked=%zu first=%zu second=%zu\n", int(watching), parked, lot.shown[1].size(), lot.shown[2].size());
    }
    const auto run = [](bool ownTraffic) {
        WorldSim sim;
        sim.ps = WorldSim::online();
        sim.ps.director.spots.clear();
        sim.ps.traffic.roadSpots.clear();
        sim.ps.traffic.parkedSpots.clear();
        sim.start();
        sim.add(1, 0, 0, 90);
        sim.add(22, 4, 3, 270);
        std::mt19937 rng(3);
        std::uniform_real_distribution<float> along(-120.f, 120.f);
        sim.run(60000, [&] {
            if (sim.now % 1000) return;
            std::vector<sixm::SpotReport> list;
            for (int i = 0; i < 6; ++i) list.push_back({sixm::spotSidewalk, along(rng), 10.f + along(rng) / 12.f, 0, 0});
            if (ownTraffic)  // the game's own cars driving on the marina road, 30-110 m east, both directions
                for (int i = 0; i < 2; ++i) {
                    const float y = 40.f + float(i) * 4.f;
                    list.push_back({sixm::spotRoad, 30.f + float((sim.now / 1000) % 9) * 10.f, y, 0, i ? 270.f : 90.f});
                }
            sim.w->spots("", {0, 0, 0}, list, sim.now);
        });
        std::size_t cars = 0;
        for (const auto &[id, e] : sim.w->registry().all()) cars += e.kind == Kind::npcVehicle && distance(e.sample.position, {0, 0, 0}) < 200.f;
        return cars;
    };
    const auto without = run(false), with = run(true);
    check(without == 0, "marina: with no lane the server can use there, no server car (the live case: " + std::to_string(without) + ")");
    check(with >= 8, "marina: lanes from the game's own traffic give the marina server cars within a minute (" + std::to_string(with) + ")");
    std::printf("marina: server cars within 200 m after 60 s: %zu with the game's own traffic's lanes, %zu without\n", with, without);
}

/// Winter clothes (0.2.46, server/winter_looks.hpp): in snow only warm looks, changed out of everybody's sight only.
void winter() {
    using sixm::world::Season;
    using sixm::world::WinterConfig;
    constexpr std::uint64_t coats = 0x2D0764B63AE0CB7Eull, beach = 0x2A183FEB65E84A8Cull;  // the second has no warm look
    constexpr std::uint64_t parka = 0x4242424242424242ull;  // comes in winter only
    std::mt19937_64 rng(5);
    // The choice.
    {
        const std::vector<PedModel> both = {{coats, 30}, {beach, 12}}, summer = {{beach, 12}};
        Season s(WinterConfig{true, {{coats, {3, 17}}, {parka, {1}}, {0x99ull, {}}}, {parka, beach}});
        check(s.models() == 2 && !s.winter(), "winter: a model without a warm look does not count; summer first");
        std::set<std::uint64_t> models;
        std::set<std::uint32_t> looks;
        for (int i = 0; i < 400; ++i) { const auto [m, l] = s.passerBy(both, rng); models.insert(m), looks.insert(l); }
        check(models.size() == 2 && looks.size() == 30, "winter: in summer everybody and every look");
        // Summer draws as before this change: the same people from the same seed.
        std::mt19937_64 a(9), b(9);
        bool same = true;
        for (int i = 0; i < 50; ++i) {
            const auto &m = both[std::uniform_int_distribution<std::size_t>(0, 1)(a)];
            const auto l = std::uniform_int_distribution<std::uint32_t>(0, m.outfits - 1)(a);
            same = same && s.passerBy(both, b) == std::pair{m.model, l};
        }
        check(same, "winter: summer is drawn as before");
        check(s.snow(true) && !s.snow(true) && s.winter(), "winter: one turn");
        bool warm = true, zone = true;
        int others = 0;
        for (int i = 0; i < 400; ++i) {
            const auto [m, l] = s.passerBy(both, rng);
            warm = warm && s.isWarm(m, l), others += m == parka;  // the street: the winter's people only
            const auto z = s.person(both, rng);
            zone = zone && z.first == coats && s.isWarm(z.first, z.second);
        }
        check(warm && others == 400, "winter: the winter's people are on the street (" + std::to_string(others) + ")");
        Season own(WinterConfig{true, {{coats, {3, 3, 3, 17}}}, {}});
        own.snow(true);
        int often = 0;
        for (int i = 0; i < 400; ++i) {
            const auto [m, l] = own.passerBy(both, rng);
            warm = warm && own.isWarm(m, l), often += l == 3;
        }
        check(warm && often > 260 && often < 340, "winter: no list of people: the server's own in warm looks, one named more often is drawn more often (" + std::to_string(often) + ")");
        check(zone, "winter: a zone and the police bring nobody else");
        check(s.person(summer, rng).first == beach, "winter: where nobody has a warm look, they stay as they are");
        check(s.isWarm(coats, 3) && !s.isWarm(coats, 4) && !s.isWarm(beach, 3), "winter: isWarm");
        check(s.snow(false) && s.turn() == 2, "winter: and back");
        Season off(WinterConfig{false, {{coats, {3}}}, {}}), empty(WinterConfig{true, {}, {}});
        check(!off.snow(true) && !off.winter() && !empty.snow(true) && !empty.winter(), "winter: switched off, or without a list: nothing changes");
    }
    // Police and placed people.
    {
        Season s(WinterConfig{true, {{coats, {5}}}, {}});
        s.snow(true);
        bool ok = true;
        for (int i = 0; i < 50; ++i) ok = ok && s.look(coats, 30, rng) == 5 && s.look(beach, 12, rng) < 12;
        check(ok, "winter: a placed person wears a warm look when their model has one");
    }
    // A street with two players: the weather turns twice.
    const auto street = [&](bool enabled) {
        WorldSim sim;
        sim.ps = WorldSim::online();
        sim.ps.winter = WinterConfig{enabled, {{coats, {3, 17}}, {parka, {1}}}, {parka}};
        sim.streets(0, 0, 400);
        sim.start();
        sim.add(1, 0, 0, 0);
        sim.add(2, 30, 8, 180);
        sim.run(40000);
        return sim;
    };
    struct Dressed { std::size_t people{}, warm{}, guests{}, drivers{}, warmDrivers{}; };
    const auto count = [&](WorldSim &sim) {
        Dressed d;
        for (const auto &[id, e] : sim.w->registry().all()) {
            if (e.kind == Kind::npcPed) ++d.people, d.warm += (e.model == coats && (e.look == 3 || e.look == 17)) || e.model == parka, d.guests += e.model == parka;
            if (e.kind == Kind::npcVehicle)
                if (const auto *x = sim.w->traffic().dress(id)) ++d.drivers, d.warmDrivers += (x->driverModel == coats && (x->driverOutfit == 3 || x->driverOutfit == 17)) || x->driverModel == parka;
        }
        return d;
    };
    /// Nobody within 80 m of a player disappears or changes, whatever the player looks at (the idle camera circles);
    /// nobody keeps an id with other clothes.
    std::size_t vanished = 0, changed = 0;
    const auto watch = [&](WorldSim &sim, int ms) {
        std::map<EntityId, std::pair<Vec3, std::pair<std::uint64_t, std::uint64_t>>> was;
        sim.run(ms, [&] {
            for (const auto &[id, x] : was) {
                const auto *e = sim.w->registry().find(id);
                if (e) { changed += std::pair<std::uint64_t, std::uint64_t>(e->model, e->look) != x.second; continue; }
                for (const auto &p : sim.players) {
                    vanished += std::hypot(x.first.x - p.at.x, x.first.y - p.at.y) <= 80.f;
                }
            }
            was.clear();
            for (const auto &[id, e] : sim.w->registry().all())
                if (e.kind == Kind::npcPed) was[id] = {e.sample.position, {e.model, e.look}};
        });
    };
    {
        auto sim = street(true);
        const auto before = count(sim);
        check(before.people > 60 && before.warm * 3 < before.people && before.drivers > 10, "winter: a summer street (" + std::to_string(before.people) + ")");
        check(sim.w->snow(true), "winter: it snows");
        watch(sim, 3000);
        const auto soon = count(sim);
        check(soon.warm > before.warm && soon.warm < soon.people, "winter: not all at once");
        for (int i = 0; i < 6; ++i) {  // the players look around and walk on
            for (auto &p : sim.players) p.heading += 60, p.at.y += 15;
            watch(sim, 15000);
        }
        const auto after = count(sim);
        check(after.warm * 10 >= after.people * 9 && after.people * 10 >= before.people * 8,
              "winter: the street is dressed for it (" + std::to_string(after.warm) + " of " + std::to_string(after.people) + ")");
        check(after.warmDrivers * 10 >= after.drivers * 7, "winter: drivers too (" + std::to_string(after.warmDrivers) + " of " + std::to_string(after.drivers) + ")");
        check(after.guests * 5 > after.people && !before.guests, "winter: some came for the snow (" + std::to_string(after.guests) + ")");
        check(vanished == 0 && changed == 0, "winter: nobody changes clothes or disappears in view (" + std::to_string(vanished) + ", " + std::to_string(changed) + ")");
        check(sim.w->snow(false), "winter: it thaws");
        for (int i = 0; i < 6; ++i) {
            for (auto &p : sim.players) p.heading += 60, p.at.y -= 15;
            watch(sim, 15000);
        }
        const auto thaw = count(sim);
        check(thaw.guests * 10 < thaw.people, "winter: they leave with it (" + std::to_string(thaw.guests) + ")");
        check(thaw.warm * 2 < thaw.people && vanished == 0, "winter: and undressed again (" + std::to_string(thaw.warm) + " of " + std::to_string(thaw.people) + ")");
    }
    {
        auto sim = street(false);
        const auto before = count(sim);
        check(!sim.w->snow(true), "winter: switched off");
        sim.run(20000);
        const auto after = count(sim);
        check(after.warm * 3 < after.people && before.people > 60 && !sim.w->toRestyle(), "winter: switched off, nobody changes");
    }
    // The dead, the hurt and those who flee keep their clothes; a calm one beside them does not.
    {
        WorldSim sim;
        sim.ps = WorldSim::online();
        sim.ps.winter = WinterConfig{true, {{parka, {1}}}, {parka}};
        sim.ps.combat.enabled = true;
        sim.streets(0, 0, 400);
        sim.start();
        sim.add(1, 0, 0, 0);
        sim.pl(1).combat = true;
        sim.run(40000);
        std::vector<sixm::Id> own;
        for (const auto &[wire, grant] : sim.grants[1])
            if (!sim.isCar[wire] && std::isfinite(sim.posOf(wire).x)) own.push_back(wire);
        check(own.size() >= 4, "winter: people to busy (" + std::to_string(own.size()) + ")");
        if (own.size() >= 4) {
            const auto at = sim.posOf(own[0]);
            check(sim.w->npcBody({1, own[0], sim.grants[1][own[0]], sixm::npcb::dead, at.x, at.y, at.z, 0, 0}).ok, "winter: one dies");
            check(sim.w->npcSetState(own[1], "flee").error.empty(), "winter: one flees");
            check(sim.w->npcSetState(own[2], "cower").error.empty(), "winter: one cowers");
            const auto there = [&](sixm::Id wire) { return std::isfinite(sim.posOf(wire).x); };
            sim.w->snow(true);
            sim.pl(1).at = {5000, 5000, 0};  // nobody near
            sim.run(5000);
            check(there(own[0]) && there(own[1]) && there(own[2]), "winter: the dead, a fleeing and a cowering one are left alone");
            check(!there(own[3]), "winter: a calm one is dressed for it");
        }
    }
    // A player who stands still may see any side (the idle camera): nobody appears within 50 m and no car within 80 m
    // (how full its street stays: `standing`).
    {
        WorldSim sim;
        sim.ps = WorldSim::online();
        sim.streets(0, 0, 400);
        sim.start();
        sim.add(1, 3, 3, 45);
        sim.run(30000);
        std::set<EntityId> known;
        std::size_t popped = 0;
        const auto look = [&](bool first) {
            for (const auto &[id, e] : sim.w->registry().all())
                if (known.insert(id).second && !first)
                    popped += distance(e.sample.position, {3, 3, 0}) <= (e.kind == Kind::npcPed ? 49.f : 78.f);  // it may have moved a step
        };
        look(true);
        sim.run(180000, [&] {
            look(false);
        });
        check(popped == 0, "winter: nothing appears near a player who stands still (" + std::to_string(popped) + ")");
        sim.pl(1).at.x += 2;  // it walks: the street fills from behind it again
        std::size_t still = popped;
        for (int i = 0; i < 60; ++i) sim.pl(1).at.x += 1.5f, sim.pl(1).heading = 90, sim.pl(1).speed = 1.5f, sim.run(1000, [&] { look(false); });
        check(popped > still, "winter: a walking player gets people behind it as before");
    }
    // The wire is what 0.2.45 reads: the same record, only another look number.
    {
        sixm::Message m{sixm::Kind::enter};
        m.session = 1, m.entity = 2, m.hasIdentity = true;
        m.identity = {0, coats, 17, 1};
        auto summer = m;
        summer.identity.look = 3;
        check(sixm::encode(m).size() == sixm::encode(summer).size() && sixm::decode(sixm::encode(m)).identity.look == 17, "winter: nothing new on the wire");
    }
}

/// A player who stands still (a page, the phone, a deal), alone or among 48: people walk on and away, yet the street
/// round them stays as full as before the all-round rule (Candidate::looksAround), with the numbers of modes/online.toml
/// and of the official preset (server/presets/online/gameplay.toml).
void standing() {
    struct Street { double near{}, around{}, cars{}; };
    const auto street = [](bool mode, std::size_t players, std::int64_t stillMs) {
        WorldSim sim;
        sim.ps = WorldSim::online();
        auto &s = sim.ps;
        if (mode) {  // what [population] of modes/online.toml sets; the rest as gameplay.cpp leaves it
            s.persistent = false, s.fillPedsM = s.fillCarsM = s.pedViewM = 0, s.maxOwnedVehicles = 30;
            auto &d = s.director;
            d.pedsPerArea = 28, d.spawnMin = 25, d.spawnMax = 70, d.areaRadius = 200, d.recycleRadius = 0;
            d.nearMin = 0, d.nearShare = 0, d.viewRange = 60, d.stillHalfAngle = 0, d.despawnAfterMs = 10000;
            auto &t = s.traffic;
            t.spawnMin = 60, t.spawnMax = 180, t.areaRadius = 200, t.parkedAreaRadius = 0, t.recycleRadius = 0;
            t.nearMin = 0, t.nearShare = 0, t.viewRange = 120, t.stillHalfAngle = 0;
        }
        s.stillMs = stillMs;
        sim.straight = true;
        sim.streets(0, 0, 400);
        sim.start();
        for (std::size_t i = 0; i < players; ++i) sim.add(sixm::Id(i + 1), 3 + float(i % 7), 3 + float(i / 7), float(i) * 47.f);
        sim.run(30000);
        Street mean;
        int n = 0;
        sim.run(600000, [&] {
            if (sim.now % 1000) return;
            ++n, mean.near += sim.around(Kind::npcPed, {5, 5, 0}, 0, 40), mean.around += sim.around(Kind::npcPed, {5, 5, 0}, 0, 80);
            mean.cars += sim.around(Kind::npcVehicle, {5, 5, 0}, 0, 60);
        });
        mean.near /= n, mean.around /= n, mean.cars /= n;
        return mean;
    };
    for (const bool mode : {true, false})
        for (const std::size_t players : {1, 48}) {
            const auto before = street(mode, players, 0), now = street(mode, players, 15000);
            char line[200];
            std::snprintf(line, sizeof line, "standing: %s, %zu player(s): people within 40 m %.1f (before %.1f), 80 m %.1f (%.1f); cars within 60 m %.1f (%.1f)",
                          mode ? "mode online" : "official preset", players, now.near, before.near, now.around, before.around, now.cars, before.cars);
            std::puts(line);
            check(now.near >= .8 * before.near && now.around >= .8 * before.around, line);
            check(now.cars >= .8 * before.cars, std::string("cars: ") + line);
        }
}

// [population] keep_out: nobody and no car is put in the place; around it everything goes on.
void keepOut() {
    const KeepOut base{{50, 0, 0}, 30.f};
    for (const bool kept : {false, true}) {
        auto pc = popConfig();
        pc.pedsPerArea = 40;
        if (kept) pc.keepOut = {base};
        PopulationDirector d(pc, 42);
        walkFeet(d, 0);
        Registry r;
        const std::vector<Candidate> one = {player(1, 0, 0)};
        for (int i = 0; i < 60; ++i) d.step(r, one, 500 * i);
        std::size_t inside = 0, all = 0;
        for (const auto &[id, e] : r.all()) ++all, inside += distance(e.sample.position, base.at) <= base.radius;
        check(kept ? !inside && all > 10 : inside > 0, "keep out: people " + std::to_string(inside) + " of " + std::to_string(all));
        TrafficConfig tc;
        if (kept) tc.keepOut = {base};
        TrafficDirector cars(tc, 7);
        cars.learnRoad("world", {{60, 0, 0}, 0}, 0), cars.learnRoad("world", {{120, 0, 0}, 0}, 0), cars.learnKerb("world", {{40, 5, 0}, 0}, 0);
        check(cars.roadSpotsTotal() == (kept ? 1u : 2u) && cars.parkedSpotsTotal() == (kept ? 0u : 1u), "keep out: lanes and kerbs inside are not used");
    }
}

int main(int argc, char **argv) {
    const std::map<std::string, std::function<void()>> suites = {
        {"winter", winter}, {"standing", standing}, {"crossing", crossing}, {"spawn", spawn}, {"samples", samples}, {"claims", claims}, {"migration", migration},
        {"nearby", nearby}, {"motion-shares", motionShares}, {"road-ahead", roadAhead}, {"street-stays", streetStays}, {"motion-lanes", motionLanes},
        {"driver", driver}, {"caps", caps}, {"interest", interest}, {"scheduler", scheduler}, {"population", population}, {"codec", codec}, {"wire", wire},
        {"parked-policy", parkedPolicy}, {"traffic", traffic}, {"traffic-codec", trafficCodec}, {"traffic-wire", trafficWire}, {"traffic-paint", trafficPaint}, {"open-world", openWorld},
        {"world-sync", worldSync}, {"world-sync-wire", worldSyncWire}, {"churn", churn}, {"traffic-zero", trafficZero},
        {"prewarm", prewarm}, {"landing", landing}, {"dead-zone", deadZone}, {"persistence", persistence}, {"marina", marina}, {"crowded", crowded}, {"busy-square", busySquare}, {"keep-out", keepOut}};
    if (argc > 1) {
        auto it = suites.find(argv[1]);
        if (it == suites.end()) return 2;
        it->second();
    } else {
        for (const auto &[n, f] : suites) f();
    }
    if (failures) return 1;
    std::puts("passed all");
    return 0;
}
