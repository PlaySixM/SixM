// The Skyhook flight model (shared/hoverbike.hpp) against a small stand-in for the game: a body that moves with the
// velocity it is given, sinks a little under gravity between two writes, and stops at walls. No game, no window.
#include "shared/hoverbike.hpp"
#include "shared/hover_hold.hpp"
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <optional>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace sixm::hover;
void check(bool ok, const std::string &why) {
    if (!ok) throw std::runtime_error(why);
}
std::string num(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.3f", v);
    return b;
}

struct Sim {
    Flight flight;
    Observed bike{};
    Grant grant{Grant::known, 60};
    std::function<double(double, double)> ground = [](double, double) { return 0.; };
    bool water{};
    std::optional<double> wallY;       ///< a wall across the way at this y, seen by the probe
    std::optional<double> hiddenWallY; ///< the same, but no probe sees it
    double t{};
    Output out{};
    bool ideal{};  ///< no gravity between writes: only the model's own steps
    bool late{};   ///< the game moves the bike by the length of the frame before
    bool placed{}; ///< it is frozen and put where the model has it (adapters/larp/hover_host.inl place())
    bool thrown{};
    double lastDt{1 / 60.};

    Sim() { bike.z = .55; }
    Surface under() const {
        const double e = .25, x = bike.x, y = bike.y;
        const double dx = (ground(x + e, y) - ground(x - e, y)) / (2 * e), dy = (ground(x, y + e) - ground(x, y - e)) / (2 * e);
        const double n = std::sqrt(1 + dx * dx + dy * dy);
        return {true, water, x, y, ground(x, y), float(-dx / n), float(-dy / n), float(1 / n)};
    }
    /// The game moves the bike with the velocity written last, then the module runs.
    void frame(double dt, const Input &in) {
        if (!placed) move(late ? lastDt : dt);
        lastDt = dt;
        Wall w;
        if (wallY) w = {true, float(*wallY - bike.y), 0.f, -1.f};
        out = flight.frame(dt, bike, under(), w, in, grant, placed);
        if (out.active && placed) {
            bike.x = out.x, bike.y = out.y, bike.z = out.z;
            for (const auto &stop : {wallY, hiddenWallY})
                if (stop && bike.y > *stop - .5) {
                    bike.y = *stop - .5;
                    const Flight::Normal n{0, -1, 0};
                    thrown = flight.stopped(out, bike.x, bike.y, bike.z, &n, 1) || thrown;
                }
            bike.vx = flight.body().vx, bike.vy = flight.body().vy, bike.vz = flight.body().vz, bike.yaw = out.yaw;
        } else if (out.active) {
            bike.vx = out.vx, bike.vy = out.vy, bike.vz = out.vz;
            bike.yaw = out.yaw;
        }
        t += dt;
    }
    void move(double dt) {
        const double fall = ideal && out.active ? 0 : gravity * dt;
        bike.vz -= float(fall);
        bike.z += fall * dt / 2;
        bike.x += bike.vx * dt, bike.y += bike.vy * dt, bike.z += bike.vz * dt;
        for (const auto &stop : {wallY, hiddenWallY})
            if (stop && bike.y > *stop - .5) bike.y = *stop - .5, bike.vy = 0;
        if (const double g = ground(bike.x, bike.y) + .4; bike.z < g) bike.z = g, bike.vz = std::max(bike.vz, 0.f);
    }
    void run(double seconds, double fps, const Input &in, const std::function<void()> &each = {}) {
        const int n = int(std::lround(seconds * fps));
        for (int i = 0; i < n; ++i) {
            frame(1 / fps, in);
            if (each) each();
        }
    }
    double height() const { return bike.z - ground(bike.x, bike.y); }
};

