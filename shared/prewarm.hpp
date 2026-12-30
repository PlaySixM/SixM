#pragma once
// 0.2.43 teleport prewarm (prewarmCapability; server/population_world.hpp PopulationWorld::arrive): people and cars are
// at the new place before the teleport is over.
//
// The client tells the server where its game just put the player, before the bounded-movement relocation catches up
// (shared/relocation.hpp waits relocation::holdMs and the server answers a tick later): "prewarm <frame> <epoch> <x> <y>
// <z> <heading>", the server frame, the same numbers as "relocate". The server plans its people and cars there as if
// the player stood there for PopulationWorld::arrivalMs and counts the player's own view out (its game holds the screen
// dark: adapters/larp/teleport_curtain.hpp). Nothing else changes: the avatar still moves by "relocate".
// Pure functions: tested headless (entity-registry-tests "prewarm").
#include "shared/relocation.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace sixm::prewarm {

/// Client: a capture this far (metres, horizontally) from the one before is a jump to a new area.
inline constexpr float jumpM = 40.f;
/// Client: at most one prewarm per this long (a menu teleport holds the player at several heights over the spot).
inline constexpr unsigned long long everyMs = 1000;
/// Server: at most one prewarm a session per this long (a lost reply is not worth more).
inline constexpr unsigned long long serverEveryMs = 750;

inline std::string command(unsigned long long frame, unsigned long long epoch, Pose to) {
    auto text = relocation::command(frame, epoch, to);
    return "prewarm" + text.substr(8);  // "relocate" -> "prewarm", the numbers as they are
}

inline bool isCommand(std::string_view text) { return text.starts_with("prewarm ") || text == "prewarm"; }

/// The request in a "prewarm ..." command; nothing when it is malformed.
inline std::optional<relocation::Request> parse(std::string_view text) {
    if (!isCommand(text)) return std::nullopt;
    return relocation::parse("relocate" + std::string(text.substr(7)));
}

/// Client: whether the capture at (x, y) after the one at (px, py) is a jump to a new area (or the first capture).
inline bool jumped(bool hadPrevious, float px, float py, float x, float y) {
    if (!hadPrevious) return true;
    const float dx = x - px, dy = y - py;
    return dx * dx + dy * dy > jumpM * jumpM;
}

/// Client: a jump's height is often not its last one (the F8 menu holds the player some 30 m up until the ground is there).
/// The place is told again when the player is still over it but came down or up by more than settleM, `settles` times at
/// most within settleMs of the jump, so the server plans its people and cars at the height the player really stands at.
inline constexpr float settleM = 5.f;
inline constexpr unsigned long long settleMs = 8000;
inline constexpr unsigned settles = 3;
struct Settle {
    Pose told{};
    unsigned long long jumpMs{};  ///< 0: no jump to follow
    unsigned again{};
    void jumped(Pose at, unsigned long long now) { told = at, jumpMs = now ? now : 1, again = 0; }
    /// Whether the capture `at` has to be told again; it then counts as told.
    bool due(Pose at, unsigned long long now) {
        if (!jumpMs || again >= settles || now - jumpMs > settleMs) return false;
        const float dx = at.x - told.x, dy = at.y - told.y, dz = at.z - told.z;
        if (dx * dx + dy * dy > jumpM * jumpM || (dz <= settleM && dz >= -settleM)) return false;
        told = at, ++again;
        return true;
    }
};

}  // namespace sixm::prewarm
