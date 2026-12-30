#pragma once
// SixM Online: where a joining character is offered (server/main.cpp updateRuntimeAdmissions).
//
// The character's home (online.homes -> msix.online.set_spawn -> Gameplay::spawnFor) wins when it has one and the
// doorstep, or one of a few points beside it along the pavement, is clear. Otherwise the marina slots
// (--marina-spawns 1, every official launch) are the fallback, and without them the server's own spawn.
// Pure logic: the caller says what is clear.
#include "server/marina_spawn.hpp"
#include "shared/heading.hpp"
#include "shared/types.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>

namespace sixm::homespawn {

/// Points tried for a home, in order: the doorstep, then 2.5 m and 5 m to either side (perpendicular to the
/// heading, which faces along the doorstep's approach). Two players who share a building do not stack.
inline std::array<Pose, 5> candidates(Pose home) {
    constexpr float kPi = 3.14159265358979f;
    const float h = home.heading * kPi / 180.f;
    // Heading is clockwise from +Y: forward (sin, cos); the side is (cos, -sin).
    const float sx = std::cos(h), sy = -std::sin(h);
    std::array<Pose, 5> out{home, home, home, home, home};
    const float offsets[4] = {2.5f, -2.5f, 5.f, -5.f};
    for (int i = 0; i < 4; ++i) {
        out[i + 1].x = home.x + sx * offsets[i];
        out[i + 1].y = home.y + sy * offsets[i];
    }
    return out;
}

/// The first clear point at the home (if any).
inline std::optional<Pose> atHome(std::optional<Pose> home, const auto &clear) {
    if (!home || !std::isfinite(home->x) || !std::isfinite(home->y) || !std::isfinite(home->z)) return {};
    for (const Pose &p : candidates(*home))
        if (clear(p)) return p;
    return {};
}

/// With marina slots (the official server): home first when clear, then a marina slot; nullopt means wait (marina
/// full). Without them (community realms): the home as it was before, unchecked; nullopt means the server spawn.
inline std::optional<Pose> destination(std::optional<Pose> home, bool marinaSpawns, float marinaHeading, const auto &clear) {
    if (!marinaSpawns) return home;
    if (auto h = atHome(home, clear)) return h;
    return marina::available(marinaHeading, clear);
}

/// The "session.spawn_target" notice for the game (adapters/larp/spawn_offer.hpp readSpawnOffer). The heading goes out in
/// (-180, 180] whatever the home, respawn point or config said (0.2.43: an entrance at 270 degrees was refused by the game
/// and the join stayed at "world"). `admissionRadius` > 0 and not `anywhere`: enter where the character stands within it.
inline std::string offerText(std::uint64_t selection, std::uint64_t serial, std::uint64_t frame, std::uint64_t epoch, const Pose &s,
                             float admissionRadius, bool anywhere) {
    return "{\"t\":\"event\",\"name\":\"session.spawn_target\",\"script\":false,\"data\":{\"selection\":\"" + std::to_string(selection) +
           "\",\"offer\":\"" + std::to_string(serial) + "\",\"frame\":\"" + std::to_string(frame) + "\",\"epoch\":\"" + std::to_string(epoch) +
           "\",\"x\":" + std::to_string(s.x) + ",\"y\":" + std::to_string(s.y) + ",\"z\":" + std::to_string(s.z) +
           ",\"heading\":" + std::to_string(normalHeading(s.heading)) +
           (admissionRadius && !anywhere ? ",\"admission\":\"current\",\"radius\":" + std::to_string(admissionRadius) : std::string()) +
           (anywhere ? ",\"placement\":\"any\"" : "") + "}}";
}

}  // namespace sixm::homespawn
