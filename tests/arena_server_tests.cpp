// SixM Arcade: one arena on the server (server/arena.hpp), without a server: what it says, and what it makes of the places
// players' games report. A Game here hears the arena as a real one does.
#include "server/arena.hpp"
#include <chrono>
#include <iostream>
using namespace sixm::arena;
namespace w = sixm::arena::wire;
using What = Happened::What;

static int failed = 0;
#define check(ok)                                                                                                  \
    do {                                                                                                           \
        if (!(ok)) ++failed, std::cout << __FILE__ << ":" << __LINE__ << " " << #ok << "\n";                       \
    } while (0)

struct World {
    Arena arena;
    std::map<std::string, Seen> seen;
    std::map<std::string, StageModel> games;
    std::vector<Happened> all;
    std::vector<Arena::Out> said;
    std::int64_t now = 1000;

    explicit World(Setup s = {}) : arena(7, std::move(s)) {}
    void hear() {
        for (auto &o : arena.takeOut()) {
            // What is said has to survive the wire.
            const auto back = w::decode(w::frames({o.message}).at(0));
            check(back && back->size() == 1);
            for (auto &[who, g] : games) {
                if ((!o.to.empty() && o.to != who) || !arena.find(who)) continue;
                if (std::holds_alternative<w::Stage>(o.message)) g.clear();
                if (const auto *m = std::get_if<w::Pieces>(&back->front())) g.add(*m);
                if (const auto *m = std::get_if<w::Built>(&back->front())) check(g.built(*m));
                if (const auto *m = std::get_if<w::Change>(&back->front())) g.change(*m);
                if (const auto *m = std::get_if<w::Move>(&back->front())) g.move(*m);
            }
            said.push_back(std::move(o));
        }
        for (auto &h : arena.takeHappened()) all.push_back(std::move(h));
    }
    void step(std::int64_t ms = 50) {
        now += ms;
        arena.step(now, [&](const std::string &s) { return seen.contains(s) ? std::optional(seen[s]) : std::nullopt; });
        hear();
    }
    void stand(const std::string &s, V3 feet, float heading = 0, V3 velocity = {}, std::uint64_t car = 0) {
        auto &q = seen[s];
        const auto &f = arena.setup().frame;
        q.at = f.toWorld(feet), q.at.z += car ? 0 : bodyM, q.heading = w::worldHeading(f, heading), q.velocity = w::worldWay(f, velocity), q.car = car;
        ++q.sample;
    }
    void join(const std::string &s, V3 at, std::uint8_t team = 0) {
        seen[s].entity = std::stoull(s) * 10;
        games[s];
        arena.enter(s, seen[s].entity, {at, 0}, team, Colour::cyan, false, now);
        hear();
        arena.built(s, arena.stage().build());
        check(arena.arrived(s, arena.find(s)->serial).has_value());
        stand(s, at);
        step();
    }
    int count(What w, const std::string &s = {}) const {
        int n = 0;
        for (const auto &h : all) n += h.what == w && (s.empty() || h.session == s);
        return n;
    }
    template <class T> int told(const std::string &s) const {
        int n = 0;
        for (const auto &o : said) n += (o.to.empty() || o.to == s) && std::holds_alternative<T>(o.message);
        return n;
    }
};
static std::vector<Piece> grid(int n) {
    std::vector<Piece> out;
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            Piece p;
            p.id = std::uint16_t(y * n + x + 1), p.at = {float(x) * 4, float(y) * 4, 0};
            out.push_back(p);
        }
    return out;
}
static Setup high() {
    Setup s;
    s.frame = {{1200, -800, 400}, 37};
    s.killZ = -12;
    return s;
}