void hoverHeight() {
    for (const double fps : {30., 60., 144.}) {
        Sim s;
        s.run(3, fps, {});
        check(s.out.active, "sits down: hover comes on by itself");
        double lo = 1e9, hi = -1e9;
        s.run(4, fps, {}, [&] { lo = std::min(lo, s.height()), hi = std::max(hi, s.height()); });
        check(lo > .80 && hi < 1.0 && hi - lo < .08, "standing hover at " + num(fps) + " fps: " + num(lo) + ".." + num(hi));
        check(std::hypot(s.bike.x, s.bike.y) < .05, "a standing bike does not drift");
        s.water = true;
        s.run(3, fps, {});
        check(s.height() > 1.0 && s.height() < 1.2, "over water a little higher: " + num(s.height()));
    }
}

void slopes() {
    // Hills of 6 m over 80 m, and a constant 20 degree ramp, at road speed.
    for (const double fps : {30., 60., 144.}) {
        Sim s;
        s.ground = [](double, double y) { return 3 * std::sin(y * 2 * 3.14159265 / 80); };
        s.run(1, fps, {});
        double lo = 1e9, hi = -1e9;
        s.run(8, fps, {.45f, 0, 0}, [&] { lo = std::min(lo, s.height()), hi = std::max(hi, s.height()); });
        check(s.bike.y > 100, "drives over the hills");
        check(lo > .40 && hi < 2.4, "over hills at " + num(fps) + " fps: " + num(lo) + ".." + num(hi));
        Sim r;
        r.ground = [](double, double y) { return y > 20 ? (y - 20) * .364 : 0.; };
        r.run(1, fps, {});
        r.run(5, fps, {.4f, 0, 0});
        check(r.height() > .5 && r.height() < 1.4, "on a ramp: " + num(r.height()));
        check(r.out.pitch > .2f && r.out.pitch < .45f, "leans back up the ramp: " + num(r.out.pitch));
    }
}

/// One flight with everything in it. The same keys at the same times whatever the frame rate.
std::vector<Body> tour(double fps, bool ideal) {
    Sim s;
    s.ideal = ideal;
    std::vector<Body> out;
    const auto leg = [&](double seconds, const Input &in) {
        s.run(seconds, fps, in);
        out.push_back(s.flight.body());
        if (!ideal) out.back().x = s.bike.x, out.back().y = s.bike.y, out.back().z = s.bike.z;
    };
    leg(1, {});
    leg(2, {1, 0, 0});
    leg(2, {1, 0, 1});
    leg(1.5, {1, .6f, 0});
    leg(1.5, {1, 0, 0, false, true});
    leg(1, {0, -.5f, -1});
    leg(1, {0, 0, 0, true});
    leg(3, {});
    return out;
}
void sameAtEveryFrameRate() {
    const auto a = tour(30, true), b = tour(60, true), c = tour(120, true);
    for (const auto *o : {&b, &c})
        for (std::size_t i = 0; i < a.size(); ++i) {
            const double d = std::hypot(a[i].x - (*o)[i].x, a[i].y - (*o)[i].y, a[i].z - (*o)[i].z);
            check(d < 1.0, "the path is the same at 30, 60 and 120 fps: leg " + std::to_string(i) + " is " + num(d) + " m apart");
        }
    // 144 does not divide the step, and here gravity pulls between two writes as in the game.
    const auto d = tour(30, false), e = tour(144, false);
    const double way = std::hypot(d.back().x, d.back().y), apart = std::hypot(d.back().x - e.back().x, d.back().y - e.back().y);
    check(way > 200 && apart < .02 * way + 1, "30 and 144 fps end together: " + num(apart) + " m after " + num(way) + " m");
    std::cout << "frame rates: 30 vs 144 fps end " << num(apart) << " m apart after " << num(way) << " m\n";
}

