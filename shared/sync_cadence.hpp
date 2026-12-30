#pragma once
#include <cstdint>

namespace sixm {
// Keep the phase across normal polling jitter. A long pause consumes one
// slot, never a backlog. A very late poll leaves at least half a period
// before the next send, even if the next frame is just a millisecond away.
inline bool syncDue(std::uint64_t &next, std::uint64_t now, std::uint64_t period) {
    if (!period || now < next) return false;
    const auto late = now - next;
    if (!next || late >= period) next = now + period;
    else if (late > period / 2) next = now + period - period / 2;
    else next += period;
    return true;
}

// The game publishes at about 10 Hz. Its latest-value mailboxes can be read
// more often without resending the same sequence on the network.
// 5, not 25: a report waited 0 to 25 ms for the poll, and nothing told the server
// or a viewer how long. At 40 m/s that is a metre, different for every sample.
inline constexpr std::uint64_t ownerPollMs = 5;
}