static void ready() {
    World t(high());
    check(t.arena.build(grid(5), false, t.now).empty());
    t.seen["1"].entity = 10, t.games["1"];
    t.arena.enter("1", 10, {{0, 0, 0}, 0}, 0, Colour::coral, true, t.now);
    t.hear();
    check(t.games["1"].pieces().size() == 25);
    t.stand("1", {300, 300, -90});  // still on their way: no fall
    for (int i = 0; i < 6; ++i) t.step(), ++t.seen["1"].sample;
    check(t.count(What::fell) == 0 && t.count(What::ready) == 0);
    t.arena.built("1", 1);
    t.step();
    check(t.count(What::ready) == 0);  // built, not there
    check(!t.arena.arrived("1", 99));
    check(t.arena.arrived("1", 1).has_value());
    t.step();
    check(t.count(What::ready) == 1 && !t.all.front().slow);
    t.step(20000);
    check(t.count(What::ready) == 1);
    // A game that never says a word: the match goes on without it, once.
    t.seen["2"].entity = 20, t.games["2"];
    t.arena.enter("2", 20, {{4, 0, 0}, 0}, 0, Colour::coral, false, t.now);
    t.step(14000);
    check(t.count(What::ready, "2") == 0);
    t.step(1500), t.step();
    check(t.count(What::ready, "2") == 1 && t.all.back().slow);
    // New pieces in place of the old: everybody is held, and says ready again.
    check(t.arena.build(grid(3), true, t.now).empty());
    t.hear();
    check(t.arena.find("1")->held(t.now) && t.arena.stage().pieces().size() == 9 && t.games["1"].pieces().size() == 9);
    t.arena.built("1", 2);
    t.step();
    check(t.count(What::ready, "1") == 2);
}

static void falls() {
    World t(high());
    check(t.arena.build(grid(5), false, t.now).empty());
    t.join("1", {0, 0, 0});
    check(t.count(What::step, "1") == 1 && t.all.back().piece == 1 && t.all.back().was == -1);
    t.stand("1", {4, 0, 0}), t.step();
    check(t.all.back().piece == 2 && t.all.back().was == 1);
    t.stand("1", {6.1f, 0, 0}), t.step();  // over the seam by a hand: still counts for the next one it is inside of
    check(t.all.back().piece == 3);
    t.stand("1", {8, 0, 1.4f}), t.step(), t.stand("1", {8, 4, 1.4f}), t.step();  // in the air: no step
    check(t.count(What::step) == 3);
    // One place under the line is a hiccup, two are a fall, and it is said once.
    t.stand("1", {8, 0, -13}), t.step();
    for (int i = 0; i < 20; ++i) t.step();  // their connection hangs: nothing new, nothing judged
    check(t.count(What::fell) == 0);
    t.stand("1", {8, 0, 0}), t.step(), t.stand("1", {8, 0, -13}), t.step();
    check(t.count(What::fell) == 0);
    t.stand("1", {8, 0, -15}), t.step(), t.stand("1", {8, 0, -18}), t.step(), t.stand("1", {8, 0, -22}), t.step();
    check(t.count(What::fell) == 1);
    // Put back: old places still on their way are no second fall.
    t.arena.place("1", {{0, 0, 0}, 90}, 500, t.now), t.hear();
    check(t.arena.find("1")->held(t.now + 499) && !t.arena.find("1")->held(t.now + 501));
    for (int i = 0; i < 10; ++i) t.stand("1", {8, 0, -30 - float(i)}), t.step();
    check(t.count(What::fell) == 1);
    t.arena.arrived("1", t.arena.find("1")->serial), t.stand("1", {0, 0, 0}), t.step();
    check(t.count(What::step) == 4);
    t.stand("1", {0, 0, -20}), t.step(), t.stand("1", {0, 0, -21}), t.step();
    check(t.count(What::fell) == 2);
}

