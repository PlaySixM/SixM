#pragma once
// Powers (after 0.2.46): what a player with a granted power is doing now. The owner's game reports it on its movement
// intents (TLV tag 23), the server checks it against the powers it granted (server/powers.hpp) and forwards it with that
// player's enter and pose records, and every viewer's game draws it (adapters/larp/powers_host.inl).
//
// The body's attitude in flight is not on the wire: flightPose() below derives it from the velocity and the heading, which
// every viewer has, so the flyer's own game and all viewers show the same pose at no cost.
//
// Pure data and rules, every platform (tests/power_tests.cpp).
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace sixm {

struct PowerState {
    enum Active : std::uint8_t {
        flying = 1,     ///< in powered flight
        superJump = 2,  ///< in the air from a super jump
        speed = 4,      ///< reserved for the speed run
        shield = 8,     ///< reserved for the shield
        holding = 16,   ///< a car or a person held over the head (strength, shared/power_moves.hpp)
        beam = 32,      ///< heat vision is on (shared/power_beam.hpp); where it goes is PowerAim
    };
    static constexpr std::uint8_t knownActive = 63;

    std::uint8_t active{};
    std::uint8_t look{};        ///< the trail (powers::looks), the server's choice; ignored on an intent
    std::uint16_t serial{};     ///< changes with each new activation; wraps
    std::uint32_t elapsedMs{};  ///< how long it has lasted when this record was written (the server adds its age)

    bool operator==(const PowerState &o) const { return active == o.active && look == o.look && serial == o.serial; }
    bool has(Active a) const { return (active & a) != 0; }
    /// Nothing active: a viewer needs no record for it.
    bool plain() const { return !active; }
    bool valid() const { return !(active & ~knownActive); }
};
inline constexpr std::uint8_t powerStateTag = 23;
inline constexpr std::size_t powerStateBytes = 8;  ///< u8 active, u8 look, u16 serial, u32 elapsed

namespace power {
/// The powers a server can grant, and what each client is told of its own (notice sixm.powers.grant).
enum Power : std::uint16_t {
    flight = 1, jump = 2, strength = 4, heat = 8,
    bolt = 16, ward = 32, cage = 64, gate = 128, storm = 256, banish = 512,  ///< the hexlord's (shared/hex_power.hpp): only for a client with hexCapability
};
inline constexpr std::uint16_t hexPowers = bolt | ward | cage | gate | storm | banish;
inline constexpr std::uint16_t knownPowers = flight | jump | strength | heat | hexPowers;
struct ClientGrant {
    std::uint32_t rev{};  ///< 0: nothing heard
    std::uint16_t powers{};
    std::uint8_t look{};
    float flightMps{}, jumpM{};
    std::uint32_t glow{0x2BE07A};  ///< RRGGBB, of the hexlord's powers
};
inline std::uint32_t aged(std::uint32_t elapsedMs, std::uint64_t heldMs) {
    const std::uint64_t sum = std::uint64_t(elapsedMs) + heldMs;
    return sum > 0xFFFFFFFFull ? 0xFFFFFFFFu : std::uint32_t(sum);
}

/// The sender's cadence: a change at once, again every refreshMs while something is active, nothing without a reading.
class Reports {
  public:
    static constexpr std::uint64_t refreshMs = 1000;
    std::optional<PowerState> next(const std::optional<PowerState> &current, std::uint64_t nowMs) {
        if (!current || !current->valid()) return std::nullopt;
        const bool changed = sent_ ? !(*current == last_) : !current->plain();
        if (!changed && (current->plain() || nowMs - sentAt_ < refreshMs)) return std::nullopt;
        last_ = *current;
        sent_ = true;
        sentAt_ = nowMs;
        return current;
    }
    void reset() { *this = Reports{}; }

  private:
    PowerState last_{};
    bool sent_{};
    std::uint64_t sentAt_{};
};

/// How a flying body is turned: pitch (negative: nose down, lying forward) and roll (positive: right side down), degrees.
struct Attitude {
    float pitch{}, roll{};
    float lying{};  ///< 0 upright (hovering, backing off), 1 along the flight path
};
/// What the body does: stands in the air, lies with the arms back, lies with the arms ahead. Every game picks it from the same path, so it is not sent.
enum class Arms : std::uint8_t { hover, cruise, fast };
inline constexpr float hoverMps = 4.f;    ///< below: upright, a little lean
inline constexpr float flatMps = 45.f;    ///< above: lying along the flight path; in between it leans further and further
inline constexpr float maxBankDeg = 55.f;
inline constexpr float bankMps2 = 45.f;   ///< a turn that pulls this hard banks 45 degrees
inline constexpr float windUpS = .15f;    ///< a take-off or a super jump from the ground crouches first
inline constexpr float launchS = .45f;    ///< then shoots up

/// The attitude the body is heading for. `headingDeg` as on the wire (0 north, clockwise), `turnDps` its change in
/// degrees a second. `push`: how fast the speed changes, m/s2: braking brings the chest up.
inline Attitude flightTarget(float vx, float vy, float vz, float headingDeg, float turnDps, float push = 0) {
    if (!std::isfinite(vx) || !std::isfinite(vy) || !std::isfinite(vz) || !std::isfinite(headingDeg)) return {};
    if (!std::isfinite(turnDps)) turnDps = 0;
    if (!std::isfinite(push)) push = 0;
    const float h = headingDeg * 0.01745329252f;
    const float ahead = std::sin(h) * vx + std::cos(h) * vy, right = std::cos(h) * vx - std::sin(h) * vy;
    const float speed = std::hypot(vx, vy, vz);
    // 0 hovering, 1 flat; only movement along the nose lays the body down, so backing off or strafing stays upright.
    const float t = std::clamp((std::max(ahead, 0.f) + std::max(std::abs(vz) - hoverMps, 0.f) * .5f - hoverMps) / (flatMps - hoverMps), 0.f, 1.f);
    const float s = t * t * (3.f - 2.f * t);
    const float climb = speed > .1f ? std::asin(std::clamp(vz / speed, -1.f, 1.f)) * 57.29578f : 0.f;
    Attitude a;
    a.lying = s;
    const float lean = -std::clamp(ahead * 1.6f, -12.f, 16.f);
    a.pitch = lean * (1.f - s) + std::clamp(-82.f + climb, -150.f, 10.f) * s;
    a.pitch += std::clamp(-push * .6f, -8.f, 40.f) * std::clamp(speed / 12.f, 0.f, 1.f);
    // As an aircraft in a turn: the harder the turn pulls, the further it leans in.
    const float pull = std::max(ahead, 0.f) * turnDps * 0.01745329252f;
    a.roll = std::clamp(std::atan(pull / bankMps2) * 57.29578f + right * 1.5f * (1.f - s), -maxBankDeg, maxBankDeg);
    return a;
}

/// A value that is drawn to its goal like a weight on a spring, without overshoot: it takes a moment to get going and a
/// moment to settle, at any frame rate the same.
struct Weighted {
    float at{}, speed{};
    void step(float to, float perS, float dt) {  // the exact solution of the critically damped spring
        const float off = at - to, k = speed + perS * off, e = std::exp(-perS * dt);
        at = to + (off + k * dt) * e;
        speed = (speed - perS * k * dt) * e;
    }
    void set(float v) { at = v, speed = 0; }
};

/// The attitude over time, the same for the flyer and for every viewer: drawn toward flightTarget.
class FlightPose {
  public:
    Attitude step(float vx, float vy, float vz, float headingDeg, float dtS) {
        if (!std::isfinite(headingDeg)) return now_;
        const float dt = std::clamp(std::isfinite(dtS) ? dtS : 0.f, 0.f, .25f);
        if (known_ && dt > 0.f) {
            const float turn = std::clamp(std::remainder(headingDeg - heading_, 360.f) / dt, -360.f, 360.f);
            turn_ += (turn - turn_) * (1.f - std::exp(-dt / .15f));
        }
        const float speed = std::isfinite(vx) && std::isfinite(vy) && std::isfinite(vz) ? std::hypot(vx, vy, vz) : 0.f;
        if (known_ && dt > 0.f) push_ += (std::clamp((speed - speed_) / dt, -120.f, 120.f) - push_) * (1.f - std::exp(-dt / .15f));
        speed_ = speed;
        const Attitude want = flightTarget(vx, vy, vz, headingDeg, turn_, push_);
        if (known_) pitch_.step(want.pitch, 9.f, dt), roll_.step(want.roll, 8.f, dt), lying_.step(want.lying, 9.f, dt);
        else pitch_.set(want.pitch), roll_.set(want.roll), lying_.set(want.lying);  // a late joiner sees the pose at once
        now_ = {pitch_.at, roll_.at, lying_.at};
        // Two thresholds each, so a speed in between does not flicker.
        if (now_.lying < .2f) arms_ = Arms::hover;
        else if (now_.lying > .3f || arms_ != Arms::hover) arms_ = speed > (arms_ == Arms::fast ? 24.f : 29.f) ? Arms::fast : Arms::cruise;
        heading_ = headingDeg;
        known_ = true;
        return now_;
    }
    void reset() { *this = FlightPose{}; }
    const Attitude &now() const { return now_; }
    Arms arms() const { return arms_; }
    float turnDps() const { return turn_; }  ///< clockwise
    float push() const { return push_; }     ///< m/s2 along its way, negative when it brakes

  private:
    Attitude now_{};
    Arms arms_{Arms::hover};
    Weighted pitch_, roll_, lying_;
    float heading_{}, turn_{}, speed_{}, push_{};
    bool known_{};
};
}  // namespace power
}  // namespace sixm
