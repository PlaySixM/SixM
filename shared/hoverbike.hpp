#pragma once
// Skyhook hoverbike, the pure part: how it hovers, flies, boosts, brakes and lands, and what one byte tells other
// players about it. No game calls, no clock, no allocation: the game module feeds it what it measured this frame and
// writes the velocity and rotation it returns (adapters/larp/vehicle_host.inl). Tests: tests/hoverbike.cpp.
//
// The tuning values and some of the handling rules come from gta6-oppressor-mk2, MIT, Copyright (c) 2026 kotelkonrad
// (THIRD_PARTY_NOTICES.md, third_party/gta6-hoverbike/LICENSE). The code is SixM's own.
//
// Fixed step: the model owns a body that moves in steps of 1/120 s whatever the frame rate, and what a frame shows is
// blended between the last two steps. So 30, 60 and 144 fps fly the same path. The game keeps resolving contacts: the
// host writes a velocity that follows the body, and a body the world holds back gives way (Flight::giveWay).
//
// Frame: metres, x east, y north, z up. yaw: radians, counter-clockwise from +Y (forward = -sin, cos), as the game's
// heading. pitch: nose up +. bank: right side down +.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace sixm::hover {

inline constexpr double stepS = 1.0 / 120.0;
inline constexpr float gravity = 9.81f;

/// What the server allows this rider (tag 20 speed, tag 26 flags). Nothing here is on unless the server says so.
struct Grant {
    enum : std::uint8_t { hover = 1, rockets = 2, homing = 4, flares = 8, known = 15 };
    std::uint8_t flags{};
    float speed{};  ///< m/s, the top speed with boost (15..75)
    bool may(std::uint8_t what) const { return (flags & hover) && (flags & what) == what; }
};

/// What everybody else is told besides the pose, in one byte (tag 25), only when it changes. "Hover is on" is the
/// existing flying flag (tag 21) and "boost burns" the existing tag 22, so clients without tag 25 still show both.
struct State {
    enum : std::uint8_t { airborne = 1, blades = 2, airbrake = 4, wall = 8, flagMask = 15 };
    std::uint8_t flags{};
    std::int8_t throttle{};  ///< -7 (full reverse) .. 7 (full forward)
    bool operator==(const State &) const = default;

    std::uint8_t pack() const { return std::uint8_t((flags & flagMask) | (std::uint8_t(throttle & 15) << 4)); }
    static bool valid(std::uint8_t b) { return (b >> 4) != 8; }  // -8 is never written
    static State unpack(std::uint8_t b) {
        const int t = b >> 4;
        return {std::uint8_t(b & flagMask), std::int8_t(t > 7 ? t - 16 : t)};
    }
    float push() const { return float(throttle) / 7.f; }
};

struct Tuning {
    float hoverHeight = .90f, waterExtra = .20f;    ///< metres between the entity origin's rest height and the surface
    float spring = 40.f, damping = 11.f;            ///< the cushion
    float bob = .025f, bobRate = 2.2f;
    float roadShare = .96f, airShare = .80f;        ///< of the granted top speed, without boost
    float accel = 28.f, reverseAccel = 14.f, reverseTop = 10.f, easeDown = 12.f;
    float boostAccel = 45.f, boostS = 1.15f, rechargePerS = .35f, rechargeFlying = .20f;
    float climb = 12.f, dive = 14.5f, sink = 1.05f, verticalAccel = 30.f, verticalRate = 5.f;
    float diveAccel = 8.5f;
    float coast = .55f, grip = 4.0f, airbrake = 3.2f;  ///< exponential rates per second
    float yawRate = 2.45f, yawResponse = 9.f, brakeTurn = 1.35f, fastTurn = .45f;
    float maxPitch = .56f, maxBank = .52f, attitudeRate = 9.f;
    float takeOff = 1.65f, touchDown = .85f;        ///< above the cushion: airborne from, and back on it below
    float bladesOut = 1.25f, bladesIn = .60f, bladeS = .45f;
    float softLanding = 16.f;                       ///< m/s2, how hard a dive is caught above the ground
    float wallStop = 1.1f, wallNear = 2.4f, wallHold = 3.0f;
    float knockMps = 24.f;                          ///< speed lost in one contact that throws the rider
};

