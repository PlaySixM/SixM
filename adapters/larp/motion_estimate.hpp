#pragma once
// Smooth sync B: the local player's velocity, from
// positions read on every game frame with their QPC time, for the client's ~30 Hz samples (ObservationRecordV2).
//
// Before: the client turned two 50 ms-apart observations stamped with GetTickCount64 (15.6 ms steps) into a velocity:
// about +-25% speed noise. Now the game reads the player's position every frame and stamps it with QPC (microseconds):
// the velocity is the slope over at least baseUs of frames (a 60 ms window lags about 30 ms), or the game's own
// GET_ENTITY_VELOCITY once it has shown it agrees with the slope (VelocityCheck): the native table names that hash
// GET_ENTITY_VELOCITY in one source and a bone-position read in another (IN-GAME CHECK), so it is only used after
// agreeing while moving, and given up for good when it does not.
//
// Pure logic, no Windows or game headers: tests/smooth_sync.cpp drives it headlessly.
#include "native_pose.hpp"
#include <array>
#include <cmath>
#include <cstdint>

namespace sixm::larp {

struct MotionEstimate {
    Vec3f velocity{};
    std::uint32_t source{};  ///< 0 none yet, 1 slope of the frames, 2 the game's own velocity
};

/// Whether a velocity native reads what the frames show: decided after `decideAfter` moving frames.
struct VelocityCheck {
    static constexpr float movingAbove = 1.5f;  ///< units per second (about m/s): only moving frames are evidence
    static constexpr unsigned decideAfter = 16, wrongRunToDrop = 30;
    unsigned agree{}, disagree{}, wrongRun{};
    int verdict{};  ///< 0 deciding, 1 use it, -1 never (stop calling it)
    void observe(Vec3f native, Vec3f slope) {
        if (verdict < 0) return;
        const float speed = std::hypot(slope.x, slope.y, slope.z);
        if (!(speed > movingAbove)) return;
        const float off = std::hypot(native.x - slope.x, native.y - slope.y, native.z - slope.z);
        const bool close = off <= std::max(1.f, .25f * speed);
        if (verdict == 0) {
            close ? ++agree : ++disagree;
            if (agree + disagree >= decideAfter) verdict = disagree * 6 <= agree ? 1 : -1;
            return;
        }
        // In use: a long run of readings far from the frames (a frame-time hitch is a few) gives it up.
        wrongRun = off > std::max(3.f, .5f * speed) ? wrongRun + 1 : 0;
        if (wrongRun >= wrongRunToDrop) verdict = -1;
    }
};

class MotionEstimator {
  public:
    static constexpr std::uint64_t baseUs = 60000;     ///< the slope spans at least this much time
    static constexpr std::uint64_t windowUs = 300000;  ///< frames older than this are dropped
    static constexpr float jumpM = 30.f;               ///< one frame further than this: a teleport (history restarts)

    void reset() { count_ = 0; }
    VelocityCheck check;
    /// Whether the game's velocity native should still be read (deciding, or found to agree).
    bool wantNative() const { return check.verdict >= 0; }

    /// The player is at `at` on the frame of `us` (QPC microseconds); `native`: the game's velocity read this frame, if any.
    MotionEstimate observe(Vec3f at, std::uint64_t us, const Vec3f *native = nullptr) {
        if (count_) {
            const auto &last = at_(count_ - 1);
            if (us <= last.us) return last_;  // the same frame again
            if (us - last.us > windowUs || std::hypot(at.x - last.p.x, at.y - last.p.y, at.z - last.p.z) > jumpM) count_ = 0;
        }
        push({us, at});
        // Drop what is older than the window, keeping at least the newest two.
        while (count_ > 2 && us - at_(0).us > windowUs) pop();
        // The slope from the newest frame at least baseUs back (else the oldest one, if 20 ms or more).
        const Entry *base = nullptr;
        for (std::size_t i = count_ - 1; i-- > 0;) {
            if (us - at_(i).us >= baseUs) { base = &at_(i); break; }
        }
        if (!base && count_ >= 2 && us - at_(0).us >= 20000) base = &at_(0);
        MotionEstimate out;
        if (base) {
            const float dt = float(us - base->us) / 1e6f;
            out.velocity = {(at.x - base->p.x) / dt, (at.y - base->p.y) / dt, (at.z - base->p.z) / dt};
            out.source = 1;
        }
        if (native && std::isfinite(native->x) && std::isfinite(native->y) && std::isfinite(native->z)) {
            if (out.source) check.observe(*native, out.velocity);
            if (check.verdict > 0) out = {*native, 2};
        }
        last_ = out;
        return out;
    }

  private:
    struct Entry {
        std::uint64_t us{};
        Vec3f p{};
    };
    static constexpr std::size_t capacity = 64;
    std::array<Entry, capacity> ring_{};
    std::size_t head_{}, count_{};
    MotionEstimate last_{};
    const Entry &at_(std::size_t i) const { return ring_[(head_ + i) % capacity]; }
    void push(Entry e) {
        if (count_ == capacity) pop();
        ring_[(head_ + count_) % capacity] = e;
        ++count_;
    }
    void pop() {
        head_ = (head_ + 1) % capacity;
        --count_;
    }
};

}  // namespace sixm::larp
