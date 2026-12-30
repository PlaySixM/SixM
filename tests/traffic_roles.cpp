// Shared traffic and parked cars (0.2.43): the game module's pure car rules (adapters/larp/traffic_roles.hpp).
#include "adapters/larp/traffic_roles.hpp"
#include "adapters/larp/motion_estimate.hpp"
#include "adapters/larp/ambient_pressure.hpp"
#include "adapters/larp/npc_roles.hpp"
#include "shared/sync_cadence.hpp"
#include <cstdio>
#include <functional>
#include <iostream>
#include <map>
#include <limits>
#include <string>

using namespace sixm;
using namespace sixm::larp;
using namespace sixm::larp::traffic;

namespace {
int failures = 0;
void check(bool ok, const std::string &what) {
    if (!ok) {
        ++failures;
        std::cerr << "failed: " << what << "\n";
    }
}
WorldVehicleV1 car(std::uint64_t entity, float x, std::uint8_t kind = WorldVehicleV1::kindNpcVehicle,
                   std::uint8_t role = WorldVehicleV1::roleReplica, std::uint8_t intent = 0) {
    WorldVehicleV1 e{};
    e.entity = entity;
    e.generation = 1;
    e.kind = kind;
    e.role = role;
    e.intent = intent;
    e.model = 0x65A46D35B8A9CFADull;
    e.driverModel = kind == WorldVehicleV1::kindNpcVehicle ? 0x2D0764B63AE0CB7Eull : 0;
    e.x = x;
    return e;
}
WorldVehiclesV1 record(std::initializer_list<WorldVehicleV1> list) {
    WorldVehiclesV1 r{};
    r.epoch = 3;
    r.writtenUs = 1000;
    for (const auto &e : list) r.entries[r.count++] = e;
    return r;
}

/// Keys never collide with players, NPC pedestrians or each other.
void keys() {
    const auto c = carKey(42, 0), d = driverKey(42, 3);
    check(c.session != d.session && c.generation == 1 && d.generation == 3 && c.world == 1, "keys: car and driver spaces");
    check(c.session != 0x4E50430000000001ull && d.session != 0x4E50430000000001ull, "keys: not the NPC pedestrian space");
}

void streamPressure() {
    AmbientPressure pressure;
    auto step = [&](unsigned t, float speed = 51.f, bool dark = false) {
        return pressure.step(t, 1, 2, speed, dark);
    };
    step(1000, 10.f);
    for (unsigned i = 0; i < 8; ++i) pressure.note(1000, true);
    check(!step(1200) && !step(1450), "slow misses and speed alone do not suppress the street");
    for (unsigned i = 0; i < 4; ++i) pressure.note(1450, true);
    check(!step(2250), "old model requests expire");
    pressure.note(2300, true);
    pressure.note(2400, true);
    for (unsigned i = 0; i < 3; ++i) pressure.note(2450, false);
    check(!step(2500), "isolated pressure does not pause work");
    pressure.note(2600, false);
    check(step(2600) && pressure.holding(2600), "concurrent model and collision pressure at speed");
    check(pressure.waitForDriver(2600, false, false, true) &&
          !pressure.waitForDriver(2600, false, true, true) && !pressure.waitForDriver(2600, true, false, true) &&
          !pressure.waitForDriver(2600, false, false, false), "only unreserved ambient drivers wait");

    auto patrol = car(6, 51);
    patrol.intent = WorldVehicleV1::intentDriveChase;
    auto wanted = record({car(1, 1), car(2, 2), car(3, 3), car(4, 4), car(5, 5), patrol, car(7, 25, WorldVehicleV1::kindParkedVehicle)});
    wanted.riders = 1;
    wanted.riderStates[0].car = 3;
    wanted.entries[3].jacked = 1;
    const std::vector<Held> held{{1,1,wanted.entries[0].model,true}};
    pressure.deferNew(wanted, held, [&](const auto &e){ return ambientSpawn(e,wanted,5); });
    const auto cars = reservationChoices(held,wanted,{},2);
    check(cars.release.empty() && !cars.create.empty() && cars.create[0] == 5, "in-flight car stays and a patrol still reserves");
    check(!wanted.entries[1].kind && !wanted.entries[6].kind && wanted.entries[2].kind &&
          wanted.entries[3].kind && wanted.entries[4].kind, "passenger, jacked and local cars all bypass");

    WorldEntitiesV1 people{};
    people.count = 3;
    for (unsigned i = 0; i < people.count; ++i) {
        auto &e = people.entries[i];
        e.entity = i+1; e.generation = 1; e.model = 12; e.kind = WorldEntityV1::kindNpcPed;
        e.role = WorldEntityV1::roleOwner; e.intent = WorldEntityV1::intentWander;
    }
    people.entries[2].kind = WorldEntityV1::kindPolicePed;
    const std::vector<npc::Held> heldPeds{{1,1,WorldEntityV1::roleReplica,12,0,false,false}};
    pressure.deferNew(people, heldPeds, AmbientPressure::background);
    const auto peds = npc::plan(heldPeds,people,{},true,{},true);
    check(peds.release.empty() && peds.evict.empty() && peds.convert.size() == 1 &&
          peds.create.size() == 1 && peds.create[0] == 2, "role handover and police survive the pause");
    for (unsigned t = 2650; t <= 3750; t += 50) {
        pressure.note(t,true);
        check(!step(t) && pressure.holding(t) == (t < 3400), "bounded pause with recovery time");
    }
    for (unsigned i = 0; i < 4; ++i) pressure.note(3800,true);
    check(step(3850) && !step(3900, 51.f, true) && !pressure.holding(3900), "curtain prewarm always bypasses pressure");
    step(3950);
    for (unsigned i = 0; i < 4; ++i) pressure.note(3960,true);
    check(!step(3980) && step(4200), "one fast frame is insufficient");
    pressure.step(4210, 1, 3, 51.f, false);
    check(!pressure.holding(4210), "a fresh capture interval inherits no pressure");
    unsigned stopped = 0;
    AmbientPressure drive;
    for (unsigned ms = 1000; ms < 61000; ms += 50) {
        drive.step(ms, 1, 1, 51.f, false);
        if (drive.holding(ms)) ++stopped;
        else drive.note(ms, true);
    }
    check(stopped > 0 && stopped < 800, "a saturated minute still has at least a third of its admission passes");
}

/// Owners first, then nearest; one creation a pass; in-flight and slot caps; releases; role change is in place.
void planning() {
    streamPressure();
    {
        auto e = car(42, 40);
        auto w = record({e});
        check(ambientSpawn(e,w,0) && !ambientSpawn(e,w,42), "local entry outranks background");
        w.riders = 1;
        w.riderStates[0].car = 42;
        check(!ambientSpawn(e,w,0), "remote rider outranks background");
        w.riders = 0;
        e.intent = WorldVehicleV1::intentDriveChase;
        check(!ambientSpawn(e,w,0), "chase outranks background");
        // Only the owner receives chase intent. The observer gets the server
        // siren slot with the dress, even before a paint read.
        auto patrol = car(55,65);
        patrol.hasLook = 1;
        vlook::put(patrol.look,vlook::sirenSlot,1);
        check(!ambientSpawn(patrol,w,0) && !checkSpawnView(false,ambientSpawn(patrol,w,0)),
              "an approaching shared patrol is not deferred forever on the witness screen");
        const auto queue = record({car(21,12),car(22,14),car(23,17),patrol});
        const auto plan = reservationChoices({},queue,{},1);
        check(!plan.create.empty() && plan.create.front()==3, "an observer reserves an arriving patrol before ordinary copies");
        patrol.hasLook=0;
        check(ambientSpawn(patrol,w,0), "ignore stale siren bits without a look");
        patrol.hasLook=1;
        vlook::put(patrol.look,vlook::sirenSlot,0);
        vlook::put(patrol.look,vlook::sirenOnSlot,1);
        check(ambientSpawn(patrol,w,0), "player-operated siren is not server dispatch");
        e.intent = 0;
        e.jacked = 1;
        check(!ambientSpawn(e,w,0), "jacked car outranks background");
        check(ambientSpawn(car(3,20,WorldVehicleV1::kindParkedVehicle),w,0), "parked cars are paced");
        check(!paced(599,600,false,true) && paced(600,600,false,true) && paced(301,600,true,true)
            && paced(301,600,false,false), "actual submission cooldown and curtain bypass");
        const NativePose origin{0,0,0,0}, nearCar{80,0,0,0};
        check(checkSpawnView(false,true) && !checkSpawnView(true,true) && !checkSpawnView(false,false),
            "the camera is asked for every ambient creation in gameplay");
        // Never refused for good from 55 m out, or the road ahead of a driver stays empty for as long as the driver looks at it.
        check(!deferVisible(true,200.f,0) && deferVisible(true,199.f,0) && !deferVisible(false,12.f,0),
              "a car appears in view far away only, any car out of it");
        check(deferVisible(true,120.f,2999) && !deferVisible(true,120.f,3000) && deferVisible(true,60.f,7999) &&
              !deferVisible(true,60.f,8000) && deferVisible(true,54.f,60000) && deferVisible(true,NAN,60000),
              "nearer only after a wait, and never beside the player");
        check(!deferVisible(true,25.f,0,true) && deferVisible(true,24.f,0,true), "behind a house a car is there at once");
        check(!deferVisible(true,80.f,0,false,25.f) && deferVisible(true,79.f,0,false,25.f) && deferVisible(true,120.f,0,false,3.f),
              "a driver's road fills from 80 m, a walker's does not");
        check(streamRetryMs(nearCar,origin)==250 && streamRetryMs({150,0,0,0},origin)==1000,
            "defer unstreamed distant cars outside the ticket pool and retry close cars sooner");
    }
    const auto r = record({car(1, 100), car(2, 20), car(3, 300, WorldVehicleV1::kindNpcVehicle, WorldVehicleV1::roleOwner, 2),
                           car(4, 5, WorldVehicleV1::kindParkedVehicle)});
    auto p = plan({}, r, {0, 0, 0, 0});
    check(p.create.size() == 1 && r.entries[p.create[0]].entity == 3, "plan: the owned car first");
    p = plan({}, r, {0, 0, 0, 0}, 3);
    check(p.create.size() == 2, "plan: in-flight cap 2");
    p = plan({}, r, {0, 0, 0, 0}, 4, 3);
    check(p.create.size() == 3, "plan: ViceHook's own in-flight limit (world-sync fix: ViceHook.remotepeds in_flight 3)");
    p = plan({{3, 1, r.entries[2].model, false}}, r, {0, 0, 0, 0}, 4);
    check(p.create.size() == 2 && r.entries[p.create[0]].entity == 4 && r.entries[p.create[1]].entity == 2, "plan: then nearest first");
    auto choices = reservationChoices({{1,1,r.entries[0].model,true}},r,{},2);
    check(choices.create.size() == 3 && choices.create[0] == 2 && choices.create[1] == 3 &&
          choices.create[2] == 1, "one free ticket can probe past a blocked owner and a visible parked car");
    check(reservationChoices({{1,1,r.entries[0].model,true}},r,{},1).create.empty(),
          "no alternative probes with a saturated ticket pool");
    check(reservationChoices({},r,{},2).create.size() == 3, "bounded admission probes");
    // A role change keeps the car.
    auto r2 = r;
    r2.entries[0].role = WorldVehicleV1::roleOwner;
    p = plan({{1, 1, r.entries[0].model, false}}, r2, {0, 0, 0, 0});
    check(p.release.empty(), "plan: a role change is not a release");
    // Gone, newer generation, other model: released.
    auto r3 = r;
    r3.entries[1].generation = 2;
    r3.entries[3].model = 7;
    p = plan({{1, 1, r.entries[0].model, false}, {2, 1, r.entries[1].model, false}, {4, 1, r.entries[3].model, false}, {9, 1, 5, false}},
             r3, {0, 0, 0, 0});
    check(p.release.size() == 3 && std::find(p.release.begin(), p.release.end(), 1) == p.release.end(), "plan: releases");
    // Slots: maxCars held.
    WorldVehiclesV1 many{};
    many.writtenUs = 1;
    std::vector<Held> held;
    for (unsigned i = 0; i < 40 && i < WorldVehiclesV1::capacity; ++i) {
        many.entries[many.count++] = car(100 + i, float(i));
        if (i < maxCars) held.push_back({100 + i, 1, many.entries[i].model, false});
    }
    check(reservationChoices(held, many, {}, 3).create.empty(), "no fallback probes when the car pool is full");
    check(plan(held, many, {0, 0, 0, 0}, 4).create.empty(), "plan: no more than maxCars");
    // Two creating: none more.
    check(plan({{1, 1, r.entries[0].model, true}, {2, 1, r.entries[1].model, true}}, r, {0, 0, 0, 0}, 4).create.empty(),
          "plan: in-flight counts held creations");
    // Not a car: ignored.
    auto bad = record({car(5, 1)});
    bad.entries[0].kind = 5;
    check(plan({}, bad, {}).create.empty(), "plan: only kinds 6 and 7");
}

/// Drivers: NPC cars have one unless a player entered it; parked cars never.
void drivers() {
    using DS = DriverSeat;
    check(driverSeat(true,false,false,false,false,false,false) == DS::request &&
          driverSeat(true,false,false,true,false,false,false) == DS::wait,
          "distant traffic bootstraps once without assuming its driver is seated");
    check(driverSeat(true,false,true,true,true,true,true) == DS::confirmed &&
          driverSeat(true,false,true,true,true,false,false) == DS::request &&
          driverSeat(true,false,true,true,true,true,false) == DS::wait,
          "only exact driver readback confirms seating, retry only an empty seat");
    check(driverSeat(true,true,true,false,true,false,false) == DS::wait &&
          driverSeat(false,false,true,false,true,false,false) == DS::wait &&
          driverSeat(true,false,true,false,false,false,false) == DS::wait,
          "player claim, ticket loss and unreadable seat prevent NPC entry");
    // r3 review fix 10: the driver goes with its hidden car, never on its own and never longer.
    check(hideDriver(true, true, true, false, false), "drivers: hidden with its car while the paint is waited for");
    check(!hideDriver(false, true, true, false, false), "drivers: shown with the car");
    check(!hideDriver(true, false, true, false, false), "drivers: the car's handle gone: shown");
    check(!hideDriver(true, true, true, true, false), "drivers: jacked (out and fleeing): shown");
    check(!hideDriver(true, true, true, false, true), "drivers: the watchdog showed it once: never hidden again");
    check(!hideDriver(true, true, false, false, false), "drivers: no driver: nothing to hide");
    // 0.2.43 world-sync fix: a driver not seated yet (created above its car) stays hidden, then shows.
    check(hideDriver(false, true, true, false, false, false), "drivers: hidden until seated");
    check(!hideDriver(false, true, true, false, false, true), "drivers: shown once seated");
    check(!hideDriver(false, true, true, true, false, false) && !hideDriver(false, true, true, false, true, false),
          "drivers: jacked or shown by the watchdog: never hidden while unseated");
    check(wantsDriver(car(1, 0)), "drivers: replica NPC car");
    check(wantsDriver(car(1, 0, WorldVehicleV1::kindNpcVehicle, WorldVehicleV1::roleOwner, WorldVehicleV1::intentDriveWander)),
          "drivers: owner drive_wander");
    check(!wantsDriver(car(1, 0, WorldVehicleV1::kindNpcVehicle, WorldVehicleV1::roleOwner, 0)), "drivers: a player entered it");
    check(!wantsDriver(car(1, 0, WorldVehicleV1::kindParkedVehicle)), "drivers: parked");
    auto none = car(1, 0);
    none.driverModel = 0;
    check(!wantsDriver(none), "drivers: no model");
}

/// Report: 10 Hz moving, 1 Hz still; entries and claims; attitude conversion.
void reporting() {
    std::uint64_t next = 0;
    check(!syncDue(next, 0, 0) && syncDue(next, 0, 50) && !syncDue(next, 0, 50), "no repeated samples");
    check(syncDue(next, 99, 50) && !syncDue(next, 100, 50), "no burst after late poll");
    check(syncDue(next, 5000, 50) && next == 5050 && !syncDue(next, 5001, 50), "discard stall backlog");
    unsigned sends = 0, legacy = 0;
    next = 0;
    std::uint64_t oldDeadline = 0;
    for (unsigned frame = 0; frame < 300; ++frame) {
        const auto now = 1000 + frame * 1000 / 30;
        if (syncDue(next, now, 50)) ++sends;
        if (now >= oldDeadline) { ++legacy; oldDeadline = now + 50; }
    }
    check(legacy == 150 && sends == 200, "30 Hz loop preserves 20 Hz driver sampling");
    next = 0;
    unsigned reads = 0, last = 0;
    for (unsigned now = 0; now < 10000; now += 16) {
        if (!syncDue(next, now, ownerPollMs)) continue;
        const auto sequence = now / 100 + 1;
        if (sequence != last) { last = sequence; ++reads; }
    }
    check(reads == 100, "16 ms poll loop observes all 100 distinct owner reports");
    std::vector<Owned> batch(48);
    for (unsigned i = 0; i < batch.size(); ++i) batch[i].entity = i + 1;
    batch.back().failed = true;
    const auto first = report(batch, {}, 1);
    const auto second = report(batch, {}, 2, first.count);
    check(first.count == 32 && second.count == 32 && second.entries[0].entity == 33 &&
          second.entries[15].failed && second.entries[16].entity == 1, "overflow rotates through failures and wraps");
    check(report({}, {}, 3, 32).count == 0, "rotation tolerates an empty batch");
    {
        ParkingWindow w;
        check(!w.offer(7,1000,false,true) && !w.covered(7,1001), "no prewarm before admission");
        check(!w.offer(7,11790,true,false) && !w.offer(7,29999,true,false) && !w.started,
              "18.21s from login to marina placement must not consume the parking window");
        w.echo = w.offer(7,30000,true,true);
        check(w.covered(7,30100), "an admitted game may report a covered lot without a car");
        check(!w.covered(7,29999) && !w.covered(7,30251) && !w.covered(8,30100), "stale and wrong-world echoes rejected");
        w.sent = true;
        check(!w.covered(7,30100) && !w.offer(7,30100,true,true), "single request, no repeat");
        auto old = w.echo;
        auto fresh = w.offer(8,30110,true,true);
        w.echo = old;
        check(!w.covered(8,30110), "old response after a session switch");
        w.echo = fresh;
        check(w.covered(8,30110) && !w.offer(8,30500,true,false) && !w.covered(8,30500) &&
              w.offer(8,45109,true,true) && !w.offer(8,45110,true,true), "capture gap does not renew the new session window");
        w.echo = w.offer(9,0xfffffff0ull,true,true);
        check(w.covered(9,0x100000020ull), "timestamp wraps during the join");
        check(!WorldVehiclesV1{}.parkingOffer && !OwnedVehiclesReportV1{}.parkingEcho, "older zero padding cannot prewarm");
    }
    const NativePose heat{-33.07488f,43.54245f,2.85f,0.f}, far{183.f,43.54245f,2.85f,0.f}, origin{};
    auto distant = releaseRange(&heat,true,far,1000,1500,&origin);
    check(!distant.nearby && distant.metres > 216 && distant.metres < 217,
          "released replica uses native position even when a replacement record is near");
    check(releaseRange(&heat,true,origin,1000,1010,nullptr).nearby,
          "verified origin remains a real location");
    check(releaseRange(&heat,true,origin,0,1010,&heat).metres < 0 &&
          releaseRange(&heat,true,origin,1000,1501,&heat).metres < 0 &&
          releaseRange(&heat,true,origin,1000,999,&heat).metres < 0 &&
          releaseRange(nullptr,true,origin,1000,1001,&heat).metres < 0,
          "missing, expired, future or viewerless samples cannot count as nearby losses");
    check(releaseRange(&origin,true,{0,0,80,0},1,1,nullptr).nearby &&
          !releaseRange(&origin,true,{0,0,81,0},1,1,nullptr).nearby &&
          releaseRange(&origin,true,{0,0,1e8f,0},1,1,nullptr).metres < 0,
          "release range uses height, inclusive 80 m boundary and valid poses");
    auto pending = releaseRange(&heat,false,far,0,1000,&heat);
    check(!pending.nearby && pending.metres == 0, "unshown target never contributes to disappearance count");
    check(!publishable(false,100,100) && !publishable(true,0,100) && !publishable(true,100,601) &&
          !publishable(true,101,100) && publishable(true,100,600),
          "owner samples require running and fresh readback");
    {
        // A car at 20 m/s just taken over: its first read gives no velocity (MotionEstimator needs two), so nothing is
        // reported; the second, 50 ms later, does, and that report carries the car's speed.
        MotionEstimator motion;
        const auto first = motion.observe({0, 0, 0}, 1000000);
        check(!first.source && !publishable(true, 1000, 1000, first.source != 0), "a car just taken over is not reported at a standstill");
        const auto second = motion.observe({1, 0, 0}, 1050000);
        check(second.source && std::abs(second.velocity.x - 20.f) < .01f && publishable(true, 1050, 1050, second.source != 0),
              "its first report carries its speed");
        // The report's own read can come a few ms after the first (npc::reportPass): no slope yet, so no report yet.
        // 4,000 take-overs with the real cadences, estimator and frame times at 30, 60 and 144 fps: never a first
        // report at a standstill.
        std::uint64_t seed = 11;
        const auto random = [&] { seed = seed * 6364136223846793005ull + 1442695040888963407ull; return double(seed >> 11) / double(1ull << 53); };
        for (const double fps : {30., 60., 144.}) {
            unsigned still = 0, reported = 0;
            for (unsigned run = 0; run < 4000; ++run) {
                npc::Cadence reads{readEveryMs}, reports{movingReportMs};
                double t = 1000 + 400 * random();
                for (; t < 1400; t += 1000 / fps) (void)npc::reportPass(reads, reports, std::uint64_t(t));  // the cadences run before the take-over
                MotionEstimator estimator;
                FirstSpeed speed;
                for (unsigned frame = 0; frame < 40; ++frame, t += 1000 / fps * (.9 + .2 * random())) {
                    const auto pass = npc::reportPass(reads, reports, std::uint64_t(t));
                    Vec3f v{};
                    if (pass.read) {
                        const auto m = estimator.observe({float(t * .0139), 0, 0}, std::uint64_t(t * 1000));
                        v = m.source ? m.velocity : Vec3f{};
                        (void)speed.read(m.source != 0, std::uint64_t(t));
                        if (pass.report && publishable(true, std::uint64_t(t), std::uint64_t(t), speed.known)) {
                            ++reported;
                            still += std::abs(v.x) < 1.f;
                            break;
                        }
                    }
                }
            }
            check(reported == 4000 && still == 0, "no first report at a standstill at " + std::to_string(int(fps)) + " fps (" + std::to_string(still) + " of " + std::to_string(reported) + ")");
        }
        FirstSpeed slow;  // a game at 3 fps never gets a slope: its second read, over 300 ms after the first, is taken
        check(!slow.read(false, 1000) && !slow.read(false, 1008) && !slow.read(false, 1300) && slow.read(false, 1333) && slow.known,
              "a game under 4 fps still reports its cars");
        FirstSpeed quick;
        check(!quick.read(false, 1000) && !quick.read(false, 1008) && quick.read(true, 1050), "a slope makes it known");
    }
    ReportState state;
    check(state.dueOnSlot(0, 0), "report: first at once");
    state.published(0, 0);
    check(!state.dueOnSlot(999, 0) && state.dueOnSlot(1000, 0), "report: 1 Hz still");
    check(state.dueOnSlot(100, 8), "report: leaving a parking space");
    state.published(100, 8);
    check(state.dueOnSlot(196, 0) && state.dueOnSlot(296, 0), "report: retry a stop if writing failed");
    state.published(296, 0);
    check(!state.dueOnSlot(396, 0), "report: quiet after confirmed stop");
    for (unsigned fps : {15u, 24u, 30u, 60u, 144u}) {
        npc::Cadence cadence{movingReportMs};
        ReportState moving;
        unsigned reports = 0;
        for (unsigned frame = 0; frame < 10 * fps; ++frame) {
            const auto time = 1000 + frame * 1000 / fps;
            if (cadence.due(time) && moving.dueOnSlot(time, 12)) {
                ++reports;
                moving.published(time, 12);
            }
        }
        // Every slot that has a frame after it: the last frame is at 1000 + (10 fps - 1) * 1000 / fps.
        const unsigned slots = unsigned(((10 * fps - 1) * 1000 / fps) / movingReportMs + 1);
        check(reports == slots && slots >= 95 && slots <= 96,
              "report: every moving slot over 10 seconds at " + std::to_string(fps) + " fps (" + std::to_string(reports) + " of " + std::to_string(slots) + ")");
    }
    Claims c;
    check(c.raise(7, 1, 100) && !c.raise(7, 1, 500) && c.raise(7, 2, 2200), "claims: once per car per 2 s");
    const auto r = report({{7, 9, {1, 2, 3, float(std::numbers::pi / 2)}, 2, -1, {4, 0, 0}, true, false}}, c.pending, 5);
    check(r.valid() && r.count == 1 && r.claims == 2 && r.entries[0].grant == 9 && std::abs(r.entries[0].heading - 90.f) < 1e-3f &&
              r.entries[0].pitch == 2 && r.entries[0].roll == -1 && r.entries[0].created && r.sequence == 5,
          "report: entries and claims");
    check(Claims::reasonFor(true, false, 0, 50, false) == 1 && Claims::reasonFor(false, true, 8, 4, true) == 2 &&
              Claims::reasonFor(false, true, 8, 4, false) == 0 && Claims::reasonFor(false, false, 9, 2, true) == 0 &&
              Claims::reasonFor(false, true, 3, 4, true) == 0,
          "claims: entered, hit, slow, on foot");
    check(!Claims::possibleHit(true, 8, -1) && !Claims::possibleHit(true, 8, 6), "invalid or out-of-range impact");
    {
        Claims wheel;  // the server gave no answer: asked again after 750 ms, as long as the player keeps the wheel
        check(wheel.raise(9, 1, 1000) && !wheel.raise(9, 1, 1700) && wheel.raise(9, 1, 1750) && !wheel.raise(9, 1, 2400) && wheel.raise(9, 1, 2500),
              "claims: taking the wheel is asked again after 750 ms");
        Claims hit;
        check(hit.raise(9, 2, 1000) && !hit.raise(9, 2, 1750) && !hit.raise(9, 2, 2999) && hit.raise(9, 2, 3000), "claims: a hit keeps its 2 s");
        Claims mixed;
        check(mixed.raise(9, 1, 1000) && !mixed.raise(9, 2, 1800) && mixed.raise(9, 2, 3000), "claims: a hit on the car just entered waits 2 s");
        unsigned asked = 0;
        Claims busy;
        for (std::uint64_t t = 0; t < 10000; t += 16) asked += busy.raise(9, 1, t);
        check(asked <= 14, "claims: under two a second however long the wheel is held (" + std::to_string(asked) + " in 10 s)");
    }
    Claims full;
    full.pending.resize(OwnedVehiclesReportV1::claimCapacity);
    check(!full.raise(17,1,1000), "a full report cannot accept a claim");
    full.pending.clear();
    check(full.raise(17,1,1001), "a dropped claim must not consume the cooldown");
    float pitch, roll;
    attitude(.1f, -.05f, 1.f, pitch, roll);
    check(std::abs(pitch - 5.7296f) < 1e-3f && std::abs(roll + 2.8648f) < 1e-3f, "attitude: radians");
    attitude(5.f, 3.f, 180.f / std::numbers::pi_v<float>, pitch, roll);
    check(std::abs(pitch - 5.f) < 1e-3f && std::abs(roll - 3.f) < 1e-3f, "attitude: degrees");
    attitude(5.f, 3.f, 0, pitch, roll);
    check(pitch == 0 && roll == 0, "attitude: unknown units");
}

void gate() {
    const NativePose lane{0,0,1,0}, ahead{0,1,1,0};
    check(conflict(ahead,{3.4f,1,1,0}) && parallelStep(lane,ahead,{3.4f,1,1,0}),
          "adjacent lane permits a local step but not a spawn");
    check(!parallelStep(lane,ahead,{0,4,1,0}) && !parallelStep(lane,ahead,{3.5f,1,1,1.57f}) &&
          !parallelStep(lane,{0,5,1,0},{3.5f,5,1,0}) && !parallelStep(lane,{.6f,1,1,0},{3.5f,1,1,0}),
          "no exemption for front cars, crossing traffic, jumps or merging lanes");
    RoadHeight height;
    NativePose low{0,0,.2f,0};
    check(!height.probe(low,lane,true,0,100) && !height.probe(low,lane,true,0,499) &&
          height.probe(low,lane,true,0,500) && !height.probe(low,lane,true,0,600),
          "probe persistent height loss only and bound retries");
    check(!height.probe(low,lane,false,0,2000) && !height.probe(low,lane,true,0,2001) &&
          !height.probe(low,lane,true,15,2500), "no stale or high speed lift");
    check(RoadHeight::embedded(low,lane,.4f) && !RoadHeight::embedded(low,lane,NAN) &&
          !RoadHeight::embedded(low,lane,0.f) && !RoadHeight::embedded(low,lane,3.f),
          "ground must confirm both embedded body and plausible target");
    RoadRecovery road;
    NativePose distant{0,35,1,0};
    check(road.shorten(lane,distant,{0,2,0},100) && distant.y==3.5f, "follow short point on a straight road");
    distant.y = 35;
    check(!road.shorten(lane,distant,{0,2,0},1100) && distant.y==35 && !road.shorten(lane,distant,{0,2,0},1200),
          "real obstruction returns to checked relocation");
    for (auto goal : {NativePose{0,35,7,0}, NativePose{0,350,1,0}, NativePose{5,35,1,0}, NativePose{0,35,1,1.57f}})
        check(!road.shorten(lane,goal,{0,2,0},1800), "reject overpass, teleport, cross lane or turn");
    check(!road.shorten(lane,distant,{0,0,0},2000) && !road.shorten(lane,distant,{0,-2,0},2200),
          "stopped and reversed vehicles are never carried forward");
    constexpr auto parked = WorldVehicleV1::kindParkedVehicle;
    auto world = record({car(1,20),car(2,40),car(3,60),car(4,80),car(5,100,parked),car(6,120,parked),
                         car(7,140,parked),car(8,150,parked),car(8,100,parked),car(9,151,parked)});
    check(ambient::coveredBay(7,0,0) && !ambient::coveredBay(6,0,0) &&
          !ambient::coveredBay(10,0,3) && !ambient::coveredBay(61,0,0) &&
          !ambient::coveredBay(std::numeric_limits<float>::quiet_NaN(),0,0),
          "covered lot protects player, other levels, distant and unknown positions");
    {
        auto lot = world;
        lot.count = 4;
        for (unsigned i=0;i<4;++i) lot.entries[i]=car(i+1,12.f+i*9,parked);
        check(nearbyLot(lot,{}),"four distinct nearby bays qualify");
        lot.entries[3].entity=2;
        check(!nearbyLot(lot,{}),"duplicate bay cannot qualify");
        lot.entries[3]=car(4,92.f,parked);
        check(!nearbyLot(lot,{}),"another block cannot qualify");
    }
    auto coverage = sharedCoverage(world,{});
    check(coverage.moving == 4 && coverage.parked == 4, "distinct near records include the 150 m boundary");
    ambient::Strict moving, parking;
    coverage.apply(moving,parking,true,true,false,false,100);
    check(!moving.on && !parking.on,"mailbox alone cannot empty the street");
    check(ticketReady(true,false,false,false,false,true,false,100,200) &&
          ticketReady(true,true,true,false,false,false,true,100,200), "parked ticket without handle and seated driver both prove street presence");
    check(!ticketReady(false,false,false,false,false,true,false,100,200) &&
          !ticketReady(true,false,false,true,false,true,false,100,200) &&
          !ticketReady(true,true,false,false,false,true,false,100,200) &&
          !ticketReady(true,true,true,false,true,true,false,100,200) &&
          !ticketReady(true,false,false,false,false,true,false,100,601) &&
          !ticketReady(true,false,false,false,false,false,false,100,200),
          "pending, hidden, unshown, fading, stale and unseated tickets do not prove street presence");
    coverage.apply(moving,parking,true,true,false,true,150);
    check(!moving.on && parking.on, "a verified parked car cannot suppress all moving traffic");
    parking = {};
    coverage.apply(moving,parking,true,true,true,false,160);
    check(moving.on && !parking.on, "a verified driver cannot suppress all local parking");
    coverage.apply(moving,parking,true,true,true,true,200);
    check(moving.on && parking.on,"each stream has replacement records and a confirmed ticket");
    coverage.apply(moving,parking,true,true,false,false,200+ambient::Strict::emptyGraceMs);
    check(!moving.on && !parking.on,"no verified tickets restores native density after grace");
    coverage.apply(moving,parking,true,false,true,true,12000);
    check(moving.on && !parking.on,"server can grant a single class");
    coverage.apply(moving,parking,false,true,true,true,12001);
    check(!moving.on && parking.on,"revoked class releases immediately");
    world.entries[0].driverModel = 0;
    world.entries[1].jacked = 1;
    world.entries[2].z = 160;
    world.entries[3].heading = std::numeric_limits<float>::infinity();
    world.entries[4].model = 0;
    coverage = sharedCoverage(world,{});
    check(!coverage.moving && coverage.parked == 3,"invalid, distant, driverless and jacked records cannot inflate coverage");
    Gate g;
    LotArrival lot;
    check(!lot.suppress(true,false,false,100) && lot.suppress(true,true,false,200) &&
          lot.suppress(true,false,false,8200) && !lot.suppress(true,false,false,10200),
          "lot: no generator refill while first parked tickets load, bounded recovery");
    check(lot.suppress(true,true,false,12000) && !lot.suppress(false,false,false,12001) &&
          !lot.suppress(true,false,false,12002) && lot.suppress(true,true,false,12003) &&
          !lot.suppress(true,false,true,12004), "lot: revoke and ready clear arrival protection");
    check(sameBay({10,10,1,0},{10.3f,10.4f,3,1}) &&
          !sameBay({10,10,1,0},{12.5f,10,1,0}) && !sameBay({10,10,1,0},{10,10,4,0}),
          "lot: reject a stacked copy, preserve adjacent bays and decks");
    check(g.set(true, false) && g.traffic && !g.parked, "gate: traffic on");
    check(!g.set(true, false), "gate: stays on without a new rise");
    check(g.set(true, true) && g.parked, "gate: parked on");
    check(g.suppressBoatsAndTrains() && g.suppressGenerators(), "gate: combined suppression");
    g.set(false, true);
    check(!g.suppressBoatsAndTrains() && g.suppressGenerators(), "gate: losing traffic must not refill bays");
    check(!g.set(false, false) && !g.traffic && !g.suppressGenerators(), "gate: off");
    check(g.set(false, true) && g.suppressGenerators() && !g.suppressBoatsAndTrains(), "gate: late join with only parking");
    g.set(true, false);
    check(!g.suppressGenerators() && !g.suppressBoatsAndTrains(), "gate: traffic alone restores generators");
    WorldVehiclesV1 r{};
    check(!usable(r, 5), "gate: an unwritten record is not usable");
    r.writtenUs = 1000;
    check(usable(r, 2000) && !usable(r, 1000 + staleUs + 1), "gate: stale after 2 s");
}

/// The local player's state toward a shared car: getting in (jacking), seated, getting out; nothing for other cars.
void entering() {
    for (const unsigned fps : {15u,30u,60u,144u}) {
        CorrectionProbe blocked;
        unsigned attempts = 0;
        for (unsigned frame = 0; frame < fps; ++frame) {
            const auto now = 1000u * frame / fps;
            if (blocked.due(now)) { blocked.defer(now); ++attempts; }
        }
        check(attempts >= 7 && attempts <= 10, "bounded retries at low and high frame rates");
    }
    Astray astray;
    check(!astray.leave(39.f, 300.f, 1000) && !astray.leave(60.f, 300.f, 2000) && !astray.leave(70.f, 300.f, 3900) &&
          astray.leave(80.f, 300.f, 4000), "a car that drove off its server position is let go after two seconds");
    check(!astray.leave(500.f, 79.f, 9000) && astray.leave(500.f, 81.f, 9100), "never beside the player");
    check(!astray.leave(10.f, 300.f, 9200) && !astray.leave(60.f, 300.f, 9300), "back near its position starts again");
    astray.back();
    check(!astray.leave(60.f, 300.f, 20000), "a correction that took starts again");
    CorrectionProbe probe;
    check(probe.due(0) && probe.observe(1,{}) < 0, "no receipt before a request");
    probe.defer(10);
    check(!probe.due(109) && probe.due(110) && probe.observe(110,{}) < 0,
          "blocked and unstreamed corrections back off without a receipt");
    probe.sent(120,{1,2,3,0});
    check(probe.reserved(120) && probe.reserved(220) && !probe.due(220) && !probe.reserved(621) && probe.due(621),
          "queued correction reserves its destination while a ticket read is delayed, with a timeout");
    check(probe.observe(120,{}) < 0 && probe.observe(130,{1e8f,0,0,0}) < 0 &&
          probe.observe(180,{4,2,7,0}) == 5 && probe.observe(181,{}) < 0,
          "one later verified 3D residual per accepted correction");
    check(probe.reserved(219) && !probe.reserved(220) && probe.due(220),
          "even an early sample keeps the reservation until the next retry");
    probe.sent(210,{});
    check(probe.observe(711,{}) < 0 && !probe.pending, "expire delayed observations");
    const NativePose parked{4,3,2,1};
    const auto parking = WorldVehicleV1::kindParkedVehicle;
    const NativePose roof{4,3,3.5f,1};
    check(recoverParked(parking,0,true,-2,roof,parked) &&
          recoverParked(parking,0,true,-2,{6,3,2,1},parked) &&
          !recoverParked(parking,0,true,-2,{4,3,2.4f,1},parked) &&
          !recoverParked(parking,0,false,-2,roof,parked) &&
          !recoverParked(parking,0,true,-1,roof,parked) &&
          !recoverParked(parking,0,true,0,roof,parked) &&
          !recoverParked(parking,1,true,-2,roof,parked) &&
          !recoverParked(WorldVehicleV1::kindNpcVehicle,0,true,-2,roof,parked),
          "only displaced empty parked replicas require a checked recovery");
    check(parkedAtRest(parking,0,true,parked,parked,parked,parked) &&
          !parkedAtRest(parking,0,false,parked,parked,parked,parked) &&
          !parkedAtRest(parking,0,true,parked,{4,3,2,0},parked,parked) &&
          !parkedAtRest(parking,0,true,parked,{8,3,2,1},parked,parked) &&
          !parkedAtRest(parking,1,true,parked,parked,parked,parked) &&
          !parkedAtRest(WorldVehicleV1::kindNpcVehicle,0,true,parked,parked,parked,parked),
          "only sleep parked replicas after reaching rest with an unchanged target");
    check(!parkedAtRest(parking,0,true,parked,parked,parked,{7,3,2,1}) &&
          !parkedAtRest(parking,0,true,parked,parked,parked,{4,3,4,1}) &&
          !parkedAtRest(parking,0,true,parked,parked,parked,{4,3,2,0}) &&
          parkedAtRest(parking,0,true,parked,parked,{4,3,2,3.14f},{4,3,2.02f,-3.14f}),
          "a physical shove, stack or spin wakes a parked copy but suspension noise and angle wrap do not");
    auto e9 = car(9,0);
    check(currentBinding(&e9,1,e9.model,WorldVehicleV1::roleReplica,0) &&
          !currentBinding(&e9,2,e9.model,WorldVehicleV1::roleReplica,0) &&
          !currentBinding(&e9,1,e9.model+1,WorldVehicleV1::roleReplica,0) &&
          !currentBinding(nullptr,1,e9.model,WorldVehicleV1::roleReplica,0), "reject stale replica writes between lifecycle passes");
    e9.role = WorldVehicleV1::roleOwner;
    e9.grant = 7;
    check(!currentBinding(&e9,1,e9.model,WorldVehicleV1::roleReplica,0) &&
          !currentBinding(&e9,1,e9.model,e9.role,6) && currentBinding(&e9,1,e9.model,e9.role,7),
          "promotion stops replica follow immediately and rejects old owner grant");
    check(!canApplyTrafficLook(false,{},9,-2) && !canApplyTrafficLook(true,{},9,-1) &&
          !canApplyTrafficLook(true,{9,-1,enterIn},9,-2) && !canApplyTrafficLook(true,{9,-1,enterSeated},9,-2) &&
          canApplyTrafficLook(true,{9,0,enterSeated},9,0) && canApplyTrafficLook(true,{},9,-2),
          "no stale look writes after ticket loss or driver entry, keep passenger and parked updates");
    check(protectDriver({},9,-1) && protectDriver({9,-1,enterIn},9,-2) &&
          protectDriver({9,-1,enterSeated},9,-2) && !protectDriver({9,0,enterSeated},9,0) &&
          !protectDriver({10,-1,enterSeated},9,-2), "native driver survives lost local state without disabling passenger follow");
    check(!localEntering(9,true,true,-2,false,-1,false).flags &&
          !localEntering(9,false,false,-1,true,-2,false).flags, "unknown seats cannot claim the wheel");
    for (int seat=0; seat<6; ++seat) {
        auto approaching = localEntering(9,true,true,seat,false,-1,false);
        auto aboard = localEntering(9,false,false,-1,true,seat,false);
        auto leaving = localEntering(9,false,false,-1,false,seat,true);
        check(approaching.flags == enterIn && !takingWheel(approaching,9) &&
              aboard.seat == seat && !takingWheel(aboard,9) && leaving.seat == seat &&
              !takingWheel(leaving,9), "passenger never ejects the driver");
    }
    check(takingWheel(localEntering(9,true,true,-1,false,-1,false),9) &&
          !takingWheel(localEntering(9,true,false,-1,false,-1,false),9) &&
          takingWheel(localEntering(9,false,false,-1,true,-1,false),9) &&
          !takingWheel(localEntering(9,false,false,-1,true,-1,false),10), "wheel requires matching car and confirmed seat or jack");
    auto e = localEntering(0, true, true, -1, false, -1, false);
    check(!e.car && !e.flags, "entering: not a shared car");
    e = localEntering(9, true, true, -1, false, -1, false);
    check(e.car == 9 && e.flags == (enterIn | enterJack) && e.seat == -1, "entering: jacking the driver's seat");
    e = localEntering(9, true, false, 1, false, -1, false);
    check(e.flags == enterIn && e.seat == 1, "entering: a passenger seat");
    e = localEntering(9, false, false, -1, true, -1, false);
    check(e.flags == enterSeated && e.seat == -1, "entering: seated");
    e = localEntering(9, false, false, -1, false, -1, true);
    check(e.flags == enterOut, "entering: getting out after sitting");
    e = localEntering(9, false, false, -1, false, -1, false);
    check(!e.car, "entering: near the car, not entering");
}

/// A viewer's replica: enter (jack) task once, held until seated; seat-swap after 6 s or without the natives; exit.
void riders() {
    check(holdRider(enterSeated,true,true,true) && holdRider(enterOut,true,true,true) &&
          holdRider(enterIn,true,true,false) && !holdRider(enterOut,true,true,false) &&
          !holdRider(enterIn,true,false,false), "rider hold lasts through seated frames and ends on exit or lost car");
    check(!validRiderSeat(0,enterIn | enterJack) && !validRiderSeat(-2,enterIn) &&
          validRiderSeat(-1,enterIn | enterJack) && validRiderSeat(2,enterSeated), "no invalid seats or passenger jacks");
    using A = RiderAction;
    check(sharedPassenger({91,0,enterIn},91,-2) && sharedPassenger({91,1,enterSeated},91,-2) &&
          sharedPassenger({},91,0) && !sharedPassenger({91,0,enterSeated},91,-1) &&
          !sharedPassenger({91,0,enterSeated},92,-2) && !sharedPassenger({91,0,enterOut},91,-2),
          "passenger shuffle guard only for active shared passenger");
    check(riderAction(enterSeated,true,true,true,true,30,true,true) == A::seat &&
          riderAction(enterSeated,true,false,true,true,30,true,true) == A::none,
          "same car, wrong seat with empty destination needs correction");
    check(riderAction(enterIn | enterJack, true, true, false, false, 0, true) == A::enterJacking, "riders: jack task");
    check(riderAction(enterIn, true, true, false, false, 0, true) == A::enter, "riders: enter task");
    check(riderAction(enterIn, true, true, false, true, 1000, true) == A::none, "riders: tasked once");
    check(riderAction(enterIn, true, true, false, true, seatFallbackMs, true) == A::seat, "riders: seat-swap after 6 s");
    check(riderAction(enterIn | enterJack, true, true, false, false, 0, false) == A::seat, "riders: seat-swap without the natives");
    check(riderAction(enterSeated, true, true, false, true, 0, true) == A::seat, "riders: seated state lands: seat it");
    check(riderAction(enterSeated, true, true, true, true, 0, true) == A::none, "riders: already in");
    check(riderAction(enterOut, true, true, true, false, 0, true) == A::exit, "riders: exit task");
    check(riderAction(enterOut, true, true, true, false, 0, false) == A::unseat, "riders: exit without the native");
    check(riderAction(enterIn, false, true, false, false, 0, true) == A::none && riderAction(enterIn, true, false, false, false, 0, true) == A::none,
          "riders: no replica or no car: nothing");
}

/// Player reports of 2026-12-25: a car nobody drives put the player on the passenger side, then threw them out.
void emptyCars() {
    // A copy's driver's door as ViceHook leaves it (locked by every seating at the wheel) and as the game module sets it.
    struct Copy {
        bool door{};  // locked
        enum Who { nobody, npc, player, local } wheel{nobody};
        void seat(Who w) { wheel = w; door = w == npc || w == player; }
        void pass(bool playerAtWheel) { door = driverDoorLocked(playerAtWheel, wheel != nobody, wheel == npc || wheel == local); }
    } c;
    c.seat(Copy::npc);
    c.pass(false);
    check(!c.door, "door: a car with an NPC driver is jacked at the driver's door");
    c.wheel = Copy::nobody;
    c.pass(false);
    check(!c.door, "door: its driver gone, the empty car opens at the driver's door");
    c.seat(Copy::player);
    c.pass(true);
    check(c.door, "door: locked while another player drives");
    c.pass(false);
    check(c.door, "door: a player whose reports are late keeps the wheel");
    c.wheel = Copy::nobody;
    c.pass(true);
    check(c.door, "door: a player at the wheel who is not shown yet keeps it");
    c.pass(false);
    check(!c.door, "door: the player got out: open again");

    auto r = record({car(9, 0), car(10, 5)});
    const auto &e = r.entries[0];
    check(mayPlaceDriver(r, e, {}, -2), "driver: an NPC car nobody touches gets its driver");
    for (int seat = -1; seat < 4; ++seat)
        check(!mayPlaceDriver(r, e, {}, seat) && !mayPlaceDriver(r, e, {9, std::int8_t(seat), enterIn}, -2) &&
              !mayPlaceDriver(r, e, {9, std::int8_t(seat), enterSeated}, -2),
              "driver: none is put at the wheel while the player gets in or slides over from seat " + std::to_string(seat));
    check(mayPlaceDriver(r, e, {9, 0, enterOut}, -2) && mayPlaceDriver(r, e, {10, 0, enterSeated}, -2),
          "driver: getting out, or in another car, changes nothing");
    check(!localAboard({}, 9, -2) && !localAboard({}, 0, -2), "aboard: on foot");
    auto taken = r;
    taken.entries[0].jacked = 1;
    check(!mayPlaceDriver(taken, taken.entries[0], {}, -2), "driver: a jacked car gets no new one");

    // The slide over to the wheel is stopped only for another player's wheel.
    check(!wheelHeld(r, 9) && !wheelHeld(r, 0), "wheel: free");
    r.riders = 1;
    r.riderStates[0] = {40, 9, 0, enterSeated, {}};
    check(!wheelHeld(r, 9), "wheel: another passenger does not hold it");
    r.riderStates[0].seat = -1;
    check(wheelHeld(r, 9) && wheelHeld(r, 9, false) && !wheelHeld(r, 10) && !mayPlaceDriver(r, e, {}, -2), "wheel: another player drives");
    r.riderStates[0].flags = enterIn;
    check(wheelHeld(r, 9) && !wheelHeld(r, 9, false), "wheel: getting in holds it, but does not lock the door on their own copy");
    r.riderStates[0].flags = enterOut;
    check(!wheelHeld(r, 9), "wheel: free once they get out");

    // 20 players in cars: the car beside the player is never left out.
    struct State { std::uint64_t car; std::int8_t seat; std::uint8_t flags; };
    struct Heard { State state; std::uint64_t ms; };
    std::map<std::uint64_t, Heard> riders;
    for (std::uint64_t i = 1; i <= 20; ++i) riders[i] = {{100 + i, -1, enterSeated}, 5000};
    riders[21] = {{121, -1, enterSeated}, 2000};
    WorldVehiclesV1 full{};
    fillRiders(full, riders, 5100, [](std::uint64_t id) { return float(121 - id); });
    check(full.riders == WorldVehiclesV1::riderCapacity && wheelHeld(full, 120) && wheelHeld(full, 105) && !wheelHeld(full, 104) &&
          !wheelHeld(full, 121), "riders: the nearest cars' players, fresh ones only");
}

/// The jacked driver: pulled out by the jack (or told to leave after 2.5 s), flees, is gone after 20 s.
void jacked() {
    using D = DriverAction;
    check(jackedDriver(true, false, false, 0) == D::none, "jacked: the jack animation first");
    check(jackedDriver(true, false, false, leaveAfterMs) == D::leave, "jacked: leave when still in");
    check(jackedDriver(false, false, false, 100) == D::flee, "jacked: out: flee");
    check(jackedDriver(false, true, true, 5000) == D::none, "jacked: fleeing");
    check(jackedDriver(true, true, false, fleeAfterMs) == D::flee, "jacked: stuck in: flee anyway");
    check(jackedDriver(false, true, true, releaseAfterMs) == D::release, "jacked: gone after 20 s");
    // Paint: owners read once after it settled, only without a server look.
    check(!parkedConflict({0,0,0,0},{3.1f,0,0,3.14159f}) &&
          !parkedConflict({0,0,0,1.5708f},{0,3.1f,0,1.5708f}) &&
          parkedConflict({0,0,0,0},{0,3.1f,0,0}) && parkedConflict({0,0,0,0},{3.1f,0,0,1.57f}) &&
          parkedConflict({0,0,0,0},{2.8f,0,0,0}), "parallel parking bays only, preserve overlap and crossing guards");
    check(conflict({0,0,0,0},{1,1,0,0}) && !conflict({0,0,0,0},{7,0,0,0}) &&
          !conflict({0,0,0,0},{0,0,4,0}), "traffic: overlap, free lane and overpass");
    check(immediateReveal(10.f,false) && !immediateReveal(11.f,false) && immediateReveal(80.f,false,30.f) && immediateReveal(105.f,true) &&
              !immediateReveal(90.f,false,30.f) && !immediateReveal(70.f,false),
          "collidable nearby traffic and occupied cars never wait for paint or fade in");
    check(resolveAgainMs(0) == 40 && resolveAgainMs(1500) == 40 && resolveAgainMs(1501) == 500, "a new car's handle is looked for at once");
    check(!alreadySeen(100, 90.f, true) && !alreadySeen(400, 40.f, true) && !alreadySeen(400, 90.f, false) && alreadySeen(400, 90.f, true),
          "only a far car seen for a while is not hidden any more");
    check(waitForTrafficPaint(true, false, true, true, false, 2499) && waitForTrafficPaint(true, false, false, true, false, 900, true),
          "paint: unseen until its look holds or its first preset is on");
    check(!waitForTrafficPaint(true, false, true, true, false, 2500) &&
          !waitForTrafficPaint(true, false, false, true, false, 0) &&
          !waitForTrafficPaint(true, false, true, false, false, 0) &&
          !waitForTrafficPaint(true, true, true, true, false, 10) &&
          !waitForTrafficPaint(true, false, true, true, true, 10), "paint: never hide missing, late, unsupported or finished paint");
    check(readPaintNow(true, false, true, false, paintReadAfterMs), "paint: owner reads");
    check(!readPaintNow(false, false, true, false, 5000) && !readPaintNow(true, true, true, false, 5000) &&
              !readPaintNow(true, false, false, false, 5000) && !readPaintNow(true, false, true, true, 5000) &&
              !readPaintNow(true, false, true, false, 100),
          "paint: not a replica, not with a look, not without a handle, once, after settling");
}
}  // namespace

int main(int argc, char **argv) {
    const std::map<std::string, std::function<void()>> suites = {
        {"keys", keys}, {"plan", planning}, {"drivers", drivers}, {"report", reporting}, {"gate", gate},
        {"entering", entering}, {"riders", riders}, {"jacked", jacked}, {"empty-cars", emptyCars}};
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