static void pieces() {
    World t(high());
    check(!t.arena.build([] { auto g = grid(2); g[1].id = 1; return g; }(), false, t.now).empty());
    check(!t.arena.build([] { auto g = grid(2); g[1].at.x = 500; return g; }(), false, t.now).empty());
    check(!t.arena.build(grid(25), false, t.now).empty());  // 625
    check(t.arena.build(grid(24), false, t.now).empty());
    check(!t.arena.build([] { auto g = grid(6); for (auto &p : g) p.id += 1000; return g; }(), false, t.now).empty());
    check(t.arena.build(grid(24), false, t.now).empty());  // the same ones again: no more than before
    t.join("1", {0, 0, 0});
    check(!t.arena.set({false, {999}}, State::fall, {}, t.now).empty());
    check(t.arena.set({false, {1}}, State::warn, {}, t.now).empty());
    check(t.arena.set({false, {1}}, State::fall, {}, t.now + 900).empty());
    Motion m;
    m.type = Motion::Type::move, m.by = {0, 0, 700}, m.periodMs = 1000, m.from = t.now + 100;
    check(t.arena.move({false, {2}}, m).empty());
    m.from += 2000;
    check(!t.arena.move({false, {2}}, m).empty());  // up twice would leave the arena
    t.hear();
    // Somebody who comes in the middle of it sees the same as everybody.
    t.step(500);
    t.join("2", {8, 0, 0});
    for (const int ms : {100, 300, 600, 900}) {
        t.step(ms);
        for (const auto &[id, e] : t.arena.stage().pieces())
            for (auto &[who, g] : t.games) {
                g.advance(t.now);
                const auto *q = g.find(id);
                check(q && stateAt(*q, t.now) == stateAt(e.piece, t.now) && std::abs(poseAt(*q, t.now).at.z - poseAt(e.piece, t.now).at.z) < .01f);
            }
    }
    check(stateAt(*t.arena.stage().find(1), t.now) == State::fall);
    // What is falling is stood on no more.
    const int steps = t.count(What::step, "1");
    t.stand("1", {8, 0, 0}), t.step(), t.stand("1", {0, 0, 0}), t.step();
    check(t.count(What::step, "1") == steps + 1);
}

static void marks() {
    World t;
    std::vector<Mark> many(60);
    for (std::size_t i = 0; i < many.size(); ++i) many[i].id = std::uint16_t(i + 1);
    t.join("1", {0, 0, 0}), t.join("2", {4, 0, 0});
    check(t.arena.marks(many, "").empty());
    for (auto &m : many) m.id += 100;
    check(!t.arena.marks(many, "1").empty());
    many.resize(36);
    check(t.arena.marks(many, "1").empty() && t.arena.marks(many, "2").empty());  // each their own
    check(!t.arena.marks({Mark{999}}, "").empty());
    t.arena.unmark({true, {}}, "1");
    t.arena.unmark({true, {}}, "2");
    check(t.arena.marks({Mark{999}}, "").empty());

    // A mark that goes with a player: said to everybody, to whoever comes later, and gone with that player.
    const auto follows = [&](const std::string &to) {
        std::vector<w::Follow::One> all;
        t.hear();
        for (const auto &o : std::exchange(t.said, {}))
            if (const auto *f = std::get_if<w::Follow>(&o.message); f && (o.to.empty() || o.to == to)) all.insert(all.end(), f->marks.begin(), f->marks.end());
        return all;
    };
    (void)follows("1");
    check(!t.arena.marks({Mark{.id = 7}}, "", {{7, "9"}}).empty());
    check(t.arena.marks({Mark{.id = 7, .at = {0, 0, 2.2f}}}, "", {{7, "2"}}).empty());
    const w::Follow::One two{7, t.arena.find("2")->entity};
    check(follows("1") == std::vector{two});
    t.join("3", {8, 0, 0});
    check(follows("3") == std::vector{two});
    t.arena.leave("2", w::Why::left);
    t.hear();
    bool gone = false;
    for (const auto &o : std::exchange(t.said, {}))
        if (const auto *u = std::get_if<w::Unmark>(&o.message)) gone = o.to.empty() && u->which.ids == std::vector<std::uint16_t>{7};
    check(gone);
    t.join("4", {8, 4, 0});
    check(follows("4").empty());
}