struct Input {
    float throttle{};  ///< -1 reverse .. 1
    float steer{};     ///< 1 = right
    float climb{};     ///< 1 = up, -1 = down
    bool airbrake{}, boost{}, toggle{};
};

/// The ground or water under the bike this frame, as a plane, so the steps inside one frame follow a slope too.
struct Surface {
    bool known{}, water{};
    double x{}, y{}, z{};        ///< a point of it
    float nx{}, ny{}, nz{1.f};   ///< its normal, up
    double at(double px, double py) const { return nz > .2f ? z - ((px - x) * nx + (py - y) * ny) / nz : z; }
};

struct Wall {
    bool known{};
    float distance{};   ///< metres from the bike's origin to the wall, along the way to it
    float nx{}, ny{};   ///< horizontal unit normal, towards the bike
};

/// What the game says about the bike at the start of the frame.
struct Observed {
    double x{}, y{}, z{};
    float yaw{};
    float vx{}, vy{}, vz{};
};

struct Body {
    double x{}, y{}, z{};
    float yaw{}, yawSpeed{};
    float vx{}, vy{}, vz{};
    float pitch{}, bank{};
};

struct Output {
    bool active{};              ///< hover is on: write velocity and rotation. false: leave the bike to the game
    float vx{}, vy{}, vz{};
    double x{}, y{}, z{};       ///< where it is in this frame, for a bike that is placed (HoldWatch::Way::placed)
    float yaw{}, pitch{}, bank{}, yawSpeed{};
    float height{-1.f}, speed{};
    float throttle{}, boost{}, charge{1.f}, blades{};
    bool boosting{}, overWater{};
    bool knocked{};             ///< this frame's contact was hard enough to throw the rider
    State state{};
};

inline float approach(float from, float to, float most) { return from + std::clamp(to - from, -most, most); }
inline float eased(float from, float to, float rate, float dt) { return to + (from - to) * std::exp(-rate * dt); }
inline float wrap(float a) { return std::remainder(a, 2.f * std::numbers::pi_v<float>); }

/// Blade position 0..1 from the one bit, on the rider's screen and on every other one.
struct Blades {
    float at{};
    float step(bool out, float dt, float seconds = Tuning{}.bladeS) {
        at = approach(at, out ? 1.f : 0.f, std::clamp(dt, 0.f, .25f) / seconds);
        return at * at * (3.f - 2.f * at);  // smooth at both ends
    }
};

class Flight {
  public:
    Tuning tune{};

    bool engaged() const { return engaged_; }
    float charge() const { return charge_; }
    const Body &body() const { return now_; }

    void stop() {
        const float kept = charge_;
        const bool held = toggleHeld_;
        const Tuning t = tune;
        *this = Flight{};
        tune = t;
        charge_ = kept;  // getting off and on again is no free boost
        toggleHeld_ = held;
    }

