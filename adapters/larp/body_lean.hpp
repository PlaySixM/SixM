#pragma once
// Who leans a body in the air: the bones (the lean is in the pose, the ped stays upright) or the ped's own rotation, as far as
// the bones do not have it. A pose comes and goes slowly, but it can also be gone from one frame to the next (first person, a
// skeleton that changed, a fault), and the two ways do not lean quite alike. What is SEEN never jumps: the ped's rotation
// takes over where the bones were and goes on from there. Pure: tests/power_tests.cpp, suite "bones".
#include <algorithm>
#include <cmath>
#include "../../shared/hero_pose.hpp"
#include "../../shared/power_state.hpp"

namespace sixm::larp {
/// The lean of a pose as SET_ENTITY_ROTATION has it, degrees: pitch below 0 is belly down, to -270; roll to the right.
inline power::Attitude leanOf(const hero::Pose &p) {
    const hero::V3 up = hero::rotate(p.root, {0, 0, 1});
    constexpr float degrees = 57.2957795f;
    power::Attitude a;
    if (!std::isfinite(up.x + up.y + up.z) || !std::isfinite(p.rootWeight)) return a;
    a.pitch = std::atan2(-up.y, up.z) * degrees, a.roll = std::asin(std::clamp(up.x, -1.f, 1.f)) * degrees;
    if (a.pitch > 90.f) a.pitch -= 360.f;
    const float w = std::clamp(p.rootWeight, 0.f, 1.f);
    a.pitch *= w, a.roll *= w;
    return a;
}

class BodyLean {
  public:
    static constexpr float jump = .15f, easeS = .15f;  ///< a fade never changes by `jump` in a frame at 60 a second
    /// What the ped is turned by now. `taken`: the share the bones have on the screen, 0..1. `bones`: the pose's lean.
    /// `clips`: the lean of the way without bones.
    power::Attitude step(float taken, const power::Attitude &bones, const power::Attitude &clips, float dt) {
        taken = std::isfinite(taken) ? std::clamp(taken, 0.f, 1.f) : 0.f;
        const float p = clips.pitch + (bones.pitch - clips.pitch) * taken, r = clips.roll + (bones.roll - clips.roll) * taken;
        if (known_ && std::abs(taken - taken_) > jump) offPitch_ = pitch_ - p, offRoll_ = roll_ - r;
        const float k = std::exp(-std::max(std::isfinite(dt) ? dt : 0.f, 0.f) / easeS);
        offPitch_ *= k, offRoll_ *= k;
        if (std::abs(offPitch_) < .1f) offPitch_ = 0;
        if (std::abs(offRoll_) < .1f) offRoll_ = 0;
        known_ = true, taken_ = taken, pitch_ = p + offPitch_, roll_ = r + offRoll_;
        power::Attitude ped = clips;
        ped.pitch = clips.pitch * (1 - taken) + offPitch_, ped.roll = clips.roll * (1 - taken) + offRoll_;
        return ped;
    }
    float taken() const { return taken_; }
    /// The way without bones is what is mostly seen: its sky dive is wanted.
    bool clips() const { return taken_ < .5f; }
    /// The lean on the screen, bones and ped together, degrees.
    power::Attitude seen() const { power::Attitude a; a.pitch = pitch_, a.roll = roll_; return a; }

  private:
    float taken_{}, pitch_{}, roll_{}, offPitch_{}, offRoll_{};
    bool known_{};
};
}  // namespace sixm::larp
