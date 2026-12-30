#pragma once
#include <cstdint>
#include <cwchar>
#include <type_traits>
#include <windows.h>

namespace sixm::larp {
// Same-machine, same-user development IPC. No references into the host cross this boundary.
struct ObservationRecord {
    static constexpr auto channelName = L"Observation";
    uint32_t version{1}, pid{}, interval{}, character{};
    uint64_t epoch{}, sequence{}, captureMs{};
    double x{}, y{}, z{}, heading{};
};
static_assert(std::is_trivially_copyable_v<ObservationRecord> && sizeof(ObservationRecord) == 72);
// Smooth sync B (DESIGN-SMOOTH-SYNC 3B, step 5): the local player read on every game frame, timed with QPC
// (presentationMicros, the same clock in every process) and with its velocity (motion_estimate.hpp). The game module
// owns this mailbox (it creates it; the client opens it), next to the 20 Hz ObservationRecord, which still decides
// intervals, admission and lifecycle. A client and game module of different releases: the client finds no V2 mailbox
// (or another `version`) and sends velocity intents as before.
struct ObservationRecordV2 {
    static constexpr auto channelName = L"ObservationV2";
    uint32_t version{2}, pid{}, interval{}, character{};
    uint64_t epoch{}, sequence{}, captureUs{};
    double x{}, y{}, z{}, heading{};  ///< as ObservationRecord: native units, clockwise degrees
    float vx{}, vy{}, vz{};           ///< native units per second
    uint32_t velocitySource{};        ///< MotionEstimate::source: 0 none, 1 slope of the frames, 2 the game's own
};
static_assert(std::is_trivially_copyable_v<ObservationRecordV2> && sizeof(ObservationRecordV2) == 88);

inline constexpr char observationCapability[] = "sixm.larp.local.native_pose";
struct ObservationApi {
    uint32_t size, version;
    void *self;
    bool (*bind)(void *, DWORD) noexcept;
    bool (*read)(void *, ObservationRecord *) noexcept;
};
} // namespace sixm::larp