    /// One game frame. `dt` seconds since the last one (the game's own step, frame_clock.hpp). `placed`: the caller puts the
    /// bike at x, y, z itself and says with stopped() when it could not; otherwise the game moves it by vx, vy, vz.
    Output frame(double dt, const Observed &seen, const Surface &surface, const Wall &wall, const Input &raw, const Grant &grant, bool placed = false) {
        if (!(dt > 0) || !sane(seen) || !grant.may(Grant::hover) || !(grant.speed >= 15 && grant.speed <= 75)) {
            stop();
            return {};
        }
        const Input in = clean(raw);
        const bool toggled = in.toggle && !toggleHeld_;
        toggleHeld_ = in.toggle;
        Output out;
        if (!engaged_) {
            charge_ = std::min(1.f, charge_ + float(std::min(dt, .25)) * tune.rechargePerS);
            boostHeld_ = in.boost;
            // As soon as the ground is known: with a rider on it, it always hovers. Its wheels are the hidden carrier's.
            if (!surface.known) {
                out.charge = charge_;
                return out;
            }
            begin(seen);
        } else if (toggled) {
            sinking_ = airborne_ && !sinking_;  // down onto the cushion, never to the ground
        }
        const bool hitch = dt > .25;
        if (hitch) {  // the game stood still: start again where the bike is, never fly the missed time
            const float keep = std::min(1.f, std::hypot(seen.vx, seen.vy) / std::max(.1f, std::hypot(now_.vx, now_.vy)));
            now_.x = seen.x, now_.y = seen.y, now_.z = seen.z;
            now_.vx *= keep, now_.vy *= keep, now_.vz = 0;
            before_ = now_;
            left_ = 0;
            gapX_ = gapY_ = gapZ_ = 0;
        } else {
            if (surface.known) {
                last_ = surface;
                sinceSurface_ = 0;
            } else {
                sinceSurface_ += float(dt);
            }
            for (left_ += dt; left_ >= stepS && engaged_; left_ -= stepS) {
                before_ = now_;
                step(in, wall, grant.speed);
            }
        }
        if (!engaged_) {
            out.charge = charge_;
            return out;
        }
        out.knocked = giveWay(seen, dt, hitch);
        const float a = float(std::clamp(left_ / stepS, 0., 1.));
        const auto mix = [a](auto p, auto q) { return p + (q - p) * a; };
        const double x = mix(before_.x, now_.x), y = mix(before_.y, now_.y), z = mix(before_.z, now_.z);
        out.active = true;
        // Follow the body: its velocity plus a gentle pull to where it is (gravity and the frame's delay otherwise add up).
        // The gap is smoothed first: the game may move the bike by the frame before, so with uneven frames it jumps about.
        const auto pull = [&](float &gap, double e) {
            gap = eased(gap, float(e), 10.f, float(std::min(dt, .1)));
            return std::clamp(gap * 4.f, -5.f, 5.f);
        };
        out.x = x, out.y = y, out.z = z;
        out.vx = mix(before_.vx, now_.vx), out.vy = mix(before_.vy, now_.vy), out.vz = mix(before_.vz, now_.vz);
        if (placed) gapX_ = gapY_ = gapZ_ = 0;
        else out.vx += pull(gapX_, x - seen.x), out.vy += pull(gapY_, y - seen.y), out.vz += pull(gapZ_, z - seen.z);
        out.yaw = wrap(before_.yaw + wrap(now_.yaw - before_.yaw) * a);
        out.pitch = mix(before_.pitch, now_.pitch);
        out.bank = mix(before_.bank, now_.bank);
        out.yawSpeed = now_.yawSpeed;
        out.speed = std::hypot(now_.vx, now_.vy, now_.vz);
        out.height = haveSurface() ? float(std::max(0., seen.z - last_.at(seen.x, seen.y))) : -1.f;
        out.overWater = haveSurface() && last_.water;
        out.throttle = in.airbrake ? 0.f : in.throttle;
        out.boosting = boostLeft_ > 0;
        boostShown_ = eased(boostShown_, out.boosting ? 1.f : 0.f, out.boosting ? 14.f : 5.f, float(std::min(dt, .25)));
        out.boost = boostShown_ < .01f ? 0.f : boostShown_;
        out.charge = charge_;
        out.blades = bladePose_.step(blades_, float(dt), tune.bladeS);
        out.state = tell(out.throttle, in.airbrake, wall, float(std::min(dt, .25)));
        return out;
    }

    /// A placed bike came only to here, not to the frame's x, y, z: something is in the way. `normals`: of the `count` surfaces it
    /// met, towards the bike; none: unknown, and it stands. The body is there too then, without its speed into them.
    /// True: hard enough to throw the rider.
    struct Normal { float x{}, y{}, z{}; };
    bool stopped(const Output &out, double x, double y, double z, const Normal *normals, std::size_t count) {
        if (!engaged_ || !(std::isfinite(x) && std::isfinite(y) && std::isfinite(z))) return false;
        const double dx = x - out.x, dy = y - out.y, dz = z - out.z;
        float lost = 0;
        if (!count) lost = std::hypot(now_.vx, now_.vy, now_.vz), now_.vx = now_.vy = now_.vz = 0;
        for (std::size_t i = 0; i < count; ++i) {
            const auto &n = normals[i];
            const float into = -(now_.vx * n.x + now_.vy * n.y + now_.vz * n.z);
            if (!(into > 0)) continue;
            now_.vx += into * n.x, now_.vy += into * n.y, now_.vz += into * n.z;
            lost = std::max(lost, into);
        }
        now_.x += dx, now_.y += dy, now_.z += dz;
        before_ = {before_.x + dx, before_.y + dy, before_.z + dz, before_.yaw, before_.yawSpeed, now_.vx, now_.vy, now_.vz, before_.pitch, before_.bank};
        if (lost > 2.f) boostLeft_ = 0;
        return lost >= tune.knockMps;
    }

