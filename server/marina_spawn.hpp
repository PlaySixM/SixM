#pragma once
#include "shared/types.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

namespace sixm::marina {
// Server-space points from the marina start and the local A/B capture for world 7001.
// These observations establish coordinates. Scene occupancy still needs title-side qualification.
inline constexpr std::array<Pose, 3> starts{{
    {-33.074890f, 43.542465f, 28.472508f, 2.792256f},
    {-32.806621f, 39.584873f, 28.472508f, 2.792060f},
    {-31.648237f, 36.730026f, 28.472508f, 2.792060f}
}};

inline bool overlaps(Pose a, Pose b, double radius) {
    return std::abs(a.z - b.z) < 3 && std::hypot(a.x - b.x, a.y - b.y) < radius;
}

inline std::optional<Pose> available(float heading, const auto &clear) {
    for (Pose candidate : starts) {
        candidate.heading = heading;
        if (clear(candidate)) return candidate;
    }
    return {};
}

// 0.2.43 real-PC audit: the three slots lie within about 7 m, and one SixM car parked by the middle one kept all three
// blocked, so every joiner without a home waited on "world" until the loading timeout.
/// A SixM vehicle keeps a slot free: an occupied one within 6 m (it may move off any moment), an empty one only when it
/// stands on the spot (2.5 m: the character would be placed in it).
inline bool vehicleBlocks(Pose vehicle, Pose slot, bool occupied) { return overlaps(vehicle, slot, occupied ? 6.0 : 2.5); }
/// After this long with every slot taken by players (standing there, or offered one and loading), a joiner is offered the
/// first slot no vehicle blocks anyway: two characters a moment apart at one dock point beat a join that never ends.
inline constexpr std::uint64_t crowdedAfterMs = 15000;
/// The slot for a joiner that has waited `waitedMs` for one: a clear one, or after crowdedAfterMs one only vehicles must
/// leave free (`crowded` says which).
inline std::optional<Pose> choose(float heading, const auto &clear, const auto &vehiclesClear, std::uint64_t waitedMs, bool &crowded) {
    crowded = false;
    if (auto slot = available(heading, clear)) return slot;
    if (waitedMs < crowdedAfterMs) return {};
    crowded = true;
    return available(heading, vehiclesClear);
}
} // namespace sixm::marina
