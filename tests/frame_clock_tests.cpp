// The time what is placed on every frame goes by (shared/frame_clock.hpp), and what a player sees of a Skyhook with it: his
// own, the camera behind it, and another player's. The pictures come at the game's frames; the script runs somewhere inside
// each of them. No game, no window.
#include "adapters/larp/follow_camera.hpp"
#include "adapters/larp/replica_smoothing.hpp"
#include "shared/frame_clock.hpp"
#include "shared/hoverbike.hpp"
#include <cstdio>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

using namespace sixm;
using namespace sixm::larp;

static void check(bool ok, const std::string &why) {
    if (!ok) throw std::runtime_error(why);
}
static std::string num(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.4f", v);
    return b;
}

/// The game's frames and when the script is called in each.
struct Frames {
    enum class Kind { steady, uneven, late } kind{Kind::steady};
    double fps{30};
    bool natives{true};       ///< the game's own time can be read
    double wrong{1};          ///< a build whose frame time is something else
    double start{5}, length{1 / 30.}, call{};
    int ms{5000};
    double msAt{5};
    std::mt19937 dice{3};
    double some(double a, double b) { return std::uniform_real_distribution<>(a, b)(dice); }
    /// The next frame; ticks `clock` as the module does.
    void next(FrameClock &clock) {
        start += length;
        length = 1 / fps;
        if (kind == Kind::uneven) length *= some(.6, 1.6);
        if (kind == Kind::late && some(0, 1) < .12) length *= 2;
        // SixM's 50 ms work and the game's own before the call: up to 12 ms, as 207, 113, 170 km/h in the recording need.
        call = start + some(.0005, std::min(.012, length * .6));
        msAt += length;
        ms = int(msAt * 1000);
        if (natives) clock.tick(std::uint64_t(call * 1e6), float(length * wrong), ms);
        else clock.tick(std::uint64_t(call * 1e6), std::nullopt, std::nullopt);
    }
};

/// Shares by which each picture's speed is off the real one: metres moved from picture to picture over that frame's length.
struct Seen {
    std::vector<double> off;
    double worst() const { return off.empty() ? 1 : *std::max_element(off.begin(), off.end()); }
};

struct Ride {
    Seen bike, eye, bar;
};
/// Full gas straight on, on the cushion, for ten seconds after it has its speed. `wall`: by the time between the calls, as before.
static Ride ride(Frames f, bool wall) {
    FrameClock clock;
    hover::Flight flight;
    FollowCamera camera;
    hover::Observed at{0, 0, .9};
    Ride out;
    double t = 0, was = 0, wasCall = 0, wasY = 0, wasEye = 0, wasBar = 0;
    for (int i = 0; t < 22; ++i) {
        f.next(clock);
        const double dt = i == 0 ? .016 : wall ? f.call - wasCall : clock.time() - was;
        was = clock.time(), wasCall = f.call;
        t += f.length;
        if (!(dt > 0)) continue;
        // As the module did it: a step on from where the bike was read, by the calls' time, and the speed read back from that.
        const auto m = flight.frame(dt, at, {true, false, at.x, at.y, 0, 0, 0, 1}, {}, {1, 0, 0}, {hover::Grant::known, 60}, !wall);
        check(m.active, "it hovers");
        const double y = wall ? at.y + m.vy * dt : m.y, z = wall ? at.z + m.vz * dt : m.z;
        const double bar = wall ? (at.y - wasBar) / dt : m.speed;
        wasBar = at.y;
        const Vec3f head{0, float(y), float(z) + .95f};
        if (i == 0) camera.begin(head, {0, float(y) - 6, float(z) + 2}, 0, 0);
        FollowCamera::In in;
        in.head = head, in.speed = m.speed;
        const auto e = camera.step(in, float(dt), [](const Vec3f &, const Vec3f &) { return std::optional<ProbeHit>{}; });
        if (t > 12) {
            const double real = flight.body().vy;
            out.bike.off.push_back(std::abs((y - wasY) / f.length - real) / real);
            out.eye.off.push_back(std::abs((e.eye.y - wasEye) / f.length - real) / real);
            out.bar.off.push_back(std::abs(bar - real) / real);
        }
        wasY = y, wasEye = e.eye.y;
        at = {0, y, z, 0, 0, float(m.vy), float(m.vz)};
    }
    return out;
}

static void clockItself() {
    // Whole numbers add up, and the clock for poses stays with the wall and never goes back.
    for (const double fps : {30., 60., 120., 144.})
        for (const bool natives : {true, false})
            for (const auto kind : {Frames::Kind::steady, Frames::Kind::uneven, Frames::Kind::late}) {
                Frames f{kind, fps, natives};
                FrameClock c;
                f.next(c);
                const double from = f.start;
                std::uint64_t was = c.us();
                for (int i = 0; i < int(fps * 20); ++i) {
                    f.next(c);
                    check(c.us() >= was, "never back");
                    check(std::abs(double(c.us()) * 1e-6 - f.call) < .061, "with the wall: " + num(double(c.us()) * 1e-6 - f.call));
                    was = c.us();
                }
                check(std::abs(c.time() - (f.start - from)) < .1, "no time is lost at " + num(fps) + ": " + num(c.time() - (f.start - from)));
                check(c.game() == natives, "the game's time is used when it can be read");
            }
    // A frame time that is something else is not believed when the timer is wrong too, and the timer covers a wrong frame time.
    Frames odd;
    odd.wrong = 2;
    FrameClock c;
    for (int i = 0; i < 300; ++i) odd.next(c);
    check(std::abs(c.step() - 1 / 30.) < .0015, "the timer covers a wrong frame time: " + num(c.step()));
    FrameClock d;
    double t = 1;
    for (int i = 0; i < 300; ++i) d.tick(std::uint64_t((t += .02) * 1e6), .5f, 7);
    check(!d.game() && std::abs(d.step() - .02) < 1e-3, "neither is believed: the evened wall clock");
    // Called twice in one frame, a paused game, a hanging one.
    FrameClock e;
    int ms = 0;
    for (int i = 0; i < 120; ++i) t += 1 / 60., ms = int(t * 1000), e.tick(std::uint64_t(t * 1e6), 1 / 60.f, ms);
    e.tick(std::uint64_t((t += .001) * 1e6), 1 / 60.f, ms);
    check(e.game() && e.step() == 0, "the same frame again: no time went by");
    const double before = e.time();
    e.tick(std::uint64_t((t += .8) * 1e6), .066f, ms += 66);
    check(std::abs(e.time() - before - .066) < 1e-3, "a hanging frame is as long as the game says");
    for (int i = 0; i < 100; ++i) e.tick(std::uint64_t((t += 1 / 60.) * 1e6), 0.f, ms);
    check(!e.game() && e.step() > .01, "a paused game: the wall clock takes over");
    e.tick(5, NAN, std::nullopt);
    check(e.step() == 0, "a clock that goes back is no time");
}

