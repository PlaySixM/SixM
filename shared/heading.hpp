#pragma once
// Headings in degrees as every SixM game takes them: (-180, 180] (adapters/larp/spawn_offer.hpp refuses a spawn offer
// outside -180..180: 0.2.43, a home entrance with heading = 270 left the join stuck at "world"). Configs and resources
// write 0-360 or any angle; the server normalises each heading it sends to a game. Pure arithmetic, every platform.
#include <cmath>

namespace sixm {

/// Any angle in degrees -> the same direction in (-180, 180]; not finite -> 0.
inline float normalHeading(double degrees) {
    if (!std::isfinite(degrees)) return 0.f;
    double d = std::fmod(degrees, 360.0);  // (-360, 360)
    if (d > 180.0) d -= 360.0;
    else if (d <= -180.0) d += 360.0;
    return float(d);
}

}  // namespace sixm
