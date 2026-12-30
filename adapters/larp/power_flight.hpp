#pragma once
// The local player's own movement in powered flight and in a super jump: a pure model in the game's frame (metres, radians,
// heading counter-clockwise from +Y). The game module puts the player where it says every frame (powers_host.inl), so what
// the player feels does not depend on how the game moves a falling body. Tested in tests/power_tests.cpp.
#include "../../shared/power_state.hpp"
#include "body_sweep.hpp"
#include "native_pose.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <optional>
#include <utility>

namespace sixm::larp {

/// Two short presses of one key: down, up, down within windowMs. A held key is never a tap.
class DoubleTap {
  public:
    static constexpr std::uint64_t windowMs = 350, holdMs = 250;
    bool step(bool down, std::uint64_t now) {
        const bool pressed = down && !was_, released = !down && was_;
        was_ = down;
        if (pressed) {
            late_ = tapped_ && now - tapped_ > windowMs ? now - tapped_ : 0;
            const bool twice = tapped_ && now - tapped_ <= windowMs;
            pressedAt_ = now;
            tapped_ = 0;
            spent_ = twice;  // its release does not begin the next pair
            return twice;
        }
        if (released) tapped_ = !spent_ && now - pressedAt_ <= holdMs ? now : 0;
        return false;
    }
    /// The press just stepped came this long after a tap, too late to count with it; 0: no such press.
    std::uint64_t late() const { return late_; }
    /// Keys go elsewhere (a page, the chat): the next press starts afresh and one held through it counts for nothing.
    void clear(bool down) { was_ = down; tapped_ = 0; pressedAt_ = 0; }

  private:
    bool was_{}, spent_{};
    std::uint64_t pressedAt_{}, tapped_{}, late_{};
};

struct FlightInput {
    float forward{}, right{}, up{};  ///< -1..1
    bool boost{};
    float camYaw{}, camPitch{};      ///< radians, as the gameplay camera reads
};
/// Whether the game has the map loaded around a place, for callers that cannot tell.
struct MapLoaded {
    bool operator()(const Vec3f &) const { return true; }
};

class PowerPilot {
  public:
    enum class Mode : std::uint8_t { off, jump, flight };
    static constexpr float rootM = 1.03f;    ///< the body's origin above the floor it stands on
    static constexpr float radiusM = .6f;    ///< kept free around the origin in the direction of travel
    static constexpr float gravity = 22.f;   ///< of a super jump: a little over twice the earth's, or it floats
    static constexpr float cruiseShare = .4f, climbShare = .6f, landMps = 16.f, softMps = 4.f;
    static constexpr float launchMps = 19.f;  ///< the take-off
    static constexpr float flareM = 9.f;      ///< this near the ground a landing slows down

    Mode mode{Mode::off};
    Vec3f at{}, velocity{};
    float heading{};
    bool landing{};      ///< the player asked to land: down until there is ground
    bool diving{};       ///< straight down, fast, for a slam; up (space) ends it
    static constexpr float diveMps = 45.f;
    bool grounded{};     ///< this step ended on the ground (mode is off then)
    float impact{};      ///< how fast it came down on it (m/s)
    bool carrying{};     ///< a car or a person over the head: no room is kept there
    bool rescued{};      ///< this step brought it back from under the map
    bool slowed{};       ///< the map ahead is not loaded yet: it goes slowly

