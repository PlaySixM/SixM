#pragma once
#include "observation_channel.hpp"
#include <array>

namespace sixm::larp {
// Desired membership only. No native handles, model keys or game commands cross IPC.
struct RemoteIdentity {
    uint64_t session{}, entity{}, world{}, generation{};
    bool operator==(const RemoteIdentity&) const = default;
};
struct RemoteInterest {
    static constexpr auto channelName = L"RemoteInterest";
    uint64_t epoch{}, timestamp{};
    uint32_t interval{}, count{};
    std::array<RemoteIdentity, 32> visible{};
    bool validFor(uint64_t expectedEpoch, uint32_t expectedInterval, uint64_t now) const {
        if (!expectedEpoch || !expectedInterval || epoch != expectedEpoch || interval != expectedInterval ||
            !timestamp || timestamp > now || now - timestamp > 1000 || count > visible.size()) return false;
        for (size_t i = 0; i < count; ++i) {
            const auto& id = visible[i];
            if (!id.session || !id.entity || !id.world || !id.generation) return false;
            if (id.session != visible[0].session || id.world != visible[0].world) return false;
            for (size_t j = 0; j < i; ++j) if (visible[j].entity == id.entity) return false;
        }
        return true;
    }
};
static_assert(std::is_trivially_copyable_v<RemoteInterest>);
using RemoteInterestChannel = RecordChannel<RemoteInterest>;
}
