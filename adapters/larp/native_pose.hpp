#pragma once
// A pose and a velocity in the game's own (native) frame. No Windows or game headers: shared by the game module, the
// client's side of the larp mailboxes and the headless tests (ped_follow.hpp).
#include <cmath>
namespace sixm::larp {
struct NativePose {
    float x{}, y{}, z{}, radians{};
    bool valid() const {
        return std::isfinite(x) && std::isfinite(y) && std::isfinite(z) && std::isfinite(radians) &&
            std::abs(x)<=1e7 && std::abs(y)<=1e7 && std::abs(z)<=1e7 && std::abs(radians)<=3.142f;
    }
};
struct Vec3f {
    float x{}, y{}, z{};
};
static_assert(sizeof(NativePose) == 16 && sizeof(Vec3f) == 12, "mailbox records hold these by value");
}  // namespace sixm::larp
