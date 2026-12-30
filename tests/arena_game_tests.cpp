// The game's side of an arena without a game: the link between client and module, the stage as objects, the player on every
// way in and out, weapons, trail (adapters/larp/arena_*.hpp, client/arena_link.hpp).
#include "adapters/larp/arena_test_scene.hpp"
#include "adapters/larp/arena_match.hpp"
#include "adapters/larp/arena_draw.hpp"
#include "adapters/larp/arena_arms.hpp"
#include "adapters/larp/arena_player.hpp"
#include "adapters/larp/arena_records.hpp"
#include "adapters/larp/arena_stands.hpp"
#include "adapters/larp/arena_trail.hpp"
#include "client/arena_link.hpp"
#include <cstdio>
#include <set>
using namespace sixm;
using namespace sixm::larp;
using arena::Kind;
using arena::State;
using arena::V3;
namespace wire = arena::wire;
static int failed = 0;
static void check(bool ok, const char *what) { if (!ok) ++failed, std::fprintf(stderr, "failed: %s\n", what); }
static bool nearly(float a, float b, float e = .01f) { return std::abs(a - b) <= e; }
static bool nearly(V3 a, V3 b, float e = .01f) { return nearly(a.x, b.x, e) && nearly(a.y, b.y, e) && nearly(a.z, b.z, e); }

// ---- the kit: what the models' own collision covers (read from the game's files on 12-25) ----
struct Box { V3 lo, hi; };
static Box solidOf(std::string_view model) {
    if (model == arenakit::panel) return {{-.155f, -2.03f, 0}, {.155f, 2.13f, 4.005f}};
    if (model == arenakit::longPanel) return {{-.155f, -3.93f, 0}, {.155f, 4.02f, 4.005f}};
    if (model == arenakit::mast) return {{-6, -.42f, -.42f}, {6, .42f, .42f}};
    if (model == arenakit::column) return {{-.5f, -.5f, 0}, {.5f, .5f, 3.3f}};
    if (model == arenakit::box) return {{-1, -1, 0}, {1, 1, 2.15f}};
    return {};
}
static void kit() {
    for (std::size_t k = 0; k < arena::shapes.size(); ++k) {
        const auto kind = Kind(k);
        const auto size = arena::shapes[k].size;
        const auto parts = arenaParts(kind);
        check(!parts.empty(), "kit: every kind has parts");
        V3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
        // A point every quarter metre of the top face has something solid right under it, at its height.
        int holes = 0;
        float worst = 0;
        std::vector<ArenaAxes> at;
        for (const auto &p : parts) at.push_back({house::axesOf(p.pitch, p.roll, p.yaw), p.at});
        for (float x = -size.x / 2 + .1f; x <= size.x / 2 - .1f; x += .25f)
            for (float y = -size.y / 2 + .1f; y <= size.y / 2 - .1f; y += .25f) {
                float top = -1e9f;
                for (std::size_t i = 0; i < parts.size(); ++i) {
                    if (!parts[i].solid) continue;
                    const auto b = solidOf(parts[i].model);
                    for (float z = .1f; z >= -.4f; z -= .005f) {
                        const auto m = at[i].in({x, y, z});
                        if (m.x < b.lo.x - 1e-3f || m.y < b.lo.y - 1e-3f || m.z < b.lo.z - 1e-3f || m.x > b.hi.x + 1e-3f || m.y > b.hi.y + 1e-3f || m.z > b.hi.z + 1e-3f) continue;
                        top = std::max(top, z);
                        break;
                    }
                }
                if (top < -.3f) ++holes;
                else worst = std::max(worst, std::abs(top));
            }
        for (std::size_t i = 0; i < parts.size(); ++i) {
            const auto b = solidOf(parts[i].model);
            if (!parts[i].solid) continue;
            for (int c = 0; c < 8; ++c) {
                const auto w = at[i].out({c & 1 ? b.hi.x : b.lo.x, c & 2 ? b.hi.y : b.lo.y, c & 4 ? b.hi.z : b.lo.z});
                lo = {std::min(lo.x, w.x), std::min(lo.y, w.y), std::min(lo.z, w.z)}, hi = {std::max(hi.x, w.x), std::max(hi.y, w.y), std::max(hi.z, w.z)};
            }
        }
        const std::string name(arena::shapes[k].name);
        if (holes || worst > .05f) std::fprintf(stderr, "  %s: %d holes, top off by %.3f\n", name.c_str(), holes, worst);
        check(!holes && worst <= .05f, "kit: the top face is whole and at its height");
        const bool wide = hi.x - lo.x > size.x + .45f || hi.y - lo.y > size.y + .45f;
        if (wide) std::fprintf(stderr, "  %s: %.2f x %.2f\n", name.c_str(), hi.x - lo.x, hi.y - lo.y);
        check(!wide, "kit: nothing solid sticks out far");
    }
    // A leaning, turned piece in a turned stage: its parts lean along.
    const arena::Frame f{{1000, 2000, 300}, 37};
    arena::Pose q{{10, 5, 2}, 20, 12, -7};
    const auto axes = ArenaAxes::of(f, q);
    check(nearly(axes.in(axes.out({1, 2, 3})), {1, 2, 3}, .002f), "axes: there and back");
    const auto spot = arenaSpot(axes, arenakit::tile[0]);
    const ArenaAxes part{house::axesOf(spot.pitch, spot.roll, spot.yaw), spot.at};
    check(nearly(part.out({.155f, .05f, 2.0025f}), axes.out({0, 0, 0}), .01f), "parts: the panel's face is the piece's top, leaning");
    // The lean is the one the server reckons with.
    arena::Piece p{.id = 1, .kind = Kind::floor, .at = q.at, .yaw = 0, .pitch = 12, .roll = -7};
    const auto flat = ArenaAxes::of({}, arena::poseAt(p, 0));
    for (const V3 c : {V3{6, 6, 0}, V3{-6, 6, 0}, V3{6, -6, 0}, V3{0, 0, 0}}) check(arena::standsOn(p, flat.out(c), 0, .5f, .05f), "lean: the object's top is where the server stands somebody");
}

