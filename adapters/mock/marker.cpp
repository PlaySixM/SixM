#include "adapters/mock/marker.hpp"
#include "shared/hoverbike.hpp"
#include <algorithm>
#include <utility>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <sstream>
namespace sixm {
namespace {
struct TrialStride { float distance, input, heading; };
TrialStride trialStride(Id elapsedMs) {
    const auto phase=elapsedMs;
    if (phase<2000) return {0.f,0.f,90.f};
    if (phase<4000) return {float(phase-2000)*0.0015f,0.15f,90.f};
    if (phase<6000) return {3.f+float(phase-4000)*0.0025f,0.25f,90.f};
    if (phase<7000) return {8.f+float(phase-6000)*0.004f,0.4f,90.f};
    if (phase<9000) return {12.f,0.f,90.f};
    if (phase<10000) return {12.f-float(phase-9000)*0.004f,-0.4f,-90.f};
    if (phase<12000) return {8.f-float(phase-10000)*0.0025f,-0.25f,-90.f};
    if (phase<14000) return {3.f-float(phase-12000)*0.0015f,-0.15f,-90.f};
    return {0.f,0.f,-90.f};
}
}
Descriptor MarkerAdapter::describe() const {
    return {limited ? "limited" : "marker", adapterMajor, 0, limited ? 0ull : 1ull};
}
void MarkerAdapter::start() {
    if (started)
        throw std::runtime_error("already started");
    started = true;
    loadWorld();
}
void MarkerAdapter::loseWorld() noexcept {
    track = {};
    poses.clear();
    vehicles.clear();
    driven.clear();
    loose.clear();
    carHandles.clear();
    controlled.clear();
    worldLost();
}
void MarkerAdapter::loadWorld() {
    if (!started || world())
        throw std::logic_error("invalid world load");
    next = 0;
    origin = millis();
    worldReady();
}
std::optional<LocalObservation> MarkerAdapter::readLocal() const {
    if (limited)
        return {};
    auto now = millis();
    if(gaitTrial){
        const auto stride=trialStride(now-origin);
        return LocalObservation{{stride.distance,0,stride.heading},now,world()};
    }
    if (pace == 0.f) return LocalObservation{{0, 0, 90.f}, now, world()};  // standing: faces one way for good
    auto phase = (now - origin) % 4000;
    auto forward = phase < 2000;
    float x = static_cast<float>(forward ? phase : 4000 - phase) * 0.01f * pace;
    return LocalObservation{{x, 0, forward ? 90.f : -90.f}, now, world()};
}
Motion MarkerAdapter::input(Id elapsedMs) {
    if (!world() || limited)
        return {};
    if(gaitTrial){
        const auto stride=trialStride(elapsedMs);
        return {stride.input,0,stride.heading};
    }
    bool forward = pace == 0.f || (elapsedMs / 2000) % 2 == 0;
    return {forward ? pace : -pace, 0, forward ? 90.f : -90.f};
}
std::optional<Adapter::LocalSample> MarkerAdapter::localSample(Id elapsedMs, const Pose *server) {
    if (!world() || limited)
        return std::nullopt;
    if (!track.anchored) {
        if (!server)
            return std::nullopt;  // the walk starts where the server put this player
        track = {true, *server, elapsedMs};
    }
    if (body) {
        const auto now = body(track.at);
        if (now) track.at = now->pose;
        return now;
    }
    if (const auto flight = trialFlight(elapsedMs)) {
        powerRun.wasFlying = true;
        if (millis() >= powerRun.nextTrace) {
            powerRun.nextTrace = millis() + 100;
            std::cout << "{\"event\":\"power_track\",\"player\":\"self\",\"t\":" << millis() << ",\"x\":" << flight->pose.x << ",\"y\":"
                      << flight->pose.y << ",\"z\":" << flight->pose.z << "}\n";
        }
        return flight;
    }
    if (powerRun.wasFlying) {  // back where it took off
        powerRun.wasFlying = false;
        track.lastMs = elapsedMs;
    }
    if (powerRun.stands && powerRun.goal) {
        const float step = 8.f * std::min(float(elapsedMs - std::min(elapsedMs, track.lastMs)) / 1000.f, .25f);
        const float dx = powerRun.goal->x - track.at.x, dy = powerRun.goal->y - track.at.y, d = std::hypot(dx, dy);
        if (d > 1.5f) {
            const float go = std::min(step, d - 1.4f);
            track.at.x += dx / d * go, track.at.y += dy / d * go;
            track.lastMs = elapsedMs;
            return LocalSample{track.at, {dx / d * 8.f, dy / d * 8.f, 0}};
        }
    }
    if (powerRun.stands) track.lastMs = elapsedMs;
    if (powerRun.flies || powerRun.stands) return LocalSample{track.at, {}};  // stands before and after the flight
    const auto m = input(elapsedMs);
    const float dt = std::min(static_cast<float>(elapsedMs - std::min(elapsedMs, track.lastMs)) / 1000.f, .25f);
    track.lastMs = elapsedMs;
    const Velocity v{m.dx * 10.f, m.dy * 10.f, m.dz * 10.f};
    track.at.x += v.x * dt;
    track.at.y += v.y * dt;
    track.at.z += v.z * dt;
    track.at.heading = m.heading;
    return LocalSample{track.at, v};
}
Handle MarkerAdapter::create(Pose p) {
    if (!world() || limited)
        throw std::runtime_error("marker unavailable");
    Handle h{world(), ++next};
    poses.emplace(h, p);
    return h;
}
void MarkerAdapter::present(Handle h, Pose p) {
    if (auto it = poses.find(h); it != poses.end())
        it->second = p;
}
void MarkerAdapter::retire(Handle h) noexcept {
    poses.erase(h);
    replicaEntities.erase(h);
    shownPowers.erase(h);
}
Handle MarkerAdapter::createReplica(Id, Id entity, Id generation, Pose pose) {
    const Handle h = create(pose);
    if (h) replicaEntities[h] = entity, replicaGenerations[entity] = generation;
    return h;
}
void MarkerAdapter::presentState(Handle h, const PlayerState &, bool rebase) {
    if (!poses.contains(h)) return;
    ++statesPresented;
    if (rebase) ++stateRebases;
}
std::optional<PlayerState> MarkerAdapter::localState(Id nowMs) {
    if (trial.empty() || !world() || limited) return std::nullopt;
    if (!trialStart) trialStart = nowMs;
    PlayerState want{};
    const Id age = nowMs - trialStart;
    if (age >= 1500) {
        if (trial == "cycle") {
            static constexpr std::uint8_t order[] = {PlayerState::crouch, PlayerState::scenario, PlayerState::ragdoll,
                                                     PlayerState::gettingUp, PlayerState::normal};
            want.posture = order[((age - 1500) / 1500) % std::size(order)];
            if (want.posture == PlayerState::scenario) want.arg = 0xA1B2C3D4u;
        } else if (trial == "hold") {
            Id lowest = 0;
            for (const auto &[h, entity] : replicaEntities)
                if (poses.contains(h) && (!lowest || entity < lowest)) lowest = entity;
            if (lowest) {
                want.link = lowest;
                want.linkRole = PlayerState::holding;
                want.linkKind = PlayerState::carry;
                want.offset[0] = pstate::cm(.25f);
                want.offset[1] = pstate::cm(.1f);
                want.offset[2] = pstate::cm(.55f);
                want.rotation[2] = pstate::angle(90.f);
            }
        } else if (trial.rfind("scenario:", 0) == 0) {
            want.posture = PlayerState::scenario;
            want.arg = static_cast<std::uint32_t>(std::stoul(trial.substr(9), nullptr, 16));
            want.flags = PlayerState::enterIntro;
        } else {
            for (std::uint8_t p = 0; p <= PlayerState::maxPosture; ++p)
                if (trial == pstate::postureName(p)) want.posture = p;
        }
    }
    const bool episode = want.posture != trialState.posture || want.arg != trialState.arg || want.link != trialState.link;
    if (episode) {
        want.serial = static_cast<std::uint16_t>(trialState.serial + 1);
        trialSince = nowMs;
    } else {
        want.serial = trialState.serial;
    }
    trialState = want;
    return trialReports.next(want, trialSince, nowMs);
}
void MarkerAdapter::powerTrial(const std::string &spec) {
    powerRun = {};
    if (spec.empty()) return;
    unsigned start = 0, last = 0, mps = 0;
    char c1{}, c2{};
    std::istringstream in(spec.rfind("fly:", 0) == 0 ? spec.substr(4) : std::string());
    if (spec != "watch" && spec != "stand" && !(in >> start >> c1 >> last >> c2 >> mps && c1 == ':' && c2 == ':' && in.peek() == EOF))
        throw std::runtime_error("--power-trial is \"watch\", \"stand\" or \"fly:<start ms>:<ms>:<m/s>\"");
    powerRun.on = true;
    powerRun.flies = last > 0 && mps > 0;
    powerRun.stands = spec == "stand";
    powerRun.startMs = start;
    powerRun.lastMs = Id(start) + last;
    powerRun.mps = float(mps);
}
/// Up for a second, round a circle that starts and ends over the same spot, down for a second. Constant speed on the circle.
std::optional<Adapter::LocalSample> MarkerAdapter::trialFlight(Id elapsedMs) const {
    if (!powerRun.flies || elapsedMs < powerRun.startMs || elapsedMs >= powerRun.lastMs) return std::nullopt;
    constexpr float pi = 3.14159265f, climbS = 1.f, climbMps = 12.f;
    const float t = float(elapsedMs - powerRun.startMs) / 1000.f, all = float(powerRun.lastMs - powerRun.startMs) / 1000.f;
    LocalSample s{track.at, {}};
    if (t < climbS) {
        s.pose.z += climbMps * t;
        s.velocity.z = climbMps;
    } else if (all - t < climbS) {
        s.pose.z += climbMps * std::max(all - t, 0.f);
        s.velocity.z = -climbMps;
    } else {
        const float round = std::max(all - 2 * climbS, .1f), turns = std::max(1.f, std::round(powerRun.mps * round / (2 * pi * 40.f)));
        const float w = 2 * pi * turns / round, radius = powerRun.mps / w, a = w * (t - climbS);
        s.pose.x += radius * std::sin(a);
        s.pose.y += radius * (1 - std::cos(a));
        s.pose.z += climbMps * climbS;
        s.velocity = {powerRun.mps * std::cos(a), powerRun.mps * std::sin(a), 0};
        s.pose.heading = std::remainder(90.f - a * 180.f / pi, 360.f);
    }
    return s;
}
std::optional<PowerState> MarkerAdapter::localPower(Id nowMs) {
    if (!(powerRun.flies || powerRun.stands) || !world() || limited) return std::nullopt;
    const bool shines = powerRun.energy.step(nowMs, powerRun.shines.has_value());
    PowerState s{};
    s.active = std::uint8_t((powerRun.wasFlying ? PowerState::flying : 0) | (powerRun.holds ? PowerState::holding : 0) | (shines ? PowerState::beam : 0));
    if (s.active && s.active != powerRun.was) {
        powerRun.since = nowMs ? nowMs : 1;
        ++powerRun.serial;
    }
    powerRun.was = s.active;
    s.serial = powerRun.serial;
    s.elapsedMs = s.active ? std::uint32_t(nowMs - powerRun.since) : 0u;
    return powerRun.reports.next(s, nowMs);
}
void MarkerAdapter::presentPower(Handle h, const PowerState &s, bool rebase) {
    const auto at = poses.find(h);
    if (at == poses.end()) return;
    auto &shown = shownPowers[h];
    if (powerRun.on && (rebase || !(shown == s)))
        std::cout << "{\"event\":\"power_presented\",\"player\":" << replicaEntities[h] << ",\"t\":" << millis() << ",\"active\":"
                  << unsigned(s.active) << ",\"look\":" << unsigned(s.look) << ",\"serial\":" << s.serial << ",\"elapsed_ms\":" << s.elapsedMs
                  << ",\"rebase\":" << (rebase ? "true" : "false") << ",\"z\":" << at->second.z << "}\n";
    shown = s;
}
void MarkerAdapter::presentAim(Handle h, const PowerAim &a) {
    if (powerRun.on && poses.contains(h))
        std::cout << "{\"event\":\"power_aim\",\"player\":" << replicaEntities[h] << ",\"t\":" << millis() << ",\"yaw\":" << a.yawDeg() << ",\"pitch\":" << a.pitchDeg()
                  << ",\"reach\":" << a.reachM() << ",\"on\":" << (shownPowers[h].has(PowerState::beam) ? "true" : "false") << "}\n";
}
void MarkerAdapter::replicasPresented() {
    if (!powerRun.on || powerRun.flies || millis() < powerRun.nextTrace) return;
    powerRun.nextTrace = millis() + 100;
    for (const auto &[h, entity] : replicaEntities)
        if (const auto at = poses.find(h); at != poses.end())
            std::cout << "{\"event\":\"power_track\",\"player\":" << entity << ",\"t\":" << millis() << ",\"x\":" << at->second.x << ",\"y\":"
                      << at->second.y << ",\"z\":" << at->second.z << ",\"active\":" << unsigned(shownPowers[h].active) << "}\n";
}
void MarkerAdapter::stop() noexcept {
    loseWorld();
    started = false;
}
Handle MarkerAdapter::createVehicle(const VehicleIdentity &identity, const VehicleSample &sample) {
    if (!world() || limited)
        return {};
    vehicleModels[identity.entity] = identity.modelKey;
    Handle h{world(), ++next};
    vehicles.emplace(h, sample);
    carHandles[identity.entity] = h;
    return h;
}
void MarkerAdapter::presentVehicle(Handle h, const VehicleSample &sample) {
    if (auto it = vehicles.find(h); it != vehicles.end())
        it->second = sample;
}
void MarkerAdapter::retireVehicle(Handle h) noexcept { vehicles.erase(h); }
void MarkerAdapter::vehicleControl(Id entity, Handle, bool on) {
    if (on) controlled.insert(entity);
    else {
        controlled.erase(entity);
        loose.erase(entity);
        if (const auto d = driven.find(entity); d != driven.end() && d->second.sample.flying && hoverDoes == "flares") {
            hover::Ask a;  // the bike fell and lies under where its rider left it
            const auto &p = d->second.sample.pose;
            a.kind = hover::Ask::down, a.serial = ++hoverSerial, a.bike = entity, a.at = {p.x, p.y, p.z - 6}, a.heading = p.heading;
            hoverFell.push_back(a);
        }
        driven.erase(entity);
        driveStarted.erase(entity);
        hoverMay.erase(entity);
    }
}
std::vector<hover::Ask> MarkerAdapter::takeHoverAsks() {
    if (!hoverFell.empty()) return std::exchange(hoverFell, {});
    const Id now = millis();
    if (hoverDoes.empty() || driven.empty() || hoverMay.empty() || now < hoverNext) return {};
    const auto &[bike, d] = *driven.begin();
    if (now - d.since < 1500) return {};
    Id locked = 0;
    if (hoverDoes == "fire") {  // as in the game: a homing rocket leaves when the lock has something, here in a wider cone
        std::vector<hover::Lockable> cars;
        for (const auto &[entity, h] : carHandles)
            if (const auto v = vehicles.find(h); entity != bike && v != vehicles.end()) cars.push_back({entity, {v->second.pose.x, v->second.pose.y, v->second.pose.z}, true});
        locked = hover::pickLock({d.sample.pose.x, d.sample.pose.y, d.sample.pose.z}, hover::facing(d.sample.pose.heading, 0), cars, 0, hover::RocketRule::lockRangeM, 60);
        if (!locked) return {};
    }
    hoverNext = now + 1300;
    hover::Ask a;
    a.serial = ++hoverSerial, a.bike = bike;
    const auto &p = d.sample.pose;
    a.at = {p.x, p.y, p.z}, a.heading = p.heading;
    if (hoverDoes == "flares") return a.kind = hover::Ask::flares, std::vector{a};
    a.kind = hover::Ask::fire, a.pod = std::uint8_t(hoverSerial & 1);
    a.at = a.at + hover::facing(p.heading, 0) * 2.2;
    a.target = locked;  // "street": client/main.cpp finds it
    return {a};
}
std::optional<Adapter::VehicleCondition> MarkerAdapter::vehicleCondition(Id entity, Handle) {
    if (driveSpeed <= 0)
        return std::nullopt;
    const Id now = millis();
    const Id since = driveStarted.try_emplace(entity, now).first->second;
    VehicleCondition c;
    c.engine = std::max(0, 1000 - static_cast<int>((now - since) / 25));
    if (auto m = vehicleModels.find(entity); m != vehicleModels.end())
        c.modelKey = m->second;
    return c;
}
std::optional<VehicleSample> MarkerAdapter::controlledVehicle(Id entity, Handle h, const VehicleSample &last) {
    if (loose.contains(entity))
        return looseCar(entity);
    if (drives && world())
        if (const auto s = drives(entity, last)) {
            if (auto v = vehicles.find(h); v != vehicles.end()) v->second = *s;
            return s;
        }
    if (driveSpeed <= 0 || !world())
        return std::nullopt;
    const Id now = millis();
    auto [it, fresh] = driven.try_emplace(entity, Driven{last, now, now});
    auto &d = it->second;
    // A left-hand circuit of 15 m radius (half a second of travel for a fast vehicle, 0.2.41.6: a jet at 250 m/s
    // turns at 115 degrees a second): constant speed and yaw rate, a little pitch and roll.
    const float dt = std::min(static_cast<float>(now - d.at) / 1000.f, 0.2f);
    constexpr float pi = 3.14159265f;
    const float radius = std::max(15.f, driveSpeed * .5f);
    const float yawRate = -driveSpeed / radius * 180.f / pi;
    auto &s = d.sample;
    s.pose.heading = std::remainder(s.pose.heading + yawRate * dt, 360.f);
    const float rad = s.pose.heading * pi / 180.f;
    s.motion = {2.f * std::sin(static_cast<float>(now % 6283) / 1000.f), -3.f, driveSpeed * std::sin(rad), driveSpeed * std::cos(rad), 0.f, yawRate};
    s.pose.x += s.motion.vx * dt;
    s.pose.y += s.motion.vy * dt;
    if (jumpM > 0 && !d.jumped && now - d.since >= 3000) {  // a teleport of the local game
        d.jumped = true;
        s.pose.x += jumpM;
    }
    d.at = now;
    if (const auto may = hoverMay.find(entity); may != hoverMay.end() && (may->second & hover::Grant::hover)) {
        if (!s.flying) s.pose.z += 6;
        s.flying = s.hasHover = true;
        s.hover = hover::State{hover::State::airborne, 5}.pack();
    }
    if (auto v = vehicles.find(h); v != vehicles.end())
        v->second = s;
    (void)fresh;
    return s;
}
std::map<Id, VehicleSample> MarkerAdapter::carsShown() const {
    std::map<Id, VehicleSample> out;
    for (const auto &[entity, h] : carHandles)
        if (const auto v = vehicles.find(h); v != vehicles.end()) out[entity] = v->second;
    return out;
}
bool MarkerAdapter::carryCar(Id entity, const Pose &at) {
    const auto h = carHandles.find(entity);
    if (!controlled.contains(entity) || h == carHandles.end() || !vehicles.contains(h->second)) return false;
    auto [it, fresh] = loose.try_emplace(entity, Loose{vehicles.at(h->second), millis()});
    it->second.sample = {at, {}};
    it->second.held = true;
    return true;
}
bool MarkerAdapter::launchCar(Id entity, float vx, float vy, float vz) {
    const auto h = carHandles.find(entity);
    if (!controlled.contains(entity) || h == carHandles.end() || !vehicles.contains(h->second)) return false;
    auto [it, fresh] = loose.try_emplace(entity, Loose{vehicles.at(h->second), millis()});
    it->second.held = false;
    it->second.at = millis();
    it->second.sample.motion.vx = vx, it->second.sample.motion.vy = vy, it->second.sample.motion.vz = vz;
    return true;
}
/// Thrown: a parabola to the ground (z 0), where it stays.
std::optional<VehicleSample> MarkerAdapter::looseCar(Id entity) {
    auto &l = loose.at(entity);
    auto &s = l.sample;
    const Id now = millis();
    const float dt = float(now - l.at) / 1000.f;
    l.at = now;
    if (!l.held && (s.pose.z > 0 || s.motion.vz > 0)) {
        s.pose.x += s.motion.vx * dt;
        s.pose.y += s.motion.vy * dt;
        s.pose.z += s.motion.vz * dt - 4.9f * dt * dt;
        s.motion.vz -= 9.8f * dt;
        if (s.pose.z <= 0) s.pose.z = 0, s.motion = {};
    }
    if (const auto v = vehicles.find(carHandles.at(entity)); v != vehicles.end()) v->second = s;
    return s;
}
void MarkerAdapter::correctVehicle(Id entity, Handle h, const VehicleSample &sample) {
    driven[entity] = {sample, millis()};
    if (auto v = vehicles.find(h); v != vehicles.end())
        v->second = sample;
}
} // namespace sixm
