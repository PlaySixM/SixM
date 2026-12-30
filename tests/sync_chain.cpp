// Player sync, end to end and deterministic: one player's movement through every hop, with the real code of each hop.
//
//   source game frame   position read every frame, velocity by MotionEstimator (adapters/larp/motion_estimate.hpp)
//   mailbox             latest value; the source client reads it on its own loop
//   source client       an intent every 33 ms (syncDue), with the sample when the mailbox has a new one (session.hpp)
//   uplink              half the round trip plus jitter, in order (TCP)
//   server              World::sample / World::intent on arrival, World::step every 50 ms, the rate scheduler's pick
//                       (Scheduler::pickDue) and the marker's presentation version, as Server::emitView does
//   downlink            half the round trip plus jitter, in order; optionally held back (a stall) and released at once
//   viewer client       RenderClock + Replicas (client/replicas.cpp), a pass every loop period
//   mailbox             pose, velocity and the time it was presented
//   viewer game frame   leadPed + PedFollow::step (adapters/larp/ped_follow.hpp) against a simulated ped
//
// The existing suites test each hop against an ideal neighbour (ped-follow-* feeds PedFollow exact positions on exact
// 50 ms ticks): none of them could show a walk that speeds up and slows down because a sample's age changes from one
// tick to the next. This one measures what a viewer sees against the ground truth:
//   late / held      share of the viewer client's passes drawn past the newest pose / frozen there, moving only
//   position error   the drawn position against the truth, after taking out the mean latency (which is reported)
//   speed error      the drawn speed against the truth's (a steady walk drawn at a changing speed is the "laggy" look)
//   longest freeze   the body standing while the player moves
//   glide            how much of the body's way was made by placements, or while its legs were not in a gait
// The simulated ped is a model (the game's travel task is not available headless): its numbers compare builds, they do
// not predict the game's. The client-level numbers (late, held, position and speed error) are the real code's.
//
// Suites: "baseline" prints the 0.2.45 behaviour (every fix off), "fixed" the current one, "matrix" both over frame
// rates and round trips, "stalls" across a stall of each hop; "gate" fails when the fixed chain is not clearly better.
#define _CRT_SECURE_NO_WARNINGS
#include "adapters/larp/motion_estimate.hpp"
#include "adapters/larp/ped_follow.hpp"
#include "adapters/mock/marker.hpp"
#include "client/render_clock.hpp"
#include "client/replicas.hpp"
#include "server/entity_registry.hpp"
#include "server/world.hpp"
#include "shared/sample_time.hpp"
#include "shared/sync_cadence.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

using namespace sixm;
using sixm::larp::NativePose;
using sixm::larp::PedFollow;
using sixm::larp::PedStep;
using sixm::larp::Vec3f;

