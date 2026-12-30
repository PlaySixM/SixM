// Skyhook over the wire: the real codec, the server's vehicle registry and the client's replicas; the game is simulated.
//   records: who gets the grant, who gets the state byte, what an older client gets, late join, owner change, a rider
//            who leaves in the air
//   crowd:   32 riders flown by the real flight model, 64 players near each other: bytes a player is sent, server time,
//            and what a player with 200 ms ping and 5% loss sees
#include "client/vehicle_replicas.hpp"
#include "server/vehicle_world.hpp"
#include "shared/hoverbike.hpp"
#include <chrono>
#include <deque>
#include <iostream>
#include <memory>
#include <numbers>
#include <random>

namespace {
using namespace sixm;
constexpr Id pulsebike = 0x036FE6FD0A3959A0ull;
constexpr float degrees = 180.f / std::numbers::pi_v<float>;
void check(bool ok, const char *why) {
    if (!ok) throw std::runtime_error(why);
}
struct Game final : Adapter {
    std::map<Id, VehicleSample> shown;  // by handle slot
    std::map<Id, Id> slots;             // entity -> slot
    VehicleSample mine{};
    unsigned flight{}, hover{}, creates{};
    std::uint8_t flags{};
    std::optional<LocalObservation> readLocal() const override { return {}; }
    Descriptor describe() const override { return {"hover-test", adapterMajor, 0, 0}; }
    void start() override { worldReady(); }
    void stop() noexcept override { worldLost(); }
    Motion input(Id) override { return {}; }
    Handle create(Pose) override { return {}; }
    void present(Handle, Pose) override {}
    void retire(Handle) noexcept override {}
    Handle createVehicle(const VehicleIdentity &v, const VehicleSample &s) override {
        shown[++creates] = s;
        slots[v.entity] = creates;
        return {world(), creates};
    }
    void vehicleFlight(Id, Handle, std::uint8_t) override { ++flight; }
    void vehicleHover(Id, Handle, std::uint8_t f) override { ++hover, flags = f; }
    std::optional<VehicleSample> controlledVehicle(Id, Handle, const VehicleSample &) override { return mine; }
    void presentVehicle(Handle h, const VehicleSample &s) override { shown[h.slot] = s; }
    const VehicleSample &of(Id entity) { return shown.at(slots.at(entity)); }
};
Message wire(Message m) {
    m.frameId = 5;
    m.frameEpoch = 1;
    return decode(encode(m));
}
bool refused(const Message &m) {
    try {
        (void)decode(encode(m));
        return false;
    } catch (const std::exception &) { return true; }
}

void records() {
    using hover::Grant;
    using hover::State;
    const std::uint8_t all = Grant::hover | Grant::rockets | Grant::homing | Grant::flares;
    VehicleWorld world(200, 240);
    SpawnedVehicle spawn{"bike", 1, pulsebike, {}, "", 7, {7}, true, 60};
    spawn.hoverGrant = all;
    VehicleScope pilot, viewer, old, late;
    pilot.hoverbikes = viewer.hoverbikes = late.hoverbikes = true;
    auto sync = [&](Id tick) { world.sync({spawn}, [] { return Id{33}; }, [](Id) { return true; }, tick); };
    sync(1);
    Game a, b, c;
    a.start(), b.start(), c.start();
    VehicleReplicas driver(a, 7, 20), remote(b, 8, 20), before(c, 9, 20);
    const auto grant = wire(world.observe(7, {}, "", pilot, true, 1).at(0));
    check(grant.hoverGrant == all && grant.flightSpeed == 60, "the rider is told what it may do");
    driver.apply(grant);
    for (auto [who, scope, to] : {std::tuple{Id{8}, &viewer, &remote}, std::tuple{Id{9}, &old, &before}}) {
        const auto m = wire(world.observe(who, {}, "", *scope, true, 1).at(0));
        check(!m.hoverGrant && !m.flightSpeed && !m.vehicle.hasHover, "nobody else gets a grant");
        to->apply(m);
    }
    driver.render(1, 50), remote.render(1, 50), before.render(1, 50);
    check(a.hover == 1 && a.flags == all && !b.hover, "the rider's game gets the grant once");

    Id tick = 1;
    const std::set<Id> nobody;
    auto fly = [&](std::optional<State> state, bool boost = false) {
        ++tick;
        a.mine.flying = state.has_value();
        a.mine.boosting = boost;
        a.mine.hasHover = state.has_value();
        a.mine.hover = state ? state->pack() : 0;
        a.mine.pose.z = state ? 5.f : 0.f;
        const auto m = wire(driver.driverSample(grant, tick, tick * 50).value());
        check(m.vehicle.hasHover == state.has_value(), "the byte goes to the server while it hovers");
        check(world.propose(7, m) != nullptr, "accepted");
        world.settle(33, m, true, tick);
        spawn.sample.pose = m.vehicle.pose;
        sync(tick);
    };
    /// What the two viewers are sent this tick if the scheduler left the bike out.
    auto look = [&](bool news, const char *why) {
        auto to = world.observe(8, {}, "", viewer, false, tick, 0, &nobody);
        check(to.size() == (news ? 1u : 0u), why);
        if (news) {
            check(!canBatchVehicle(to[0], {}), "a change goes in its own record");
            remote.apply(wire(to[0]));
        }
        remote.render(double(tick), tick * 50);
        auto plain = world.observe(9, {}, "", old, false, tick, 0, &nobody);
        for (const auto &m : plain) {
            check(!m.vehicle.hasHover && !m.hoverGrant, "a client that does not know it gets nothing of it");
            before.apply(wire(m));
        }
        before.render(double(tick), tick * 50);
        return plain.size();
    };
    const State cruise{State::airborne, 4}, blades{State::airborne | State::blades, 4}, brake{State::airborne | State::blades | State::airbrake, 0};
    fly(cruise);
    check(look(true, "taking off is news") == 1, "for the older client too: it flies");
    check(b.of(33).hasHover && State::unpack(b.of(33).hover) == cruise && b.of(33).flying, "the viewer has the state");
    check(c.of(33).flying && !c.of(33).hasHover, "the older client shows it flying");
    fly(cruise);
    look(false, "nothing new, nothing sent");
    fly(blades);
    check(look(true, "blades out is news") == 0, "but not to the older client");
    check(State::unpack(b.of(33).hover) == blades, "blades out is seen");
    fly(brake, true);
    look(true, "airbrake and boost");
    check(State::unpack(b.of(33).hover) == brake && b.of(33).boosting, "both are seen");

    // Somebody comes later: everything at once.
    Game d;
    d.start();
    VehicleReplicas joiner(d, 10, 20);
    const auto join = wire(world.observe(10, {}, "", late, true, tick).at(0));
    check(join.vehicle.flying && join.vehicle.hasHover && join.vehicle.hover == brake.pack() && join.vehicle.boosting, "a late joiner is told the state");
    joiner.apply(join);
    joiner.render(double(tick), tick * 50);
    check(d.of(33).hasHover && d.of(33).flying && d.of(33).pose.z == 5.f, "and shows it");

    // What a client may not say.
    ++tick;
    auto forged = wire(driver.driverSample(grant, tick, tick * 50).value());
    forged.vehicle.hover = 0x80;
    check(refused(forged), "a throttle that does not exist");
    forged.vehicle.hover = 0;
    forged.vehicle.flying = false;
    check(refused(forged), "a hover state without hovering");
    auto both = grant;
    both.flightSpeed = 0;
    check(refused(both), "a grant without its speed");
    both = grant;
    both.hoverGrant = 0x10;
    check(refused(both), "an unknown right");

    // The server takes the weapons away in the air: a new grant, and the bike flies on after one record.
    spawn.hoverGrant = Grant::hover;
    sync(++tick);
    const auto less = wire(world.observe(7, {}, "", pilot, false, tick, 0, &nobody).at(0));
    check(less.hoverGrant == Grant::hover && less.vehicleControl != grant.vehicleControl, "a changed grant is a new one");

    // The rider falls off in the air: nobody holds it, the viewers see hover end.
    spawn.driver = 0, spawn.occupants = {};
    sync(++tick);
    look(true, "the rider is gone");
    check(!b.of(33).flying && !b.of(33).hasHover && !b.of(33).boosting && !c.of(33).flying, "hover ends for everybody");
    const auto release = world.observe(7, {}, "", pilot, false, tick, 0, &nobody).at(0);
    check(release.vehicleReleased && !release.hoverGrant, "the former rider lost it");
    driver.apply(wire(release));
    driver.render(double(tick), tick * 50);
    check(!driver.controlled(), "and sends no more");
    // Somebody else gets on.
    spawn.driver = 8, spawn.occupants = {8}, spawn.hoverGrant = all;
    sync(++tick);
    const auto taken = wire(world.observe(8, {}, "", viewer, false, tick, 0, &nobody).at(0));
    check(taken.hoverGrant == all && taken.vehicleControl, "the next rider gets it");
    remote.apply(taken);
    remote.render(double(tick), tick * 50);
    check(b.hover == 1 && b.flags == all && b.creates == 1, "on the bike it already had");
    // A rider whose client does not know hoverbikes: the plain flight of 0.2.45, and no rights.
    spawn.driver = 9, spawn.occupants = {9};
    sync(++tick);
    const auto plain = wire(world.observe(9, {}, "", old, false, tick, 0, &nobody).at(0));
    check(plain.flightSpeed == 60 && !plain.hoverGrant, "an older client's rider flies the plain way");
    // Switched off by the server.
    spawn.flightSpeed = 0;
    sync(++tick);
    check(!world.entities().at(33).hoverGrant, "no speed, no hover");
}

float ground(double x, double y) { return float(4 * std::sin(x * .03) + 3 * std::cos(y * .04)); }
struct Pilot {
    hover::Flight flight;
    hover::Input keys;
    hover::Observed at;
    double next{};
    VehicleSample step(double t, double dt, std::mt19937 &rng) {
        if (t >= next) {
            const auto roll = [&](double lo, double hi) { return std::uniform_real_distribution<double>(lo, hi)(rng); };
            next = t + roll(.4, 2.5);
            keys.throttle = roll(0, 1) < .8 ? 1.f : float(roll(-1, 1));
            keys.steer = std::hypot(at.x, at.y) > 90 ? 1.f : float(std::round(roll(-1.4, 1.4)));  // stays near the others
            keys.climb = at.z > 60 ? -1.f : float(std::round(roll(-1.2, 1.4)));
            keys.airbrake = roll(0, 1) < .12;
            keys.boost = roll(0, 1) < .3;
        }
        hover::Surface floor{true, false, at.x, at.y, ground(at.x, at.y), 0, 0, 1};
        const auto o = flight.frame(dt, at, floor, {}, keys, {hover::Grant::hover, 60});
        check(o.active, "hover stays on");
        at.x += o.vx * dt, at.y += o.vy * dt, at.z += o.vz * dt;
        at.vx = o.vx, at.vy = o.vy, at.vz = o.vz, at.yaw = o.yaw;
        VehicleSample s;
        s.pose = {float(at.x), float(at.y), std::remainder(-at.yaw * degrees, 360.f), float(at.z)};
        s.motion = {o.pitch * degrees, o.bank * degrees, o.vx, o.vy, o.vz, -o.yawSpeed * degrees};
        s.flying = true, s.boosting = o.boosting;
        s.throttle = std::uint8_t(std::abs(o.throttle) * 255);
        s.hasHover = true, s.hover = o.state.pack();
        return s;
    }
};
/// A TLS line: in order, nothing lost for good; a lost packet comes one retransmission later and holds up the rest.
struct Line {
    double delay, loss;
    double last{};
    std::deque<std::pair<double, std::vector<Message>>> way;
    void send(double t, std::vector<Message> m, std::mt19937 &rng) {
        const double u = std::uniform_real_distribution<double>(0, 1)(rng);
        double at = t + delay + .01 * u;
        if (std::uniform_real_distribution<double>(0, 1)(rng) < loss) at += 2 * delay + .05;
        last = std::max(last, at);
        way.push_back({last, std::move(m)});
    }
    template <class F> void arrive(double t, F &&f) {
        for (; !way.empty() && way.front().first <= t; way.pop_front())
            for (const auto &m : way.front().second) f(m);
    }
};

void crowd() {
    constexpr unsigned riders = 32, players = 64, hz = 20, fps = 60, seconds = 60;
    constexpr double overhead = 60;  // TLS, TCP and IP on each write
    std::mt19937 rng(7);
    std::vector<Pilot> pilots(riders);
    std::vector<SpawnedVehicle> spawns;
    for (unsigned i = 0; i < riders; ++i) {
        auto &p = pilots[i].at;
        p.x = 12. * (i % 8) - 45, p.y = 12. * (i / 8) - 20, p.z = ground(p.x, p.y) + .5;
        SpawnedVehicle s{"b" + std::to_string(i), 1, pulsebike, {}, "", 100 + i, {Id(100 + i)}, true, 60};
        s.hoverGrant = hover::Grant::known;
        s.sample.pose = {float(p.x), float(p.y), 0, float(p.z)};
        spawns.push_back(s);
    }
    VehicleWorld world(400, 450);
    Id next = 1000;
    const auto sync = [&](Id tick) { world.sync(spawns, [&] { return ++next; }, [](Id) { return true; }, tick); };
    sync(1);
    std::vector<VehicleScope> now(players), before(players);
    for (auto &s : now) s.hoverbikes = true;
    Game screen;
    screen.start();
    VehicleReplicas seen(screen, 163, hz);
    Line line{.1, .05};
    std::map<Id, std::map<Id, VehicleSample>> truth;  // tick -> entity
    double bytesNow = 0, bytesBefore = 0, worstTick = 0, total = 0, furthest = 0, sum = 0, fastest = 0;
    std::uint64_t states = 0, measured = 0, ticks = 0;
    std::map<Id, Pose> was;
    const auto weigh = [&](const std::vector<Message> &out, std::vector<Message> *keep) {
        double bytes = 0;
        Message batch{Kind::poseBatch};
        batch.session = 1, batch.tick = 1;
        for (const auto &raw : out) {
            auto m = raw;
            m.frameId = 5, m.frameEpoch = 1;
            const Velocity v{m.vehicle.motion.vx, m.vehicle.motion.vy, m.vehicle.motion.vz};
            if (canBatchVehicle(m, v)) {
                BatchPose b;
                b.entity = m.entity, b.generation = std::uint8_t(m.generation), b.flags = batchVehicle, b.pose = m.position, b.velocity = v;
                b.pitch = m.vehicle.motion.pitch, b.roll = m.vehicle.motion.roll, b.yawRate = m.vehicle.motion.yawRate;
                batch.batch.push_back(b);
            } else bytes += double(encode(m).size()) + 4;
            if (keep) keep->push_back(wire(m));
        }
        if (!batch.batch.empty()) bytes += double(encode(batch).size()) + 4;
        return bytes ? bytes + overhead : 0.;
    };
    std::vector<std::uint8_t> last(riders);
    for (unsigned frame = 0; frame < seconds * fps; ++frame) {
        const double t = double(frame) / fps;
        const bool ticks20 = frame % (fps / hz) == 0;
        const Id tick = 2 + frame / (fps / hz);
        for (unsigned i = 0; i < riders; ++i) {
            const auto s = pilots[i].step(t, 1. / fps, rng);
            if (!ticks20) continue;
            spawns[i].sample = s;
            states += s.hover != last[i];
            last[i] = s.hover;
        }
        if (ticks20) {
            const auto start = std::chrono::steady_clock::now();
            for (unsigned i = 0; i < riders; ++i) {
                const auto *v = world.seatOf(100 + i);
                Message m{Kind::intent};
                m.entity = v->entity, m.grant = v->control, m.sequence = tick;
                m.vehicleControl = v->control;
                m.hasVehicle = m.hasFlightState = true;
                m.vehicle = spawns[i].sample;
                m.position = m.vehicle.pose;
                world.settle(v->entity, m, true, tick);
            }
            sync(tick);
            std::vector<Message> mine;
            std::vector<std::vector<Message>> out(players);
            for (unsigned p = 0; p < players; ++p) out[p] = world.observe(100 + p, {0, 0, 0, 5}, "", now[p], tick % 2 == 0, tick);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            total += ms, worstTick = std::max(worstTick, ms), ++ticks;
            for (unsigned p = 0; p < players; ++p) {
                bytesNow += weigh(out[p], p + 1 == players ? &mine : nullptr);
                bytesBefore += weigh(world.observe(100 + p, {0, 0, 0, 5}, "", before[p], tick % 2 == 0, tick), nullptr);
            }
            line.send(t, std::move(mine), rng);
            for (const auto &[entity, v] : world.entities()) truth[tick][entity] = v.sample;
            truth.erase(truth.begin(), truth.lower_bound(tick > 40 ? tick - 40 : 0));
        }
        line.arrive(t, [&](const Message &m) { seen.apply(m); });
        const double show = 2 + (t - .25) * hz;  // the client's clock: 100 ms line, 150 ms render delay
        seen.render(show, Id(1000 + t * 1000));
        if (t < 3) continue;
        for (const auto &[entity, slot] : screen.slots) {
            const auto &s = screen.shown.at(slot);
            const auto from = truth.find(Id(show)), to = truth.find(Id(show) + 1);
            check(s.flying && valid(s), "hover lost on a slow line");
            if (from != truth.end() && to != truth.end()) {
                const auto &a = from->second.at(entity).pose, &b = to->second.at(entity).pose;
                const float k = float(show - double(Id(show)));
                const double off = std::hypot(a.x + (b.x - a.x) * k - s.pose.x, a.y + (b.y - a.y) * k - s.pose.y, a.z + (b.z - a.z) * k - s.pose.z);
                furthest = std::max(furthest, off), sum += off, ++measured;
            }
            if (const auto w = was.find(entity); w != was.end())
                fastest = std::max(fastest, double(std::hypot(s.pose.x - w->second.x, s.pose.y - w->second.y, s.pose.z - w->second.z)) * fps);
            was[entity] = s.pose;
        }
    }
    const double kbNow = bytesNow * 8 / 1000 / seconds / players, kbBefore = bytesBefore * 8 / 1000 / seconds / players;
    std::cout << "crowd: " << riders << " hoverbikes, " << players << " players, " << hz << " Hz: " << kbNow << " kbit/s to each player, " << kbNow - kbBefore
              << " of it for the hover state (" << double(states) / seconds / riders << " changes a second per bike)\n"
              << "crowd: server " << total / double(ticks) << " ms a tick average, " << worstTick << " ms worst (samples, registry, 64 views)\n"
              << "crowd: 200 ms ping, 5% loss: shown " << sum / double(std::max<std::uint64_t>(1, measured)) << " m off on average, " << furthest << " m at most; fastest move on screen "
              << fastest << " m/s\n";
    check(screen.creates == riders, "each bike is made once");
    check(kbNow - kbBefore < 40, "the state stays small");
    check(kbNow < 400, "32 bikes fit");
    check(total / double(ticks) < 10, "server time");
    check(sum / double(measured) < 1, "smooth on a slow line");
}
}  // namespace

int main() try {
    records();
    std::cout << "records ok\n";
    crowd();
    return 0;
} catch (const std::exception &e) {
    std::cerr << "FAILED: " << e.what() << '\n';
    return 1;
}
