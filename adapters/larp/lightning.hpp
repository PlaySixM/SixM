#pragma once
// Lightning for the thunder weathers (0.2.49). A server's weather is held (persistent), and held "thunder" showed rain clouds
// and nothing else, so the module asks the game for the flashes: at moments worked out from the PC's
// UTC clock, so that everybody sees them at about the same time without a message. Pure: tests/player_orders_tests.cpp.
#include <cstdint>
#include <string_view>

namespace sixm::larp::lightning {
inline constexpr std::uint64_t slotMs = 2000;
/// Mean seconds between two flashes; 0: a weather without.
inline unsigned meanSeconds(std::string_view weather) {
    return weather == "thunder" ? 14 : weather == "thunder_lightning" ? 7 : weather == "thunder_storm" ? 9 : 0;
}
/// Whether the slot of `utcMs` holds a flash, and when in it (ms).
inline bool strikes(std::uint64_t utcMs, unsigned mean, unsigned &atMs) {
    if (!mean) return false;
    std::uint64_t h = (utcMs / slotMs) * 0x9E3779B97F4A7C15ull;
    h = (h ^ (h >> 32)) * 0xD6E8FEB86659FD93ull;
    h ^= h >> 32;
    atMs = unsigned((h >> 40) % (slotMs - 200));
    return h % (mean * 1000 / slotMs) == 0;
}
/// Every look (at least 5 a second): true once per flash.
class Clock {
    std::uint64_t slot_{};
  public:
    bool due(std::uint64_t utcMs, unsigned mean) {
        unsigned at = 0;
        const std::uint64_t slot = utcMs / slotMs;
        if (slot == slot_ || !strikes(utcMs, mean, at) || utcMs % slotMs < at) return false;
        slot_ = slot;
        return utcMs % slotMs < at + 400u;  // a look that came late shows none
    }
};
}  // namespace sixm::larp::lightning
