#pragma once
#include "desired_car.hpp"
#include <algorithm>
#include <cmath>

namespace sixm::larp::flight {
inline constexpr Id donor = 0x036FE6FD0A3959A0ull; // pulsebike
inline bool observerFlying(const DesiredCar &car, Id model) {
    return !car.controlling && car.model == donor && model == donor && (car.flags & carFlying);
}
/// Another rider's Skyhook in hover. carFlying alone is the older flying Pulsebike, which is there on servers without
/// hoverbikes too: it must not get the Skyhook's look.
inline bool observerHovering(const DesiredCar &car, Id model) { return observerFlying(car, model) && (car.flags & carHover); }
inline unsigned limit(const DesiredCar &car, Id self) {
    const unsigned speed = (car.flags & carFlightMask) >> 8;
    return car.controlling && self && car.riders[0] == self && car.model == donor &&
           speed >= 15 && speed <= 75 ? speed : 0;
}

struct Controls {
    float throttle{}, turn{};
    bool up{}, down{}, brake{}, boost{};
    float stickPitch{};
};
struct Output {
    bool active{};
    float x{}, y{}, z{}, yaw{}, charge{};
    float pitch{}, roll{};
};

// No teleports, frozen physics, gravity changes or persistent vehicle flags.
// The game still resolves contacts. Only fresh driver frames receive velocity.
struct Pilot {
    bool flying{}, boostHeld{};
    float speed{}, targetZ{}, vertical{}, charge{1.f}, thrust{};
    float pitch{}, roll{}, turnRate{}, throttle{};
    float pitchRate{}, liftTrim{};
    // Exact critically damped response to a held input. Preserve angular
    // velocity across key transitions instead of stepping straight to full rate.
    void tilt(float goal, float dt) {
        constexpr float response = 11.f;
        const float delta = pitch - goal, v = pitchRate + response * delta;
        const float decay = std::exp(-response * dt);
        pitch = goal + (delta + v * dt) * decay;
        pitchRate = (pitchRate - response * v * dt) * decay;
    }
    Output step(float dt, float z, float height, float forwardX, float forwardY, float measured,
                unsigned cap, const Controls &input) {
        const float len = std::hypot(forwardX, forwardY);
        if (!(dt > 0 && dt <= 1.f && len >= .3f && len <= 1.1f &&
              std::isfinite(z) && std::abs(z) < 10000 && height >= 0 && height < 3000 &&
              measured >= 0 && measured < 130 && cap >= 15 && cap <= 75 &&
              std::isfinite(input.turn) && std::isfinite(input.throttle) && std::isfinite(input.stickPitch))) {
            flying = false;
            thrust = 0;
            return {};
        }
        // Never integrate a whole missed frame into one turn. Re-acquire a
        // stationary hover after a hitch, only on a fresh, verified grant.
        if (dt > .25f) {
            if (!flying || std::abs(targetZ - z) > 2.f) {
                targetZ = z;
                liftTrim = 0;
            }
            vertical = turnRate = thrust = pitchRate = 0;
            speed = std::min(speed, measured);
        }
        dt = std::min(dt, 1.f / 15.f);
        const float climb = input.up || input.down ? float(input.up) - float(input.down)
                                                 : std::abs(input.stickPitch) < .04f ? 0.f
                                                 : std::clamp(input.stickPitch, -1.f, 1.f);
        charge = std::min(1.f, charge + dt / 6.f);
        const bool fire = input.boost && !boostHeld && charge >= 1.f && !input.brake;
        boostHeld = input.boost;
        if (!flying) {
            if (climb <= 0 || input.brake || height >= 120.f) return {};
            pitch = roll = turnRate = vertical = pitchRate = liftTrim = 0;
            speed = std::min(measured, float(cap));
            targetZ = z;
            flying = true;
        }
        if (climb < -.2f && !input.brake && height <= .85f) {
            flying = false;
            thrust = 0;
            return {};
        }
        if (fire) { charge = 0; thrust = .9f; }
        if (input.brake) thrust = 0;
        // Respect a sudden stop instead of driving through the obstacle next frame.
        if (speed > measured + 6.f) { speed = measured; thrust = 0; }
        throttle = input.brake ? 0.f : std::max(std::clamp(input.throttle, 0.f, 1.f), .46f * climb);
        const float goal = float(cap) * (thrust > 0 ? 1.f : .68f * throttle);
        speed += std::clamp(goal - speed, -(input.brake ? 34.f : 10.f) * dt, (thrust > 0 ? 42.f : 13.f) * dt);
        thrust = std::max(0.f, thrust - dt);
        const float ceiling = std::clamp((120.f - height) / 7.f, 0.f, 1.f);
        const float axis = input.brake ? 0.f : (climb > 0 ? climb * ceiling : climb);
        const float lean = std::clamp(input.turn, -1.f, 1.f);
        const float blend = -std::expm1(-7.f * dt);
        tilt(.65f * axis, dt);
        roll += (-.48f * lean * std::min(1.f, speed / 10.f) - roll) * blend;
        const float prev = turnRate;
        turnRate += (1.55f * lean - turnRate) * blend;
        const float yaw = .5f * (prev + turnRate) * dt;
        // Tilt redirects thrust. Capture the stopping altitude when the pilot
        // levels out, so releasing throttle does not cause a dive or a rebound.
        const float maxLift = std::min(.80f * cap, 24.f);
        if (axis >= 0 && height < 1.6f) targetZ = std::max(targetZ, z + 1.6f - height);
        const float lift = std::clamp(speed * std::sin(pitch) + axis * 5.f, -maxLift, maxLift);
        const float stopZ = z + vertical * std::abs(vertical) / 56.f;
        if (axis != 0.f) targetZ = stopZ;
        targetZ = std::clamp(targetZ, z - 12.f, z + 12.f);
        if (height >= 120.f) targetZ = std::min(targetZ, z);
        // Native physics still applies gravity between velocity writes. Cancel
        // persistent sink only in settled hover. Never accumulate against a
        // ceiling, terrain, obstacle or a commanded change of altitude.
        const float error = targetZ - z;
        if (axis || height < 1.6f || height >= 120.f || std::abs(error) > .8f)
            liftTrim = 0;
        else if (std::abs(vertical) < 2.f)
            liftTrim = std::clamp(liftTrim + error * (4.f * dt), -.8f, .8f);
        float goalZ = axis ? lift : std::clamp(error * 4.f + liftTrim, -maxLift, maxLift);
        if (axis >= 0 && height < 1.6f) goalZ = std::max(goalZ, (1.6f - height) * 4.f);
        if (height >= 120.f) goalZ = std::min(goalZ, 0.f);
        vertical += std::clamp(goalZ - vertical, -28.f * dt, 28.f * dt);
        const float flat = std::min(speed * std::cos(pitch), std::sqrt(std::max(0.f, float(cap * cap) - vertical * vertical)));
        const float c = std::cos(yaw), s = std::sin(yaw);
        return {true, flat * (c * forwardX - s * forwardY) / len,
                flat * (s * forwardX + c * forwardY) / len, vertical, yaw, charge, pitch, roll};
    }
};
}  // namespace sixm::larp::flight
