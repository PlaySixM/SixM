// Smooth sync (0.2.43, DESIGN-SMOOTH-SYNC steps 3 and 4): PedFollow (adapters/larp/ped_follow.hpp) against a simulated
// remote player, headless. The chain is modelled end to end: a source player moves; the server samples it at 20 Hz;
// the samples reach the viewer's client with latency, 30 ms of jitter and 5% loss; the client interpolates them with a
// render delay (dead reckoning up to 150 ms, then hold) and publishes pose + velocity + pose time every 4 ms; the game
// runs at 60, 45 or 144 fps (frame times jittered), leads the newest record to the frame's time and runs
// PedFollow::step; a simulated ped carries out its commands (travel with momentum and a gait speed that is NOT the one
// PedFollow assumes, stand, turn) and takes its placements.
// The simulated ped is a model: the real travel task, its gait speeds and how a placement interacts with it are the
// in-game checks (DESIGN-SMOOTH-SYNC section 4, steps 3-4).
#define _CRT_SECURE_NO_WARNINGS  // getenv (PED_FOLLOW_TRACE)
#include "adapters/larp/ped_follow.hpp"
#include "adapters/larp/world_walk.hpp"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <functional>
#include <sstream>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

using namespace sixm::larp;
namespace {
void check(bool ok, const std::string &what) {
    if (!ok) throw std::runtime_error("failed: " + what);
}
constexpr float pi = 3.14159265f;

/// The walk to a fixed point (world_walk.hpp): the bytes the game reads, the build check, when it is given up, and that
/// a viewer moving or turning no longer starts the walk again.
void worldWalk() {
    namespace w = world_walk;
    w::Cells c;
    check(w::pack(1.5f, -2.f, 3.f, 1.25f, c), "a walk is packed");
    const auto *b = reinterpret_cast<const unsigned char *>(c.at);
    const auto f = [&](int at) { float v; std::memcpy(&v, b + at, 4); return v; };
    const auto i = [&](int at) { std::int32_t v; std::memcpy(&v, b + at, 4); return v; };
    check(f(0) == 1.5f && f(4) == -2.f && f(8) == 3.f && f(0x10) == 1.25f, "position and speed");
    check(i(0x14) == w::timeoutMs && i(0x14) > 0 && b[0x18] == 1 && f(0x1C) == .5f && f(0x20) == 40000.f, "a time limit the game takes, no heading");
    for (int at = 0x24; at < 0x50; ++at) check(b[at] == 0, "nothing to look at");
    check(std::uint64_t(w::timeoutMs) * 1000 > PedFollow::worldRefreshUs + 500000, "renewed before it runs out");
    check(!w::pack(NAN, 0, 0, 1, c) && !w::pack(0, 0, 0, 0, c) && !w::pack(0, 0, 0, 3, c), "nothing else is sent");
    std::map<std::uint64_t, std::vector<unsigned char>> image;
    const auto put = [&](std::uint64_t at, auto v) { image[at].resize(sizeof v); std::memcpy(image[at].data(), &v, sizeof v); };
    const std::uint64_t base = 0x140000000;
    put(base + 0x3C, std::uint32_t(0x100)), put(base + 0x108, w::gameBuild), put(base + 0x100 + 0x50, w::imageSize);
    image[base + w::stubRva].assign(std::begin(w::stubHead), std::end(w::stubHead));
    struct Memory {
        const std::map<std::uint64_t, std::vector<unsigned char>> &at;
        bool read(std::uint64_t a, void *out, std::size_t n) const {
            const auto it = at.find(a);
            if (it == at.end() || it->second.size() < n) return false;
            std::memcpy(out, it->second.data(), n);
            return true;
        }
    } memory{image};
    check(w::known(memory, base) && !w::known(memory, 0), "the build it is from");
    image[base + w::stubRva][3] ^= 1;
    check(!w::known(memory, base), "not another one");
    w::Switch s;
    s.decide(true);
    for (unsigned n = 1; n < w::Switch::stillMost; ++n) check(!s.saw(false, 1000) && s.on(), "a few looks without a gait are no reason");
    check(s.saw(false, 1000) && !s.on(), "bodies that never walk under it: given up");
    s.wake(1000 + w::Switch::restMs - 1);
    check(!s.on() && s.checked(), "not tried again at once");
    s.wake(1000 + w::Switch::restMs);
    check(s.on() && !s.saw(false, 70000) && s.on(), "a swimmer was no proof: tried again after a minute");
    s = {}, s.decide(true), s.saw(true, 0);
    for (int n = 0; n < 100; ++n) check(!s.saw(false, 0) && s.on(), "it has worked: kept");
    s.refused();
    check(!s.on() && s.checked(), "refused: given up for good");
    unsigned sent[2]{};
    for (const bool world : {false, true}) {
        PedFollow follow;
        NativePose at{0, 0, 0, 0};
        for (std::uint64_t us = 1000000; us < 7000000; us += 33000) {
            at.y += 4.f * .033f;
            follow.worldGoal = world;
            const float turn = float(us) / 1e6f * 2.f;  // the viewer spins on the spot 20 m away
            const NativePose viewer{20, at.y, 0, std::remainder(turn, 2.f * pi)};
            const auto step = follow.step(at, at, {0, 4.f, 0}, us, &viewer);
            if (step.command) follow.accepted(step, us), ++sent[world];
        }
    }
    std::printf("viewer turning, 6 s of a run: %u starts relative to it, %u to a fixed point\n", sent[0], sent[1]);
    check(sent[1] * 2 <= sent[0], "a turning viewer does not start the walk again");
}

// ---- the source player ------------------------------------------------------------------------------------------
struct Truth {
    float x{}, y{}, z{}, heading{};
};
/// A source track sampled every millisecond from the velocity the player asks for (m/s) and a heading profile (radians).
/// The source's own ped reaches the asked velocity at most `accel` m/s^2 (a real ped, or car, has momentum).
struct Track {
    std::vector<Truth> at;  // index: ms
    Truth operator()(double ms) const {
        if (ms <= 0) return at.front();
        const auto i = std::size_t(ms);
        if (i + 1 >= at.size()) return at.back();
        const float f = float(ms - double(i));
        const auto &a = at[i], &b = at[i + 1];
        return {a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f, a.z + (b.z - a.z) * f, b.heading};
    }
};
Track makeTrack(unsigned ms, const std::function<Vec3f(double)> &velocity,
                const std::function<float(double, Vec3f)> &heading = nullptr, float accel = 8.f) {
    Track t;
    t.at.resize(ms + 1);
    Truth p{};
    Vec3f v{};
    for (unsigned i = 0; i <= ms; ++i) {
        const auto want = velocity(i / 1000.0);
        const float cx = want.x - v.x, cy = want.y - v.y, cz = want.z - v.z, c = std::hypot(cx, cy, cz), lim = accel / 1000.f;
        if (c > lim) v = {v.x + cx / c * lim, v.y + cy / c * lim, v.z + cz / c * lim};
        else v = want;
        p.heading = heading ? heading(i / 1000.0, v)
                            : (std::hypot(v.x, v.y) > .1f ? std::atan2(-v.x, v.y) : (i ? t.at[i - 1].heading : 0.f));
        t.at[i] = p;
        p.x += v.x / 1000.f;
        p.y += v.y / 1000.f;
        p.z += v.z / 1000.f;
    }
    return t;
}

// ---- the network and the viewer's client -------------------------------------------------------------------------
struct Published {
    NativePose pose{};
    Vec3f velocity{};
    std::uint64_t us{};
};
struct Network {
    struct Snap {
        double serverMs;
        Truth pose;
        double arrivalMs;
    };
    std::vector<Snap> snaps;
    Network(const Track &track, unsigned ms, std::uint64_t seed, double latencyMs = 60, double jitterMs = 30,
            double loss = .05) {
        double lastArrival = 0;
        for (double s = 0; s <= ms; s += 50) {  // 20 Hz server
            seed = seed * 6364136223846793005ull + 1442695040888963407ull;
            const double r1 = double(seed >> 11) / double(1ull << 53);
            seed = seed * 6364136223846793005ull + 1442695040888963407ull;
            const double r2 = double(seed >> 11) / double(1ull << 53);
            if (s > 0 && r1 < loss) continue;
            lastArrival = std::max(lastArrival, s + latencyMs + r2 * jitterMs);  // in order (TCP)
            snaps.push_back({s, track(s), lastArrival});
        }
    }
};
/// The client's presentation (client/replicas.cpp): linear between the bracketing snapshots, the segment's slope as the
/// velocity; past the newest, carried on at the last slope for up to 150 ms, then held (velocity 0).
struct Client {
    const Network &net;
    double delayMs;
    Client(const Network &n, double delay) : net(n), delayMs(delay) {}
    Published present(double nowMs) const {
        const double t = nowMs - delayMs;
        std::size_t newest = 0;
        while (newest + 1 < net.snaps.size() && net.snaps[newest + 1].arrivalMs <= nowMs) ++newest;
        if (net.snaps.empty() || net.snaps[0].arrivalMs > nowMs) return {};
        std::size_t i = 0;
        while (i + 1 <= newest && net.snaps[i + 1].serverMs <= t) ++i;
        const auto &a = net.snaps[i];
        Published out;
        out.us = std::uint64_t(nowMs * 1000);
        auto pose = [](const Truth &p) { return NativePose{p.x, p.y, p.z, p.heading}; };
        if (i < newest && t >= a.serverMs) {
            const auto &b = net.snaps[i + 1];
            const float span = float(b.serverMs - a.serverMs) / 1000.f, f = float((t - a.serverMs) / (b.serverMs - a.serverMs));
            out.velocity = {(b.pose.x - a.pose.x) / span, (b.pose.y - a.pose.y) / span, (b.pose.z - a.pose.z) / span};
            out.pose = {a.pose.x + (b.pose.x - a.pose.x) * f, a.pose.y + (b.pose.y - a.pose.y) * f,
                        a.pose.z + (b.pose.z - a.pose.z) * f, b.pose.heading};
        } else if (i == newest && i > 0 && t > a.serverMs && a.serverMs - net.snaps[i - 1].serverMs <= 200) {
            const auto &b = net.snaps[i - 1];
            const float span = float(a.serverMs - b.serverMs) / 1000.f;
            const float ahead = float(std::min(t - a.serverMs, 150.0)) / 1000.f;
            const Vec3f v{(a.pose.x - b.pose.x) / span, (a.pose.y - b.pose.y) / span, (a.pose.z - b.pose.z) / span};
            if (t - a.serverMs < 150) out.velocity = v;
            out.pose = {a.pose.x + v.x * ahead, a.pose.y + v.y * ahead, a.pose.z + v.z * ahead, a.pose.heading};
        } else {
            out.pose = pose(a.pose);
        }
        return out;
    }
};

// ---- the remote ped in the viewer's game --------------------------------------------------------------------------
/// A stand-in for the title's ped under ViceHook's commands: a travel task moves it toward its goal with momentum
/// (accel/decel 8 m/s^2, slowing to arrive), at a gait speed per move blend that differs from PedFollow's reference
/// speeds (the real ones are unknown); stand brakes; turn rotates in place. Placements land at once.
struct SimPed {
    NativePose pose{};
    float vx{}, vy{};
    int task{1};
    NativePose goal{};
    float blend{1};
    float lastStepM{};
    unsigned refused{}, restarts{};  ///< placements ViceHook refuses (|heading| > 3.142), travel tasks issued while travelling
    /// The heading as the game reads it (GET_ENTITY_HEADING through ViceHook: 0..2 pi), what PedFollow is handed.
    NativePose read() const {
        NativePose p = pose;
        p.radians = std::fmod(p.radians + 2.f * pi, 2.f * pi);
        return p;
    }
    static float gaitSpeed(float b) {  // deliberately not PedFollow::gaitBlend's inverse
        if (b <= 1.f) return 1.3f;
        if (b <= 1.5f) return 1.3f + (b - 1.f) * 2.f * (5.f - 1.3f);
        return 5.f + (b - 1.5f) * 2.f * (6.6f - 5.f);
    }
    void command(const PedStep &s) {
        if (s.command == 3 && task == 3) ++restarts;
        task = s.command;
        goal = s.goal;
        blend = s.blend;
    }
    void place(const PedStep &s) {
        if (s.place == PedStep::Place::none) return;
        if (!(std::abs(s.at.radians) <= 3.142f)) {  // remotePose (ViceHook core.cpp) refuses it: nothing moves
            ++refused;
            return;
        }
        pose.x = s.at.x;
        pose.y = s.at.y;
        pose.z = s.at.z;
        if (s.place == PedStep::Place::snap) pose.radians = s.at.radians;
    }
    void turnToward(float heading, float rate, float dt) {
        const float d = wrapPedRadians(heading - pose.radians);
        pose.radians = wrapPedRadians(pose.radians + std::clamp(d, -rate * dt, rate * dt));
    }
    void advance(float dt) {
        constexpr float accel = 8.f;
        float wantX = 0, wantY = 0;
        if (task == 3) {
            const float dx = goal.x - pose.x, dy = goal.y - pose.y, d = std::hypot(dx, dy);
            if (d < .08f) task = 1;  // arrived: the task ends, the ped stands
            else {
                const float speed = std::min(gaitSpeed(blend), std::sqrt(2.f * accel * std::max(d - .05f, 0.f)));
                wantX = dx / d * speed;
                wantY = dy / d * speed;
                turnToward(std::atan2(-dx, dy), 10.f, dt);
            }
        } else if (task == 2) {
            turnToward(goal.radians, 3.f, dt);  // TASK_ACHIEVE_HEADING: the ped stops walking and turns on the spot
        }
        const float cx = wantX - vx, cy = wantY - vy, c = std::hypot(cx, cy), lim = accel * dt;
        if (c > lim) { vx += cx / c * lim; vy += cy / c * lim; }
        else { vx = wantX; vy = wantY; }
        pose.x += vx * dt;
        pose.y += vy * dt;
        lastStepM = std::hypot(vx, vy) * dt;
    }
};

struct Result {
    double meanM{}, p95M{}, maxM{};
    float maxFrameStepM{};          ///< the body's largest move in one frame (task motion + nudge), snaps excluded
    unsigned snaps{}, placed{}, dispatches{}, frames{};
    unsigned refused{}, restarts{};
    unsigned flips{};      ///< travel -> turn-in-place while the player moves (the replica stops to turn round)
    unsigned reversals{};  ///< the body's turn changing side after swinging more than 15 degrees (left, right, left)
    unsigned truthReversals{};  ///< the same for the player's own direction of travel (at 20 Hz, moving over 0.5 m/s)
    double seconds{};
    std::vector<std::pair<double, NativePose>> body;  ///< (ms, pose) every frame
};
/// Runs the chain for `ms` at `fps`; errors are counted from `settleMs` on (the ped first has to get there).
Result run(const Track &track, unsigned ms, double fps, std::uint64_t seed, double settleMs = 1500,
           NativePose start = {}, double delayMs = 160) {
    Network net(track, ms, seed);
    Client client(net, delayMs);
    PedFollow follow;
    SimPed ped;
    ped.pose = start;
    Result r;
    std::vector<double> errors;
    std::deque<Published> records;  // written every 4 ms
    double nextPublish = 0, now = 200;
    Published newest{};
    const NativePose viewer{0, 0, 0, 0};
    const bool trace = std::getenv("PED_FOLLOW_TRACE") != nullptr;
    std::uint64_t jitter = seed ^ 0x9E3779B97F4A7C15ull;
    float swing = 0;
    while (now < ms) {
        while (nextPublish <= now) {
            const auto p = client.present(nextPublish);
            if (p.us) newest = p;
            nextPublish += 4;
        }
        if (newest.us) {
            const auto nowUs = std::uint64_t(now * 1000);
            const NativePose target = leadPed(newest.pose, newest.velocity, newest.us, nowUs);
            const float error = std::hypot(target.x - ped.pose.x, target.y - ped.pose.y);
            if (now >= settleMs) errors.push_back(error);
            const NativePose before = ped.pose;
            static const bool world = std::getenv("PED_FOLLOW_WORLD") != nullptr;  // the walk to a fixed point (world_walk.hpp)
            follow.worldGoal = world;
            const auto s = follow.step(ped.read(), target, newest.velocity, nowUs, &viewer);
            ped.place(s);
            if (s.command) {
                const bool moving = std::hypot(newest.velocity.x, newest.velocity.y) > .5f;
                if (moving && now >= settleMs && s.command == 2 && ped.task == 3) ++r.flips;
                ped.command(s);
                follow.accepted(s, nowUs);
            }
            jitter = jitter * 6364136223846793005ull + 1442695040888963407ull;
            const double frameMs = 1000.0 / fps * (0.9 + 0.2 * double(jitter >> 11) / double(1ull << 53));
            ped.advance(float(frameMs / 1000));
            if (s.place != PedStep::Place::snap) {
                const float step = std::hypot(ped.pose.x - before.x, ped.pose.y - before.y);
                if (now >= settleMs) r.maxFrameStepM = std::max(r.maxFrameStepM, step);
            }
            r.body.push_back({now, ped.pose});
            {  // left-right-left: the body's turn changes side after a swing of more than 15 degrees
                const float turn = wrapPedRadians(ped.pose.radians - before.radians);
                if (std::abs(turn) > 1e-4f) {
                    if ((turn > 0) == (swing > 0)) swing += turn;
                    else {
                        if (std::abs(swing) > 15.f * pi / 180 && now >= settleMs) ++r.reversals;
                        swing = turn;
                    }
                }
            }
            if (trace && (std::fmod(now, 50.0) < frameMs || s.command))
                std::printf("%7.0f ms target %7.2f %7.2f v %5.2f %5.2f body %7.2f %7.2f err %.2f cmd %d blend %.2f place %d\n", now,
                            target.x, target.y, newest.velocity.x, newest.velocity.y, ped.pose.x, ped.pose.y, error,
                            s.command, s.blend, int(s.place));
            ++r.frames;
            now += frameMs;
        } else {
            now += 1000.0 / fps;
        }
    }
    {  // the player's own left-right: its direction of travel every 50 ms
        float last = 0, sw = 0;
        bool have = false;
        for (double t = settleMs; t + 50 <= ms; t += 50) {
            const auto a = track(t), b = track(t + 50);
            const float vx = (b.x - a.x) * 20, vy = (b.y - a.y) * 20;
            if (std::hypot(vx, vy) < .5f) { have = false; continue; }
            const float dir = std::atan2(-vx, vy);
            if (have) {
                const float turn = wrapPedRadians(dir - last);
                if ((turn > 0) == (sw > 0)) sw += turn;
                else {
                    if (std::abs(sw) > 15.f * pi / 180) ++r.truthReversals;
                    sw = turn;
                }
            }
            last = dir;
            have = true;
        }
    }
    std::sort(errors.begin(), errors.end());
    double sum = 0;
    for (double e : errors) sum += e;
    r.meanM = errors.empty() ? 0 : sum / double(errors.size());
    r.p95M = errors.empty() ? 0 : errors[std::size_t(double(errors.size() - 1) * .95)];
    r.maxM = errors.empty() ? 0 : errors.back();
    r.snaps = follow.stats.snaps;
    r.placed = follow.stats.placed;
    r.dispatches = follow.stats.dispatches;
    r.refused = ped.refused;
    r.restarts = ped.restarts;
    r.seconds = (ms - 200) / 1000.0;
    return r;
}
void report(const char *name, double fps, const Result &r) {
    std::printf("  %-22s %5.0f fps: mean %.3f m  p95 %.3f m  max %.3f m  frame step max %.3f m  snaps %u  placed %u  "
                "tasks %.1f/s  flips %u  reversals %u (player %u)  refused %u\n",
                name, fps, r.meanM, r.p95M, r.maxM, r.maxFrameStepM, r.snaps, r.placed, r.dispatches / r.seconds, r.flips,
                r.reversals, r.truthReversals, r.refused);
}

// ---- the suites -----------------------------------------------------------------------------------------------------
constexpr double rates[] = {60, 45, 144};

/// Steady motion at a walk, a run and a sprint: within 0.3 m (p95), no snap, no task storm, smooth frames.
void steady() {
    const struct { const char *name; float speed; } gaits[] = {{"walk 1.4 m/s", 1.4f}, {"jog 3 m/s", 3.f},
                                                               {"run 4.5 m/s", 4.5f}, {"sprint 7 m/s", 7.f}};
    for (const auto &g : gaits) {
        const auto track = makeTrack(9000, [&](double t) { return t < .3 ? Vec3f{} : Vec3f{g.speed * .6f, g.speed * .8f, 0}; });
        for (double fps : rates) {
            const auto r = run(track, 9000, fps, 11 + unsigned(fps));
            report(g.name, fps, r);
            if (std::getenv("PED_FOLLOW_REPORT_ONLY")) continue;
            // 0.2.43 walk fix: the legs (gait blend) take out the along-track error, no longer per-frame corrections, so
            // a sprint the simulated legs cannot match (6.6 m/s for 7) trails by up to the travel nudge's dead band.
            const double within = g.speed >= 7.f ? .65 : .35;
            check(r.p95M < within, std::string(g.name) + ": converges within " + std::to_string(within) + " m");
            check(r.reversals <= 1 && r.flips == 0 && r.refused == 0, std::string(g.name) + ": no swinging, no stop-to-turn, nothing refused");
            check(r.snaps == 0 && r.placed == 0, std::string(g.name) + ": no snap in steady motion");
            check(r.dispatches / r.seconds <= 1e6 / PedFollow::retargetUs + 1, std::string(g.name) + ": at most ~10 tasks a second");
            // A frame's move is the body's own motion plus at most the nudge's: never a visible jump.
            const float stepLimit = (1.5f * g.speed + 1.5f) / float(fps) * 1.1f;
            check(r.maxFrameStepM <= stepLimit, std::string(g.name) + ": max frame step " + std::to_string(r.maxFrameStepM) +
                                                " m within " + std::to_string(stepLimit));
        }
    }
}
/// Running, then a stop: the body does not run past where the player stopped, and settles on it.
void stops() {
    const Vec3f pace{0, 4.5f, 0};
    const auto track = makeTrack(7000, [&](double t) { return t > .3 && t < 3.3 ? pace : Vec3f{}; });
    const float stopY = track(4000).y;
    for (double fps : rates) {
        const auto r = run(track, 7000, fps, 23 + unsigned(fps));
        report("run then stop", fps, r);
        float furthest = -1e9f;
        for (const auto &[ms, p] : r.body) furthest = std::max(furthest, p.y);
        // A body ahead by a few tenths when the player stops runs on by its own momentum (the simulated legs brake at
        // 8 m/s^2: 1.3 m from 4.5 m/s); the goal shrinks to the stop point as the player eases off.
        // The simulated legs at the blend asked for run a little faster than the player (an along-track lead of ~0.3 m
        // the gait feedback leaves), and stop in 0.8 m from 3.5 m/s; a body that ran past the stop stops there (no
        // turning round to walk back) and the corrections take it back.
        check(furthest - stopY < 1.f, "overshoot past the stop under 1 m (" + std::to_string(furthest - stopY) + " m)");
        const auto &last = r.body.back().second;
        check(std::hypot(last.x, last.y - stopY) < .15f, "settled on the stop");
        check(r.snaps == 0, "no snap at a stop");
    }
}
/// Standing still and turning round: a turn in place, the body stays where it is.
void turnInPlace() {
    const auto track = makeTrack(5000, [](double) { return Vec3f{}; },
                                 [](double t, Vec3f) { return t < 1.5 ? 0.f : t < 2.0 ? float((t - 1.5) / .5) * pi / 2 : pi / 2; });
    for (double fps : rates) {
        const auto r = run(track, 5000, fps, 31 + unsigned(fps), 0);
        float drift = 0;
        for (const auto &[ms, p] : r.body) drift = std::max(drift, std::hypot(p.x, p.y));
        check(drift < .05f, "turning in place does not move the body");
        check(std::abs(wrapPedRadians(r.body.back().second.radians - pi / 2)) < .1f, "faces the new heading");
        check(r.snaps == 0 && r.placed == 0, "no placement for a turn");
    }
    // The rule itself: a standing target turned past turnRad is a turn command with the target heading; within
    // turnKeepRad it stands.
    PedFollow f;
    auto s = f.step({0, 0, 0, 0}, {0, 0, 0, .5f}, {}, 1000000);
    check(s.command == 2 && s.goal.radians == .5f && s.place == PedStep::Place::none, "turn in place, no nudge");
    f.accepted(s, 1000000);
    s = f.step({0, 0, 0, .48f}, {0, 0, 0, .5f}, {}, 1016000);
    check(s.command == 1, "within turnKeepRad: stand");
    f.accepted(s, 1016000);
    s = f.step({0, 0, 0, .48f}, {0, 0, 0, .5f}, {}, 1032000);
    check(s.command == 0, "standing on target: nothing to do");
    PedFollow reversal;
    s = reversal.step({}, {0,0,0,.9f}, {}, 1000000);
    reversal.accepted(s,1000000);
    s = reversal.step({0,0,0,.2f}, {0,0,0,-.9f}, {}, 1030000);
    check(!s.command, "a turn is not restarted each frame");
    s = reversal.step({0,0,0,.25f}, {0,0,0,-.9f}, {}, 1150000);
    check(s.command == 2 && s.goal.radians == -.9f, "a changed turn updates before the old one times out");
    reversal.accepted(s,1150000);
    s = reversal.step({0,0,0,.02f}, {0,0,0,-.93f}, {}, 1350000);
    check(!s.command, "minor heading noise leaves the new turn alone");
    PedFollow stop;
    s = stop.step({}, {}, {0,1.4f,0}, 1000000);
    stop.accepted(s,1000000);
    s = stop.step({0,.36f,0,0}, {0,.3f,0,0}, {}, 1200000);
    check(!s.command, "one quiet sample leaves the short walk running");
    s = stop.step({0,.46f,0,0}, {0,.3f,0,0}, {}, 1300000);
    check(s.command == 1, "zero velocity after a step should stop, not walk backward");
    PedFollow shortWalk;
    s = shortWalk.step({}, {}, {}, 1000000);
    shortWalk.accepted(s,1000000);
    s = shortWalk.step({}, {0,.32f,0,0}, {}, 1050000);
    check(s.command == 3 && s.place == PedStep::Place::none, "single step between samples starts a walk without sliding");
    shortWalk.accepted(s,1050000);
    s = shortWalk.step({0,.14f,0,0}, {0,.32f,0,0}, {}, 1170000);
    check(!s.command && s.place == PedStep::Place::none, "short walk is not repeatedly interrupted");
    s = shortWalk.step({0,.31f,0,0}, {0,.32f,0,0}, {}, 1260000);
    check(s.command == 1 && s.place == PedStep::Place::none, "short walk settles");
    PedFollow small;
    s = small.step({}, {}, {}, 1000000);
    small.accepted(s,1000000);
    s = small.step({}, {.18f,0,0,0}, {1.2f,0,0}, 1150000);
    check(!s.command && s.place == PedStep::Place::none, "pending sideways adjustment does not drag the feet");
    s = small.step({}, {.18f,0,0,0}, {}, 1200000);
    check(s.place == PedStep::Place::none, "one quiet frame does not slide the avatar");
    s = small.step({}, {.18f,0,0,0}, {}, 1300000);
    check(s.command == 3 && s.place == PedStep::Place::none && s.goal.x == .18f, "a short sideways adjustment gets a finite native step");
}
/// Running round a circle of 6 m at 4 m/s: the direction keeps turning, the body keeps up.
void circle() {
    const float radius = 6, speed = 4, w = speed / radius;
    const auto track = makeTrack(9000, [&](double t) {
        const float a = float(t) * w;
        return Vec3f{-std::sin(a) * speed, std::cos(a) * speed, 0};
    });
    for (double fps : rates) {
        const auto r = run(track, 9000, fps, 41 + unsigned(fps));
        report("circle r=6 m 4 m/s", fps, r);
        check(r.p95M < .55, "circle: within 0.55 m (the goal on the player's arc)");
        check(r.snaps == 0 && r.reversals <= 1, "circle: no snap, no zig-zag");
    }
}
/// A walk / sprint / stop / walk-back sequence with the zig-zags of a real player.
void mixed() {
    const auto track = makeTrack(12000, [](double t) {
        if (t < .5) return Vec3f{};
        if (t < 3) return Vec3f{1.4f, 0, 0};
        if (t < 6) return Vec3f{0, 6.5f, 0};
        if (t < 7) return Vec3f{3.f, 3.f, 0};
        if (t < 8) return Vec3f{};
        return Vec3f{-1.4f, 0, 0};
    });
    for (double fps : rates) {
        const auto r = run(track, 12000, fps, 53 + unsigned(fps));
        report("walk/sprint/stop/back", fps, r);
        check(r.p95M < .9, "mixed: within 0.9 m (p95, sprint starts and turns included)");
        check(r.snaps == 0 && r.flips == 0, "mixed: no snap, no stop-to-turn");
    }
}
/// First sight far off (a respawn, a teleport): one snap, then followed.
void snaps() {
    const auto track = makeTrack(4000, [](double) { return Vec3f{}; });
    const auto r = run(track, 4000, 60, 61, 500, {20, 0, 0, 0});
    check(r.snaps == 1 && r.meanM < .05, "a body far from its player is placed there once");
    PedFollow f;
    check(f.step({0, 0, 0, 0}, {0, 2.9f, 0, 0}, {}, 1000000).place != PedStep::Place::snap, "2.9 m off a still player: walk and nudge");
    check(f.step({0, 0, 0, 0}, {0, 3.1f, 0, 0}, {}, 1016000).place == PedStep::Place::snap, "3.1 m off a still player: snap");
    check(f.step({0, 0, 0, 0}, {0, 4.5f, 0, 0}, {0, 5, 0}, 1032000).place != PedStep::Place::snap,
          "4.5 m behind a player at 5 m/s: within 3 m + 0.35 s x speed");
    check(f.step({0, 0, 0, 0}, {0, 0, 3.5f, 0}, {}, 1048000).place == PedStep::Place::snap, "3.5 m below: snap");
    // The nudge: bounded per frame, only beyond the dead band, the body's own heading kept.
    PedFollow g;
    PedFollow late;
    late.step({}, {}, {0,5,0}, 1000000);
    const auto stride = late.step({}, {0,6,0,0}, {0,5,0}, 1090000);
    check(stride.place != PedStep::Place::snap &&
          (stride.place != PedStep::Place::nudge || stride.at.y <= .301f), "late run keeps a bounded step");
    check(late.step({}, {0,5,0,0}, {}, 1200000).place != PedStep::Place::snap, "stop packet does not teleport the runner");
    check(late.step({}, {0,20,0,0}, {}, 1250000).place == PedStep::Place::snap, "true relocation still takes effect");
    g.step({0, 0, 0, 1}, {0, 0, 0, 1}, {}, 1000000);
    auto s = g.step({0, 0, 0, 1}, {0, .1f, 0, 1}, {}, 1016000);
    check(s.place == PedStep::Place::none, "0.1 m off: inside the dead band");
    s = g.step({0, 0, 0, 1}, {0, 1.f, 0, .2f}, {}, 1032000);
    check(s.place == PedStep::Place::nudge && std::abs(s.at.y - PedFollow::nudgeBase * .016f) < 1e-4f && s.at.radians == 1,
          "1 m off a still player: nudged 0.5 m/s x 16 ms, heading kept");
    check(s.command == 3 && s.blend == PedFollow::walkBlend, "and walked back to");
}
/// Step 4: faster than any gait (a street car, a long fall) the body is placed every frame. It takes fastEnterUs over
/// fastAbove on the ground to enter (a sprint, a sprint downhill, a noisy sample never do) and fastHoldUs under
/// fastBelow to leave; beyond farM of the viewer it is placed as well, until under farLeaveM.
void fast() {
    check(playerFrameVelocity({2,0,0},1000000,1149999).x==2 &&
          playerFrameVelocity({2,0,0},1000000,1150000).x==0 &&
          leadPed({}, {2,0,0}, 1000000, 1400000).x==.3f, "a held pose stops travel at its lead cap");
    check(!playerFrameVelocity({2,0,0},0,1150000).x, "an undated target has no gait");
    check(!ReplicaJump::cancelled(2,5.f) && ReplicaJump::cancelled(0,1.f) &&
          ReplicaJump::cancelled(2,20.f), "withdrawn or relocated jump cannot hold the replica in place");
    ReplicaJump jump;
    check(jump.holds(0, true, false, false), "allow a confirmed jump request to take off");
    check(jump.holds(100, true, true, true), "native takeoff");
    check(jump.holds(600, true, false, true), "do not start a walk during descent");
    check(jump.holds(650, true, false, false) && jump.holds(700, true, false, true), "one false ground read is not a landing");
    check(jump.holds(800, true, false, false) && !jump.holds(900, true, false, false), "steady landing releases native movement");
    check(!ReplicaJump{}.holds(450, true, false, false) && !ReplicaJump{}.holds(1500, true, true, true) &&
          !ReplicaJump{}.holds(50, false, true, true), "failed or stale jump observations cannot freeze a replica");
    PedFollow f;
    const NativePose viewer{0, 0, 0, 0};
    std::uint64_t t = 1000000;
    auto at = [&](float speed, float vz = 0.f) { return f.step({0, 0, 0, 0}, {0, 1, 0, 0}, {0, speed, vz}, t += 16000, &viewer); };
    auto s = at(9.9f);
    check(s.place != PedStep::Place::snap && s.command == 3, "9.9 m/s: a sprint task");
    f.accepted(s, t);
    s = at(7.f, -9.f);
    check(s.place != PedStep::Place::snap, "a sprint downhill (7 m/s, 9 m/s down): still a task (ground speed)");
    s = at(12.f);
    check(s.place != PedStep::Place::snap, "one noisy sample over 10 m/s: still a task");
    s = at(7.f);
    for (int i = 0; i < 10; ++i) s = at(12.f);
    check(s.place != PedStep::Place::snap, "144 ms over 10 m/s: still a task");
    s = at(12.f);
    check(s.place == PedStep::Place::snap && s.at.y == 1 && s.command == 1, "160 ms over 10 m/s: placed, and the task stopped");
    f.accepted(s, t);
    s = at(9.f);
    check(s.place == PedStep::Place::snap && s.command == 0, "9 m/s after: still placed (hysteresis)");
    s = at(7.f);
    check(s.place == PedStep::Place::snap, "under 8.5 m/s: still placed until fastHoldUs");
    for (int i = 0; i < 12; ++i) s = at(7.f);
    check(s.place == PedStep::Place::snap, "192 ms under 8.5 m/s: placed");
    s = at(7.f);
    check(s.place != PedStep::Place::snap && s.command == 3, "208 ms under 8.5 m/s: back to a sprint task");
    f.accepted(s, t);
    s = at(7.f);
    check(s.place != PedStep::Place::snap, "7 m/s from below: a task (no flapping)");
    s = at(0.f, -20.f);
    check(s.place == PedStep::Place::snap, "a long fall (20 m/s down): placed at once");
    check(!s.command, "a long fall must not replace skydiving with stand");
    check(!f.probeTravel(t + 200000), "gait assistance cannot fight a fall");
    s = at(3.f);
    check(s.command == 3 && s.place != PedStep::Place::snap, "a running landing resumes travel without 200 ms of sliding");
    PedFollow g;
    auto farAt = [&](float y) { return g.step({0, y, 0, 0}, {0, y, 0, 0}, {0, 1, 0}, t += 16000, &viewer).place; };
    check(farAt(245) != PedStep::Place::snap, "245 m from the viewer: a task");
    check(farAt(251) == PedStep::Place::snap, "beyond 250 m of the viewer (travel refused at 256 m): placed every frame");
    check(farAt(245) == PedStep::Place::snap, "back at 245 m: still placed (10 m band)");
    check(farAt(239) != PedStep::Place::snap, "under 240 m: a task again");
    // A street car drive-by end to end: 20 m/s past the viewer; the body is on the target every frame, then a stop.
    const auto track = makeTrack(8000, [](double s) { return s > .3 && s < 4 ? Vec3f{20, 0, 0} : Vec3f{}; }, nullptr, 10.f);
    const auto r = run(track, 8000, 60, 71);
    report("car 20 m/s then stop", 60, r);
    check(r.placed > 150, "the drive-by is placed frame by frame");
    check(r.body.back().second.x > track(7000).x - .2f && r.body.back().second.x < track(7000).x + .2f, "and stops where the car stopped");
}
// Stress a body whose stride needs a few uninterrupted frames after a position write.
// This models one possible native failure mode, not a measurement of animation startup.
void interruptedWalk(PedFollow::Locomotion mode) {
    for (const unsigned fps : {15u, 30u, 60u, 144u}) {
        SimPed ped;
        PedFollow tracker;
        std::uint64_t resume = 0;
        unsigned walking = 0, writes = 0, snaps = 0;
        for (unsigned frame = 0; frame < fps * 10; ++frame) {
            const auto now = 1000000ull + 1000000ull * frame / fps;
            if (now >= resume) ped.advance(1.f / fps);
            if (frame >= fps * 2 && ped.vy > .5f) ++walking;
            const NativePose target{0, 1.65f + 1.4f * frame / fps, 0, 0};
            auto move = tracker.step(ped.read(), target, {0, 1.4f, 0}, now, nullptr, mode);
            if (move.place != PedStep::Place::none) {
                ped.place(move);
                ped.vy = 0;
                resume = now + 125000;
                ++writes;
                if (move.place == PedStep::Place::snap) ++snaps;
            }
            if (move.command) { ped.command(move); tracker.accepted(move, now); }
        }
        std::cout << "interrupted walk fps=" << fps << " walking=" << walking << "/" << fps*8
                  << " placements=" << writes << " snaps=" << snaps << '\n';
        check(walking >= fps * 7 && snaps == 0 && writes <= 12, "a late pedestrian gets back into stride without repeated warps");
    }
}

/// The rules for re-aiming the travel task and the per-frame work cap.
void retarget() {
    {
        PedFollow f;
        f.halted = true;
        f.moving = true;
        f.lastCommand = 1;
        f.step({0, .4f, 0, 0}, {}, {}, 800000);
        auto settling = f.step({0, .4f, 0, 0}, {}, {}, 850000);
        check(settling.place == PedStep::Place::nudge && settling.at.y < .4f && !settling.command,
              "settle an accepted stop while the velocity filter is still holding");
        f.reset();
        f.halted = true;
        const NativePose over{0, .56f, 0, 1};
        auto turn = f.step(over, {}, {}, 1000000);
        check(turn.command == 2, "a slight overshoot allows facing the owner without walking back");
        f.accepted(turn, 1000000);
        auto stand = f.step({0, .52f, 0, 0}, {}, {}, 1050000);
        check(stand.command == 1, "the heading change completes without a recovery walk");
        f.accepted(stand, 1050000);
        check(f.step({0, .48f, 0, 0}, {}, {}, 1100000).command != 3, "crossing the threshold does not restart travel");
        check(f.step({0, .48f, 0, 0}, {0, .55f, 0, 0}, {0, 1.f, 0}, 1150000).command == 3,
              "the next stride releases the overshoot hold");
        f.reset();
        f.halted = true;
        check(f.step({}, {0, 1, 0, 0}, {}, 1200000).command == 3, "a larger displacement recovers immediately");
    }
    {
        PedFollow gait;
        auto start = gait.step({}, {}, {0, 7.f, 0}, 1000000);
        gait.accepted(start,1000000);
        check(gait.assistGait(7,1,0,0) && gait.assistGait(7,0,0,0), "a custom model walking or stalled under a sprint needs its requested blend");
        check(!gait.assistGait(7,0,0,1) && !gait.assistGait(7,0,1,0), "running normally needs no override");
        check(!gait.assistGait(1.5f,1,0,0) && !gait.assistGait(0,0,0,0) && !gait.assistGait(7,-1,0,0),
              "a walking target, stop or unknown native read cannot trigger run assistance");
        gait.observeGait(1150000, 7, .4f, 0, 0, 0);
        check(!gait.forceRetarget, "a single idle read is allowed during travel");
        gait.observeGait(1400000, 7, .5f, -1, 0, 0);
        gait.observeGait(1650000, 7, .6f, 0, 0, 0);
        check(!gait.forceRetarget, "unknown animation breaks consecutive evidence");
        gait.observeGait(1900000, 7, .7f, 0, 0, 0);
        check(gait.forceRetarget, "a missing animation despite travel re-arms the walk");
        auto restart = gait.step({}, {0,.7f,0,0}, {0,7,0}, 1910000);
        check(restart.command == 3, "the next frame dispatches travel");
        gait.accepted(restart,1910000);
        gait.observeGait(2150000, 7, .7f, 0, 0, 0);
        gait.observeGait(2400000, 7, .7f, 0, 0, 0);
        check(!gait.forceRetarget && gait.stats.gaitRetries == 1, "an animation cannot be restarted repeatedly");
        gait.reset();
        check(!gait.assistGait(7,1,0,0), "new model or lease inherits no gait correction");
    }
    interruptedWalk(PedFollow::Locomotion::walkingNpc);
    interruptedWalk(PedFollow::Locomotion::player);
    {
        PedFollow replica;
        auto first = replica.step({}, {0, 1, 0, 0}, {0, 1.4f, 0}, 1000000);
        replica.accepted(first, 1000000);
        auto early = replica.step({}, {0, 1.1f, 0, 0}, {0, 1.4f, 0}, 1050000);
        check(!early.command && early.place == PedStep::Place::none, "allow walking to start when behind");
        const auto blocked = replica.step({.1f, 0, 0, 0}, {0, 1.9f, 0, 0}, {0, 1.4f, 0}, 1650000);
        check(replica.keepTravel(blocked), "sideways motion cannot defer a stuck walker's nudge forever");
        check(replica.stalledSinceUs != 0, "a stalled walker retains its deadline");
        replica.reset();
        check(!replica.stalledSinceUs, "clear the old body's stall clock on replacement");
    }
    {
        PedFollow replica;
        const auto first = replica.step({}, {0, 1, 0, 0}, {0, 1.4f, 0}, 1000000);
        replica.accepted(first, 1000000);
        const auto correction = replica.step({}, {1.1f, 1.1f, 0, 0}, {0, 1.4f, 0}, 1050000);
        check(!correction.command && replica.keepTravel(correction), "a lateral nudge keeps the active travel task");
        check(!replica.probeTravel(1050000) && replica.probeTravel(1250000) && !replica.probeTravel(1300000),
              "sample the gait after startup and bound polling");
        const auto warp = replica.step({}, {0, 20, 0, 0}, {0, 1.4f, 0}, 1350000);
        check(!replica.keepTravel(warp), "a snap still uses full placement");
        replica.reset();
        check(!replica.keepTravel(correction) && !replica.probeTravel(1600000), "no stale travel across leases");
    }
    PedFollow f;
    std::uint64_t t = 1000000;
    auto s = f.step({0, 0, 0, 0}, {0, 0, 0, 0}, {0, 4, 0}, t);
    check(s.command == 3 && std::abs(s.goal.y - 4 * PedFollow::lookS) < 1e-4f, "a moving target: travel along its line, lookS ahead");
    check(std::abs(s.blend - PedFollow::gaitBlend(4)) < 1e-4f && PedFollow::gaitBlend(1) == 1 && PedFollow::gaitBlend(9) == 2,
          "the blend follows the speed (walk 1 .. sprint 2)");
    f.accepted(s, t);
    s = f.step({0, .06f, 0, 0}, {0, .066f, 0, 0}, {0, 4, 0}, t += 16000);
    check(s.command == 0, "within retargetUs: no new task");
    s = f.step({0, .3f, 0, 0}, {0, .35f, 0, 0}, {0, 4, 0}, t += 300000);
    check(s.command == 0, "on the line, the goal still ahead: the task is kept (no restart)");
    s = f.step({0, .4f, 0, 0}, {0, .45f, 0, 0}, {2.4f, 3.2f, 0}, t += 16000);
    check(s.command == 3, "a turn of more than 30 degrees: re-aimed at once");
    f.accepted(s, t);
    s = f.step({0, .4f, 0, 0}, {0, .45f, 0, 0}, {2.4f, 3.f, 0}, t += 16000);
    check(s.command == 0, "a turn inside retargetMinUs: not re-aimed yet");
    s = f.step({0, .5f, 0, 0}, {0, .5f, 0, 0}, {.6f, .8f, 0}, t += 150000);
    check(s.command == 0, "the speed falls under 60%: one sample is not yet a stop (brakeConfirmUs)");
    s = f.step({0, .5f, 0, 0}, {0, .5f, 0, 0}, {.6f, .8f, 0}, t += PedFollow::brakeConfirmUs);
    check(s.command == 3 && std::abs(s.goal.y - (.5f + .8f * PedFollow::brakingLeadS)) < 1e-4f,
          "braking, confirmed: re-aimed at once, close to the stop (no lead past it)");
    f.accepted(s, t);
    // A quiet frame (a late sample: velocity 0) under a travel task changes nothing.
    PedFollow q;
    t = 1000000;
    s = q.step({0, 0, 0, 0}, {0, .3f, 0, 0}, {0, 1.4f, 0}, t);
    q.accepted(s, t);
    s = q.step({0, .5f, 0, 0}, {0, .8f, 0, 0}, {0, 0, 0}, t += 400000);
    check(s.command == 0, "one quiet sample while walking: the walk goes on (no stop at the last point)");
    s = q.step({0, .52f, 0, 0}, {0, .83f, 0, 0}, {0, 1.4f, 0}, t += 16000);
    check(s.command != 2, "and no turn in place");
    // A stale facing must not replace a sustained walk with coordinate corrections.
    for (int fps : {15, 30, 60, 144}) for (Vec3f v : {Vec3f{1,0,0}, Vec3f{0,-1,0}}) {
        PedFollow k;
        NativePose body{};
        unsigned travels = 0, nudged = 0;
        for (int i = 0; i < fps; ++i) {
            t = 1000000 + 1000000ull * i / fps;
            const float at = float(i + 1) / fps;
            s = k.step(body, {v.x * at, v.y * at, 0, 0}, v, t);
            if (s.command == 3) {
                ++travels;
                check(s.goal.x * v.x + s.goal.y * v.y > at, "travel leads along the movement direction");
            }
            if (s.place != PedStep::Place::none) ++nudged;
            if (s.command) k.accepted(s, t);
            if (k.lastCommand == 3) {
                body.x += v.x / fps;
                body.y += v.y / fps;
            }
            if (i * 4 >= fps) check(k.lastCommand == 3, "sideways or reverse walk has a task within 250 ms");
        }
        check(travels == 1 && !nudged, "continuous lateral walking keeps one gait without sliding");
    }
    // Walking NPC samples can have a stale facing, especially on handover. They should travel, never strafe by placement.
    PedFollow walker;
    const auto crossing = walker.step({}, {.1f, 0, 0, 0}, {1.f, 0, 0}, t, nullptr, PedFollow::Locomotion::walkingNpc);
    check(crossing.command == 3 && crossing.place == PedStep::Place::none, "NPC crossing its heading starts a native walk");
    // Each frame alternating a little faster and slower (the +-25% speed noise of a walk's samples) is not a stop.
    PedFollow w;
    t = 1000000;
    unsigned tasks = 0;
    for (int i = 0; i < 120; ++i) {
        const float v = i % 2 ? 1.05f : 1.75f;
        s = w.step({0, .016f * i * 1.4f, 0, 0}, {0, .016f * i * 1.4f + .3f, 0, 0}, {0, v, 0}, t += 16000);
        if (s.command) { ++tasks; w.accepted(s, t); }
        check(s.command != 2, "speed noise: never a turn in place");
    }
    check(tasks <= 3, "speed noise: the walk is not restarted (" + std::to_string(tasks) + " tasks in 1.9 s)");
    // The task's target is held relative to the viewer: a viewer that drove off moves it, so it is re-aimed.
    PedFollow g;
    NativePose viewer{0, 0, 0, 0};
    s = g.step({0, 0, 0, 0}, {0, 0, 0, 0}, {0, 3, 0}, t = 1000000, &viewer);
    g.accepted(s, t);
    s = g.step({0, .1f, 0, 0}, {0, .14f, 0, 0}, {0, 3, 0}, t += 300000, &viewer);
    check(s.command == 0, "a still viewer, a short advance: no new task");
    viewer.x = 1;
    s = g.step({0, .1f, 0, 0}, {0, .15f, 0, 0}, {0, 3, 0}, t += 16000, &viewer);
    check(s.command == 3, "the viewer moved 1 m: re-aimed");
    // A refused command is asked for again (accepted() not called).
    PedFollow h;
    check(h.step({}, {0, 5, 0, 0}, {0, 3, 0}, 1000000).command == 3 && h.step({}, {0, 5, 0, 0}, {0, 3, 0}, 1016000).command == 3,
          "a refused travel is asked for again on the next frame");
    // Lead: forward only, capped.
    const auto led = leadPed({0, 0, 0, 0}, {10, 0, 0}, 1000000, 1050000);
    check(std::abs(led.x - .5f) < 1e-5f && leadPed({0, 0, 0, 0}, {10, 0, 0}, 1000000, 900000).x == 0 &&
          std::abs(leadPed({0, 0, 0, 0}, {10, 0, 0}, 1000000, 9000000).x - 1.5f) < 1e-5f &&
          leadPed({0, 0, 0, 0}, {10, 0, 0}, 0, 9000000).x == 0, "lead: 50 ms ahead, never back, at most 150 ms, not without a time");
    check(pedDueThisFrame(10, 0) && pedDueThisFrame(150, 0) && !pedDueThisFrame(151, 49999) && pedDueThisFrame(151, 50000),
          "within 150 m every frame; further, every 50 ms");
}

/// The 0.2.43 two-client test's own samples (tests/fixtures/walk-0243-samples.csv, the mover's game at ~15 Hz): walking
/// forwards, sideways and backwards (the facing kept while the body moves at 60-180 degrees from it) and running. The
/// replica stuttered left and right instead of walking. Replayed through the chain at the
/// test's frame rates (20 and 24 fps included: both games ran at 9-25 fps on one PC). Required: no stop-to-turn while
/// the player moves (travel <-> turn-in-place flips), no left-right swinging beyond the player's own, no refused
/// correction, a calm task rate, and the body on the player's track.
std::string recordedPath;
std::map<std::string, Track> loadRecorded(const std::string &path) {
    std::ifstream in(path);
    check(bool(in), "open " + path);
    std::map<std::string, std::vector<std::pair<double, Truth>>> rows;
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream cells(line);
        std::string name, field;
        std::getline(cells, name, ',');
        double v[5]{};
        double t{};
        std::getline(cells, field, ',');
        t = std::stod(field);
        for (double &x : v) {
            std::getline(cells, field, ',');
            x = std::stod(field);
        }
        rows[name].push_back({t, Truth{float(v[0]), float(v[1]), float(v[2]), float(-v[4] * pi / 180)}});
    }
    std::map<std::string, Track> out;
    for (auto &[name, samples] : rows) {
        const Truth origin = samples.front().second;  // near the origin: float precision as in the game's frame
        Track t;
        const auto ms = std::size_t(samples.back().first);
        t.at.resize(ms + 1);
        std::size_t k = 0;
        for (std::size_t i = 0; i <= ms; ++i) {
            while (k + 1 < samples.size() && samples[k + 1].first <= double(i)) ++k;
            const auto &[ta, a] = samples[k];
            const auto &[tb, b] = samples[std::min(k + 1, samples.size() - 1)];
            const float f = tb > ta ? float((double(i) - ta) / (tb - ta)) : 0.f;
            t.at[i] = {a.x + (b.x - a.x) * f - origin.x, a.y + (b.y - a.y) * f - origin.y, a.z + (b.z - a.z) * f - origin.z,
                       a.heading};
        }
        out[name] = std::move(t);
    }
    return out;
}
void recorded() {
    const auto tracks = loadRecorded(recordedPath);
    check(tracks.size() == 4, "four recorded segments");
    for (const auto &[name, track] : tracks) {
        const auto ms = unsigned(track.at.size() - 1);
        const auto &first = track.at.front();
        const auto replay = [&](double fps, unsigned seed, bool verbose) {
            const auto r = run(track, ms, fps, seed, 1500, {first.x, first.y, first.z, first.heading});
            if (verbose) report(("recorded " + name).c_str(), fps, r);
            if (std::getenv("PED_FOLLOW_REPORT_ONLY")) return;
            check(r.flips == 0, name + ": the replica never stops to turn round while the player moves (" +
                                    std::to_string(r.flips) + " flips)");
            check(r.refused == 0, name + ": no correction refused (" + std::to_string(r.refused) + ")");
            check(r.dispatches / r.seconds <= 4.5, name + ": at most ~4 travel tasks a second (" +
                                                      std::to_string(r.dispatches / r.seconds) + ")");
            // A dodge the simulated legs cannot follow swings the body more than the player (its turn rate is capped);
            // stopping to turn round while moving (0.2.43) is what made it swing twice as often and more.
            check(r.reversals <= 2 * r.truthReversals + unsigned(r.seconds * .25) + 1,
                  name + ": no left-right swinging of its own (" + std::to_string(r.reversals) + " reversals, the player " +
                      std::to_string(r.truthReversals) + ", in " + std::to_string(r.seconds) + " s)");
            // The dodges in these samples (6-9 m/s loops of 2-3 m) are more than any gait follows: the 0.2.43 code was
            // 1.7-2.0 m off there too (p95); the requirement is that the body stays within the snap distance.
            check(r.p95M < 2.4, name + ": the body stays on the player's track (p95 " + std::to_string(r.p95M) + " m)");
            check(r.snaps == 0, name + ": no snap");
        };
        for (double fps : {15.0, 20.0, 24.0, 45.0, 60.0, 144.0})
            replay(fps, 97 + unsigned(fps), true);
        // Vary packet loss, jitter and frame timing. A single schedule missed
        // sharp dodges at 15-20 fps and an overshoot at the end of a backstep.
        if (std::getenv("PED_FOLLOW_REPORT_ONLY") || std::getenv("PED_FOLLOW_TRACE")) continue;
        for (unsigned fps : {15u, 20u, 24u, 30u, 45u, 60u, 90u, 120u, 144u}) {
            for (unsigned i = 1; i <= 96; ++i) {
                const unsigned seed = i * 197 + fps;
                try {
                    replay(fps, seed, false);
                } catch (const std::exception &e) {
                    throw std::runtime_error(std::to_string(fps) + " fps, seed " + std::to_string(seed) + ": " + e.what());
                }
            }
        }
    }
}
}  // namespace

int main(int argc, char **argv) try {
    const std::map<std::string, void (*)()> suites = {{"steady", steady}, {"stops", stops}, {"turn", turnInPlace},
                                                      {"circle", circle}, {"mixed", mixed}, {"snap", snaps},
                                                      {"fast", fast}, {"retarget", retarget}, {"world-walk", worldWalk},
                                                      {"recorded", recorded}};
    if (argc == 3) recordedPath = argv[2];  // recorded: the fixture's path
    if (argc != 2 && argc != 3) {
        for (const auto &[name, suite] : suites)
            if (name != "recorded") suite();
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
