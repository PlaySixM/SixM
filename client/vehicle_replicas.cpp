#include "client/vehicle_replicas.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace sixm {
namespace {
VehicleSample valueAt(std::deque<VehicleReplicas::Sample>& samples, double tick, unsigned hz) {
    while (samples.size() >= 2 && samples[1].tick <= tick)
        samples.pop_front();
    const auto& a = samples.front();
    if (tick <= a.tick) return a.value;
    const double elapsed = tick - a.tick;
    if (samples.size() == 1) {
        const float ahead = static_cast<float>(elapsed / hz);
        auto out = extrapolate(a.value, std::min(ahead, VehicleReplicas::maxExtrapolationS));
        // Past the dead reckoning limit the car is held: it no longer moves (a presenter that leads the pose by its
        // velocity, vehicle_follow.hpp, must not carry it on).
        if (ahead >= VehicleReplicas::maxExtrapolationS) {
            out.motion.vx = out.motion.vy = out.motion.vz = out.motion.yawRate = 0;
            out.boosting = false;  // no thrust while holding a stale sample
        }
        return out;
    }
    const auto& b = samples[1];
    const double span = static_cast<double>(b.tick - a.tick);
    return interpolate(a.value, b.value, static_cast<float>(span / hz), static_cast<float>(elapsed / span));
}
} // namespace


VehicleReplicas::~VehicleReplicas() {
    for (auto it = entities_.begin(); it != entities_.end();)
        drop(it++);
}

void VehicleReplicas::drop(std::map<Id, Replica>::iterator it) {
    auto &r = it->second;
    if (r.controlling && r.world == adapter_.world())
        adapter_.vehicleControl(it->first, r.handle, false);
    if (r.handle && r.world == adapter_.world())
        adapter_.retireVehicle(r.handle);
    entities_.erase(it);
}

Id VehicleReplicas::controlled() const {
    for (const auto &[id, r] : entities_)
        if (r.control)
            return id;
    return 0;
}

