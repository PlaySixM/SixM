#pragma once
// From what a body does (power::Motion) to what the hero movements ask for (hero::Input), and where a thing in its hands is.
// The movements are shared/hero_moves.hpp, hero_pose.hpp and hero_rig.hpp. Pure: tests/power_tests.cpp, suite "motion".
#include "hero_pose.hpp"
#include "power_motion.hpp"

namespace sixm::power {

inline hero::Input heroInput(const Motion &m) {
    hero::Input in;
    const bool crouch = m.phase == Phase::windUp;  // to the movements the flight begins when the feet leave the ground
    in.flying = m.flying && !crouch, in.jumping = m.jumping && !crouch;
    in.onGround = !in.flying && !in.jumping;
    in.elapsedMs = std::uint32_t(std::clamp(m.sinceS - windUpS, 0.f, 3.6e6f) * 1000.f);
    in.serial = std::uint8_t(m.serial);
    in.holding = m.held != Held::nothing || m.act == Act::hold;
    const auto held = [](Held h) { return h == Held::car ? hero::Held::car : h == Held::person ? hero::Held::person : hero::Held::none; };
    in.held = held(m.held != Held::nothing ? m.held : m.actOn);
    const float h = m.headingDeg * 0.01745329252f, s = std::sin(h), c = std::cos(h);
    in.velocity = {c * m.velocity.x + s * m.velocity.y, -s * m.velocity.x + c * m.velocity.y, m.velocity.z};
    in.headingDeg = m.headingDeg;
    in.groundM = m.groundM;
    in.proud = false;  // standing about is the game's; the hero pose has its own key
    in.beam = in.aimKnown = m.beam;
    if (m.beam) in.aimYawDeg = m.headingDeg - m.aimYaw * 57.29578f, in.aimPitchDeg = m.aimPitch * 57.29578f;
    if (m.upright) in.style = hero::Style::upright;
    if (m.act >= Act::cast && m.actAims && !m.beam) in.aimKnown = true, in.aimYawDeg = m.actYawDeg, in.aimPitchDeg = m.actPitchDeg;
    switch (m.act) {
    case Act::punch: in.act = hero::Act::punch; break;
    case Act::slam: in.act = hero::Act::slam; break;
    case Act::lift: in.act = hero::Act::lift; break;
    case Act::hurl: in.act = hero::Act::hurl; break;
    case Act::drop: in.act = hero::Act::drop; break;
    case Act::pose: in.act = hero::Act::pose; break;
    case Act::cast: in.act = hero::Act::cast; break;
    case Act::ward: in.act = hero::Act::ward; break;
    case Act::cage: in.act = hero::Act::cage; break;
    case Act::gate: in.act = hero::Act::gate; break;
    case Act::storm: in.act = hero::Act::storm; break;
    default: break;
    }
    in.actId = m.actId, in.actAge = m.actS, in.actLands = m.contactS;
    if (crouch && !in.holding)  // with something overhead the arms stay up: a crouch would take the palms from under it
        in.act = hero::Act::launch, in.actId = 0x10000u + m.serial, in.actAge = m.phaseS, in.actLands = windUpS;
    return in;
}

/// Where the middle of what is held goes: its underside on the palms. `palms`: from the body's origin, right, ahead, up
/// (Animator::hands). `under`: from its middle down to its underside. `t`: how much of the lift is done, 0..1; before the
/// hands are up with it, and when they are nowhere sensible, `up` over the origin serves.
inline hero::V3 heldOver(const hero::V3 &palms, float under, float up, float t) {
    const bool sane = std::isfinite(palms.x + palms.y + palms.z) && std::hypot(palms.x, palms.y) < 1.2f && palms.z < 2.f && (t < 1.f || palms.z > .4f);
    return sane ? hero::V3{palms.x, palms.y, palms.z + under} : hero::V3{0, 0, up};
}
/// A lift takes hold after gripS; from then on the thing comes with the hands.
inline constexpr float gripS = .2f;
inline float liftShare(float sinceS, float liftS) {
    const float t = std::clamp((sinceS - gripS) / std::max(liftS - gripS, .05f), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}
}  // namespace sixm::power
