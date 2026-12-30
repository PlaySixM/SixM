#pragma once
// What a powered body is doing, for whatever poses it (bone poses, sound, effects): one struct per body, worked out from
// what every game already has of a player (the power state with its age, the velocity, the heading, the aim, the server's
// move events). So it is the same on every screen, and nothing more is sent. Pure: tests/power_tests.cpp.
// adapters/larp/powers_host.inl keeps one tracker per body and hands it out: PowersHost::motion(entity).
#include "power_state.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

namespace sixm::power {

struct Dir { float x{}, y{}, z{}; };  ///< x right, y ahead, z up of the body's heading (not tilted by pitch and bank)
enum class Phase : std::uint8_t {
    none,     ///< on foot: no power moves the body
    windUp,   ///< the crouch before a take-off, feet on the ground
    launch,   ///< shoots up
    hover,    ///< under 4 m/s, upright, drifting
    glide,    ///< up to 45 m/s: leaning, `lying` says how far
    fast,     ///< over 45 m/s, steady: flat
    boost,    ///< over 45 m/s and still being pushed
    brake,    ///< slowing down hard: chest up, legs ahead
    dive,     ///< straight down for a slam
    descend,  ///< coming down upright
    land,     ///< the beat on the ground
    jumpRise, jumpFall, jumpLand,  ///< a super jump, after its own wind-up
};
inline const char *nameOf(Phase p) {
    constexpr const char *names[] = {"none", "wind-up", "launch", "hover", "glide", "fast", "boost", "brake", "dive", "descend", "land", "jump up", "jump down", "jump landed"};
    return std::size_t(p) < std::size(names) ? names[std::size_t(p)] : "?";
}
enum class Act : std::uint8_t { none, punch, slam, lift, hold, hurl, drop, pose, cast, ward, cage, gate, storm };  ///< from cast on: spells (hex_power.hpp)
enum class Held : std::uint8_t { nothing, person, car };

struct Motion {
    Phase phase{}, before{};      ///< now, and the one before it
    float phaseS{}, beforeS{};    ///< since it began; how long the one before lasted
    bool flying{}, jumping{};
    float sinceS{};               ///< since the flight or the jump began, by its owner's word
    std::uint16_t serial{};       ///< of the power state
    Act act{};                    ///< the last strength move
    std::uint32_t actId{};        ///< another number: it began again
    float actS{}, contactS{};     ///< since it began; when its blow or its lift arrives, from the same moment
    Held actOn{};                 ///< what was held when it began
    bool actAims{};               ///< a spell goes toward these, degrees as on the wire
    float actYawDeg{}, actPitchDeg{};
    bool upright{};               ///< flies standing, arms low, whatever the speed
    Dir velocity{};               ///< m/s
    float headingDeg{};           ///< as on the wire: 0 north, clockwise
    float groundM{-1};            ///< the feet over the ground, when somebody looked (a dive); below 0: not known
    float speed{}, push{};        ///< m/s; m/s2 along its way, negative when it brakes
    float turnRate{};             ///< radians a second, positive to the left
    float lying{}, pitch{}, bank{};  ///< 0 upright .. 1 flat; radians, as power::Attitude (negative pitch: lying forward)
    float impact{};               ///< of the last landing, m/s
    bool beam{};
    float beamS{}, aimYaw{}, aimPitch{};  ///< radians from the heading, positive to the left and up
    Held held{};
    Dir heldHalf{};               ///< half the size of what is held, metres
    float heldUp{};               ///< its middle over the body's origin
};

class MotionTracker {
  public:
    static constexpr float landS = .45f, jumpLandS = .4f, afterS = 1.f;  // the longest swing goes on for .95 s after its blow
    static constexpr float uprightLean = .25f; ///< of the lean of others at the same speed
    static constexpr float windUpMostS = .6f;  ///< a viewer's picture is a little behind the state's age
    struct In {
        bool flying{}, jumping{}, beam{};
        float sinceS{};                    ///< how long the flight or the jump has lasted, by its owner's word
        std::uint16_t serial{};
        float vx{}, vy{}, vz{};            ///< east, north, up
        float headingDeg{};                ///< as on the wire: 0 north, clockwise
        float aimYawDeg{}, aimPitchDeg{};  ///< of the beam, the same way
        float groundM{-1};
        bool upright{};
    };

