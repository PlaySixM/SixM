#pragma once
// Skyhook hoverbike: what the flight side tells the look side about one bike, once per game frame, for the local
// player's own bike and for every other player's. Plain values only: no game calls, no
// handles of the network, so the look side can be tested alone.
//
// Units: metres, seconds, radians, metres per second. Bike-local axes: x right, y forward, z up, origin = the entity's
// own origin. Signs: pitch nose up +, bank right side down +.
#include "../../shared/types.hpp"

#include <array>
#include <cstdint>

namespace sixm::larp {

struct HoverPoint {
    float x{}, y{}, z{};
};

/// The bike-local points both sides use until the own model has bones of its own (then the model must put them here,
/// or change this table and nothing else).
struct HoverPoints {
    static constexpr HoverPoint podLeft{-.128f, 1.13f, .238f}, podRight{.128f, 1.13f, .238f};  ///< the muzzles beside the lamp: where a rocket appears
    static constexpr HoverPoint nozzle{0.f, -1.47f, -.267f};  ///< the jet: exhaust, boost flame
    static constexpr float feet = -.76f;                      ///< the fins' feet, spread or not lower than this
    static constexpr float standsUp = .29f;                   ///< with hover off the carrier stands on its wheels: our model this much higher stands on its feet
    static constexpr HoverPoint flareOut{0.f, -.9f, -.10f};  ///< flares leave here, down and back
    static constexpr HoverPoint seat{0.f, -.15f, .55f};      ///< the rider's hips (information only: the game seats the rider)
};

struct HoverLook {
    Id entity{}, spawn{};     ///< which bike: a new `spawn` is a new bike under the same entity
    bool own{};               ///< the local player rides it
    bool engaged{};           ///< hover is on (false: an ordinary bike on its wheels; every field below is then at rest)
    bool airborne{};          ///< above the hover cushion
    bool airbrake{};
    bool overWater{};         ///< the surface below is water
    bool wall{};              ///< gliding along a wall
    float height{-1.f};       ///< metres above the ground or water, -1 when unknown
    float speed{};            ///< m/s, always >= 0
    float throttle{};         ///< -1 (full reverse) .. 1 (full forward)
    float boost{};            ///< 0 .. 1, how strong the boost burns now (eased, for flame length and light)
    float boostCharge{1.f};   ///< 0 .. 1, own bike only (1 on others)
    float blades{};           ///< 0 tucked .. 1 unfolded, already eased: use as the pose, do not ease again
    float pitch{}, bank{};    ///< radians, of the bike as it is drawn now
    unsigned rockets{};       ///< own bike only: rockets left
    std::uint32_t rocketSerial{};  ///< goes up by one for each rocket launched from this bike; 0 before the first
    std::uint8_t rocketPod{};      ///< which pod launched it: 0 left, 1 right
    std::uint32_t flareSerial{};   ///< goes up by one for each time flares are dropped
};

}  // namespace sixm::larp