void takeOffAndLand() {
    Sim s;
    s.run(1, 60, {});
    check(!(s.out.state.flags & State::airborne) && s.out.blades == 0, "on the cushion: blades tucked");
    s.run(1.5, 60, {1, 0, 0});
    double unfolded = -1;
    s.run(2.5, 60, {1, 0, 1}, [&] { if (unfolded < 0 && s.out.blades >= 1) unfolded = s.t; });
    check(s.height() > 15, "climbs: " + num(s.height()));
    check((s.out.state.flags & State::airborne) && (s.out.state.flags & State::blades) && unfolded > 0, "in the air with the blades out");
    check(s.out.pitch > .2f, "nose up in a climb");
    const double top = s.height();
    s.run(2, 60, {1, 0, 0});
    check(std::abs(s.height() - top) < 8, "gas and no stick keeps about the height: " + num(s.height() - top));
    // A full dive into the ground: caught by the cushion.
    double lowest = 1e9, hardest = 0, last = s.bike.vz;
    s.run(6, 60, {0, 0, -1}, [&] { lowest = std::min(lowest, s.height()); hardest = std::max(hardest, double(std::abs(s.bike.vz - last))); last = s.bike.vz; });

    check(lowest > .77, "a dive never reaches the ground: " + num(lowest));
    check(!(s.out.state.flags & State::airborne) && s.out.blades == 0, "down again: blades tucked");
    check(hardest < 2.2, "caught softly: " + num(hardest) + " m/s in one frame");
    // X on the cushion does nothing: with a rider on it, it never stands on its hidden wheels.
    double least = 1e9;
    const auto low = [&] { least = std::min(least, s.height()); check(s.out.active, "with a rider it always hovers"); };
    s.run(.1, 60, {0, 0, 0, false, false, true}, low);
    s.run(3, 60, {}, low);
    check(least > .8, "and stays on its cushion: " + num(least));
    // X in the air: down onto the cushion by itself; the climb key takes that back.
    s.run(3, 60, {1, 0, 1});
    check(s.height() > 12, "up again: " + num(s.height()));
    s.run(.1, 60, {0, 0, 0, false, false, true});
    s.run(1, 60, {});
    s.run(.2, 60, {0, 0, 1});
    const double held = s.height();
    s.run(1, 60, {.3f, 0, 0});
    check(s.height() > held - 3, "the climb key stops the way down: " + num(s.height() - held));
    s.run(.1, 60, {0, 0, 0, false, false, true});
    least = 1e9;
    s.run(8, 60, {}, low);
    check(least > .6 && s.height() < 1.1 && !(s.out.state.flags & State::airborne), "X brings it down to the cushion: " + num(least) + ", " + num(s.height()));
}

void speedLimits() {
    for (const float top : {25.f, 60.f, 75.f}) {
        Sim s;
        s.grant.speed = top;
        double most = 0;
        const auto watch = [&] { most = std::max(most, double(std::hypot(s.bike.vx, s.bike.vy))); };
        s.run(8, 60, {1, 0, 0}, watch);
        check(most <= top * .96 + .6 && most > top * .85, "road speed under the limit: " + num(most) + " of " + num(top));
        s.run(5, 60, {1, 0, 1}, watch);
        s.run(1, 60, {1, 0, 0, false, true}, watch);
        s.run(3, 60, {1, 0, -1}, watch);
        check(most <= top + .6, "never above what the server allows: " + num(most) + " of " + num(top));
        s.run(4, 60, {-1, 0, 0});
        const double back = std::hypot(s.bike.vx, s.bike.vy);
        check(back > 6 && back < 11 && s.bike.vy < 0, "reverses slowly: " + num(back));
    }
    Sim s;
    s.ground = [](double, double) { return -500.; };
    s.bike.z = -499;
    s.run(70, 30, {1, 0, 1});
    check(s.height() < Flight::ceilingM + 5 && s.height() > Flight::ceilingM - 30, "a ceiling: " + num(s.height()));
}