// ---- the stage ----
struct World {
    using Object = int;
    struct Thing { std::string model; ArenaSpot at; bool solid{}, shown{}; };
    std::map<int, Thing> things;
    std::set<std::string> missing;
    int next{}, made{}, places{};
    ArenaMade create(const char *model, const ArenaSpot &at, Object &o) {
        if (missing.contains(model)) return ArenaMade::missing;
        o = ++next, ++made, things[o] = {model, at};
        return ArenaMade::yes;
    }
    void place(Object o, const ArenaSpot &s) { ++places; if (things.contains(o)) things[o].at = s; }
    void solid(Object o, bool on) { if (things.contains(o)) things[o].solid = on; }
    void show(Object o, bool on) { if (things.contains(o)) things[o].shown = on; }
    void erase(Object o) { things.erase(o); }
    bool there(Object o) { return things.contains(o); }
    int solids() const { int n = 0; for (auto &[i, t] : things) n += t.solid; return n; }
    int seen() const { int n = 0; for (auto &[i, t] : things) n += t.shown; return n; }
};
static bool never() { return false; }
static wire::Built build(arena::StageModel &m, std::uint32_t id, std::vector<arena::Piece> list, bool replace, std::uint16_t total) {
    m.add({7, id, std::move(list)});
    const wire::Built b{7, id, total, replace};
    check(m.built(b), "stage: built");
    return b;
}
static void stage() {
    World w;
    arena::StageModel m;
    ArenaStands<World> s;
    const arena::Frame f{{100, 100, 500}, 90};
    std::vector<arena::Piece> list;
    for (int i = 0; i < 25; ++i) list.push_back({.id = std::uint16_t(i + 1), .kind = Kind::tile, .at = {float(i % 5) * 4, float(i / 5) * 4, 0}});
    build(m, 1, list, false, 25);
    s.frame(m, f, 1000, w, 6, never);
    check(w.made == 6 && !s.standing() && !w.solids() && !w.seen(), "stage: a few a frame, nothing solid or seen yet");
    for (int i = 0; i < 5; ++i) s.frame(m, f, 1016, w, 6, never);
    check(w.made == 25 && s.standing() && s.build() == 1 && w.solids() == 25 && w.seen() == 25, "stage: whole and solid in one go");
    const int still = w.places;
    s.frame(m, f, 1100, w, 6, never);
    check(w.places == still, "stage: what stands still is not touched");
    const V3 feet = f.toWorld({4, 4, .02f});
    check(s.under(m, f, feet, 1100) == 7, "stage: the piece under the feet");
    check(!s.under(m, f, f.toWorld({4, 4, 3}), 1100), "stage: nobody in the air stands on one");
    // Warn, crack, then a fall at its exact moment.
    m.change({7, {false, {7}}, State::warn, {}, 1200});
    m.change({7, {false, {7}}, State::fall, {}, 2000});
    s.frame(m, f, 1199, w, 6, never);
    check(s.stands().at(7).phase.state == State::normal, "states: not before the time");
    s.frame(m, f, 1999, w, 6, never);
    check(s.stands().at(7).phase.state == State::warn && w.solids() == 25, "states: a warned piece carries");
    s.frame(m, f, 2000, w, 6, never);
    check(w.solids() == 24 && w.seen() == 25 && !s.under(m, f, feet, 2000), "states: from its time a falling piece carries nobody");
    s.frame(m, f, 3000, w, 6, never);
    check(nearly(s.stands().at(7).phase.pose.at.z, -7, .05f), "states: it falls");
    s.frame(m, f, 3600, w, 6, never);
    check(w.seen() == 24, "states: and is gone");
    m.change({7, {false, {7}}, State::normal, {}, 4000});
    s.frame(m, f, 4000, w, 6, never);
    check(w.solids() == 25 && w.seen() == 25 && w.made == 25 && nearly(s.stands().at(7).phase.pose.at.z, 0), "states: back at its place, the same object");
    // Riding: a slide carries, a turn carries round.
    m.move({7, {false, {7}}, {.type = arena::Motion::Type::slide, .by = {10, 0, 0}, .periodMs = 4000, .from = 5000}});
    s.frame(m, f, 5000, w, 6, never);
    s.frame(m, f, 5500, w, 6, never);
    const V3 on = s.carried(7, feet);
    check(nearly(f.toStage(on).x - 4, 10 * (.5f - .5f * std::cos(std::numbers::pi_v<float> / 4)), .01f) && nearly(f.toStage(on).y, 4), "riding: along with a slide");
    check(nearly(s.carried(8, feet), feet), "riding: a piece that stands still carries nobody anywhere");
    // An object the game took is made again.
    w.things.erase(w.things.begin());
    for (int i = 0; i < 12; ++i) s.frame(m, f, 5600 + i, w, 6, never);
    check(s.lost() == 1 && w.things.size() == 25 && w.solids() == 25, "stage: an object the game took away comes again");
    // The next round: what is the same stays, the old pieces lend their objects.
    const int made = w.made;
    std::vector<arena::Piece> other;
    for (int i = 0; i < 20; ++i) other.push_back({.id = std::uint16_t(i + 15), .kind = Kind::tile, .at = {float(i) * 4, 0, 5}});
    other.push_back({.id = 99, .kind = Kind::slab, .at = {0, 20, 0}});
    build(m, 2, other, true, 21);
    s.frame(m, f, 6000, w, 6, never);
    check(w.made == made + 2 && s.standing() && s.build() == 2, "replace: the objects are used again");
    s.frame(m, f, 6010, w, 6, never);
    check(w.things.size() == 22 && w.solids() == 22 && w.seen() == 22, "replace: nothing of the old stage stays");
    // Pieces added while others are played on: nothing blinks.
    build(m, 3, {{.id = 200, .kind = Kind::floor, .at = {40, 40, 0}}}, false, 22);
    s.frame(m, f, 6100, w, 3, never);
    check(!s.standing() && w.solids() == 22, "add: the stage before stays solid meanwhile");
    for (int i = 0; i < 3; ++i) s.frame(m, f, 6120, w, 3, never);
    check(s.standing() && w.solids() == 30, "add: then the new ones");
    m.clear(), s.clear();
    for (int i = 0; i < 40; ++i) s.sweep(w, 6);
    check(w.things.empty() && !s.objects() && !s.left(), "end: every object is gone");
    // Without a model the stage never says it stands.
    w.missing.insert(arenakit::mast);
    build(m, 1, {{.id = 1, .kind = Kind::beam}, {.id = 2, .kind = Kind::tile}}, false, 2);
    for (int i = 0; i < 9; ++i) s.frame(m, f, 10, w, 6, never);
    check(!s.standing() && s.failed() && std::string_view(s.failed()) == arenakit::mast && !w.solids(), "missing: never ready, and it says why");
    check(s.cannot() == 1 && !s.cannot(), "missing: the server is told once");
    build(m, 2, {{.id = 3, .kind = Kind::beam}}, true, 1);
    s.frame(m, f, 20, w, 6, never), s.frame(m, f, 30, w, 6, never);
    check(s.cannot() == 2 && !s.cannot(), "missing: and once for the next build");
    m.clear(), s.clear();
    check(!s.cannot(), "missing: nothing to say when it is over");
    // The most a stage can be: 600 floors do not fit, 600 slabs do.
    World big;
    arena::StageModel many;
    ArenaStands<World> all;
    std::vector<arena::Piece> slabs;
    for (int i = 0; i < 600; ++i) slabs.push_back({.id = std::uint16_t(i + 1), .kind = Kind::slab, .at = {float(i % 25) * 8, float(i / 25) * 8, 0}});
    build(many, 1, slabs, false, 600);
    int frames = 0;
    while (!all.standing() && frames < 1000) all.frame(many, f, 0, big, 6, never), ++frames;
    check(all.standing() && frames <= 201 && big.things.size() == 1200, "600 slabs stand after 200 frames");
}
static void touch() {
    // A beam round the middle, 90 degrees a second: at 5 m it is as fast as somebody runs, near the middle it only pushes.
    arena::Piece p{.id = 1, .kind = Kind::beam, .at = {0, 0, 1}};
    p.motion = {.type = arena::Motion::Type::spin, .rate = 90, .from = 0};
    const auto a = ArenaAxes::of({}, arena::poseAt(p, 1000)), b = ArenaAxes::of({}, arena::poseAt(p, 1010));
    const auto hit = arenaTouch(p.kind, a, b, {-.2f, 5, 0}, .01f);
    check(hit && nearly(std::hypot(hit->speed.x, hit->speed.y), 5 * 1.5708f, .4f) && hit->speed.x < 0, "touch: a beam's speed where it meets somebody");
    check(hit && hit->speed.x * arenaKnock(*hit).x > 0 && arenaKnock(*hit).z > 1, "touch: they fly the way it goes, and up");
    const auto slow = arenaTouch(p.kind, a, b, {-.2f, 1, 0}, .01f);
    check(slow && std::hypot(slow->speed.x, slow->speed.y) < arenaKnockFrom, "touch: near the middle it only pushes");
    check(!arenaTouch(p.kind, a, b, {-2, 5, 0}, .01f), "touch: beside it nothing happens");
    check(!arenaTouch(p.kind, a, b, {-.2f, 5, 1.02f}, .01f), "touch: whoever jumped over it, or stands on it, is not hit");
    check(!arenaTouch(p.kind, a, b, {-.2f, 5, -3}, .01f), "touch: nor somebody under it");
    const auto wall = ArenaAxes::of({}, {{0, 0, 4}, 0, 0, 0}), wallNow = ArenaAxes::of({}, {{0, .05f, 4}, 0, 0, 0});
    const auto w = arenaTouch(Kind::wall, wall, wallNow, {1, .5f, 0}, .01f);
    check(w && nearly(w->speed.y, 5, .05f) && w->out.y > 0 && nearly(w->out.x, 0), "touch: a wall pushes to its own side");
}

