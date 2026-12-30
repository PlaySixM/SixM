// The body of an AI player of SixM Arcade (server/arena_ai_body.hpp): walking, edges, gaps, walls, moving pieces, pushes, cars.
#include "server/arena_ai_body.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
using namespace sixm;
using namespace sixm::arena;
using ai::Body;
using ai::Wish;
static int failed = 0;
static void check(bool ok, const char *what) { if (!ok) ++failed, std::fprintf(stderr, "failed: %s\n", what); }

struct Stage {
    StageModel model;
    ai::Ground ground;
    ai::Router router;
    wire::Pieces m;
    std::int64_t ms{1000};
    std::uint32_t build{};
    int next{1};
    int add(Kind kind, V3 at, float yaw = 0, float pitch = 0) {
        Piece p;
        p.id = std::uint16_t(next++), p.kind = kind, p.at = at, p.yaw = yaw, p.pitch = pitch;
        m.pieces.push_back(p);
        return p.id;
    }
    void up() {
        m.arena = 1, m.build = ++build;
        model.add(m), model.built({1, build, std::uint16_t(m.pieces.size()), true});
        look();
    }
    void look() { model.advance(ms), ground.look(model, ms); }
    void set(int id, State state) {
        wire::Change c{1};
        c.which.ids = {std::uint16_t(id)}, c.state = state, c.from = ms;
        model.change(c);
    }
    void move(int id, Motion motion) {
        wire::Move c{1};
        c.which.ids = {std::uint16_t(id)}, motion.from = ms, c.motion = motion;
        model.move(c);
    }
    /// Until `done` or this many ms have gone. each(body) sees every step.
    template <class Done> bool run(Body &b, const Wish &w, int most, Done &&done, const std::vector<ai::Other> &others = {}) {
        for (int t = 0; t < most; t += 50) {
            ms += 50;
            look();
            if (b.car) ai::drive(b, ground, w, others, false, ms, .05f);
            else ai::walk(b, ground, w, others, false, ms, .05f, &router);
            if (done(b)) return true;
        }
        return false;
    }
};
static Wish to(V3 at, float mps = 5) { Wish w; w.go = at, w.mps = mps; return w; }
static bool near(V3 a, V3 b, float m = .5f) { return std::hypot(a.x - b.x, a.y - b.y) <= m; }
static Body stand(Stage &s, V3 at, float heading = 0) {
    Body b;
    ai::put(b, at, heading);
    s.run(b, {}, 100, [](const Body &) { return false; });
    return b;
}
static void floor(Stage &s, int x0, int x1, int y0, int y1) {
    for (int x = x0; x <= x1; ++x) for (int y = y0; y <= y1; ++y) s.add(Kind::tile, {float(x) * 4, float(y) * 4, 0});
}