    void stop() { *this = PowerPilot{}; }
    /// Up to `height` metres from here; `run`: the velocity it had on the ground.
    void jump(Vec3f from, Vec3f run, float headingRad, float height, bool fromGround = false) {
        begin(Mode::jump, from, headingRad);
        leap_ = {run.x * 1.4f, run.y * 1.4f, std::sqrt(2.f * gravity * std::max(height, .5f))};
        velocity = fromGround ? Vec3f{run.x, run.y, 0} : leap_;
        windUp_ = fromGround ? power::windUpS : 0.f;
    }
    /// From the ground it crouches for windUpS and then shoots up; out of a jump or a fall it is flying at once.
    void fly(Vec3f from, Vec3f moving, float headingRad, bool fromGround = false) {
        begin(Mode::flight, from, headingRad);
        velocity = {moving.x, moving.y, fromGround ? 0.f : std::max(moving.z, 0.f) + 6.f};
        lift_ = fromGround ? 0.f : .35f;
        windUp_ = fromGround ? power::windUpS : 0.f;
    }
    bool boosting() const { return boosting_; }
    bool windingUp() const { return windUp_ > 0.f; }
    /// Down only where there is ground: found below, in the last step.
    bool canDive() const { return mode == Mode::flight && floor_.has_value(); }
    /// How long it has waited above a place without any ground (s).
    float waiting() const { return waits_; }
    /// One frame. `top`: the granted flight speed. `probe(from, to)`: what the line meets, nullopt: nothing (or not known).
    /// `loaded(place)`: false: the game has no map there yet.
    template <class Probe, class Loaded = MapLoaded> void step(float dt, const FlightInput &in, float top, Probe probe, Loaded loaded = {}) {
        grounded = rescued = slowed = false;
        if (mode == Mode::off) return;
        dt = std::clamp(std::isfinite(dt) ? dt : 0.f, 0.f, .1f);
        if (dt <= 0.f) return;
        const std::optional<ProbeHit> below = probe(at, Vec3f{at.x, at.y, at.z - SafePlace::farM});
        floor_ = below ? std::optional<float>(at.z - below->distance) : std::nullopt;
        const auto covered = [&] {
            const std::optional<ProbeHit> over = probe(Vec3f{at.x, at.y, at.z + SafePlace::overM}, Vec3f{at.x, at.y, at.z + rootM});
            return over && !(over->normal.z < -.3f);
        };
        if (safe_.lost(dt, at, floor_, covered) || (mode == Mode::jump && waits_ > 1.f && safe_.known())) return back(probe);
        if (windUp_ > 0.f) {  // feet on the ground; a take-off stops running
            const float k = mode == Mode::jump ? 1.f : std::exp(-dt / .1f);  // a running jump keeps its run
            velocity = {velocity.x * k, velocity.y * k, 0};
            windUp_ -= dt;
            lift_ = std::max(lift_, .01f);  // standing on the ground is no landing
            if (windUp_ > 0.f) {
            } else if (mode == Mode::jump) velocity = leap_, lift_ = 0;
            else velocity.z = launchMps, lift_ = power::launchS;
        } else if (mode == Mode::jump) steerJump(dt, in);
        else {
            if (landing && !diving) {
                settle_ = below && below->distance < flareM ? std::clamp((below->distance - rootM) * 2.4f + 1.8f, 1.8f, landMps) : landMps;
            }
            steerFlight(dt, in, std::max(top, 1.f));
        }
        careful(dt, probe, loaded);
        move(dt, probe);
        turn(dt, in);
    }

  private:
    float lift_{}, windUp_{}, settle_{landMps}, ramp_{}, kick_{}, drift_{};
    bool boosting_{};
    Vec3f leap_{};  ///< how a jump leaves the ground
    Vec3f wall_{};  ///< the unit normal of the wall it slides along; zero: none
    std::optional<float> floor_;  ///< the height of the ground below; none: not found
    SafePlace safe_;
    float waits_{};