  private:
    static bool sane(const Observed &o) {
        return std::isfinite(o.x) && std::isfinite(o.y) && std::isfinite(o.z) && std::isfinite(o.yaw) && std::isfinite(o.vx) &&
               std::isfinite(o.vy) && std::isfinite(o.vz) && std::abs(o.x) < 1e6 && std::abs(o.y) < 1e6 && std::abs(o.z) < 1e4 &&
               std::hypot(o.vx, o.vy, o.vz) < 200.f;
    }
    static Input clean(Input in) {
        const auto axis = [](float v) { return std::isfinite(v) ? std::clamp(v, -1.f, 1.f) : 0.f; };
        in.throttle = axis(in.throttle), in.steer = axis(in.steer), in.climb = axis(in.climb);
        return in;
    }
    bool haveSurface() const { return last_.known && sinceSurface_ < 1.5f; }

    void begin(const Observed &seen) {
        engaged_ = true;
        sinking_ = airborne_ = blades_ = false;
        now_ = {seen.x, seen.y, seen.z, wrap(seen.yaw), 0, seen.vx, seen.vy, std::clamp(seen.vz, -12.f, 12.f), 0, 0};
        before_ = now_;
        left_ = 0;
        boostLeft_ = 0;
        sinceSurface_ = 0;
        gapX_ = gapY_ = gapZ_ = 0;
    }

