#pragma once
#include "observation_channel.hpp"

namespace sixm::larp {
struct BackendSample {
    static constexpr auto channelName=L"ResidentBackend";
    uint32_t pid{}, available{};
    uint64_t stamp{};
};
inline bool backendSample(DWORD pid, BackendSample& sample) {
    RecordChannel<BackendSample> c;
    if (!pid || !c.open(pid,false) || !c.transfer(sample,false)) return false;
    auto now=GetTickCount64();
    return sample.pid==pid && sample.stamp && sample.stamp<=now && now-sample.stamp<=2500;
}
struct LifecycleCounts {
    static constexpr auto channelName = L"LifecycleCounts";
    uint32_t version{}, pid{};
    uint64_t stamp{}, reservations{}, queued{}, running{}, live{}, retiring{}, late{}, failed{}, quarantined{};
};
inline constexpr char lifecycleCountsCapability[] = "sixm.larp.lifecycle_counts";
struct LifecycleCountsApi {
    uint32_t size, version;
    bool (*read)(DWORD, LifecycleCounts*) noexcept;
};
inline bool readLifecycleCounts(DWORD pid, LifecycleCounts* out) noexcept {
    RecordChannel<LifecycleCounts> channel;
    LifecycleCounts record{};
    if (!out || !pid || !channel.open(pid, false) || !channel.transfer(record, false)) return false;
    const auto now = GetTickCount64();
    if (record.version != 1 || record.pid != pid || !record.stamp ||
        record.stamp > now || now - record.stamp > 2500) return false;
    *out = record;
    return true;
}
}
