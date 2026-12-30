// The camera behind a hovering bike (adapters/larp/follow_camera.hpp).
#include "adapters/larp/follow_camera.hpp"
#include "shared/hover_rocket.hpp"

#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace sixm::larp;
static constexpr float pi = std::numbers::pi_v<float>, deg = 180.f / pi;
static void check(bool ok, const std::string &what) {
    if (!ok) throw std::runtime_error(what);
}
static float around(float a) { return std::remainder(a, 2 * pi); }
static std::string str(float v) { return std::to_string(v); }
static float apart(const Vec3f &a, const Vec3f &b) { return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z); }

/// A bike in the air, the game's camera (it does not swing behind it) and the player's hand.
struct Scene {
    FollowCamera cam;
    FollowCamera::In in;
    FollowCamera::Out out;
    float dt = 1 / 60.f, hand = 0, handUp = 0;  // hand: radians a second
    bool gameTurns = true, mirror = false, control = true;
    std::function<std::optional<ProbeHit>(const Vec3f &, const Vec3f &)> world = [](const Vec3f &, const Vec3f &) { return std::nullopt; };
    /// The game's camera 5 m from the rider, looking along `game`; the bike's nose along `nose`.
    bool start(float nose, float game, float metres = 5) {
        in.head = {100, 200, 30}, in.yaw = nose, in.gameYaw = game, in.gamePitch = -.05f;
        const Vec3f eye{100 + std::sin(game) * metres, 200 - std::cos(game) * metres, 30.6f};
        if (!cam.begin(in.head, eye, game, in.gamePitch)) return false;
        out = cam.step(in, 0, world);
        return true;
    }
    void run(float seconds, const std::function<void()> &each = [] {}) {
        for (int i = 0, n = int(std::lround(seconds / dt)); i < n; ++i) {
            in.yaw = around(in.yaw + in.turn * -dt);
            in.head.x -= std::sin(in.yaw) * in.speed * dt, in.head.y += std::cos(in.yaw) * in.speed * dt;
            in.lookX = control ? -hand / 3 : 0, in.lookY = control ? -handUp / 3 : 0;
            if (gameTurns) in.gameYaw = around(in.gameYaw + hand * dt), in.gamePitch += handUp * dt;
            if (mirror) in.gameYaw = out.yaw, in.gamePitch = out.pitch;
            out = cam.step(in, dt, world);
            each();
        }
    }
    float off() const { return around(out.yaw - in.yaw) * deg; }
    /// Where a point stands in the picture: degrees right of and above its middle.
    std::pair<float, float> seen(const Vec3f &p) const {
        const Vec3f d{p.x - out.eye.x, p.y - out.eye.y, p.z - out.eye.z};
        const float sy = std::sin(out.yaw), cy = std::cos(out.yaw), sp = std::sin(out.pitch), cp = std::cos(out.pitch);
        const float r = d.x * cy + d.y * sy, f = -d.x * sy * cp + d.y * cy * cp + d.z * sp, u = d.x * sy * sp - d.y * cy * sp + d.z * cp;
        return {std::atan2(r, f) * deg, std::atan2(u, f) * deg};
    }
};