// ---- the player ----
struct Body {
    V3 at{10, 20, 30};
    float h{45};
    bool here{true}, isDead{}, held{}, loaded{true}, away{}, stuck{};
    int puts{}, revived{};
    std::optional<V3> look;
    bool there() { return here; }
    bool dead() { return isDead; }
    void revive() { isDead = false, ++revived; }
    V3 feet() { return at; }
    float heading() { return h; }
    bool put(V3 p, float heading) { ++puts; if (!stuck) at = p, h = heading; return true; }
    void hold(bool on) { held = on; }
    bool ground() { return loaded; }
    void focus(const V3 *p) { look = p ? std::optional(*p) : std::nullopt; }
    void watch(bool on) { away = on; }
};
struct Play {
    ArenaPlayer p;
    Body b;
    std::uint64_t now{1000};
    std::int64_t ms{50000};
    bool standing{true};
    std::vector<std::uint32_t> at;
    void run(int frames, int step = 100) {
        for (int i = 0; i < frames; ++i) now += step, ms += step, p.step(now, true, ms, standing, b, [&](std::uint32_t s) { at.push_back(s); });
    }
    void enter(std::int64_t until = 0) {
        wire::Stage s;
        s.arena = 7, s.frame = {{500, 500, 800}, 0};
        p.stage(s);
        p.place({.arena = 7, .serial = 3, .enter = true, .at = {4, 4, 0}, .heading = 90, .frozenUntil = until}, now, b);
    }
    bool out() const { return !b.held && !b.away && !b.look && !p.busy() && nearly(b.at, {10, 20, 30}); }
};
static void player() {
    {
        Play g;
        g.standing = false;
        g.enter();
        g.run(5);
        check(g.b.held && !g.b.puts && g.at.empty() && g.b.look && nearly(*g.b.look, {504, 504, 800}), "enter: held where they are until the stage stands");
        g.standing = true;
        g.run(3);
        check(g.b.puts == 1 && nearly(g.b.at, {504, 504, 800}) && nearly(g.b.h, 90) && g.at == std::vector<std::uint32_t>{3}, "enter: then there, and the server hears it once");
        check(!g.b.held && g.p.playing() && !g.b.look, "enter: and free");
        g.p.leave({7, wire::Why::left, {11, 21, 31}, 180}, g.now);
        g.b.loaded = false;
        g.run(5);
        check(nearly(g.b.at, {11, 21, 31}) && g.b.held, "leave: back in the world, held until the ground is there");
        g.b.loaded = true;
        g.run(2);
        check(!g.b.held && !g.p.busy(), "leave: then free");
    }
    {
        Play g;
        g.standing = false;
        g.enter();
        g.run(60);
        check(g.b.puts == 1 && g.at.empty() && g.b.held, "enter: a stage that does not come from afar is waited for at its place, held");
        g.standing = true;
        g.run(3);
        check(g.at.size() == 1 && !g.b.held, "enter: and goes on when it stands");
    }
    {
        Play g;
        g.enter(51000);
        g.run(8);
        check(g.b.held && g.p.playing(), "frozen: until the arena clock says so");
        g.run(4);
        check(!g.b.held, "frozen: free at that moment without a word of the server");
        g.p.freeze({7, true});
        g.run(300);
        check(g.b.held, "frozen: until told");
        g.p.freeze({6, false}), g.run(1);
        check(g.b.held, "frozen: another arena's word does not count");
        g.p.freeze({7, false}), g.run(1);
        check(!g.b.held, "frozen: free");
        g.b.isDead = true;
        g.run(3);
        check(g.b.isDead, "dead: nothing happens by itself");
        g.p.place({.arena = 7, .serial = 9, .at = {0, 0, 0}}, g.now, g.b);
        g.run(3);
        check(!g.b.isDead && g.b.revived == 1 && g.at.back() == 9, "dead: a place brings them back");
        g.p.spectate({7, true}), g.run(1);
        check(g.b.away && g.b.held && !g.p.playing(), "watching: out of the game");
        g.p.place({.arena = 7, .serial = 10, .at = {0, 0, 0}}, g.now, g.b), g.run(3);
        check(!g.b.away && !g.b.held, "watching: a place ends it");
        g.standing = false;
        g.p.built({7, 2, 5, true}), g.run(2);
        check(g.b.held, "replace: held while the next stage is built");
        g.standing = true, g.run(1);
        check(!g.b.held, "replace: free when it stands");
        g.standing = false;
        g.p.built({7, 3, 5, false}), g.run(2);
        check(!g.b.held, "add: nobody is held");
    }
    // Every way out, from every state: free, seen, back where they were.
    for (int how = 0; how < 3; ++how)
        for (int state = 0; state < 7; ++state) {
            Play g;
            g.enter(state == 2 ? wire::untilTold : 0);
            if (state == 0) g.standing = false;
            if (state != 1) g.run(4);
            if (state == 3) g.p.spectate({7, true}), g.run(2);
            if (state == 4) g.b.isDead = true, g.run(2);
            if (state == 5) g.p.place({.arena = 7, .serial = 4, .at = {9, 9, 0}, .frozenUntil = wire::untilTold}, g.now, g.b), g.standing = false, g.run(1);
            if (state == 6) g.p.spectate({7, true}), g.b.isDead = true, g.run(1);
            if (how == 0) g.p.leave({7, wire::Why::closed, {10, 20, 30}, 45}, g.now);
            if (how == 1) g.p.lost(g.now);
            if (how == 2) g.b.here = false, g.run(3), g.p.lost(g.now), g.b.here = true;  // while the body was gone
            g.standing = false;
            g.run(12);
            if (!g.out() || g.b.isDead) std::fprintf(stderr, "  way out %d from state %d\n", how, state);
            check(g.out() && !g.b.isDead, "out: free and home, whatever they were doing");
        }
    {
        Play g;
        g.enter(), g.run(4);
        g.p.lost(g.now, false);
        g.run(2);
        check(!g.b.held && !g.p.busy() && nearly(g.b.at, {504, 504, 800}), "out: somebody else places them, only let go");
        Play h;
        h.enter(), h.run(4);
        h.p.lost(h.now), h.b.stuck = true, h.b.loaded = false;
        h.run(200);
        check(h.b.held, "out: a slow disk: held while there is no ground, 20 s and longer");
        h.run(120);
        check(!h.b.held && !h.p.busy(), "out: never held for ever");
        Play stuck;
        stuck.enter(), stuck.run(4);
        stuck.p.lost(stuck.now), stuck.b.stuck = true;
        stuck.run(110);
        check(!stuck.b.held && !stuck.p.busy(), "out: with ground under them 10 s are enough");
        Play gone;  // no character for a minute: the wait for the ground starts when there is one
        gone.enter(), gone.run(4);
        gone.b.here = false, gone.p.lost(gone.now), gone.run(600);
        gone.b.here = true, gone.b.loaded = false, gone.run(5);
        check(gone.b.held && nearly(gone.b.at, {10, 20, 30}), "out: a character that was gone is held until its ground is there");
        gone.b.loaded = true, gone.run(2);
        check(gone.out(), "out: and free then");
        Play none;  // the server's place comes while there is no character
        none.b.here = false, none.b.at = {};
        none.enter(), none.run(3);
        none.b.here = true, none.b.at = {10, 20, 30}, none.run(4);
        check(nearly(none.b.at, {504, 504, 800}), "enter: without a character: there as soon as there is one");
        none.p.lost(none.now), none.run(12);
        check(none.out(), "enter: home is where the character came to be, not 0, 0, 0");
        Play never;
        never.b.here = false, never.b.at = {};
        never.enter(), never.run(3), never.p.lost(never.now), never.run(2);
        never.b.here = true, never.b.at = {10, 20, 30}, never.run(12);
        check(never.out() && !never.b.puts, "enter: over before there was a character: nobody is moved");
        Play n;
        wire::Stage s;
        s.arena = 7;
        n.p.stage(s), n.run(2), n.p.lost(n.now), n.run(5);
        check(n.b.puts == 0 && !n.b.held, "out: who never got in is not moved");
        Play o;
        o.enter(), o.run(4);
        s.arena = 8, s.frame = {{900, 900, 800}, 0};
        o.p.stage(s), o.run(2);
        check(o.b.held, "next arena: held in between");
        o.p.leave({7, wire::Why::left, {}, 0}, o.now), o.run(1);
        check(o.p.inside(), "next arena: a late word of the last one does not count");
        o.p.place({.arena = 8, .serial = 1, .enter = true, .at = {}}, o.now, o.b), o.run(4);
        check(nearly(o.b.at, {900, 900, 800}) && !o.b.held, "next arena: straight over");
        o.p.lost(o.now), o.run(12);
        check(o.out(), "next arena: home is where they were before the first one");
        Play q;
        q.enter(), q.run(4), q.b.at = {504, 504, 700};
        q.p.lost(q.now), q.b.loaded = false, q.run(2);
        wire::Stage again;
        again.arena = 7, again.frame = {{500, 500, 800}, 0};
        q.p.stage(again);
        q.p.place({.arena = 7, .serial = 1, .enter = true, .at = {}}, q.now, q.b), q.b.loaded = true, q.run(4);
        q.p.lost(q.now), q.run(12);
        check(q.out(), "in again on the way out: home stays home");
    }
    {
        std::set<std::uint64_t> reach{5, 6}, unseen;
        const auto see = [&](std::uint64_t e, bool on) { return reach.contains(e) ? (on ? void(unseen.erase(e)) : void(unseen.insert(e)), true) : false; };
        ArenaHidden h;
        h.step({5, 6}, see);
        check(unseen == std::set<std::uint64_t>{5, 6} && h.any(), "hidden: who watches is out of sight");
        reach = {5}, h.step({}, see);
        check(unseen == std::set<std::uint64_t>{6} && !h.any() && h.waiting() == 1, "hidden: one that is out of reach is not forgotten");
        reach = {5, 6}, h.step({}, see);
        check(unseen.empty() && !h.waiting(), "hidden: seen again when the same body comes back");
        reach = {}, h.step({5}, see), h.step({}, see), h.step({5}, see);
        reach = {5}, h.step({5}, see);
        check(unseen.contains(5) && !h.waiting(), "hidden: watching again meanwhile: stays out of sight");
    }
    ArenaKey k;
    check(!k.pressed(true, true, 1000), "key: held since before is no press");
    k.pressed(false, true, 1100);
    check(k.pressed(true, true, 1200) && !k.pressed(true, true, 1300), "key: once");
    k.pressed(false, false, 1400), k.pressed(true, false, 1500);
    check(!k.pressed(true, true, 1600), "key: typed in the chat, no press after it");
    const auto one = [](auto &&f) { f(5, V3{0, 2, 0}), f(6, V3{0, 1.2f, 0}), f(7, V3{0, -.6f, 0}); };
    check(shoveTarget({}, 0, one) == 6 && shoveTarget({}, 180, one) == 7 && !shoveTarget({}, 90, one), "shove: the nearest one in front");
}