    void begin(Mode m, Vec3f from, float headingRad) {
        const SafePlace kept = safe_;  // a flight out of a jump
        *this = PowerPilot{};
        safe_ = kept;
        mode = m;
        at = from;
        heading = headingRad;
    }
    static float approach(float v, float to, float by) { return v < to ? std::min(v + by, to) : std::max(v - by, to); }
    void steerJump(float dt, const FlightInput &in) {
        velocity.z = std::max(velocity.z - gravity * dt, -55.f);
        const float s = std::sin(in.camYaw), c = std::cos(in.camYaw);
        const float x = -s * in.forward + c * in.right, y = c * in.forward + s * in.right;
        if (std::hypot(x, y) > .1f) {
            velocity.x = approach(velocity.x, x * 12.f, 18.f * dt);
            velocity.y = approach(velocity.y, y * 12.f, 18.f * dt);
        }
    }
    // How it moves is what gives the flyer weight:
    //   speeding up   a push that grows for a quarter of a second; boost adds a hard kick first
    //   letting go    it runs on, slower and slower: 1.0 s and 12 m out of cruise, 1.8 s and 45 m out of a full boost
    //   turning       the way it goes swings round, slower the faster it is, and costs a little speed; a full turn-back brakes first
    //   hovering      never quite still
    static constexpr float pushMps2 = 30.f, boostMps2 = 42.f, kickMps2 = 55.f, kickS = .3f, rampS = .25f;
    static constexpr float dragMps2 = 12.f, dragPerS = .9f, turnMps2 = 85.f, turnRps = 3.2f, steerFromMps = 7.f, cornerMps2 = 18.f;
    void steerFlight(float dt, const FlightInput &in, float top) {
        lift_ = std::max(0.f, lift_ - dt);
        const float sy = std::sin(in.camYaw), cy = std::cos(in.camYaw), sp = std::sin(in.camPitch), cp = std::cos(in.camPitch);
        const bool boost = in.boost && in.forward > .1f && !landing && !diving;
        if (boost && !boosting_) kick_ = kickS;
        boosting_ = boost;
        kick_ = boost ? std::max(0.f, kick_ - dt) : 0.f;
        const float speed = top * (boost ? 1.f : cruiseShare);
        Vec3f want{(-sy * cp * in.forward + cy * in.right * .6f) * speed, (cy * cp * in.forward + sy * in.right * .6f) * speed,
                   sp * in.forward * speed + in.up * std::min(speed * climbShare, 25.f)};
        if (lift_ > 0.f) want.z = std::max(want.z, 6.f);
        if (diving && in.up > .1f) diving = false;
        if (diving) {
            want = {want.x * .15f, want.y * .15f, -std::min(top, diveMps)};
            lift_ = 0;
        } else if (landing) {
            want = {want.x * .3f, want.y * .3f, -settle_};
            if (in.up > .1f) landing = false;  // changed their mind
        }
        float n = std::hypot(want.x, want.y, want.z);
        if (n > top) want = {want.x * top / n, want.y * top / n, want.z * top / n}, n = top;
        const float v = std::hypot(velocity.x, velocity.y, velocity.z);
        const bool idle = n < .01f;
        if (idle && v < 2.f) {  // the breath of a hover: a slow, small loop
            drift_ += dt;
            want = {.07f * std::sin(drift_ * 1.1f), .07f * std::cos(drift_ * .8f), .15f * std::sin(drift_ * 1.5f)};
        } else drift_ = 0;
        const float brake = dragMps2 + dragPerS * v;
        ramp_ = n > v + .5f ? std::min(1.f, std::max(ramp_, .3f) + dt / rampS) : std::max(0.f, ramp_ - dt / rampS);
        const float push = ((boost ? boostMps2 : pushMps2) + (kick_ > 0.f ? kickMps2 : 0.f)) * ramp_;
        if (v > steerFromMps && n > steerFromMps && !diving && !landing) {
            Vec3f is{velocity.x / v, velocity.y / v, velocity.z / v};
            const Vec3f to{want.x / n, want.y / n, want.z / n};
            const float cos = std::clamp(is.x * to.x + is.y * to.y + is.z * to.z, -1.f, 1.f), off = std::acos(cos), sin = std::sin(off);
            if (sin > 1e-3f) {
                const float by = std::min(off * (1.f - std::exp(-dt / .14f)), std::min(turnRps, turnMps2 / v) * dt);
                const float a = std::sin(off - by) / sin, b = std::sin(by) / sin;
                is = {is.x * a + to.x * b, is.y * a + to.y * b, is.z * a + to.z * b};
            }
            const float ask = n * std::clamp((cos + .4f) / 1.3f, 0.f, 1.f);
            const float slows = cos < 0.f ? brake * 1.6f : n > .9f * v ? std::min(brake, cornerMps2) : brake;  // a turn is no braking
            const float to_ = ask > v ? v + std::min((ask - v) / .2f, push) * dt : v - std::min((v - ask) / .15f, slows) * dt;
            velocity = {is.x * to_, is.y * to_, is.z * to_};
        } else {
            const Vec3f d{want.x - velocity.x, want.y - velocity.y, want.z - velocity.z};
            const float len = std::hypot(d.x, d.y, d.z);
            const float most = diving ? 80.f : landing ? 45.f : n < v ? brake : push + 6.f;
            const float go = len > 0.f ? std::min({len / .18f, most, len / dt}) * dt / len : 0.f;
            velocity = {velocity.x + d.x * go, velocity.y + d.y * go, velocity.z + d.z * go};
        }
    }
    /// Back to the last safe place, at rest: a flyer hovers there, a jumper stands on its ground.
    template <class Probe> void back(Probe &probe) {
        const Vec3f safe = safe_.at();
        const float floor = safe_.floor();
        const bool jumped = mode == Mode::jump;
        begin(mode, safe, heading);
        rescued = true;
        if (jumped) {
            at.z = floor + rootM;
            mode = Mode::off;
            grounded = true;
        } else if (const float up = floor + rootM + 1.2f - at.z; up > 0.f && !probe(at, Vec3f{at.x, at.y, at.z + up + .9f})) {
            at.z += up;  // not so low that hovering there is a landing
        }
    }
    /// Where the ground is not found it does not go down any further, and it goes slowly towards a part of the map that the
    /// game has not loaded: nothing there would stop it.
    template <class Probe, class Loaded> void careful(float dt, Probe &probe, Loaded &loaded) {
        const float high = floor_ ? at.z - *floor_ : safe_.known() ? at.z - safe_.floor() : 1000.f;
        const float most = high > 40.f ? landMps : high > rootM + 1.f ? softMps : 0.f;
        waits_ = !floor_ && most == 0.f && velocity.z <= 0.f ? waits_ + dt : 0.f;
        if (!floor_) {
            diving = false;
            velocity.z = std::max(velocity.z, -most);
        }
        const float v = std::sqrt(dot(velocity, velocity)), cap = floor_ ? 8.f : 3.f;
        if (v <= cap || high > 40.f) return;
        const Vec3f to = plus(at, velocity, .5f);
        const float z = std::max(to.z, at.z);
        if (probe(Vec3f{to.x, to.y, z}, Vec3f{to.x, to.y, z - SafePlace::farM}) || loaded(to)) return;
        slowed = true;
        const float k = std::max(v - 90.f * dt, cap) / v;
        velocity = {velocity.x * k, velocity.y * k, velocity.z * k};
    }
    /// A line ahead does not see a wall it nearly runs along: beside a known one it looks sideways too, stays parallel, and is
    /// eased out to the full distance.
    template <class Probe> void besideWall(float dt, Probe &probe) {
        const Vec3f m = wall_;
        if (m.x == 0 && m.y == 0) return;
        const float look = radiusM + .1f;
        const std::optional<ProbeHit> hit = probe(at, Vec3f{at.x - m.x * look, at.y - m.y * look, at.z - m.z * look});
        if (!hit) { wall_ = {}; return; }
        velocity = along(velocity, m);
        const float out = std::min(radiusM - hit->distance, 3.f * dt);
        if (out <= 0.f) return;
        const float room = out + .3f;  // not through what is on the other side
        if (!probe(at, Vec3f{at.x + m.x * room, at.y + m.y * room, at.z + m.z * room})) at = {at.x + m.x * out, at.y + m.y * out, at.z + m.z * out};
    }
    template <class Probe> void move(float dt, Probe &probe) {
        besideWall(dt, probe);
        // Upright when slow, lying along its way with the arms out when fast.
        const float lies = std::clamp((std::sqrt(dot(velocity, velocity)) - 12.f) / 20.f, 0.f, 1.f);
        const float head = .3f * (1.f - lies) * std::clamp(velocity.z, 0.f, 1.f);
        const BodySize body = carrying ? BodySize{radiusM, .35f, .35f, .35f} : BodySize{radiusM + .45f * lies + head, .75f - .4f * lies, .5f - .15f * lies, .35f};
        at = sweep(at, Vec3f{velocity.x * dt, velocity.y * dt, velocity.z * dt}, body, probe, [&](const Vec3f *m) {
            if (!m) { velocity = {}; return; }
            if (m->z > .5f) impact = std::max(impact, -velocity.z);
            else if (m->z > -.5f) wall_ = *m;
            velocity = along(velocity, *m);
        });
        // The floor under the body.
        const std::optional<ProbeHit> floor = probe(at, Vec3f{at.x, at.y, at.z - rootM - .15f});
        if (!floor) { impact = 0; return; }
        const float up = rootM - floor->distance;  // below zero: the feet are a little above it
        if (up > 0.f) {  // lifted onto it, not through what is above
            const std::optional<ProbeHit> roof = probe(at, Vec3f{at.x, at.y, at.z + up + .3f});
            at.z += roof ? std::clamp(roof->distance - .3f, 0.f, up) : up;
        }
        if (velocity.z > .5f || lift_ > 0.f) return;
        impact = std::max(impact, -velocity.z);
        if (mode == Mode::jump || landing || diving || std::hypot(velocity.x, velocity.y) < softMps) {
            if (up < 0.f) at.z += up;  // stands on it, not a step above
            mode = Mode::off;
            grounded = true;
            velocity = {};
        } else {
            velocity.z = std::max(velocity.z, 0.f);  // skims along it
        }
    }
    void turn(float dt, const FlightInput &in) {
        const float ground = std::hypot(velocity.x, velocity.y);
        const float want = ground > 3.f ? std::atan2(-velocity.x, velocity.y) : in.camYaw;
        const float off = std::remainder(want - heading, 2.f * std::numbers::pi_v<float>);
        const float most = (mode == Mode::flight ? 4.5f : 7.f) * dt;
        heading = std::remainder(heading + std::clamp(off * (1.f - std::exp(-dt / .12f)), -most, most), 2.f * std::numbers::pi_v<float>);
    }
};

/// What a super-jumping body does: the stretched body of the sky dive task, leaning forward on the way up, straightening on
/// the way down, on its feet just before the ground. The game's own jump cannot play here: it wants the ground and the gravity
/// that a body placed every frame does not have (tried in game 2026-12-24). Worked out from the path, so the jumper and
/// everybody who sees the jump get the same.
class JumpPose {
  public:
    enum class Do : std::uint8_t { nothing, dive, stand };
    static constexpr std::uint64_t feetMs = 300;  ///< before it is down again: the task takes a moment to let go
    static constexpr float leanDeg = 25.f, fallDeg = 8.f, turnDps = 150.f;

