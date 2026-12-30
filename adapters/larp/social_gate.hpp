#pragma once
// The game module's side of SixM Online's name tags and emotes that the remote players' code consults each frame
// (vicehook_callback.cpp RemoteReservations): how far name tags reach, and which remote players play an emote, so their
// movement driver leaves the replica alone meanwhile (a walk or stand task would end the scenario). social_host.inl
// keeps it up to date. Pure data and rules, tested headless (tests/social_tests.cpp). C++17.
#include <algorithm>
#include <array>
#include <cstdint>

namespace sixm::larp {

struct SocialGate {
    bool serverTags{true};       ///< the server's online.nametags "enabled" (servers without online.social: on)
    unsigned serverDistance{};   ///< the server's reach in metres; 0: none of its own
    bool userTags{true};         ///< the player's F8 > Online > Emotes & Name Tags > Show Name Tags
    std::array<std::uint64_t, 33> held{};
    unsigned heldCount{};

    /// The name tag reach (metres) for this frame: 0 hides every tag (playerTagOpacity draws nothing at range 0).
    unsigned tagRange(unsigned clientRange) const noexcept {
        if (!serverTags || !userTags) return 0;
        return serverDistance ? (std::min)(clientRange, serverDistance) : clientRange;
    }
    /// The remote player of this network entity plays an emote: its movement driver waits.
    bool holds(std::uint64_t entity) const noexcept {
        if (!entity) return false;
        for (unsigned i = 0; i < heldCount && i < held.size(); ++i)
            if (held[i] == entity) return true;
        return false;
    }
    void hold(std::uint64_t entity) noexcept {
        if (!entity || holds(entity) || heldCount >= held.size()) return;
        held[heldCount++] = entity;
    }
    void clearHolds() noexcept { heldCount = 0; }
};

/// The game module's one gate (social_host.inl writes it; the remote players read it).
inline SocialGate socialGate;

/// A held replica is released once its player has walked off: the server's target moved this far (metres, in the
/// game's own units) from where the emote started.
constexpr float socialReleaseDistance = 0.75f;
inline bool socialMovedAway(float ax, float ay, float bx, float by) noexcept {
    const float dx = ax - bx, dy = ay - by;
    return dx * dx + dy * dy > socialReleaseDistance * socialReleaseDistance;
}

}  // namespace sixm::larp