void VehicleReplicas::apply(const Message &m) {
    if (m.session != session_)
        return;
    auto it = entities_.find(m.entity);
    VehicleSample value{m.position, m.vehicle.motion};
    if (m.kind == Kind::enter) {
        value.flying = !m.vehicleControl && m.hasFlightState && m.vehicle.flying;
        value.boosting = value.flying && m.vehicle.boosting;
        value.hasHover = value.flying && m.vehicle.hasHover;
        value.hover = value.hasHover ? m.vehicle.hover : 0;
        if (!m.hasVehicle || !m.vehicleSpawn)
            throw ProtocolError("vehicle enter without identity");
        if (it != entities_.end()) {
            if (m.generation <= it->second.generation)
                return;
            drop(it);
        }
        if (entities_.size() >= maxVehicles)
            return;  // beyond the limit: not shown (its later records are ignored)
        Replica r;
        r.generation = m.generation;
        r.modelKey = m.vehicleModel;
        r.spawn = m.vehicleSpawn;
        r.control = m.vehicleControl;
        r.flightSpeed = m.flightSpeed;
        r.hoverGrant = m.hoverGrant;
        r.samples.push_back({m.tick, value});
        r.shown = value;
        entities_.emplace(m.entity, std::move(r));
        return;
    }
    if (it == entities_.end() || it->second.generation != m.generation)
        return;
    auto &r = it->second;
    if (m.kind == Kind::leaveScope || m.kind == Kind::destroy) {
        drop(it);
        return;
    }
    if (m.kind != Kind::pose || !m.hasVehicle || m.tick < r.samples.back().tick)
        return;
    const bool leftLocalAuthority = r.control && r.control != m.vehicleControl;
    value.flying = !m.vehicleControl && (m.hasFlightState ? m.vehicle.flying :
                                        !leftLocalAuthority && r.samples.back().value.flying);
    value.boosting = value.flying && (m.hasFlightState ? m.vehicle.boosting : r.samples.back().value.boosting);
    const VehicleSample &told = m.hasFlightState ? m.vehicle : r.samples.back().value;  // like the two above, kept in between
    value.hasHover = value.flying && told.hasHover;
    value.hover = value.hasHover ? told.hover : 0;
    if (r.control != m.vehicleControl) {
        if (r.controlling && r.world == adapter_.world())
            adapter_.vehicleControl(m.entity, r.handle, false);
        r.controlling = false;
        r.control = m.vehicleControl;
        r.flightSpeed = m.flightSpeed;
        r.hoverGrant = m.hoverGrant;
        r.modelReported = false;
        r.reported.reset();
        r.reportedAt = 0;
        r.sent.reset();
        r.sentAt = r.correctionFrom = r.correctionLast = r.relocateUntil = 0;
    }
    // The server corrects its controller with teleport poses for as long as it refuses the samples; any other
    // pose means a sample was accepted again. driverSample() resyncs when a run lasts (0.2.41).
    if (r.control && m.teleport) {
        if (!r.correctionFrom) r.correctionFrom = m.tick;
        r.correctionLast = m.tick;
    } else {
        r.correctionFrom = r.correctionLast = 0;
    }
    if (r.control && r.controlling && r.world == adapter_.world() && m.teleport)
        adapter_.correctVehicle(m.entity, r.handle, value);  // the server refused this client's samples
    // The local game was driving this entity. Samples buffered before the grant ended are
    // not a presentation path for the next driver. Start at the authority's handover pose.
    if (m.teleport || leftLocalAuthority) {
        r.samples.clear();
        r.predicted = r.reconcile = false;
        r.predictionError = {};
    } else {
        r.reconcile |= r.predicted;
        if (m.tick == r.samples.back().tick) {
            r.samples.back().value = value;
            return;
        }
        // A server tick can contain a slightly earlier/later game frame.
        // Filter only sub-frame timing noise along a steady flight path.
        // Keep lateral/vertical corrections, braking and real jumps intact.
        const auto &last = r.samples.back();
        if (value.flying && last.value.flying && hz_ && m.tick > last.tick) {
            const float dt = float(m.tick - last.tick) / float(hz_);
            const auto &v = value.motion;
            const float speed = std::hypot(v.vx, v.vy);
            if (dt <= .15f && speed > 2.f) {
                const auto expected = extrapolate(last.value, dt);
                const float dx = value.pose.x - expected.pose.x, dy = value.pose.y - expected.pose.y;
                if (std::hypot(dx, dy) <= .016f * speed &&
                    std::hypot(v.vx - expected.motion.vx, v.vy - expected.motion.vy) < 1.f) {
                    const float phase = (dx * v.vx + dy * v.vy) / (speed * speed);
                    const float correction = phase * (.05f / (.05f + dt));
                    value.pose.x -= correction * v.vx;
                    value.pose.y -= correction * v.vy;
                }
            }
        }
    }
    r.samples.push_back({m.tick, value});
    while (r.samples.size() > 64)
        r.samples.pop_front();
}

void VehicleReplicas::select(Id nowMs) {
    if (nowMs < nextSelect_ && wanted_.size() == std::min(entities_.size(), maxShown) &&
        std::all_of(wanted_.begin(), wanted_.end(), [&](Id id) { return entities_.contains(id); }))
        return;
    nextSelect_ = nowMs + selectMs;
    std::vector<VehicleCandidate> cars;
    cars.reserve(entities_.size());
    for (const auto &[id, r] : entities_) {
        const auto &p = r.samples.back().value.pose;
        cars.push_back({id, p.x, p.y, p.z, static_cast<bool>(r.handle), r.control != 0});
    }
    std::optional<std::tuple<float, float, float>> at;
    if (viewer_) at = std::tuple{viewer_->x, viewer_->y, viewer_->z};
    const auto chosen = nearestVehicles(cars, at, maxShown);
    wanted_ = std::set<Id>(chosen.begin(), chosen.end());
}