void boost() {
    Sim s;
    s.run(1, 60, {});
    s.run(1, 60, {.5f, 0, 0});
    const double before = std::hypot(s.bike.vx, s.bike.vy);
    const double at = s.t;
    double burnt = 0, jump = 0, last = before;
    s.run(2, 60, {.5f, 0, 0, false, true}, [&] {
        if (s.out.boosting) burnt = s.t - at;
        const double v = std::hypot(s.bike.vx, s.bike.vy);
        jump = std::max(jump, v - last), last = v;
    });
    check(burnt > 1.0 && burnt < 1.25, "burns " + num(burnt) + " s, once, though the key stays down");
    check(jump < 1.2, "pushes, does not jump: " + num(jump) + " m/s in one frame");
    check(s.out.charge < .8f, "the charge is spent");
    s.run(.1, 60, {});
    s.run(.2, 60, {0, 0, 0, false, true});
    check(!s.out.boosting, "no second boost before it is full");
    s.run(3.2, 60, {});
    check(s.out.charge >= .999f, "full again after about three seconds: " + num(s.out.charge));
    s.run(.1, 60, {1, 0, 0, false, true});
    check(s.out.boosting, "and burns again");
    s.run(.1, 60, {1, 0, 0, true, true});
    check(!s.out.boosting, "the airbrake ends it");
    // Getting off and on is no free charge.
    const float left = s.flight.charge();
    s.flight.stop();
    s.frame(1 / 60., {});
    check(s.flight.charge() < left + .02f, "getting off and on again fills nothing");
}

void airbrake() {
    Sim s;
    s.run(1, 60, {});
    s.run(3, 60, {1, 0, 0});
    s.run(2, 60, {1, 0, 1});
    const double v = std::hypot(s.bike.vx, s.bike.vy), h = s.height();
    s.run(1, 60, {1, 0, 0, true});
    check(std::hypot(s.bike.vx, s.bike.vy) < v * .15, "stops hard: " + num(v) + " to " + num(std::hypot(s.bike.vx, s.bike.vy)));
    check(s.height() < h, "and sinks");
    check((s.out.state.flags & State::airbrake) && s.out.throttle == 0, "tells the others");
    s.run(6, 60, {0, 0, 0, true});
    check(s.height() > .5 && s.height() < 1.3, "down on the cushion: " + num(s.height()));
}

void walls() {
    for (const double fps : {30., 60., 144.}) {
        Sim s;
        s.wallY = 150;
        s.run(1, fps, {});
        s.run(8, fps, {1, 0, 0});
        check(s.bike.y < 150 - .5 && s.bike.y > 140, "stops before a wall it sees: " + num(150 - s.bike.y));
        const double at = s.bike.y;
        double shake = 0;
        s.run(2, fps, {1, 0, 0}, [&] { shake = std::max(shake, std::abs(s.bike.y - at)); });
        check(shake < .15, "and stands still there: " + num(shake));
        // One no probe saw: the body gives way, nobody is pushed through, and a hard one throws the rider.
        Sim h;
        h.hiddenWallY = 150;
        h.run(1, fps, {});
        bool thrown = false;
        h.run(8, fps, {1, 0, 0}, [&] { thrown |= h.out.knocked; });
        check(thrown, "a full-speed crash throws the rider");
        check(std::abs(h.flight.body().y - h.bike.y) < 6, "the model stays with the bike");
        Sim slow;
        slow.hiddenWallY = 30;
        slow.run(1, fps, {});
        thrown = false;
        slow.run(6, fps, {.2f, 0, 0}, [&] { thrown |= slow.out.knocked; });
        check(!thrown, "a bump does not");
    }
}