static void hurting() {
    World t;
    t.join("1", {0, 0, 0}, 1), t.join("2", {4, 0, 0}, 1), t.join("3", {8, 0, 0}, 2);
    check(!t.arena.mayHurt("1", "3", t.now));
    w::Rules r;
    r.damage = w::Damage::teams;
    t.arena.rules(r);
    check(t.arena.mayHurt("1", "3", t.now) && !t.arena.mayHurt("1", "2", t.now) && !t.arena.mayHurt("1", "1", t.now) && !t.arena.mayHurt("1", "9", t.now));
    r.damage = w::Damage::all;
    t.arena.rules(r);
    check(t.arena.mayHurt("1", "2", t.now));
    t.arena.freeze("2", true);
    check(!t.arena.mayHurt("1", "2", t.now));
    t.arena.freeze("", false);
    check(t.arena.died("2", "1", "weapon", 0x123) && !t.arena.died("2", "1", "weapon", 0x123));
    check(!t.arena.mayHurt("1", "2", t.now) && !t.arena.mayHurt("2", "1", t.now));
    t.hear();
    check(t.count(What::died) == 1 && t.all.back().by == "1" && t.all.back().weapon == 0x123);
    t.stand("2", {4, 0, -500}), t.step(), t.stand("2", {4, 0, -500}), t.step();
    check(t.count(What::fell) == 0);  // the dead fall in peace
    t.arena.place("2", {{0, 0, 0}, 0}, std::nullopt, t.now);
    check(t.arena.find("2")->playing() && !t.arena.mayHurt("1", "2", t.now));  // not there yet
    t.arena.spectate("3", true, t.now);
    check(!t.arena.mayHurt("1", "3", t.now) && !t.arena.died("3", "", "fall", 0));
    t.arena.spectate("3", false, t.now);
    check(t.arena.find("3")->playing());
}