    /// `elapsed`: since the jump began. `up`: metres a second.
    Do step(std::uint64_t elapsed, float up, float dt) {
        const bool falling = up <= 0.f;
        if (falling && !apex_) apex_ = std::max<std::uint64_t>(elapsed, 1);
        // Down takes as long as up. Somebody who comes into view while falling has no apex to go by: on its feet at once.
        const bool stand = apex_ && (!begun_ || elapsed + feetMs >= 2 * apex_);
        const float want = stand ? 0.f : falling ? -fallDeg : -leanDeg * std::clamp(up / 12.f, .3f, 1.f);
        pitch_ += std::clamp(want - pitch_, -turnDps * dt, turnDps * dt);
        const bool first = !std::exchange(begun_, true);
        if (stand && !stood_) return stood_ = true, Do::stand;
        return first ? Do::dive : Do::nothing;
    }
    bool begun() const { return begun_; }
    float pitch() const { return pitch_; }

  private:
    bool begun_{}, stood_{};
    std::uint64_t apex_{};
    float pitch_{};
};

/// Where the camera stood from the body when the jump began, kept while it lasts: the game's own camera is left behind by a
/// body that goes up at 25 m/s and shows its legs (seen in game, 2026-12-24). The player goes on turning it.
class BodyCamera {
  public:
    static constexpr float nearestM = .8f, furthestM = 12.f, followS = .04f, flightFollowS = .022f;
    /// False: a first-person view or one from far away, which stays the game's.
    bool begin(Vec3f body, Vec3f camera, float yaw, float pitch) {
        const Vec3f d{camera.x - body.x, camera.y - body.y, camera.z - body.z};
        const float far_ = std::hypot(d.x, d.y, d.z);
        if (!(far_ >= nearestM && far_ <= furthestM) || !std::isfinite(yaw) || !std::isfinite(pitch)) return false;
        const Axes a = axes(yaw, pitch);
        own_ = {dot(d, a.right), dot(d, a.forward), dot(d, a.up)};
        centre_ = body_ = body;
        return true;
    }
    /// Its place from the body eased to `own` (right, forward, up of the view), by `share` of what is left.
    void toward(const Vec3f &own, float share) {
        own_ = {own_.x + (own.x - own_.x) * share, own_.y + (own.y - own_.y) * share, own_.z + (own.z - own_.z) * share};
    }
    /// The body was put somewhere else: the camera goes with it.
    void carry(const Vec3f &by) {
        centre_ = {centre_.x + by.x, centre_.y + by.y, centre_.z + by.z}, body_ = {body_.x + by.x, body_.y + by.y, body_.z + by.z};
    }
    /// `follow`: how far it lags, in seconds of the body's way. `back`: metres further away than where it began.
    Vec3f at(Vec3f body, float yaw, float pitch, float dt, float follow = followS, float back = 0) {
        // The exact answer for a body that moved evenly in this frame: an uneven frame rate does not make the picture shake.
        if (dt > 1e-5f) {
            const float e = std::exp(-dt / follow), r = follow / dt;
            const auto one = [&](float c, float was, float is) { const float lag = (is - was) * r; return is - lag + (c - was + lag) * e; };
            centre_ = {one(centre_.x, body_.x, body.x), one(centre_.y, body_.y, body.y), one(centre_.z, body_.z, body.z)};
            body_ = body;
        }
        const Vec3f off{own_.x, own_.y - back, own_.z + back * .08f};
        const Axes a = axes(yaw, pitch);
        return {centre_.x + a.right.x * off.x + a.forward.x * off.y + a.up.x * off.z,
                centre_.y + a.right.y * off.x + a.forward.y * off.y + a.up.y * off.z,
                centre_.z + a.right.z * off.x + a.forward.z * off.y + a.up.z * off.z};
    }