namespace {
void check(bool ok, const std::string &what) {
    if (!ok) throw std::runtime_error("failed: " + what);
}
constexpr float pi = 3.14159265f;

// ---- ground truth ---------------------------------------------------------------------------------------------------
struct Truth {
    float x{}, y{}, z{}, radians{};
};
struct Track {
    std::vector<Truth> at;  // index: ms
    Truth operator()(double ms) const {
        if (ms <= 0) return at.front();
        const auto i = std::size_t(ms);
        if (i + 1 >= at.size()) return at.back();
        const float f = float(ms - double(i));
        const auto &a = at[i], &b = at[i + 1];
        return {a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f, a.z + (b.z - a.z) * f, b.radians};
    }
    float speed(double ms) const {
        const auto a = (*this)(ms - 25), b = (*this)(ms + 25);
        return std::hypot(b.x - a.x, b.y - a.y) * 20.f;
    }
};
/// The velocity the player asks for (m/s), reached at most `accel` m/s^2 (a ped has momentum).
Track makeTrack(unsigned ms, const std::function<Vec3f(double)> &velocity, float accel = 8.f) {
    Track t;
    t.at.resize(ms + 1);
    Truth p{};
    Vec3f v{};
    for (unsigned i = 0; i <= ms; ++i) {
        const auto want = velocity(i / 1000.0);
        const float cx = want.x - v.x, cy = want.y - v.y, c = std::hypot(cx, cy), lim = accel / 1000.f;
        if (c > lim) v = {v.x + cx / c * lim, v.y + cy / c * lim, 0};
        else v = want;
        if (std::hypot(v.x, v.y) > .1f) p.radians = std::atan2(-v.x, v.y);
        t.at[i] = p;
        p.x += v.x / 1000.f;
        p.y += v.y / 1000.f;
    }
    return t;
}

// ---- the viewer's adapter: what Replicas presents --------------------------------------------------------------------
struct Shown {
    Pose pose{};
    Velocity velocity{};
    bool any{};
};
struct CaptureAdapter : MarkerAdapter {
    Shown shown;
    void presentMoving(Handle h, Pose p, Velocity v) override {
        MarkerAdapter::present(h, p);
        shown = {p, v, true};
    }
};

// ---- the remote ped in the viewer's game (a model) -------------------------------------------------------------------
/// As tests/ped_follow.cpp's stand-in (a travel task with momentum, a gait speed per blend that is not PedFollow's),
/// plus what the travel task is known to do (ped_follow.hpp: "each dispatch restarts the task's locomotion"): a walk
/// from standing begins startMs after its dispatch, and for restartMs after a dispatch during a walk the legs are not
/// in a gait (the body carries on). Both times are assumptions.
struct SimPed {
    NativePose pose{};
    float vx{}, vy{};
    int task{1};
    NativePose goal{};
    float blend{1};
    double startMs = 200, restartMs = 100;
    double noGaitUntil{}, idleUntil{};
    bool inGait(double now) const { return task == 3 && now >= noGaitUntil && std::hypot(vx, vy) > .2f; }
    NativePose read() const {
        NativePose p = pose;
        p.radians = std::fmod(p.radians + 2.f * pi, 2.f * pi);
        return p;
    }
    static float gaitSpeed(float b) {
        if (b <= 1.f) return 1.3f;
        if (b <= 1.5f) return 1.3f + (b - 1.f) * 2.f * (5.f - 1.3f);
        return 5.f + (b - 1.5f) * 2.f * (6.6f - 5.f);
    }
    void command(const PedStep &s, double now) {
        if (s.command == 3) {
            if (task == 3 && std::hypot(vx, vy) > .2f) noGaitUntil = now + restartMs;
            else idleUntil = noGaitUntil = now + startMs;
        }
        task = s.command;
        goal = s.goal;
        blend = s.blend;
    }
    /// Returns how far the placement moved the body.
    float place(const PedStep &s) {
        if (s.place == PedStep::Place::none || !(std::abs(s.at.radians) <= 3.142f)) return 0;
        const float d = std::hypot(s.at.x - pose.x, s.at.y - pose.y);
        pose.x = s.at.x;
        pose.y = s.at.y;
        pose.z = s.at.z;
        if (s.place == PedStep::Place::snap) pose.radians = s.at.radians;
        return d;
    }
    void turnToward(float heading, float rate, float dt) {
        const float d = larp::wrapPedRadians(heading - pose.radians);
        pose.radians = larp::wrapPedRadians(pose.radians + std::clamp(d, -rate * dt, rate * dt));
    }
    /// Returns how far the task moved the body.
    float advance(float dt, double now) {
        constexpr float accel = 8.f;
        float wantX = 0, wantY = 0;
        if (task == 3 && now >= idleUntil) {
            const float dx = goal.x - pose.x, dy = goal.y - pose.y, d = std::hypot(dx, dy);
            if (d < .08f) task = 1;
            else {
                const float speed = std::min(gaitSpeed(blend), std::sqrt(2.f * accel * std::max(d - .05f, 0.f)));
                wantX = dx / d * speed;
                wantY = dy / d * speed;
                turnToward(std::atan2(-dx, dy), 10.f, dt);
            }
        } else if (task == 2) {
            turnToward(goal.radians, 3.f, dt);
        }
        const float cx = wantX - vx, cy = wantY - vy, c = std::hypot(cx, cy), lim = accel * dt;
        if (c > lim) { vx += cx / c * lim; vy += cy / c * lim; }
        else { vx = wantX; vy = wantY; }
        pose.x += vx * dt;
        pose.y += vy * dt;
        return std::hypot(vx, vy) * dt;
    }
};

// ---- the chain --------------------------------------------------------------------------------------------------------
struct Fixes {
    bool project{};      ///< the source client carries a sample on by its age (shared/sample_time.hpp)
    bool serverTime{};   ///< World::step(nowMs): a sample is drawn at its real age at the tick
    bool worldGoal{};    ///< the travel task is aimed at a fixed point (adapters/larp/world_walk.hpp)
    static Fixes none() { return {}; }
    static Fixes all() { return {true, true, true}; }
    static Fixes timing() { return {true, true, false}; }
};
enum class Stall { none, sourceGame, server, downlink };
struct Config {
    double sourceFps = 60, viewerFps = 60;
    double rttMs = 40, jitterMs = 6;
    float distanceM = 20;          ///< viewer to player (the rate scheduler: every tick within 60 m, every second to 150 m)
    float limitMps = 10;           ///< the server's movement limit for this player (powers raise it)
    double sourceLoopMs = 16, viewerLoopMs = 16;  ///< the client process's loop period (the owner's log: 15-19 ms)
    unsigned floorMs = 100;        ///< the render delay floor of a paired game (client/main.cpp)
    bool otherTraffic = true;      ///< some other entity's pose arrives every tick (NPCs, cars), as on the live server
    float viewerTurn = 0;          ///< rad/s: the viewer looks round (its offsets swing with it)
    float viewerSpeed = 0;         ///< m/s: the viewer runs alongside (the travel task is aimed relative to the viewer)
    Stall stall = Stall::none;
    double stallAtMs = 6000, stallMs = 400;
    Fixes fixes;
    std::uint64_t seed = 7;
};
struct Result {
    // viewer client (the real code)
    double latePct{}, heldPct{};
    double latencyMs{}, errMeanM{}, errP95M{}, errMaxM{};
    double speedErrMean{}, speedErrP95{}, speedBadPct{};
    // viewer game (PedFollow on the model ped)
    double bodyLatencyMs{}, bodyErrMeanM{}, bodyErrP95M{}, bodyErrMaxM{};
    double freezeMs{}, glidePct{}, tasksPerS{};
    unsigned snaps{};
    double samplesPerS{}, posesPerS{};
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
/// The lag (ms, 0..800) that best aligns `points` (time, x, y) with the truth, and the errors left at it.
struct Fit { double lagMs{}, mean{}, p95{}, max{}; };
struct Point { double ms; float x, y; };
Fit fit(const Track &track, const std::vector<Point> &points) {
    Fit best;
    best.mean = 1e9;
    for (double lag = 0; lag <= 800; lag += 5) {
        double sum = 0;
        for (const auto &p : points) {
            const auto t = track(p.ms - lag);
            sum += std::hypot(p.x - t.x, p.y - t.y);
        }
        const double mean = points.empty() ? 0 : sum / double(points.size());
        if (mean < best.mean) best = {lag, mean, 0, 0};
    }
    std::vector<double> errors;
    for (const auto &p : points) {
        const auto t = track(p.ms - best.lagMs);
        errors.push_back(std::hypot(p.x - t.x, p.y - t.y));
    }
    best.p95 = quantile(errors, .95);
    best.max = errors.empty() ? 0 : *std::max_element(errors.begin(), errors.end());
    return best;
}

Result run(const Track &track, unsigned ms, const Config &c) {
    constexpr unsigned hz = 20;
    Rng rng{c.seed};
    const auto stalled = [&](Stall which, double t) { return c.stall == which && t >= c.stallAtMs && t < c.stallAtMs + c.stallMs; };

    // The server and its two players.
    World world(hz);
    const Grant source = world.reserve(), viewer = world.reserve();
    const auto start = track(0);
    world.join(source, Pose{start.x, start.y, 0, 0});
    world.join(viewer, Pose{start.x + c.distanceM, start.y, 0, 0});
    world::Scheduler scheduler;
    world::Scheduler::Rates rates;

    // The source's game and client.
    larp::MotionEstimator estimator;
    struct Mail { std::uint64_t sequence{}; double captureMs{}; Truth at{}; Vec3f velocity{}; } mail;
    std::uint64_t readSequence = 0, nextInput = 0;
    Id sequence = 0;
    double nextSourceFrame = 0, nextSourceLoop = 3;
    struct Wire { double arrival; Message m; };
    std::deque<Wire> uplink, downlink;
    double lastUp = 0, lastDown = 0;
    unsigned samplesSent = 0, posesSent = 0;

    // The viewer's client and game.
    CaptureAdapter adapter;
    adapter.start();
    Replicas replicas(adapter, viewer.session, hz);
    RenderClock clock;
    double renderTick = 0, nextViewerLoop = 7, nextViewerFrame = 11;
    bool entered = false;
    struct Published { Shown shown; std::uint64_t us{}; } published;
    PedFollow follow;
    SimPed ped;
    ped.pose = {start.x, start.y, 0, 0};
    NativePose aimedFrom{}, aimedAt{};
    NativePose viewerPose{start.x + c.distanceM, start.y, 0, 0};

    std::vector<Point> drawn, body;
    std::vector<double> speedErrors;
    unsigned speedBad = 0, speedCount = 0;
    Shown lastShown;
    double lastShownMs = 0;
    double freezeSince = -1, freezeMax = 0, slideM = 0, wayM = 0;
    unsigned dispatches = 0;
    double nextTick = 50, serverBehind = 0;
    const double settle = 2500;

    for (double t = 0; t < ms; t += 1) {
        // ---- source game frame
        if (t >= nextSourceFrame) {
            if (!stalled(Stall::sourceGame, t)) {
                const auto p = track(t);
                const auto e = estimator.observe({p.x, p.y, p.z}, std::uint64_t(t * 1000));
                mail = {mail.sequence + 1, t, p, e.source ? e.velocity : Vec3f{}};
            }
            nextSourceFrame += 1000.0 / c.sourceFps * (.9 + .2 * rng.next());
        }
        // ---- source client pass (ClientSession::update)
        if (t >= nextSourceLoop) {
            nextSourceLoop += c.sourceLoopMs * (.9 + .2 * rng.next());
            if (syncDue(nextInput, std::uint64_t(t), 33)) {
                Message m{Kind::intent};
                m.session = source.session;
                m.entity = source.entity;
                m.grant = source.version;
                m.sequence = ++sequence;
                m.stamp = Id(t);
                const float heading = -mail.at.radians * 180.f / pi;
                const auto &v = mail.velocity;
                const float k = std::max(1.f, std::hypot(v.x, v.y) / 10.f);
                m.motion = {v.x / 10 / k, v.y / 10 / k, heading, 0};
                if (mail.sequence > readSequence && t - mail.captureMs <= 250) {  // LiveAdapter::localSample
                    readSequence = mail.sequence;
                    m.hasPlayerSample = true;
                    Pose at{mail.at.x, mail.at.y, heading, mail.at.z};
                    const Velocity velocity{v.x, v.y, v.z};
                    if (c.fixes.project) at = synctime::projectSample(at, velocity, std::uint64_t((t - mail.captureMs) * 1000));
                    m.playerSample = {at, velocity};
                    ++samplesSent;
                }
                lastUp = std::max(lastUp, t + c.rttMs / 2 + c.jitterMs * rng.next());
                uplink.push_back({lastUp, m});
            }
        }
        // ---- server: records as they arrive, a tick every 50 ms (a stalled server makes its ticks up afterwards)
        if (!stalled(Stall::server, t)) {
            while (!uplink.empty() && uplink.front().arrival <= t) {
                const auto &m = uplink.front().m;
                if (m.hasPlayerSample) (void)world.sample(source, m, c.limitMps, Id(t));
                else (void)world.intent(source, m);
                uplink.pop_front();
            }
            if (t >= nextTick) {
                serverBehind = t - nextTick;
                world.step(c.fixes.serverTime ? Id(nextTick) : 0);
                nextTick += 50;
                const auto &marker = world.markers.at(source.entity);
                const auto velocity = world.velocityOf(marker);
                std::vector<world::Scheduler::Candidate> candidates;
                candidates.push_back({source.entity, world::Kind::playerPed, c.distanceM, std::hypot(velocity.x, velocity.y, velocity.z),
                                      marker.presentationVersion(velocity), false, false, 26});
                const auto chosen = scheduler.pickDue(viewer.session, candidates, hz, world.tick, rates, 1300);
                const double arrival = lastDown = std::max(lastDown, t + c.rttMs / 2 + c.jitterMs * rng.next());
                if (!entered || !chosen.empty()) {
                    Message m{entered ? Kind::pose : Kind::enter};
                    m.session = viewer.session;
                    m.entity = source.entity;
                    m.generation = 1;
                    m.tick = world.tick;
                    m.position = marker.pose;
                    m.hasPlayerSample = true;
                    m.playerSample.velocity = velocity;
                    downlink.push_back({arrival, m});
                    if (entered) ++posesSent;
                    entered = true;
                } else if (c.otherTraffic) {
                    Message m{Kind::baselineEnd};  // stands for another entity's pose on this tick: only the clock sees it
                    m.tick = world.tick;
                    downlink.push_back({arrival, m});
                }
            }
        }
        (void)serverBehind;
        // ---- viewer client pass (ClientSession::receive + update)
        if (t >= nextViewerLoop) {
            nextViewerLoop += c.viewerLoopMs * (.9 + .2 * rng.next());
            if (!stalled(Stall::downlink, t))
                while (!downlink.empty() && downlink.front().arrival <= t) {
                    const auto &m = downlink.front().m;
                    if (m.kind != Kind::baselineEnd) replicas.apply(m);
                    clock.observe(m.tick, Id(t), hz);
                    downlink.pop_front();
                }
            if (clock.started) {
                renderTick = std::max(renderTick, clock.advance(Id(t), c.floorMs, hz));
                adapter.shown.any = false;
                replicas.render(renderTick, Id(t));
                if (adapter.shown.any) {
                    published = {adapter.shown, std::uint64_t(t * 1000)};
                    const auto &s = adapter.shown;
                    if (t >= settle) {
                        const double lagGuess = 150;
                        const float truthSpeed = track.speed(t - lagGuess);
                        if (truthSpeed > .5f) drawn.push_back({t, s.pose.x, s.pose.y});
                        if (lastShown.any && t > lastShownMs && truthSpeed > .5f) {
                            const float speed = std::hypot(s.pose.x - lastShown.pose.x, s.pose.y - lastShown.pose.y) / float((t - lastShownMs) / 1000);
                            // against the truth's speed over the same stretch, anywhere within the latency window
                            float nearest = 1e9f;
                            for (double lag = 60; lag <= 360; lag += 20)
                                nearest = std::min(nearest, std::abs(speed - track.speed(t - lag)));
                            speedErrors.push_back(nearest);
                            ++speedCount;
                            if (nearest > std::max(.75f, .35f * truthSpeed)) ++speedBad;
                        }
                    }
                    lastShown = s;
                    lastShownMs = t;
                }
            }
        }
        // ---- viewer game frame (RemoteReservations::frame)
        if (t >= nextViewerFrame) {
            const double frameMs = 1000.0 / c.viewerFps * (.9 + .2 * rng.next());
            nextViewerFrame += frameMs;
            if (published.us) {
                const auto nowUs = std::uint64_t(t * 1000);
                const auto &s = published.shown;
                const NativePose at{s.pose.x, s.pose.y, s.pose.z, -s.pose.heading * pi / 180.f};
                const Vec3f v{s.velocity.x, s.velocity.y, s.velocity.z};
                const Vec3f velocity = larp::playerFrameVelocity(v, published.us, nowUs);
                const NativePose target = larp::leadPed(at, v, published.us, nowUs);
                if (c.viewerSpeed > 0 && t > 500) {  // alongside the player, on a parallel line
                    viewerPose.x += c.viewerSpeed * .6f * float(frameMs / 1000);
                    viewerPose.y += c.viewerSpeed * .8f * float(frameMs / 1000);
                }
                if (c.viewerTurn && t > 500) viewerPose.radians = larp::wrapPedRadians(viewerPose.radians + c.viewerTurn * float(frameMs / 1000));
                follow.worldGoal = c.fixes.worldGoal;
                const auto step = follow.step(ped.read(), target, velocity, nowUs, &viewerPose);
                const bool gaitBefore = ped.inGait(t);
                const float placedM = ped.place(step);
                if (step.command) {
                    ped.command(step, t);
                    aimedFrom = viewerPose;
                    aimedAt = step.goal;
                    follow.accepted(step, nowUs);
                    if (t >= settle) ++dispatches;
                }
                if (!c.fixes.worldGoal && ped.task == 3) {  // the relative task's goal goes where the viewer's own ped takes it
                    const float a = viewerPose.radians - aimedFrom.radians, ox = aimedAt.x - aimedFrom.x, oy = aimedAt.y - aimedFrom.y;
                    ped.goal.x = viewerPose.x + ox * std::cos(a) - oy * std::sin(a);
                    ped.goal.y = viewerPose.y + ox * std::sin(a) + oy * std::cos(a);
                }
                const float walkedM = ped.advance(float(frameMs / 1000), t);
                if (t >= settle) {
                    const float truthSpeed = track.speed(t - 200);
                    if (truthSpeed > .5f) {
                        body.push_back({t, ped.pose.x, ped.pose.y});
                        wayM += placedM + walkedM;
                        slideM += placedM + (gaitBefore || ped.inGait(t) ? 0.f : walkedM);
                    }
                    const bool frozen = truthSpeed > 1.f && (placedM + walkedM) / float(frameMs / 1000) < .2f;
                    if (!frozen) freezeSince = -1;
                    else {
                        if (freezeSince < 0) freezeSince = t;
                        freezeMax = std::max(freezeMax, t + frameMs - freezeSince);
                    }
                }
            }
        }
    }
    Result r;
    const auto &replica = replicas.visible().at(source.entity);
    const auto &n = replica.counts;
    r.latePct = n.movingFrames ? 100.0 * n.movingLate / n.movingFrames : 0;
    r.heldPct = n.movingFrames ? 100.0 * n.movingHeld / n.movingFrames : 0;
    const auto d = fit(track, drawn);
    r.latencyMs = d.lagMs; r.errMeanM = d.mean; r.errP95M = d.p95; r.errMaxM = d.max;
    double sum = 0;
    for (double e : speedErrors) sum += e;
    r.speedErrMean = speedErrors.empty() ? 0 : sum / double(speedErrors.size());
    r.speedErrP95 = quantile(speedErrors, .95);
    r.speedBadPct = speedCount ? 100.0 * speedBad / speedCount : 0;
    const auto b = fit(track, body);
    r.bodyLatencyMs = b.lagMs; r.bodyErrMeanM = b.mean; r.bodyErrP95M = b.p95; r.bodyErrMaxM = b.max;
    r.freezeMs = freezeMax;
    r.glidePct = wayM > 0 ? 100.0 * slideM / wayM : 0;
    r.tasksPerS = dispatches / ((ms - settle) / 1000.0);
    r.snaps = follow.stats.snaps;
    r.samplesPerS = samplesSent / (ms / 1000.0);
    r.posesPerS = posesSent / (ms / 1000.0);
    return r;
}

// ---- scenarios --------------------------------------------------------------------------------------------------------
Track steady(float speed, unsigned ms) {
    return makeTrack(ms, [=](double t) { return t < .5 ? Vec3f{} : Vec3f{speed * .6f, speed * .8f, 0}; });
}
/// Walks, stops, runs, turns: what a player does.
Track mixed(unsigned ms) {
    return makeTrack(ms, [](double t) {
        const double phase = std::fmod(t, 12.0);
        if (phase < 3) return Vec3f{0, 1.5f, 0};
        if (phase < 4.5) return Vec3f{};
        if (phase < 7.5) return Vec3f{4.5f, 0, 0};
        if (phase < 9) return Vec3f{3.2f, 3.2f, 0};
        if (phase < 10) return Vec3f{};
        return Vec3f{-1.f, -1.f, 0};
    });
}
void header() {
    std::printf("  %-34s | late%% held%% | lat ms  err mean/p95/max m | speed err mean/p95 m/s bad%% | body: lat ms err mean/p95 m "
                "freeze ms glide%% tasks/s snaps | samples/s poses/s\n", "");
}
void line(const std::string &name, const Result &r) {
    std::printf("  %-34s | %5.1f %5.1f | %5.0f  %.3f/%.3f/%.3f | %.2f/%.2f %5.1f | %5.0f %.3f/%.3f %6.0f %5.1f %5.2f %3u | %4.1f %4.1f\n",
                name.c_str(), r.latePct, r.heldPct, r.latencyMs, r.errMeanM, r.errP95M, r.errMaxM, r.speedErrMean, r.speedErrP95,
                r.speedBadPct, r.bodyLatencyMs, r.bodyErrMeanM, r.bodyErrP95M, r.freezeMs, r.glidePct, r.tasksPerS, r.snaps,
                r.samplesPerS, r.posesPerS);
}
struct Case { const char *name; double sourceFps, viewerFps, rttMs, jitterMs; float distanceM; };
const Case reference[] = {
    {"60/60 fps rtt 40 near", 60, 60, 40, 6, 20},
    {"30/30 fps rtt 40 near", 30, 30, 40, 6, 20},
    {"30/30 fps rtt 40 mid (100 m)", 30, 30, 40, 6, 100},
    {"10/60 fps rtt 40 near", 10, 60, 40, 6, 20},
    {"60/10 fps rtt 40 near", 60, 10, 40, 6, 20},
    {"5/30 fps rtt 40 near", 5, 30, 40, 6, 20},
    {"30/5 fps rtt 40 near", 30, 5, 40, 6, 20},
    {"30/30 fps rtt 120 near", 30, 30, 120, 16, 20},
    {"30/30 fps rtt 200 near", 30, 30, 200, 30, 20},
};
Config configOf(const Case &k, Fixes fixes) {
    Config c;
    c.sourceFps = k.sourceFps; c.viewerFps = k.viewerFps; c.rttMs = k.rttMs; c.jitterMs = k.jitterMs; c.distanceM = k.distanceM;
    c.fixes = fixes;
    return c;
}
void table(const char *title, Fixes fixes) {
    std::printf("%s\n", title);
    const struct { const char *name; Track track; } tracks[] = {{"run 4.5", steady(4.5f, 20000)}, {"mixed", mixed(26000)}};
    header();
    for (const auto &t : tracks)
        for (const auto &k : reference)
            line(std::string(t.name) + " " + k.name, run(t.track, unsigned(t.track.at.size() - 1), configOf(k, fixes)));
}
/// Each fix on its own: which one carries which number. (A third candidate, a per-player render delay from each
/// player's own pose pace, was measured here and dropped: no fewer late passes, and a larger position error at 100 m.)
void ablate() {
    const struct { const char *name; Fixes fixes; } sets[] = {
        {"none", {}}, {"project only", {true, false}}, {"server time only", {false, true}}, {"both", Fixes::timing()}, {"both + fixed point", Fixes::all()}};
    const struct { const char *name; Track track; } tracks[] = {{"run 4.5", steady(4.5f, 20000)}, {"mixed", mixed(26000)}};
    header();
    for (const auto &t : tracks)
        for (const auto &k : {reference[1], reference[2], reference[3]})
            for (const auto &f : sets)
                line(std::string(t.name) + " " + k.name + ": " + f.name, run(t.track, unsigned(t.track.at.size() - 1), configOf(k, f.fixes)));
}
/// What a player does, one thing at a time, at the game's usual 30 fps on an ordinary and on a poor link (prints only).
void phases() {
    const unsigned ms = 30000;
    const auto every = [](double period, double on, Vec3f go) {
        return [=](double t) { return std::fmod(t, period) < on ? go : Vec3f{}; };
    };
    const struct { const char *name; Track track; } tracks[] = {
        {"walking 1.5 m/s", steady(1.5f, ms)},
        {"sprinting 7 m/s", steady(7.f, ms)},
        {"starting and stopping (walk)", makeTrack(ms, every(4, 2.5, {.9f, 1.2f, 0}))},
        {"starting and stopping (run)", makeTrack(ms, every(4, 2.5, {2.7f, 3.6f, 0}))},
        {"stands 9 s, then runs 3 s", makeTrack(ms, [](double t) { return std::fmod(t, 12.0) < 9 ? Vec3f{} : Vec3f{2.7f, 3.6f, 0}; })},
        {"turning (run, 90 degrees every 2 s)", makeTrack(ms, [](double t) {
             const int leg = int(t / 2) % 4;
             return leg == 0 ? Vec3f{0, 4.5f, 0} : leg == 1 ? Vec3f{4.5f, 0, 0} : leg == 2 ? Vec3f{0, -4.5f, 0} : Vec3f{-4.5f, 0, 0};
         })},
    };
    header();
    for (const auto &t : tracks)
        for (const Case &k : {Case{"30/30 fps rtt 60", 30, 30, 60, 12, 20}, Case{"30/30 fps rtt 120", 30, 30, 120, 30, 20}})
            line(std::string(t.name) + " " + k.name, run(t.track, ms, configOf(k, Fixes::all())));
    std::printf("the same with nothing else in view (no server people or cars: an interior, a server without them)\n");
    for (const auto &t : tracks) {
        auto c = configOf(Case{"30/30 fps rtt 60", 30, 30, 60, 12, 20}, Fixes::all());
        c.otherTraffic = false;
        line(std::string(t.name) + " alone", run(t.track, ms, c));
    }
}
/// Two players with nothing else moving in view (an interior, a server without its own people and cars): one stands for
/// nine seconds, then runs. A standing player is sent once a second; the render clock took that for the pace of the
/// snapshots, its delay grew to the 350 ms limit, and the start was drawn a quarter second late and then hurried.
void alone() {
    const unsigned ms = 36000;
    const auto track = makeTrack(ms, [](double t) { return std::fmod(t, 12.0) < 9 ? Vec3f{} : Vec3f{2.7f, 3.6f, 0}; });
    header();
    for (const Case &k : {Case{"30/30 fps rtt 60", 30, 30, 60, 12, 20}, Case{"30/30 fps rtt 120", 30, 30, 120, 30, 20}}) {
        auto c = configOf(k, Fixes::all());
        const auto busy = run(track, ms, c);
        c.otherTraffic = false;
        const auto quiet = run(track, ms, c);
        line(std::string("street with traffic, ") + k.name, busy);
        line(std::string("nothing else in view, ") + k.name, quiet);
        check(quiet.errP95M <= busy.errP95M + .08, std::string(k.name) + ": the start is drawn where it is (p95 " + std::to_string(quiet.errP95M) + " m; was 0.66)");
        check(quiet.speedErrMean <= busy.speedErrMean + .05, std::string(k.name) + ": and at its own speed");
        check(quiet.freezeMs <= busy.freezeMs + 60, std::string(k.name) + ": the body sets off as soon as on a busy street");
        check(quiet.latencyMs <= busy.latencyMs + 15, std::string(k.name) + ": no more delay than on a busy street");
    }
}
void baseline() { table("0.2.45 chain (no timing fix)", Fixes::none()); }
void fixed() { table("fixed chain", Fixes::all()); }
void matrix() {
    const auto track = mixed(26000);
    std::printf("mixed track, source fps x viewer fps x round trip: before -> after\n");
    for (double rtt : {20., 80., 200.})
        for (double source : {60., 30., 10., 5.})
            for (double view : {60., 30., 10., 5.}) {
                Case k{"", source, view, rtt, rtt * .15, 20};
                const auto a = run(track, 26000, configOf(k, Fixes::none())), b = run(track, 26000, configOf(k, Fixes::all()));
                std::printf("  rtt %3.0f src %2.0f view %2.0f | held %5.1f -> %5.1f | late %5.1f -> %5.1f | err p95 %.3f -> %.3f m | speed err "
                            "%.2f -> %.2f m/s | bad speed %5.1f -> %5.1f %% | body err p95 %.3f -> %.3f | freeze %4.0f -> %4.0f ms | glide "
                            "%4.1f -> %4.1f %% | tasks %.2f -> %.2f /s\n",
                            rtt, source, view, a.heldPct, b.heldPct, a.latePct, b.latePct, a.errP95M, b.errP95M, a.speedErrMean, b.speedErrMean,
                            a.speedBadPct, b.speedBadPct, a.bodyErrP95M, b.bodyErrP95M, a.freezeMs, b.freezeMs, a.glidePct, b.glidePct,
                            a.tasksPerS, b.tasksPerS);
            }
}
void stalls() {
    const auto track = steady(4.5f, 14000);
    const struct { const char *name; Stall stall; double ms; } kinds[] = {
        {"source game stalls 400 ms", Stall::sourceGame, 400}, {"server stalls 300 ms", Stall::server, 300},
        {"downlink stalls 400 ms", Stall::downlink, 400}, {"downlink stalls 1500 ms", Stall::downlink, 1500}};
    header();
    for (const auto &k : kinds)
        for (const bool on : {false, true}) {
            Config c;
            c.sourceFps = c.viewerFps = 30;
            c.stall = k.stall;
            c.stallMs = k.ms;
            c.fixes = on ? Fixes::all() : Fixes::none();
            const auto r = run(track, 14000, c);
            line(std::string(k.name) + (on ? " fixed" : " 0.2.45"), r);
            // After any stall the replica is back on the player: no error left behind, no freeze longer than the stall
            // plus what dead reckoning cannot cover.
            if (on) check(r.freezeMs <= k.ms + 700, std::string(k.name) + ": the body froze far longer than the stall");
        }
}
/// Two players running side by side. ViceHook aims the travel task at an offset from the VIEWER's ped, so the task's
/// goal moves whenever the viewer does and PedFollow has to aim it again (anchorSlackM): the task is restarted about
/// three times a second however clean the target is. Aimed at a fixed point (world_walk.hpp) it is left to walk.
void together() {
    const auto track = steady(4.5f, 20000);
    header();
    const struct { const char *name; float speed, turn; } viewers[] = {{"stands", 0, 0}, {"runs alongside", 4.5f, 0}, {"looks round", 0, 1.5f}};
    const struct { const char *name; Fixes fixes; } sets[] = {{"0.2.45", Fixes::none()}, {"timing", Fixes::timing()}, {"timing + fixed point", Fixes::all()}};
    for (const auto &v : viewers) {
        Result first{};
        for (const auto &f : sets) {
            Config c;
            c.sourceFps = c.viewerFps = 30;
            c.distanceM = 4;
            c.viewerSpeed = v.speed;
            c.viewerTurn = v.turn;
            c.fixes = f.fixes;
            const auto r = run(track, 20000, c);
            line(std::string(v.name) + ": " + f.name, r);
            if (!f.fixes.serverTime) first = r;
            if (f.fixes.worldGoal) {
                check(r.tasksPerS <= .55 * first.tasksPerS && r.tasksPerS <= 1.6, std::string("viewer ") + v.name + ": the walk is left to go on");
                check(r.glidePct <= first.glidePct && r.bodyErrP95M <= first.bodyErrP95M + .02, std::string("viewer ") + v.name + ": the body is no further off");
            }
        }
    }
}
/// World::step(nowMs) on its own: a player moving at a constant velocity, its samples arriving at any point between
/// two ticks and some of them late, is on its line at every tick; a sender that stops is carried on for a bounded time
/// and then stands (its velocity sent as zero); the projection the client applies is bounded as well.
void timing() {
    World world(20);
    const Grant g = world.reserve();
    world.join(g, Pose{});
    Rng rng{99};
    const Velocity v{3.f, 4.f, 0};
    Id sequence = 0;
    double worst = 0, nextSample = 1000, nextTick = 1000;
    std::deque<std::pair<double, Message>> wire;
    for (double t = 1000; t < 9000; t += 1) {
        if (t >= nextSample && t < 7000) {
            nextSample += 30 + 20 * rng.next();
            Message m{Kind::intent};
            m.session = g.session; m.entity = g.entity; m.grant = g.version;
            m.sequence = ++sequence;
            m.stamp = Id(t) + 500000;  // the client's clock is not the server's
            m.hasPlayerSample = true;
            const float s = float(t - 1000) / 1000;
            m.playerSample = {Pose{v.x * s, v.y * s, 0, 0}, v};
            const double late = rng.next() < .2 ? 10 + 50 * rng.next() : 0;  // one in five arrives up to 60 ms late
            wire.push_back({std::max(wire.empty() ? 0. : wire.back().first, t + 20 + late), m});
        }
        while (!wire.empty() && wire.front().first <= t) {
            check(world.sample(g, wire.front().second, 10.f, Id(t)) == SampleVerdict::accepted, "a steady walk's samples are accepted");
            wire.pop_front();
        }
        if (t >= nextTick) {
            world.step(Id(nextTick));
            nextTick += 50;
            const auto &e = world.markers.at(g.entity);
            const float s = float(t - 20 - 1000) / 1000;  // the truth one (constant) trip ago
            if (t > 2000 && t < 6900) worst = std::max(worst, double(std::hypot(e.pose.x - v.x * s, e.pose.y - v.y * s)));
            if (t > 7000 + 20 + 60 + 1000 * World::sampleReckonMaxS + 100) {
                const auto sent = world.velocityOf(e);
                check(sent.x == 0 && sent.y == 0 && e.speedMps == 0, "a sender that stopped sending stands");
                const float end = float(7000 - 1000) / 1000 + World::sampleReckonMaxS + .1f;
                check(std::hypot(e.pose.x, e.pose.y) <= 5.f * end, "carried on for a bounded time only");
            }
        }
    }
    std::printf("  constant 5 m/s, samples at any phase, 20%% late: worst distance from the line at a tick %.3f m\n", worst);
    check(worst < .05, "every tick's pose is on the player's line (was up to 0.4 m off at 5 m/s)");
    const auto far = synctime::projectSample(Pose{}, Velocity{10, 0, 0}, 5000000);
    check(std::abs(far.x - 1.f) < 1e-4f, "a stale reading is carried on 100 ms at most");
    check(synctime::believable({9, 0, -5}, true) && !synctime::believable({150, 0, 0}, true) && synctime::believable({0, 0, -60}, false),
          "a warp of a few metres is no speed to carry on by; a fall the game reports is");
}
/// The fixed chain against the 0.2.45 one, on the numbers the fixes are for. Loose bounds: they fail on a regression to
/// the old behaviour, not on a few percent.
void gate() {
    const auto run45 = steady(4.5f, 20000);
    for (const auto &k : reference) {
        const auto a = run(run45, 20000, configOf(k, Fixes::none())), b = run(run45, 20000, configOf(k, Fixes::all()));
        line(std::string("0.2.45 ") + k.name, a);
        line(std::string("fixed  ") + k.name, b);
        check(b.speedErrMean <= a.speedErrMean * .75 + .02, std::string(k.name) + ": a steady run is drawn at a steadier speed");
        check(b.errP95M <= a.errP95M + .02, std::string(k.name) + ": the drawn position is no further from the truth");
        check(b.heldPct <= a.heldPct + .5, std::string(k.name) + ": no more frozen passes");
        check(b.latencyMs <= a.latencyMs + 60, std::string(k.name) + ": at most 60 ms more latency");
    }
}
/// Powers (shared/power_state.hpp): a player who flies circles at 45 and 80 m/s, drawn by a viewer. The samples are the
/// ordinary ones; only the server's limit is higher. Control: with the limit of a walk the flight does not get through.
void flight() {
    const auto circle = [](float mps, float radius) {
        return makeTrack(16000, [=](double t) {
            const double a = t < .5 ? 0 : (t - .5) * mps / radius;
            return t < .5 ? Vec3f{} : Vec3f{mps * float(std::cos(a)), mps * float(std::sin(a)), 0};
        }, 120.f);
    };
    for (const float mps : {45.f, 80.f})
        for (const auto &k : reference) {
            if (k.distanceM > 50) continue;
            auto c = configOf(k, Fixes::all());
            c.limitMps = mps * 1.25f + 5;
            const auto r = run(circle(mps, mps * 1.2f), 16000, c);
            line(std::to_string(int(mps)) + " m/s " + k.name, r);
            const bool slow = std::min(k.sourceFps, k.viewerFps) < 20;
            check(r.errP95M <= mps * (slow ? .06f : .03f), std::string(k.name) + ": the flight is drawn on its path");
            check(r.latencyMs <= k.rttMs + 260, std::string(k.name) + ": and not later than a walk");
        }
    const auto refused = run(circle(45, 54), 16000, configOf(reference[0], Fixes::all()));
    check(refused.errP95M > 10, "without a power the server's limit holds");
}
}  // namespace

int main(int argc, char **argv) {
    const std::string suite = argc > 1 ? argv[1] : "gate";
    try {
        if (suite == "baseline") baseline();
        else if (suite == "fixed") fixed();
        else if (suite == "matrix") matrix();
        else if (suite == "phases") phases();
        else if (suite == "alone") alone();
        else if (suite == "ablate") ablate();
        else if (suite == "timing") timing();
        else if (suite == "together") together();
        else if (suite == "stalls") stalls();
        else if (suite == "gate") gate();
        else if (suite == "flight") flight();
        else throw std::runtime_error("unknown suite " + suite);
    } catch (const std::exception &e) {
        std::printf("%s\n", e.what());
        return 1;
    }
    std::printf("ok %s\n", suite.c_str());
    return 0;
}
