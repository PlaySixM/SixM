#pragma once
// SixM game module: what SixM's own code costs on the game's script fiber, per subsystem.
//
// Every section of the callback loop is timed with QueryPerformanceCounter. Every `windowMs` one line goes to
// ViceHook.log ("SixM perf ..."), then the counters restart. The line gives, for the window:
//   frames, fps and the game frame interval (average and longest) as seen between script resumptions;
//   hitch counts: frame intervals over 33, 50 and 100 ms;
//   ours_us_per_frame: everything SixM did on the fiber, divided by the frames;
//   per section: calls, average and longest microseconds, and the share of the window it used;
//   log dispatch cost on the script fiber. Disk flushes run off the game thread.
// The cost of the timer itself is two QPC reads per section (tens of nanoseconds).
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>

namespace sixm::larp::perf {

enum Section : unsigned {
    // Each observation tick (20 Hz while paired, 4 Hz or 1 Hz otherwise).
    capture, spawn, vehicles, remotes, presenter,
    // Each game frame while the loop runs per frame.
    world, guide, draw, blips, page, labels, heat, cars, peds, houses,
    // Dispatch once per frame.
    log,
    sectionCount
};
inline constexpr const char *sectionNames[sectionCount] = {
    "capture", "spawn", "vehicles", "remotes", "presenter",
    "world", "guide", "draw", "blips", "page", "labels", "heat", "cars", "peds", "houses", "log"};

inline std::int64_t qpc() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}
inline std::int64_t qpcFrequency() {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return f.QuadPart;
}

class FrameCost {
  public:
    struct Stat {
        std::uint64_t calls{};
        std::int64_t total{}, longest{};
    };
    explicit FrameCost(std::int64_t frequency = qpcFrequency(), unsigned windowMs = 10000)
        : frequency_(frequency), window_(frequency * windowMs / 1000) {}

    void add(Section s, std::int64_t ticks) {
        auto &st = stats_[s];
        ++st.calls;
        st.total += ticks;
        st.longest = (std::max)(st.longest, ticks);
    }
    /// At the start of each game frame the loop runs (after scriptWait returns).
    void frame(std::int64_t now) {
        if (lastFrame_) {
            const auto dt = now - lastFrame_;
            ++frames_;
            frameTotal_ += dt;
            frameLongest_ = (std::max)(frameLongest_, dt);
            if (dt > frequency_ * 33 / 1000) ++hitch33_;
            if (dt > frequency_ * 50 / 1000) ++hitch50_;
            if (dt > frequency_ / 10) ++hitch100_;
        }
        lastFrame_ = now;
    }
    /// A wait longer than a frame (the loop idles between ticks): the next frame interval is not a game frame.
    void idle() { lastFrame_ = 0; }
    bool due(std::int64_t now) {
        if (!windowStart_) windowStart_ = now;
        return now - windowStart_ >= window_;
    }
    const Stat &stat(Section s) const { return stats_[s]; }
    std::uint64_t frames() const { return frames_; }

    /// Writes the window's line into `out` and starts a new window. Returns the length written.
    int report(std::int64_t now, char *out, std::size_t size) {
        const double us = 1e6 / double(frequency_);
        const double windowUs = double((std::max<std::int64_t>)(1, now - windowStart_)) * us;
        std::int64_t ours = 0;
        for (unsigned s = 0; s < sectionCount; ++s)
            ours += stats_[s].total;
        int n = std::snprintf(out, size,
            "SixM perf window_ms=%.0f frames=%llu fps=%.1f frame_ms_avg=%.2f frame_ms_max=%.1f hitch33=%llu hitch50=%llu "
            "hitch100=%llu ours_us_per_frame=%.1f ours_pct=%.2f",
            windowUs / 1000, static_cast<unsigned long long>(frames_), frames_ * 1e6 / windowUs,
            frames_ ? double(frameTotal_) * us / 1000 / double(frames_) : 0.0, double(frameLongest_) * us / 1000,
            static_cast<unsigned long long>(hitch33_), static_cast<unsigned long long>(hitch50_),
            static_cast<unsigned long long>(hitch100_), frames_ ? double(ours) * us / double(frames_) : 0.0,
            100.0 * double(ours) * us / windowUs);
        for (unsigned s = 0; s < sectionCount && n > 0 && std::size_t(n) < size; ++s) {
            const auto &st = stats_[s];
            if (!st.calls) continue;
            n += std::snprintf(out + n, size - std::size_t(n), " %s=%llu/%.1f/%.0fus", sectionNames[s],
                               static_cast<unsigned long long>(st.calls), double(st.total) * us / double(st.calls),
                               double(st.longest) * us);
        }
        *this = FrameCost(frequency_, unsigned(window_ * 1000 / frequency_));
        windowStart_ = now;
        lastFrame_ = 0;
        return n < 0 ? 0 : (std::min)(n, int(size) - 1);
    }

  private:
    std::int64_t frequency_, window_;
    std::int64_t windowStart_{}, lastFrame_{};
    Stat stats_[sectionCount]{};
    std::uint64_t frames_{}, hitch33_{}, hitch50_{}, hitch100_{};
    std::int64_t frameTotal_{}, frameLongest_{};
};

/// Times one section: `perf::Timed t(cost, perf::draw);` around the call.
class Timed {
    FrameCost &cost_;
    Section section_;
    std::int64_t start_;

  public:
    Timed(FrameCost &cost, Section section) : cost_(cost), section_(section), start_(qpc()) {}
    Timed(const Timed &) = delete;
    Timed &operator=(const Timed &) = delete;
    ~Timed() { cost_.add(section_, qpc() - start_); }
};

/// A time budget in QPC ticks (GetTickCount64 advances in 15.6 ms steps, too coarse for a per-frame budget).
class Budget {
    std::int64_t end_;

  public:
    explicit Budget(double ms, std::int64_t frequency = qpcFrequency())
        : end_(qpc() + std::int64_t(ms * double(frequency) / 1000.0)) {}
    bool spent() const { return qpc() >= end_; }
};

}  // namespace sixm::larp::perf
