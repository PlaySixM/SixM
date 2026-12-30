#include "adapters/synthapp/runtime_adapter.hpp"
#include "client/session.hpp"
#include <msix/runtime/msix_rt_bootstrap.h>
#include <msix/runtime/msix_rt_abi_testing.h>
#include <msix/runtime/sdk/consumer.hpp>
#include <cstdio>

namespace {
using namespace sixm;
namespace rt = msix::rt;

/// A011 replication consumer. C005 moved its adapter into runtime_adapter.hpp,
/// shared with the CEF gameplay consumer; this class owns the provider and the session.
class Consumer final : private rt::ConsumerCallbacks {
    rt::Provider provider;
    rt::RemoteEntities remote;
    rt::IntentSampler intent;
    std::optional<rt::LocalObserver> observer;
    std::unique_ptr<synthapp::RuntimeAdapter> adapter;
    const msix_rt_test_control_api *control{};
    bool requestCull{}, checkCancellation{};
    bool testInterruptions{};
    unsigned interruptionStep{};
    Handle previousWorldKey{};
    Id nextReport{}, started{};
    std::unique_ptr<net::Endpoint> endpoint;
    std::unique_ptr<net::Connection> link;
    std::unique_ptr<ClientSession> session;

    void on_host_event(const msix_rt_host_event &e) override { adapter->on_host_event(e); }
    void on_entity_lost(msix_rt_entity_handle h, msix_rt_result) override { adapter->on_entity_lost(h); }
    void checkInterruption() {
        auto check = [](bool ok, const char *why) {
            if (!ok) throw std::runtime_error(why);
        };
        auto invoke = [&](auto fn, auto... args) {
            check(MSIX_RT_SUCCEEDED(fn(control->self, args...)), "provider test control failed");
        };
        adapter->begin_frame();
        if (!adapter->world() || interruptionStep >= 3) return;
        auto owned = adapter->create({});
        if (interruptionStep == 0) {
            invoke(control->lose_world_during_next_call);
            adapter->present(owned, {});
            check(adapter->batch().empty() && remote.provider_live_count() == 0,
                  "creation interrupted by world loss left an entity");
        } else {
            check(owned.world != previousWorldKey.world, "world generation was reused");
            adapter->retire(previousWorldKey);
            adapter->present(previousWorldKey, {});
            check(adapter->batch().empty() && adapter->live_bindings() == 1, "stale binding survived reload");
            invoke(control->set_async_creation, 1u);
            adapter->present(owned, {});
            check(remote.provider_live_count() == 1 && !adapter->presented(owned), "unacknowledged spawn");
            invoke(control->fail_next_creation, MSIX_RT_E_NOT_FOUND);
            invoke(control->complete_creations);
            adapter->flush_poses();
            check(!adapter->presented(owned), "skipped pose was acknowledged");
            adapter->retire(owned);
            adapter->retire(owned);
            check(!adapter->failed && !remote.tracked() && !remote.provider_live_count(), "failed spawn leaked");
            invoke(control->set_async_creation, 0u);
            owned = adapter->create({});
            adapter->present(owned, {});
            if (interruptionStep == 1) {
                invoke(control->lose_world_during_next_call);
                adapter->flush_poses();
                check(!adapter->presented(owned), "lost world acknowledged a pose");
            } else {
                adapter->flush_poses();
                check(adapter->presented(owned).has_value(), "new world rejected a fresh pose");
                adapter->retire(owned);
                check(!adapter->failed && !adapter->live_bindings() && !remote.tracked() &&
                      !remote.provider_live_count(), "final retirement leaked");
                std::puts("sixm interrupted lifecycle passed");
            }
        }
        previousWorldKey = owned;
        ++interruptionStep; // SynthApp reloads its world through its normal host loop.
    }
    void on_frame(const msix_rt_frame_info &) override {
        if ((!session && !testInterruptions) || adapter->failed)
            return;
        try {
            if (testInterruptions) {
                checkInterruption();
                return;
            }
            // Headless SynthApp advances as fast as possible. Allow wall-clock server ticks.
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
            auto now = millis();
            adapter->begin_frame();
            if (checkCancellation && adapter->world()) {
                checkCancellation = false;
                const auto before = remote.provider_live_count();
                auto cancelled = adapter->create({});
                if (!cancelled || remote.provider_live_count() != before)
                    throw std::runtime_error("reservation created a provider entity prematurely");
                adapter->retire(cancelled);
                adapter->present(cancelled, {});
                if (MSIX_RT_FAILED(control->set_async_creation(control->self, 1)))
                    throw std::runtime_error("cannot set provider pending capacity");
                auto next = adapter->create({});
                adapter->present(next, {});
                if (remote.provider_live_count() != before + 1)
                    throw std::runtime_error("new reservation did not take ownership");
                auto queued = adapter->create({});
                adapter->present(queued, {});
                if (remote.provider_live_count() != before + 1 || adapter->presented(queued))
                    throw std::runtime_error("pending creation limit was not respected");
                adapter->retire(queued);
                adapter->retire(next);
                adapter->retire(next);
                if (MSIX_RT_FAILED(control->complete_creations(control->self)) ||
                    MSIX_RT_FAILED(control->set_async_creation(control->self, 0)))
                    throw std::runtime_error("cannot drain pending provider creations");
                adapter->flush_poses();
                if (remote.provider_live_count() != before || !adapter->batch().empty() || adapter->failed)
                    throw std::runtime_error("cancelled or retired reservation leaked");
                std::puts("sixm reservation cancellation passed");
            }
            session->receive(now);
            if (session->active()) {
                session->update(now);
                adapter->flush_poses();
                if (now >= nextReport) {
                    if (auto local = adapter->observeLocal())
                        std::printf("sixm local %llu %.3f %.3f\n", local->world, local->pose.x, local->pose.y);
                    for (const auto &[id, replica] : session->replicas->visible())
                        if (auto pose = adapter->presented(replica.handle))
                            std::printf("sixm remote %llu %llu %.3f %.3f\n", id, adapter->world(), pose->x, pose->y);
                    nextReport = now + 80;
                }
                if (requestCull && !adapter->batch().empty()) {
                    requestCull = false;
                    if (MSIX_RT_FAILED(control->destroy_entity(control->self, adapter->batch().front().handle, MSIX_RT_E_NOT_FOUND)))
                        throw std::runtime_error("SynthApp cull failed");
                }
            }
            link->flush();
        } catch (const std::exception &e) {
            adapter->failed = true;
            std::fprintf(stderr, "SixM frame failed: %s\n", e.what());
        }
    }
  public:
    Consumer(msix_rt_provider_open_fn open, std::string args) {
        const auto comma = args.find(',');
        if (comma != args.npos && args.substr(comma) != ",cull")
            throw std::runtime_error("expected port[,cull]");
        testInterruptions = args == "interruptions";
        provider = rt::Provider::open(open).value();
        remote = provider.remote_entities().value();
        intent = provider.intent().value();
        if (auto observation = provider.local_observer())
            observer = std::move(*observation);
        adapter = std::make_unique<synthapp::RuntimeAdapter>(provider, remote, intent, observer);
        if (comma != args.npos || testInterruptions) {
            control = static_cast<const msix_rt_test_control_api *>(
                provider.query(MSIX_RT_CAP_TEST_CONTROL, 1, sizeof(msix_rt_test_control_api)).value());
            requestCull = true;
            checkCancellation = true;
        }
        if (testInterruptions) return;
        auto port = number(args.substr(0, comma).c_str(), 1, 65535);
        endpoint = net::makeEndpoint({});
        started = millis();
        link = endpoint->connect(port);
    }
    void start() {
        rt::throw_if_failed(provider.start(*this));
        adapter->start(); // SynthApp can already have a world when the consumer is attached.
        if (testInterruptions) return;
        session = std::make_unique<ClientSession>(*adapter, *endpoint, *link, false, started);
    }
    void stop() noexcept {
        try {
            if (session && session->active()) session->leave();
        } catch (const std::exception &e) {
            adapter->failed = true;
            std::fprintf(stderr, "SixM leave failed: %s\n", e.what());
        }
        session.reset();
        auto live = remote.provider_live_count();
        provider.shutdown();
        auto &stats = provider.stats();
        std::printf("sixm stopped live=%u failed=%d violations=%llu\n", live, int(adapter->failed),
                    static_cast<unsigned long long>(stats.provider_violations + stats.callbacks_exceptions));
        link.reset();
        if (endpoint) endpoint->finish();
    }
};
} // namespace

MSIX_RT_EXTERN_C __declspec(dllexport) msix_rt_result MSIX_RT_CALL
msix_rt_consumer_attach(const msix_rt_attach_info *info, void **out) MSIX_RT_NOEXCEPT {
    if (!out || !info || info->struct_size < sizeof(*info) || !info->open || info->abi_version != MSIX_RT_ABI_VERSION)
        return MSIX_RT_E_INVALID_ARGUMENT;
    *out = nullptr;
    try {
        auto c = std::make_unique<Consumer>(info->open, std::string(rt::to_view(info->args)));
        c->start();
        *out = c.release();
        return MSIX_RT_OK;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "SixM attach failed: %s\n", e.what());
        return MSIX_RT_E_INTERNAL;
    } catch (...) { return MSIX_RT_E_INTERNAL; }
}
MSIX_RT_EXTERN_C __declspec(dllexport) void MSIX_RT_CALL
msix_rt_consumer_detach(void *opaque) MSIX_RT_NOEXCEPT {
    std::unique_ptr<Consumer> consumer(static_cast<Consumer *>(opaque));
    if (consumer) consumer->stop();
}