void VehicleReplicas::render(double target, Id nowMs) {
    // Slew: after delayed packets the session's render clock can leap forward. Catch up at most
    // 25% faster than real time (a leap of more than two seconds is taken at once).
    double tick = target;
    if (renderedMs_ && target > rendered_ && target - rendered_ < 2.0 * hz_) {
        const double allowed = static_cast<double>(nowMs - renderedMs_) * hz_ / 1000.0 * 1.25;
        tick = std::min(target, rendered_ + allowed);
    }
    tick = std::max(tick, rendered_);
    const double previousTick = rendered_;
    const float elapsed = renderedMs_ && nowMs >= renderedMs_ ? float(nowMs - renderedMs_) / 1000.f : 0.f;
    const float decay = std::exp2(-elapsed / .160f);
    rendered_ = tick;
    renderedMs_ = nowMs;
    const Id world = adapter_.world();
    select(nowMs);
    for (auto &[id, r] : entities_) {
        if (r.world != world) {
            r.predicted = r.reconcile = false;
            r.predictionError = {};
            r.handle = {};  // the adapter released its handles with the old world
            r.controlling = false;
            r.sent.reset();
            r.world = world;
            r.modelReported = false;
            r.reported.reset();
            r.reportedAt = 0;
        }
        if (!world)
            continue;
        // 0.2.43: beyond the nearest maxShown the game lets the car go (it comes back when it is among them again).
        if (!wanted_.contains(id)) {
            if (r.handle && !r.controlling) {
                adapter_.retireVehicle(r.handle);
                r.handle = {};
                r.predicted = r.reconcile = false;
                r.predictionError = {};
            }
            if (!r.controlling)
                continue;
        }
        if (!r.handle)
            r.handle = adapter_.createVehicle({id, r.modelKey, r.spawn}, r.samples.back().value);
        // Control follows the grant: the local game drives the vehicle this client controls.
        if (const bool want = r.control && r.handle; want != r.controlling) {
            r.controlling = want;
            adapter_.vehicleControl(id, r.handle, want);
            if (want && r.flightSpeed) adapter_.vehicleFlight(id, r.handle, r.flightSpeed);
            if (want && r.hoverGrant) adapter_.vehicleHover(id, r.handle, r.hoverGrant);
            if (want) {
                // The previous driver was displayed on a delayed interpolation clock. Start
                // local authority at the latest accepted transform before sampling this handle.
                r.shown = r.samples.back().value;
                adapter_.correctVehicle(id, r.handle, r.shown);
            }
        }
        if (r.controlling)
            continue;
        // Preserve the last displayed position when new evidence supersedes dead
        // reckoning. Only this prediction error decays; normal interpolation stays exact.
        if (r.reconcile) {
            const auto previous = valueAt(r.samples, previousTick, hz_).pose;
            r.predictionError = {r.shown.pose.x - previous.x, r.shown.pose.y - previous.y,
                                 angleDelta(previous.heading, r.shown.pose.heading), r.shown.pose.z - previous.z};
            r.reconcile = false;
        }
        auto value = valueAt(r.samples, tick, hz_);
        r.predicted = tick > r.samples.back().tick;
        auto& error = r.predictionError;
        // A large error from a stale first snapshot must not turn exponential decay
        // into a multi-metre step. Actual vehicle motion is interpolated separately.
        const float distance = std::hypot(error.x, error.y, error.z);
        const float rate = std::max(8.f, .5f * std::hypot(value.motion.vx, value.motion.vy, value.motion.vz));
        const float scale = distance > 0.f ? std::max(decay, 1.f - rate * elapsed / distance) : decay;
        const float turn = std::clamp(error.heading * (1.f - decay), -120.f * elapsed, 120.f * elapsed);
        error = {error.x * scale, error.y * scale, error.heading - turn, error.z * scale};
        value.pose.x += error.x;
        value.pose.y += error.y;
        value.pose.z += error.z;
        value.pose.heading = std::remainder(value.pose.heading + error.heading, 360.f);
        r.shown = value;
        if (r.handle)
            adapter_.presentVehicle(r.handle, value);
    }
    if (world)
        adapter_.vehiclesPresented();
}

