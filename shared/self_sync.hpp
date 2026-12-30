#pragma once
// 0.2.42: the server's position of the local player, kept on the game's position while the player moves.
//
// The server moves a player only by integrating the client's movement intent (World::step: the game's velocity / 10 m/s,
// at most unit length). Nothing pulled that position back while the player moved: convergeStationary corrects only a
// player standing still (1.5 m/s), and a relocation only a gap over relocation::divergedM (30 m). Every lost or late
// observation, every observation gap over 600 ms (no movement sent for it) and every speed over 10 m/s added to an error
// that stayed until the player stopped. Everyone else draws the player at the server's position, so a running player
// was drawn metres away from where they were (a replay of the owner's pair log, 2026-12-16: mean 3.4 m, p90 5.9 m,
// p99 28.6 m while running) and shots, interest and tags followed the wrong spot.
//
// Now the game's position is compared with the server's every observation, lag-matched (the server's pose that arrived
// at A reflects the movement the client observed one round trip earlier, so it is compared with the game's position
// then, not now: a running player is not "behind" by speed x latency), and a moving intent gets a bounded correction
// towards the game: gainPerS m/s per metre of error, at most maxCorrection of the unit budget, never over unit length.
// The server sees ordinary movement: no protocol change, no new trust (the intent stays within the negotiated bound).
//
// Counters (Stats, one "self_sync" line every reportMs) show the effect in game: error mean/max while moving and while
// standing, how many intents carried a correction, how many hit the 10 m/s budget (the game moved faster than the server
// may follow: a car the server does not know about), observation gaps and relocations.
// Pure: tested headless (core-tests "self-sync").
#include "shared/types.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <optional>
#include <sstream>
#include <string>

namespace sixm::selfsync {

inline constexpr float deadbandM = 0.5f;      ///< an error up to this is left alone (lag-matching is not exact)
inline constexpr float gainPerS = 1.f;        ///< correction speed in m/s per metre of error (a 2 m error: 2 m/s)
inline constexpr float maxCorrection = .5f;   ///< at most this much of the unit budget (5 m/s) goes to the correction
inline constexpr float jumpM = 15.f;          ///< a larger error is a teleport or a door: the relocation handles it
inline constexpr unsigned long long historyMs = 2000;
inline constexpr unsigned long long reportMs = 10000;
inline constexpr unsigned long long defaultLagMs = 100;  ///< before the first round-trip sample

struct Error {
    float x{}, y{}, z{};
    float length() const { return std::hypot(x, y, z); }
};

/// The game's recent positions (server frame), by the client's clock when they were read.
class History {
    struct Entry {
        unsigned long long at;
        Pose pose;
    };
    std::deque<Entry> entries;

  public:
    void observed(Pose p, unsigned long long now) {
        if (!entries.empty() && now < entries.back().at) entries.clear();  // a clock going back: start afresh
        entries.push_back({now, p});
        while (entries.size() > 2 && now - entries.front().at > historyMs) entries.pop_front();
    }
    void clear() { entries.clear(); }
    bool empty() const { return entries.empty(); }
    /// The game's position at `at` (interpolated between the two readings around it); nothing when `at` is before the
    /// history (it would be a guess) or the history is empty. After the newest reading: the newest.
    std::optional<Pose> at(unsigned long long at) const {
        if (entries.empty() || at < entries.front().at) return std::nullopt;
        for (size_t i = entries.size(); i-- > 0;) {
            if (entries[i].at > at) continue;
            if (i + 1 >= entries.size()) return entries[i].pose;
            const auto &a = entries[i], &b = entries[i + 1];
            const float f = b.at > a.at ? float(double(at - a.at) / double(b.at - a.at)) : 1.f;
            return interpolatePose(a.pose, b.pose, f);
        }
        return std::nullopt;
    }
};

/// The lag-matched error: where the game was one round trip before the server's pose arrived, minus that pose.
/// Nothing without a reading that old. `spatial` false: height is not compared (the server keeps it).
inline std::optional<Error> lagMatched(const History &h, Pose authority, unsigned long long authorityAt, long rttMs,
                                       bool spatial = true) {
    const unsigned long long lag = rttMs > 0 ? static_cast<unsigned long long>(rttMs) : defaultLagMs;
    if (authorityAt < lag) return std::nullopt;
    const auto game = h.at(authorityAt - lag);
    if (!game) return std::nullopt;
    Error e{game->x - authority.x, game->y - authority.y, spatial ? game->z - authority.z : 0.f};
    if (!std::isfinite(e.length())) return std::nullopt;
    return e;
}

/// Adds the correction to a moving intent (`m` the game's velocity / 10, at most `limit` long: 1, or the granted
/// fastMotionLimit). Returns whether it did. A standing intent is convergeStationary's; an error within deadbandM or
/// over jumpM is left alone.
inline bool convergeMoving(Motion &m, Error e, float limit = 1.f) {
    const float speed = std::hypot(m.dx, m.dy, m.dz);
    const float error = e.length();
    if (!(speed > .005f) || !std::isfinite(error) || error <= deadbandM || error > jumpM) return false;
    // gainPerS m/s per metre, in units of the 10 m/s budget; at most maxCorrection.
    const float scale = std::min(gainPerS / 10.f, maxCorrection / error);
    float dx = m.dx + e.x * scale, dy = m.dy + e.y * scale, dz = m.dz + e.z * scale;
    const float length = std::hypot(dx, dy, dz);
    if (length > limit) {
        dx *= limit / length;
        dy *= limit / length;
        dz *= limit / length;
    }
    m.dx = dx;
    m.dy = dy;
    m.dz = dz;
    return true;
}

/// What the next in-game pass reads: one "self_sync" line every reportMs.
struct Stats {
    unsigned long long since{};
    unsigned moving{}, standing{}, corrected{}, saturated{}, gaps{}, relocations{}, unmatched{};
    double movingSum{}, standingSum{};
    float movingMax{}, standingMax{};

    void sample(float errorM, bool isMoving) {
        if (!std::isfinite(errorM)) return;
        if (isMoving) {
            ++moving;
            movingSum += errorM;
            movingMax = std::max(movingMax, errorM);
        } else {
            ++standing;
            standingSum += errorM;
            standingMax = std::max(standingMax, errorM);
        }
    }
    /// The line when reportMs have passed since the last one (and something was measured), and a fresh window.
    std::string take(unsigned long long now, long rttMs) {
        if (!since) since = now;
        if (now < since + reportMs) return {};
        std::string line;
        if (moving || standing || saturated || gaps || relocations) {
            auto r = [](double v) { return std::round(v * 100) / 100; };
            std::ostringstream o;
            o << "{\"event\":\"self_sync\",\"seconds\":" << (now - since) / 1000 << ",\"rtt_ms\":" << rttMs
              << ",\"moving_samples\":" << moving << ",\"moving_err_mean_m\":" << r(moving ? movingSum / moving : 0)
              << ",\"moving_err_max_m\":" << r(movingMax) << ",\"standing_samples\":" << standing
              << ",\"standing_err_mean_m\":" << r(standing ? standingSum / standing : 0)
              << ",\"standing_err_max_m\":" << r(standingMax) << ",\"corrected\":" << corrected
              << ",\"saturated\":" << saturated << ",\"observation_gaps\":" << gaps << ",\"unmatched\":" << unmatched
              << ",\"relocations\":" << relocations << "}\n";
            line = o.str();
        }
        *this = {};
        since = now;
        return line;
    }
};

}  // namespace sixm::selfsync
