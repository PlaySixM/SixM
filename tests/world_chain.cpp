// The server's people and cars, end to end and deterministic: one car and one person that one game runs, through
// every hop to another game, with the real code of each hop.
//
//   owner game frame    the owned poses read every 50 ms, their velocity by MotionEstimator, reported on the game's
//                       cadences (npc::Cadence, traffic::ReportState, npc::reportPass)
//   mailbox             latest value; the owner's client polls it (syncDue, ownerPollMs)
//   uplink              half the round trip plus jitter, in order (TCP: a lost record holds back the ones behind it)
//   server              the record limit (world::admitSampleRecord), Registry::submit on arrival, a tick every 50 ms,
//                       Scheduler::pick, the pose that goes out (world::relayedSample)
//   downlink            as the uplink
//   viewer client       RenderClock, NpcEntities::apply (the person's velocity: NpcPoseWindow), the pose's time
//   mailbox             pose, velocity and the time the pose is for (as NpcChannel / CarChannel write it)
//   viewer game frame   trafficLead + SampleYawRate + TargetSmoother (a car), leadPed + TargetSmoother (a person)
//
// tests/replica_smoothing.cpp feeds the smoothers arrival times it makes up; nothing measured what the whole chain does
// to a sample's age. This does, against the ground truth:
//   lag          the constant delay that best explains what is drawn (reported, then taken out)
//   error        the drawn target against the truth at that lag: what is left is the sample-to-sample wobble
//   speed error  the drawn target's speed against the truth's: the surges ("traffic moves in blocks")
//   gaps         times the viewer waited over 180 ms for a car's next sample while it moved; records the server dropped
// The follower that steers the game's car or ped to the target is not part of this (it needs the game).
//
// Suites: "table" prints before / after for every scenario, "ablate" each change alone, "mixed-versions" a new client on
// an old server and the reverse, "records" the record limit on its own; "gate" fails when the chain falls back.
#define _CRT_SECURE_NO_WARNINGS
#include "adapters/larp/motion_estimate.hpp"
#include "adapters/larp/npc_roles.hpp"
#include "adapters/larp/ped_follow.hpp"
#include "adapters/larp/replica_smoothing.hpp"
#include "adapters/larp/traffic_roles.hpp"
#include "client/npc_entities.hpp"
#include "client/render_clock.hpp"
#include "server/entity_registry.hpp"
#include "server/sample_window.hpp"
#include "server/world_motion.hpp"
#include "shared/sync_cadence.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <deque>
#include <functional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace sixm;
using sixm::larp::NativePose;
using sixm::larp::Vec3f;

namespace {
void check(bool ok, const std::string &what) {
    if (!ok) throw std::runtime_error("failed: " + what);
}
constexpr float pi = 3.14159265f;

// ---- ground truth ---------------------------------------------------------------------------------------------------
struct Truth {
    float x{}, y{}, degrees{};  ///< server frame, heading clockwise from +y
};
struct Track {
    std::vector<Truth> at;  // index: ms
    Truth operator()(double ms) const {
        if (ms <= 0) return at.front();
        const auto i = std::size_t(ms);
        if (i + 1 >= at.size()) return at.back();
        const float f = float(ms - double(i));
        const auto &a = at[i], &b = at[i + 1];
        return {a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f, b.degrees};
    }
    float speed(double ms) const {
        const auto a = (*this)(ms - 25), b = (*this)(ms + 25);
        return std::hypot(b.x - a.x, b.y - a.y) * 20.f;
    }
};
/// Speed (m/s) and turn rate (degrees per second, clockwise) wanted at each moment; the speed changes by `accel` at most.
Track makeTrack(unsigned ms, const std::function<std::pair<float, float>(double)> &want, float accel) {
    Track t;
    t.at.resize(ms + 1);
    Truth p{};
    float v = 0;
    for (unsigned i = 0; i <= ms; ++i) {
        const auto [speed, turn] = want(i / 1000.0);
        v += std::clamp(speed - v, -accel / 1000.f, accel / 1000.f);
        p.degrees = std::remainder(p.degrees + turn / 1000.f, 360.f);
        t.at[i] = p;
        const float a = p.degrees * pi / 180.f;
        p.x += v * std::sin(a) / 1000.f;
        p.y += v * std::cos(a) / 1000.f;
    }
    return t;
}
Track steady(float mps, unsigned ms) {
    return makeTrack(ms, [=](double) { return std::pair{mps, 0.f}; }, 1000.f);
}
/// A car in town: pulls away, cruises at 50 km/h, takes a bend, brakes to a stop at a light, pulls away again.
Track town(unsigned ms) {
    return makeTrack(ms, [](double t) {
        const double phase = std::fmod(t, 20.0);
        if (phase < 8) return std::pair{13.9f, 0.f};
        if (phase < 11) return std::pair{13.9f, 30.f};   // a 90 degree bend in 3 s
        if (phase < 13) return std::pair{13.9f, 0.f};
        if (phase < 17) return std::pair{0.f, 0.f};      // the light
        return std::pair{13.9f, 0.f};
    }, 4.f);
}
/// A person: walks, turns a corner, stops to look at something, walks on.
Track stroll(unsigned ms) {
    return makeTrack(ms, [](double t) {
        const double phase = std::fmod(t, 16.0);
        if (phase < 6) return std::pair{1.3f, 0.f};
        if (phase < 7) return std::pair{1.3f, 90.f};
        if (phase < 10) return std::pair{1.3f, 0.f};
        if (phase < 12.5) return std::pair{0.f, 0.f};
        return std::pair{1.3f, 0.f};
    }, 3.f);
}

// ---- what is being compared ------------------------------------------------------------------------------------------
struct Build {
    unsigned recordLimit = world::sampleRecordsPerSecond;  ///< server: ownedSamples records a second
    std::uint64_t pedReportMs = larp::npc::reportEveryMs, carReportMs = larp::traffic::movingReportMs;  ///< owner game
    bool readOnReport = true;   ///< owner game: npc::reportPass
    bool relayTime = true;      ///< server: world::relayedSample
    bool tickStamp = true;      ///< viewer client: RenderClock::poseTime
    std::uint64_t pollMs = ownerPollMs;                    ///< owner client: how often the game's reports are looked at
    std::uint64_t carLeadUs = larp::trafficMaxLeadUs;      ///< viewer game: how long a car is carried past its sample
    bool tickSchedule = true;   ///< server: a late tick relays for the time it was due (world::TickSchedule)
    bool leadLimits = true;     ///< viewer game: turning, a car is carried 250 ms at most (trafficLeadCapUs)
    static Build before() { return {20, 100, 100, false, false, false, 25, 250000}; }
    static Build now() { return {}; }
    static Build newClientOldServer() { return {20, larp::npc::reportEveryMs, larp::traffic::movingReportMs, true, false, true}; }
    static Build oldClientNewServer() { return {world::sampleRecordsPerSecond, 100, 100, false, true, false, 25, 250000}; }
};
struct Config {
    double ownerFps = 30, viewerFps = 30;
    double rttMs = 60, jitterMs = 12;   ///< each way: half the round trip plus 0..jitter
    double lossPct = 1;                 ///< records that need a retransmission (they hold back what follows)
    Build build;
    std::uint64_t seed = 7;
    bool idealUplinkStamp = false;       ///< experiments only: the server knows when a record was sent
    double lateMs = 0, latePct = 0;      ///< server: this share of ticks runs this late...
    unsigned lateBurst = 1;              ///< ...this many in a row
    double stallAtMs = 0, stallMs = 0;   ///< the downlink delivers nothing for this long (one lost packet: rtt + 200 ms)
};
struct Drawn {
    double lagMs{}, errMean{}, errP95{}, errMax{};
    double speedErrMean{}, speedErrP95{}, speedBadPct{};
};
struct Result {
    Drawn car, ped;
    double pedGaitSpread{};  ///< standard deviation of the speed a steady walker is presented with, m/s
    unsigned gaps{};         ///< waits over 180 ms for the car's next sample while it moved
    unsigned dropped{}, records{};
    double posesPerS{}, bytesPerS{};
    double stallAheadM{}, stallOffM{};  ///< around Config::stall: how far the drawn car ran past the real one, and off it
    double stallPathM{};                ///< ...and how far from the road the real car takes
};
struct Rng {
    std::uint64_t s;
    double next() {
        s = s * 6364136223846793005ull + 1442695040888963407ull;
        return double(s >> 11) / double(1ull << 53);
    }
};
double quantile(std::vector<double> v, double q) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[std::size_t(double(v.size() - 1) * q)];
}
struct Point { double ms; float x, y; };
Drawn fit(const Track &track, const std::vector<Point> &points) {
    Drawn best;
    best.errMean = 1e9;
    for (double lag = 0; lag <= 500; lag += 2) {
        double sum = 0;
        for (const auto &p : points) {
            const auto t = track(p.ms - lag);
            sum += std::hypot(p.x - t.x, p.y - t.y);
        }
        const double mean = points.empty() ? 0 : sum / double(points.size());
        if (mean < best.errMean) best.lagMs = lag, best.errMean = mean;
    }
    std::vector<double> errors, speeds;
    unsigned bad = 0;
    for (std::size_t i = 0; i < points.size(); ++i) {
        const auto &p = points[i];
        const auto t = track(p.ms - best.lagMs);
        errors.push_back(std::hypot(p.x - t.x, p.y - t.y));
        if (!i || p.ms - points[i - 1].ms > 200) continue;
        const auto &q = points[i - 1];
        const double dt = (p.ms - q.ms) / 1000;
        const auto t0 = track(q.ms - best.lagMs);
        const double drawn = std::hypot(p.x - q.x, p.y - q.y) / dt, real = std::hypot(t.x - t0.x, t.y - t0.y) / dt;
        speeds.push_back(std::abs(drawn - real));
        bad += std::abs(drawn - real) > std::max(.4, .15 * real);
    }
    best.errP95 = quantile(errors, .95);
    best.errMax = errors.empty() ? 0 : *std::max_element(errors.begin(), errors.end());
    double sum = 0;
    for (double s : speeds) sum += s;
    best.speedErrMean = speeds.empty() ? 0 : sum / double(speeds.size());
    best.speedErrP95 = quantile(speeds, .95);
    best.speedBadPct = speeds.empty() ? 0 : 100.0 * bad / double(speeds.size());
    return best;
}
/// adapters/larp/vehicle_follow.hpp leadPose (that header needs the game's): the pose carried on to `nowUs`.
NativePose leadCar(NativePose pose, Vec3f v, float yawRate, std::uint64_t poseUs, std::uint64_t nowUs, std::uint64_t capUs) {
    if (!poseUs || nowUs <= poseUs) return pose;
    const float s = float(std::min<std::uint64_t>(nowUs - poseUs, capUs)) / 1e6f;
    pose.x += v.x * s, pose.y += v.y * s, pose.z += v.z * s;
    pose.radians = larp::wrapSmoothRadians(pose.radians + yawRate * s);
    return pose;
}