/// A game that goes on saying "I stand here" where nothing has been for long. Everything an honest player may do is none.
static void hovers() {
    const auto drop = [](World &t, int id, std::int64_t in = 0) { check(t.arena.set({false, {std::uint16_t(id)}}, State::fall, {}, t.now + in).empty()); };
    const auto stay = [](World &t, V3 at, int ticks, V3 by = {}) {
        for (int i = 0; i < ticks; ++i) t.stand("1", at + by * float(i)), t.step();
    };
    const auto fresh = [](World &t) {
        check(t.arena.build(grid(5), false, t.now).empty());
        t.join("1", {0, 0, 0});
    };
    {   // The plate falls and they stay where they were: not at once, but in the end.
        World t(high());
        fresh(t), drop(t, 1), drop(t, 2), drop(t, 6), drop(t, 7);
        stay(t, {0, 0, 0}, 80);
        check(t.count(What::fell) == 0);
        stay(t, {0, 0, 0}, 40);
        check(t.count(What::fell) == 1);
        stay(t, {0, 0, 0}, 200);
        check(t.count(What::fell) == 1);
        // Put onto a plate again, which falls too: the same from the start.
        t.arena.place("1", {{16, 16, 0}, 0}, std::nullopt, t.now), t.hear();
        t.arena.arrived("1", t.arena.find("1")->serial);
        stay(t, {16, 16, 0}, 200);
        check(t.count(What::fell) == 1);
        for (int id = 1; id <= 25; ++id) drop(t, id);
        stay(t, {16, 16, 0}, 80);
        check(t.count(What::fell) == 1);
        stay(t, {16, 16, 0}, 40);
        check(t.count(What::fell) == 2);
    }
    {   // High above it from the start is no way round it; pieces that are gone are the same as letting them fall.
        World t(high());
        fresh(t), stay(t, {0, 0, 6}, 200);
        check(t.count(What::fell) == 0);
        check(t.arena.set({true, {}}, State::gone, {}, t.now).empty());
        stay(t, {0, 0, 6}, 120);
        check(t.count(What::fell) == 1);
    }
    {   // A connection that comes and goes: what it hides is not held against them, nor is the moment after.
        World t(high());
        fresh(t);
        for (int id = 1; id <= 25; ++id) drop(t, id);
        for (int k = 0; k < 20; ++k) stay(t, {0, 0, 0}, 60), t.step(700);
        check(t.count(What::fell) == 0);
        for (int i = 0; i < 100; ++i) t.step();  // nothing new for five seconds
        check(t.count(What::fell) == 0);
    }
    {   // Falling is judged by the line alone, however far down it is; so is a throw up and down again.
        Setup s = high();
        s.killZ = -300;
        World t(s);
        fresh(t);
        for (int id = 1; id <= 25; ++id) drop(t, id);
        for (int i = 0; i < 140; ++i) t.stand("1", {0, 0, -.5f * 9.81f * std::min(i * .05f, 3.f) * std::min(i * .05f, 3.f) - std::max(0.f, i * .05f - 3.f) * 29}), t.step();
        check(t.count(What::fell) == 0);
        World u(high());
        fresh(u), u.arena.push("1", {0, 6, 25}, 900), u.hear();
        for (int id = 1; id <= 25; ++id) drop(u, id);
        for (int i = 0; i < 104; ++i) u.stand("1", {0, 0, 25 * i * .05f - .5f * 9.81f * i * .05f * i * .05f}), u.step();
        check(u.count(What::fell) == 0);
    }
    {   // On a moving piece, at its edge, and where it was for a slow game; held in place; watching.
        World t(high());
        Piece p;
        p.id = 1, p.motion = {Motion::Type::slide, {20, 0, 0}, {}, 0, 8000, t.now};
        check(t.arena.build({p}, false, t.now).empty());
        t.join("1", {0, 0, 0});
        for (int i = 0; i < 400; ++i) {
            const auto q = poseAt(*t.arena.stage().find(1), t.now - 250);
            t.stand("1", q.at + V3{2.2f, -2.2f, 0}), t.step();
        }
        check(t.count(What::fell) == 0);
        World u(high());
        fresh(u), u.arena.freeze("1", true);
        for (int id = 1; id <= 25; ++id) drop(u, id);
        stay(u, {0, 0, 0}, 300);
        check(u.count(What::fell) == 0);
    }
    {   // Beside a piece that still stands is where the server knows least: real ground, a car's roof. Left alone.
        World t(high());
        fresh(t), stay(t, {-9, 0, 0}, 300);
        check(t.count(What::fell) == 0);
        // And no line, no falls.
        Setup s = high();
        s.killZ = -maxReach;
        World u(s);
        fresh(u);
        for (int id = 1; id <= 25; ++id) drop(u, id);
        stay(u, {0, 0, 0}, 300);
        check(u.count(What::fell) == 0);
    }
}