static void begins() {
    Scene s;
    check(s.start(0, 70 / deg), "it takes over the game's picture");
    const Vec3f eye{100 + std::sin(70 / deg) * 5, 200 - std::cos(70 / deg) * 5, 30.6f};
    check(apart(s.out.eye, eye) < .01f && std::abs(around(s.out.yaw - 70 / deg)) < 1e-4f && std::abs(s.out.pitch + .05f) < 1e-4f && s.out.wide == 0, "the first picture is the game's own");
    // 70 degrees to the side, as in the clips of 2026-12-25: it comes behind without a jump or a jerk.
    Vec3f was = s.out.eye;
    float yaw = s.out.yaw, rate = 0, jump = 0, jerk = 0, before = std::abs(s.off());
    s.run(3, [&] {
        jump = std::max(jump, apart(s.out.eye, was)), was = s.out.eye;
        const float now = around(s.out.yaw - yaw) / s.dt;
        jerk = std::max(jerk, std::abs(now - rate)), rate = now, yaw = s.out.yaw;
        check(std::abs(s.off()) <= before + .01f, "never further round");
        before = std::abs(s.off());
    });
    check(jump < .35f, "the eye moves at most " + str(jump) + " m in a frame");
    check(jerk < .9f, "it sets out softly: " + str(jerk));
    check(std::abs(s.off()) < 1, "it is behind the bike: " + str(s.off()));
    const Vec3f d{s.out.eye.x - s.in.head.x, s.out.eye.y - s.in.head.y, s.out.eye.z - s.in.head.z};
    check(d.y < -5.5f && d.y > -7 && std::abs(d.x) < .2f && d.z > .8f && d.z < 1.8f, "behind and slightly above: " + str(d.y) + " " + str(d.z));

    Scene back;  // looking the bike in the face
    back.start(0, pi);
    back.run(4);
    check(std::abs(back.off()) < 2, "also from straight ahead");
    Scene first, away;
    check(!first.start(0, 0, .3f) && !away.start(0, 0, 60), "a first-person or a far view stays the game's");
}

static void turns() {
    // The bike's fastest turn and a rocket fired in it: at least a second of its flight is in the picture (50 degrees high, 79 wide).
    for (const float speed : {15.f, 40.f, 75.f})
        for (const float turn : {-2.45f, 2.45f}) {
            Scene s;
            s.start(0, 0);
            s.in.speed = speed;
            s.run(2);
            s.in.turn = turn;
            s.run(1.5f);
            check(std::abs(s.off()) < 24, "in the sharpest turn it is " + str(s.off()) + " degrees behind");
            const Vec3f nose{-std::sin(s.in.yaw), std::cos(s.in.yaw), 0};
            for (float t = .1f; t < 1; t += .1f) {
                const float m = float(sixm::hover::RocketRule::speed) * t;
                const auto [x, y] = s.seen({s.in.head.x + nose.x * m, s.in.head.y + nose.y * m, s.in.head.z - .7f});
                check(std::abs(x) < 36 && std::abs(y) < 23, "a rocket is in the picture after " + str(t) + " s: " + str(x) + " " + str(y));
            }
            s.in.turn = 0;
            s.run(1.5f);
            check(std::abs(s.off()) < 1, "straight on again it is behind it");
        }
    for (const float pitch : {-.56f, .56f}) {
        Scene s;
        s.start(0, 0);
        s.in.pitch = pitch, s.in.speed = 40;
        s.run(3);
        const auto [x, y] = s.seen({s.in.head.x, s.in.head.y + std::cos(pitch) * 80, s.in.head.z + std::sin(pitch) * 80});
        check(std::abs(x) < 3 && std::abs(y) < 21, "climbing and diving, the way ahead is in the picture: " + str(y));
    }
}

static void hand() {
    Scene s;
    s.start(0, 0);
    s.run(2);
    s.hand = 1.5f;
    s.run(1);
    check(std::abs(s.off() - 1.5f * deg) < 6, "the player turns it: " + str(s.off()));
    s.hand = 0;
    const float left = s.off();
    s.run(FollowCamera::pauseS - .1f);
    check(std::abs(s.off() - left) < .5f, "it stays there for a while");
    float was = s.out.yaw, most = 0;
    s.run(3, [&] { most = std::max(most, std::abs(around(s.out.yaw - was)) / s.dt), was = s.out.yaw; });
    check(std::abs(s.off()) < 2 && most < 5, "then it comes back, gently: " + str(most));

    Scene held;  // a long look to the side in a turn: it is never pulled away
    held.start(0, 0);
    held.run(1);
    held.hand = .4f, held.in.turn = -.5f;
    const float from = held.out.yaw;
    held.run(3);
    check(std::abs(around(held.out.yaw - from) - 1.2f) < .1f, "while the hand turns, only the hand turns it: " + str(around(held.out.yaw - from)));

    Scene touch;  // a mouse that is only touched does not stop it
    touch.start(0, 1);
    int n = 0;
    touch.run(3, [&] { touch.hand = ++n % 40 == 0 ? .15f : 0.f; });
    check(std::abs(touch.off()) < 3, "a touched mouse is no look round: " + str(touch.off()));

    Scene page;  // a page has the mouse
    page.start(0, 0);
    page.run(1);
    page.in.mayLook = false, page.hand = 2;
    page.run(1);
    check(std::abs(page.off()) < 1, "the mouse of the chat does not turn it");

    Scene up;
    up.start(0, 0);
    up.run(1);
    up.handUp = 3;
    up.run(2);
    check(up.out.pitch < 1.05f, "not over the top");
}

