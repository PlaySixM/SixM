#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace sixm::larp {

// The title can report an unavailable player or invalid vitals during admission.
// Consume a server revision only after the local character can receive it.
class NativeHealthDelivery {
public:
    struct Reading { int current{}, maximum{}; };

    template<class Read, class Write>
    void update(std::uint32_t revision, float fraction, std::uint64_t now, Read read, Write write) {
        if (!revision || revision == applied_ || unavailable_ || !std::isfinite(fraction) ||
            fraction < 0.f || fraction > 1.f || now < retryAt_) return;
        // A server health of 0 (a past death, or vitals not yet loaded at admission) is never pushed into the game:
        // it set the player to 1 HP right after joining (report 2026-12-13). The game handles death itself.
        if (fraction <= 0.f) { applied_ = revision; return; }
        const Reading vitals = read();
        if (vitals.maximum <= 0 || vitals.current <= 0) {
            retryAt_ = now + 500;
            return;
        }
        const int target = std::clamp(static_cast<int>(std::lround(double(fraction) * vitals.maximum)), 1, vitals.maximum);
        if (std::abs(target - vitals.current) > 1 && !write(target)) {
            unavailable_ = true;
            return;
        }
        applied_ = revision;
    }
private:
    std::uint32_t applied_{};
    std::uint64_t retryAt_{};
    bool unavailable_{};
};

} // namespace sixm::larp
