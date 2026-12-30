#pragma once
// The world clock's rate as every SixM game takes it: adapters/larp/world_settings.hpp drops a whole world state whose
// clock time_scale is outside 0..120 (0.2.43 real-PC audit). The server clamps what it is configured with and what it
// sends (server/capabilities.cpp). Pure arithmetic, every platform.
#include <cmath>

namespace sixm {

inline constexpr double maxTimeScale = 120.0;
/// A rate the game takes: above the maximum, the maximum; negative or not a number, 1 (real time).
inline double clampTimeScale(double scale) {
    if (scale >= 0.0 && scale <= maxTimeScale) return scale;
    return std::isfinite(scale) && scale > maxTimeScale ? maxTimeScale : 1.0;
}

}  // namespace sixm
