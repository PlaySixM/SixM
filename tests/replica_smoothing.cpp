// 0.2.43 smooth replicas (adapters/larp/replica_smoothing.hpp, client/npc_entities.hpp NpcPoseWindow, remote_lease.hpp
// DressHold): the two-client test 2026-12-18 ("traffic moves in blocks", "NPCs glide", "the passenger's ride
// stutters", "NPCs change clothes"), replayed headlessly: samples taken every 100 ms by the owner, relayed on a 20 Hz
// server tick and stamped with their arrival time, as the viewing client and game see them.
#include "adapters/larp/replica_smoothing.hpp"
#include "adapters/larp/ped_follow.hpp"
#include "adapters/larp/remote_lease.hpp"
#include "client/npc_entities.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

using namespace sixm;
using namespace sixm::larp;

namespace {

void check(bool ok, const std::string &what) {
    if (!ok) throw std::runtime_error("failed: " + what);
}

/// A sample as the game sees it: the owner's pose at `takenUs`, arriving (poseUs) at `arrivedUs`.
struct Arrival {
    std::uint64_t takenUs{}, arrivedUs{};
};
/// Owner samples every 100 ms, relayed on the next 50 ms tick after a network delay of 30 ms +- 25 ms (a fixed,
/// repeatable pattern): arrivals 50, 100 or 150 ms apart, as in the live logs.
std::vector<Arrival> arrivals(std::uint64_t untilUs) {
    std::vector<Arrival> out;
    const int jitter[] = {0, 22, -18, 25, -25, 8, 17, -9, 24, -21, 3, -24};
    std::uint64_t lastArrived = 0;
    for (std::uint64_t t = 0, i = 0; t < untilUs; t += 100000, ++i) {
        const std::uint64_t atServer = std::uint64_t(std::int64_t(t) + 30000 + jitter[i % 12] * 1000);
        std::uint64_t relayed = (atServer / 50000 + 1) * 50000;
        if (relayed <= lastArrived) relayed = lastArrived + 50000;
        lastArrived = relayed;
        out.push_back({t, relayed + 5000});
    }
    return out;
}

/// The game's lead (vehicle_follow.hpp leadPose, without its Windows clock).
NativePose lead(NativePose pose, Vec3f v, float yawRate, std::uint64_t poseUs, std::uint64_t nowUs, std::uint64_t capUs) {
    if (!poseUs || nowUs <= poseUs) return pose;
    const float s = float(std::min<std::uint64_t>(nowUs - poseUs, capUs)) / 1e6f;
    return {pose.x + v.x * s, pose.y + v.y * s, pose.z + v.z * s, wrapSmoothRadians(pose.radians + yawRate * s)};
}

/// The led target the game had on each 16 ms frame (the newest arrived sample, led by `velocity` up to `capUs`), and the
/// smoothed one; returns the worst frame-to-frame step deviation from the true motion for both.
struct Deviation {
    float raw{}, smooth{}, lagMean{};
};
Deviation replay(float speed, std::uint64_t capUs, float yawRate = 0.f) {
    const auto in = arrivals(6000000);
    auto truth = [&](std::uint64_t us) {
        const float s = float(us) / 1e6f;
        if (yawRate == 0.f) return NativePose{speed * s, 0.f, 0.f, 0.f};
        const float r = speed / yawRate, a = yawRate * s;
        return NativePose{r * std::sin(a), r * (1.f - std::cos(a)), 0.f, wrapSmoothRadians(a)};
    };
    auto velocityAt = [&](std::uint64_t us) {
        const float a = yawRate * float(us) / 1e6f;
        return Vec3f{speed * std::cos(a), speed * std::sin(a), 0.f};
    };
    TargetSmoother smoother;
    Deviation d;
    NativePose lastRaw{}, lastSmooth{};
    bool have = false;
    std::size_t next = 0, newest = 0;
    float lagSum = 0;
    unsigned lagN = 0;
    for (std::uint64_t now = 1000000; now < 5800000; now += 16000) {
        while (next < in.size() && in[next].arrivedUs <= now) newest = next++;
        const auto &a = in[newest];
        const Vec3f v = velocityAt(a.takenUs);
        const NativePose led = lead(truth(a.takenUs), v, yawRate, a.arrivedUs, now, capUs);
        const NativePose sm = smoother.step(led, v, yawRate, now);
        if (have) {
            const float ideal = speed * .016f;  // what the true motion moves in one frame
            d.raw = std::max(d.raw, std::abs(std::hypot(led.x - lastRaw.x, led.y - lastRaw.y) - ideal));
            d.smooth = std::max(d.smooth, std::abs(std::hypot(sm.x - lastSmooth.x, sm.y - lastSmooth.y) - ideal));
        }
        lagSum += std::hypot(sm.x - led.x, sm.y - led.y);
        ++lagN;
        lastRaw = led, lastSmooth = sm, have = true;
    }
    d.lagMean = lagSum / float(lagN);
    return d;
}

void blocks() {
    // A car at 12 m/s: the led target jumped by up to 0.6 m at a sample (the copy surged at 5/s x 0.6 m = 3 m/s);
    // smoothed, no frame moves more than 6 cm off the true frame step.
    const auto car = replay(12.f, pedMaxLeadUs);
    std::cout << "car 12 m/s: worst frame step off " << car.raw << " m raw, " << car.smooth << " m smoothed, lag " << car.lagMean << " m\n";
    check(car.raw > .3f, "the arrival jitter is in the raw led target");
    check(car.smooth < .25f * car.raw && car.smooth < .08f, "the smoothed target moves evenly");
    check(car.lagMean < .4f, "the smoothed target stays with the led one");
    // A walker at 1.4 m/s with the NPC lead cap.
    const auto walk = replay(1.4f, replicaMaxLeadUs);
    check(walk.smooth < .02f && walk.smooth <= walk.raw, "a walker's target moves evenly");
    // On a curve (a car turning at 0.4 rad/s): the heading led and blended too.
    const auto turn = replay(10.f, replicaMaxLeadUs, .4f);
    check(turn.smooth < .3f * turn.raw, "a turning car's target moves evenly");
}

void steadyNoLag() {
    TargetSmoother s;
    NativePose out{};
    for (std::uint64_t us = 0; us <= 2000000; us += 16000) out = s.step({5.f * float(us) / 1e6f, 0, 0, 0}, {5, 0, 0}, 0.f, us);
    check(std::abs(out.x - 10.f) < 1e-3f, "a steadily moving target is followed with no lag");
}

void snapsAndGaps() {
    static_assert(!std::is_aggregate_v<RemoteArrival>);
    NpcEntities::Npc car{};
    car.vehicle = true;
    car.kind = entityParkedVehicle;
    check(car.mayReportPaint(), "dormant parking can nominate its first colour");
    car.paint = "FDB508CB:00000007";
    check(!car.mayReportPaint(), "parked replica respects an existing paint decision");
    car.paint.clear();
    car.kind = entityNpcVehicle;
    check(!car.mayReportPaint(), "a moving replica cannot nominate paint");
    car.owner = true;
    check(car.mayReportPaint(), "the moving owner can still send its paint");
    RemoteArrival arrival;
    arrival.reservedInterval=3;
    check(!arrival.obsolete(3) && !arrival.obsolete(0) && arrival.obsolete(5),"arrest invalidates a pending reservation only after new capture");
    check(!arrival.rejected(100) && !arrival.rejected(1099) && arrival.rejected(1100),"a stuck submission must retry with a fresh ticket");
    arrival={};
    check(arrival.wait(true,430,1000) && arrival.wait(true,150,50000), "distant actor waits for terrain");
    check(arrival.wait(true,80,51000) && !arrival.wait(false,77,51050), "arrival uses loaded terrain immediately");
    check(arrival.wait(true,25,52000) && !arrival.wait(true,25,52600), "nearby actor has a bounded wait");
    check(!arrival.wait(false,410,53000), "loaded distant player is not range culled");
    check(trafficLead(0, 500000).weight == 0 && trafficLead(200, 199).elapsedUs == 0, "unknown and future car stamps");
    check(trafficLead(1, 150001).weight == 1 && trafficLead(1, 250001).weight == .5f, "traffic jitter and taper");
    check(trafficLead(1, 350001, trafficMaxLeadUs).weight == 1 && trafficLead(1, 450001, trafficMaxLeadUs).weight == .5f,
          "a steady server car: one stalled packet, then the same taper");
    check(trafficLeadCapUs(0.f) == trafficMaxLeadUs && trafficLeadCapUs(.05f) == trafficMaxLeadUs && trafficLeadCapUs(.3f) == replicaMaxLeadUs &&
          trafficLeadCapUs(-.3f) == replicaMaxLeadUs && trafficLeadCapUs(NAN) == replicaMaxLeadUs,
          "turning: carried 250 ms at most");
    check(replicaTravelFresh(1000, 251000) && !replicaTravelFresh(1000, 251001) && !replicaTravelFresh(0, 5) && !replicaTravelFresh(9, 5),
          "a blocked copy is placed on only towards fresh news");
    for (const auto hz : {15, 30, 60, 144}) {
        TrafficLead last{0, 1};
        for (unsigned frame = 1; frame <= 90u * hz; ++frame) {
            const auto age = frame * 1000000ull / hz;
            const auto next = trafficLead(1, 1 + age);
            check(next.elapsedUs >= last.elapsedUs && next.elapsedUs <= replicaMaxLeadUs && next.weight <= last.weight,
                  "missing traffic sample never reverses or overruns");
            if (age >= 350000)
                check(next.elapsedUs == replicaMaxLeadUs && next.motion({40,20,1}).x == 0, "no continuing drive on stale car");
            const auto steady = trafficLead(1, 1 + age, trafficMaxLeadUs);
            check(steady.elapsedUs <= trafficMaxLeadUs && (age < 550000 || (steady.elapsedUs == trafficMaxLeadUs && steady.motion({40,20,1}).x == 0)),
                  "nor on a steady one, 200 ms later");
            last = next;
        }
    }
    check(replicaVelocity({1,2,3}, 1000000, 1200000).x == 1, "200 ms sample jitter preserves the walking task");
    check(replicaVelocity({1,2,3}, 1000000, 1600000).x == 0, "stale sample no longer drives an NPC beyond its held target");
    check(replicaVelocity({1,2,3}, 0, 1600000).y == 0, "missing timestamp supplies no travel velocity");
    check(replicaVelocity({1,2,3}, 1600001, 1600000).z == 3, "future sample avoids unsigned age underflow");
    TargetSmoother s;
    (void)s.step({0, 0, 0, 0}, {}, 0.f, 0);
    (void)s.step({0, 0, 0, 0}, {}, 0.f, 16000);
    auto out = s.step({50, 0, 0, 0}, {}, 0.f, 32000);  // a teleport
    check(out.x == 50.f && s.snaps == 1, "a teleport is taken at once");
    out = s.step({52, 0, 0, 0}, {}, 0.f, 48000);  // 2 m off: blended, but never more than the lag limit behind
    check(out.x > 50.f && 52.f - out.x <= TargetSmoother::lagBaseM + 1e-4f, "a jump is blended within the lag limit");
    out = s.step({60, 0, 0, 0}, {}, 0.f, 48000 + 400000);  // a 400 ms hitch: starts again at the target
    check(out.x == 60.f, "after a long gap the target is taken as it is");
    // Headings across +-pi.
    TargetSmoother h;
    (void)h.step({0, 0, 0, 3.1f}, {}, 0.f, 0);
    out = h.step({0, 0, 0, -3.1f}, {}, 0.f, 16000);
    check(out.valid() && std::abs(out.radians) > 3.f, "a heading across pi turns the short way");
}

void yawRate() {
    // A car on a 25 m circle at 10 m/s (0.4 rad/s), samples as they arrive.
    const float speed = 10.f, w = .4f;
    SampleYawRate y;
    float rate = 0;
    for (const auto &a : arrivals(4000000)) {
        const float t = float(a.takenUs) / 1e6f, r = speed / w;
        rate = y.observe({r * std::sin(w * t), r * (1.f - std::cos(w * t)), 0.f, wrapSmoothRadians(w * t)}, a.arrivedUs, speed);
    }
    check(std::abs(rate - w) < .05f, "the turn rate is read from the samples (" + std::to_string(rate) + ")");
    // The client rewrites the newest sample on every pass, its poseUs a millisecond off each time: still the same sample.
    const float t = 4.f, r = speed / w;
    const NativePose same{r * std::sin(w * t), r * (1.f - std::cos(w * t)), 0.f, wrapSmoothRadians(w * t)};
    (void)y.observe(same, 4100000, speed);
    for (std::uint64_t k = 1; k < 10; ++k) rate = y.observe(same, 4100000 + (k % 2) * 1000, speed);
    check(std::abs(rate - w) < .08f, "a sample written again is not a new one (" + std::to_string(rate) + ")");
    for (std::uint64_t i = 1; i < 6; ++i) rate = y.observe({0, 0, 0, .3f * float(i)}, 5000000 + i * 100000, .2f);
    check(rate == 0.f, "a stopped car does not turn");
}

void fairOrder() {
    // 25 replicas within 150 m, a budget for 20 a frame. Nearest first left the 5 furthest unfollowed for good; the new
    // order follows each at least every other frame.
    struct P { float d; std::uint64_t followed; };
    for (bool fair : {false, true}) {
        std::vector<P> ps;
        for (int i = 0; i < 25; ++i) ps.push_back({float(5 + 5 * i), 0});
        std::uint64_t worst = 0;
        for (std::uint64_t now = 1000000; now < 3000000; now += 40000) {  // 25 fps
            std::vector<P *> due;
            for (auto &p : ps) due.push_back(&p);
            std::sort(due.begin(), due.end(), [&](const P *a, const P *b) {
                return fair ? pedFollowBefore(a->d, now - a->followed, b->d, now - b->followed) : a->d < b->d;
            });
            for (std::size_t k = 0; k < 20; ++k) due[k]->followed = now;
            if (now > 1200000)
                for (const auto &p : ps) worst = std::max(worst, now - p.followed);
        }
        if (!fair) check(worst > 1000000, "nearest first starves the furthest");
        else check(worst <= 80000, "every replica is followed at least every other frame (" + std::to_string(worst) + " us)");
    }
}

void poseWindow() {
    // A person walking at 1.4 m/s; its owner's samples relayed 1, 2 or 3 ticks apart (20 Hz).
    const float speed = 1.4f;
    NpcPoseWindow win;
    Id lastTick = 0;
    float worstPair = 0, worstWindow = 0;
    Pose last{};
    unsigned n = 0;
    for (const auto &a : arrivals(5000000)) {
        const Id tick = a.arrivedUs / 50000;
        const Pose p{speed * float(a.takenUs) / 1e6f, 0, 0, 0};
        const auto v = win.push(p, tick, 20);
        if (n++ >= 4) {
            const float pair = (p.x - last.x) / (float(tick - lastTick) / 20.f);
            worstPair = std::max(worstPair, std::abs(pair - speed) / speed);
            worstWindow = std::max(worstWindow, std::abs(v.x - speed) / speed);
        }
        last = p, lastTick = tick;
    }
    std::cout << "walk velocity error: last pair " << worstPair * 100 << "%, window " << worstWindow * 100 << "%\n";
    check(worstPair >= .5f, "the last pair alone is off by half or more");
    check(worstWindow <= .3f, "the window keeps the velocity within 30%");
    // A correction (a jump) starts again, a long silence too.
    NpcPoseWindow j;
    (void)j.push({0, 0, 0, 0}, 100, 20);
    auto v = j.push({20, 0, 0, 0}, 102, 20);
    check(v.x == 0.f, "a jump is a correction, not a walk");
    v = j.push({20.5f, 0, 0, 0}, 140, 20);
    check(v.x == 0.f && j.count == 1, "a long silence starts again");
}

void dressHold() {
    DressHold h;
    check(h.hidden(false, 1000, 6000) && h.hidden(false, 6000, 6000), "held while not dressed");
    check(!h.hidden(false, 7000, 6000), "shown after its limit");
    DressHold d;
    check(d.hidden(false, 1000, 6000) && !d.hidden(true, 1400, 6000) && !d.hidden(false, 1500, 6000), "shown once dressed, for good");
    DressHold fighter;
    check(fighter.hidden(false, 1000) && !fighter.hidden(false, 1050, 0) && !fighter.hidden(false, 1100),
          "combat releases the outfit hold immediately and holstering never hides the same body");
    fighter.reset();
    check(!fighter.hidden(false, 2000, 0), "visible even when armed on first sight");
    DressHold p;  // players keep their 3 s
    check(p.hidden(false, 1000) && !p.hidden(false, 4000), "a player's hold is 3 s");
}

}  // namespace

int main(int argc, char **argv) try {
    const std::map<std::string, void (*)()> suites = {{"blocks", blocks}, {"steady", steadyNoLag}, {"snaps", snapsAndGaps},
                                                      {"yaw", yawRate},   {"order", fairOrder},    {"window", poseWindow},
                                                      {"dress", dressHold}};
    if (argc != 2) {
        for (const auto &[name, suite] : suites) suite();
        std::cout << "passed all\n";
        return 0;
    }
    suites.at(argv[1])();
    std::cout << "passed " << argv[1] << '\n';
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