    void step(const Input &in, const Wall &wall, float top) {
        constexpr float dt = float(stepS);
        auto &b = now_;
        clock_ += dt;
        // Boost: a press with a full charge. The brake ends it.
        const bool pressed = in.boost && !boostHeld_;
        boostHeld_ = in.boost;
        if (in.airbrake) boostLeft_ = 0;
        if (pressed && charge_ >= .999f && !in.airbrake) {
            sinking_ = false;
            boostLeft_ = tune.boostS;
            charge_ = 0;
        }
        const bool boosting = boostLeft_ > 0;
        if (boosting) boostLeft_ -= dt;
        else charge_ = std::min(1.f, charge_ + (airborne_ && in.throttle > .05f ? tune.rechargeFlying : tune.rechargePerS) * dt);

        // Height above the cushion.
        const bool ground = haveSurface();
        const double surfaceZ = ground ? last_.at(b.x, b.y) : 0;
        const float rest = tune.hoverHeight + (last_.water ? tune.waterExtra : 0.f);
        const float height = ground ? float(b.z - surfaceZ) : 1000.f;
        const float slope = ground && last_.nz > .2f ? -(b.vx * last_.nx + b.vy * last_.ny) / last_.nz : 0.f;
        if (in.climb > .05f || !airborne_) sinking_ = false;
        const float climb = sinking_ ? std::min(-.7f, in.climb) : in.climb;
        if (!airborne_ && (height > rest + tune.takeOff || (climb > .05f && !in.airbrake))) airborne_ = true;
        else if (airborne_ && height < rest + tune.touchDown && climb <= .05f) airborne_ = false;
        if (height > rest + tune.bladesOut && !in.airbrake) blades_ = true;
        else if (height < rest + tune.bladesIn || in.airbrake) blades_ = false;

        // Turn.
        const float flat = std::hypot(b.vx, b.vy);
        const float fast = std::min(1.f, flat / std::max(1.f, top));
        const float turn = tune.yawRate * (1.f - tune.fastTurn * fast) * (in.airbrake ? tune.brakeTurn : 1.f);
        b.yawSpeed = eased(b.yawSpeed, -in.steer * turn, tune.yawResponse, dt);
        b.yaw = wrap(b.yaw + b.yawSpeed * dt);
        const float fx = -std::sin(b.yaw), fy = std::cos(b.yaw), rx = fy, ry = -fx;

        // Along and across.
        float along = b.vx * fx + b.vy * fy, across = b.vx * rx + b.vy * ry;
        const float cap = top * (boosting ? 1.f : airborne_ ? tune.airShare : tune.roadShare);
        if (in.airbrake) {
            along *= std::exp(-tune.airbrake * dt);
            if (std::abs(along) < .3f) along = approach(along, 0.f, 4.f * dt);
        } else if (boosting) {
            along = along < cap ? std::min(cap, along + tune.boostAccel * dt) : approach(along, cap, tune.easeDown * dt);
        } else if (along > cap) {
            along = approach(along, cap, tune.easeDown * dt);
        } else if (in.throttle > .02f) {
            // Less push near the top, so it is reached softly instead of hitting a stop.
            const float room = std::clamp((cap * in.throttle - along) / 8.f, 0.f, 1.f);
            along += tune.accel * in.throttle * std::max(room, along < 0 ? 1.f : 0.f) * dt;
        } else if (in.throttle < -.02f) {
            along = approach(along, tune.reverseTop * in.throttle, (along > 0 ? tune.accel : tune.reverseAccel) * -in.throttle * dt);
        } else {
            along *= std::exp(-tune.coast * dt);
            if (std::abs(along) < .2f) along = approach(along, 0.f, dt);
        }
        if (airborne_ && climb < -.1f && !in.airbrake && along > 5.f && along < top) along = std::min(top, along - tune.diveAccel * climb * dt);
        across *= std::exp(-tune.grip * dt);
        b.vx = along * fx + across * rx;
        b.vy = along * fy + across * ry;

        // Up and down.
        if (!airborne_) {
            const float bob = tune.bob * std::sin(tune.bobRate * clock_), gap = rest + bob - height;
            // Harder the more it is pressed down, so a dip at speed does not reach the ground.
            const float press = gap > 0 ? 1.f + 4.f * gap : 1.f;
            b.vz += (tune.spring * press * gap - tune.damping * (b.vz - slope)) * dt;
        } else {
            float goal = 0;
            if (climb > .05f) {
                // Lift needs thrust: a standing bike rises slowly.
                const float push = boosting ? 1.f : std::clamp((std::abs(in.throttle) - .05f) / .25f, .45f, 1.f);
                goal = tune.climb * climb * push * std::clamp((ceilingM - height) / 15.f, 0.f, 1.f);
            } else if (climb < -.05f) {
                goal = tune.dive * climb;
            } else {
                goal = -tune.sink * (1.f - .8f * std::abs(in.throttle));
            }
            if (in.airbrake && climb <= .05f) goal = std::min(goal, -11.f);
            if (height > ceilingM) goal = std::min(goal, -2.f);
            if (!ground) goal = climb < -.05f ? -4.f : 0.f;  // nothing known below (the map still loads): hold, or feel the way down
            // Catch every descent above the ground: never faster than can still be stopped.
            const float room = std::max(0.f, height - rest);
            goal = std::max(goal, slope - std::sqrt(2.f * tune.softLanding * room) * .8f);
            b.vz += std::clamp((goal - b.vz) * tune.verticalRate, -tune.verticalAccel, tune.verticalAccel) * dt;
            if (b.vz < slope - std::sqrt(2.f * tune.softLanding * room) - .5f) b.vz = std::min(b.vz + 60.f * dt, 0.f);
        }
        b.vz = std::clamp(b.vz, -24.f, 22.f);

        // A wall: no driving into it, gliding along it is free.
        if (wall.known && wall.distance < 12.f) {
            const float into = -(b.vx * wall.nx + b.vy * wall.ny);
            const float allowed = std::max(0.f, (wall.distance - tune.wallStop) * 6.f);
            if (into > allowed) {
                b.vx += (into - allowed) * wall.nx;
                b.vy += (into - allowed) * wall.ny;
            }
        }
        b.x += double(b.vx) * stepS, b.y += double(b.vy) * stepS, b.z += double(b.vz) * stepS;
        if (ground) {  // never into the ground, whatever the slope did
            const double least = last_.at(b.x, b.y) + .25;
            if (b.z < least) b.z = least, b.vz = std::max(b.vz, slope);
        }

        // Lean.
        const float bankGoal = tune.maxBank * in.steer * std::clamp((along + 2.f) / 12.f, .15f, 1.f);
        float pitchGoal = airborne_ ? tune.maxPitch * std::clamp(b.vz / tune.climb, -1.f, 1.f) * (.35f + .65f * fast) : 0.f;
        float bankGround = 0;
        if (!airborne_ && ground && last_.nz > .2f) {
            pitchGoal = std::clamp(std::atan(-(last_.nx * fx + last_.ny * fy) / last_.nz), -.45f, .45f);
            bankGround = std::clamp(std::atan((last_.nx * rx + last_.ny * ry) / last_.nz), -.35f, .35f);
        }
        if (in.airbrake) pitchGoal += .16f * std::min(1.f, flat / 15.f);
        b.pitch = eased(b.pitch, pitchGoal, tune.attitudeRate, dt);
        b.bank = eased(b.bank, std::clamp(bankGoal + bankGround, -.8f, .8f), tune.attitudeRate, dt);
    }

