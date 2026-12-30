#pragma once
#include "native_pose.hpp"
#include "../../shared/types.hpp"
#include <array>
#include <cstdint>

namespace sixm::larp {
// Both sides only exchange desired membership and checked observations. A native handle never crosses processes.
inline constexpr Id trialCar = 0x65A46D35B8A9CFADull;
// 0.2.43: 32 cars (was 16, taken in order of arrival): the client picks the nearest (client/vehicle_selection.hpp).
// ViceHook keeps 64 records. maxTrialSeats: any vehicle model; the provider verifies actual capacity.
inline constexpr unsigned maxTrialCars = 32, maxTrialSeats = 16;
struct CarKey {
    Id session{}, entity{}, world{}, spawn{}, incarnation{};
    bool operator==(const CarKey&) const = default;
};
struct DesiredCar {
    CarKey key{};
    NativePose pose{};
    Id model{}, correction{};
    bool controlling{};
    std::array<Id,maxTrialSeats> riders{}; // scoped player entity in each service seat (0 = empty)
    // 0.2.41.1 (vehicle_follow.hpp): how the car moves at `pose` (native units per second; radians per second in the
    // native heading's sense) and when the client's presentation had it there (QPC microseconds, presentationMicros).
    // The game moves the car on every frame from these. poseUs 0: not known (the game then holds the pose).
    float vx{}, vy{}, vz{}, yawRate{};
    uint64_t poseUs{};
    // Reserved in OwnedVehicleIntent3 so the next steps need no other channel change: pitch and roll (smooth sync C,
    // aircraft: degrees, nose up and right side down, valid with carAttitude in flags) and flags (street-car adopt,
    // VEHICLES.md 3B). A 0.2.43 client leaves them zero: the game then keeps the ground-car presentation.
    float pitch{}, roll{};
    uint32_t flags{};
};
inline constexpr uint32_t carAttitude = 1;  ///< DesiredCar::flags: pitch and roll are the car's (smooth sync C)
/// 0.2.43 fix (two-client test 2026-12-18): DesiredCar::flags: the server has the car locked (F8 lock) and the
/// local character has no key: its doors are locked in this game too (the game refuses, as the server would).
inline constexpr uint32_t carLocked = 2;
inline constexpr uint32_t carFlying = 4;  ///< Observer presentation only. Never grants local flight.
inline constexpr uint32_t carBoosting = 8;  ///< Observer flame only. Valid with carFlying.
inline constexpr uint32_t carFlightMask = 0xff00u;
/// Skyhook: another rider's state byte (shared/hoverbike.hpp hover::State), there when carHover is set; or, on the bike the
/// local player rides, what the server allows (hover::Grant flags). None of them set: an ordinary bike.
inline constexpr uint32_t carHover = 16, carHoverState = 0xff0000u, carHoverGrant = 0x0f000000u;
inline constexpr unsigned carHoverStateShift = 16, carHoverGrantShift = 24;
} // namespace sixm::larp
