#include "adapters/mock/marker.hpp"
#include "client/replicas.hpp"

#include <functional>
#include <iostream>
#include <optional>

using namespace sixm;

namespace {
void require(bool ok, const char *why) {
    if (!ok)
        throw std::runtime_error(why);
}

bool same(Pose a, Pose b) {
    return std::abs(a.x - b.x) < 0.001f && std::abs(a.y - b.y) < 0.001f &&
           std::abs(a.heading - b.heading) < 0.001f;
}

// The oracle observes fixture state independently of the adapter calls.
template <class Lookup, class Count> void lifecycle(Adapter &adapter, Lookup lookup, Count count) {
    require(adapter.describe().major == adapterMajor && (adapter.describe().capabilities & 1),
            "marker profile");
    adapter.start();
    const Pose initial{1, 2, 30}, updated{-3, 4, -90}, other{7, -5, 120};
    auto first = adapter.create(initial);
    auto second = adapter.create(other);
    require(first != second && count() == 2 && same(lookup(first), initial), "distinct replicas");
    adapter.present(first, updated);
    require(same(lookup(first), updated) && same(lookup(second), other), "isolated presentation");
    adapter.retire(first);
    adapter.retire(first);
    require(count() == 1 && same(lookup(second), other), "idempotent retirement");
    adapter.stop();
    adapter.stop();
    require(count() == 0, "shutdown leaked bindings");

    adapter.start();
    auto fresh = adapter.create(initial);
    // Simulate a queued operation arriving from the previous context.
    adapter.present(second, updated);
    adapter.retire(second);
    require(count() == 1 && same(lookup(fresh), initial), "old context contaminated new binding");
    adapter.stop();
    require(count() == 0, "restart leaked bindings");
}

// Independent host fixture. Slot zero belongs to the local player. Remote slots may be reused.
struct HostPose {
    float eastCm{}, northCm{}, clockwiseDegrees{};
};
struct Host {
    HostPose player{125, -250, 45};
    std::map<unsigned, HostPose> remotes;
    bool focused = true;
    Motion controls{};
    Id sampleMs = 172;
    bool playerAvailable = true, loaded = true;
    std::function<void(bool)> onWorld;
    void lose() {
        loaded = false;
        playerAvailable = false;
        remotes.clear();
        if (onWorld)
            onWorld(false);
    }
    void load() {
        loaded = true;
        if (onWorld)
            onWorld(true);
    }
};
Pose canonical(HostPose p) { return {p.eastCm / 100, p.northCm / 100, p.clockwiseDegrees}; }

class SyntheticAdapter final : public Adapter {
    Host &host;
    Id nextHandle{};
    std::map<Handle, unsigned> slots;
    std::optional<LocalObservation> readLocal() const override {
        if (!host.playerAvailable)
            return {};
        return LocalObservation{canonical(host.player), host.sampleMs, world()};
    }