static void evenRide() {
    using Kind = Frames::Kind;
    for (const double fps : {30., 60., 120.})
        for (const auto kind : {Kind::steady, Kind::uneven, Kind::late}) {
            const auto r = ride({kind, fps}, false);
            const std::string at = " at " + num(fps) + " fps, frames " + std::to_string(int(kind));
            check(r.bike.off.size() > 200, "enough pictures");
            check(r.bike.worst() < .02, "the bike goes evenly" + at + ": " + num(r.bike.worst()));
            check(r.bar.worst() < .002, "and its speed reads steady" + at + ": " + num(r.bar.worst()));
            // The camera lags 20 ms: a frame of another length changes that lag a little.
            check(r.eye.worst() < (kind == Kind::steady ? .02 : .06), "so does the camera" + at + ": " + num(r.eye.worst()));
        }
    // Without the game's time: the wall clock with the jitter taken out.
    for (const double fps : {30., 60., 120.}) {
        const auto r = ride({Kind::steady, fps, false}, false);
        check(r.bike.worst() < .08 && r.eye.worst() < .08, "evened: " + num(r.bike.worst()) + ", " + num(r.eye.worst()));
    }
    // What it was: the test sees it.
    const auto old = ride({Kind::steady, 30}, true);
    std::cout << "the calls' own time at 30 fps: steps up to " << num(old.bike.worst() * 100) << " % off, the speed on the bar up to " << num(old.bar.worst() * 100) << " %\n";
    check(old.bike.worst() > .15 && old.bar.worst() > .2, "the way before was uneven");
}

/// Another player's Skyhook, straight on at 40 m/s: samples 20 times a second with a little noise in their times, led and
/// smoothed as vehicle_host.inl frame() does.
static double other(Frames f, bool wall) {
    FrameClock clock;
    TargetSmoother smooth;
    std::mt19937 dice{8};
    std::uniform_real_distribution<> noise(-.002, .002);
    double sampleAt = 0, worst = 0, was = 0;
    NativePose sample{};
    for (double t = 0; t < 14; t += f.length) {
        f.next(clock);
        if (f.call - sampleAt > .05) {
            sampleAt = f.call - .004;
            sample = {0, float(40 * (sampleAt - 5 + noise(dice))), 30, 0};
        }
        const auto us = wall ? std::uint64_t(f.call * 1e6) : clock.us();
        const auto lead = trafficLead(std::uint64_t(sampleAt * 1e6), us);
        NativePose led = sample;
        led.y += 40 * float(us > std::uint64_t(sampleAt * 1e6) ? us - std::uint64_t(sampleAt * 1e6) : 0) * 1e-6f;
        const auto p = smooth.step(led, lead.motion({0, 40, 0}), 0, us);
        if (t > 4) worst = std::max(worst, std::abs((p.y - was) / f.length - 40) / 40);
        was = p.y;
    }
    return worst;
}
static void evenOthers() {
    for (const double fps : {30., 60., 120.}) {
        const double now = other({Frames::Kind::steady, fps}, false), before = other({Frames::Kind::steady, fps}, true);
        std::cout << "another player's at " << fps << " fps: " << num(before * 100) << " % before, " << num(now * 100) << " % now\n";
        check(now < .06 && now < before, "another player's goes evenly at " + num(fps) + " fps: " + num(now));
    }
}

static void evenness() {
    Evenness e;
    for (int i = 0; i < 100; ++i) e.step(1);
    auto r = e.take();
    check(r.frames == 98 && r.median == 0, "even steps");
    for (int i = 0; i < 100; ++i) e.step(i & 1 ? .8 : 1.2);
    r = e.take();
    check(r.median > .3 && r.most > .3, "uneven ones: " + num(r.median));
    for (int i = 0; i < 5000; ++i) e.step(1);
    check(e.take().frames == 2048 && e.take().frames == 0, "no more than it holds");
}

int main() {
    const std::pair<const char *, void (*)()> tests[]{{"the clock", clockItself}, {"an even ride", evenRide}, {"another player's", evenOthers}, {"evenness", evenness}};
    int bad = 0;
    for (const auto &[name, test] : tests) try {
            test();
            std::cout << "ok " << name << '\n';
        } catch (const std::exception &e) {
            ++bad;
            std::cout << "FAILED " << name << ": " << e.what() << '\n';
        }
    return bad ? 1 : 0;
}