struct Link {
    struct Item { double arrival; int stream; Message m; double sent{}; };
    std::deque<Item> queue;
    double last{}, holdFrom{}, holdUntil{};
    void send(double t, const Config &c, Rng &rng, int stream, Message m) {
        double arrival = t + c.rttMs / 2 + c.jitterMs * rng.next();
        if (rng.next() * 100 < c.lossPct) arrival += 200 + c.rttMs;  // a retransmission
        if (arrival >= holdFrom && arrival < holdUntil) arrival = holdUntil;
        last = std::max(last, arrival);  // in order: what follows waits behind it
        queue.push_back({last, stream, std::move(m), t});
    }
};

Result run(const Track &carTrack, const Track &pedTrack, unsigned ms, const Config &c) {
    constexpr unsigned hz = 20;
    constexpr Id ownerSession = 1, viewerSession = 2;
    Rng rng{c.seed};
    const Build &b = c.build;

    // ---- server
    world::Registry registry;
    world::Scheduler scheduler;
    const auto sampleOf = [](const Truth &p) { return world::Sample{{p.x, p.y, 0}, p.degrees, {}}; };
    const auto carId = registry.create(world::Kind::npcVehicle, world::Policy::nearest, 1, 0, sampleOf(carTrack(0)), "world", ownerSession, 0);
    const auto pedId = registry.create(world::Kind::npcPed, world::Policy::nearest, 2, 0, sampleOf(pedTrack(0)), "world", ownerSession, 0);
    world::ViewerScope scope;
    scope.visible[carId] = 1, scope.visible[pedId] = 1;
    std::uint64_t windowStart = 0;
    unsigned inWindow = 0;
    Id tick = 0;
    double nextTick = 50, tickRunsAt = 50;
    unsigned lateLeft = 0;
    world::TickSchedule schedule;

    // ---- owner game and client
    struct Owned {
        const Track *track;
        world::EntityId id;
        larp::MotionEstimator motion;
        NativePose pose{};
        Vec3f velocity{};
        std::uint64_t sequence{}, read{};
    } car{&carTrack, carId}, ped{&pedTrack, pedId};
    larp::npc::Cadence carReads{larp::traffic::readEveryMs}, carReport{b.carReportMs}, pedReads{larp::npc::poseEveryMs}, pedReport{b.pedReportMs};
    larp::traffic::ReportState carState;
    std::uint64_t carPollAt = 0, pedPollAt = 0;
    double nextOwnerFrame = 0, nextOwnerLoop = 3;
    Link up, down;
    down.holdFrom = c.stallAtMs, down.holdUntil = c.stallAtMs + c.stallMs;

    // ---- viewer client and game
    NpcEntities npcs(hz);
    RenderClock clock;
    double nextViewerLoop = 7, nextViewerFrame = 11;
    struct Mail { NativePose pose{}; Vec3f velocity{}; std::uint64_t poseUs{}; bool any{}; } carMail, pedMail;
    larp::TargetSmoother carSmooth, pedSmooth;
    larp::SampleYawRate yaw;
    bool entered = false;

    Result r;
    std::vector<Point> carDrawn, pedDrawn;
    std::vector<double> pedSpeeds;
    double lastCarPoseAt = 0;
    Id lastCarPoses = 0;
    std::uint64_t poses = 0, bytes = 0;
    const double settle = 3000;

    for (double t = 0; t < ms; t += 1) {
        const auto now = std::uint64_t(t);
        // ---- owner game frame (TrafficHost::tick, NpcHost::tick)
        if (t >= nextOwnerFrame) {
            nextOwnerFrame += 1000.0 / c.ownerFps * (.9 + .2 * rng.next());
            const auto read = [&](Owned &o) {
                const auto p = (*o.track)(t);
                const auto m = o.motion.observe({p.x, p.y, 0}, std::uint64_t(t * 1000));
                o.velocity = m.source ? m.velocity : Vec3f{};
                o.pose = {p.x, p.y, 0, p.degrees};  // the heading kept in server degrees here
            };
            larp::npc::ReportPass carPass, pedPass;
            if (b.readOnReport) {
                carPass = larp::npc::reportPass(carReads, carReport, now);
                pedPass = larp::npc::reportPass(pedReads, pedReport, now);
            } else {
                carPass.read = carReads.due(now), carPass.report = carReport.due(now);
                pedPass.read = pedReads.due(now), pedPass.report = pedReport.due(now);
            }
            if (pedPass.read) read(ped);
            if (pedPass.report) ++ped.sequence;  // NpcHost::writeReport: every slot, moving or not
            if (carPass.read) read(car);
            const float speed = std::hypot(car.velocity.x, car.velocity.y);
            if (carPass.report && carState.dueOnSlot(now, speed)) ++car.sequence, carState.published(now, speed);
        }
        // ---- owner client pass (client/main.cpp: people first, then cars)
        if (t >= nextOwnerLoop) {
            nextOwnerLoop += 4 * (.9 + .2 * rng.next());
            const auto poll = [&](Owned &o, std::uint64_t &at, int stream) {
                if (!syncDue(at, now, b.pollMs) || o.sequence == o.read) return;
                o.read = o.sequence;
                Message m{Kind::ownedSamples};
                m.session = ownerSession;
                m.owned.push_back({Id(o.id), registry.find(o.id)->grant, o.pose.x, o.pose.y, 0, o.pose.radians, o.velocity.x, o.velocity.y, 0});
                up.send(t, c, rng, stream, std::move(m));
            };
            poll(ped, pedPollAt, 0);
            poll(car, carPollAt, 1);
        }
        // ---- server: records as they arrive (server/main.cpp), a tick every 50 ms (PopulationWorld::tick)
        while (!up.queue.empty() && up.queue.front().arrival <= t) {
            const auto &m = up.queue.front().m;
            ++r.records;
            if (!world::admitSampleRecord(windowStart, inWindow, now, b.recordLimit)) ++r.dropped;
            else
                for (const auto &s : m.owned)
                    (void)registry.submit(ownerSession, s.entity, s.grant, {{s.x, s.y, s.z}, s.heading, {s.vx, s.vy, s.vz}},
                                          c.idealUplinkStamp ? std::int64_t(up.queue.front().sent + c.rttMs / 2) : std::int64_t(now));
            up.queue.pop_front();
        }
        if (t >= tickRunsAt) {  // the ticks stay on their schedule; a pass may run late (server/main.cpp)
            const auto ranAt = std::int64_t(t);
            const auto tickNow = b.tickSchedule ? schedule.at(ranAt) : ranAt;
            nextTick += 50;
            if (!lateLeft && c.latePct > 0 && rng.next() * 100 < c.latePct) lateLeft = c.lateBurst;
            tickRunsAt = nextTick + (lateLeft ? c.lateMs : 0);
            if (lateLeft) --lateLeft;
            ++tick;
            const auto record = [&](Kind kind, world::EntityId id) {
                const auto &e = *registry.find(id);
                Message m{kind};
                m.session = viewerSession;
                m.entity = id;
                m.generation = 1;
                m.tick = tick;
                const auto at = world::relayedSample(e, b.relayTime && kind == Kind::pose ? tickNow : 0);
                m.position = {at.position.x, at.position.y, at.heading, at.position.z};
                if (world::isVehicle(e.kind)) {
                    m.hasVehicle = true;
                    m.vehicle.motion = {0, 0, e.sample.velocity.x, e.sample.velocity.y, e.sample.velocity.z, 0};
                }
                if (kind == Kind::enter) {
                    m.hasIdentity = true;
                    m.identity.kind = world::isVehicle(e.kind) ? entityNpcVehicle : entityPed;
                    m.identity.generation = 1;
                }
                return m;
            };
            if (!entered) {
                entered = true;
                down.send(t, c, rng, 0, record(Kind::enter, carId));
                down.send(t, c, rng, 0, record(Kind::enter, pedId));
            }
            bool any = false;
            for (const auto id : scheduler.pick(viewerSession, registry, {0, 0, 0}, scope)) {
                down.send(t, c, rng, 0, record(Kind::pose, id));
                any = true;
                if (t >= settle) ++poses, bytes += id == carId ? 28 : 20;
            }
            if (!any) {  // some other entity's pose goes out on every tick of a live server: the clock sees it
                Message m{Kind::baselineEnd};
                m.tick = tick;
                down.send(t, c, rng, 0, std::move(m));
            }
        }
        // ---- viewer client pass (ClientSession::handle, NpcChannel / CarChannel publish)
        if (t >= nextViewerLoop) {
            nextViewerLoop += 4 * (.9 + .2 * rng.next());
            while (!down.queue.empty() && down.queue.front().arrival <= t) {
                const auto &m = down.queue.front().m;
                if (b.tickStamp) clock.observe(m.tick, now, hz);
                if (m.kind != Kind::baselineEnd)
                    npcs.apply(m, now, b.tickStamp && m.kind == Kind::pose ? clock.poseTime(m.tick, now, hz) : 0);
                if (!b.tickStamp) clock.observe(m.tick, now, hz);
                down.queue.pop_front();
            }
            const auto publish = [&](world::EntityId id, Mail &mail) {
                const auto it = npcs.all().find(id);
                if (it == npcs.all().end()) return;
                const auto &n = it->second;
                const Id ageMs = now > n.receivedMs ? now - n.receivedMs : 0;
                const auto nowUs = std::uint64_t(t * 1000);
                mail = {{n.pose.x, n.pose.y, 0, larp::wrapSmoothRadians(-n.pose.heading * pi / 180.f)}, {n.vx, n.vy, n.vz},
                        nowUs > ageMs * 1000 ? nowUs - ageMs * 1000 : 0, true};
            };
            publish(carId, carMail);
            publish(pedId, pedMail);
            if (const auto it = npcs.all().find(carId); it != npcs.all().end() && it->second.poses != lastCarPoses) {
                if (t >= settle && lastCarPoseAt && t - lastCarPoseAt > 180 && carTrack.speed(t - 150) > 2.f) ++r.gaps;
                lastCarPoses = it->second.poses;
                lastCarPoseAt = t;
            }
        }
        // ---- viewer game frame (TrafficHost::follow, NpcHost::follow)
        if (t >= nextViewerFrame) {
            nextViewerFrame += 1000.0 / c.viewerFps * (.9 + .2 * rng.next());
            const auto nowUs = std::uint64_t(t * 1000);
            if (carMail.any) {
                const Vec3f raw = carMail.velocity;
                const float turn = yaw.observe(carMail.pose, carMail.poseUs, std::hypot(raw.x, raw.y, raw.z));
                const bool shorter = b.leadLimits && larp::trafficLeadCapUs(turn) == larp::replicaMaxLeadUs;
                const auto lead = larp::trafficLead(carMail.poseUs, nowUs, shorter ? larp::replicaMaxLeadUs : b.carLeadUs);
                const Vec3f velocity = lead.motion(raw);
                const NativePose led = leadCar(carMail.pose, raw, turn, carMail.poseUs, nowUs, lead.elapsedUs);
                const NativePose target = carSmooth.step(led, velocity, turn * lead.weight, nowUs);
                if (t >= settle && (carTrack.speed(t - 150) > .5f || (c.stallMs > 0 && t >= c.stallAtMs && t <= c.stallAtMs + c.stallMs + 600)))
                    carDrawn.push_back({t, target.x, target.y});
            }
            if (pedMail.any) {
                const NativePose led = larp::leadPed(pedMail.pose, pedMail.velocity, pedMail.poseUs, nowUs, larp::replicaMaxLeadUs);
                const auto velocity = larp::replicaVelocity(pedMail.velocity, pedMail.poseUs, nowUs);
                const NativePose target = pedSmooth.step(led, velocity, 0.f, nowUs);
                if (t >= settle && pedTrack.speed(t - 150) > .3f) {
                    pedDrawn.push_back({t, target.x, target.y});
                    if (std::abs(pedTrack.speed(t - 400) - 1.3f) < .02f && std::abs(pedTrack.speed(t - 50) - 1.3f) < .02f)
                        pedSpeeds.push_back(std::hypot(velocity.x, velocity.y));
                }
            }
        }
    }
    r.car = fit(carTrack, carDrawn);
    r.ped = fit(pedTrack, pedDrawn);
    if (c.stallMs > 0)
        for (const auto &p : carDrawn) {
            if (p.ms < c.stallAtMs || p.ms > c.stallAtMs + c.stallMs + 600) continue;
            const auto real = carTrack(p.ms - r.car.lagMs);
            const float a = real.degrees * pi / 180.f;
            const float dx = p.x - real.x, dy = p.y - real.y;
            r.stallAheadM = std::max(r.stallAheadM, double(dx * std::sin(a) + dy * std::cos(a)));
            r.stallOffM = std::max(r.stallOffM, double(std::hypot(dx, dy)));
            double nearest = 1e9;
            for (double at = p.ms - 2500; at <= p.ms + 2500; at += 5) {
                const auto q = carTrack(at);
                nearest = std::min(nearest, double(std::hypot(p.x - q.x, p.y - q.y)));
            }
            r.stallPathM = std::max(r.stallPathM, nearest);
        }
    double mean = 0, var = 0;
    for (double s : pedSpeeds) mean += s;
    mean = pedSpeeds.empty() ? 0 : mean / double(pedSpeeds.size());
    for (double s : pedSpeeds) var += (s - mean) * (s - mean);
    r.pedGaitSpread = pedSpeeds.empty() ? 0 : std::sqrt(var / double(pedSpeeds.size()));
    r.posesPerS = double(poses) / ((ms - settle) / 1000.0);
    r.bytesPerS = double(bytes) / ((ms - settle) / 1000.0);
    return r;
}
/// The mean over seeds (the same seeds for every build).
Result average(const Track &car, const Track &ped, unsigned ms, Config c) {
    Result sum;
    const std::uint64_t seeds[] = {7, 21, 1234, 99991};
    const auto add = [](Drawn &a, const Drawn &b) {
        a.lagMs += b.lagMs / 4, a.errMean += b.errMean / 4, a.errP95 += b.errP95 / 4, a.errMax = std::max(a.errMax, b.errMax);
        a.speedErrMean += b.speedErrMean / 4, a.speedErrP95 += b.speedErrP95 / 4, a.speedBadPct += b.speedBadPct / 4;
    };
    for (const auto seed : seeds) {
        c.seed = seed;
        const auto r = run(car, ped, ms, c);
        add(sum.car, r.car), add(sum.ped, r.ped);
        sum.pedGaitSpread += r.pedGaitSpread / 4;
        sum.gaps += r.gaps, sum.dropped += r.dropped, sum.records += r.records;
        sum.posesPerS += r.posesPerS / 4, sum.bytesPerS += r.bytesPerS / 4;
        sum.stallAheadM = std::max(sum.stallAheadM, r.stallAheadM), sum.stallOffM = std::max(sum.stallOffM, r.stallOffM);
        sum.stallPathM = std::max(sum.stallPathM, r.stallPathM);
    }
    return sum;
}
void header() {
    std::printf("  %-44s | car: lag ms  err mean/p95/max m  speed err mean/p95 m/s  bad%% | gaps  dropped/records | person: lag ms  err mean/p95 m  "
                "speed err mean m/s  gait spread m/s | poses/s  bytes/s\n", "");
}
void line(const std::string &name, const Result &r) {
    std::printf("  %-44s | %5.0f  %.3f/%.3f/%.3f  %.2f/%.2f  %5.1f | %4u  %4u/%-6u | %5.0f  %.3f/%.3f  %.3f  %.3f | %5.1f %6.0f\n",
                name.c_str(), r.car.lagMs, r.car.errMean, r.car.errP95, r.car.errMax, r.car.speedErrMean, r.car.speedErrP95, r.car.speedBadPct,
                r.gaps, r.dropped, r.records, r.ped.lagMs, r.ped.errMean, r.ped.errP95, r.ped.speedErrMean, r.pedGaitSpread, r.posesPerS,
                r.bytesPerS);
}
struct Scene { const char *name; Track car, ped; };
std::vector<Scene> scenes(unsigned ms) {
    return {{"car 50 km/h, person walks", steady(13.9f, ms), steady(1.3f, ms)},
            {"car 100 km/h, person walks", steady(27.8f, ms), steady(1.3f, ms)},
            {"car 145 km/h, person walks", steady(40.3f, ms), steady(1.3f, ms)},
            {"car in town, person strolls", town(ms), stroll(ms)}};
}
struct Net { const char *name; double fps, rtt, jitter, loss; };
const Net nets[] = {{"30 fps rtt 60 jitter 12 loss 1%", 30, 60, 12, 1}, {"30 fps rtt 100 jitter 30 loss 3%", 30, 100, 30, 3},
                    {"30 fps rtt 120 jitter 30 loss 2%", 30, 120, 30, 2}};
