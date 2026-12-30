#pragma once
// SixM Arcade: what the rest of the game module has to know about the arena (arena_host.inl writes it, as power_gate.hpp).
#include <cstdint>

namespace sixm::larp {
struct ArenaGate {
    bool inside{};                 ///< the player is in an arena, or on the way in or out: their places are no teleports
    bool harmless{};               ///< nothing hurts the player: rules say so, they watch, or they are held
    bool hud{};                    ///< the match HUD is up: SixM's own boxes in its way stay away
    int minute{-1};                ///< minute of the day the arena's sky stands at, -1: the world's
    std::uint32_t weather{};       ///< the arena's weather, 0: the world's
    std::uint64_t movedUntil{};    ///< GetTickCount64: the arena put the player somewhere a moment ago
    bool moved(std::uint64_t now) const noexcept { return inside || now < movedUntil; }
};
inline ArenaGate arenaGate;
}  // namespace sixm::larp
