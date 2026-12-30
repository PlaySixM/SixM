#include "presence.hpp"
#include "lifecycle_counts.hpp"
#include "appearance_observation.hpp"
#include "gameplay_observation.hpp"
#include <cstdio>
#include <msix/runtime/sdk/consumer.hpp>
#include <charconv>
#include <iostream>

namespace sixm::larp {
int status(std::string_view id) {
    DWORD pid{};
    auto parsed = std::from_chars(id.data(), id.data() + id.size(), pid);
    if (parsed.ec != std::errc{} || parsed.ptr != id.data() + id.size() || !pid)
        throw std::runtime_error("expected a positive process ID");
    PresenceName name(pid);
    HANDLE event = OpenEventW(SYNCHRONIZE, FALSE, name.text);
    if (!event && GetLastError() != ERROR_FILE_NOT_FOUND)
        throw std::runtime_error("cannot inspect extension presence");
    bool present = false;
    if (event) {
        auto result = WaitForSingleObject(event, 0);
        CloseHandle(event);
        if (result == WAIT_FAILED)
            throw std::runtime_error("cannot read extension presence");
        present = result == WAIT_OBJECT_0;
    }
    std::cout << "{\"pid\":" << pid << ",\"extension_present\":" << (present ? "true" : "false") << "}\n";
    return present ? 0 : 2;
}

msix::rt::Provider loadPinnedProvider(std::string_view hex) {
    namespace rt = msix::rt;
    rt::Sha256 pin{};
    if (hex.size() != pin.size() * 2)
        throw std::runtime_error("expected SHA-256 in hexadecimal");
    for (size_t i = 0; i < pin.size(); ++i) {
        auto first = hex.data() + 2 * i;
        auto parsed = std::from_chars(first, first + 2, pin[i], 16);
        if (parsed.ec != std::errc{} || parsed.ptr != first + 2)
            throw std::runtime_error("invalid SHA-256");
    }
    std::wstring image(32768, L'\0');
    auto size = GetModuleFileNameW(nullptr, image.data(), static_cast<DWORD>(image.size()));
    if (!size || size == image.size())
        throw std::runtime_error("cannot locate client directory");
    image.resize(size);
    auto dir = std::filesystem::path(image).parent_path();
    return rt::Provider::load(dir / "sixm-larp.dll", {{dir}, pin}).value();
}
int presentationStatus(std::string_view hex, std::string_view host) {
    msix::rt::ConsumerCallbacks callbacks;
    auto provider = loadPinnedProvider(hex);
    if (provider.info().name != "win.sixm.larp")
        throw std::runtime_error("unexpected provider");
    auto started = provider.start(callbacks);
    if (!started) throw std::runtime_error(started.message());
    auto remote = provider.remote_entities();
    if (!remote && remote.status().code() != MSIX_RT_E_UNSUPPORTED)
        throw std::runtime_error(remote.status().message());
    auto local = provider.local_observer();
    if (!local && local.status().code() != MSIX_RT_E_UNSUPPORTED)
        throw std::runtime_error(local.status().message());
    GameplayObservation observation{};
    AppearanceObservation appearance{};
    OwnedAppearanceList replicas{};
    bool replicasFresh=false;
    bool appearanceFresh=false;
    bool gameplayFresh=false;
    LifecycleCounts counts{};
    bool fresh = false, boundKnown=false;
    BackendSample bound{};
    if (!host.empty()) {
        DWORD pid{};
        auto parsed = std::from_chars(host.data(), host.data()+host.size(), pid);
        if (!pid || parsed.ec != std::errc{} || parsed.ptr != host.data()+host.size())
            throw std::runtime_error("expected a positive host PID");
        auto gameplay=provider.query(gameplayObservationCapability,1,sizeof(GameplayObservationApi));
        gameplayFresh=gameplay && static_cast<const GameplayObservationApi*>(*gameplay)->read(pid,&observation);
        auto appearanceApi=provider.query(appearanceObservationCapability,1,sizeof(AppearanceObservationApi));
        appearanceFresh=gameplayFresh && appearanceApi &&
            static_cast<const AppearanceObservationApi*>(*appearanceApi)->read(
                pid,observation.epoch,observation.interval,observation.stamp,&appearance) &&
            appearance.model==observation.playerModel && appearance.stamp==observation.stamp;
        auto owned=provider.query(ownedAppearanceCapability,1,sizeof(OwnedAppearanceApi));
        replicasFresh=gameplayFresh && owned && static_cast<const OwnedAppearanceApi*>(*owned)->read(
            pid,observation.epoch,observation.interval,&replicas);
        boundKnown=backendSample(pid,bound);
        auto info = provider.query(lifecycleCountsCapability, 1, sizeof(LifecycleCountsApi));
        fresh = info && static_cast<const LifecycleCountsApi*>(*info)->read(pid, &counts);
    }
    std::cout << std::boolalpha << "{\"event\":\"presentation_preflight\",\"host_counts\":";
    // Emit local observations separately from authoritative state and resident capability flags.
    if (fresh) std::cout << "{\"pid\":" << counts.pid << ",\"reservations\":" << counts.reservations
        << ",\"queued\":" << counts.queued << ",\"running\":" << counts.running << ",\"live\":" << counts.live
        << ",\"retiring\":" << counts.retiring << ",\"late\":" << counts.late << ",\"failed\":" << counts.failed
        << ",\"quarantined\":" << counts.quarantined << "}";
    else std::cout << "null";
    std::cout << ",\"local_gameplay\":";
    if (!gameplayFresh) std::cout << "null";
    else {
        static constexpr const char* names[]={"health","max_health","dead","in_vehicle","walking","running","interior","hour","minute","cash"};
        static_assert(std::size(names)==GameplayObservation::fields);
        std::cout << "{\"interval\":" << observation.interval << ",\"epoch\":" << observation.epoch;
        for(unsigned i=0;i<GameplayObservation::fields;++i){
            std::cout << ",\"" << names[i] << "\":";
            if(observation.known & (1u<<i)) std::cout << observation.values[i]; else std::cout << "null";
        }
        auto model=[](const char* name,uint64_t key) {
            std::cout << ",\"" << name << "\":";
            if(key) {
                char hex[17]{};
                std::snprintf(hex,sizeof(hex),"%016llX",static_cast<unsigned long long>(key));
                std::cout << "\"" << hex << "\"";
            } else std::cout << "null";
        };
        model("player_model",observation.playerModel);
        model("vehicle_model",observation.vehicleModel);
        std::cout << "}";
    }
    std::cout << ",\"local_appearance\":";
    auto printLook=[](const AppearanceObservation& appearance) {
        const auto field=[&](unsigned bit,uint32_t value) {
            if (appearance.known & bit) std::cout << value;
            else std::cout << "null";
        };
        std::cout << "{\"equipped_outfit\":";
        field(AppearanceObservation::outfitKnown,appearance.outfit);
        std::cout << ",\"sampled_kits\":{";
        for (size_t i=0;i<wardrobeKits.size();++i) {
            char key[9]{};
            std::snprintf(key,sizeof(key),"%08X",wardrobeKits[i]);
            std::cout << (i ? ",\"" : "\"") << key << "\":";
            field(1u<<i,appearance.states[i]);
        }
        std::cout << "}}";
    };
    if (appearanceFresh) printLook(appearance);
    else std::cout << "null";
    std::cout << ",\"owned_appearances\":";
    if (replicasFresh) {
        std::cout << "[";
        for (size_t i=0;i<replicas.count;++i) {
            const auto& replica=replicas.entries[i];
            char modelHex[17]{};
            std::snprintf(modelHex,sizeof(modelHex),"%016llX",static_cast<unsigned long long>(replica.look.model));
            std::cout << (i ? ",{" : "{") << "\"session\":\"" << replica.id.session
                      << "\",\"entity\":\"" << replica.id.entity << "\",\"world\":\"" << replica.id.world
                      << "\",\"generation\":\"" << replica.id.generation << "\",\"ticket\":\"" << replica.ticket
                      << "\",\"model\":\"" << modelHex << "\",\"stamp_ms\":" << replica.look.stamp << ",\"appearance\":";
            printLook(replica.look);
            std::cout << "}";
        }
        std::cout << "]";
    } else std::cout << "null";
    std::cout << ",\"resident_backend_bound\":" << (boundKnown ? (bound.available ? "true":"false") : "null");
    std::cout << ",\"remote_entities\":"
              << bool(remote) << ",\"canonical_observer\":" << bool(local)
              << ",\"world\":" << provider.current_world() << "}\n";
    const bool advertised = bool(remote) && bool(local);
    provider.stop();
    provider.shutdown();
    return advertised ? 0 : 2;
}

int check(std::string_view hex) {
    msix::rt::ConsumerCallbacks callbacks;
    auto provider = loadPinnedProvider(hex);
    if (provider.info().name != "win.sixm.larp")
        throw std::runtime_error("unexpected provider");
    auto started = provider.start(callbacks);
    if (!started) throw std::runtime_error(started.message());
    if (provider.current_world() != 0 ||
        provider.local_observer().status().code() != MSIX_RT_E_UNSUPPORTED ||
        provider.remote_entities().status().code() != MSIX_RT_E_UNSUPPORTED ||
        provider.intent().status().code() != MSIX_RT_E_UNSUPPORTED)
        throw std::runtime_error("unexpected world or gameplay capabilities");
    provider.stop();
    provider.shutdown();
    if (GetModuleHandleW(L"sixm-larp.dll"))
        throw std::runtime_error("extension still loaded after shutdown");
    std::cout << "{\"provider\":\"win.sixm.larp\",\"started\":true,\"world\":0,"
                 "\"local_observation\":false,\"remote_entities\":false,\"unloaded\":true}\n";
    return 0;
}
}