void noJitter() {
    // Uneven frames (8 to 40 ms), full speed, turning: what the game shows moves smoothly, whichever frame's length the
    // game moves the bike by.
    for (const bool late : {false, true}) {
    Sim s;
    s.late = late;
    s.run(1, 60, {});
    unsigned seed = 7;
    const auto next = [&] { seed = seed * 1103515245u + 12345u; return .008 + double((seed >> 16) & 1023) / 1023 * .032; };
    for (int i = 0; i < 100; ++i) s.frame(next(), {1, 0, 0});
    double worst = 0, worstTurn = 0;
    for (int i = 0; i < 400; ++i) {
        const Input in{1, i > 200 ? .5f : 0.f, 0};
        const float vx = s.bike.vx, vy = s.bike.vy, turn = s.out.yawSpeed;
        const double dt = next();
        s.frame(dt, in);
        worst = std::max(worst, std::hypot(s.bike.vx - vx, s.bike.vy - vy) / dt);
        worstTurn = std::max(worstTurn, std::abs(s.out.yawSpeed - turn) / dt);
    }
    check(worst < 200, "no jerks from uneven frames: " + num(worst) + " m/s2");
    check(worstTurn < 16, "nor in a turn: " + num(worstTurn));
    // A frame of half a second (the game loads): no jump.
    const double x = s.bike.x, y = s.bike.y;
    s.frame(.5, {1, 0, 0});
    s.frame(1 / 60., {1, 0, 0});
    check(std::hypot(s.bike.x - x, s.bike.y - y) < 40, "a long frame flies no missed time");
    check(s.out.active, "and hovering goes on");
    }
}

/// Placed: a wall no probe saw stops it, throws the rider at speed, and lets it go again without a jump.
void placedAtWalls() {
    Sim s;
    s.placed = true;
    s.run(1, 60, {});
    check(std::abs(s.height() - .9) < .05, "placed on its cushion: " + num(s.height()));
    s.hiddenWallY = s.bike.y + 60;
    double worst = 0, y = s.bike.y, v = 0;
    bool first = true;
    s.run(4, 60, {1, 0, 0}, [&] { worst = std::max(worst, s.bike.y - y - std::max(v, 0.) / 60), v = (s.bike.y - y) * 60, y = s.bike.y; });
    check(s.thrown && s.bike.y <= *s.hiddenWallY - .49 && std::abs(s.bike.vy) < 1, "a wall at speed stops it and throws the rider");
    s.run(1, 60, {1, 0, 0});
    s.hiddenWallY.reset();
    worst = 0;
    y = s.bike.y, v = 0;
    s.run(1, 60, {1, 0, 0}, [&] {
        const double now = (s.bike.y - y) * 60;
        if (!first) worst = std::max(worst, now - v);
        first = false, v = now, y = s.bike.y;
    });
    check(worst < 1, "the wall is gone: it speeds up, it does not jump: " + num(worst));
    // Along a wall at an angle: it glides on.
    Sim g;
    g.placed = true;
    g.run(1, 60, {});
    g.run(.3, 60, {0, 1, 0});
    g.hiddenWallY = g.bike.y + 5;
    g.run(3, 60, {1, 0, 0});
    check(std::hypot(g.bike.vx, g.bike.vy) > 8 && g.bike.y <= *g.hiddenWallY - .49, "it glides along a wall: " + num(std::hypot(g.bike.vx, g.bike.vy)));
}

void failsSafe() {
    Sim s;
    s.run(1, 60, {});
    s.grant.flags = 0;
    s.frame(1 / 60., {1, 0, 1});
    check(!s.out.active, "no grant: an ordinary bike");
    s.grant = {Grant::known, 60};
    s.frame(1 / 60., {});
    check(s.out.active, "granted again: hovers again");
    s.bike.vx = NAN;
    s.frame(1 / 60., {});
    check(!s.out.active, "a broken reading: an ordinary bike");
    Sim t;
    t.run(1, 60, {NAN, INFINITY, NAN});
    check(t.out.active && std::isfinite(t.bike.x) && std::isfinite(t.out.vz) && std::isfinite(t.out.bank), "a broken stick is no stick");
    Sim n;
    n.run(1, 60, {});
    n.run(2, 60, {1, 0, 1});
    // The ground probe fails for a while (the map streams in): hold, do not fall.
    const double z = n.bike.z;
    for (int i = 0; i < 300; ++i) {
        n.out = n.flight.frame(1 / 60., n.bike, {}, {}, {}, n.grant);
        n.bike.vx = n.out.vx, n.bike.vy = n.out.vy, n.bike.vz = n.out.vz;
        n.bike.x += n.bike.vx / 60, n.bike.y += n.bike.vy / 60, n.bike.z += n.bike.vz / 60;
    }
    check(std::abs(n.bike.z - z) < 8 && n.out.height < 0, "no ground known: holds its height: " + num(n.bike.z - z));
}