// ---- weapons ----
struct Hands {
    std::uint64_t who{1};
    std::uint32_t hand{11};
    std::set<std::uint32_t> has{11, 12};
    std::map<std::uint32_t, int> am{{100, 40}, {200, 7}};
    std::uint64_t body() { return who; }
    std::uint32_t inHand() { return hand; }
    std::uint32_t unarmed() { return 1; }
    void draw(std::uint32_t h) { hand = h; }
    bool owns(std::uint32_t h) { return h == 1 || has.contains(h); }
    std::uint32_t type(std::uint32_t h) { return h == 11 || h == 21 ? 100u : h == 12 || h == 22 ? 200u : h == 51 || h == 81 || h < 31 ? 0u : h == 61 || h == 62 || h == 31 ? 300u : 300u + h; }
    int ammo(std::uint32_t t) { return am[t]; }
    void setAmmo(std::uint32_t t, int n) { am[t] = n; }
};
/// What the menu sees of a character: hands, places and classes (3 long gun, 2 handgun, 1 melee).
struct Rack {
    Hands &h;
    std::map<std::uint32_t, int> kinds;
    bool owns(std::uint32_t w) { return h.has.contains(w); }
    std::vector<std::uint32_t> carried() { return {h.has.begin(), h.has.end()}; }
    int cls(std::uint32_t w) { const auto k = kinds.find(w); return k == kinds.end() ? 0 : k->second; }
};
/// One turn of both sides, as the game has it: the menu gives and takes at once, and says who stands in.
static void turn(ArenaArms &a, ArenaArmsPlan &plan, Hands &h, Rack rack, std::uint64_t &now, std::set<std::uint32_t> *gone = nullptr) {
    using Todo = ArenaArmsPlan::Todo;
    now += 150;
    const auto want = a.record();
    const auto t = plan.step(now, want, h.who, rack);
    if (want.active)
        for (std::uint32_t i = 0; i < want.count; ++i) {
            const auto s = plan.stands().find(want.weapons[i]);
            a.standIn(want.weapons[i], s == plan.stands().end() ? 0 : s->second);
        }
    if (t.kind == Todo::give) {
        int same = 0;
        for (const auto w : h.has) same += rack.cls(w) == rack.cls(t.hash);
        const bool room = same < (rack.cls(t.hash) == 1 ? 1 : 2);
        if (room) h.has.insert(t.hash);
        plan.done(t, room);
    } else if (t.kind == Todo::take) {
        // The game takes the first of the class, whoever's it is.
        for (const auto w : std::set<std::uint32_t>(h.has))
            if (rack.cls(w) == rack.cls(t.hash)) {
                if (gone && !plan.gave(h.who, w)) gone->insert(w);
                h.has.erase(w);
                break;
            }
        plan.done(t, true);
    }
    a.step(h);
}
static void arms() {
    Hands h;
    const auto before = h.am;
    ArenaArms a;
    a.enter(h);
    a.step(h);
    check(h.hand == 1, "arms: own weapons away");
    h.hand = 12, a.step(h);
    check(h.hand == 1, "arms: and they stay away");
    a.loadout(h, {{12, 30}, {21, 90}});
    a.step(h), a.step(h);
    check(h.hand == 12 && h.am[200] == 30 && h.am[100] == 40 && a.missing() == 21, "arms: an own one that is allowed, with the arena's ammo");
    ArenaArmsPlan plan;
    Rack rack{h, {{11, 2}, {12, 2}, {21, 3}, {22, 1}}};
    auto t = plan.step(10, a.record(), 1, rack);
    check(t.kind == ArenaArmsPlan::Todo::give && t.hash == 21, "arms: the menu gives what is missing");
    h.has.insert(21), plan.done(t, true), a.step(h);
    check(h.am[100] == 90 && !a.missing(), "arms: with exactly its ammo");
    h.am[100] = 3, h.hand = 11, a.step(h);
    check(h.hand == 12, "arms: an own one of the same type is not used either");
    a.loadout(h, {});
    a.step(h);
    check(h.hand == 1, "arms: none means none");
    t = plan.step(20, a.record(), 1, rack);
    check(t.kind == ArenaArmsPlan::Todo::take && t.hash == 21, "arms: what is no longer wanted goes");
    h.has.erase(21), plan.done(t, true);
    a.leave(h);
    check(h.am == before && h.hand == 11 && plan.idle(), "arms: at the end everything as it was");
    // The arena ends while things are given; the module is gone.
    a.enter(h), a.loadout(h, {{21, 5}, {22, 5}});
    t = plan.step(3000, a.record(), 1, rack), h.has.insert(21), plan.done(t, true), a.step(h);
    t = plan.step(3010, a.record(), 1, rack);
    check(t.hash == 22 && plan.step(3020, {}, 1, rack).kind == ArenaArmsPlan::Todo::none, "arms: one thing at a time");
    h.has.insert(22), plan.done(t, true);
    a.leave(h);
    int taken = 0;
    for (int i = 0; i < 5; ++i)
        if (t = plan.step(3030 + i, a.record(), 1, rack); t.kind == ArenaArmsPlan::Todo::take) h.has.erase(t.hash), plan.done(t, true), ++taken;
    check(taken == 2 && plan.idle() && h.am == before && h.has == std::set<std::uint32_t>{11, 12}, "arms: all of it is taken back");
    ArenaArms n;  // another body of the same character: its ammo is the same store
    n.enter(h), n.loadout(h, {{12, 30}}), n.step(h), h.who = 2;
    n.step(h), n.leave(h);
    check(h.am == before, "arms: the own ammo comes back on a new body as well");
    ArenaArms late;  // the arena ends while there is no body
    late.enter(h), late.loadout(h, {{12, 30}}), late.step(h);
    const auto who = std::exchange(h.who, 0);
    late.leave(h), late.step(h);
    check(!late.on() && h.am[200] == 30, "arms: no body, nothing to give the ammo to");
    h.who = who + 1, late.step(h);
    check(h.am == before, "arms: the own ammo comes back with the next body");
    h.am[200] = 3, late.step(h);
    check(h.am[200] == 3, "arms: once");
    h.am = before;
    late.enter(h), late.loadout(h, {{12, 30}}), late.step(h), h.who = 0, late.leave(h);
    late.enter(h), late.loadout(h, {{12, 50}}), h.who = who, late.step(h);
    check(h.am[200] == 50, "arms: the next arena before that");
    late.leave(h);
    check(h.am == before, "arms: still the ammo from before the first one");
    late.enter(h), late.loadout(h, {{12, 30}}), late.step(h), h.who = 0, late.leave(h), late.forget(), h.who = who, late.step(h);
    check(h.am[200] == 30, "arms: the story's own character gets nothing of it");
    h.am = before;
}
/// Weapon games for people whose body is full from story mode: a ladder of ten weapons, whatever they carry.
static void ladder() {
    // 31-35 long guns, 41-43 handguns, 51 a knife: the arena's. 61, 62 long, 71, 72 hand, 81 melee: their own.
    const std::map<std::uint32_t, int> kinds{{31, 3}, {32, 3}, {33, 3}, {34, 3}, {35, 3}, {41, 2}, {42, 2}, {43, 2}, {51, 1}, {61, 3}, {62, 3}, {71, 2}, {72, 2}, {81, 1}, {91, 0}};
    const std::vector<std::uint32_t> steps{31, 32, 33, 34, 35, 41, 42, 43, 51};
    for (const std::set<std::uint32_t> &own : std::vector<std::set<std::uint32_t>>{{}, {61}, {71}, {61, 62, 71, 72, 81}, {61, 71}, {81}, {91}, {31, 71}, {62, 91}}) {
        Hands h;
        h.has = own, h.hand = own.empty() ? 1 : *own.begin(), h.am.clear();
        for (const auto w : own)
            if (h.type(w)) h.am[h.type(w)] = 7 + int(w);
        const auto ammo = h.am;
        const auto hand = h.hand;
        ArenaArms a;
        ArenaArmsPlan plan;
        Rack rack{h, kinds};
        std::uint64_t now = 1000;
        std::set<std::uint32_t> gone;
        a.enter(h);
        std::uint32_t was = 0;
        for (const auto step : steps) {
            a.loadout(h, {{step, 60}});
            for (int i = 0; i < 8; ++i) turn(a, plan, h, rack, now, &gone);
            const int cls = kinds.at(step);
            const auto mine = std::count_if(own.begin(), own.end(), [&](std::uint32_t w) { return kinds.at(w) == cls; });
            check(h.hand != 1 && kinds.at(h.hand) == cls && !a.missing(), "ladder: a weapon of the right kind in the hand at every step");
            check(mine ? own.contains(h.hand) : h.hand == step, "ladder: the arena's own where there is room, else one of theirs");
            check(cls == 1 || h.am[h.type(h.hand)] == 60, "ladder: with the arena's ammo");
            if (mine > 1 && was && kinds.at(was) == cls) check(h.hand != was, "ladder: two of theirs take turns");
            was = h.hand;
            for (const auto w : own)
                if (w != h.hand && w != step) {
                    const auto held = h.hand;
                    h.hand = w;
                    check(a.step(h) && h.hand == held, "ladder: no other own weapon stays in the hand");
                }
        }
        a.leave(h);
        for (int i = 0; i < 6; ++i) turn(a, plan, h, rack, now, &gone);
        for (const auto &[type, n] : ammo) check(h.am[type] == n, "ladder: own ammo exactly as before");
        check(h.has == own && gone.empty() && h.hand == hand && plan.idle(), "ladder: own weapons untouched, nothing of the arena's left");
    }
    // The game takes none although nothing of theirs is in the class: a gun of another class before none at all.
    Hands h;
    h.has = {71}, h.hand = 71;
    ArenaArmsPlan plan;
    ArenaArms a;
    Rack rack{h, kinds};
    a.enter(h), a.loadout(h, {{31, 60}});
    for (std::uint64_t now = 1000; now < 6000; now += 150) {
        const auto t = plan.step(now, a.record(), 1, rack);
        if (t.kind == ArenaArmsPlan::Todo::give) plan.done(t, false);
        const auto s = plan.stands().find(31);
        a.standIn(31, s == plan.stands().end() ? 0 : s->second), a.step(h);
    }
    check(h.hand == 71 && !a.missing(), "ladder: refused: another gun of theirs");
    a.leave(h);
    // No menu at all.
    ArenaArms alone;
    alone.enter(h), alone.loadout(h, {{31, 60}}), alone.step(h);
    check(h.hand == 1 && alone.makeDo(h) && (alone.step(h), alone.step(h), h.hand == 71), "ladder: without the menu the weapon they came in with");
    alone.leave(h);
    check(h.hand == 71, "ladder: and it stays theirs");
}

