#pragma once
// Shared traffic and parked cars (0.2.43 stages 5-6): the two
// game channels for server cars, siblings of WorldEntitiesV1/OwnedReportV1 (shared/world_entities_channel.hpp; a car
// needs its paint, its driver and its attitude, which do not fit WorldEntityV1). Created by the client
// (RecordChannel::openReceiver), opened by the game (HeldChannel); `layout` must equal sizeof the record on both sides.
#include "vehicle_look.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <type_traits>
#include <utility>
#include <vector>

namespace sixm {

// Local IPC only. Former padding is zero with older clients/modules. The client
// accepts one recent echo from its own admitted session, never a stale report
// from the preceding world. The server still validates the normal prewarm.
struct ParkingWindow {
    std::uint64_t session{}, started{};
    std::uint32_t echo{};
    bool sent{};
    static std::uint32_t offset(std::uint64_t id) {
        return std::uint32_t(id ^ (id >> 32)) * 2654435761u;
    }
    std::uint32_t offer(std::uint64_t id, std::uint64_t now, bool admitted, bool placed) {
        if (id != session) *this = {id};
        // Login can precede placement by more than 15 seconds. A capture gap
        // after placement must not reset the deadline or rearm a spent offer.
        if (!id || !admitted || !placed || sent) { echo = 0; return 0; }
        if (!started) started = now;
        if (now < started || now - started >= 15000) return 0;
        return std::uint32_t(now) + offset(id); // zero skips one millisecond
    }
    bool covered(std::uint64_t id, std::uint64_t now) const {
        if (!started || !echo || sent || !id || session != id || now < started || now - started >= 15000) return false;
        const auto age = std::uint32_t(now) + offset(id) - echo;
        return age <= 250 && age <= now - started;
    }
};

/// One server car the game must show (role replica) or run (role owner).
struct WorldVehicleV1 {
    static constexpr std::uint8_t kindNpcVehicle = 6, kindParkedVehicle = 7;
    static constexpr std::uint8_t roleReplica = 0, roleOwner = 1;
    /// intentDriveChase (0.2.43 police cars, protocol/codec.hpp): the driver chases the local player (TASK_VEHICLE_CHASE).
    static constexpr std::uint8_t intentNone = 0, intentDriveWander = 2, intentDriveChase = 8,
                                  intentDriveOrder = 9;  ///< a script's driver: `order`, `cruise`, `driveStyle`, `goX`..
    static bool aiIntent(std::uint8_t i) { return i == intentDriveWander || i == intentDriveChase || i == intentDriveOrder; }
    static constexpr std::uint8_t orderStop = 0, orderTo = 1, orderWander = 2;
    std::uint64_t entity{};       ///< server entity id
    std::uint32_t generation{};   ///< spawn generation (a newer one: re-create)
    std::uint8_t kind{};          ///< kindNpcVehicle / kindParkedVehicle
    std::uint8_t role{};          ///< roleReplica / roleOwner (the game converts in place: same car, same driver)
    std::uint8_t intent{};        ///< owner only: intentDriveWander -> TASK_VEHICLE_DRIVE_WANDER; none: nobody drives
    std::uint8_t hasLook{};       ///< 1: `look` is the server's paint; 0: the game's own
    std::uint64_t model{};        ///< vehicle model key
    std::uint64_t driverModel{};  ///< 0: no driver (parked cars, or a car a player entered)
    std::uint32_t driverOutfit{}; ///< outfit index of the driver model (model_looks / creator_outfits)
    float cruise{};               ///< owner, drive_wander: m/s
    std::uint32_t style{};        ///< owner, drive_wander: driving style flags
    std::uint8_t jacked{};        ///< 1: a player pulled its NPC driver out: the driver leaves the car and flees
    std::uint8_t scripted{};      ///< 1: a script's car (npcDriverCapability), on every screen: not one of the street's
    std::uint8_t order{};         ///< owner, intentDriveOrder: orderStop / orderTo / orderWander
    std::uint8_t driveStyle{};    ///< ...drive::Style
    std::uint64_t grant{};        ///< owner grant, echoed in OwnedVehicleReportV1
    float x{}, y{}, z{}, heading{};  ///< native frame, heading degrees (as WorldEntityV1)
    float pitch{}, roll{};           ///< degrees
    float vx{}, vy{}, vz{};          ///< native units per second
    float goX{}, goY{}, goZ{};       ///< orderTo: where, native frame
    std::uint64_t poseUs{};       ///< when the client presented this pose (QPC microseconds); 0: not known
    vlook::Look look{};           ///< the paint (VEHICLES.md 3A), when hasLook
};
static_assert(std::is_trivially_copyable_v<WorldVehicleV1> && std::is_standard_layout_v<WorldVehicleV1>);
static_assert(sizeof(WorldVehicleV1) == 112 + sizeof(vlook::Look), "explicit padding only");

/// Another player getting into, jacking, sitting in or getting out of a shared car (tag 17 as the server forwards it).
struct RiderStateV1 {
    std::uint64_t player{};  ///< the player's wire entity (its replica: ReplicaPeds)
    std::uint64_t car{};     ///< the car's wire entity: a server car (WorldVehicleV1::entity) or a player car (CarKey::entity)
    std::int8_t seat{-2};    ///< native seat
    std::uint8_t flags{};    ///< protocol enteringEntering 1 | enteringJacking 2 | enteringExiting 4 | enteringSeated 8
    std::uint8_t pad[6]{};
};
static_assert(std::is_trivially_copyable_v<RiderStateV1> && sizeof(RiderStateV1) == 24);

/// Client -> game, rewritten on every presentation pass while the client is in a session with trafficCapability.
struct WorldVehiclesV1 {
    static constexpr auto channelName = L"SixMWorldVehiclesV1";
    static constexpr std::uint32_t capacity = 48;  ///< 16 NPC cars + 24 parked (interest top-K) + headroom
    std::uint32_t layout{sizeof(WorldVehiclesV1)};
    std::uint32_t count{};
    std::uint64_t epoch{};
    std::uint8_t suppressTraffic{};  ///< gate: vehicle + random vehicle density 0 every frame
    std::uint8_t suppressParked{};   ///< gate: parked vehicle density 0 every frame
    std::uint8_t pad[6]{};
    std::uint64_t writtenUs{};
    std::array<WorldVehicleV1, capacity> entries{};
    static constexpr std::uint32_t riderCapacity = 16;
    std::uint32_t riders{};
    std::uint32_t parkingOffer{};
    std::array<RiderStateV1, riderCapacity> riderStates{};
    bool valid() const { return layout == sizeof(WorldVehiclesV1) && count <= capacity && riders <= riderCapacity; }
};
static_assert(std::is_trivially_copyable_v<WorldVehiclesV1> && std::is_standard_layout_v<WorldVehiclesV1>);

/// The other players' states for the game: fresh ones only, and with more than fit those of the nearest cars (the lowest
/// player entities took every place, so on a full street the game took a car a player drives for an empty one).
/// `riders`: player entity -> {state{car, seat, flags}, ms}; `distance`: metres to a car.
template <class Riders, class Distance> void fillRiders(WorldVehiclesV1 &r, const Riders &riders, std::uint64_t nowMs, Distance &&distance) {
    std::vector<std::pair<float, RiderStateV1>> fresh;
    for (const auto &[player, st] : riders) {
        if (!st.state.flags || (nowMs > st.ms && nowMs - st.ms > 2000)) continue;
        RiderStateV1 x{};
        x.player = player;
        x.car = st.state.car;
        x.seat = st.state.seat;
        x.flags = st.state.flags;
        fresh.push_back({distance(x.car), x});
    }
    std::stable_sort(fresh.begin(), fresh.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    r.riders = 0;
    for (const auto &[d, x] : fresh) {
        if (r.riders >= WorldVehiclesV1::riderCapacity) break;
        r.riderStates[r.riders++] = x;
    }
}

/// One owned car as the game reads it (every 50 ms) and reports it (10 Hz moving, 1 Hz still), native frame.
struct OwnedVehicleEntryV1 {
    std::uint64_t entity{};
    std::uint64_t grant{};
    float x{}, y{}, z{}, heading{};
    float pitch{}, roll{};
    float vx{}, vy{}, vz{};
    std::uint8_t created{};  ///< 1: the car (and its driver, for drive_wander) exists and runs
    std::uint8_t failed{};   ///< 1: creation failed
    std::uint8_t wrecked{};  ///< 1: a script's car that no longer drives (IS_VEHICLE_DRIVEABLE)
    std::uint8_t pad{};
};
static_assert(std::is_trivially_copyable_v<OwnedVehicleEntryV1> && sizeof(OwnedVehicleEntryV1) == 56);

/// The local player took a server car (entered it, or hit it while driving): the client sends a claim record.
struct VehicleClaimV1 {
    std::uint64_t entity{};
    std::uint8_t reason{};  ///< 1 entered, 2 hit (protocol claimEntered / claimHit)
    std::uint8_t pad[7]{};
};
static_assert(std::is_trivially_copyable_v<VehicleClaimV1> && sizeof(VehicleClaimV1) == 16);

/// Game -> client. The game bumps `sequence` on each write; the client sends ownedSamples (with attitude) and claims
/// when it changes.
struct OwnedVehiclesReportV1 {
    static constexpr auto channelName = L"SixMOwnedVehiclesV1";
    static constexpr std::uint32_t capacity = 32, claimCapacity = 8;
    std::uint32_t layout{sizeof(OwnedVehiclesReportV1)};
    std::uint32_t count{};
    std::uint64_t sequence{};
    std::uint32_t claims{};
    std::uint32_t parkingEcho{};
    std::array<OwnedVehicleEntryV1, capacity> entries{};
    std::array<VehicleClaimV1, claimCapacity> claimed{};
    /// The local player's own enter/jack/exit state (sent on its intents as tag 17); car 0: none.
    std::uint64_t enteringCar{};
    std::int8_t enteringSeat{-2};
    std::uint8_t enteringFlags{};
    std::uint8_t pad2[2]{};
    /// Paint this game read from cars it owns that had none (first report wins on the server), once per car.
    static constexpr std::uint32_t lookCapacity = 4;
    std::uint32_t looks{};
    struct CarLook {
        std::uint64_t entity{};
        vlook::Look look{};
    };
    std::array<CarLook, lookCapacity> lookReads{};
    bool valid() const {
        return layout == sizeof(OwnedVehiclesReportV1) && count <= capacity && claims <= claimCapacity && looks <= lookCapacity;
    }
};
static_assert(std::is_trivially_copyable_v<OwnedVehiclesReportV1>);

} // namespace sixm