    const Motion &step(const In &in, float dtS) {
        constexpr float rad = 0.01745329252f;
        const float dt = std::clamp(finite(dtS), 0.f, .25f);
        const bool air = in.flying || in.jumping, first = !std::exchange(known_, true);
        const float vx = finite(in.vx), vy = finite(in.vy), vz = finite(in.vz), h = finite(in.headingDeg) * rad;
        m_.phaseS += dt, m_.actS += dt;
        if (in.flying) {
            const auto a = pose_.step(vx, vy, vz, finite(in.headingDeg), dt);
            m_.pitch = a.pitch * rad, m_.bank = a.roll * rad, m_.lying = a.lying;
            m_.turnRate = -pose_.turnDps() * rad, m_.push = pose_.push();
        } else {
            pose_.reset();
            m_.pitch = m_.bank = m_.lying = m_.turnRate = m_.push = 0;
        }
        const float falling = std::max(-m_.velocity.z, 0.f);  // the frame it lands in is often already at rest
        m_.velocity = {std::cos(h) * vx - std::sin(h) * vy, std::sin(h) * vx + std::cos(h) * vy, vz};
        m_.speed = std::hypot(vx, vy, vz), m_.headingDeg = finite(in.headingDeg), m_.groundM = std::isfinite(in.groundM) ? in.groundM : -1.f;
        if (air) down_ = std::max(-vz, falling);
        m_.sinceS = air ? std::max(finite(in.sinceS), 0.f) : 0.f, m_.serial = in.serial;
        if (m_.upright = in.upright; in.upright) m_.pitch *= uprightLean, m_.bank *= uprightLean, m_.lying = 0;
        go(next(in), first && air ? m_.sinceS : 0.f);
        m_.flying = in.flying, m_.jumping = in.jumping;
        m_.beamS = in.beam && m_.beam ? m_.beamS + dt : 0.f;
        m_.beam = in.beam;
        m_.aimYaw = in.beam ? -std::remainder(finite(in.aimYawDeg) - finite(in.headingDeg), 360.f) * rad : 0.f;
        m_.aimPitch = in.beam ? finite(in.aimPitchDeg) * rad : 0.f;
        const float t = m_.actS - m_.contactS;
        if (m_.act == Act::lift && t >= 0) m_.act = Act::hold, m_.actS = t, m_.contactS = 0;
        else if (m_.act == Act::pose) {  // until it moves
            if (air || (m_.speed > .6f && m_.actS > .3f)) m_.act = Act::none, m_.actS = m_.contactS = 0;
        } else if (m_.act != Act::none && m_.act != Act::lift && m_.act != Act::hold && t > afterS) m_.act = Act::none, m_.actS = m_.contactS = 0;
        return m_;
    }
    /// The server's word on a move. `agoS`: how long ago it began. `contactS`: when its blow or its lift arrives.
    void act(Act a, float agoS, float contactS) {
        m_.act = a, m_.actS = std::max(finite(agoS), 0.f), m_.contactS = std::max(finite(contactS), 0.f), ++m_.actId;
        m_.actOn = m_.held, m_.actAims = false;
    }
    /// Where the last act goes, degrees as on the wire.
    void aimAct(float yawDeg, float pitchDeg) {
        m_.actAims = std::isfinite(yawDeg) && std::isfinite(pitchDeg);
        if (m_.actAims) m_.actYawDeg = yawDeg, m_.actPitchDeg = std::clamp(pitchDeg, -89.f, 89.f);
    }
    void hold(Held what, Dir half, float up) { m_.held = what, m_.heldHalf = half, m_.heldUp = up; }
    /// It left the hands, or it is not known how it did.
    void letGo() {
        m_.held = Held::nothing;
        if (m_.act == Act::hold || m_.act == Act::lift) m_.act = Act::none, m_.actS = m_.contactS = 0;
    }
    /// Dead, in a car, another body: nothing goes on, and no landing is made up.
    void reset() { *this = MotionTracker{}; }
    bool idle() const { return m_.phase == Phase::none && m_.act == Act::none && !m_.beam && m_.held == Held::nothing; }
    const Motion &now() const { return m_; }
    const FlightPose &pose() const { return pose_; }

  private:
    static float finite(float v) { return std::isfinite(v) ? v : 0.f; }
    Motion m_{};
    FlightPose pose_;
    bool known_{};
    float down_{};

    void go(Phase p, float age) {
        if (p == m_.phase) return;
        m_.before = m_.phase, m_.beforeS = m_.phaseS;
        m_.phase = p, m_.phaseS = age;
    }
    /// m_ has this frame's speeds, but still the last frame's phase and flying/jumping. Every border has two sides, so a speed
    /// near one does not flicker.
    Phase next(const In &in) {
        const Phase is = m_.phase;
        const float v = m_.speed, up = m_.velocity.z, flat = std::hypot(m_.velocity.x, m_.velocity.y);
        if (!in.flying && !in.jumping) {
            if (m_.flying || m_.jumping) return m_.impact = down_, m_.jumping ? Phase::jumpLand : Phase::land;
            if ((is == Phase::land && m_.phaseS < landS) || (is == Phase::jumpLand && m_.phaseS < jumpLandS)) return is;
            return Phase::none;
        }
        const bool fromGround = !m_.flying && !m_.jumping;
        if ((fromGround || is == Phase::windUp) && up < 2.f && m_.sinceS < windUpMostS) return Phase::windUp;
        if (!in.flying) return up > 0 ? Phase::jumpRise : Phase::jumpFall;
        if ((fromGround && m_.sinceS < windUpMostS) || is == Phase::windUp) return Phase::launch;
        if (is == Phase::launch && m_.phaseS < launchS) return is;
        if (up < (is == Phase::dive ? -20.f : -30.f) && flat < 12.f) return Phase::dive;
        if (is == Phase::brake ? m_.push < -10.f && v > 5.f : m_.push < -25.f && v > 12.f) return Phase::brake;
        if (flat < 6.f && up < (is == Phase::descend ? -2.f : -5.f)) return Phase::descend;
        const bool quick = is == Phase::fast || is == Phase::boost;
        if (v > (quick ? 40.f : flatMps)) return m_.push > (is == Phase::boost ? 3.f : 8.f) ? Phase::boost : Phase::fast;
        return v < (is == Phase::hover ? 5.5f : hoverMps) ? Phase::hover : Phase::glide;
    }
};

}  // namespace sixm::power