// ---- the link ----
static std::string noticeOf(std::vector<wire::Message> list) { return wire::noticeText(wire::frames(list).at(0)); }
static void link() {
    client::ArenaRelay relay(77);
    ArenaReceiver in;
    const auto toGame = [](V3 at, float h) -> std::optional<arena::Frame> { return arena::Frame{{at.x + 1000, at.y, at.z}, -h}; };
    check(!relay.notice("hello", 0, toGame), "link: other notices are not touched");
    wire::Stage s;
    s.arena = 7, s.frame = {{1, 2, 3}, 30};
    relay.notice(noticeOf({s}), 1000, toGame);
    for (int i = 0; i < 40; ++i) relay.notice(noticeOf({wire::Freeze{7, i % 2 == 0}}), 1000, toGame);
    std::vector<wire::Message> got;
    std::uint64_t now = 100000;
    const auto pass = [&](bool heard = true) {
        relay.fill(heard ? &in.record() : nullptr), relay.record().stamp = now;
        for (const auto &f : in.take(&relay.record(), now)) {
            const auto list = wire::decode(f);
            check(list.has_value(), "link: a frame holds");
            if (list) got.insert(got.end(), list->begin(), list->end());
        }
        now += 10;
    };
    pass(), pass(false), pass(false);
    check(got.size() == 8, "link: a slot is free only when it was read");
    for (int i = 0; i < 10; ++i) pass();
    check(got.size() == 41, "link: nothing is lost");
    bool order = std::holds_alternative<wire::Stage>(got[0]) && nearly(std::get<wire::Stage>(got[0]).frame.origin.x, 1001) && nearly(std::get<wire::Stage>(got[0]).frame.heading, 30);
    for (int i = 0; i < 40; ++i) order = order && std::get<wire::Freeze>(got[std::size_t(i) + 1]).on == (i % 2 == 0);
    check(order, "link: in order, the stage's place in the game's frame");
    // The clock at 200 ms: one question at a time.
    std::vector<std::string> sent;
    const auto send = [&](const std::string &c) { sent.push_back(c); };
    std::int64_t t = 2000;
    int asked = 0;
    for (; t < 8000; t += 10) {
        relay.tick(t, nullptr, send);
        for (; std::size_t(asked) < sent.size(); ++asked) {
            const auto a = wire::parseAsk(sent[std::size_t(asked)]);
            check(a && a->what == wire::Ask::What::clock, "link: asks the clock");
            relay.notice(noticeOf({wire::Clock{a->serial, 500000 + t + 100}}), t + 200, toGame);
        }
    }
    check(asked == 4 && relay.record().clockKnown && std::abs(relay.record().clock - 500000) <= 1, "link: four answers, the clock is right");
    // The module's questions go out once.
    sent.clear();
    in.ask({wire::Ask::What::ready, 7, 1}), in.ask({wire::Ask::What::at, 7, 3});
    relay.tick(t, &in.record(), send), relay.tick(t, &in.record(), send);
    check(sent == std::vector<std::string>{"arena-use ready 7 1", "arena-use at 7 3"}, "link: what the module asks, once each");
    for (int i = 0; i < 20; ++i) relay.notice(noticeOf({wire::Freeze{7, true}}), t, toGame);
    relay.notice(noticeOf({wire::Leave{7, wire::Why::closed, {5, 6, 7}, 90}}), t, toGame);
    got.clear();
    for (int i = 0; i < 6; ++i) pass();
    check(got.size() <= 9 && std::holds_alternative<wire::Leave>(got.back()) && nearly(std::get<wire::Leave>(got.back()).back.x, 1005) &&
              nearly(std::get<wire::Leave>(got.back()).heading, 90) && !relay.inside(), "link: the end overtakes what still waits");
    relay.notice(R"({"t":"event","name":"sixm.arena","script":true,"data":{"b":"AAAA"}})", t, toGame);
    check(relay.dropped() == 1, "link: a broken frame is dropped");
    check(in.live() && (in.take(&relay.record(), now + arenaStaleMs + 100), !in.live()), "link: a client that stands still lost the arena");
    check((in.take(nullptr, now), !in.live()), "link: no channel, no arena");
    client::ArenaRelay other(78);
    other.notice(noticeOf({s}), 0, toGame), other.fill(nullptr), other.record().stamp = now;
    in.restarted();
    check(in.take(&other.record(), now).size() == 1 && in.restarted() && !in.restarted(), "link: another connection starts from the beginning");

    // The game hangs for minutes: the client starts again, and the server must know that the arena is lost on this side.
    client::ArenaRelay hung(79);
    hung.notice(noticeOf({s}), 0, toGame), hung.fill(nullptr);
    for (int i = 0; hung.inside() && i < 6000; ++i) hung.notice(noticeOf({wire::Freeze{7, true}}), 0, toGame);
    check(!hung.inside() && !hung.record().inside && hung.record().epoch == 80, "link: a hung game loses the arena");
    sent.clear();
    hung.tick(1000, nullptr, send), hung.tick(1010, nullptr, send);
    check(sent == std::vector<std::string>{"arena-use lost 7 0"}, "link: and the server is told, once");
    hung.notice(noticeOf({wire::Leave{7, wire::Why::left, {5, 6, 7}, 90}}), 2000, toGame);
    s.arena = 8, hung.notice(noticeOf({s}), 3000, toGame);
    check(hung.inside() == 8, "link: the next arena is as always");

    ArenaClock c;
    c.told(true, 1000), c.frame(100), c.told(true, 1100);
    std::int64_t last = c.now(100), most = 0;
    for (double l = 116; l < 3000; l += 16) {
        c.frame(l);
        most = std::max(most, c.now(l) - last), last = c.now(l);
    }
    check(most <= 18 && last - 2996 >= 1098, "clock: a better measure is followed without a jump");
    c.told(true, 9000), c.frame(3000);
    check(c.now(3000) == 12000, "clock: far off, it leaps");
}
static void trail() {
    ArenaTrail t;
    for (int i = 0; i <= 100; ++i) t.add({float(i), 0, 0}, 30);
    float length = 0;
    int parts = 0;
    bool grows = true;
    float before = -1;
    t.each(30, [&](V3 a, V3 b, float k) { length += b.x - a.x, ++parts, grows = grows && k >= before, before = k; });
    check(length > 28 && length < 34 && parts > 10 && grows, "trail: as long as told, fading to its old end");
    t.add({500, 0, 0}, 30);
    check(t.size() == 1, "trail: a car put elsewhere draws no line there");
}
static void skins() {
    World w;
    arena::StageModel m;
    ArenaStands<World> s;
    ArenaSkins<World> k;
    const arena::Frame f{{0, 0, 50}, 0};
    arena::Piece a, b;
    a.id = 1, b.id = 2, b.at = {4, 0, 0}, b.colour = arena::Colour::coral;
    build(m, 1, {a, b}, true, 2);
    const auto name = [](arena::Kind kind, arena::Colour c) { return arenaOwnModel(kind, c); };
    s.frame(m, f, 0, w, 10, never);
    k.frame(s, m, w, 10, name), s.frame(m, f, 0, w, 10, never);
    check(k.count() == 2 && w.solids() == 2 && w.seen() == 2, "skins: ours are seen, the stock pieces under them carry");
    m.change({7, {false, {1}}, std::nullopt, arena::Colour::lime, 10});
    s.frame(m, f, 20, w, 10, never), k.frame(s, m, w, 10, name), s.frame(m, f, 20, w, 10, never);
    check(k.count() == 2 && w.seen() == 2 && w.made == 5, "skins: another colour is another model, the old one waits");
    m.change({7, {false, {1}}, std::nullopt, arena::Colour::base, 30});
    s.frame(m, f, 40, w, 10, never), k.frame(s, m, w, 10, name), s.frame(m, f, 40, w, 10, never);
    check(w.made == 5 && w.seen() == 2, "skins: and is used again");
    // The game took one of ours away: the stock piece is in sight at once, then another one of ours.
    for (auto it = w.things.begin(); it != w.things.end(); ++it)
        if (it->second.model == "sixm_arena_tile_coral") { w.things.erase(it); break; }
    k.frame(s, m, w, 0, name), s.frame(m, f, 41, w, 10, never);
    check(k.lost() == 1 && k.count() == 1 && w.seen() == 2, "skins: one the game took away is noticed, the stock piece is seen");
    k.frame(s, m, w, 10, name), s.frame(m, f, 42, w, 10, never);
    check(k.count() == 2 && k.lost() == 1 && w.made == 6 && w.seen() == 2 && w.solids() == 2, "skins: and made again");
    m.change({7, {false, {1}}, arena::State::gone, std::nullopt, 50});
    s.frame(m, f, 60, w, 10, never), k.frame(s, m, w, 10, name), s.frame(m, f, 60, w, 10, never);
    check(w.seen() == 1 && w.solids() == 1, "skins: gone with the piece");
    k.clear(w), s.clear(), s.sweep(w, 100);
    check(w.things.empty(), "skins: nothing is left");

    World none;
    none.missing = {"sixm_arena_tile_base", "sixm_arena_tile_coral"};
    arena::StageModel m2;
    ArenaStands<World> s2;
    ArenaSkins<World> k2;
    build(m2, 1, {a, b}, true, 2);
    for (int i = 0; i < 4; ++i) s2.frame(m2, f, 0, none, 10, never), k2.frame(s2, m2, none, 10, name);
    check(k2.count() == 0 && k2.missing() == 2 && none.seen() == 2 && s2.standing(), "skins: without them the stock pieces stay in sight");
}
static void match() {
    const auto lines = [](const std::string &t) { return arenaLines(t, 20, [](std::string_view s) { return float(s.size()); }); };
    using Lines = std::vector<std::string>;
    check(lines("").empty() && lines("Stay on the plates") == Lines{"Stay on the plates"}, "lines: what fits stays one");
    check(lines("Stay on the plates that are not amber") == Lines{"Stay on the plates", "that are not amber"}, "lines: two before anything is cut");
    const auto cut = lines("Stay on the plates that are not amber, and do not fall");
    check(cut.size() == 2 && cut[1].ends_with("...") && cut[1].size() <= 20, "lines: then cut");
    using Hud = wire::Hud;
    ArenaMatch m;
    Hud h;
    h.clock.set({60000, 10}), h.top.set({{"Round", "1 / 3"}}), h.count.set({5000, 3}), h.banner.set({"Go", "", arena::Colour::base, wire::Tone::info, 1000});
    h.toast.set({"one", wire::Tone::good});
    m.apply(h, 100);
    check(m.any() && m.clock() && m.top() && m.banner() && m.toasts().size() == 1, "match: what is named is there");
    Hud only;
    only.goal.set({"Stay up", "", .5f});
    m.apply(only, 200);
    check(m.clock() && m.goal(), "match: what is not named stays");
    Hud away;
    away.clock.off();
    m.apply(away, 300);
    check(!m.clock() && m.top(), "match: false takes one part away");
    m.frame(1200);
    check(!m.banner() && m.toasts().size() == 1, "match: a banner goes after its time");
    m.frame(100 + ArenaMatch::toastMs);
    check(m.toasts().empty(), "match: a toast too");
    for (int i = 0; i < 9; ++i) m.apply(h, 7000);
    check(m.toasts().size() == ArenaMatch::maxToasts, "match: three toasts at most");
    check(m.counting(1999).first.empty() && m.counting(2000).first == "3" && m.counting(2999).first == "3" && m.counting(3001).first == "2" && m.counting(4999).first == "1" &&
              m.counting(5000).first == "GO" && m.counting(5899).first == "GO" && m.counting(5900).first.empty(), "match: 3, 2, 1, GO at the moment itself");
    check(ArenaMatch::clockText(60000) == "1:00" && ArenaMatch::clockText(59001) == "1:00" && ArenaMatch::clockText(1) == "0:01" && ArenaMatch::clockText(0) == "0:00" && ArenaMatch::clockText(-5) == "0:00", "match: the clock");
    m.clear();
    check(!m.any(), "match: cleared");
}
struct Paper {  ///< a Pen that counts
    int left{2000}, lines{}, faces{};
    V3 at{0, 0, 52};
    bool full() const { return left <= 0; }
    V3 eye() const { return at; }
    void line(V3 a, V3 b, std::uint32_t, float, int most) { check(std::isfinite(a.x + a.y + a.z + b.x + b.y + b.z) && most > 0, "drawing: a line"); ++lines, left -= most / 4; }
    void face(V3 a, V3, V3 c, V3, std::uint32_t, int most) { check(std::isfinite(a.x + c.z) && most > 0, "drawing: a face"); ++faces, left -= most / 4; }
};
struct Spots {  ///< where a mark's lines are
    V3 at{0, 0, 52}, low{1e9f, 1e9f, 1e9f}, high{-1e9f, -1e9f, -1e9f};
    bool full() const { return false; }
    V3 eye() const { return at; }
    void see(V3 p) { low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)}, high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)}; }
    void line(V3 a, V3 b, std::uint32_t, float, int) { see(a), see(b); }
    void face(V3 a, V3 b, V3 c, V3 d, std::uint32_t, int) { see(a), see(b), see(c), see(d); }
};
static void follows() {
    arena::Mark m;
    m.kind = arena::MarkKind::ring, m.at = {0, 0, 2.2f}, m.radius = 1;
    const arena::Frame f{{100, 200, 50}, 90};
    const V3 feet{110, 190, 53};
    Spots s;
    arenaMark(s, f, m, 0, [](V3, std::uint32_t, float) {}, &feet);
    check(std::abs((s.low.x + s.high.x) / 2 - 110) < .1f && std::abs((s.low.y + s.high.y) / 2 - 190) < .1f && std::abs(s.low.z - 55.26f) < .1f, "marks: one that goes with a player is over their feet");
    m.kind = arena::MarkKind::wall, m.at = {}, m.to = {5, 0, 0};
    Spots w;
    arenaMark(w, f, m, 0, [](V3, std::uint32_t, float) {}, &feet);
    check(std::abs(w.high.y - 195) < .1f && std::abs(w.low.x - 110) < .1f, "marks: along the stage's axes");
}
static void scenes() {
    for (const char *word : {"stage", "show"}) {
        const arena::Frame f{{0, 0, 50}, 30};
        const auto scene = arenaTestScene(word, f);
        World w;
        arena::StageModel m;
        ArenaStands<World> s;
        std::vector<arena::Mark> marks;
        std::size_t step = 0;
        bool fell = false, back = false;
        int lines = 0, faces = 0;
        for (std::int64_t ms = 0; ms < 50000; ms += 50) {
            for (; step < scene.steps.size() && scene.steps[step].at <= ms; ++step) {
                // As a server would have to send it.
                const auto framesOf = wire::frames({scene.steps[step].say});
                check(framesOf.size() == 1, "scene: a message fits a frame");
                const auto list = wire::decode(framesOf.at(0));
                check(list && list->size() == 1, "scene: and is a good one");
                if (!list) continue;
                const auto &say = list->at(0);
                if (const auto *p = std::get_if<wire::Pieces>(&say)) m.add(*p);
                if (const auto *b = std::get_if<wire::Built>(&say)) check(m.built(*b), "scene: whole");
                if (const auto *c = std::get_if<wire::Change>(&say)) m.change(*c);
                if (const auto *v = std::get_if<wire::Move>(&say)) m.move(*v);
                if (const auto *k = std::get_if<wire::Marks>(&say)) marks = k->marks;
            }
            s.frame(m, f, ms, w, 50, never);
            const bool there = s.stands().at(18).solid;
            fell = fell || (ms > 9000 && ms < 16000 && !there), back = back || (ms > 17000 && there);
            Paper pen;
            arenaPieces(pen, s, m);
            for (const auto &one : marks) arenaMark(pen, f, one, ms, [](V3, std::uint32_t, float range) { check(range > 0 && range < 60, "drawing: a light"); });
            lines = std::max(lines, pen.lines), faces = std::max(faces, pen.faces);
        }
        check(step == scene.steps.size() && s.standing() && fell && back && lines > 80 && faces > 0, "scene: runs to its end, a plate falls and comes back");
    }
    for (std::size_t c = 0; c < std::size_t(arena::Colour::count); ++c) {
        const auto sign = arenaSymbol(arena::Colour(c));
        check(sign.empty() == arena::symbolNames[c].empty(), "symbols: one for every colour that has a name for it");
        for (const auto &q : sign) check(std::max({std::abs(q.x0), std::abs(q.y0), std::abs(q.x1), std::abs(q.y1)}) <= 1, "symbols: inside their square");
    }
}
/// Whoever dies stays dead until the server says what is next; watching the others is one of the things it says.
static void deadWatches() {
    Play g;
    g.p.stage({7, {{500, 500, 100}, 0}});
    wire::Place in;
    in.arena = 7, in.serial = 1, in.enter = true;
    g.p.place(in, g.now, g.b);
    g.run(5);
    g.b.isDead = true;
    g.run(20);
    check(g.b.isDead && !g.b.revived, "dead: until the server says what is next");
    g.p.spectate({7, true});
    g.run(2);
    check(!g.b.isDead && g.b.away && g.b.held, "dead: watching, alive and out of the way");
    g.p.leave({7, wire::Why::left, {1, 2, 3}, 0}, g.now);
    g.run(10);
    check(!g.p.busy() && !g.b.away && !g.b.held && arenaFar(g.b.at, {1, 2, 3}) < .1f, "dead: and home from there");
}
/// The way back is on, and the leave routine takes the player: the arena stops pulling.
static void handedOver() {
    Play g;
    g.p.stage({7, {{500, 500, 100}, 0}});
    wire::Place in;
    in.arena = 7, in.serial = 1, in.enter = true;
    g.p.place(in, g.now, g.b);
    g.run(5);
    check(g.p.settled(), "over: in");
    g.b.stuck = true;  // the way back does not take
    g.p.leave({7, wire::Why::left, {1, 2, 3}, 0}, g.now);
    g.run(5);
    check(g.p.busy() && g.b.held, "over: on the way back");
    g.p.lost(g.now, false);
    const int puts = g.b.puts;
    g.run(3);
    check(!g.p.busy() && !g.b.held && g.b.puts == puts, "over: handed over, free, no more moved");
}
int main() {
    kit(), stage(), touch(), player(), arms(), ladder(), link(), trail(), skins(), match(), follows(), scenes(), handedOver(), deadWatches();
    if (!failed) std::puts("passed all");
    return failed != 0;
}
