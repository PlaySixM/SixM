#pragma once
// Inputs of a player who is not ready (loading, or held while its game is away): dropped, never a reason to close by
// themselves. A client makes at most about 50 a second (30 samples, 20 of a car). Behind a stalled line they pile up and
// arrive in one go: at most the 60 s of silence the server allows, 3,000 inputs. Until 0.2.48 more than 120 in a second closed
// the connection, and players lost theirs because their PC or line had stood still for a few seconds while loading.
#include <cstdint>

namespace sixm {

class HeldInputs {
  public:
    static constexpr std::uint64_t windowMs = 1000;
    static constexpr unsigned floodPerWindow = 600;  ///< twelve times what a client sends
    static constexpr unsigned floodWindows = 10;     ///< in a row: over 6,000 inputs, twice the longest stall
    /// One dropped input. True: a flood that no stall explains.
    bool flooding(std::uint64_t now) {
        if (now - from_ >= windowMs) {
            full_ = count_ > floodPerWindow && now - from_ < 2 * windowMs ? full_ + 1 : 0;
            from_ = now;
            count_ = 0;
        }
        return ++count_ > floodPerWindow && full_ + 1 >= floodWindows;
    }

  private:
    std::uint64_t from_{};
    unsigned count_{}, full_{};
};

}  // namespace sixm