static void odd() {
    Scene still;  // the game's camera does not move under a script camera
    still.gameTurns = false;
    still.start(0, 0);
    still.run(1);
    still.hand = 2;
    still.run(1.5f);
    check(still.cam.turnsItself() && still.off() > 40, "then the look control turns it: " + str(still.off()));
    still.hand = 0;
    still.run(5);
    check(std::abs(still.off()) < 2, "and it comes back");

    Scene mirror;  // the game hands back this camera when asked for its own
    mirror.mirror = true;
    mirror.start(0, 1.2f);
    mirror.run(4);
    check(std::abs(mirror.off()) < 2, "its own movement is nobody's hand: " + str(mirror.off()));

    Scene mute;  // the look control reads nothing: the game's camera tells
    mute.control = false;
    mute.start(0, 0);
    mute.run(1);
    mute.hand = 1.5f;
    mute.run(1);
    check(mute.off() > 70, "a hand that only the game's camera shows: " + str(mute.off()));

    Scene put;  // placed somewhere else
    put.start(0, 0);
    put.run(2);
    put.in.head = {900, -300, 12};
    put.run(put.dt);
    check(apart(put.out.eye, put.in.head) < 8, "it goes with a bike that is placed somewhere else");
}

static void boost() {
    Scene s;
    s.start(0, 0);
    s.in.speed = 45;
    s.run(4);
    const float metres = apart(s.out.eye, s.in.head), wide = s.out.wide;
    s.in.boosting = true;
    float last = metres, step = 0;
    s.run(3, [&] {
        s.in.speed = std::min(75.f, s.in.speed + 40 * s.dt);
        const float m = apart(s.out.eye, s.in.head);
        step = std::max(step, std::abs(m - last)), last = m;
    });
    check(last > metres + .4f && last < metres + 2.5f && s.out.wide > wide + 4 && s.out.wide < 18, "boost: further away and wider: " + str(metres) + " " + str(last) + ", " + str(s.out.wide));
    check(step < .1f, "without a jump: " + str(step));
}

/// Straight on at full speed the picture turns by nothing at all; a boost jolts it once and it is quiet again.
static void quiet() {
    Scene s;
    s.start(0, 0);
    s.in.speed = 55;
    s.run(4);
    auto trembles = [&](float seconds) {
        float yaw = s.out.yaw, pitch = s.out.pitch, most = 0;
        s.run(seconds, [&] { most = std::max({most, std::abs(around(s.out.yaw - yaw)), std::abs(s.out.pitch - pitch)}), yaw = s.out.yaw, pitch = s.out.pitch; });
        return most * deg;
    };
    const float plain = trembles(3);
    check(plain < .002f, "no trembling at speed: " + str(plain));
    s.in.boosting = true;
    const float jolt = trembles(.5f);
    (void)trembles(1.5f);
    const float after = trembles(2);
    check(jolt > .005f && jolt < .5f && after < .01f, "a boost is felt once: " + str(jolt) + ", then " + str(after));
}

