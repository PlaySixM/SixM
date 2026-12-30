#pragma once
// Where a character without a home joins on a server that marked its own [[vitals.spawn_points]] with join = true
// (gameplay.toml). Without a marked point everybody joins at the marina, as before: many servers list only hospitals
// there, for respawns. A home, and the point after a respawn, still come first.
// Pure logic: the caller says what is clear.
#include "server/home_spawn.hpp"
#include <vector>

namespace sixm::joinspawn {

struct Point {
    Pose at;
    bool join = false;
};

/// The points characters join at, in the file's order.
inline std::vector<Pose> configured(const std::vector<Point> &points) {
    std::vector<Pose> out;
    for (const auto &[p, join] : points)
        if (join && std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) && std::abs(p.x) <= 100000 && std::abs(p.y) <= 100000 &&
            std::abs(p.z) <= 10000)
            out.push_back(p);
    return out;
}

/// Whether the owner replaced the stock point (the marina of the modes and presets, or the origin of the example files).
inline bool own(const std::vector<Point> &points) {
    const Pose &m = marina::starts[0];
    for (const auto &[p, join] : points)
        if ((p.x != 0 || p.y != 0 || p.z != 0) && !(std::hypot(p.x - m.x, p.y - m.y, p.z - m.z) <= 1.f)) return true;
    return false;
}

enum class Kind { clear, crowded, any };
struct Choice {
    Pose at;
    Kind kind = Kind::clear;
};
/// The first point, in the file's order, with room (it or a spot beside it, homespawn::candidates). After
/// marina::crowdedAfterMs one that only vehicles must leave free, after twice that the first point whatever stands there:
/// a join never waits for ever.
inline std::optional<Choice> choose(const std::vector<Pose> &points, const auto &clear, const auto &vehiclesClear, std::uint64_t waitedMs) {
    for (const Pose &p : points)
        if (auto at = homespawn::atHome(p, clear)) return Choice{*at, Kind::clear};
    if (points.empty() || waitedMs < marina::crowdedAfterMs) return {};
    for (const Pose &p : points)
        if (auto at = homespawn::atHome(p, vehiclesClear)) return Choice{*at, Kind::crowded};
    if (waitedMs < 2 * marina::crowdedAfterMs) return {};
    return Choice{points.front(), Kind::any};
}

}  // namespace sixm::joinspawn
