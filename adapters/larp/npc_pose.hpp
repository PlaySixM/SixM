#pragma once
// The poses a server holds a person in (msix.npcs.set_state: hands_up, cower; a player arrested), 0.2.49: the game's own
// clips, played with ClipPlayer (scripted_anim.hpp). TASK_HANDS_UP takes every argument, returns and shows nothing on
// 1.0.2.1, and TASK_COWER leaves some models standing. Pure: tests/scripted_anim.cpp.
#include "scripted_anim.hpp"

namespace sixm::larp {

enum class NpcPose : std::uint8_t { none, handsUp, cower };

inline NpcPose poseOfState(std::uint8_t state) { return state == 1 ? NpcPose::handsUp : state == 2 ? NpcPose::cower : NpcPose::none; }

/// durationMs 0: until it is stopped.
inline anim::Clip clipOf(NpcPose pose, int durationMs = 0) {
    anim::Clip c{};
    if (pose == NpcPose::none) return c;
    c.dict = pose == NpcPose::handsUp ? anim::joaat("ambient@scenarios@shared@stand@feettogether@armsup@male_a@base")
                                      : anim::joaat("ambient@scenarios@shared@kneel@bkneedown@male_a@average@base");
    c.clip = anim::joaat("base");
    c.flags = anim::flag::loop;
    c.blendIn = c.blendOut = .3f;
    c.durationMs = durationMs > 0 ? durationMs : -1;
    return c;
}

/// One person held in a pose: the clip starts, and starts again when something ended it. Three failures and it gives up
/// (failed(): the caller falls back to the game's task). N as for ClipPlayer.
template <class N> class PoseHold {
  public:
    static constexpr unsigned maxFailures = 3;
    static constexpr std::uint64_t againMs = 500;
    NpcPose pose() const { return pose_; }
    bool failed() const { return failures_ >= maxFailures; }
    bool shown() const { return player_.playing(); }
    void set(N &n, const typename N::Ped &ped, NpcPose pose) {
        if (pose == pose_) return;
        player_.stop(n, ped);
        pose_ = pose;
        failures_ = 0;
        againAt_ = 0;
    }
    /// Every frame. True on the frame it was first seen playing.
    bool step(N &n, const typename N::Ped &ped, std::uint64_t now) {
        if (pose_ == NpcPose::none || failed()) return false;
        anim::Step s = anim::Step::none;
        if (!player_.busy()) {
            if (now < againAt_) return false;
            againAt_ = now + againMs;
            s = player_.begin(n, ped, clipOf(pose_), now);
        } else s = player_.step(n, ped, now);
        switch (s) {
        case anim::Step::started: failures_ = 0; return true;
        case anim::Step::noDictionary: case anim::Step::loadTimeout: case anim::Step::neverStarted: case anim::Step::unavailable: ++failures_; break;
        default: break;
        }
        return false;
    }

  private:
    anim::ClipPlayer<N> player_{};
    NpcPose pose_{};
    unsigned failures_{};
    std::uint64_t againAt_{};
};

}  // namespace sixm::larp