std::string VehicleReplicas::conditionReport(Id now) {
    for (auto &[id, r] : entities_) {
        if (!r.controlling || r.world != adapter_.world())
            continue;
        const auto c = adapter_.vehicleCondition(id, r.handle);
        if (!c)
            return {};
        if (!r.modelReported && c->modelKey) {
            r.modelReported = true;
            char key[24];
            std::snprintf(key, sizeof key, "0x%016llX", static_cast<unsigned long long>(c->modelKey));
            return "vehicle-model " + std::to_string(id) + " " + key;
        }
        if (r.reported == c || now - r.reportedAt < 1000)
            return {};
        // The first readback is a baseline unless it already shows damage.
        const bool first = !r.reported;
        r.reported = c;
        r.reportedAt = now;
        if (first && c->engine == 1000 && c->body == 1000 && c->tank == 1000 && !c->wrecked)
            return {};
        return "vehicle-damage " + std::to_string(id) + " " + std::to_string(c->engine) + " " + std::to_string(c->body) + " " +
               std::to_string(c->tank) + (c->wrecked ? " wrecked" : "");
    }
    return {};
}

std::optional<Message> VehicleReplicas::driverSample(const Message &welcome, Id sequence, Id stamp, Id after) {
    for (auto &[id, r] : entities_) {
        if (id <= after || !r.controlling || r.world != adapter_.world())
            continue;
        auto local = adapter_.controlledVehicle(id, r.handle, r.samples.back().value);
        if (!local || !valid(*local))
            continue;
        // A jump no driving explains: the local game moved the car at once (teleport, respawn, flip). Its velocity
        // from that jump is not real either.
        bool relocate = false;
        if (r.sent && stamp > r.sentAt) {
            const float dt = std::min(3.f, static_cast<float>(stamp - r.sentAt) / 1000.f);
            auto speed = [](const VehicleSample &s) { return std::hypot(s.motion.vx, s.motion.vy, s.motion.vz); };
            const float jump = std::hypot(local->pose.x - r.sent->pose.x, local->pose.y - r.sent->pose.y, local->pose.z - r.sent->pose.z);
            if (jump > relocateSlackM + 2.f * std::max(speed(*r.sent), speed(*local)) * dt) {
                relocate = true;
                local->motion.vx = local->motion.vy = local->motion.vz = local->motion.yawRate = 0;
            }
        }
        // The server has refused every sample for a while (its envelope lost the car): ask it to take the car
        // where it is instead of going on unheard.
        if (r.correctionFrom && static_cast<float>(r.correctionLast - r.correctionFrom) >= resyncAfterS * static_cast<float>(hz_)) {
            relocate = true;
            r.correctionFrom = r.correctionLast;  // asked; a run that goes on asks again later
        }
        if (relocate)
            r.relocateUntil = stamp + relocateMs;
        r.sent = *local;
        r.sentAt = stamp;
        r.shown = *local;
        Message m{Kind::intent};
        m.session = welcome.session;
        m.entity = id;
        m.grant = r.control;
        m.sequence = sequence;
        m.stamp = stamp;
        m.frameId = welcome.frameId;
        m.frameEpoch = welcome.frameEpoch;
        m.hasVehicle = true;
        m.vehicle = *local;
        m.hasFlightState = r.flightSpeed != 0;
        m.vehicle.flying = m.hasFlightState && local->flying;
        m.vehicle.boosting = m.vehicle.flying && local->boosting;
        m.vehicle.hasHover = m.vehicle.flying && r.hoverGrant && local->hasHover;
        m.teleport = stamp < r.relocateUntil ? 1 : 0;
        return m;
    }
    return std::nullopt;
}

} // namespace sixm