static void shoves() {
    World t(high());
    t.join("1", {0, 0, 0}), t.join("2", {0, 2, 0}), t.join("3", {0, -2, 0});
    const auto north = [&] { return w::worldHeading(t.arena.setup().frame, 0); };
    t.arena.shove("1", 0, north(), t.now), t.hear();
    check(t.count(What::shoved) == 0);  // off unless the rules say so
    w::Rules r;
    r.shove = true;
    t.arena.rules(r);
    t.arena.shove("1", 0, north(), t.now), t.hear();
    check(t.count(What::shoved, "2") == 1 && t.all.back().by == "1");
    const w::Push *push{};
    for (const auto &o : t.said)
        if (const auto *p = std::get_if<w::Push>(&o.message)) push = p;
    check(push && push->entity == 20 && push->by == 10 && push->speed.y > 7 && std::abs(push->speed.x) < .1f && push->speed.z > 2);
    t.arena.shove("1", 0, north(), t.now + 100), t.hear();
    check(t.count(What::shoved) == 1);  // too soon
    t.now += 1000;
    t.stand("2", {0, 3.5f, 0}), t.step();
    t.arena.shove("1", 0, north(), t.now), t.hear();
    check(t.count(What::shoved) == 1);  // out of reach
    t.now += 1000;
    t.arena.shove("1", 20, north(), t.now), t.hear();
    check(t.count(What::shoved) == 2);  // their game saw them there
    t.now += 1000;
    t.arena.shove("1", 30, north(), t.now), t.hear();
    check(t.count(What::shoved) == 2);  // nobody shoves backwards
    t.now += 1000;
    const auto turned = [&](float by) { return w::worldHeading(t.arena.setup().frame, by); };
    t.arena.shove("1", 30, turned(180), t.now), t.hear();
    check(t.count(What::shoved) == 2);  // nor by saying they look there: the server sees them face north
    t.now += 1000;
    t.stand("2", {1.4f, 1.4f, 0}), t.step();
    t.arena.shove("1", 20, turned(50), t.now), t.hear();
    push = {};
    for (const auto &o : t.said)
        if (const auto *p = std::get_if<w::Push>(&o.message)) push = p;
    check(t.count(What::shoved) == 3 && push->speed.x > 5);  // turned a little further than the server knows
}

static void cars() {
    World t(high());
    t.join("1", {0, 0, 0}), t.join("2", {0, 40, 0});
    t.arena.car("1", 101, t.now), t.arena.car("2", 202, t.now);
    for (int i = 0; i < 50; ++i) {  // 1 drives into 2, which stands across its way
        t.stand("1", {0, float(i), .5f}, 0, {0, 20, 0}, 101), t.stand("2", {0, 40, .5f}, 90, {}, 202);
        t.step();
        if (t.count(What::carHit)) break;
    }
    check(t.count(What::carHit, "2") == 1 && t.all.back().by == "1" && t.all.back().amount > 15 && t.all.back().amount < 25);
    t.step();
    check(t.count(What::carHit) == 1);
    // Side by side at speed is no crash.
    t.now += 5000;
    for (int i = 0; i < 60; ++i) t.stand("1", {0, float(i), .5f}, 0, {0, 20, 0}, 101), t.stand("2", {3, float(i) * .5f + 10, .5f}, 0, {0, 10, 0}, 202), t.step();
    check(t.count(What::carHit) == 1);
    // A game that says it hit something far away is not heard.
    t.arena.ran("1", 20, 30, t.now), t.hear();
    check(t.count(What::carHit) == 1);
    // Nor does it reach further by saying it was fast: 8 m/s for the server, two metres short of the other car.
    t.now += 5000;
    for (int i = 0; i < 20; ++i) t.stand("1", {0, i * .4f, .5f}, 0, {0, 8, 0}, 101), t.stand("2", {0, 17.4f, .5f}, 0, {}, 202), t.step();
    t.arena.ran("1", 20, 30, t.now), t.hear();
    check(t.count(What::carHit) == 1);
    t.stand("2", {0, 16.2f, .5f}, 0, {}, 202), t.step(), t.arena.ran("1", 20, 8, t.now), t.hear();
    check(t.count(What::carHit) == 2);
    // Out of their car: said once, after a moment.
    t.stand("1", {0, 0, 0}), t.step(), t.step(1000);
    check(t.count(What::carLost) == 0);
    t.step(1000), t.step(1000);
    check(t.count(What::carLost, "1") == 1);
}

