#pragma once
#include "observation_channel.hpp"
#include <array>
#include <optional>

namespace sixm::larp {
// Read-only local diagnostics. No native handles or authority cross this interface.
struct GameplayObservation {
    static constexpr auto channelName=L"GameplayObservation";
    enum Field { health, maxHealth, dead, inVehicle, walking, running, interior, hour, minute, cash, fields };
    uint32_t version{}, pid{}, interval{}, known{};
    uint64_t epoch{}, stamp{};
    std::array<int32_t, fields> values{};
    uint64_t playerModel{}, vehicleModel{}; // Zero means unavailable. No native handle is exported.
};
struct LocalVehicleObservation {
    bool occupied{};
    uint64_t model{};
    bool operator==(const LocalVehicleObservation &) const = default;
};
inline std::optional<LocalVehicleObservation> localVehicleObservation(const GameplayObservation &sample,
        uint64_t epoch, uint32_t interval, uint64_t joined, uint64_t now) {
    if (!epoch || !interval || sample.epoch != epoch || sample.interval != interval ||
        sample.stamp < joined || sample.stamp > now || now - sample.stamp > 2000 ||
        !(sample.known & (1u << GameplayObservation::inVehicle))) return {};
    const bool occupied = sample.values[GameplayObservation::inVehicle] != 0;
    return LocalVehicleObservation{occupied, occupied ? sample.vehicleModel : 0};
}
inline constexpr char gameplayObservationCapability[]="sixm.larp.local.gameplay_observation";
// Separate optional v1 record so older clients keep the original gameplay sample ABI.
// The seat is the native index, never a server seat grant or an entity handle.
struct VehicleSeatObservation {
    static constexpr auto channelName=L"VehicleSeatObservation";
    static constexpr int unknownSeat=-2;
    enum class State : uint32_t { unknown, onFoot, occupied };
    uint32_t version{}, pid{}, interval{};
    State state{};
    uint64_t epoch{}, stamp{}, model{};
    int32_t seat{unknownSeat}, passengers{-1};

    bool current(DWORD process, uint64_t world, uint32_t generation, uint64_t joined, uint64_t now) const {
        if (!process || pid!=process || version!=1 || !world || epoch!=world || !generation || interval!=generation ||
            !stamp || stamp<joined || stamp>now || now-stamp>2000) return false;
        switch (state) {
        case State::unknown:
        case State::onFoot:
            return model==0 && seat==unknownSeat && passengers==-1;
        case State::occupied:
            return passengers>=-1 && passengers<=32 &&
                (seat==unknownSeat || (passengers>=0 && seat>=-1 && seat<passengers));
        }
        return false;
    }
};
static_assert(std::is_trivially_copyable_v<VehicleSeatObservation> && sizeof(VehicleSeatObservation)==48);
inline constexpr char vehicleSeatCapability[]="sixm.larp.local.vehicle_seat";
struct VehicleSeatObservationApi {
    uint32_t size, version;
    bool (*read)(DWORD pid, uint64_t epoch, uint32_t interval, uint64_t joined, VehicleSeatObservation*) noexcept;
};
inline bool readVehicleSeat(DWORD pid, uint64_t epoch, uint32_t interval, uint64_t joined, VehicleSeatObservation* out) noexcept {
    RecordChannel<VehicleSeatObservation> channel;
    VehicleSeatObservation sample{};
    if (!out || !channel.open(pid,false) || !channel.transfer(sample,false) ||
        !sample.current(pid,epoch,interval,joined,GetTickCount64())) return false;
    *out=sample;
    return true;
}
struct GameplayObservationApi {
    uint32_t size, version;
    bool (*read)(DWORD, GameplayObservation*) noexcept;
};
inline bool readGameplayObservation(DWORD pid, GameplayObservation* out) noexcept {
    RecordChannel<GameplayObservation> channel;
    GameplayObservation value{};
    if (!pid || !out || !channel.open(pid,false) || !channel.transfer(value,false)) return false;
    const auto now=GetTickCount64();
    if (value.version!=1 || value.pid!=pid || !value.epoch || !value.interval || !value.known ||
        value.known >= (1u << GameplayObservation::fields) || !value.stamp || value.stamp>now || now-value.stamp>2000) return false;
    *out=value;
    return true;
}
}
