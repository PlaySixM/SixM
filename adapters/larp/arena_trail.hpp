#pragma once
// SixM Arcade: the wall of light a car leaves behind. Every game draws the one of each car from where it sees the car; who
// touched one is the server's business. Pure (tests/arena_game_tests.cpp).
#include "../../shared/arena.hpp"
#include <deque>

namespace sixm::larp {

class ArenaTrail {
  public:
    static constexpr float step = 1.2f, jump = 25.f;  ///< farther in one go was no driving: the wall begins again
    static constexpr std::size_t most = 200;
    struct Point {
        arena::V3 at{};
        float along{};  ///< metres driven up to here
    };
    void add(arena::V3 p, float length) {
        if (!points_.empty()) {
            const auto d = p - points_.back().at;
            const float gone = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
            if (gone > jump) points_.clear();
            else if (gone < step) {
                tip_ = p;
                return;
            } else along_ += gone;
        }
        points_.push_back({p, along_}), tip_ = p;
        while (points_.size() > most || (points_.size() > 1 && along_ - points_[1].along > length)) points_.pop_front();
    }
    void clear() { points_.clear(); }
    /// f(from, to, k): k 0 at the old end, 1 at the car.
    template <class F> void each(float length, F &&f) const {
        for (std::size_t i = 0; i + 1 < points_.size(); ++i) f(points_[i].at, points_[i + 1].at, 1 - std::clamp((along_ - points_[i + 1].along) / std::max(1.f, length), 0.f, 1.f));
        if (!points_.empty()) f(points_.back().at, tip_, 1.f);
    }
    std::size_t size() const { return points_.size(); }

  private:
    std::deque<Point> points_;
    arena::V3 tip_{};
    float along_{};
};

}  // namespace sixm::larp
