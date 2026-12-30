#include "presence.hpp"
#include "appearance_observation.hpp"
#include "lifecycle_counts.hpp"
#include "gameplay_observation.hpp"
#include "observation_channel.hpp"
#include <msix/runtime/sdk/provider_kit.hpp>

#ifdef SIXM_VICEHOOK_CALLBACK
namespace sixm::larp {
void registerCallback(HMODULE module);
void unregisterCallback(HMODULE module);
}
#endif

namespace {
HANDLE presence;
HANDLE owner;
class LarpProvider final : public msix::rt::pk::Provider {
    sixm::larp::GameplayObservationApi gameplay{sizeof(gameplay),1,sixm::larp::readGameplayObservation};
    sixm::larp::AppearanceObservationApi appearance{sizeof(appearance),1,sixm::larp::readAppearance};
    sixm::larp::OwnedAppearanceApi ownedAppearance{sizeof(ownedAppearance),1,sixm::larp::readOwnedAppearances};
    sixm::larp::VehicleSeatObservationApi seat{sizeof(seat),1,sixm::larp::readVehicleSeat};
    sixm::larp::LifecycleCountsApi counts{sizeof(counts), 1, sixm::larp::readLifecycleCounts};
    sixm::larp::ObservationChannel channel;
    sixm::larp::ObservationApi api{
        sizeof(sixm::larp::ObservationApi), 1, this,
        [](void *self, DWORD pid) noexcept {
            return pid && static_cast<LarpProvider*>(self)->channel.openReceiver(pid);
        },
        [](void *self, sixm::larp::ObservationRecord *out) noexcept {
            return out && static_cast<LarpProvider*>(self)->channel.transfer(*out,false);
        }};
public:
    explicit LarpProvider(msix::rt::pk::ProviderConfig config) : Provider(std::move(config)) {
        add_capability(sixm::larp::gameplayObservationCapability,1,&gameplay);
        add_capability(sixm::larp::appearanceObservationCapability,1,&appearance);
        add_capability(sixm::larp::ownedAppearanceCapability,1,&ownedAppearance);
        add_capability(sixm::larp::vehicleSeatCapability,1,&seat);
        add_capability(sixm::larp::lifecycleCountsCapability,1,&counts);
        add_capability(sixm::larp::observationCapability,1,&api);
    }
};
auto makeProvider() {
    msix::rt::pk::ProviderConfig config;
    config.name = "win.sixm.larp";
    config.application = "SixM Larp extension";
    config.version = "0.1";
    config.max_entities = 0;
    return std::make_unique<LarpProvider>(std::move(config));
}
}

// Both variants publish presence. Only the opt-in ASI registers a ViceHook script.
BOOL WINAPI DllMain([[maybe_unused]] HINSTANCE module, DWORD reason, [[maybe_unused]] LPVOID terminating) {
    if (reason == DLL_PROCESS_ATTACH) {
        sixm::larp::PresenceName name(GetCurrentProcessId());
        // Only the loaded module holds the owner handle. Observers may retain
        // the separate presence event across unload and subsequent reload.
        auto ownerName = name;
        wcscat_s(ownerName.text, L".Owner");
        owner = CreateMutexW(nullptr, FALSE, ownerName.text);
        if (!owner)
            return FALSE;
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            CloseHandle(owner);
            owner = nullptr;
            return FALSE;
        }
        presence = CreateEventW(nullptr, TRUE, FALSE, name.text);
        if (!presence || !SetEvent(presence)) {
            if (presence)
                CloseHandle(presence);
            presence = nullptr;
            CloseHandle(owner);
            owner = nullptr;
            return FALSE;
        }
#ifdef SIXM_VICEHOOK_CALLBACK
        sixm::larp::registerCallback(module);
#endif
    } else if (reason == DLL_PROCESS_DETACH && presence) {
#ifdef SIXM_VICEHOOK_CALLBACK
        if (!terminating)
            sixm::larp::unregisterCallback(module);
#endif
        ResetEvent(presence);
        CloseHandle(presence);
        CloseHandle(owner);
    }
    return TRUE;
}

MSIX_RT_PK_EXPORT_ENTRY_WITH(makeProvider)