/// A game that does with the bike what `physics` says, after it was told where to go. Returns the seconds until the way changed.
struct Game {
    HoldWatch hold;
    HoldWatch::Read at{0, 0, 50, 0, 0, 0, true};
    double t{}, changedAt{-1};
    std::mt19937 dice{5};
    using Physics = std::function<void(HoldWatch::Read &, const HoldWatch::Put &, double dt, bool frozen)>;
    void run(double seconds, double speed, const Physics &physics, bool touching = false) {
        const bool attitude = at.attitude;
        double lastDt = 1 / 60.;
        for (const double end = t + seconds; t < end;) {
            const double dt = 1 / 60. * std::uniform_real_distribution<>(.6, 1.9)(dice);  // uneven frames
            if (hold.look(dt, at, touching) && changedAt < 0) changedAt = t;
            if (hold.way() == HoldWatch::Way::off) return;
            const bool placed = hold.way() == HoldWatch::Way::placed;
            const double yaw = .3 * std::sin(t), bank = .4 * std::sin(t * .7);
            HoldWatch::Put p{at.x, at.y, at.z, speed * -std::sin(yaw), speed * std::cos(yaw), 3 * std::sin(t), yaw, .1, bank};
            if (placed) p.x += p.vx * dt, p.y += p.vy * dt, p.z += p.vz * dt, p.vx = p.vy = p.vz = 0;
            hold.put(p);
            at = {p.x + p.vx * lastDt, p.y + p.vy * lastDt, p.z + p.vz * lastDt, p.yaw, p.pitch, p.bank, attitude};  // it moves by the frame before
            physics(at, p, dt, placed);
            lastDt = dt, t += dt;
        }
    }
};
void holds() {
    using Way = HoldWatch::Way;
    // A game that does as it is told, with gravity for a frame and uneven frames: nothing changes, and it says so once.
    for (const double speed : {0., 12., 60., 75.}) {
      for (const bool velocity : {false, true}) {
        Game g;
        if (velocity) g.hold.velocityFirst();
        g.run(30, speed, [](HoldWatch::Read &at, const HoldWatch::Put &, double dt, bool frozen) { if (!frozen) at.z -= 9.8 * dt * dt; });
        check(g.hold.way() == (velocity ? Way::velocity : Way::placed), "an obedient game keeps the first way at " + num(speed) + " m/s: " + g.hold.why());
        const auto said = g.hold.report();
        check(said.find(velocity ? "its velocity holds" : "placing it holds") == 0 && g.hold.report().empty(), "and that is said once: " + said);
      }
    }
    // One that keeps the bike on its wheels (it takes the attitude away): changed within two seconds, and then it holds.
    const auto upright = [](HoldWatch::Read &at, const HoldWatch::Put &, double, bool frozen) { if (!frozen) at.bank = 0, at.pitch = 0; };
    Game lean;
    lean.hold.velocityFirst();
    lean.run(1, 30, upright);
    lean.run(20, 30, upright);
    check(lean.hold.way() == Way::placed && lean.changedAt > 1 && lean.changedAt < 5, "a fight over the attitude: the second way after " + num(lean.changedAt) + " s");
    // One whose tyres brake it, or that pulls it down.
    for (const auto &drag : {Game::Physics([](HoldWatch::Read &at, const HoldWatch::Put &p, double dt, bool f) { if (!f) at.x -= p.vx * dt * .4, at.y -= p.vy * dt * .4; }),
                             Game::Physics([](HoldWatch::Read &at, const HoldWatch::Put &, double dt, bool f) { if (!f) at.z -= 6 * dt; })}) {
        Game g;
        g.hold.velocityFirst();
        g.run(10, 30, drag);
        check(g.hold.way() == Way::placed && g.changedAt < 2.5, "a fight over the speed: the second way after " + num(g.changedAt) + " s");
    }
    // Neither way holds: an ordinary motorcycle, not a bike that shakes for ever.
    Game never;
    never.run(20, 30, [](HoldWatch::Read &at, const HoldWatch::Put &, double dt, bool) { at.z -= 8 * dt; });
    check(never.hold.way() == Way::off, "neither way: hover off");
    // One that does not leave a frozen bike where it is put, or cannot freeze it: by its velocity.
    Game slips;
    slips.run(10, 30, [](HoldWatch::Read &at, const HoldWatch::Put &, double dt, bool frozen) { if (frozen) at.z -= 6 * dt; });
    check(slips.hold.way() == Way::velocity, "placing does not hold: the velocity");
    HoldWatch none;
    none.cannotPlace();
    check(none.way() == Way::velocity, "it cannot be placed: the velocity");
    none.cannotPlace();
    check(none.way() == Way::velocity, "said twice changes nothing more");
    // Against a wall, or put somewhere else, or a frame that hangs: that is no fight.
    Game wall;
    wall.hold.velocityFirst();
    wall.run(10, 30, [](HoldWatch::Read &at, const HoldWatch::Put &p, double, bool) { at.x = p.x, at.y = p.y; }, true);
    check(wall.hold.way() == Way::velocity, "held by a wall is no fight");
    Game moved;
    moved.hold.velocityFirst();
    for (int i = 0; i < 20; ++i) moved.run(.4, 30, [](HoldWatch::Read &, const HoldWatch::Put &, double, bool) {}), moved.at.x += 300;
    check(moved.hold.way() == Way::velocity, "a teleport is no fight");
    // Without the unit of the rotation only the heading counts.
    Game blind;
    blind.hold.velocityFirst();
    blind.at.attitude = false;
    blind.run(10, 30, upright);
    check(blind.hold.way() == Way::velocity, "what cannot be read is not judged");
    Game rests;
    rests.hold.velocityFirst();
    rests.run(1.2, 30, upright);
    rests.hold.rest();
    rests.run(1.2, 30, [](HoldWatch::Read &, const HoldWatch::Put &, double, bool) {});
    check(rests.hold.way() == Way::velocity, "short trouble before a landing is forgotten");
}

