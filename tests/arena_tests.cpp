// The arena's shared rules (shared/arena.hpp): the same piece stands at the same place on the server and in every game.
#include "shared/arena.hpp"
#include <cstdio>
using namespace sixm::arena;
static int failed = 0;
static void check(bool ok, const char *what) { if (!ok) ++failed, std::fprintf(stderr, "failed: %s\n", what); }
static bool near(float a, float b, float e = .01f) { return std::abs(a - b) <= e; }
int main() {
    Piece p{.id = 1, .kind = Kind::beam, .at = {0, 0, 1}};
    p.motion = {.type = Motion::Type::spin, .rate = 90, .from = 1000};
    check(near(poseAt(p, 500).yaw, 0) && near(poseAt(p, 2000).yaw, 90) && near(std::abs(poseAt(p, 3000).yaw), 180), "spin: 90 degrees a second from its start");
    check(near(poseAt(p, 1000 + 4000LL * 900000).yaw, 0, .05f), "spin: exact after an hour");
    p.at = {5, 0, 1}, p.motion.pivot = {0, 0, 1};
    check(near(poseAt(p, 2000).at.x, 0) && near(poseAt(p, 2000).at.y, 5), "spin: round a pivot");
    p.at = {}, p.motion = {.type = Motion::Type::slide, .by = {10, 0, 0}, .periodMs = 4000, .from = 0};
    check(near(poseAt(p, 2000).at.x, 10) && near(poseAt(p, 4000).at.x, 0) && near(poseAt(p, 1000).at.x, 5), "slide: there and back");
    p.motion = {.type = Motion::Type::move, .by = {0, 0, 6}, .periodMs = 1000, .from = 0};
    check(near(poseAt(p, 500).at.z, 3) && near(poseAt(p, 9000).at.z, 6), "move: once, and it stays");
    p.motion = {.type = Motion::Type::tilt, .by = {10, -4, 0}, .periodMs = 1000, .from = 1000, .was = {2, 0, 0}};
    check(near(poseAt(p, 0).pitch, 2) && near(poseAt(p, 5000).pitch, 10) && near(poseAt(p, 5000).roll, -4), "tilt: from its lean to the next");
    Piece t{.id = 2, .kind = Kind::tile, .at = {8, 8, 0}};
    check(standsOn(t, {9.9f, 8, .1f}, 0) && !standsOn(t, {10.5f, 8, 0}, 0) && !standsOn(t, {8, 8, 1.4f}, 0) && !standsOn(t, {8, 8, -2}, 0), "standing: its top face only");
    t.before = State::crack, t.state = State::fall, t.stateFrom = 700;
    check(standsOn(t, {8, 8, 0}, 699) && !standsOn(t, {8, 8, 0}, 700), "standing: until it falls");
    Piece lean{.id = 3, .kind = Kind::slab, .pitch = 45};
    check(standsOn(lean, {0, 3, 3}, 0) && !standsOn(lean, {0, 3, 0}, 0) && !standsOn(lean, {0, -3, 0}, 0), "standing: on a leaning piece by its plane");
    const Frame f{{100, 200, 300}, 90};
    const V3 w = f.toWorld({10, 0, 2}), back = f.toStage(w);
    check(near(w.x, 100) && near(w.y, 210) && near(w.z, 302) && near(back.x, 10) && near(back.y, 0), "frame: to the world and back");
    check(kindOf("tile") == Kind::tile && !kindOf("moon") && number(colourNames, "cyan") == 4 && !number(symbolNames, ""), "names");
    if (!failed) std::puts("passed all");
    return failed != 0;
}
