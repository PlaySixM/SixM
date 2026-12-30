#include "server/vehicle_world.hpp"
#include <algorithm>
#include <cmath>

namespace sixm {

VehicleWorld::VehicleWorld(float enterRadius, float leaveRadius) : enter_(enterRadius), leave_(std::max(leaveRadius, enterRadius)) {}

void VehicleWorld::setAirRadius(float enterRadius, float leaveRadius) {
    airEnter_ = std::max(enterRadius, enter_);
    airLeave_ = std::max({leaveRadius, airEnter_, leave_});
}

void VehicleWorld::remember(VehicleEntity &e, Id tick) {
    if (!e.history.empty() && e.history.back().first >= tick)
        e.history.back() = {tick, e.sample};
    else
        e.history.emplace_back(tick, e.sample);
    while (!e.history.empty() && e.history.front().first + historyTicks < tick)
        e.history.pop_front();
}

std::optional<VehicleSample> VehicleWorld::sampleAt(Id entity, double tick) const {
    auto it = entities_.find(entity);
    if (it == entities_.end() || it->second.history.empty())
        return std::nullopt;
    const auto &h = it->second.history;
    if (tick < double(h.front().first))
        return std::nullopt;  // older than the kept history: the caller bounds how far back it asks
    if (tick >= double(h.back().first))
        return h.back().second;  // nothing newer: the vehicle held its last transform
    for (std::size_t i = 1; i < h.size(); ++i)
        if (tick <= double(h[i].first)) {
            const float f = static_cast<float>((tick - double(h[i - 1].first)) / double(h[i].first - h[i - 1].first));
            const auto &a = h[i - 1].second, &b = h[i].second;
            auto out = interpolate(a, b, 0, f);  // angles and velocities
            out.pose.x = std::lerp(a.pose.x, b.pose.x, f);  // positions: straight between samples a tick or so apart
            out.pose.y = std::lerp(a.pose.y, b.pose.y, f);
            out.pose.z = std::lerp(a.pose.z, b.pose.z, f);
            return out;
        }
    return h.back().second;
}

VehicleWorld::SyncResult VehicleWorld::sync(const std::vector<SpawnedVehicle> &spawned, const std::function<Id()> &allocate,
                                            const std::function<bool(Id)> &canControl, Id tick) {
    SyncResult out;
    std::set<std::string> present;
    for (const auto &v : spawned) {
        if (v.id.empty() || !v.spawn || !valid(v.sample))
            continue;
        present.insert(v.id);
        auto link = byVehicle_.find(v.id);
        if (link != byVehicle_.end() && entities_.at(link->second).spawn != v.spawn) {
            // A new spawn of the same vehicle is a new entity: the old one is destroyed.
            entities_.erase(link->second);
            byVehicle_.erase(link);
            out.unlinked.push_back(v.id);
            link = byVehicle_.end();
        }
        if (link == byVehicle_.end()) {
            if (entities_.size() >= maxVehicles_)
                continue;
            VehicleEntity e;
            e.entity = allocate();
            e.vehicleId = v.id;
            e.spawn = v.spawn;
            e.modelKey = v.modelKey;
            e.sample = v.sample;
            e.sample.flying = e.sample.boosting = e.sample.hasHover = false;
            e.changedTick = tick;
            ++e.version;
            link = byVehicle_.emplace(v.id, e.entity).first;
            entities_.emplace(e.entity, std::move(e));
            out.linked.emplace_back(v.id, link->second);
        }
        auto &e = entities_.at(link->second);
        e.instance = v.instance;
        e.occupants = std::set<Id>(v.occupants.begin(), v.occupants.end());
        e.driver = v.driver;
        if (e.lentTo) {
            if (keepsLoan(e, canControl, tick)) continue;  // its borrower's samples are the word on where it is
            if (!e.driver && e.occupants.empty() && (e.lentAir || std::hypot(e.sample.motion.vx, e.sample.motion.vy, e.sample.motion.vz) > .3f))
                out.back.push_back({v.id, v.spawn, e.entity, e.lentAt});
            e.lentTo = e.lentUntil = e.lentEnds = e.lentDown = 0;
            e.lentHeld = e.lentAir = false;
            e.tossed = !e.driver;
            e.tossedPitch = e.sample.motion.pitch, e.tossedRoll = e.sample.motion.roll;
        }
        auto motion = v.sample.motion;
        if (e.driver || std::hypot(e.sample.pose.x - v.sample.pose.x, e.sample.pose.y - v.sample.pose.y, e.sample.pose.z - v.sample.pose.z) > .5f)
            e.tossed = false;
        if (e.tossed) motion.pitch = e.tossedPitch, motion.roll = e.tossedRoll;
        if (!e.driver) {
            // The gameplay record can retain the departed driver's last velocity.
            // Keep its parked orientation, but spectators must stop predicting travel.
            motion.vx = motion.vy = motion.vz = motion.yawRate = 0;
        }
        if (!(e.sample.pose.x == v.sample.pose.x && e.sample.pose.y == v.sample.pose.y && e.sample.pose.z == v.sample.pose.z &&
              e.sample.pose.heading == v.sample.pose.heading && e.sample.motion == motion)) {
            // A server-side move, a refused-then-restored transform or a driver who left.
            e.sample.pose = v.sample.pose;
            e.sample.motion = motion;
            e.changedTick = tick;
            ++e.version;
            remember(e, tick);
        }
        e.air = v.air;
        if (e.history.empty())
            remember(e, tick);
        const Id controller = v.driver && canControl(v.driver) ? v.driver : 0;
        const auto speed = controller ? v.flightSpeed : std::uint8_t{};
        const auto hover = speed ? v.hoverGrant : std::uint8_t{};
        if (controller != e.controller || e.flightSpeed != speed || e.hoverGrant != hover) {
            e.sample.flying = e.sample.boosting = e.sample.hasHover = false;
            e.flightSpeed = speed;
            e.hoverGrant = hover;
            e.controller = controller;
            e.control = controller ? nextControl_++ : 0;
            e.sequence = 0;
            e.stamp = 0;
            e.correction = false;
            e.changedTick = tick;
            ++e.version;
            e.drivenTick = 0;
            e.controlTick = controller ? tick : 0;
            e.sampledTick = 0;
            e.staleReleased = false;
            ++counters_.controlChanges;
        }
    }
    for (auto it = byVehicle_.begin(); it != byVehicle_.end();) {
        if (present.contains(it->first)) {
            ++it;
            continue;
        }
        entities_.erase(it->second);
        out.unlinked.push_back(it->first);
        it = byVehicle_.erase(it);
    }
    return out;
}

bool VehicleWorld::lend(Id entity, Id session, Id tick, Id ticks, unsigned hz) {
    const auto it = entities_.find(entity);
    if (it == entities_.end() || !session || !ticks) return false;
    auto &e = it->second;
    if (e.driver || !e.occupants.empty() || e.air || (e.lentTo && e.lentTo != session) || seatOf(session)) return false;
    if (!e.lentTo) {
        if (std::size_t(std::count_if(entities_.begin(), entities_.end(), [&](const auto &o) { return o.second.lentTo == session; })) >= loansEach) return false;
        e.lentTo = e.controller = session;
        e.control = nextControl_++;
        e.lentAt = e.sample.pose;
        e.sequence = e.stamp = e.drivenTick = e.sampledTick = 0;
        e.controlTick = e.changedTick = tick;
        e.flightSpeed = 0;
        e.correction = e.staleReleased = false;
        ++e.version;
        ++counters_.controlChanges;
    }
    e.lentUntil = std::max(e.lentUntil, tick + ticks);
    e.lentEnds = e.lentUntil + Id(loanExtraS) * hz;
    return true;
}

void VehicleWorld::carried(Id entity, bool held, Id tick, unsigned hz) {
    const auto it = entities_.find(entity);
    if (it == entities_.end() || !it->second.lentTo || it->second.lentHeld == held) return;
    auto &e = it->second;
    e.lentHeld = held;
    if (held) { e.lentAir = true; return; }
    e.lentDown = tick + hz;
    e.lentHigh = e.sample.pose.z;
    e.lentUntil = std::min(e.lentUntil, tick + 3 * Id(hz));
    e.lentEnds = e.lentUntil + Id(loanExtraS) * hz;
}

bool VehicleWorld::keepsLoan(const VehicleEntity &e, const std::function<bool(Id)> &canControl, Id tick) const {
    if (e.driver || !e.occupants.empty() || seatOf(e.lentTo) || !canControl(e.lentTo) || tick >= e.lentEnds) return false;
    if (tick < e.lentUntil) return true;
    const Id heard = std::max(e.sampledTick, e.controlTick);
    return tick - heard <= 40 && std::hypot(e.sample.motion.vx, e.sample.motion.vy, e.sample.motion.vz) > .3f;  // still rolling
}

bool VehicleWorld::lentAllows(Id entity, const VehicleSample &to, Id tick, unsigned hz) const {
    const auto it = entities_.find(entity);
    if (it == entities_.end() || !it->second.lentTo || !hz) return false;
    const auto &e = it->second;
    const Id since = e.drivenTick ? e.drivenTick : e.controlTick;
    const float seconds = float(tick > since ? tick - since : 1) / float(hz);
    if (std::hypot(to.pose.x - e.sample.pose.x, to.pose.y - e.sample.pose.y, to.pose.z - e.sample.pose.z) > relocateSlackM + loanMps * seconds) return false;
    const auto &from = e.lentAt;
    return std::hypot(to.pose.x - from.x, to.pose.y - from.y, to.pose.z - from.z) <= loanReachM;
}

const VehicleEntity *VehicleWorld::propose(Id session, const Message &m) {
    ++counters_.samples;
    auto it = entities_.find(m.entity);
    if (it == entities_.end() || !m.hasVehicle || m.kind != Kind::intent || m.session != session) {
        ++counters_.refusedGrant;
        return nullptr;
    }
    const auto &e = it->second;
    if (!e.control || e.controller != session || m.grant != e.control || m.motion.dx != 0 || m.motion.dy != 0 || m.motion.dz != 0) {
        ++counters_.refusedGrant;
        return nullptr;
    }
    if (m.sequence <= e.sequence || (e.sequence && m.stamp < e.stamp)) {
        ++counters_.refusedSequence;
        return nullptr;
    }
    return &e;
}

void VehicleWorld::settle(Id entity, const Message &m, bool accepted, Id tick) {
    auto it = entities_.find(entity);
    if (it == entities_.end())
        return;
    auto &e = it->second;
    e.sequence = m.sequence;
    e.stamp = m.stamp;
    e.sampledTick = tick;
    if (!accepted) {
        ++counters_.refusedGameplay;
        e.correction = true;
        return;
    }
    ++counters_.accepted;
    e.sample = m.vehicle;
    if (e.lentAir && !e.lentHeld && (tick >= e.lentDown || e.sample.pose.z < e.lentHigh - 1.f)) e.lentAir = false;
    // Only the accepted driver of a server-approved flight vehicle can
    // change presentation. A grant alone does not mean the bike is aloft.
    e.sample.flying = e.air && e.flightSpeed && m.hasFlightState && m.vehicle.flying;
    e.sample.boosting = e.sample.flying && m.vehicle.boosting;
    e.sample.hasHover = e.sample.flying && e.hoverGrant && m.vehicle.hasHover;
    e.sample.hover = e.sample.hasHover ? m.vehicle.hover : 0;
    e.changedTick = tick;
    ++e.version;
    e.drivenTick = tick;
    e.correction = false;
    remember(e, tick);
}

std::vector<Message> VehicleWorld::observe(Id viewer, const Pose &origin, const std::string &instance, VehicleScope &scope, bool snapshots,
                                           Id tick, float fullRateRadius, const std::set<Id> *chosen) const {
    constexpr Id heartbeatTicks = 20;  // an unchanged vehicle is resent this often (a lost snapshot heals)
    std::vector<Message> out;
    auto record = [&](Kind k, const VehicleEntity &e, VehicleScope::Seen &sent, bool identity) {
        Message m{k};
        m.session = viewer;
        m.entity = e.entity;
        m.generation = sent.generation;
        m.tick = tick;
        m.position = e.sample.pose;
        m.hasVehicle = true;
        m.vehicle = e.sample;
        if (identity) {
            m.vehicleModel = e.modelKey;
            m.vehicleSpawn = e.spawn;
        }
        if (e.controller == viewer && e.control) {
            m.vehicleControl = e.control;
            m.flightSpeed = e.flightSpeed;
            m.hoverGrant = scope.hoverbikes ? e.hoverGrant : 0;
            m.vehicle.hasHover = false;
            m.teleport = e.correction ? 1 : 0;
        } else {
            m.vehicle.hasHover = scope.hoverbikes && e.sample.hasHover;
            m.hasFlightState = sent.flying != e.sample.flying || sent.boosting != e.sample.boosting ||
                               sent.hasHover != m.vehicle.hasHover || (sent.hasHover && sent.hover != e.sample.hover);
            m.vehicle.hasHover = m.vehicle.hasHover && m.hasFlightState;
            sent.flying = e.sample.flying;
            sent.boosting = e.sample.boosting;
            sent.hasHover = scope.hoverbikes && e.sample.hasHover;
            sent.hover = e.sample.hover;
        }
        out.push_back(m);
    };
    for (auto it = scope.visible.begin(); it != scope.visible.end();) {
        if (entities_.contains(it->first)) {
            ++it;
            continue;
        }
        Message m{Kind::destroy};
        m.session = viewer;
        m.entity = it->first;
        m.generation = it->second.generation;
        m.tick = tick;
        out.push_back(m);
        it = scope.visible.erase(it);
    }
    constexpr Id rideGraceTicks = 20 * 30;  // 30 s at 20 Hz: the avatar's position catches up long before
    for (auto it = scope.rodeUntil.begin(); it != scope.rodeUntil.end();)
        it = (it->second <= tick || !entities_.contains(it->first)) ? scope.rodeUntil.erase(it) : std::next(it);
    for (const auto &[id, e] : entities_) {
        const bool occupant = e.occupants.contains(viewer);
        if (occupant)
            scope.rodeUntil[id] = tick + rideGraceTicks;
        const bool inside = occupant || scope.rodeUntil.contains(id);
        const bool sameInstance = e.instance == instance;
        const float distance = std::hypot(e.sample.pose.x - origin.x, e.sample.pose.y - origin.y, e.sample.pose.z - origin.z);
        const bool aloft = e.air && airEnter_ > 0;
        const float enter = aloft ? airEnter_ : enter_, leave = aloft ? airLeave_ : leave_;
        const Id control = e.controller == viewer ? e.control : 0;
        auto seen = scope.visible.find(id);
        if (seen == scope.visible.end()) {
            if (sameInstance && (inside || distance <= enter)) {
                const Id generation = ++scope.nextGeneration;
                auto &sent = scope.visible[id];
                sent = {generation, tick, control, e.version};
                record(Kind::enter, e, sent, true);
            }
            continue;
        }
        if (!sameInstance || (!inside && distance > leave)) {
            Message m{Kind::leaveScope};
            m.session = viewer;
            m.entity = id;
            m.generation = seen->second.generation;
            m.tick = tick;
            out.push_back(m);
            scope.visible.erase(seen);
            continue;
        }
        // A control change goes out at once; transforms with the snapshots, and an aircraft's
        // every tick it moved (at 100+ m/s a 10 Hz snapshot is 10+ m apart). 0.2.41.1: a nearby vehicle
        // (fullRateRadius) also every tick it moved, so cars close to the player are not 10 Hz.
        const bool controlChanged = control != seen->second.control;
        const bool moved = e.version > seen->second.version;
        const bool nearby = !control && (inside || distance <= fullRateRadius);
        // 0.2.41.6: a fast vehicle (a boosted car, a jet) every tick it moved too, like an aircraft.
        const bool fast = std::hypot(e.sample.motion.vx, e.sample.motion.vy, e.sample.motion.vz) > fastMps;
        // A relocation since this viewer's last pose: the next one is a teleport (the controller hears only
        // its corrections, and its own game moved the car).
        const bool jumped = !control && e.relocatedVersion && seen->second.version < e.relocatedVersion;
        const bool due = chosen && !control
            ? chosen->contains(id) || (jumped && moved)
            : ((e.air || nearby || fast || jumped) && moved && !control) ||
                  (snapshots && (moved || tick - seen->second.sentTick >= heartbeatTicks || (control && e.correction)));
        // Like seat changes, takeoff and landing carry state not present in
        // ordinary batched motion. Send the edge even if this tick's movement
        // scheduler omitted the vehicle, including a revoked flight grant.
        const bool flightChanged = !control && (seen->second.flying != e.sample.flying ||
                                                seen->second.boosting != e.sample.boosting ||
                                                (scope.hoverbikes && (seen->second.hasHover != e.sample.hasHover ||
                                                                      (e.sample.hasHover && seen->second.hover != e.sample.hover))));
        if (controlChanged || due || flightChanged) {
            if (control) seen->second.flying = seen->second.boosting = seen->second.hasHover = false;
            seen->second.sentTick = tick;
            seen->second.control = control;
            seen->second.version = e.version;
            record(Kind::pose, e, seen->second, false);
            out.back().vehicleReleased = controlChanged && !control;
            if (jumped) out.back().teleport = 1;
        }
    }
    return out;
}

bool VehicleWorld::isJump(Id entity, const VehicleSample &to, Id tick, unsigned hz) const {
    auto it = entities_.find(entity);
    if (it == entities_.end() || !hz)
        return false;
    const auto &e = it->second;
    const Id since = e.drivenTick ? e.drivenTick : e.changedTick;
    const float seconds = static_cast<float>(std::max<Id>(tick > since ? tick - since : 0, 1)) / static_cast<float>(hz);
    auto speed = [](const VehicleSample &s) { return std::hypot(s.motion.vx, s.motion.vy, s.motion.vz); };
    const float jump = std::hypot(to.pose.x - e.sample.pose.x, to.pose.y - e.sample.pose.y, to.pose.z - e.sample.pose.z);
    return jump > relocateSlackM + 2.f * std::max(speed(e.sample), speed(to)) * seconds;
}

void VehicleWorld::noteRelocated(Id entity, Id /*tick*/) {
    if (auto it = entities_.find(entity); it != entities_.end()) {
        it->second.relocatedVersion = it->second.version + 1;  // the version settle() gives the relocated sample
        it->second.history.clear();
    }
}

std::vector<std::pair<Id, std::string>> VehicleWorld::staleDrivers(Id tick, Id silentTicks, Id neverTicks) {
    std::vector<std::pair<Id, std::string>> out;
    for (auto &[id, e] : entities_) {
        if (!e.controller || e.staleReleased || e.driver != e.controller)
            continue;
        const bool silent = e.sampledTick ? tick - e.sampledTick > silentTicks : tick - e.controlTick > neverTicks;
        if (!silent)
            continue;
        e.staleReleased = true;
        out.emplace_back(e.controller, e.vehicleId);
    }
    return out;
}

bool VehicleWorld::rides(Id session) const {
    const auto *e = seatOf(session);
    return e && !(e->driver == session && e->controller != session);
}

bool VehicleWorld::holds(Id session, Id tick, Id staleTicks) const {
    const auto *e = seatOf(session);
    if (!e || !rides(session)) return false;
    if (e->driver != session) return true;  // passengers ride along
    return e->drivenTick && tick - e->drivenTick <= staleTicks;
}

const VehicleEntity *VehicleWorld::seatOf(Id session) const {
    for (const auto &[id, e] : entities_)
        if (e.occupants.contains(session))
            return &e;
    return nullptr;
}

} // namespace sixm