void stateByte() {
    for (int f = 0; f <= State::flagMask; ++f)
        for (int t = -7; t <= 7; ++t) {
            const State s{std::uint8_t(f), std::int8_t(t)};
            check(State::valid(s.pack()) && State::unpack(s.pack()) == s, "the byte carries the state");
        }
    check(!State::valid(0x80), "an impossible throttle is refused");
    // A shaking trigger: few changes.
    Sim s;
    s.run(1, 60, {});
    int changes = 0;
    State last = s.out.state;
    for (int i = 0; i < 600; ++i) {
        s.frame(1 / 60., {.5f + .4f * std::sin(i * .9f), 0, 0});
        if (!(s.out.state == last)) ++changes, last = s.out.state;
    }
    check(changes <= 55, "a shaking trigger is told at most five times a second: " + std::to_string(changes) + " in 10 s");
    Blades b;
    float at = 0;
    for (int i = 0; i < 27; ++i) at = b.step(true, 1 / 60.f);
    check(at > .99f, "blades unfold in under half a second");
}
}  // namespace

int main() {
    const std::pair<const char *, void (*)()> tests[]{{"hover height", hoverHeight}, {"slopes", slopes}, {"frame rates", sameAtEveryFrameRate},
                                                      {"take off and land", takeOffAndLand}, {"speed limits", speedLimits}, {"boost", boost},
                                                      {"airbrake", airbrake}, {"walls", walls}, {"no jitter", noJitter}, {"placed at walls", placedAtWalls}, {"fails safe", failsSafe}, {"the game leaves it where it was put", holds},
                                                      {"state byte", stateByte}};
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