    /// The world held the bike back (a car, a pole, a wall no probe saw), or something moved it: the body gives way
    /// instead of pushing through. True when the contact was hard enough to throw the rider.
    bool giveWay(const Observed &seen, double dt, bool hitch) {
        bool thrown = false;
        const double ex = now_.x - seen.x, ey = now_.y - seen.y, ez = now_.z - seen.z;
        const double off = std::sqrt(ex * ex + ey * ey + ez * ez);
        const double give = 1.0 + 2.0 * dt * std::hypot(now_.vx, now_.vy, now_.vz);
        if (!hitch && off > give) {
            const float ux = float(ex / off), uy = float(ey / off), uz = float(ez / off);
            const float want = now_.vx * ux + now_.vy * uy + now_.vz * uz, got = seen.vx * ux + seen.vy * uy + seen.vz * uz;
            if (want > got + 2.f) {
                const float lost = want - std::max(got, -2.f);
                thrown = lost >= tune.knockMps;
                now_.vx -= lost * ux, now_.vy -= lost * uy, now_.vz -= lost * uz;
                boostLeft_ = 0;
            }
            const double keep = off > give + 6. ? 0. : give / off;  // moved away by something else: be there
            now_.x = seen.x + ex * keep, now_.y = seen.y + ey * keep, now_.z = seen.z + ez * keep;
            before_ = now_;
        }
        const float spun = wrap(seen.yaw - now_.yaw);
        if (std::abs(spun) > .6f + 3.f * float(dt)) {
            now_.yaw = before_.yaw = wrap(seen.yaw);
            now_.yawSpeed = 0;
        }
        return thrown;
    }

    /// The byte for the others. The throttle in it moves at most five times a second, so holding a stick costs nothing.
    State tell(float throttle, bool brake, const Wall &wall, float dt) {
        sinceTold_ += dt;
        const float along = now_.vx * -wall.ny + now_.vy * wall.nx;
        wallNear_ = wall.known && std::abs(along) > 3.f && wall.distance < (wallNear_ ? tune.wallHold : tune.wallNear);
        const int t = std::clamp(int(std::lround(throttle * 7.f)), -7, 7);
        const bool edge = (t == 0) != (told_.throttle == 0) || (t < 0) != (told_.throttle < 0);
        if (t != told_.throttle && (edge ? sinceTold_ >= .1f : sinceTold_ >= .2f && std::abs(t - told_.throttle) >= 2)) {
            told_.throttle = std::int8_t(t);
            sinceTold_ = 0;
        }
        told_.flags = std::uint8_t((airborne_ ? State::airborne : 0) | (blades_ ? State::blades : 0) | (brake ? State::airbrake : 0) |
                                   (wallNear_ ? State::wall : 0));
        return told_;
    }

  public:
    static constexpr float ceilingM = 300.f;  ///< above the ground or water

  private:
    Body now_{}, before_{};
    Surface last_{};
    double left_{};
    float clock_{}, boostLeft_{}, charge_{1.f}, boostShown_{}, sinceSurface_{}, sinceTold_{1.f};
    float gapX_{}, gapY_{}, gapZ_{};
    bool engaged_{}, sinking_{}, airborne_{}, blades_{}, boostHeld_{}, toggleHeld_{}, wallNear_{};
    Blades bladePose_{};
    State told_{};
};

}  // namespace sixm::hover
