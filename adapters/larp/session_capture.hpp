#pragma once
#include <cstdint>

namespace sixm::larp {
// A diagnostic capture is timed. A private game pair ties capture to its controller.
inline bool captureActive(uint64_t deadline, uint64_t now, bool session) {
    return deadline != 0 && (session || now < deadline);
}
inline bool sampleLeaseExpired(uint64_t elapsed, bool session) {
    // Both local games can stall together during background rendering or a save prompt.
    // Only a checked, advancing frame with the same character can resume this interval.
    return elapsed > (session ? 30000u : 1500u);
}
}