Config configOf(const Net &n, Build b) {
    Config c;
    c.ownerFps = c.viewerFps = n.fps, c.rttMs = n.rtt, c.jitterMs = n.jitter, c.lossPct = n.loss, c.build = b;
    return c;
}
constexpr unsigned runMs = 60000;

void table() {
    header();
    for (const auto &n : nets)
        for (const auto &s : scenes(runMs)) {
            line(std::string("before  ") + s.name + ", " + n.name, average(s.car, s.ped, runMs, configOf(n, Build::before())));
            line(std::string("now     ") + s.name + ", " + n.name, average(s.car, s.ped, runMs, configOf(n, Build::now())));
        }
}
void ablate() {
    header();
    const auto all = scenes(runMs);
    Build limit = Build::before(), cadence = Build::before(), relay = Build::before(), stamp = Build::before(), poll = Build::before(), lead = Build::before();
    poll.pollMs = ownerPollMs;
    lead.carLeadUs = larp::trafficMaxLeadUs;
    limit.recordLimit = world::sampleRecordsPerSecond;
    cadence.pedReportMs = larp::npc::reportEveryMs, cadence.carReportMs = larp::traffic::movingReportMs, cadence.readOnReport = true;
    relay.relayTime = true;
    stamp.tickStamp = true;
    const struct { const char *name; Build b; } sets[] = {{"before", Build::before()}, {"+ record limit only", limit}, {"+ report cadence only", cadence},
                                                         {"+ server relay time only", relay}, {"+ viewer tick stamp only", stamp}, {"+ owner poll 5 ms only", poll},
                                                         {"+ car carried through a stall only", lead}, {"all", Build::now()}};
    for (const auto &s : {all[2], all[3]})
        for (const auto &f : sets) line(std::string(s.name) + ": " + f.name, average(s.car, s.ped, runMs, configOf(nets[0], f.b)));
}
/// What is left, and what would take it out (not built): the uplink's jitter and stalls, as the server cannot tell when a
/// record was sent.
void rest() {
    header();
    const auto all = scenes(runMs);
    for (const auto &s : {all[2], all[3]}) {
        Config c = configOf(nets[0], Build::now());
        line(std::string(s.name) + ": now", average(s.car, s.ped, runMs, c));
        c.idealUplinkStamp = true;
        line(std::string(s.name) + ": if the send time were known", average(s.car, s.ped, runMs, c));
        Config d = configOf(nets[0], Build::now());
        d.lossPct = 0;
        line(std::string(s.name) + ": now, no loss", average(s.car, s.ped, runMs, d));
        Config e = configOf(nets[0], Build::before());
        e.lossPct = 0;
        line(std::string(s.name) + ": before, no loss", average(s.car, s.ped, runMs, e));
    }
}
void mixedVersions() {
    header();
    const auto all = scenes(runMs);
    const struct { const char *name; Build b; } sets[] = {{"old client, old server", Build::before()}, {"new client, old server", Build::newClientOldServer()},
                                                         {"old client, new server", Build::oldClientNewServer()}, {"new client, new server", Build::now()}};
    for (const auto &s : {all[2], all[3]}) {
        Result first;
        for (const auto &f : sets) {
            const auto r = average(s.car, s.ped, runMs, configOf(nets[0], f.b));
            line(std::string(s.name) + ": " + f.name, r);
            if (&f == &sets[0]) first = r;
            else {
                // An old server still cuts the burst a stalled link delivers at once (20 a second); nothing else.
                if (f.b.recordLimit == 20) check(r.dropped * 5 <= first.dropped, std::string(f.name) + ": a fifth of the dropped records at most");
                else check(r.dropped == 0, std::string(f.name) + ": no record dropped");
                check(r.car.speedErrMean <= first.car.speedErrMean && r.car.errP95 <= first.car.errP95 + .02,
                      std::string(f.name) + ": a car is drawn no worse than with both old");
                check(r.ped.errP95 <= first.ped.errP95 + .02, std::string(f.name) + ": a person is drawn no worse than with both old");
            }
        }
    }
}
// ---- a change of owner ----------------------------------------------------------------------------------------------
// Three games: A runs a car (or a person), B is near it and takes it over, C only watches. The server is the real
// Registry (update() decides the change: A went far away, A left, or A's game stalled and its lease ran out), the own
// records are as PopulationWorld::ownerChange writes them, each client is the real NpcEntities + RenderClock.
// The game's part is a model of the in-place hand-over (npc_host.inl / traffic_host.inl): the new owner's car is where
// that game drew its copy and drives on from there at the real speed; its first report waits for its second read; the
// old owner's car becomes a copy that follows the new owner's samples. A straight road at a steady speed.
enum class Change { migrate, quit, stall };
struct HandoverConfig {
    bool ped{};
    float mps = 13.9f;
    Change change = Change::migrate;
    Net net = nets[0];
    std::uint64_t seed = 7;
    double takeMs = 50;          ///< the new owner's game needs this long before it reports (its lifecycle pass): an assumption
    bool firstWithSpeed = true;  ///< traffic::publishable: the first report waits for the second read
    bool uplinkLead = false;     ///< experiment: a relayed sample is carried on by its owner's way to the server too
    bool downlinkLead = false;   ///< experiment: ...and by this viewer's way from the server
    bool releaseStamp = true;    ///< NpcEntities: a car this game stops running is led from the moment it stopped
    bool ownSampleBack = false;  ///< 0.2.46: the old owner is sent its own last sample back (world::relayToViewer)
};
struct HandoverResult {
    double stepM{};        ///< third screen: the furthest the copy fell behind where it would have been
    double settledM{};     ///< ...and how far behind it stayed (the lasting step back)
    double slowestPct{100}, fastestPct{100};  ///< third screen: the copy's speed, percent of the real one (150 ms means)
    double stoodMs{};      ///< third screen: time drawn under a fifth of the real speed
    double ownerlessMs{};  ///< server: between the old owner's last sample taken and the new owner's first
    double bothMs{};       ///< both games running it at once
    double oldJumpM{};     ///< old owner's screen: the most its car moved against its own motion in a frame as it is let go
    double stepWorstM{};   ///< stepM of the worst run (the mean in stepM)
    unsigned refused{};    ///< samples the server refused (not the owner, an old grant)
    double lagMs{};        ///< third screen: how far behind the owner's car the copy is drawn, before the change
};
HandoverResult handover(const HandoverConfig &h) {
    constexpr unsigned hz = 20;
    constexpr double changeAt = 20000;
    const double endAt = changeAt + (h.change == Change::stall ? 8000 : 4000);
    Rng rng{h.seed};
    Config c = configOf(h.net, Build::now());
    const float v = h.mps;
    world::Registry registry;
    world::Scheduler scheduler;
    const auto kind = h.ped ? world::Kind::npcPed : world::Kind::npcVehicle;
    const auto id = registry.create(kind, world::Policy::nearest, 1, 0, {{0, 0, 0}, 0, {}}, "world", 1, 0);
    struct Game {
        Id session{};
        Link up, down;
        NpcEntities npcs{hz};
        RenderClock clock;
        bool alive{true}, owns{};
        double shiftMs{}, readyAt{}, nextFrame{}, nextLoop{}, lastFrame{};
        larp::MotionEstimator motion;
        larp::npc::Cadence reads{50}, report{0};
        larp::traffic::ReportState state;
        unsigned readsSince{};
        std::uint64_t sequence{}, sent{}, pollAt{};
        float y{}, vy{};           // the owned entity as last read
        float bodyY{};             // where this game has the entity
        bool haveBody{};
        double releasedAt{};
        std::uint64_t posesAtRelease{};
        Id oldStamp{};   // what receivedMs was before this game ran the entity (0.2.46: left as it was on release)
        larp::TargetSmoother smooth;
        larp::SampleYawRate yaw;
        world::ViewerScope scope;
    } games[3];
    for (unsigned i = 0; i < 3; ++i) {
        auto &g = games[i];
        g.session = i + 1;
        g.report = larp::npc::Cadence{h.ped ? larp::npc::reportEveryMs : larp::traffic::movingReportMs};
        g.nextFrame = 3 * i, g.nextLoop = 1 + 2 * i;
        g.scope.visible[id] = 1;
    }
    games[0].owns = true;
    const auto truthY = [&](const Game &g, double t) { return v * float((t - g.shiftMs) / 1000.0); };
    const auto own = [&](Game &g, std::uint64_t grant, std::uint8_t role, double t, Id tick, const world::Entity &e) {
        Message m{Kind::own};
        m.session = g.session, m.entity = id, m.generation = 1, m.tick = tick;
        m.hasOwnership = true;
        m.ownership = {grant, role, std::uint8_t(role ? (h.ped ? intentWander : intentDriveWander) : 0), v, 0};
        if (role) {
            m.hasHandover = true;
            m.handover = {e.sample.position.x, e.sample.position.y, e.sample.position.z, e.sample.heading, e.sample.velocity.x, e.sample.velocity.y, e.sample.velocity.z};
        }
        g.down.send(t, c, rng, 0, std::move(m));
    };
    Id tick = 0;
    double nextTick = 50, nextUpdate = 500, lastFromOld = 0, firstFromNew = 0, stallUntil = 0;
    world::SessionId lastSampler = 0;
    world::TickSchedule schedule;
    bool entered = false;
    HandoverResult r;
    struct Seen { double ms; float y; };
    std::vector<Seen> third;
    for (double t = 0; t < endAt; t += 1) {
        const auto now = std::uint64_t(t);
        if (t >= changeAt && h.change == Change::quit) games[0].alive = false;
        if (t >= changeAt && h.change == Change::stall && !stallUntil) stallUntil = changeAt + 4000;
        for (auto &g : games) {
            if (!g.alive) continue;
            // ---- game frame
            if (t >= g.nextFrame) {
                const double frameMs = 1000.0 / h.net.fps * (.9 + .2 * rng.next());
                g.nextFrame += frameMs;
                const bool stalled = &g == &games[0] && stallUntil && t < stallUntil;
                const auto it = g.npcs.all().find(id);
                if (!stalled && it != g.npcs.all().end()) {
                    const auto &n = it->second;
                    if (n.owner && !g.owns) {  // taken over in place: the car is where this game drew it (and it kept moving since)
                        g.owns = true;
                        g.shiftMs = g.haveBody ? g.lastFrame - double(g.bodyY) / v * 1000.0 : t - double(n.pose.y) / v * 1000.0;
                        g.motion.reset();
                        g.readsSince = 0;
                        g.state = {};
                        g.readyAt = t + h.takeMs;
                    } else if (!n.owner && g.owns) {
                        g.owns = false;
                        g.smooth.reset();
                        g.yaw.reset();
                        g.releasedAt = t;
                        g.posesAtRelease = n.poses;
                    }
                    const float before = g.bodyY;
                    if (g.owns) {
                        const auto pass = larp::npc::reportPass(g.reads, g.report, now);
                        if (pass.read) {
                            g.y = truthY(g, t);
                            const auto m = g.motion.observe({0, g.y, 0}, std::uint64_t(t * 1000));
                            g.vy = m.source ? m.velocity.y : 0.f;
                            ++g.readsSince;
                        }
                        const bool ready = t >= g.readyAt && (g.readsSince >= 2 || (!h.firstWithSpeed && g.readsSince >= 1));
                        if (pass.report && ready && (h.ped || g.state.dueOnSlot(now, std::abs(g.vy)))) ++g.sequence, g.state.published(now, std::abs(g.vy));
                        g.bodyY = truthY(g, t), g.haveBody = true;
                    } else {
                        // Until the new owner's first pose the record is this game's own last sample; 0.2.46 left its time as
                        // it was before this game ran it.
                        const Id received = !h.releaseStamp && g.releasedAt && n.poses == g.posesAtRelease ? Id(1) : n.receivedMs;
                        const Id ageMs = now > received ? now - received : 0;
                        const auto nowUs = std::uint64_t(t * 1000), poseUs = nowUs > ageMs * 1000 ? nowUs - ageMs * 1000 : 0;
                        const NativePose pose{n.pose.x, n.pose.y, 0, 0};
                        const Vec3f raw{n.vx, n.vy, n.vz};
                        NativePose target;
                        if (h.ped) {
                            const NativePose led = larp::leadPed(pose, raw, poseUs, nowUs, larp::replicaMaxLeadUs);
                            target = g.smooth.step(led, larp::replicaVelocity(raw, poseUs, nowUs), 0.f, nowUs);
                        } else {
                            const float turn = g.yaw.observe(pose, poseUs, std::hypot(raw.x, raw.y, raw.z));
                            const auto lead = larp::trafficLead(poseUs, nowUs, larp::trafficLeadCapUs(turn));
                            target = g.smooth.step(leadCar(pose, raw, turn, poseUs, nowUs, lead.elapsedUs), lead.motion(raw), turn * lead.weight, nowUs);
                        }
                        g.bodyY = target.y, g.haveBody = true;
                        if (&g == &games[2]) third.push_back({t, target.y});
                    }
                    if (&g == &games[0] && !g.owns && g.releasedAt && t - g.releasedAt <= 100 && g.lastFrame)
                        r.oldJumpM = std::max(r.oldJumpM, double(std::abs(g.bodyY - before - v * float((t - g.lastFrame) / 1000.0))));
                    g.lastFrame = t;
                }
            }
            // ---- client pass
            if (t >= g.nextLoop) {
                g.nextLoop += 4 * (.9 + .2 * rng.next());
                while (!g.down.queue.empty() && g.down.queue.front().arrival <= t) {
                    const auto &m = g.down.queue.front().m;
                    g.clock.observe(m.tick, now, hz);
                    if (m.kind != Kind::baselineEnd) {
                        Id poseMs = m.kind == Kind::pose ? g.clock.poseTime(m.tick, now, hz) : 0;
                        if (poseMs && h.downlinkLead) poseMs -= Id(h.net.rtt / 2);
                        g.npcs.apply(m, now, poseMs);
                    }
                    g.down.queue.pop_front();
                }
                const auto it = g.npcs.all().find(id);
                if (it != g.npcs.all().end() && it->second.owner && g.owns && syncDue(g.pollAt, now, ownerPollMs) && g.sequence != g.sent) {
                    g.sent = g.sequence;
                    OwnedSample s{id, it->second.grant, 0, g.y, 0, 0, 0, g.vy, 0};
                    if (g.npcs.ownSample(s)) {
                        Message m{Kind::ownedSamples};
                        m.session = g.session;
                        m.owned.push_back(s);
                        g.up.send(t, c, rng, 0, std::move(m));
                    }
                }
            }
            // ---- server: this game's records
            while (!g.up.queue.empty() && g.up.queue.front().arrival <= t) {
                for (const auto &s : g.up.queue.front().m.owned) {
                    const auto res = registry.submit(g.session, s.entity, s.grant, {{s.x, s.y, s.z}, s.heading, {s.vx, s.vy, s.vz}}, std::int64_t(now));
                    if (res == world::SampleResult::accepted) lastSampler = g.session;
                    if (res != world::SampleResult::accepted) ++r.refused;
                    else if (&g == &games[0]) lastFromOld = t;
                    else if (!firstFromNew) firstFromNew = t;
                }
                g.up.queue.pop_front();
            }
        }
        r.bothMs += games[0].alive && games[0].owns && games[1].owns && !(stallUntil && t < stallUntil);
        // ---- server tick
        if (t >= nextTick) {
            nextTick += 50;
            ++tick;
            const auto &e = *registry.find(id);
            const auto relayAt = schedule.at(std::int64_t(now));
            if (!entered) {
                entered = true;
                for (auto &g : games) {
                    Message m{Kind::enter};
                    m.session = g.session, m.entity = id, m.generation = 1, m.tick = tick;
                    m.hasIdentity = true;
                    m.identity.kind = h.ped ? entityPed : entityNpcVehicle;
                    m.identity.generation = 1;
                    if (e.owner == g.session) m.hasOwnership = true, m.ownership = {e.grant, 1, std::uint8_t(h.ped ? intentWander : intentDriveWander), v, 0};
                    g.down.send(t, c, rng, 0, std::move(m));
                }
            }
            if (t >= nextUpdate) {  // ownership, twice a second
                nextUpdate += 500;
                std::vector<world::Candidate> candidates;
                const auto at = e.sample.position;
                const bool away = t >= changeAt && h.change == Change::migrate;
                if (games[0].alive) candidates.push_back({1, {at.x + (away ? 400.f : 10.f), at.y, 0}, "world", float(h.net.rtt)});
                candidates.push_back({2, {at.x + 20.f, at.y, 0}, "world", float(h.net.rtt)});
                world::Candidate watcher{3, {at.x + 60.f, at.y, 0}, "world", float(h.net.rtt)};
                watcher.vehicles = watcher.peds = false;
                candidates.push_back(watcher);
                for (const auto &ch : registry.update(candidates, std::int64_t(now))) {
                    if (ch.from && ch.from <= 3 && games[ch.from - 1].alive) own(games[ch.from - 1], ch.grant - 1 ? ch.grant - 1 : 1, 0, t, tick, e);
                    if (ch.to && ch.to <= 3) own(games[ch.to - 1], ch.grant, 1, t, tick, e);
                }
            }
            for (auto &g : games) {
                if (!g.alive) continue;
                bool any = false;
                for (const auto picked : scheduler.pick(g.session, registry, {0, 0, 0}, g.scope)) {
                    const auto &pe = *registry.find(picked);
                    if (h.ownSampleBack == false && !world::relayToViewer(pe, g.session, lastSampler)) continue;
                    Message m{Kind::pose};
                    m.session = g.session, m.entity = picked, m.generation = 1, m.tick = tick;
                    const auto at = world::relayedSample(pe, relayAt + (h.uplinkLead ? std::int64_t(h.net.rtt / 2) : 0));
                    m.position = {at.position.x, at.position.y, at.heading, at.position.z};
                    if (!h.ped) m.hasVehicle = true, m.vehicle.motion = {0, 0, pe.sample.velocity.x, pe.sample.velocity.y, pe.sample.velocity.z, 0};
                    g.down.send(t, c, rng, 0, std::move(m));
                    any = true;
                }
                if (!any) {
                    Message m{Kind::baselineEnd};
                    m.tick = tick;
                    g.down.send(t, c, rng, 0, std::move(m));
                }
            }
        }
    }
    // ---- the third screen
    std::vector<double> lags;
    for (const auto &s : third)
        if (s.ms >= changeAt - 4000 && s.ms < changeAt) lags.push_back(s.ms - double(s.y) / v * 1000.0);
    const double lag0 = quantile(lags, .5);
    r.lagMs = lag0;
    double settled = 0;
    unsigned settledN = 0;
    for (std::size_t i = 1; i < third.size(); ++i) {
        const auto &s = third[i];
        if (s.ms < changeAt) continue;
        const double behind = ((s.ms - double(s.y) / v * 1000.0) - lag0) * v / 1000.0;
        r.stepM = std::max(r.stepM, behind);
        if (s.ms >= endAt - 500) settled += behind, ++settledN;
        std::size_t j = i;
        while (j > 0 && s.ms - third[j].ms < 150) --j;
        const double dt = (s.ms - third[j].ms) / 1000.0;
        if (dt >= .1 && dt < .4) {
            const double pct = 100.0 * (s.y - third[j].y) / dt / v;
            r.slowestPct = std::min(r.slowestPct, pct), r.fastestPct = std::max(r.fastestPct, pct);
            if (pct < 20) r.stoodMs += s.ms - third[i - 1].ms;
        }
    }
    r.settledM = settledN ? settled / settledN : 0;
    r.ownerlessMs = firstFromNew > lastFromOld ? firstFromNew - lastFromOld : 0;
    return r;
}
HandoverResult handoverMean(HandoverConfig h) {
    HandoverResult sum;
    sum.slowestPct = sum.fastestPct = 0;
    const std::uint64_t seeds[] = {7, 21, 1234, 99991, 5, 303};
    for (const auto seed : seeds) {
        h.seed = seed;
        const auto r = handover(h);
        sum.stepWorstM = std::max(sum.stepWorstM, r.stepM), sum.stepM += r.stepM / 6, sum.settledM += r.settledM / 6, sum.slowestPct += r.slowestPct / 6, sum.fastestPct += r.fastestPct / 6;
        sum.stoodMs += r.stoodMs / 6, sum.ownerlessMs += r.ownerlessMs / 6, sum.bothMs += r.bothMs / 6, sum.oldJumpM = std::max(sum.oldJumpM, r.oldJumpM);
        sum.refused += r.refused, sum.lagMs += r.lagMs / 6;
    }
    return sum;
}
void handoverLine(const std::string &name, const HandoverResult &r) {
    std::printf("  %-58s | lag %4.0f ms | behind most %.2f m (worst run %.2f), stays %.2f m | speed %4.0f..%3.0f %% | stood %5.0f ms | no owner %5.0f ms | both %4.0f ms | "
                "old screen jump %.2f m | refused %u\n", name.c_str(), r.lagMs, r.stepM, r.stepWorstM, r.settledM, r.slowestPct, r.fastestPct, r.stoodMs, r.ownerlessMs,
                r.bothMs, r.oldJumpM, r.refused);
}
void handovers() {
    std::printf("  third screen (C) while A hands to B; mean of 6 runs, 'jump' the worst of them\n");
    const struct { const char *name; bool ped; float mps; } things[] = {{"car 50 km/h", false, 13.9f}, {"car 100 km/h", false, 27.8f}, {"person 1.3 m/s", true, 1.3f}};
    const struct { const char *name; Change change; } changes[] = {{"A went away", Change::migrate}, {"A quit", Change::quit}, {"A's game stalls 4 s", Change::stall}};
    for (const auto &n : nets)
        for (const auto &th : things)
            for (const auto &ch : changes) {
                HandoverConfig h;
                h.ped = th.ped, h.mps = th.mps, h.change = ch.change, h.net = n;
                handoverLine(std::string(th.name) + ", " + ch.name + ", " + n.name, handoverMean(h));
                const auto now = handoverMean(h);
                if (ch.change == Change::migrate) {
                    HandoverConfig was = h;
                    was.releaseStamp = false, was.ownSampleBack = true;
                    const auto before = handoverMean(was);
                    handoverLine("   ... 0.2.46: the old owner's stamp left as it was", before);
                    // The old owner's own screen: its car goes on from where it is (at most the age of its last report
                    // behind), not a full lead ahead.
                    check(now.oldJumpM <= th.mps * .2 + .3, std::string(th.name) + ", " + n.name + ": the old owner's car goes on where it is");
                    if (!th.ped) check(before.oldJumpM >= th.mps * .25, std::string(th.name) + ": left as it was it jumps ahead (the check catches it)");
                    h.uplinkLead = h.downlinkLead = true;
                    if (!th.ped) handoverLine("   ... not built: drawn at the owner's now (both leads)", handoverMean(h));
                }
                // Nobody's copy stands still at a change of owner unless the old owner's game itself stood.
                if (ch.change != Change::stall && n.loss <= 1) check(now.stoodMs < 50, std::string(th.name) + ", " + ch.name + ": the copy does not stand");
            }
}
/// A tick that runs late (the live server's p99 has been over 35 ms). Carried on to the late pass's own time, a relayed
/// car was drawn that much ahead and pulled back by the next sample.
void lateTicks() {
    const auto car = steady(40.3f, runMs), ped = steady(1.3f, runMs);
    std::printf("  car 145 km/h, 30 fps rtt 60 jitter 12, no loss: off mean/p95/max m, speed off mean/p95 m/s\n");
    const struct { const char *name; double ms, pct; unsigned burst; } cases[] = {
        {"every tick on time", 0, 0, 1}, {"1 tick in 20 runs 10 ms late", 10, 5, 1}, {"1 tick in 20 runs 20 ms late", 20, 5, 1},
        {"1 tick in 20 runs 40 ms late", 40, 5, 1}, {"bursts of 5 ticks 20 ms late", 20, 2, 5}, {"bursts of 5 ticks 40 ms late", 40, 2, 5},
        {"bursts of 20 ticks 40 ms late", 40, 1, 20}};
    Result onTime{};
    for (const auto &k : cases) {
        Config c = configOf(nets[0], Build::now());
        c.lossPct = 0, c.lateMs = k.ms, c.latePct = k.pct, c.lateBurst = k.burst;
        Config was = c;
        was.build.tickSchedule = false;
        const auto a = average(car, ped, runMs, was), b = average(car, ped, runMs, c);
        std::printf("  %-32s relayed for the pass's time %.3f/%.3f/%.3f  %.2f/%.2f | for the time it was due %.3f/%.3f/%.3f  %.2f/%.2f\n", k.name,
                    a.car.errMean, a.car.errP95, a.car.errMax, a.car.speedErrMean, a.car.speedErrP95, b.car.errMean, b.car.errP95, b.car.errMax,
                    b.car.speedErrMean, b.car.speedErrP95);
        if (k.ms == 0) onTime = b;
        else {
            // A second of late passes also moves the viewer's own clock a little: its worst frame is allowed more.
            check(b.car.errP95 <= onTime.car.errP95 + .05 && b.car.errMax <= onTime.car.errMax + (k.burst >= 20 ? .8 : .15),
                  std::string(k.name) + ": a car is drawn as with every tick on time");
            if (k.ms >= 20) check(a.car.errMax >= b.car.errMax + .2, std::string(k.name) + ": relayed for the pass's own time it jumps ahead (the check catches it)");
        }
    }
    // The schedule on its own: passes 0 to 45 ms late at 50 or 33 ms a tick, a stall, and a clock that starts on a late pass.
    for (const double period : {50., 100. / 3}) {
        world::TickSchedule s;
        Rng rng{3};
        double worst = 0, ran = 0, behind = 0, ahead = 0;
        for (unsigned k = 0; k < 4000; ++k) {
            const double due = 100000 + k * period;
            const double late = k == 0 ? 30 : rng.next() < .3 ? 45 * rng.next() : 0;
            ran = std::max(ran, due + late);  // a pass never runs before the one before it: a tick made up runs at once
            const auto got = s.at(std::int64_t(ran));
            if (k > 600 && ran - due < 1) worst = std::max(worst, std::abs(double(got) - due));
            if (k > 600) behind = std::max(behind, due - double(got)), ahead = std::max(ahead, double(got) - due);
        }
        check(worst <= 2.5 && behind <= 2.5 && ahead <= 2.5, "the schedule is found from late passes at " + std::to_string(int(period)) +
                                                                " ms a tick (off by " + std::to_string(std::max(behind, ahead)) + " ms at most)");
        const auto after = s.at(std::int64_t(100000 + 4000 * period + 5000));
        check(after == std::int64_t(100000 + 4000 * period + 5000), "a stall starts a new schedule");
    }
}
/// What carrying a car through a stalled packet costs when something happens to the real car just as the link stalls
/// (the viewer hears nothing for 300 or 500 ms from 50 ms before it). Three builds: before this branch, the 450 ms lead
/// always, and now (450 ms straight, 250 ms once the samples show a turn). Worst frame of 4 runs:
/// how far the drawn car is from the real one, and from the road the real one takes.
void stallEvents() {
    const unsigned ms = 40000;
    const double at = 30000;
    struct Event { const char *name; Track car; bool sudden; };
    const Event events[] = {
        {"straight, 50 km/h", steady(13.9f, ms), false},
        {"straight, 100 km/h", steady(27.8f, ms), false},
        {"straight, 145 km/h", steady(40.3f, ms), false},
        {"sharp bend at 50 km/h (60 deg/s), stall as it begins", makeTrack(ms, [=](double t) { return std::pair{13.9f, t * 1000 >= at && t * 1000 < at + 1500 ? 60.f : 0.f}; }, 1000.f), true},
        {"sharp bend at 50 km/h, stall in the middle of it", makeTrack(ms, [=](double t) { return std::pair{13.9f, t * 1000 >= at - 700 && t * 1000 < at + 800 ? 60.f : 0.f}; }, 1000.f), false},
        {"hard stop from 100 km/h (8 m/s2), stall as it begins", makeTrack(ms, [=](double t) { return std::pair{t * 1000 < at ? 27.8f : 0.f, 0.f}; }, 8.f), true},
        {"hard stop from 100 km/h, stall half a second into it", makeTrack(ms, [=](double t) { return std::pair{t * 1000 < at - 500 ? 27.8f : 0.f, 0.f}; }, 8.f), false},
        {"a wall at 50 km/h", makeTrack(ms, [=](double t) { return std::pair{t * 1000 < at ? 13.9f : 0.f, 0.f}; }, 1000.f), true},
        {"a wall at 100 km/h", makeTrack(ms, [=](double t) { return std::pair{t * 1000 < at ? 27.8f : 0.f, 0.f}; }, 1000.f), true},
    };
    const auto ped = steady(1.3f, ms);
    Build always = Build::now();
    always.leadLimits = false;
    const struct { const char *name; Build b; } builds[] = {{"before", Build::before()}, {"450 always", always}, {"now", Build::now()}};
    double worst[3] = {}, worstPath[3] = {};
    for (const auto &n : nets) {
        std::printf("  %s: off the real car / off its road, metres\n", n.name);
        for (const auto &e : events)
            for (const double stall : {300., 500.}) {
                Result r[3];
                for (unsigned i = 0; i < 3; ++i) {
                    Config c = configOf(n, builds[i].b);
                    c.lossPct = 0, c.stallAtMs = at - 50, c.stallMs = stall;
                    r[i] = average(e.car, ped, ms, c);
                    worst[i] = std::max(worst[i], r[i].stallOffM), worstPath[i] = std::max(worstPath[i], r[i].stallPathM);
                }
                std::printf("    %-52s stall %3.0f ms | before %5.2f / %4.2f | 450 always %5.2f / %4.2f | now %5.2f / %4.2f\n", e.name, stall,
                            r[0].stallOffM, r[0].stallPathM, r[1].stallOffM, r[1].stallPathM, r[2].stallOffM, r[2].stallPathM);
                // Once the samples show the bend, the copy is carried no further than before this branch: no further from
                // the road. Braking, it stays nearer the real car than before (its samples' velocity falls with it).
                // What nothing announces (a wall; the first moment of a bend) is overrun by the 200 ms more a straight
                // car is carried, at most.
                const std::string name = e.name;
                if (!e.sudden && name.find("bend") != std::string::npos)
                    check(r[2].stallPathM <= r[0].stallPathM + .25, name + ": no further from the road than before this branch");
                if (name.find("hard stop") != std::string::npos) check(r[2].stallOffM <= r[0].stallOffM + .1, name + ": no further from the real car than before");
                if (e.sudden) check(r[2].stallOffM <= r[0].stallOffM + 27.8 * .2 + 1.5, std::string(e.name) + ": overrun by the 200 ms more at most");
                if (std::string(e.name).find("straight") != std::string::npos)
                    check(r[2].stallOffM <= .5 * r[0].stallOffM + .2, std::string(e.name) + ": a steady car is carried through the stall");
            }
    }
    std::printf("  worst of all cases, off the real car: before %.2f m, 450 always %.2f m, now %.2f m; off its road: %.2f / %.2f / %.2f m\n", worst[0],
                worst[1], worst[2], worstPath[0], worstPath[1], worstPath[2]);
    check(worst[2] <= worst[0] + .1, "the worst case of all is no worse than before this branch");
}
/// The record limit on its own: the games' real cadences through the owner client's poll and a jittery link, counted by the
/// server's window. `pedMs`, `carMs`: the owner game's report periods.
struct Flow { unsigned records{}, dropped{}; };
Flow recordsThrough(double fps, double jitterMs, std::uint64_t pedMs, std::uint64_t carMs, unsigned limit, std::uint64_t seed,
                    std::uint64_t pollMs = ownerPollMs, unsigned seconds = 300) {
    Rng rng{seed};
    larp::npc::Cadence pedReport{pedMs}, carReport{carMs};
    std::uint64_t pedSeq = 0, carSeq = 0, pedRead = 0, carRead = 0, pedAt = 0, carAt = 0, windowStart = 0;
    unsigned inWindow = 0;
    double nextFrame = 0, nextLoop = 3, last = 0;
    std::deque<double> wire;
    Flow f;
    for (double t = 0; t < seconds * 1000.0; t += 1) {
        const auto now = std::uint64_t(t);
        if (t >= nextFrame) {
            nextFrame += 1000.0 / fps * (.9 + .2 * rng.next());
            pedSeq += pedReport.due(now);
            carSeq += carReport.due(now);
        }
        if (t >= nextLoop) {
            nextLoop += 4 * (.9 + .2 * rng.next());
            for (auto [seq, read, at] : {std::tuple{&pedSeq, &pedRead, &pedAt}, std::tuple{&carSeq, &carRead, &carAt}})
                if (syncDue(*at, now, pollMs) && *seq != *read) {
                    *read = *seq;
                    last = std::max(last, t + 20 + jitterMs * rng.next());
                    wire.push_back(last);
                }
        }
        while (!wire.empty() && wire.front() <= t) {
            ++f.records;
            f.dropped += !world::admitSampleRecord(windowStart, inWindow, now, limit);
            wire.pop_front();
        }
    }
    return f;
}
void records() {
    // 1. What was: people and cars at 10 Hz each against 20 a second. About one record in twenty, one every second.
    Flow was;
    for (const double fps : {30., 60., 144.})
        for (const double jitter : {2., 12., 40.}) {
            const auto f = recordsThrough(fps, jitter, 100, 100, 20, 5, 25);
            was.records += f.records, was.dropped += f.dropped;
        }
    std::printf("  10 + 10 Hz against 20 a second (0.2.46): %u of %u records dropped (%.1f %%, one every %.1f s)\n", was.dropped, was.records,
                100.0 * was.dropped / was.records, 9 * 300.0 / std::max(1u, was.dropped));
    check(was.dropped * 100 > was.records * 3, "the old cadence against the old limit loses records (the check catches it)");
    // 2. A game of 0.2.46 or older (10 + 10 Hz) against this server, and this game against a server of 0.2.46 or older
    //    (20 a second): nothing lost, at any frame rate, with jitter that carries records across the window's edge.
    for (const double fps : {15., 30., 60., 144.})
        for (const double jitter : {2., 12., 40., 120.})
            for (const std::uint64_t seed : {5ull, 77ull}) {
                const auto oldGame = recordsThrough(fps, jitter, 100, 100, world::sampleRecordsPerSecond, seed, 25);
                const auto oldServer = recordsThrough(fps, jitter, larp::npc::reportEveryMs, larp::traffic::movingReportMs, 20, seed);
                const auto both = recordsThrough(fps, jitter, larp::npc::reportEveryMs, larp::traffic::movingReportMs, world::sampleRecordsPerSecond, seed);
                const auto name = " (" + std::to_string(int(fps)) + " fps, jitter " + std::to_string(int(jitter)) + " ms)";
                check(oldGame.records > 5000 && oldGame.dropped == 0, "an old game loses nothing on this server" + name);
                if (oldServer.dropped) std::printf("  this game on an old server%s: %u of %u dropped\n", name.c_str(), oldServer.dropped, oldServer.records);
                // Jitter of 120 ms each way on an ordered link bunches a quarter second of records: only the new limit takes that.
                check(oldServer.records > 4000 && (jitter > 100 ? oldServer.dropped * 100 < oldServer.records : oldServer.dropped == 0),
                      "this game loses nothing on an old server" + name);
                check(both.dropped == 0, "this game loses nothing on this server" + name);
            }
    // 3. A half-second stall of the link delivers its records at once: all taken.
    {
        std::uint64_t start = 0;
        unsigned n = 0, lost = 0;
        for (std::uint64_t t = 10000; t < 10500; t += 55) lost += !world::admitSampleRecord(start, n, t);   // the second before
        for (unsigned i = 0; i < 20; ++i) lost += !world::admitSampleRecord(start, n, 11000);                // a second's worth at once
        for (std::uint64_t t = 11010; t < 11990; t += 55) lost += !world::admitSampleRecord(start, n, t);   // and it goes on
        check(lost == 0, "the burst after a stall is taken (" + std::to_string(lost) + " lost)");
    }
    // 4. A flood is still cut, and counted: 1000 records in a second, the limit taken, and the next second starts afresh.
    {
        std::uint64_t start = 0;
        unsigned n = 0, taken = 0, lost = 0;
        for (unsigned i = 0; i < 1000; ++i) (world::admitSampleRecord(start, n, 5000 + i) ? taken : lost) += 1;
        check(taken == world::sampleRecordsPerSecond && lost == 1000 - world::sampleRecordsPerSecond, "a flood is cut to the limit and counted");
        check(world::admitSampleRecord(start, n, 6000), "the next second starts afresh");
        check(world::sampleRecordsPerSecond >= 30 && world::sampleRecordsPerSecond <= 60, "room over the real 20, and still a bound");
    }
    // 5. Claims and paint reports, a window each: four paint reports and then the claim for the car the player enters,
    //    in one second. With the one counter they shared (claims dropped over 4 of both) the claim was the fifth record.
    {
        std::uint64_t sharedStart = 0;
        unsigned shared = 0, sharedClaimTaken = 0;
        for (unsigned i = 0; i < 4; ++i) (void)world::admitSampleRecord(sharedStart, shared, 7000 + i * 10, 8);
        sharedClaimTaken += world::admitSampleRecord(sharedStart, shared, 7050, 4);
        check(!sharedClaimTaken, "one shared counter drops the claim behind four paint reports (the check catches it)");
        world::ClaimWindows w;
        unsigned paints = 0;
        for (unsigned i = 0; i < 4; ++i) paints += w.admitPaint(7000 + i * 10);
        check(paints == 4 && w.admitClaim(7050), "four paint reports, then the claim: taken");
        unsigned claims = 1, more = 0;
        for (unsigned i = 0; i < 20; ++i) claims += w.admitClaim(7100 + i), more += w.admitPaint(7100 + i);
        check(claims == world::claimRecordsPerSecond && paints + more == world::paintRecordsPerSecond, "each still cut at its own limit: 4 claims, 8 paint reports");
        check(w.admitClaim(8050) && w.admitPaint(8000), "and afresh the next second");
    }
    std::printf("  old game on this server, this game on an old server, both new: no record dropped; a flood is cut to %u a second\n",
                world::sampleRecordsPerSecond);
}
/// Registry::submit for a full flood: what the limit lets one hostile session cost a tick.
void cost() {
    world::Registry registry;
    std::vector<world::EntityId> ids;
    for (unsigned i = 0; i < 32; ++i)
        ids.push_back(registry.create(world::Kind::npcVehicle, world::Policy::nearest, 1, 0, {{float(i) * 5, 0, 0}, 0, {}}, "world", 1, 0));
    const unsigned seconds = 200;
    std::uint64_t accepted = 0;
    const auto t0 = std::chrono::steady_clock::now();
    for (unsigned s = 0; s < seconds; ++s)
        for (unsigned k = 0; k < world::sampleRecordsPerSecond; ++k)
            for (unsigned i = 0; i < 32; ++i)
                accepted += registry.submit(1, ids[i], registry.find(ids[i])->grant, {{float(i) * 5 + float(k) * .01f, float(s), 0}, 0, {1, 0, 0}},
                                            std::int64_t(s) * 1000 + k * 25) == world::SampleResult::accepted;
    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
    const double perSecond = us / seconds;
    // 9 bytes of record header and count, 52 a sample with attitude (protocol/codec.cpp), 2 of frame length.
    const unsigned bytes = world::sampleRecordsPerSecond * (11 + 32 * 52);
    std::printf("  a session at the limit: %u records x 32 samples a second = %u submits, %.0f microseconds of Registry::submit a second "
                "(%.2f per 50 ms tick), %u bytes a second inbound; %llu accepted\n",
                world::sampleRecordsPerSecond, world::sampleRecordsPerSecond * 32, perSecond, perSecond / 20, bytes, (unsigned long long)accepted);
    check(perSecond < 20000, "a session at the limit costs under 1 ms of submit per tick");
    // The pose that goes out: what world::relayedSample adds to a tick. 64 viewers of 46 moving cars and people each.
    double sink = 0;
    const unsigned rounds = 2000;
    const auto t1 = std::chrono::steady_clock::now();
    for (unsigned n = 0; n < rounds; ++n)
        for (unsigned v = 0; v < 64; ++v)
            for (unsigned i = 0; i < 46; ++i) sink += world::relayedSample(*registry.find(ids[i % 32]), std::int64_t(seconds) * 1000 + 30 + n % 40).position.x;
    const double relayUs = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t1).count() / rounds;
    const auto t2 = std::chrono::steady_clock::now();
    for (unsigned n = 0; n < rounds; ++n)
        for (unsigned v = 0; v < 64; ++v)
            for (unsigned i = 0; i < 46; ++i) sink += world::relayedSample(*registry.find(ids[i % 32]), 0).position.x;
    const double plainUs = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t2).count() / rounds;
    std::printf("  a tick's poses for 64 viewers x 46 moving entities: %.1f microseconds with the relay time, %.1f without (%.0f)\n", relayUs, plainUs, sink);
    check(relayUs < 500, "the relay time costs a tick well under a millisecond with 64 viewers");
}
/// world::relayedSample and RenderClock::poseTime on their own.
void units() {
    world::Registry registry;
    const auto id = registry.create(world::Kind::npcVehicle, world::Policy::nearest, 1, 0, {{8, 0, 0}, 0, {}}, "world", 1, 1000);
    const auto *e = registry.find(id);
    check(world::relayedSample(*e, 1040).position.x == 8, "before its owner's first sample: as it is");
    check(registry.submit(1, id, e->grant, {{10, 0, 0}, 0, {40, 0, 0}}, 1100) == world::SampleResult::accepted, "a sample");
    check(std::abs(world::relayedSample(*e, 1130).position.x - 11.2f) < 1e-3f, "carried on 30 ms at 40 m/s: 1.2 m");
    check(world::relayedSample(*e, 0).position.x == 10 && world::relayedSample(*e, 1100).position.x == 10, "no time, the same time: as it is");
    check(std::abs(world::relayedSample(*e, 1070).position.x - 8.8f) < 1e-3f && std::abs(world::relayedSample(*e, 900).position.x - 7.6f) < 1e-3f,
          "it arrived while a late tick waited: carried back to the time the tick was due, 60 ms at most");
    check(std::abs(world::relayedSample(*e, 9000).position.x - (10 + 40 * .15f)) < 1e-3f, "an owner that went silent: 150 ms at most");
    check(world::relayedSample(*e, 1130).velocity.x == 40 && world::relayedSample(*e, 1130).heading == 0, "velocity and heading untouched");
    check(world::relayToViewer(*registry.find(id), 2, 1) && world::relayToViewer(*registry.find(id), 1, 1), "a pose goes to every viewer");
    registry.assign(id, 2, 1150);
    check(!world::relayToViewer(*registry.find(id), 1, 1) && world::relayToViewer(*registry.find(id), 3, 1),
          "just given to another game: the old owner is not sent its own last sample back, the others are");
    {
        world::Entity dead = *registry.find(id);  // the new owner reports a death before its first sample: pinned for good
        dead.policy = world::Policy::none;
        check(world::relayToViewer(dead, 1, 1), "a pinned body's place goes to the old owner too");
    }
    check(registry.submit(2, id, registry.find(id)->grant, {{12, 0, 0}, 0, {40, 0, 0}}, 1180) == world::SampleResult::accepted &&
          world::relayToViewer(*registry.find(id), 1, 2), "the new owner's first sample goes to it as to everyone");
    registry.assign(id, 0, 1200);
    check(world::relayedSample(*registry.find(id), 1250).position.x == 12 && world::relayToViewer(*registry.find(id), 2, 2),
          "what no game runs: as it is, to everyone");

    RenderClock clock;
    check(clock.poseTime(100, 7777, 20) == 7777, "before the clock has started: the arrival");
    for (Id tick = 1; tick <= 200; ++tick) clock.observe(tick, 100000 + tick * 50 + 30, 20);  // every pose 30 ms after its tick
    check(clock.poseTime(201, 100000 + 201 * 50 + 30, 20) == 100000 + 201 * 50 + 30, "on time: its arrival");
    check(clock.poseTime(202, 100000 + 202 * 50 + 30 + 45, 20) == 100000 + 202 * 50 + 30, "45 ms late: stamped 45 ms back");
    check(clock.poseTime(203, 100000 + 203 * 50 + 30 + 900, 20) == 100000 + 203 * 50 + 30 + 900 - 150, "after a stall: 150 ms back at most");
    check(clock.poseTime(204, 100000 + 204 * 50 + 10, 20) == 100000 + 204 * 50 + 10, "never after its arrival");

    NpcEntities npcs(20);
    Message enter{Kind::enter};
    enter.entity = 5, enter.generation = 1, enter.tick = 1, enter.hasIdentity = true, enter.identity.kind = entityNpcVehicle;
    npcs.apply(enter, 1000);
    Message pose{Kind::pose};
    pose.entity = 5, pose.generation = 1, pose.tick = 2, pose.position = {3, 0, 0, 0};
    npcs.apply(pose, 1100, 1070);
    check(npcs.all().at(5).receivedMs == 1070, "a pose is stamped with the time it is for");
    pose.tick = 3;
    npcs.apply(pose, 1150);
    check(npcs.all().at(5).receivedMs == 1150, "without one: its arrival, as before");
    pose.tick = 4;
    npcs.apply(pose, 1200, 1300);
    check(npcs.all().at(5).receivedMs == 1200, "never after its arrival");

    {
        // A car this game runs for a minute, then another game takes it: the record is led from that moment, not from
        // before this game ran it (the copy was put a full lead ahead and stood: 6 m at 50 km/h).
        NpcEntities mine(20);
        Message in{Kind::enter};
        in.entity = 9, in.generation = 1, in.tick = 1, in.hasIdentity = true, in.identity.kind = entityNpcVehicle;
        in.hasOwnership = true, in.ownership = {4, 1, intentDriveWander, 14.f, 0};
        mine.apply(in, 1000);
        check(mine.all().at(9).owner && mine.ownSample({9, 4, 0, 800, 0, 0, 0, 13.9f, 0}), "this game runs it and reports it");
        Message out{Kind::own};
        out.entity = 9, out.generation = 1, out.tick = 1200, out.hasOwnership = true, out.ownership = {4, 0, 0, 0.f, 0};
        mine.apply(out, 61000);
        const auto &n = mine.all().at(9);
        check(!n.owner && n.receivedMs == 61000 && n.pose.y == 800 && n.vy == 13.9f, "let go: its own last sample, led from now");
        const auto lead = larp::trafficLead(61000000, 61033000, larp::trafficMaxLeadUs);
        check(lead.weight == 1 && lead.elapsedUs == 33000, "a frame later it is carried a frame on, still driving");
        mine.apply(out, 62000);
        check(mine.all().at(9).receivedMs == 61000, "the same word again changes nothing");
    }
    larp::npc::Cadence reads{50}, reports{125};
    unsigned stale = 0, reported = 0;
    std::uint64_t readAt = 0;
    for (std::uint64_t t = 1000; t < 21000; t += 33) {
        const auto pass = larp::npc::reportPass(reads, reports, t);
        if (pass.read) readAt = t;
        if (pass.report) ++reported, stale += readAt != t;
    }
    check(reported >= 155 && reported <= 161 && stale == 0, "every report carries poses read on its own pass (" + std::to_string(reported) + " reports)");
}
/// The chain now against the chain before, on the numbers the changes are for. Loose bounds: they fail on a fall back to
/// the old behaviour, not on a few percent.
void gate() {
    header();
    for (const auto &n : nets)
        for (const auto &s : scenes(runMs)) {
            const auto a = average(s.car, s.ped, runMs, configOf(n, Build::before())), b = average(s.car, s.ped, runMs, configOf(n, Build::now()));
            line(std::string("before  ") + s.name + ", " + n.name, a);
            line(std::string("now     ") + s.name + ", " + n.name, b);
            const std::string name = std::string(s.name) + ", " + n.name;
            check(a.dropped > 0 && b.dropped == 0, name + ": no record is dropped any more");
            check(b.gaps * 5 <= a.gaps * 4, name + ": fewer waits for a car's next sample (what is left is the link's loss)");
            check(b.car.speedErrMean <= .8 * a.car.speedErrMean, name + ": a car's speed is drawn steadier");
            check(b.car.errP95 <= .8 * a.car.errP95 + .01, name + ": a car is drawn nearer its own line");
            check(b.car.lagMs <= a.car.lagMs, name + ": a car is drawn no later");
            check(b.ped.errP95 <= a.ped.errP95 + .01 && b.ped.speedErrMean <= a.ped.speedErrMean + .01, name + ": a person is drawn no worse");
            check(b.bytesPerS <= a.bytesPerS * 1.02, name + ": no more bytes to a viewer");
        }
}
}  // namespace

int main(int argc, char **argv) {
    const std::string suite = argc > 1 ? argv[1] : "gate";
    try {
        if (suite == "table") table();
        else if (suite == "ablate") ablate();
        else if (suite == "mixed-versions") mixedVersions();
        else if (suite == "records") records();
        else if (suite == "late-ticks") lateTicks();
        else if (suite == "handovers") handovers();
        else if (suite == "stall-events") stallEvents();
        else if (suite == "rest") rest();
        else if (suite == "cost") cost();
        else if (suite == "units") units();
        else if (suite == "gate") gate();
        else throw std::runtime_error("unknown suite " + suite);
    } catch (const std::exception &e) {
        std::printf("%s\n", e.what());
        return 1;
    }
    std::printf("ok %s\n", suite.c_str());
    return 0;
}
