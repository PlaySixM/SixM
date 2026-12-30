#pragma once
// SixM adapter over the MSix runtime ABI (SynthApp): replicas become SynthApp remote entities, the
// local player's intent and observation come from SynthApp. Written for A011 in
// adapters/synthapp/consumer.cpp; moved here unchanged in behaviour for C005 so that the
// replication consumer (consumer.cpp) and the CEF gameplay consumer (cef_gameplay.cpp) share one
// adapter. The consumer that owns the runtime Provider forwards host events, entity loss and the
// frame boundaries to it; the adapter never owns the provider.
#include "adapters/contract/adapter.hpp"
#include "protocol/codec.hpp"
#include <msix/runtime/sdk/consumer.hpp>

#include <algorithm>
#include <cstdio>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace sixm::synthapp {
namespace rt = msix::rt;

inline msix_rt_pose convert(Pose p) { return rt::make_pose(p.x, p.y, p.z, rt::quat_from_heading(p.heading)); }

class RuntimeAdapter final : public Adapter {
    struct Binding {
        msix_rt_entity_handle entity{};
        std::optional<Pose> queued, accepted;
        Id retryAt{};
        bool recovering{};
    };
    rt::Provider &provider;
    rt::RemoteEntities &remote;
    rt::IntentSampler &intent;
    std::optional<rt::LocalObserver> &observer;
    std::string archetype;
    rt::GenerationTranslator generations;
    std::map<Handle, Binding> bindings;
    std::vector<msix_rt_entity_state> batch_;
    Id slot{};
    unsigned retries{};

    void discardQueuedPose(msix_rt_entity_handle h) {
        std::erase_if(batch_, [&](const auto &state) {
            return state.handle.world == h.world && state.handle.slot == h.slot;
        });
    }

  public:
    bool failed{};

    RuntimeAdapter(rt::Provider &p, rt::RemoteEntities &r, rt::IntentSampler &i, std::optional<rt::LocalObserver> &o,
                   std::string archetypeId = "synth.human")
        : provider(p), remote(r), intent(i), observer(o), archetype(std::move(archetypeId)) {}

    // ---- forwarded by the owning consumer (presentation thread) ----
    void on_host_event(const msix_rt_host_event &e) {
        if (e.type == MSIX_RT_EVENT_WORLD_LOST && generations.lost(e.world)) {
            bindings.clear();
            batch_.clear();
            worldLost();
            std::puts("sixm world_lost");
        } else if (e.type == MSIX_RT_EVENT_WORLD_READY && generations.ready(e.world)) {
            worldReady();
            std::printf("sixm world_ready %llu\n", world());
        }
    }
    void on_entity_lost(msix_rt_entity_handle h) {
        for (auto &[key, b] : bindings)
            if (b.entity.world == h.world && b.entity.slot == h.slot) {
                discardQueuedPose(h);
                b.entity = {};
                b.recovering = true;
                b.retryAt = 0;
                b.queued.reset();
                b.accepted.reset();
                std::puts("sixm entity_lost");
                break;
            }
    }
    /// Start of a frame: the poses the session presents this frame are collected in batch().
    void begin_frame() {
        for (auto &[key, binding] : bindings) binding.queued.reset();
        retries = 0;
        batch_.clear();
    }
    /// End of a frame: hands the collected poses to the provider in one call.
    void flush_poses() {
        if (batch_.empty())
            return;
        uint32_t skipped{};
        auto result = remote.present(batch_, &skipped);
        // Loss notifications arrive on the next frame. Partial batches report
        // only a count, so no individual pose can be acknowledged on a skip.
        if (result.code() == MSIX_RT_E_WORLD_UNAVAILABLE)
            return;
        rt::throw_if_failed(result);
        if (skipped) return;
        for (auto &[key, binding] : bindings)
            if (binding.queued) binding.accepted = binding.queued;
    }
    const std::vector<msix_rt_entity_state> &batch() const { return batch_; }
    /// Last pose acknowledged in full by the provider. Pending creation can buffer poses.
    std::optional<Pose> presented(Handle h) const {
        auto it = bindings.find(h);
        return it == bindings.end() ? std::nullopt : it->second.accepted;
    }
    std::size_t live_bindings() const { return bindings.size(); }

    // ---- sixm::Adapter ----
    Descriptor describe() const override { return {"synthapp", adapterMajor, 0, markerCapability}; }
    /// The provider is started by the owner; SynthApp can already have a world.
    void start() override {
        if (!world() && generations.ready(provider.current_world()))
            worldReady();
    }
    Motion input(Id) override {
        auto i = intent.sample();
        if (!i || !generations.translate(i->world))
            return {};
        return {i->move.x, i->move.y, (i->flags & MSIX_RT_INTENT_HAS_HEADING) ? i->heading_deg : 0.f, i->move.z};
    }
    Handle create(Pose) override {
        if (!world())
            return {};
        // Reserve ownership before invoking the host. A departure before the
        // next presentation frame cancels this reservation without a spawn.
        if (slot == std::numeric_limits<Id>::max())
            throw std::overflow_error("remote binding slots exhausted");
        Handle key{world(), ++slot};
        bindings.emplace(key, Binding{});
        return key;
    }
    void present(Handle key, Pose p) override {
        auto it = bindings.find(key);
        if (it == bindings.end())
            return;
        auto &b = it->second;
        if (!b.entity.world) {
            auto now = millis();
            if (now < b.retryAt || retries >= 8)
                return;
            ++retries;
            b.retryAt = now + 1000;
            auto h = remote.create(archetype, convert(p), key.slot);
            if (!h) {
                const auto code = h.status().code();
                if (code == MSIX_RT_E_CAPACITY || code == MSIX_RT_E_QUEUE_FULL ||
                    code == MSIX_RT_E_WORLD_UNAVAILABLE)
                    return;
                rt::throw_if_failed(h.status());
            }
            b.entity = *h;
            if (b.recovering) std::puts("sixm entity_recreated");
            b.recovering = false;
        }
        batch_.push_back(rt::make_state(b.entity, convert(p)));
        b.queued = p;
    }
    void retire(Handle key) noexcept override {
        auto it = bindings.find(key);
        if (it == bindings.end())
            return;
        if (it->second.entity.world) {
            discardQueuedPose(it->second.entity);
            auto result = remote.retire(it->second.entity);
            // Provider retirement can precede the queued entity-loss callback.
            if (!result && result.code() != MSIX_RT_E_STALE_HANDLE)
                failed = true;
        }
        bindings.erase(it);
    }
    /// The owner leaves the session and shuts the provider down.
    void stop() noexcept override {}

  protected:
    std::optional<LocalObservation> readLocal() const override {
        if (!observer || !world())
            return {};
        auto o = observer->observe();
        if (!o || !generations.translate(o->world))
            return {};
        return LocalObservation{{float(o->pose.position.x), float(o->pose.position.y),
                                 float(rt::heading_from_quat(o->pose.orientation)), float(o->pose.position.z)},
                                o->capture_time_us / 1000, world()};
    }
};

} // namespace sixm::synthapp