/// A lamp post between the camera and the rider as the bike goes by it: no jump in and out. One that stays there counts.
static void poles() {
    Scene s;
    float pole = 1e9f;  // y of a post 0.3 m thick across the way
    s.world = [&](const Vec3f &a, const Vec3f &b) -> std::optional<ProbeHit> {
        const float front = pole + .15f, back = pole - .15f, all = apart(a, b);
        if (a.y > front && b.y < front) return ProbeHit{all * (a.y - front) / (a.y - b.y), {0, 1, 0}};
        if (a.y < back && b.y > back) return ProbeHit{all * (back - a.y) / (b.y - a.y), {0, -1, 0}};
        return std::nullopt;
    };
    s.start(0, 0);
    for (const float speed : {8.f, 25.f, 60.f})
        for (const float fps : {30.f, 60.f, 120.f}) {
            s.dt = 1 / fps, s.in.speed = speed, pole = 1e9f;
            s.run(4);
            float was = apart(s.out.eye, s.in.head), step = 0;
            pole = s.in.head.y + 5;
            s.run(2.5f, [&] { const float m = apart(s.out.eye, s.in.head); step = std::max(step, std::abs(m - was)), was = m; });
            check(step < .05f, "a post that goes by at " + str(speed) + " m/s does not move it: " + str(step));
        }
    s.in.speed = 0;
    s.run(2);
    pole = s.in.head.y - 2;
    s.run(1);
    check(s.out.eye.y > pole + .15f, "a post that stays between them does");
}

static void walls() {
    // A wall across the way behind the bike, and the ground.
    Scene s;
    float wall = -1e9f, floor = 0;
    s.world = [&](const Vec3f &a, const Vec3f &b) -> std::optional<ProbeHit> {
        std::optional<ProbeHit> hit;
        const float all = apart(a, b);
        if (a.y > wall && b.y < wall) hit = ProbeHit{all * (a.y - wall) / (a.y - b.y), {0, 1, 0}};
        if (a.z > floor && b.z < floor) {
            const ProbeHit h{all * (a.z - floor) / (a.z - b.z), {0, 0, 1}};
            if (!hit || h.distance < hit->distance) hit = h;
        }
        return hit;
    };
    s.start(0, 0);
    s.run(2);
    const float open = apart(s.out.eye, s.in.head);
    wall = s.in.head.y - 2;
    s.run(s.dt);
    check(s.out.eye.y > wall + .2f, "in front of the wall at once");
    s.run(1, [&] { check(s.out.eye.y > wall + .2f, "and it stays there"); });
    wall = -1e9f;
    float was = apart(s.out.eye, s.in.head), step = 0;
    s.run(2, [&] { const float m = apart(s.out.eye, s.in.head); step = std::max(step, m - was), was = m; });
    check(step < .2f && std::abs(was - open) < .1f, "free again it goes back out without a jump: " + str(step));
    // Low over the ground, the nose up and down, looked at from below by hand.
    for (const float high : {.9f, 1.3f, 2.f})
        for (const float up : {-1.f, 0.f, 1.5f}) {
            Scene g;
            g.world = s.world;
            g.start(0, 0);
            g.in.head.z = high, g.in.pitch = .5f;
            g.handUp = up;
            g.run(2, [&] { check(g.out.eye.z > .2f, "not in the ground: " + str(g.out.eye.z)); });
        }
}

static void rates() {
    std::optional<Scene> first;
    for (const float fps : {24.f, 60.f, 165.f}) {
        Scene s;
        s.dt = 1 / fps;
        s.start(0, 1.2f);
        s.in.speed = 40, s.in.turn = 1;
        s.run(1);
        if (!first) first = s;
        check(std::abs(around(s.out.yaw - first->out.yaw)) * deg < 5, "the same at every frame rate: " + str(s.off()) + " and " + str(first->off()));
    }
    // An uneven frame rate does not shake the bike in the picture.
    Scene s;
    s.start(0, 0);
    s.in.speed = 40;
    s.run(4);
    float least = 1e9f, most = 0;
    for (int i = 0; i < 200; ++i) {
        s.dt = i % 3 ? .009f : .031f;
        s.run(s.dt, [&] { const float m = apart(s.out.eye, s.in.head); least = std::min(least, m), most = std::max(most, m); });
    }
    check(most - least < .05f, "it keeps its distance: " + str(most - least));
    check(seenFrom(5, 20, 5) == 1 && seenFrom(60, 20, 5) == 3 && seenFrom(900, 20, 5) == 5 && seenFrom(NAN, 20, 5) == 1, "a flame far away is drawn bigger");
}

int main() try {
    begins(), turns(), hand(), odd(), boost(), quiet(), poles(), walls(), rates();
    std::cout << "ok follow camera\n";
    return 0;
} catch (const std::exception &e) {
    std::cerr << "FAILED: " << e.what() << "\n";
    return 1;
}
