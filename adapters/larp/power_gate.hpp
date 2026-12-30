#pragma once
// Who is in the air with a power, for the rest of the game module (powers_host.inl writes it, as social_gate.hpp):
// a held replica is placed by the powers host, not walked by the movement driver, and the local player's own flight is not
// a fall, a skydive or a teleport to the hosts that watch for those.
#include <array>
#include <cstdint>

namespace sixm::larp {
struct PowerGate {
    bool local{};                   ///< the local player is moved by a power now
    std::uint64_t protectUntil{};   ///< GetTickCount64: no fall damage until then
    std::uint64_t steppedUntil{};   ///< GetTickCount64: a gate just moved the player (hex_host.inl): no teleport to protect
    std::uint64_t usedUntil{};      ///< GetTickCount64: a power is in use, so the game's idle camera stays away
    std::array<std::uint64_t, 32> held{};
    unsigned count{};

    bool holds(std::uint64_t entity) const noexcept {
        for (unsigned i = 0; i < count; ++i)
            if (entity && held[i] == entity) return true;
        return false;
    }
    void hold(std::uint64_t entity) noexcept {
        if (entity && count < held.size() && !holds(entity)) held[count++] = entity;
    }
    void clear() noexcept { count = 0; }
    bool protects(std::uint64_t now) const noexcept { return local || now < protectUntil; }
    bool inUse(std::uint64_t now) const noexcept { return local || now < usedUntil; }
    void used(std::uint64_t now) noexcept { usedUntil = now + 5000; }
};
inline PowerGate powerGate;

/// Why the powers' keys do nothing in this frame.
struct PowerBlock {
    const char *by{};   ///< nullptr: they work
    bool typing{};      ///< the keys are text now (the chat, a page): a letter is no refused power
    bool dark{};        ///< a curtain, a fade, a death card, or the player is not placed yet: nothing starts and nothing is drawn
    explicit operator bool() const noexcept { return by || dark; }
};
}  // namespace sixm::larp
