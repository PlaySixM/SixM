#pragma once
// Skyhook: does the game leave the bike where the flight model puts it? A stock motorcycle has its own physics (it leans,
// steers and falls by itself), and nobody has seen yet whether they fight a velocity and a rotation set every frame. So
// what was set is compared with what is read back, and when they keep disagreeing the module changes over by itself:
//   placed     the bike's own physics are frozen while it flies and it is put at its place every frame (the first way)
//   velocity   the game moves the bike by the velocity it was given (the second way)
//   off        that did not hold either: no hover on this game, an ordinary motorcycle
// Placed comes first since 2026-12-25: in the game it held to 0.0 m/s, while the bike flew 6 m/s off the velocity it was
// given at speed, and the change from the one to the other in the middle of a flight is a jerk of its own.
// Compared over half a second, never frame by frame: the game may move the bike by the frame before, and frames are uneven.
// Half a second in which it touches something says nothing. Pure logic (tests/hoverbike.cpp).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>

namespace sixm::hover {

class HoldWatch {
  public:
    enum class Way { velocity, placed, off };
    static constexpr double spanS = .5, driftMps = 3, driftShare = .08, turnDeg = 5;
    static constexpr int badSpans = 3, leastFrames = 8, reportSpans = 6;
    /// What was set on the last frame, and what is read on this one. Angles in radians; the attitude only when it can be read.
    struct Put { double x{}, y{}, z{}, vx{}, vy{}, vz{}, yaw{}, pitch{}, bank{}; };
    struct Read { double x{}, y{}, z{}, yaw{}, pitch{}, bank{}; bool attitude{}; };

    Way way() const { return way_; }
    /// Start with the velocity (a test in the game that compares the two).
    void velocityFirst() { if (way_ == Way::placed && !changed_) way_ = Way::velocity, changed_ = false, last_ = Way::placed, rest(); }
    /// After this frame's values were set.
    void put(const Put &p) { put_ = p, have_ = true; }
    /// Nothing was set (it stands, the rider got off): the measure starts again, what was found out stays.
    void rest() { have_ = false, bad_ = 0, clear(); }
    /// At the start of a frame, before anything is set. `touching`: it is at a wall or on the ground, or was knocked.
    /// True: the way changed just now; why() says what was measured.
    bool look(double dt, const Read &r, bool touching) {
        if (!have_ || way_ == Way::off) return false;
        if (!(dt > 0) || dt > .1 || !std::isfinite(r.x + r.y + r.z + r.yaw)) return clear(), false;  // the game stood still
        const double mx = r.x - put_.x, my = r.y - put_.y, mz = r.z - put_.z;
        if (std::hypot(mx, my, mz) > 40) return clear(), false;  // it was put somewhere else
        ex_ += mx - put_.vx * dt, ey_ += my - put_.vy * dt, ez_ += mz - put_.vz * dt;
        far_ += std::hypot(put_.vx, put_.vy, put_.vz) * dt;
        double turned = std::abs(wrapped(r.yaw - put_.yaw));
        if (r.attitude) turned = std::max({turned, std::abs(wrapped(r.pitch - put_.pitch)), std::abs(wrapped(r.bank - put_.bank))});
        turn_ += turned * dt;
        time_ += dt;
        ++frames_;
        touched_ = touched_ || touching;
        if (time_ < spanS) return false;
        const double drift = std::hypot(ex_, ey_, ez_) / time_, speed = far_ / time_, turn = turn_ / time_ * 57.29577951308232;
        const bool counts = !touched_ && frames_ >= leastFrames;
        clear();
        if (!counts) return false;
        drift_ = drift, turnedDeg_ = turn;
        worstDrift_ = std::max(worstDrift_, drift), worstTurn_ = std::max(worstTurn_, turn);
        if (spans_ < reportSpans && ++spans_ == reportSpans) report_ = true;
        bad_ = drift > driftMps + driftShare * speed || turn > turnDeg ? bad_ + 1 : 0;
        if (bad_ < badSpans) return false;
        change(way_);
        return true;
    }
    /// A native of the placed way did not answer: the velocity, unless that did not hold before.
    void cannotPlace() { change(Way::placed); }
    std::string why() const {
        char s[120];
        std::snprintf(s, sizeof s, "set against read back: %.1f m/s and %.1f degrees apart", drift_, turnedDeg_);
        return s;
    }
    /// Once, after the first three seconds in the air: how well it holds, for the log.
    std::string report() {
        if (!report_) return {};
        report_ = false;
        char s[120];
        std::snprintf(s, sizeof s, "%s holds: at most %.1f m/s and %.1f degrees from what was set", way_ == Way::placed ? "placing it" : "its velocity", worstDrift_, worstTurn_);
        return s;
    }

  private:
    Way way_{Way::placed}, last_{Way::velocity};  ///< the one used, and the one tried after it
    bool changed_{};
    Put put_{};
    bool have_{}, touched_{}, report_{};
    double ex_{}, ey_{}, ez_{}, far_{}, turn_{}, time_{}, drift_{}, turnedDeg_{}, worstDrift_{}, worstTurn_{};
    int frames_{}, bad_{}, spans_{};
    static double wrapped(double a) { return std::remainder(a, 6.283185307179586); }
    void clear() { ex_ = ey_ = ez_ = far_ = turn_ = time_ = 0, frames_ = 0, touched_ = false; }
    void change(Way failed) {
        if (way_ != failed) return;
        way_ = std::exchange(changed_, true) ? Way::off : last_;
        bad_ = 0, spans_ = 0, worstDrift_ = worstTurn_ = 0, have_ = false, report_ = false;
        clear();
    }
};

}  // namespace sixm::hover
