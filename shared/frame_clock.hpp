#pragma once
// How long the game's frame is that is being made now, for whatever SixM places itself on every frame.
//
// The module's script runs somewhere inside a game frame, a few milliseconds earlier or later each time (what runs before
// it takes longer on some frames: SixM's own 50 ms work, the game's streaming). The time between two of its calls is
// therefore not the time between two pictures. A bike at 40 m/s placed by the first moved 0.7 m on one picture and 2 m on
// the next, while the pictures came evenly (seen 2026-12-25: 207, 113 and 170 km/h on neighbouring frames).
//
// So the game's own step is used: GET_FRAME_TIME, or the way GET_GAME_TIMER went when script calls and frames do not go
// one to one. It moves the rest of the world by the same step. Neither was proven on this build, so they are used only
// while they add up to the clock on the wall; until then, and if they never do, the calls' own times with the jitter
// taken out. Pure logic (tests/frame_clock_tests.cpp).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace sixm {

class FrameClock {
  public:
    static constexpr double hitchS = .1;        ///< a longer frame: the game stood still, nothing is learned from it
    static constexpr double trustSpanS = .5, trustShare = .1;
    static constexpr std::int64_t apartUs = 60000;  ///< us() is never further than this from the wall clock

    /// Once in each pass of the script's frame loop. `wallUs`: microseconds that only go up. `frameS`: the game's frame time in
    /// seconds; `gameMs`: its timer; nothing when it cannot be read.
    void tick(std::uint64_t wallUs, std::optional<float> frameS, std::optional<std::int32_t> gameMs) {
        const auto wasWall = wall_;
        const auto wasMs = ms_;
        wall_ = wallUs, ms_ = gameMs;
        if (!wasWall || wallUs <= wasWall) {
            step_ = 0;
            if (!wasWall) us_ = wallUs;
            return;
        }
        const double wall = double(wallUs - wasWall) * 1e-6;
        const std::optional<double> game = fromGame(frameS, wasMs && gameMs ? std::optional(*gameMs - *wasMs) : std::nullopt);
        judge(game, wall);
        const double even = evened(wall);
        step_ = trusted_ && game ? *game : even;
        time_ += step_;
        pace(wallUs);
    }
    /// The frame being made now, in seconds; 0 when the game's time stands still (or on a second call in one frame).
    double step() const { return step_; }
    /// All the steps so far, in seconds.
    double time() const { return time_; }
    /// The wall clock without the script's jitter, for poses that carry a wall time: it goes on by the frames' steps.
    std::uint64_t us() const { return us_; }
    /// The game's own time is used, not the evened wall clock.
    bool game() const { return trusted_; }

  private:
    std::optional<double> fromGame(std::optional<float> frameS, std::optional<std::int32_t> ms) {
        if (frameS && !(std::isfinite(*frameS) && *frameS >= 0 && *frameS <= 1)) frameS.reset();
        if (ms && (*ms < 0 || *ms > 5000)) ms.reset();
        quiet_ = ms && *ms > 0 ? 0 : std::min(quiet_ + 1, 100);
        const bool timer = ms && quiet_ < 20;  // one that never moves says nothing
        if (timer && *ms == 0) return 0.;      // called again in the same frame
        if (!frameS || !(*frameS > 0)) return timer ? std::optional(*ms * 1e-3) : std::nullopt;
        // A frame was missed, or that native is not this frame's time: the timer covers it (in whole milliseconds).
        if (timer && std::abs(*ms * 1e-3 - *frameS) > .0021) return *ms * 1e-3;
        return double(*frameS);
    }
    void judge(const std::optional<double> &game, double wall) {
        if (!game) {
            trusted_ = false;
            sumGame_ = sumWall_ = 0;
            return;
        }
        if (wall > hitchS) return;
        sumGame_ += *game, sumWall_ += wall;
        if (sumWall_ < trustSpanS) return;
        trusted_ = std::abs(sumGame_ - sumWall_) <= trustShare * sumWall_;
        sumGame_ = sumWall_ = 0;
    }
    /// The time between two calls with the jitter taken out: the mean of the last ones, and a little of what is still owed.
    double evened(double wall) {
        if (wall > hitchS) {
            count_ = 0, owed_ = 0;
            return wall;
        }
        last_[at_++ % last_.size()] = wall;
        count_ = std::min(count_ + 1, last_.size());
        double sum = 0;
        for (std::size_t i = 1; i <= count_; ++i) sum += last_[(at_ - i) % last_.size()];
        const double mean = sum / double(count_);
        owed_ += wall;
        const double step = std::max(mean * .5, mean + (owed_ - mean) * .04);
        owed_ -= step;
        return step;
    }
    void pace(std::uint64_t wallUs) {
        std::int64_t next = std::int64_t(us_) + std::llround(step_ * 1e6);
        const auto off = std::int64_t(wallUs) - next;
        if (std::abs(off) > apartUs) next = std::int64_t(wallUs);
        else {  // follows slowly: at most 2 % faster or slower than the frames
            const double most = step_ * 1e6 * .02;
            next += std::llround(std::clamp(double(off) * (1 - std::exp(-step_ / 1.)), -most, most));
        }
        us_ = std::uint64_t(std::max(next, std::int64_t(us_)));
    }

    std::uint64_t wall_{}, us_{};
    std::optional<std::int32_t> ms_;
    double step_{}, time_{}, sumGame_{}, sumWall_{}, owed_{};
    std::array<double, 24> last_{};
    std::size_t at_{}, count_{};
    int quiet_{100};
    bool trusted_{};
};

/// How evenly something moves from picture to picture: how far each step is off the mean of the ones beside it, as a share
/// of it. For the log, so that a jerk can be told from a number and not only from a recording.
class Evenness {
  public:
    struct Result { std::size_t frames{}; double median{}, most{}; };  ///< shares; `most`: 9 of 10 are under it
    void step(double metres) {
        if (n_ >= 2 && a_ > least && b_ > least && metres > least && count_ < off_.size())
            off_[count_++] = float(std::abs(b_ - (a_ + metres) * .5) / b_);
        a_ = b_, b_ = metres, n_ = std::min(n_ + 1, 2);
    }
    void gap() { n_ = 0; }
    Result take() {
        Result r{count_, 0, 0};
        if (count_) {
            const auto end = off_.begin() + std::ptrdiff_t(count_);
            std::sort(off_.begin(), end);
            r.median = off_[count_ / 2], r.most = off_[count_ * 9 / 10];
        }
        count_ = 0;
        return r;
    }

  private:
    static constexpr double least = .05;  ///< metres: slower than this per frame is no motion to judge
    std::array<float, 2048> off_{};
    std::size_t count_{};
    double a_{}, b_{};
    int n_{};
};

}  // namespace sixm
