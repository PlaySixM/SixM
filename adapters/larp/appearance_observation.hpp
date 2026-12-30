#pragma once
#include "observation_channel.hpp"
#include "remote_interest.hpp"
#include <array>

namespace sixm::larp {
// Order is part of the v1 ABI. These are sampled kits, not an enumeration of a ped.
inline constexpr std::array<uint32_t,3> wardrobeKits{0xDC09F658u,0x18CD978Du,0xDAF6AC13u};
struct AppearanceObservation {
    static constexpr auto channelName=L"AppearanceObservation";
    static constexpr uint32_t outfitKnown=1u<<3;
    uint32_t version{}, pid{}, interval{}, known{};
    uint64_t epoch{}, stamp{}, model{};
    uint32_t outfit{};
    std::array<uint32_t,3> states{};

    bool current(DWORD process, uint64_t world, uint32_t generation, uint64_t since, uint64_t now) const {
        return version==1 && process && pid==process && world && epoch==world &&
            generation && interval==generation && model && !(known & ~15u) &&
            stamp && stamp>=since && stamp<=now && now-stamp<=2000;
    }
};
static_assert(std::is_trivially_copyable_v<AppearanceObservation> && sizeof(AppearanceObservation)==56);
inline constexpr char appearanceObservationCapability[]="sixm.larp.local.appearance_observation";
struct AppearanceObservationApi {
    uint32_t size, version;
    bool (*read)(DWORD pid, uint64_t epoch, uint32_t interval, uint64_t since, AppearanceObservation*) noexcept;
};
inline bool readAppearance(DWORD pid, uint64_t epoch, uint32_t interval, uint64_t since, AppearanceObservation* out) noexcept {
    RecordChannel<AppearanceObservation> channel;
    AppearanceObservation sample{};
    if (!out || !channel.open(pid,false) || !channel.transfer(sample,false) ||
        !sample.current(pid,epoch,interval,since,GetTickCount64())) return false;
    *out=sample;
    return true;
}

struct OwnedAppearance {
    RemoteIdentity id{};
    uint64_t ticket{};
    AppearanceObservation look{};
};
struct OwnedAppearanceList {
    static constexpr auto channelName=L"OwnedAppearance";
    uint32_t version{}, pid{}, interval{}, count{};
    uint64_t epoch{}, stamp{};
    std::array<OwnedAppearance,32> entries{};

    const OwnedAppearance* find(RemoteIdentity id, uint64_t ticket) const noexcept {
        if (!ticket || count>entries.size()) return nullptr;
        for (size_t i=0;i<count;++i)
            if (entries[i].ticket==ticket && entries[i].id==id) return &entries[i];
        return nullptr;
    }
};
static_assert(std::is_trivially_copyable_v<OwnedAppearanceList>);
inline constexpr char ownedAppearanceCapability[]="sixm.larp.remote.appearance_observation";
struct OwnedAppearanceApi {
    uint32_t size, version;
    bool (*read)(DWORD pid, uint64_t epoch, uint32_t interval, OwnedAppearanceList*) noexcept;
};
inline bool readOwnedAppearances(DWORD pid, uint64_t epoch, uint32_t interval, OwnedAppearanceList* out) noexcept {
    RecordChannel<OwnedAppearanceList> channel;
    OwnedAppearanceList list{};
    if (!pid || !epoch || !interval || !out || !channel.open(pid,false) || !channel.transfer(list,false)) return false;
    const auto now=GetTickCount64();
    if (list.version!=1 || list.pid!=pid || list.epoch!=epoch || list.interval!=interval ||
        !list.stamp || list.stamp>now || now-list.stamp>1000 || list.count>list.entries.size()) return false;
    // The callback can refresh different characters on different frames.
    uint32_t fresh=0;
    for (size_t i=0;i<list.count;++i) {
        const auto& entry=list.entries[i];
        if (!entry.ticket || !entry.id.session || !entry.id.entity || !entry.id.world || !entry.id.generation) return false;
        if (entry.look.current(pid,epoch,interval,0,now)) list.entries[fresh++]=entry;
    }
    while (list.count>fresh) list.entries[--list.count]={};
    *out=list;
    return true;
}
}