  private:
    struct Axes { Vec3f right, forward, up; };
    static Axes axes(float yaw, float pitch) {
        const float sy = std::sin(yaw), cy = std::cos(yaw), sp = std::sin(pitch), cp = std::cos(pitch);
        return {{cy, sy, 0}, {-sy * cp, cy * cp, sp}, {sy * sp, -cy * sp, cp}};
    }
    static float dot(const Vec3f &a, const Vec3f &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
    Vec3f own_{}, centre_{}, body_{};
};

/// Whether the game's camera still turns with the player's hand while a script camera is shown over it. Steering needs that.
class LookCheck {
  public:
    static constexpr float handS = .35f, stillDeg = .5f;
    /// `x`: the look control to the sides, -1..1 (up and down has a stop, where it rightly stands still). True: the player turned it for handS and nothing moved.
    bool stuck(float x, float yaw, float pitch, float dt) {
        const bool first = !std::exchange(known_, true);
        const float moved = first ? 0.f : std::abs(std::remainder(yaw - yaw_, 2.f * std::numbers::pi_v<float>)) + std::abs(pitch - pitch_);
        yaw_ = yaw, pitch_ = pitch;
        moved_ += moved;
        if (std::abs(x) > .04f) hand_ += std::clamp(dt, 0.f, .1f);
        if (moved_ > stillDeg * 0.01745329f) hand_ = moved_ = 0;
        return hand_ > handS;
    }

