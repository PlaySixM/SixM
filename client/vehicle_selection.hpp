#pragma once
// 0.2.43: which SixM cars the game shows when the stream holds more than it can. Until 0.2.42 the game showed the first 16 to arrive and refused the rest until one of those left the
// 400 m stream: at the marina the car a player walked to could be the 17th and never appear. Now the nearest
// VehicleReplicas::maxShown are shown; the car this client drives always is. A car already shown counts `hysteresis`
// metres nearer than it is, so two cars at the edge of the set do not swap places on every pass. Pure; the server frame.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <tuple>
#include <vector>

namespace sixm {

struct VehicleCandidate {
    std::uint64_t entity{};
    float x{}, y{}, z{};
    bool shown{};   ///< the game has (or is making) this car now
    bool pinned{};  ///< always shown: the car this client drives
};
inline constexpr float selectionHysteresisM = 20.f;

/// The entities to show, at most `cap`: pinned ones, then the nearest to `viewer` (no viewer known: the cars already
/// shown, then by entity).
inline std::vector<std::uint64_t> nearestVehicles(const std::vector<VehicleCandidate> &cars, std::optional<std::tuple<float, float, float>> viewer,
                                                  std::size_t cap, float hysteresis = selectionHysteresisM) {
    struct Ranked { int group; float key; std::uint64_t entity; };
    std::vector<Ranked> ranked;
    ranked.reserve(cars.size());
    for (const auto &c : cars) {
        float key = 0;
        if (viewer) {
            const auto [vx, vy, vz] = *viewer;
            const float d = std::hypot(c.x - vx, c.y - vy, c.z - vz);
            key = (std::isfinite(d) ? d : 1e30f) - (c.shown ? hysteresis : 0.f);
        } else {
            key = c.shown ? 0.f : 1.f;
        }
        ranked.push_back({c.pinned ? 0 : 1, key, c.entity});
    }
    std::sort(ranked.begin(), ranked.end(), [](const Ranked &a, const Ranked &b) {
        return std::tie(a.group, a.key, a.entity) < std::tie(b.group, b.key, b.entity);
    });
    std::vector<std::uint64_t> out;
    for (const auto &r : ranked) {
        if (out.size() >= cap) break;
        out.push_back(r.entity);
    }
    return out;
}

} // namespace sixm
