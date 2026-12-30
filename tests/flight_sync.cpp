// The pilot and observer use the real vehicle replicas, codec and server
// registry. Only the two game adapters and gameplay admission are simulated.
#include "client/vehicle_replicas.hpp"
#include "client/driver_motion.hpp"
#include "client/voice/flight_audio.hpp"
#include "server/vehicle_world.hpp"
#include "adapters/larp/flight_bike.hpp"
#include <iostream>
#include <numbers>
#ifdef SIXM_TEST_LARP_CHANNEL
#include <windows.h>
#include "adapters/larp/observation_channel.hpp"
#include "adapters/larp/vehicle_follow.hpp"
#include "adapters/larp/vehicle_client.hpp"
#endif

namespace {
using namespace sixm;
void check(bool ok, const char *why) {
    if (!ok) throw std::runtime_error(why);
}
struct Game final : Adapter {
    VehicleSample bike{};
    unsigned grants{}, creates{};
    std::optional<LocalObservation> readLocal() const override { return {}; }
    Descriptor describe() const override { return {"flight-test", adapterMajor, 0, 0}; }
    void start() override { worldReady(); }
    void stop() noexcept override { worldLost(); }
    Motion input(Id) override { return {}; }
    Handle create(Pose) override { return {}; }
    void present(Handle, Pose) override {}
    void retire(Handle) noexcept override {}
    Handle createVehicle(const VehicleIdentity &, const VehicleSample &s) override {
        bike = s;
        return {world(), ++creates};
    }
    void vehicleFlight(Id, Handle, std::uint8_t limit) override {
        check(limit == 45, "unexpected pilot speed limit");
        ++grants;
    }
    std::optional<VehicleSample> controlledVehicle(Id, Handle, const VehicleSample &) override { return bike; }
    void presentVehicle(Handle, const VehicleSample &s) override { bike = s; }
};
Message wire(Message m) {
    m.frameId = 5;
    m.frameEpoch = 1;
    return decode(encode(m));
}
void transitions() {
    VehicleWorld world(200, 240);
    SpawnedVehicle spawn{"bike", 1, 0x036FE6FD0A3959A0ull, {}, "world", 7, {7}, true, 45};
    VehicleScope pilot, observer, late;
    auto sync = [&](Id tick) { world.sync({spawn}, [] { return Id{33}; }, [](Id) { return true; }, tick); };
    sync(1);
    Game a, b;
    a.start();
    b.start();
    VehicleReplicas driver(a, 7, 20), remote(b, 8, 20);
    const auto grant = wire(world.observe(7, {}, "world", pilot, true, 1).at(0));
    driver.apply(grant);
    remote.apply(wire(world.observe(8, {}, "world", observer, true, 1).at(0)));
    driver.render(1, 50);
    remote.render(1, 50);
    check(a.grants == 1 && !b.grants && !b.bike.flying, "a grant is not takeoff");
    auto submit = [&](Id tick, bool fly, bool accept = true, bool boost = false) {
        a.bike.flying = fly;
        a.bike.boosting = boost;
        a.bike.pose.z = fly ? 2.f : 0.f;
        const auto m = wire(driver.driverSample(grant, tick, tick * 50).value());
        check(!world.propose(8, m) && world.propose(7, m), "only pilot may submit");
        world.settle(33, m, accept, tick);
        if (accept) spawn.sample.pose = m.vehicle.pose;
        sync(tick);
        return m;
    };
    const std::set<Id> nobody;
    auto show = [&](Id tick, bool transition, bool flying, bool boost = false) {
        auto records = world.observe(8, {}, "world", observer, false, tick, 0, transition ? &nobody : nullptr);
        check(records.size() == 1, "takeoff and landing reach observers even when scheduler skips bike");
        auto raw = records.front();
        check(canBatchVehicle(raw, {}) != transition, "only intermediate poses may batch");
        auto m = wire(raw);
        check(!m.flightSpeed && !m.vehicleControl && m.hasFlightState == transition, "observer transition only");
        remote.apply(m);
        remote.render(double(tick), tick * 50);
        check(b.bike.flying == flying && !b.grants && b.creates == 1, "wrong visible mode or recreated bike");
        check(b.bike.boosting == boost, "wrong observer boost presentation");
    };
    submit(2, true, false, true);
    check(!world.entities().at(33).sample.flying && !world.entities().at(33).sample.boosting, "refused takeoff");
    const auto launch = submit(3, true);
    check(!world.propose(7, launch), "duplicate takeoff");
    show(3, true, true);
    const auto boosted = submit(4, true, true, true);
    show(4, true, true, true);
    const auto join = wire(world.observe(9, {}, "world", late, false, 4).at(0));
    check(join.hasFlightState && join.vehicle.flying && join.vehicle.boosting && !join.vehicleControl, "late observer sees thrust");
    submit(5, true, true, true);
    check(world.observe(8, {}, "world", observer, false, 5, 0, &nobody).empty(), "steady flight still respects scheduling");
    show(5, false, true, true);
    submit(6, true);
    show(6, true, true);
    submit(7, false, true, true);
    show(7, true, false);
    submit(8, true, true, true);
    show(8, true, true, true);
    spawn.flightSpeed = 0;
    sync(9);
    const auto end = wire(world.observe(8, {}, "world", observer, false, 9, 0, &nobody).at(0));
    check(end.hasFlightState && !end.vehicle.flying, "revoke clears hover even when scheduler skips bike");
    remote.apply(end);
    remote.render(9, 450);
    check(!b.bike.flying && !b.bike.boosting, "revocation reached observer");
    auto forged = boosted;
    forged.sequence = 10;
    check(!world.propose(7, forged), "old grant stopped");
    forged.grant = world.entities().at(33).control;
    check(world.propose(7, forged) != nullptr, "normal driving remains available");
    world.settle(33, forged, true, 10);
    check(!world.entities().at(33).sample.flying && !world.entities().at(33).sample.boosting, "ordinary bike cannot force flight");
    spawn.driver = 9;
    spawn.occupants = {9};
    spawn.flightSpeed = 45;
    sync(11);
    auto release = world.observe(7, {}, "world", pilot, false, 11, 0, &nobody).at(0);
    check(release.vehicleReleased && !canBatchVehicle(release, {}), "former pilot must receive a full release");
    driver.apply(wire(release));
    driver.render(11, 550);
    check(!driver.controlled() && !driver.driverSample(grant, 11, 550), "old driver stopped sending");
    auto takeover = wire(world.observe(9, {}, "world", late, false, 11, 0, &nobody).at(0));
    check(takeover.vehicleControl && takeover.vehicleControl != grant.vehicleControl && takeover.flightSpeed == 45,
          "new pilot gets a fresh grant");
    world.sync({}, [] { return Id{34}; }, [](Id) { return true; }, 12);
    remote.apply(decode(encode(world.observe(8, {}, "world", observer, false, 12).at(0))));
    check(remote.visible().empty(), "removed bike no longer rendered");
    remote.apply(end);
    check(remote.visible().empty(), "a stale pose cannot restore a destroyed bike");
    auto payload = encode(boosted);
    auto legacy = boosted;
    legacy.vehicle.boosting = false;
    const auto base = encode(legacy);
    check(payload.size() == base.size()+3 && payload.substr(0,base.size()) == base &&
          payload[base.size()] == 22 && !payload[base.size()+1] && !payload[base.size()+2],
          "old hover packet stays intact before optional empty boost extension");
    const auto suffix = payload.substr(base.size());
    auto refuses = [](const auto &bytes) {
        try { (void)decode(bytes); } catch (const ProtocolError &) { return true; }
        return false;
    };
    check(refuses(payload + suffix), "duplicate boost accepted");
    legacy.vehicle.flying = false;
    check(refuses(encode(legacy) + suffix), "boost while grounded accepted");
    legacy.hasFlightState = false;
    check(refuses(encode(legacy) + suffix), "boost without flight state accepted");
    payload[payload.size()-2] = 1;
    payload.push_back(1);
    check(refuses(payload), "malformed boost length accepted");
    auto bytes = encode(launch);
    bytes.back() = 2;
    try { (void)decode(bytes); } catch (const ProtocolError &) { return; }
    throw std::runtime_error("invalid flight flag accepted");
}

VehicleSample circle(double seconds, double w) {
    const double a = seconds * w;
    const double radius = 45. / w;
    constexpr double deg = 180. / std::numbers::pi;
    return {{float(radius * (1 - std::cos(a))), float(radius * std::sin(a)), float(std::remainder(a * deg, 360.)), 8.f},
            {0, 0, float(45. * std::sin(a)), float(45. * std::cos(a)), 0, float(w * deg)}, true};
}
Message batch(Message m) {
    Message packet{Kind::poseBatch};
    packet.session = m.session;
    packet.tick = m.tick;
    const auto &v = m.vehicle.motion;
    packet.batch.push_back({m.entity, 1, batchVehicle, m.position, {v.vx, v.vy, v.vz}, v.pitch, v.roll, v.yawRate});
    const auto b = decode(encode(packet)).batch.at(0);
    m.position = b.pose;
    m.vehicle = {b.pose, {b.pitch, b.roll, b.velocity.x, b.velocity.y, b.velocity.z, b.yawRate}};
    return m;
}
#ifdef SIXM_TEST_LARP_CHANNEL
void localChannel() {
    using namespace sixm::larp;
    const auto pid = GetCurrentProcessId();
    LiveVehicles live;
    live.start(pid);
    RecordChannel<DriverAttitude> attitude;
    RecordChannel<VehicleFeedback> feedback;
    RecordChannel<VehicleIntent> requests;
    check(attitude.open(pid, false) && feedback.open(pid, false) && requests.open(pid, false), "bind isolated vehicle channels");
    const auto handle = live.create(2, 3, {33, flight::donor, 1}, {});
    live.control(handle, true);
    live.flight(33, handle, 45);
    live.notice(R"({"t":"event","script":false,"name":"vehicle.state","data":{"vehicle_id":"bike","entity":"33","generation":"1","seat_entities":["42","71"]}})", 42);
    live.publish(123, 4);
    const NativePose here{12, 0, 0, 0};
    auto passenger = live.riderBlip(71, here);
    check(passenger && passenger->x == 12 && !live.riderBlip(100, here), "local driver's passenger blip rides with the car");
    VehicleIntent wanted{};
    check(requests.transfer(wanted, false) && wanted.count == 1, "read pilot intent");
    const auto key = wanted.cars[0].key;
    PlacementConfig frame{};
    frame.scale = 1;
    const Id now = GetTickCount64();
    const auto fine = flightCaptureMs(now);
    check(fine >= now && fine - now <= 32 && flightCaptureMs(now - 1000) == now - 1000,
          "flight clock stays aligned with the captured frame");
    VehicleFeedback view{123, now - 150, 4, 1, true};
    view.cars[0] = {key, {}, flight::donor, -1};
    DriverAttitude a{123, view.stamp + 2, 4, DriverAttitude::pilotFlying, key};
    auto publish = [&] {
        check(attitude.transfer(a, true) && feedback.transfer(view, true), "write pilot sample");
        return live.readDriver(handle, 123, 4, frame).value();
    };
    check(publish().flying, "lift works without a rotation measurement");
    a.valid |= DriverAttitude::pilotBoosting | DriverAttitude::throttleBits(.5f);
    view.stamp += 94;
    a.stamp += 100;
    view.cars[0].pose.y += 3.f;
    const auto measured = publish();
    check(measured.flying && measured.boosting && measured.throttle == 128 &&
          std::abs(measured.motion.vy - 30.f) < .001f, "capture interval, boost and pilot throttle");
    ++a.key.spawn;
    a.stamp += 50;
    view.stamp += 50;
    const auto stale = publish();
    check(!stale.flying && !stale.boosting && !stale.throttle, "an older bike cannot supply the mode");
    live.control(handle, false);
    live.move(handle, {}, {}, 0, 1000000, 0, 0, true, true);
    live.publish(123, 4);
    passenger = live.riderBlip(71, here);
    check(passenger && passenger->x == 0, "observer follows the displayed car rather than local coordinates");
    check(requests.transfer(wanted, false) && flight::observerFlying(wanted.cars[0], flight::donor) &&
          (wanted.cars[0].flags & carBoosting) && !(wanted.cars[0].flags & carFlightMask),
          "observer gets flight presentation without controls");
    live.move(handle, {}, {}, 0, 1050000, 0, 0, false, true);
    live.notice(R"({"t":"event","script":false,"name":"vehicle.state","data":{"vehicle_id":"bike","entity":"33","generation":"2","seat_entities":["42","71"]}})", 42);
    live.publish(123, 4);
    check(!live.riderBlip(71, here), "a different generation cannot inherit these blips");
    check(requests.transfer(wanted, false) && !(wanted.cars[0].flags & (carFlying | carBoosting)),
          "a landed bike cannot present thrust");
}
#endif
void flightSound() {
    using Audio = voice::FlightAudio;
    // Pure 48 kHz buffers. Do not open an audio device or capture a microphone.
    auto energy = [](Audio &audio, unsigned blocks) {
        std::array<float, 960 * 2> pcm{};
        std::array<double, 2> e{};
        for (unsigned block = 0; block < blocks; ++block) {
            pcm.fill(0.f);
            audio.render(pcm.data(), pcm.size()/2);
            e = {};
            for (std::size_t i = 0; i < pcm.size(); ++i) {
                check(std::isfinite(pcm[i]) && std::abs(pcm[i]) <= 1.f, "bounded stereo flight mix");
                e[i%2] += pcm[i] * pcm[i];
            }
        }
        return e;
    };
    Audio audio;
    Pose listener{};
    VehicleSample bike{};
    Audio::Frame f;
    f.volume = 1;
    f.add(1, 1, Audio::model, bike, true, nullptr);
    bike.flying = true;
    f.add(2, 1, 777, bike, true, nullptr);
    f.add(3, 1, Audio::model, bike, false, nullptr);
    bike.pose.x = Audio::range;
    f.add(4, 1, Audio::model, bike, false, &listener);
    check(!f.count, "no audio from grounded, unrelated, missing-listener or distant vehicles");
    bike.pose.x = 8;
    f.add(5, 1, Audio::model, bike, false, &listener);
    audio.publish(f);
    const auto right = energy(audio, 6);
    check(right[1] > 0 && right[1] > 3 * right[0], "observer hears turbine on correct side");
    const auto stale = energy(audio, 36);
    check(stale[0] < 1e-6 && stale[1] < 1e-6, "stale flight sample fades");
    f = {};
    f.volume = 1;
    f.add(6, 2, Audio::model, bike, true, nullptr);
    audio.publish(f);
    const auto idle = energy(audio, 8);
    check(idle[0] > .01 && idle[0] == idle[1], "local hover audible and centred");
    bike.throttle = 255;
    f.count = 0;
    f.add(6, 3, Audio::model, bike, true, nullptr);
    audio.publish(f);
    const auto throttle = energy(audio, 12);
    check(throttle[0] > idle[0], "throttle spools turbine");
    bike.boosting = true;
    bike.motion.vy = 42.f;
    f.count = 0;
    f.add(6, 4, Audio::model, bike, true, nullptr);
    audio.publish(f);
    check(energy(audio, 8)[0] > throttle[0], "boost and speed change the sound");
    f.volume = 0;
    audio.publish(f);
    check(energy(audio, 1) == std::array<double, 2>{}, "zero volume silences synthesis immediately");
    f = {};
    for (unsigned i = 1; i <= Audio::capacity + 2; ++i) {
        bike.pose.x = float(i);
        f.add(i, 5, Audio::model, bike, false, &listener);
    }
    f.add(20, 5, Audio::model, bike, true, nullptr);
    check(f.count == Audio::capacity && f.sources.front().id == 20 &&
          f.sources.back().id == Audio::capacity - 1, "local pilot and nearest flights win mix slots");
    bike.throttle = 212;
    Message pilot{Kind::intent};
    pilot.session = pilot.entity = pilot.grant = pilot.sequence = pilot.stamp = 1;
    pilot.hasVehicle = pilot.hasFlightState = true;
    pilot.vehicle = bike;
    check(!wire(pilot).vehicle.throttle, "pilot throttle stays local");
}
void pilotHover() {
    using namespace sixm::larp::flight;
    for (int fps : {15, 30, 60, 144}) {
        Pilot pilot;
        const float dt = 1.f / fps;
        float z = 30.f, pitch = 0.f;
        check(!pilot.step(dt,z,z,0,1,0,45,{0,0,false,false,false,false,.02f}).active, "stick noise cannot launch");
        for (int i = 0; i < fps; ++i) {
            const auto out = pilot.step(dt,z,z,0,1,15,45,{1,0,true});
            check(out.active && out.pitch >= pitch && (out.pitch-pitch) <= 2.65f*dt, "smooth bounded pitch");
            pitch = out.pitch;
            z += out.z * dt;
        }
        const float target = pilot.targetZ;
        for (int i = 0; i < fps*15; ++i) {
            const auto out = pilot.step(dt,z,z,0,1,15,45,{0,0,false,false,false,false,-.015f});
            z += (out.z - 4.905f*dt) * dt;
            check(out.active && std::abs(out.pitch-pitch) <= 2.65f*dt, "smooth pitch recovery");
            pitch = out.pitch;
        }
        check(std::abs(target-z) < .015f, "hover rejects gravity and stick noise");
        const auto recovered = pilot.step(.35f,z-.3f,z-.3f,0,1,0,45,{});
        check(recovered.z>0 && pilot.targetZ==target, "short hitch preserves hover target");
        const auto relocated = pilot.step(.35f,z+50,z+50,0,1,0,45,{});
        check(relocated.z==0 && pilot.targetZ==z+50, "relocation cancels hover trim");
    }
}
void safety() {
    VehicleSample bike{{0, 0, 0, 6}, {0, 0, 0, 30, 0, 85}};
    check(extrapolate(bike, .25f).pose.x == 0, "ordinary cars retain linear prediction");
    bike.flying = true;
    bike.motion.vy = -30;
    check(extrapolate(bike, .25f).pose.x == 0, "no artificial turn after an impact");
    bike.motion.vy = 30;
    bike.motion.yawRate = 400;
    check(extrapolate(bike, .25f).pose.x == 0, "no prediction through a spin");
    DriverMotionWindow samples;
    samples.add(bike, 1000, 1010);
    bike.pose.y = 3.f;
    samples.add(bike, 1100, 2000);
    check(std::abs(bike.motion.vy - 30.f) < .001f, "reject a mismatched capture clock");
    samples.clear();
    bike.motion = {};
    samples.add(bike, 1150, 1160);
    check(!bike.motion.vy, "no velocity inherited after a handover");
    bike.pose.y += 500.f;
    samples.add(bike, 1200, 1210);
    check(!bike.motion.vy && !bike.motion.yawRate, "no stale momentum after teleport");
    {
        Game g;
        g.start();
        VehicleReplicas remote(g, 8, 20);
        Message start{Kind::enter};
        start.session = 8; start.tick = 10; start.generation = 1; start.entity = 33;
        start.hasVehicle = start.hasFlightState = start.vehicle.flying = true;
        start.vehicle.boosting = true;
        start.vehicleModel = 0x036FE6FD0A3959A0ull; start.vehicleSpawn = 1;
        start.vehicle.motion = {0, 0, 0, 30, 5, 75};
        remote.apply(wire(start));
        remote.render(10, 500);
        check(g.bike.boosting, "fresh boost visible");
        remote.render(20, 1000);
        const auto stop = g.bike;
        remote.render(40, 2000);
        check(g.bike.pose.x == stop.pose.x && g.bike.pose.y == stop.pose.y && g.bike.pose.z == stop.pose.z &&
              g.bike.motion == VehicleMotion{} && g.bike.flying && !g.bike.boosting, "a long gap holds the bike and stops thrust");
        start.kind = Kind::pose;
        start.vehicleModel = start.vehicleSpawn = 0;
        start.tick = 41; start.teleport = 1;
        start.position = {200, 300, 10, 60};
        remote.apply(wire(start));
        remote.render(41, 2050);
        check(g.bike.pose.x == 200 && g.bike.pose.y == 300 && g.bike.pose.z == 60, "teleport resets prediction immediately");
    }
#ifdef SIXM_TEST_LARP_CHANNEL
    using namespace sixm::larp;
    DesiredCar shown{};
    shown.model = flight::donor;
    shown.flags = carFlying;
    check(!flight::limit(shown, 7) && !flight::observerFlying(shown, 1), "hint cannot grant pilot access or change other models");
    VehicleFollow follow;
    FollowAttitude level{};
    // At zero speed and a level attitude the local engine can still report
    // ground contact. Remote hover must keep tracking height in that case.
    auto hold = follow.step({}, {0, 0, .05f, 0}, {}, 0, 1000000, &level, flight::observerFlying(shown, shown.model));
    check(hold.air && !hold.rest && hold.velocity.z > 0 && !hold.snap, "level hover stays active");
    shown.flags = 0;
    auto park = follow.step({}, {}, {}, 0, 1400000, &level, flight::observerFlying(shown, shown.model));
    check(!park.air && park.rest, "return to ground suspension on landing");
#endif
}
void replay(unsigned fps, double w, bool sampled) {
    Game g;
    g.start();
    VehicleReplicas remote(g, 8, 20);
    unsigned next = 0, skipped = 0;
    double worst = 0., largest = 0.;
    Pose prev{};
    DriverMotionWindow window;
    auto warm = circle(-.1, w);
    window.add(warm, 890, 900);
    // 20 Hz pilot, 80-120 ms one-way latency, 150 ms render delay,
    // a dropped pose every 13 and a 300 ms burst of missing positions.
    for (unsigned frame = 0; frame <= 8 * fps; ++frame) {
        const double t = double(frame) / fps;
        while (next * .05 + .08 + (next * 17 % 41) * .001 <= t + .15) {
            unsigned i = next++;
            // Uneven game capture, coarse Windows feedback and precise flight
            // timestamps. The pilot still samples during a network outage.
            const Id ms = 1000 + 50 * i + (i * 13 % 5);
            auto reading = circle(sampled ? (double(ms) - 1000) / 1000 : i * .05, w);
            if (sampled) {
                reading.motion = {};
                window.add(reading, ms * 64 / 1000 * 1000 / 64, ms);
            }
            if (i && (i % 13 == 0 || (i >= 63 && i < 69))) { ++skipped; continue; }
            Message m{i ? Kind::pose : Kind::enter};
            m.session = 8; m.entity = 33; m.generation = 1; m.tick = i + 1;
            m.hasVehicle = true;
            m.vehicle = reading;
            m.position = m.vehicle.pose;
            if (!i) {
                m.vehicleSpawn = 1; m.vehicleModel = 0x036FE6FD0A3959A0ull; m.hasFlightState = true;
            }
            remote.apply(i ? batch(m) : wire(m));
        }
        remote.render(1 + t * 20, Id(150 + std::round(t * 1000)));
        const auto target = circle(t, w);
        const auto p = g.bike.pose;
        check(g.bike.flying && valid(g.bike), "hover lost between updates");
        worst = std::max(worst, double(std::hypot(p.x - target.pose.x, p.y - target.pose.y)));
        if (frame) largest = std::max(largest, double(std::hypot(p.x - prev.x, p.y - prev.y)));
        prev = p;
    }
    std::cout << (sampled ? "sampled " : "ideal ") << fps << " fps, yaw " << w << ", lost " << skipped << ", worst m " << worst
              << ", peak frame speed " << largest * fps << '\n';
    check(worst < .2 && largest * fps < 50., "turn overshoot or abrupt recovery");
}
} // namespace
int main() try {
#ifdef SIXM_TEST_LARP_CHANNEL
    localChannel();
#endif
    pilotHover();
    flightSound();
    safety();
    transitions();
    for (bool sampled : {false, true})
        for (unsigned fps : {15u, 30u, 60u, 144u})
            for (double yaw : {-1.5, 1.5}) replay(fps, yaw, sampled);
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