  public:
    explicit SyntheticAdapter(Host &h) : host(h) {}
    Descriptor describe() const override { return {"synthetic-host", adapterMajor, 0, 1}; }
    ~SyntheticAdapter() override { stop(); }
    void start() override {
        if (host.onWorld)
            throw std::runtime_error("context already attached");
        host.onWorld = [this](bool loaded) {
            if (loaded) {
                nextHandle = 0;
                worldReady();
            } else {
                slots.clear();
                worldLost();
            }
        };
        if (host.loaded)
            host.onWorld(true);
    }
    Motion input(Id) override {
        return world() && host.focused && host.playerAvailable ? host.controls : Motion{};
    }
    Handle create(Pose p) override {
        if (!world())
            throw std::runtime_error("world unavailable");
        unsigned slot = 1;
        while (host.remotes.contains(slot))
            ++slot;
        Handle handle{world(), ++nextHandle};
        slots.emplace(handle, slot);
        present(handle, p);
        return handle;
    }
    void present(Handle h, Pose p) override {
        if (slots.contains(h))
            host.remotes[slots.at(h)] = {100 * p.x, 100 * p.y, p.heading};
    }
    void retire(Handle h) noexcept override {
        auto it = slots.find(h);
        if (it == slots.end())
            return;
        if (world())
            host.remotes.erase(it->second);
        slots.erase(it);
    }
    void stop() noexcept override {
        while (!slots.empty())
            retire(slots.begin()->first);
        host.onWorld = {};
        worldLost();
    }
    unsigned slot(Handle handle) const { return slots.at(handle); }
};

void syntheticHost() {
    Host host;
    SyntheticAdapter adapter(host);
    auto lookup = [&](Handle handle) { return canonical(host.remotes.at(adapter.slot(handle))); };
    lifecycle(adapter, lookup, [&] { return host.remotes.size(); });
    adapter.start();
    require(same(adapter.observeLocal().value().pose, {1.25f, -2.5f, 45}),
            "local coordinate observation");
    host.controls = {0, 1, 30};
    require(adapter.input(20).dy == 1, "sampled motion");
    host.focused = false;
    require(adapter.input(40).dy == 0, "focus loss");
    auto old = adapter.create({1, 2, 3});
    auto recycledSlot = adapter.slot(old);
    require(host.remotes.at(recycledSlot).eastCm == 100, "host coordinate presentation");
    host.lose();
    host.remotes[recycledSlot] = {300, 400, 0}; // An unrelated object in the replacement world.
    require(!adapter.observeLocal(), "observation after world loss");
    bool rejected = false;
    try {
        adapter.create({});
    } catch (const std::runtime_error &) {
        rejected = true;
    }
    require(rejected, "spawn after world loss");
    adapter.present(old, {99, 99, 99});
    adapter.stop();
    require(same(canonical(host.remotes.at(recycledSlot)), {3, 4, 0}), "unrelated object changed");
    host.lose();
    host.load();
    adapter.start();
    auto fresh = adapter.create({2, 4, 6});
    require(adapter.slot(fresh) == recycledSlot, "fixture did not recycle host slot");
    adapter.present(old, {9, 9, 9});
    adapter.retire(old);
    require(same(lookup(fresh), {2, 4, 6}), "stale handle on recycled slot");
    adapter.stop();
    require(host.remotes.empty() && same(canonical(host.player), {1.25f, -2.5f, 45}),
            "cleanup isolation");
}
void observations() {
    Host host;
    SyntheticAdapter adapter(host);
    Adapter &api = adapter;
    require(!api.observeLocal(), "observation before start");
    api.start();
    auto sample = api.observeLocal().value();
    require(same(sample.pose, {1.25f, -2.5f, 45}) && sample.timestampMs == 172 &&
                sample.world == api.world(),
            "local transform, capture time and world");
    host.playerAvailable = false;
    require(!api.observeLocal(), "absent player");
    host.playerAvailable = true;
    host.player.eastCm = std::numeric_limits<float>::quiet_NaN();
    require(!api.observeLocal(), "nonfinite position");
    host.player = {0, 0, 181};
    require(!api.observeLocal(), "out-of-range heading");
    host.lose();
    host.player = {0, 0, 0};
    require(!api.observeLocal(), "missing world");
    host.load();
    require(!api.observeLocal(), "previous world sample reused");
    host.sampleMs = 245;
    host.playerAvailable = true;
    auto fresh = api.observeLocal().value();
    require(fresh.world != sample.world && fresh.timestampMs == 245 && same(fresh.pose, {}),
            "fresh observation");
    api.stop();
    require(!api.observeLocal() && !host.onWorld, "callback after shutdown");
}

void reloadReplicas() {
    Host host;
    SyntheticAdapter adapter(host);
    adapter.start();
    {
        Replicas scene(adapter, 1);
        auto update = [&](Kind kind, Id id, Id tick, float x) {
            Message m{kind};
            m.session = 1;
            m.entity = id;
            m.generation = 1;
            m.tick = tick;
            m.position = {x, 0, 0};
            scene.apply(m);
        };
        update(Kind::enter, 10, 1, 1);
        update(Kind::enter, 20, 1, 2);
        auto expired = scene.visible().at(10).handle;
        host.lose();
        require(!scene.visible().at(10).handle && !scene.visible().at(20).handle, "loss notification");
        update(Kind::pose, 10, 2, 3);
        update(Kind::destroy, 20, 2, 0);
        update(Kind::enter, 30, 2, 4);
        scene.render(2);
        require(host.remotes.empty(), "created while unavailable");
        host.load();
        scene.render(1);
        auto fresh = scene.visible().at(10).handle;
        require(fresh.world != expired.world && fresh.slot == expired.slot, "recycled slot fixture");
        adapter.present(expired, {99, 0, 0});
        adapter.retire(expired);
        require(host.remotes.size() == 2 && !scene.visible().contains(20) &&
                    same(canonical(host.remotes.at(adapter.slot(fresh))), {3, 0, 0}) &&
                    same(canonical(host.remotes.at(adapter.slot(scene.visible().at(30).handle))),
                         {4, 0, 0}),
                "wrong reconstructed view");
        for (int i = 0; i < 100; ++i) {
            host.lose();
            host.load();
            scene.render(2);
            require(host.remotes.size() == 2, "reload leaked or duplicated entities");
        }
    }
    require(host.remotes.empty(), "session teardown leaked remote objects");
    host.lose();
    host.load(); // Listener lifetime ends before adapter lifetime.
    adapter.stop();
}
} // namespace
int main(int argc, char **argv) try {
    if (argc != 2)
        throw std::runtime_error("expected an adapter validation profile");
    std::string_view profile = argv[1];
    if (profile == "world-reload")
        reloadReplicas();
    else if (profile == "local-observation")
        observations();
    else if (profile == "synthetic-host")
        syntheticHost();
    else if (profile == "marker") {
        MarkerAdapter marker;
        lifecycle(
            marker, [&](Handle h) { return marker.bindings().at(h); },
            [&] { return marker.bindings().size(); });
    } else if (profile == "limited") {
        MarkerAdapter limited(true);
        require(limited.describe().capabilities == 0, "limited descriptor");
        limited.start();
        bool rejected = false;
        try {
            limited.create({});
        } catch (const std::runtime_error &) {
            rejected = true;
        }
        require(rejected && limited.bindings().empty(), "unsupported create must leave no binding");
        limited.stop();
    } else
        throw std::runtime_error("unknown fixture");
    std::cout << "PASS " << profile << " (synthetic entities)\n";
    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