  private:
    bool known_{};
    float yaw_{}, pitch_{}, hand_{}, moved_{};
};

/// What speed does to the flyer's own picture: further back, a wider view, a slight tremble, a lean into the turn. Eased,
/// so it swells and settles. Only the flyer's own screen: it changes nothing that others see.
class SpeedView {
  public:
    static constexpr float backM = 2.6f, wideDeg = 12.f, boostDeg = 9.f, leanDeg = 7.f, trembleDeg = .22f, kickDeg = .9f;
    struct View { float back{}, wide{}, roll{}, shakeYaw{}, shakePitch{}, dip{}; };  ///< back, dip: metres; the rest degrees
    View step(float speed, bool boosting, float turnRadPerS, float dt) {
        dt = std::clamp(std::isfinite(dt) ? dt : 0.f, 0.f, .1f);
        const float t = std::clamp((speed - 12.f) / 50.f, 0.f, 1.f), s = t * t * (3.f - 2.f * t);
        if (boosting && !was_) kick_ = 1.f;
        was_ = boosting;
        kick_ *= std::exp(-dt / .18f);
        back_.step(backM * s + (boosting ? .7f : 0.f), boosting ? 4.f : 3.f, dt);
        wide_.step(wideDeg * s + (boosting ? boostDeg : 0.f), boosting ? 7.f : 3.5f, dt);
        lean_.step(std::clamp(turnRadPerS * 4.5f * s, -leanDeg, leanDeg), 5.f, dt);
        dip_.step(0.f, 11.f, dt);
        time_ += dt;
        const float tremble = trembleDeg * std::clamp((speed - 35.f) / 30.f, 0.f, 1.f) + kickDeg * kick_;
        return {back_.at, wide_.at, lean_.at, tremble * (.6f * std::sin(time_ * 41.f) + .4f * std::sin(time_ * 67.f + 1.f)),
                tremble * (.6f * std::sin(time_ * 47.f + 2.f) + .4f * std::sin(time_ * 73.f)), dip_.at};
    }
    /// The ground takes the blow: the picture sinks and comes up again, further after a hard landing. `mps`: how fast it came down.
    void land(float mps) { dip_.speed = std::clamp(mps, 1.5f, 25.f) * .45f; }
    static constexpr std::uint64_t landMs = 450;
    void reset() { *this = SpeedView{}; }

  private:
    power::Weighted back_, wide_, lean_, dip_;
    float kick_{}, time_{};
    bool was_{};
};

}  // namespace sixm::larp