int main() {
    {
        Stage s;
        floor(s, -1, 1, 0, 6), s.up();
        auto b = stand(s, {});
        check(b.ground && b.piece > 0 && std::abs(b.at.z) < .01f, "stands on its piece");
        const auto t0 = s.ms;
        float top = 0;
        check(s.run(b, to({0, 20, 0}), 8000, [&](const Body &q) { top = std::max(top, ai::flat(q.way)); return near(q.at, {0, 20}, .3f); }), "walks to a place");
        const auto took = s.ms - t0;
        check(took > 4000 && took < 5200, "at the speed it was given");
        check(top <= 5.05f && std::abs(b.heading) < 2, "no faster, and looks where it goes");
        s.run(b, to({0, 20, 0}), 1000, [](const Body &) { return false; });
        check(near(b.at, {0, 20}, .3f) && ai::flat(b.way) < .3f, "stays there");
        s.ms += 50, s.look();
        ai::walk(b, s.ground, to({0, 0, 0}), {}, false, s.ms, .05f, nullptr);
        check(ai::flat(b.way) < 1.f && std::abs(b.heading) < 40, "starts and turns not at once");
        ai::walk(b, s.ground, to({0, 0, 0}), {}, true, s.ms, .05f, nullptr);
        check(ai::flat(b.way) == 0, "held: stands");
    }
    {
        Stage s;
        floor(s, 0, 0, 0, 1), s.up();
        auto b = stand(s, {});
        check(!s.run(b, to({0, 15, 0}, 6.3f), 5000, [](const Body &q) { return q.at.z < -1; }) && b.at.y > 5 && b.at.y < 6.3f, "stops at an edge at full speed");
        auto w = to({0, 15, 0});
        w.bold = true;
        check(s.run(b, w, 4000, [](const Body &q) { return q.at.z < -5; }), "bold: walks over it and falls");
        check(b.way.z < -5 && !b.ground, "and faster and faster");
    }
    for (const float gap : {1.f, 2.f, 3.5f}) {
        Stage s;
        s.add(Kind::tile, {0, 0, 0}), s.add(Kind::tile, {0, 4 + gap, 0}), s.up();
        auto b = stand(s, {});
        bool fell = false;
        check(s.run(b, to({0, 4 + gap, 0}), 4000, [&](const Body &q) { fell = fell || q.at.z < -.5f; return q.ground && near(q.at, {0, 4 + gap}); }) && !fell, "jumps a gap with ground behind it");
        auto c = stand(s, {0, 1.6f, 0});
        check(s.run(c, to({0, 4 + gap, 0}, 4), 4000, [&](const Body &q) { fell = fell || q.at.z < -.5f; return q.ground && near(q.at, {0, 4 + gap}); }) && !fell, "also from close to the edge");
    }
    {   // A trap: the plate goes while somebody runs over it, and the next one is near enough to jump. Nobody jumps off nothing.
        Stage s;
        s.add(Kind::tile, {0, 0, 0});
        const int gone = s.add(Kind::tile, {0, 4, 0});
        s.add(Kind::tile, {0, 8, 0}), s.up();
        auto b = stand(s, {});
        check(s.run(b, to({0, 8, 0}), 4000, [](const Body &q) { return q.at.y > 3.6f; }) && b.ground, "on the plate, running");
        s.set(gone, State::gone);
        check(s.run(b, to({0, 8, 0}), 3000, [](const Body &q) { return q.at.z < -4; }), "falls with it");
    }
    {
        Stage s;
        s.add(Kind::tile, {0, 0, 0}), s.add(Kind::tile, {0, 9, 0}), s.up();
        auto b = stand(s, {});
        check(!s.run(b, to({0, 9, 0}), 5000, [](const Body &q) { return q.at.z < -.5f || q.at.y > 3; }), "a gap of 5 m is no jump: it stops");
    }
    {
        Stage s;  // steps of .4, .8 and 2 m
        s.add(Kind::tile, {0, 0, 0}), s.add(Kind::tile, {0, 4, .4f}), s.add(Kind::tile, {0, 8, 1.3f}), s.add(Kind::block, {0, 13, 1.3f + 2}), s.add(Kind::tile, {0, 12, 1.3f}), s.up();
        auto b = stand(s, {});
        check(s.run(b, to({0, 8, 1.3f}), 6000, [](const Body &q) { return q.ground && near(q.at, {0, 8}) && q.at.z > 1.2f; }), "over a low step and up a high one");
        check(!s.run(b, to({0, 13, 3.3f}), 3000, [](const Body &q) { return q.at.z > 1.3f + 1.6f; }), "2 m are too high");
        check(s.run(b, to({0, 0, 0}), 6000, [](const Body &q) { return q.ground && near(q.at, {0, 0}); }), "and down again");
    }
    {
        Stage s;  // a wall across, 8 m wide, on a field 28 m wide
        floor(s, -3, 3, -2, 4);
        for (const float x : {-2.f, 2.f}) s.add(Kind::wall, {x, 6, 4});
        s.up();
        auto b = stand(s, {});
        bool through = false;
        check(s.run(b, to({0, 12, 0}), 9000, [&](const Body &q) { through = through || s.ground.wall(q.at, .2f); return near(q.at, {0, 12}); }), "round a wall");
        check(!through, "never through it");
        check(!s.ground.sees({0, 0, 0}, {0, 12, 0}) && s.ground.sees({0, 0, 0}, {8, 0, 0}), "nobody sees through a wall");
        Wish w = to({0, 6, 0});
        s.run(b, w, 3000, [&](const Body &q) { through = through || s.ground.wall(q.at, .2f); return false; });
        check(!through, "a goal inside a wall is no way in");
    }
    {
        Stage s;  // a hole of 12 m, ground round it
        for (int x = -3; x <= 3; ++x) for (int y = -3; y <= 3; ++y) if (std::abs(x) > 1 || std::abs(y) > 1) s.add(Kind::tile, {float(x) * 4, float(y) * 4, 0});
        s.up();
        auto b = stand(s, {0, -10, 0});
        bool fell = false;
        check(s.run(b, to({0, 10, 0}), 12000, [&](const Body &q) { fell = fell || q.at.z < -.5f; return near(q.at, {0, 10}); }) && !fell, "round a hole");
    }
    {
        Stage s;
        const int id = s.add(Kind::slab, {0, 0, 0});
        s.up();
        auto b = stand(s, {3, 0, 0});
        Motion m;
        m.type = Motion::Type::spin, m.rate = 45;
        s.move(id, m);
        s.run(b, {}, 2000, [](const Body &) { return false; });
        check(near(b.at, {0, 3}, .4f) && std::abs(turned(b.heading + 90)) < 6, "carried round by a turning floor");
        m = {}, m.type = Motion::Type::slide, m.by = {10, 0, 2}, m.periodMs = 6000;
        s.move(id, m);
        const V3 from = b.at;
        s.run(b, {}, 3000, [](const Body &) { return false; });
        check(std::abs(b.at.x - from.x - 10) < .5f && b.ground && std::abs(b.at.z - 2) < .2f, "carried along and up by a sliding one");
    }
    {
        Stage s;
        const int id = s.add(Kind::floor, {0, 0, 0});
        s.up();
        auto b = stand(s, {0, 5, 0});
        Motion m;
        m.type = Motion::Type::tilt, m.by = {15, 0, 0}, m.periodMs = 700;
        s.move(id, m);
        s.run(b, {}, 1500, [](const Body &) { return false; });
        check(b.ground && std::abs(b.at.z - 5 * std::tan(15 * 3.14159f / 180)) < .1f, "stands on a leaning floor");
        s.set(id, State::gone);
        check(s.run(b, {}, 3000, [](const Body &q) { return q.at.z < -5; }), "falls when its piece is gone");
    }
    {
        Stage s;
        floor(s, -4, 4, -4, 4);
        const int id = s.add(Kind::beam, {6, 0, 1});
        s.up();
        auto b = stand(s, {0, 8, 0});
        Motion m;
        m.type = Motion::Type::spin, m.rate = 90, m.pivot = {.001f, 0, 0};
        s.move(id, m);
        float fast = 0;
        s.run(b, {}, 3000, [&](const Body &q) { fast = std::max(fast, ai::flat(q.way)); return false; });
        check(fast > 8 && !near(b.at, {0, 8}, 2), "a beam throws it");
        // Over it when it jumps in time.
        auto c = stand(s, {0, 8, 0});
        fast = 0;
        s.run(c, {}, 12000, [&](Body &q) {
            const auto *p = s.ground.find(id);
            const float a = turned(p->yaw - 90);
            if (a < -22 && a > -33) q.hop = true;
            fast = std::max(fast, ai::flat(q.way));
            return false;
        });
        check(fast < 1 && near(c.at, {0, 8}, 1), "a jump in time takes it over a low beam");
    }
    {
        Stage s;
        floor(s, -4, 4, -4, 4), s.up();
        auto b = stand(s, {});
        ai::push(b, {0, 7.5f, 2.6f}, 900, s.ms);
        const float y = b.at.y;
        s.run(b, to({0, -10, 0}), 1200, [](const Body &) { return false; });
        check(b.at.y - y > 3.5f && b.at.y - y < 9 && b.limp(s.ms), "shoved: flies some metres and cannot do anything about it");
        check(s.run(b, to({0, -10, 0}), 6000, [](const Body &q) { return near(q.at, {0, -10}); }), "gets up and goes on");
        s.add(Kind::wall, {0, 0, 4}), s.up();
        auto c = stand(s, {0, -2, 0});
        ai::push(c, {0, 14, 2}, 900, s.ms);
        s.run(c, {}, 1500, [](const Body &) { return false; });
        check(c.at.y < 0, "not thrown through a wall");
    }
    {
        Stage s;
        floor(s, -4, 4, -4, 4), s.up();
        auto a = stand(s, {0, -6, 0}), b = stand(s, {.1f, 6, 0});
        float least = 99;
        for (int t = 0; t < 4000; t += 50) {
            s.ms += 50, s.look();
            ai::walk(a, s.ground, to({0, 6, 0}), {{b.at, b.way, b.heading, false, true}}, false, s.ms, .05f, &s.router);
            ai::walk(b, s.ground, to({.1f, -6, 0}), {{a.at, a.way, a.heading, false, true}}, false, s.ms, .05f, &s.router);
            least = std::min(least, ai::flat(a.at - b.at));
        }
        check(least > .45f && near(a.at, {0, 6}, 1) && near(b.at, {0, -6}, 1), "two pass each other, not through each other");
    }
    {
        Stage s;
        for (int x = -4; x <= 4; ++x) for (int y = -4; y <= 4; ++y) s.add(Kind::slab, {float(x) * 8, float(y) * 8, 0});
        s.up();
        Body b;
        b.car = true;
        ai::put(b, {0, -20, .5f}, 0);
        check(s.run(b, to({15, 20, 0}, 14), 9000, [](const Body &q) { return near(q.at, {15, 20}, 3); }), "drives to a place");
        const float h = b.heading;
        s.run(b, to({-20, 20, 0}, 14), 100, [](const Body &) { return false; });
        check(std::abs(turned(b.heading - h)) < 25, "a car turns no faster than one");
        check(s.run(b, to({0, -20, 0}, 14), 14000, [](const Body &q) { return near(q.at, {0, -20}, 4); }), "turns round");
        check(!s.run(b, to({0, -90, 0}, 25), 9000, [](const Body &q) { return q.at.z < -.5f; }), "stops for the edge");
        auto w = to({0, -90, 0}, 25);
        w.bold = true;
        check(s.run(b, w, 9000, [](const Body &q) { return q.at.z < -5; }), "bold: over it");
        // At the edge with its nose out, as after having changed places with somebody.
        for (const float heading : {0.f, 20.f, -35.f, 60.f})
            for (const V3 goal : {V3{0, -20, 0}, V3{25, 30, 0}, V3{-30, 10, 0}, V3{20, -5, 0}}) {
                ai::put(b, {5, 34, 0}, heading);
                bool fell{};
                const bool there = s.run(b, to(goal, 11), 12000, [&](const Body &q) { return fell = q.at.z < -.5f, fell || near(q.at, goal, 4); });
                check(there && !fell, ("turns round at the edge, heading " + std::to_string(int(heading)) + " for " + std::to_string(int(goal.x)) + ", " + std::to_string(int(goal.y))).c_str());
            }
        ai::put(b, {0, -20, 0}, 0);
        const ai::Other there{{0, 0, 0}, {}, 90, true, true};
        s.run(b, to({0, 0, 0}, 16), 4000, [](const Body &) { return false; }, {there});
        check(b.at.y < -2.5f || b.at.y > 2.5f, "cars do not drive through each other");
    }
    {   // Cars among walls 8 m apart, as in Pickup Race.
        Stage s;
        for (int x = -3; x <= 3; ++x) for (int y = -3; y <= 3; ++y) s.add(Kind::slab, {float(x) * 8, float(y) * 8, 0});
        for (const float y : {-2.f, 2.f, 6.f}) s.add(Kind::wall, {4, y, 1.6f}, 90);
        for (const float x : {2.f, -2.f, -6.f}) s.add(Kind::wall, {x, 8, 1.6f});
        s.up();
        const auto across = [&](const Body &q) {  // its tail on one side of a wall and its nose on the other
            const V3 nose = ai::wayOf(q.heading) * 1.5f, a = q.at + nose * -1.f, c = q.at + nose;
            return (a.x < 4) != (c.x < 4) && std::abs(q.at.y - 2) < 4 || (a.y < 8) != (c.y < 8) && std::abs(q.at.x + 2) < 4;
        };
        for (const float heading : {0.f, 45.f, -45.f, -90.f, 135.f, 180.f}) {
            Body b;
            b.car = true;
            ai::put(b, {1.5f, 5.5f, 0}, heading);
            bool through{};
            // Others press it into the corner for three seconds, then it may go.
            for (int t = 0; t < 60; ++t) {
                const bool one = t % 20 < 10;
                const ai::Other x{{b.at.x - (one ? 2.2f : .4f), b.at.y - (one ? .4f : 2.2f), 0}, {one ? 12.f : 2.f, one ? 2.f : 12.f, 0}, 60, true, true};
                s.run(b, to({1.5f, 5.5f, 0}, 9), 50, [](const Body &) { return false; }, {x});
                through = through || across(b);
            }
            check(!through, ("pushed, but not into a wall, heading " + std::to_string(int(heading))).c_str());
            check(s.run(b, to({-8, 0, 0}, 9), 9000, [&](const Body &q) { through = through || across(q); return near(q.at, {-8, 0}, 3); }) && !through,
                  ("and gets out of the corner, heading " + std::to_string(int(heading))).c_str());
        }
        Body b;
        b.car = true;
        for (const float heading : {0.f, 90.f, 160.f}) {
            ai::put(b, {4, 2, 1.6f}, heading);
            check(s.run(b, to({-8, 0, 0}, 9), 9000, [&](const Body &q) { return near(q.at, {-8, 0}, 3) && q.at.z < .1f; }), "down from the top of a wall");
        }
        ai::put(b, {4, 2, 0}, 90);  // a wall was built where it stood
        check(s.run(b, to({-8, 0, 0}, 9), 9000, [&](const Body &q) { return near(q.at, {-8, 0}, 3); }), "a wall through it does not hold it for good");
    }
    {   // what it costs: 48 bodies over the largest stage
        Stage s;
        for (int x = -11; x <= 12; ++x) for (int y = -11; y <= 12; ++y) if ((x * 7 + y * 13) % 9) s.add(Kind::tile, {float(x) * 4, float(y) * 4, 0});
        for (int i = 0; i < 40; ++i) s.add(Kind::block, {float(i % 8) * 10 - 35, float(i / 8) * 14 - 30, 2});
        s.up();
        std::vector<Body> all;
        for (int i = 0; all.size() < 48; ++i)
            if (const V3 at{float(i % 9) * 4 - 16, float(i / 9) * 4 - 16, 0}; s.ground.under(at) && !s.ground.wall(at)) all.push_back(stand(s, at));
        std::srand(1);
        std::vector<Wish> wish(all.size());
        std::vector<double> us;
        for (int t = 0; t < 400; ++t) {
            s.ms += 50;
            const auto from = std::chrono::steady_clock::now();
            s.look();
            bool may = true;
            for (std::size_t i = 0; i < all.size(); ++i) {
                if (t % 20 == int(i) % 20) wish[i] = to({float(std::rand() % 80 - 40), float(std::rand() % 80 - 40), 0});
                if (ai::walk(all[i], s.ground, wish[i], {}, false, s.ms, .05f, may ? &s.router : nullptr)) may = false;
            }
            us.push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - from).count());
        }
        std::sort(us.begin(), us.end());
        std::printf("48 bodies, %zu pieces: p50 %.0f us, p95 %.0f us, most %.0f us\n", s.model.pieces().size(), us[200], us[380], us.back());
        int fell = 0;
        for (const auto &b : all) fell += b.at.z < -1;
        check(fell == 0, "nobody walks into a hole by itself");
        if (fell) std::fprintf(stderr, "  %d fell\n", fell);
    }
    std::printf("arena-ai: %d failed\n", failed);
    return failed ? 1 : 0;
}
