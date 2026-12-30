#pragma once
// SixM Online player actions in the game (F8 > Online > Players > a player; online.chat): where a teleport puts the
// player, where the spectate camera stands, and when the streaming focus moves. The game's frame throughout: heading in
// radians, an entity's front is (-sin h, cos h) (creator_records.hpp). Pure functions, tested headless
// (tests/menu_tests.cpp "players"); player_actions_host.inl makes the game calls. C++17.
#include <cmath>
#include <cstdint>

namespace sixm::larp {

struct ActionPoint {
    float x{}, y{}, z{};
};

/// Teleport to Player: the spot behind someone at (x, y, z) facing `heading`: 2 m on foot, 7 m when you bring your car (it
/// must not land on them or their car). z stays theirs: they stand on loaded ground.
/// `exact` (a server script's own point, 0.2.49): that very point; nobody is standing there.
inline ActionPoint teleportSpot(float x, float y, float z, float heading, bool withVehicle, bool exact = false) noexcept {
    if (exact) return {x, y, z};
    const float back = withVehicle ? 7.f : 2.f;
    const float h = std::isfinite(heading) ? heading : 0.f;
    return {x + std::sin(h) * back, y - std::cos(h) * back, z};
}

/// A teleport is placed while its request is fresh: the ground there may take a while to stream in.
inline constexpr std::uint64_t teleportFreshMs = 30000;
/// Without loaded collision after this long the player waits at the spot, frozen, as SharedSpawn's far placement does.
inline constexpr std::uint64_t teleportHoldAfterMs = 4000;

/// The first seconds at a new place. The spot behind someone can be inside a closed building, which has no floor, and the
/// game can say "collision loaded" before the ground is there: the player fell 160 m under the street (seen 2026-12-24). A
/// player who falls with nothing below is put on solid ground (Landing::safe) and held until the game finds it there. Falling off a roof is left alone: there is ground below. Someone who
/// stands is never held.
class ArrivalGuard {
public:
    enum class Do { nothing, hold, release };
    static constexpr std::uint64_t holdMs = 8000, watchMs = 5000;  ///< one hold at most; how long a fall is watched for
    static constexpr float fellM = 3.f;
    static constexpr unsigned maxCatches = 2;

    void begin(float z, std::uint64_t now) noexcept { *this = {}; active_ = true; z_ = z; since_ = now; }
    void stop() noexcept { *this = {}; }
    bool active() const noexcept { return active_; }
    bool held() const noexcept { return held_; }
    /// Each tick. z: the player's height now; ground: whether the game finds ground below them, asked only when needed.
    /// hold: put them back and freeze them; release: let them go.
    template <class Ground> Do step(std::uint64_t now, float z, Ground &&ground) {
        if (!active_) return Do::nothing;
        if (held_) {
            if (!ground() && now - since_ < holdMs) return Do::nothing;
            held_ = false;
            since_ = now;
            return Do::release;
        }
        if (std::isfinite(z) && z < z_ - fellM && catches_ < maxCatches && !ground()) {
            ++catches_;
            held_ = true;
            since_ = now;
            return Do::hold;
        }
        if (now - since_ >= watchMs) active_ = false;
        return Do::nothing;
    }

private:
    bool active_{}, held_{};
    float z_{};
    std::uint64_t since_{};
    unsigned catches_{};
};

/// The spectate camera: behind and above the player it follows, looking at their upper body.
struct SpectateShot {
    float x{}, y{}, z{};       ///< where the camera stands
    float pitch{}, yaw{};      ///< degrees, the game's convention (creatorLookAt)
};
inline constexpr float spectateBack = 5.5f, spectateUp = 2.2f, spectateLook = 0.6f, spectateFov = 55.f;

/// Where the camera wants to be for a player at (x, y, z) facing `heading`.
inline ActionPoint spectateEye(float x, float y, float z, float heading) noexcept {
    const float h = std::isfinite(heading) ? heading : 0.f;
    return {x + std::sin(h) * spectateBack, y - std::cos(h) * spectateBack, z + spectateUp};
}
/// Glides the camera from `from` towards `to`: about 63% of the way every 250 ms, so a jump of the target (a position
/// from the server every 0.5 s) never cuts. dtMs is capped, so a long frame does not overshoot.
inline ActionPoint spectateGlide(const ActionPoint &from, const ActionPoint &to, float dtMs, float tauMs = 250.f) noexcept {
    const float t = 1.f - std::exp(-(dtMs < 0.f ? 0.f : dtMs > 250.f ? 250.f : dtMs) / tauMs);
    return {from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t, from.z + (to.z - from.z) * t};
}
/// Turns a heading (radians) towards `to` along the short way: about 63% of the way every `tauMs` (0.2.41.1: the camera
/// swings round behind a turning car instead of jumping with each server heading).
inline float spectateTurn(float from, float to, float dtMs, float tauMs = 300.f) noexcept {
    if (!std::isfinite(from)) return to;
    const float t = 1.f - std::exp(-(dtMs < 0.f ? 0.f : dtMs > 250.f ? 250.f : dtMs) / tauMs);
    return from + std::remainder(to - from, 6.28318530718f) * t;
}
/// The shot from the camera at `eye` looking at the player at (x, y, z).
inline SpectateShot spectateShot(const ActionPoint &eye, float x, float y, float z) noexcept {
    const double dx = double(x) - eye.x, dy = double(y) - eye.y, dz = double(z) + spectateLook - eye.z;
    const double toDeg = 180.0 / 3.14159265358979323846;
    SpectateShot s{eye.x, eye.y, eye.z, 0.f, 0.f};
    s.yaw = float(std::atan2(-dx, dy) * toDeg);
    s.pitch = float(std::atan2(dz, std::sqrt(dx * dx + dy * dy)) * toDeg);
    return s;
}

/// The streaming focus follows the spectated player: moved again once they are this far from where it was set, or every
/// few seconds, never every frame.
inline constexpr float focusStepM = 30.f;
inline constexpr std::uint64_t focusEveryMs = 3000;
inline bool focusDue(const ActionPoint &set, const ActionPoint &now, std::uint64_t setAt, std::uint64_t at, bool focused) noexcept {
    if (!focused) return true;
    const float dx = now.x - set.x, dy = now.y - set.y, dz = now.z - set.z;
    return dx * dx + dy * dy + dz * dz >= focusStepM * focusStepM || at - setAt >= focusEveryMs;
}

/// What the game follows while spectating: the replica of the spectated player when this game has it (20 updates a
/// second), else the server's position (every 0.5 s); nothing when neither is known.
enum class SpectateSource { none, replica, server };
inline SpectateSource spectateSource(bool replica, bool serverPoint) noexcept {
    return replica ? SpectateSource::replica : serverPoint ? SpectateSource::server : SpectateSource::none;
}

}  // namespace sixm::larp
