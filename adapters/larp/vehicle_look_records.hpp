#pragma once
// 0.2.43: car looks between the client and the game module.
// Both mailboxes are the client's (it creates them; the game opens them):
//   VehicleLook1        client -> game: the server's look for each SixM car the game has (vehicle.look), written only
//                       when a look or the car list changes, never with the per-frame intent.
//   VehicleLookReport1  game -> client: what the game reads on its copy of each car, and which server look it has
//                       put on and seen hold. The client turns it into "vehicle-look" commands (LiveVehicles).
// Only with vehicleLookCapability: an older server sends no looks and the client writes none.
#include "vehicle_presentation.hpp"
#include "../../shared/vehicle_look.hpp"
#include <type_traits>

namespace sixm::larp {

struct CarLook {
    CarKey key{};
    Id rev{};  ///< the server's revision of this look (never 0 here)
    vlook::Look look{};
};
struct VehicleLooks {
    static constexpr auto channelName = L"VehicleLook1";
    Id epoch{}, serial{};  ///< serial: changes with every write
    unsigned interval{}, count{};
    std::array<CarLook, maxTrialCars> cars{};
    const CarLook *find(const CarKey &key) const {
        for (unsigned i = 0; i < count && i < cars.size(); ++i)
            if (cars[i].key == key) return &cars[i];
        return nullptr;
    }
};
struct CarLookRead {
    CarKey key{};
    Id readAt{};      ///< GetTickCount64 of the read
    Id appliedRev{};  ///< the server look this copy was given and seen to hold (0: none)
    std::uint32_t unknown{};  ///< slots the game could not read
    std::uint32_t driving{};  ///< 1: the local player drives this car
    vlook::Look look{};
};
struct VehicleLookReadback {
    static constexpr auto channelName = L"VehicleLookReport1";
    Id epoch{}, stamp{};
    unsigned interval{}, count{};
    std::array<CarLookRead, maxTrialCars> cars{};
};
static_assert(std::is_trivially_copyable_v<VehicleLooks> && std::is_trivially_copyable_v<VehicleLookReadback>);

} // namespace sixm::larp
