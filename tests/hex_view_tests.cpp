// The hexlord on the screen: what a frame of light costs at most, that a crowd never takes the light off what is near, the
// bolt's shape, who a cage keeps, the wheel, its keys, and what the body does (adapters/larp/hex_draw.hpp, hex_wheel.hpp).
#include "adapters/larp/hex_draw.hpp"
#include "adapters/larp/hex_paint.hpp"
#include "adapters/larp/hex_wheel.hpp"
#include "adapters/larp/house_records.hpp"
#include "shared/hero_input.hpp"
#include <chrono>
#include <cstdio>
#include <string>

using namespace sixm;
using namespace sixm::larp;
using hexdraw::V3;
static int failures = 0;
static void check(bool ok, const std::string &what) {
    if (!ok) ++failures, std::printf("FAIL %s\n", what.c_str());
}
static bool near(float a, float b, float by) { return std::abs(a - b) <= by; }

/// Counts like the game's pen (hex_host.inl): the same projection and the same split of a line into rectangles.
struct CountingPen {
    HouseEye view;
    float w{1920}, h{1080};
    int budget{hexdraw::framePieces}, rects{}, images{}, lights{}, nans{};
    int left() const { return budget - rects - images; }
    V3 eye() const { return {view.at.x, view.at.y, view.at.z}; }
    bool hides(V3) const { return false; }
    float px(V3 at, float metres) const { return metres * 540.f / std::tan(view.fov * .5f * 0.01745329f) / std::max(hexdraw::length(at - eye()), .5f); }
    void colour(std::uint32_t) {}
    bool at(V3 p, float &x, float &y) {
        if (!std::isfinite(p.x + p.y + p.z)) return ++nans, false;
        if (!view.project({p.x, p.y, p.z}, x, y)) return false;
        x *= w, y *= h;
        return true;
    }
    void line(V3 a, V3 b, std::uint32_t, float pixels, int most) {
        float x0, y0, x1, y1;
        if (left() <= 0 || !at(a, x0, y0) || !at(b, x1, y1)) return;
        rects += houseLine(x0, y0, x1, y1, w, h, std::max(1.f, std::round(pixels)), std::min(most, left()), [](float, float, float, float) {});
    }
    void image(V3 p) { float x, y; if (left() > 0 && at(p, x, y)) ++images; }
    void glow(V3 p, float metres, float opacity, bool) { if (!std::isfinite(metres + opacity)) ++nans; image(p); }
    void shell(V3 p, float, float) { image(p); }
    void spiral(V3 p, float, float, float, float turn, float) { check(turn >= 0 && turn < 1, "a spiral's turn is a share of one turn"); image(p); }
    void light(V3 p, std::uint32_t, float, float) { if (!std::isfinite(p.x + p.y + p.z)) ++nans; if (lights < hexdraw::frameLights) ++lights; }
};
/// Heroes on a circle round the player, everything on: hands, circles, wards being hit, bolts with two jumps, cages, gates.
static hexdraw::Scene crowd(int n, float away, float ageMs) {
    hexdraw::Scene s;
    for (int i = 0; i < n; ++i) {
        const float a = 6.2831853f * float(i) / float(n);
        hexdraw::Hero h;
        h.at = {-std::sin(a) * away, std::cos(a) * away, 1}, h.ground = 0, h.circle = 1, h.power = 1, h.handsKnown = true, h.seed = std::uint32_t(i);
        h.hands = {h.at + V3{.3f, 0, .3f}, h.at + V3{-.3f, 0, .3f}};
        s.heroes.push_back(h);
        hexdraw::Ward w;
        w.at = h.at, w.ageMs = 2000, w.seed = std::uint32_t(i);
        for (std::size_t k = 0; k < w.hits.size(); ++k) w.hits[k] = {{std::cos(float(k)), std::sin(float(k)), .3f}, ageMs * .5f + float(k) * 60};
        s.wards.push_back(w);
        hexdraw::Bolt b;
        b.count = 4, b.seed = std::uint32_t(i) * 31, b.ageMs = ageMs;
        for (int k = 0; k < 4; ++k) b.at[std::size_t(k)] = {-std::sin(a + float(k) * .8f) * away, std::cos(a + float(k) * .8f) * away, 1.2f};
        s.bolts.push_back(b);
        hexdraw::Cage c;
        c.at = {h.at.x, h.at.y, 0}, c.ageMs = 3000, c.seed = std::uint32_t(i);
        s.cages.push_back(c);
        for (int k = 0; k < 2; ++k) {
            hexdraw::Portal g;
            g.at = {h.at.x + float(k) * 3, h.at.y, 0}, g.ageMs = 700, g.heading = a, g.seed = std::uint32_t(i);
            s.portals.push_back(g);
        }
        s.held.push_back({h.at + V3{0, 0, 2}, 2.f, hex::defaultGlow, false});
    }
    s.storms.push_back({{0, 20, 0}, hex::stormRadiusM, 2000, -1, hex::defaultGlow, 5, false});
    return s;
}
static void cost() {
    CountingPen pen;
    pen.view = {{0, -4, 2.2f}, 0, -8, 60, 16.f / 9};
    struct Alone { const char *name; int most; hexdraw::Scene s; };
    std::vector<Alone> alone;
    const auto full = crowd(1, 6, 120);
    { Alone a{"hands and circle", 700, {}}; a.s.heroes = full.heroes; alone.push_back(a); }
    { Alone a{"ward, four hits", 700, {}}; a.s.wards = full.wards; alone.push_back(a); }
    { Alone a{"bolt with two jumps", 700, {}}; a.s.bolts = full.bolts; alone.push_back(a); }
    { Alone a{"cage", 700, {}}; a.s.cages = full.cages; alone.push_back(a); }
    { Alone a{"gate", 100, {}}; a.s.portals = full.portals; alone.push_back(a); }
    for (const auto &a : alone) {
        CountingPen p = pen;
        p.budget = 1 << 20;
        hexdraw::drawScene(a.s, p, 3.f);
        std::printf("%-22s %4d rectangles %3d pictures %2d lights\n", a.name, p.rects, p.images, p.lights);
        check(p.rects + p.images > 0 && p.rects + p.images <= a.most * 2, std::string(a.name) + " stays within " + std::to_string(a.most * 2));
        check(!p.nans, std::string(a.name) + " has a place for everything");
    }
    for (const float away : {3.f, 9.f, 30.f, 80.f}) {
        int most = 0, wants = 0;
        double worst = 0, sum = 0;
        int frames = 0;
        for (int age = 0; age < 640; age += 16, ++frames) {
            const auto s = crowd(16, away, float(age));
            CountingPen p = pen;
            const auto t0 = std::chrono::steady_clock::now();
            hexdraw::drawScene(s, p, float(age) / 1000);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            worst = std::max(worst, ms), sum += ms;
            most = std::max(most, p.rects + p.images);
            check(p.lights <= hexdraw::frameLights && !p.nans, "the lights are counted too");
            CountingPen q = pen;
            q.budget = 1 << 20;
            hexdraw::drawScene(s, q, float(age) / 1000);
            wants = std::max(wants, q.rects + q.images);
        }
        std::printf("16 heroes at %2.0f m, everything on: %4d pieces of %d (without the limit %d), %.2f ms a frame, worst %.2f\n", away, most, hexdraw::framePieces, wants, sum / frames, worst);
        check(most <= hexdraw::framePieces, "sixteen heroes never pass the frame's limit");
    }
    CountingPen far_ = pen;
    auto s = crowd(16, 400, 120);
    s.storms.clear();
    hexdraw::drawScene(s, far_, 1);
    check(far_.rects + far_.images + far_.lights == 0, "nothing at all beyond the view");

    // The nearest first: what stands before the player costs the same in a crowd as alone.
    struct Watch : CountingPen {
        int near_{};
        void shell(V3 p, float r, float o) { if (hexdraw::length(p - eye()) < 7) ++near_; CountingPen::shell(p, r, o); }
    };
    auto many = crowd(16, 60, 120);
    const auto one = crowd(1, 2, 120);
    many.wards.push_back(one.wards[0]), many.heroes.push_back(one.heroes[0]);
    Watch w;
    w.view = pen.view, w.budget = 700;
    hexdraw::drawScene(many, w, 1);
    check(w.near_ == 1, "a crowd does not take the light off the nearest ward");

    // And of sixteen at a street's length nobody goes without: every ward is there.
    struct Balls : CountingPen {
        int n{};
        void shell(V3 p, float r, float o) { if (left() > 0) ++n; CountingPen::shell(p, r, o); }
    } balls;
    balls.view = pen.view;
    hexdraw::drawScene(crowd(16, 12, 120), balls, 1);
    check(balls.n == 16, "of sixteen wards every one is drawn: " + std::to_string(balls.n));
}
static void shapes() {
    const V3 a{0, 0, 1}, b{12, 30, 4};
    const auto p = hexdraw::boltPath(a, b, 77), q = hexdraw::boltPath(a, b, 77), r = hexdraw::boltPath(a, b, 78);
    check(p.front() == a && p.back() == b, "a bolt begins at the hand and ends at the body");
    check(p == q && !(p == r), "the same seed is the same bolt on every screen");
    float off = 0;
    for (const auto &v : p) {
        const V3 d = hexdraw::unit(b - a), rel = v - a;
        off = std::max(off, hexdraw::length(rel - d * hexdraw::dot(rel, d)));
    }
    check(off > .3f && off < 6.f, "it is crooked, but goes where it should: " + std::to_string(off));
    check(!std::isnan(hexdraw::boltPath(a, a, 1)[4].x) && !std::isnan(hexdraw::boltPath(a, a + V3{0, 0, 50}, 1)[4].x), "no length and straight up are no trouble");
    hexdraw::Cage c;
    for (int i = 0; i < hexdraw::Cage::sides; ++i) c.ground[std::size_t(i)] = float(i);
    check(near(c.floorAt(0), 0, .001f) && near(c.floorAt(1.5f / 16), 1.5f, .001f) && near(c.floorAt(-1.f / 16), 15, .01f), "a cage's foot follows the ground all round");
    for (const auto colour : {0x2BE07Au, 0xFF2010u}) {
        const auto shell = hexpaint::shell(colour, 64), gate = hexpaint::spiral(colour, 3, 64);
        const auto alpha = [](const hud::Image &i, int x, int y) { return int(i.rgba[(std::size_t(y) * std::size_t(i.w) + std::size_t(x)) * 4 + 3]); };
        check(alpha(shell, 0, 0) == 0 && alpha(gate, 63, 0) == 0, "the corners of a picture are clear");
        check(alpha(shell, 33, 34) < 60 && alpha(shell, 1, 32) > 90, "a ward is clear in the middle and bright at its rim");
    }
}
static void cage() {
    using hexdraw::keepInside;
    hexdraw::Kept k;
    const V3 mid{100, 50, 3};
    check(!keepInside(mid, 7, .45f, {103, 50, 4}, {5, 0, 0}, k), "inside, nobody is touched");
    check(keepInside(mid, 7, .45f, {107, 50, 4}, {5, 1, 0}, k) && near(k.at.x, 106.55f, .001f) && near(k.at.z, 4, 0) && k.velocity.x < 0 && near(k.velocity.y, 1, .001f), "at the edge it stays on the line and keeps its way along it");
    check(!keepInside(mid, 7, .45f, {120, 50, 4}, {}, k), "who is far out was taken there and is not pulled back");
    check(!keepInside(mid, 7, .45f, {107, 50, 15}, {}, k), "nor who flies over it");
    V3 at{100, 50, 3};  // a car at 30 m/s against it, 60 frames a second
    float most = 0;
    for (int i = 0; i < 120; ++i) {
        at = at + V3{.5f, .1f, 0};
        if (keepInside(mid, 7, 1.9f, at, {30, 6, 0}, k)) at = k.at;
        most = std::max(most, std::hypot(at.x - mid.x, at.y - mid.y));
    }
    check(most < 5.11f, "a car at speed does not get out: " + std::to_string(most));
}
static void wheel() {
    using hex::Spell;
    HexWheel w;
    w.press(0);
    check(!w.open() && w.chosen() == Spell::none, "without a power there is no wheel");
    w.powers(power::bolt | power::ward | power::cage | power::gate);
    check(w.count() == 4 && w.chosen() == Spell::bolt, "the first power is chosen at first");
    w.press(1000);
    w.move(.1f, 0);
    check(w.open() && w.pointed() == Spell::bolt, "a small shake chooses nothing");
    w.move(.8f, 0);
    check(w.pointed() == Spell::ward && w.chosen() == Spell::bolt, "right is the second of four, and not taken before the key is let go");
    w.move(-1.2f, .9f);
    check(w.pointed() == Spell::cage, "down is the third");
    check(w.release(1600) && w.chosen() == Spell::cage && !w.open(), "letting go takes it");
    w.press(2000);
    check(w.release(2100) && w.chosen() == Spell::bolt, "a tap goes back to the one before");
    w.press(3000);
    check(!w.release(3900) && w.chosen() == Spell::bolt, "held without the mouse nothing changes");
    check(w.number(2) == Spell::none, "numbers belong to the open wheel");
    w.press(4000);
    check(w.number(6) == Spell::none && w.open(), "there is no sixth of four");
    check(w.number(4) == Spell::gate && !w.open() && w.chosen() == Spell::gate, "a number takes that power and closes the wheel");
    w.press(5000), w.move(1, 0), w.shut();
    check(!w.open() && w.chosen() == Spell::gate && !w.release(5100), "a page closes it and nothing is chosen");
    w.powers(power::bolt | power::ward);
    check(w.chosen() == Spell::bolt, "a power that was taken away is not chosen any more");
    w.powers(power::hexPowers);
    for (int i = 0; i < 6; ++i) {
        w.press(std::uint64_t(10000 + i * 1000));
        w.move(std::sin(w.angleOf(i)), -std::cos(w.angleOf(i)));
        check(w.pointed() == Spell(i + 1), "each of six tiles can be pointed at: " + std::to_string(i));
        (void)w.release(std::uint64_t(10500 + i * 1000));
    }
    w.press(1), w.powers(0);
    check(!w.open() && w.chosen() == Spell::none, "the powers gone, the wheel is gone");

    HexKeys k;
    k.avoid({'N', 'Y', 0x21});
    check(HexKeys::codes[k.wheelNow] == 'Q' && HexKeys::codes[k.useNow] == 'R', "Q and R, as long as nobody else has them");
    k.avoid({'Q', 0, 0});
    check(HexKeys::codes[k.wheelNow] == 'L' && HexKeys::codes[k.useNow] == 'R', "push to talk on Q moves the wheel to L");
    k.avoid({'R'});
    check(HexKeys::codes[k.wheelNow] == 'Q' && HexKeys::codes[k.useNow] == 'U', "and on R the use key to U");
    for (const int code : HexKeys::codes)
        for (const int other : larp_input::PowerKeys::codes) check(code != other, "no key of the other powers is taken");
}
static void body() {
    using power::Act;
    power::MotionTracker t;
    power::MotionTracker::In in;
    in.upright = true;
    (void)t.step(in, .016f);
    t.act(Act::cast, 0, .16f);
    t.aimAct(40, 10);
    auto h = power::heroInput(t.step(in, .016f));
    check(h.act == hero::Act::cast && h.aimKnown && near(h.aimYawDeg, 40, .01f) && near(h.aimPitchDeg, 10, .01f) && near(h.actLands, .16f, .001f), "a bolt goes where it is aimed");
    t.act(Act::ward, 0, .3f);
    h = power::heroInput(t.step(in, .016f));
    check(h.act == hero::Act::ward && !h.aimKnown, "the aim is the act's own");
    for (int i = 0; i < 100; ++i) (void)t.step(in, .016f);
    check(t.now().act == Act::none && t.idle(), "it ends by itself");
    const std::pair<Act, hero::Act> all[]{{Act::cast, hero::Act::cast}, {Act::ward, hero::Act::ward}, {Act::cage, hero::Act::cage}, {Act::gate, hero::Act::gate}, {Act::storm, hero::Act::storm}};
    for (const auto &[a, b] : all) t.act(a, 0, .3f), check(power::heroInput(t.now()).act == b, "each spell has its movement");
    // Flying fast: another hero lies flat, this one stands.
    power::MotionTracker flat, up;
    hero::Animator fa, ua;
    for (int i = 0; i < 240; ++i) {
        power::MotionTracker::In f;
        f.flying = true, f.sinceS = 1 + float(i) * .016f, f.vy = 45, f.serial = 1;
        (void)fa.step(power::heroInput(flat.step(f, .016f)), .016f);
        f.upright = true;
        (void)ua.step(power::heroInput(up.step(f, .016f)), .016f);
    }
    check(fa.base() != hero::Move::upright && ua.base() == hero::Move::upright, "at full speed this hero still stands in the air");
    check(up.now().lying == 0 && std::abs(up.now().pitch) < std::abs(flat.now().pitch) * .3f, "and hardly leans");
    const auto palms = ua.palms();
    check(palms[0].x < 0 && palms[1].x > 0 && palms[0].z < .3f, "its hands hang low on both sides: the glow is there");
}

int main(int argc, char **argv) {
    const std::string which = argc > 1 ? argv[1] : "";
    const std::pair<const char *, void (*)()> suites[]{{"cost", cost}, {"shapes", shapes}, {"cage", cage}, {"wheel", wheel}, {"body", body}};
    bool ran = false;
    for (const auto &[name, run] : suites) if (which.empty() || which == name) run(), ran = true;
    if (!ran) return std::printf("no such suite\n"), 2;
    if (!failures) std::printf("ok\n");
    return failures ? 1 : 0;
}