static void trails() {
    World t(high());
    t.join("1", {0, 0, 0}), t.join("2", {40, 20, 0});
    t.arena.car("1", 101, t.now), t.arena.car("2", 202, t.now);
    t.arena.trail("1", true, Colour::cyan, 30, 1.2f), t.hear();
    for (int i = 0; i <= 40; ++i) t.stand("1", {0, float(i), .5f}, 0, {0, 20, 0}, 101), t.stand("2", {40, 20, .5f}, 270, {}, 202), t.step();
    check(t.arena.find("1")->posts.size() > 15 && t.arena.find("1")->posts.size() < 26);
    check(t.count(What::cut) == 0);
    for (int i = 0; i <= 60 && !t.count(What::cut); ++i) t.stand("2", {40 - float(i), 20, .5f}, 270, {-20, 0, 0}, 202), t.step();
    check(t.count(What::cut, "2") == 1 && t.all.back().by == "1");
    // Over it, or where it has gone out already: nothing.
    t.now += 3000;
    t.stand("2", {60, 60, 6}, 270, {}, 202), t.step(), t.stand("2", {10, 20, 6}, 270, {}, 202), t.step();
    for (int i = 0; i < 20; ++i) t.stand("2", {10 - float(i), 20, 6}, 270, {}, 202), t.step();
    for (int i = 0; i < 5; ++i) t.stand("2", {-10, 20 - float(i) * 4, .5f}, 0, {}, 202), t.step();
    for (int i = 0; i < 20; ++i) t.stand("2", {-10 + float(i), 4, .5f}, 90, {}, 202), t.step();
    check(t.count(What::cut) == 1);
    // A jump on the wire crosses nothing.
    t.stand("2", {30, 20, .5f}, 90, {}, 202), t.step(), t.stand("2", {-30, 20, .5f}, 90, {}, 202), t.step();
    check(t.count(What::cut) == 1);
    // Somebody who comes later is told of the wall; one who goes takes theirs along.
    t.join("3", {80, 0, 0});
    check(t.told<w::Trail>("3") == 2);
    check(t.arena.leave("1", w::Why::quit) && !t.arena.leave("1", w::Why::quit));
    t.hear();
    check(t.count(What::left, "1") == 1 && t.all.back().text == "quit");
}

static void hud() {
    World t;
    t.join("1", {0, 0, 0});
    w::Hud h;
    h.top.set({{"Round", "1 / 3"}}), h.banner.set({"Go", "", Colour::cyan, w::Tone::good, 1000});
    t.arena.hud("", h);
    h = {};
    h.goal.set({"Get away", "", .5f});
    t.arena.hud("", h), t.hear();
    t.said.clear();
    t.join("2", {4, 0, 0});
    const w::Hud *got{};
    for (const auto &o : t.said)
        if (const auto *m = std::get_if<w::Hud>(&o.message); m && o.to == "2") got = m;
    check(got && got->top && got->goal && !got->banner);
}

/// Four arenas of sixteen on 600 pieces, half of them moving: what a tick costs.
static void cost() {
    std::vector<World> all;
    for (int k = 0; k < 4; ++k) {
        auto &t = all.emplace_back(high());
        check(t.arena.build(grid(24), false, t.now).empty());
        Motion m;
        m.type = Motion::Type::slide, m.by = {0, 0, 1}, m.periodMs = 4000, m.from = t.now;
        w::Which half;
        for (int i = 1; i <= 288; ++i) half.ids.push_back(std::uint16_t(i));
        check(t.arena.move(half, m).empty());
        for (int i = 1; i <= 16; ++i) t.join(std::to_string(i), {float(i) * 4, float(i) * 4, 0});
    }
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 100; ++i)
        for (auto &t : all) {
            for (int p = 1; p <= 16; ++p) t.stand(std::to_string(p), {float((p * 7 + i) % 90), float((p * 13 + i / 2) % 90), 0});
            t.step();
        }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / 100;
    std::cout << "a tick of four arenas with 16 players on 576 pieces: " << ms << " ms\n";
    check(ms < 8);
}

int main() {
    ready(), falls(), hovers(), pieces(), marks(), hurting(), shoves(), cars(), trails(), hud(), cost();
    std::cout << (failed ? "FAILED " + std::to_string(failed) : std::string("passed all")) << "\n";
    return failed ? 1 : 0;
}
