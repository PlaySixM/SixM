#include "client/replicas.hpp"
#include <algorithm>
#include <cmath>
#include <sstream>
namespace sixm {
Replicas::~Replicas() {
    adapter.unsubscribe(*this);
    for (auto &[id, r] : entities)
        adapter.retire(r.handle);
}
void Replicas::worldChanged(WorldEvent event, Id generation) noexcept {
    activeWorld = event == WorldEvent::ready ? generation : 0;
    for (auto &[id, r] : entities) {
        if (event == WorldEvent::lost)
            r.handle = {};
        while (r.samples.size() > 1)
            r.samples.pop_front();
        r.before = {};
        r.pendingJumpTick = 0;
        r.lastJumpTick = std::max(r.lastJumpTick, r.samples.back().tick);
        // The first pose in a reloaded world has no prior presentation to correct.
        r.guessTick = 0;
        r.predictionError = {};
        r.predicted = r.reconcile = false;
    }
}
void Replicas::apply(const Message &m) {
    if (m.session != session)
        return;
    if (m.kind == Kind::enter || m.kind == Kind::leaveScope || m.kind == Kind::destroy) {
        // Legacy reliable removal records do not carry a tick. Their session and
        // visibility generation still have to match the currently bound entity.
        if ((m.kind == Kind::enter || m.tick != 0) && m.tick < lifecycleTick)
            return;
        if (m.tick > lifecycleTick) {
            lifecycleTick = m.tick;
            retiredThisTick.clear();
        }
    }
    auto it = entities.find(m.entity);
    if (m.kind == Kind::enter) {
        auto retired = retiredThisTick.find(m.entity);
        if (retired != retiredThisTick.end() && m.generation <= retired->second)
            return;
        if (it != entities.end()) {
            if (m.generation <= it->second.generation)
                return;
            adapter.forgetPeer(m.entity,it->second.generation);
            adapter.retire(it->second.handle);
            entities.erase(it);
        }
        if (entities.size() >= 32)
            throw std::runtime_error("replica limit");
        auto &r = entities.emplace(m.entity, Replica{{}, m.generation, {{m.tick, m.position, m.playerSample.velocity, m.hasPlayerSample}},
                                                     m.playerName, m.player, m.tick}).first->second;
        r.shown = m.position;
        if (activeWorld)
            r.handle = adapter.createReplica(session, m.entity, m.generation, m.position);
        if (r.handle && (r.player || !r.playerName.empty())) adapter.setPlayerName(r.handle, r.playerName, r.player);
        if (m.hasWeapon) {  // 0.2.43: what the player holds now; its counters are the baseline
            r.hasWeapon = true;
            r.weapon = m.weapon;
            r.weaponRebase = !r.handle;
            if (r.handle) adapter.presentWeapon(r.handle, r.weapon, true);
        }
        if (m.hasPlayerState) {  // 0.2.44: the dead body, the scenario, the carry a late joiner sees at once
            r.hasState = true;
            r.state = m.playerState;
            if (r.handle) adapter.presentState(r.handle, r.state, true);
        }
        if (m.hasPowerState) {  // already flying: shown at once
            r.hasPower = true;
            r.power = m.powerState;
            if (r.handle) adapter.presentPower(r.handle, r.power, true);
        }
        if (m.hasPowerAim) {
            r.aim = m.powerAim;
            if (r.handle) adapter.presentAim(r.handle, *r.aim);
        }
        return;
    }
    if (it == entities.end() || it->second.generation != m.generation)
        return;
    auto &r = it->second;
    if (m.kind == Kind::destroy || m.kind == Kind::leaveScope) {
        // A sender that never advances its tick must not grow retirement history indefinitely.
        if (retiredThisTick.size() >= 256 && !retiredThisTick.contains(m.entity))
            throw ProtocolError("too many distinct retirements at one tick");
        retiredThisTick[m.entity] = m.generation;
        adapter.forgetPeer(m.entity,m.generation);
        adapter.retire(r.handle);
        entities.erase(it);
        return;
    }
    if (m.kind != Kind::pose || m.tick <= r.samples.back().tick)
        return;
    if (m.teleport || !activeWorld) {
        if (m.teleport && activeWorld && r.handle) adapter.presentJump(r.handle, 0);
        r.pendingJumpTick = 0;
        r.lastJumpTick = m.tick;
    } else if (m.jump > r.lastJumpTick) {
        r.lastJumpTick = m.jump;
        r.pendingJumpTick = m.jump;
    }
    if (r.playerName != m.playerName || r.player != m.player) {
        r.playerName = m.playerName;
        r.player = m.player;
        if (r.handle) adapter.setPlayerName(r.handle, r.playerName, r.player);
    }
    if (m.hasWeapon) {  // 0.2.43: the latest state replaces the last one (counters as they are: the game plays the delta)
        r.hasWeapon = true;
        r.weapon = m.weapon;
        if (r.handle && activeWorld) adapter.presentWeapon(r.handle, r.weapon, m.teleport != 0 || r.weaponRebase);
        if (r.handle && activeWorld) r.weaponRebase = false;
    } else if (m.teleport && r.hasWeapon && r.handle && activeWorld) {
        adapter.presentWeapon(r.handle, r.weapon, true);  // placed elsewhere: whatever comes next starts a new baseline
    }
    if (m.hasPlayerState) {  // 0.2.44: every state the server sends (a refresh carries its new age)
        r.hasState = true;
        r.state = m.playerState;
        if (r.handle && activeWorld) adapter.presentState(r.handle, r.state, false);
    }
    if (m.hasPowerState) {
        if (r.pendingPowers.size() >= Replica::maxPendingPowers) r.pendingPowers.erase(r.pendingPowers.begin());
        r.pendingPowers.emplace_back(m.tick, m.powerState);
    }
    if (m.hasPowerAim) {
        if (r.pendingAims.size() >= Replica::maxPendingAims) r.pendingAims.erase(r.pendingAims.begin());
        r.pendingAims.emplace_back(m.tick, m.powerAim);
    }
    if (m.teleport) ++r.counts.teleports;
    if (r.guessTick > 0 && !m.teleport && double(r.samples.back().tick) <= r.guessTick) {
        // The guess drawn past the newest snapshot against where this snapshot puts the player at that tick (at its
        // own tick when the guess went further: the best known position, what the replica corrects towards).
        const auto &last = r.samples.back();
        const double at = std::min(r.guessTick, double(m.tick));
        const float f = float((at - double(last.tick)) / double(m.tick - last.tick));
        const Pose truth = interpolatePose(last.pose, m.position, f);
        const float error = std::hypot(truth.x - r.guessPose.x, truth.y - r.guessPose.y, truth.z - r.guessPose.z);
        if (std::isfinite(error)) {
            ++r.counts.corrections;
            r.counts.correctionM += error;
            r.counts.correctionMaxM = std::max(r.counts.correctionMaxM, error);
        }
        if (m.hasPlayerSample) {  // smooth sync F: how far off the guessed velocity was
            const auto &v = m.playerSample.velocity, &g = r.guessVelocity;
            const float dv = std::hypot(v.x - g.x, v.y - g.y, v.z - g.z);
            if (std::isfinite(dv)) {
                ++r.smoothCounts.velocityChecks;
                r.smoothCounts.velocityError += dv;
            }
        }
    }
    r.guessTick = 0;
    if (m.teleport || !activeWorld) {
        r.samples.clear();
        r.before = {};
        r.predictionError = {};
        r.predicted = r.reconcile = false;
    } else {
        r.reconcile |= r.predicted;  // newer evidence for a stretch drawn by dead reckoning: its error decays
    }
    r.samples.push_back({m.tick, m.position, m.playerSample.velocity, m.hasPlayerSample});
    if (r.samples.size() > 64)
        r.samples.pop_front();
}
namespace {
VehicleSample asTrack(const Sample &s) { return {s.pose, {0, 0, s.velocity.x, s.velocity.y, s.velocity.z, 0}}; }
/// Smooth sync B: a replica's track at `tick` from its samples with velocities (the one before the front included), on a
/// cubic Hermite curve through the velocities (shared/vehicle.hpp interpolate), carried on at most smoothReckonS past the
/// newest sample, then held. Never changes the replica.
VehicleSample trackAt(const Replica &r, double tick, unsigned hz) {
    const Sample *a = nullptr, *b = nullptr;
    auto consider = [&](const Sample &s) {
        if (!s.moving) return;
        if (double(s.tick) <= tick) a = &s;
        else if (!b) b = &s;
    };
    if (r.before.tick) consider(r.before);
    for (const auto &s : r.samples) consider(s);
    // The first pose is held before its timestamp. Leading with the future
    // velocity here makes a newly arrived player jump forward and back.
    if (!a) return {b ? b->pose : r.samples.front().pose, {}};
    if (!b) {
        const float ahead = float((tick - double(a->tick)) / hz);
        auto out = extrapolate(asTrack(*a), std::min(ahead, smoothReckonS));
        if (ahead >= smoothReckonS) out.motion.vx = out.motion.vy = out.motion.vz = 0;  // held: no longer moving
        return out;
    }
    double span = double(b->tick - a->tick);
    // An unchanged pose is sent only once per second. A first small step
    // after standing still did not take that entire second. Hold the old
    // point, then let the step play at a walking pace on its actual end tick.
    if (span > hermiteGapS * hz && std::hypot(a->velocity.x,a->velocity.y,a->velocity.z) < .05f) {
        const float d = std::hypot(b->pose.x-a->pose.x,b->pose.y-a->pose.y,b->pose.z-a->pose.z);
        if (d <= .75f) {
            span = std::clamp(d / 1.5f, .1f, .25f) * hz;
            if (tick <= double(b->tick) - span) return {a->pose, {}};
        }
    }
    const float f = float(1. - (double(b->tick) - tick) / span), seconds = float(span / hz);
    if (seconds > hermiteGapS) {  // a gap: a straight line at the chord's speed
        auto out = asTrack(*a);
        out.pose = interpolatePose(a->pose, b->pose, f);
        out.motion.vx = (b->pose.x - a->pose.x) / seconds;
        out.motion.vy = (b->pose.y - a->pose.y) / seconds;
        out.motion.vz = (b->pose.z - a->pose.z) / seconds;
        return out;
    }
    // Walk at the speed of the position curve. Linear blending of two
    // stationary velocity samples gives zero even halfway through a step.
    // Limit tangents per axis so an old velocity cannot reverse a short
    // step or move the feet during a stationary turn.
    VehicleSample out;
    out.pose.heading = std::remainder(a->pose.heading + f * angleDelta(a->pose.heading, b->pose.heading), 360.f);
    const auto axis = [&](float p0, float p1, float v0, float v1, float &p, float &v) {
        const float chord = (p1 - p0) / seconds;
        const float lo = std::min(0.f, 3.f * chord), hi = std::max(0.f, 3.f * chord);
        v0 = std::clamp(v0, lo, hi);
        v1 = std::clamp(v1, lo, hi);
        const float c2 = 3.f * chord - 2.f * v0 - v1;
        const float c3 = v0 + v1 - 2.f * chord;
        p = p0 + seconds * f * (v0 + f * (c2 + f * c3));
        v = v0 + f * (2.f * c2 + 3.f * f * c3);
    };
    axis(a->pose.x, b->pose.x, a->velocity.x, b->velocity.x, out.pose.x, out.motion.vx);
    axis(a->pose.y, b->pose.y, a->velocity.y, b->velocity.y, out.pose.y, out.motion.vy);
    axis(a->pose.z, b->pose.z, a->velocity.z, b->velocity.z, out.pose.z, out.motion.vz);
    return out;
}
}  // namespace
void Replicas::render(double tick, Id nowMs) {
    if (!nowMs) nowMs = millis();
    const double previousTick = renderedTick;
    const float elapsed = renderedMs && nowMs >= renderedMs ? float(nowMs - renderedMs) / 1000.f : 0.f;
    const float decay = std::exp2(-elapsed / errorHalfLifeS);
    renderedTick = tick;
    renderedMs = nowMs;
    if (!activeWorld)
        return;
    for (auto &[id, r] : entities) {
        auto &samples = r.samples;
        while (samples.size() >= 2 && samples[1].tick <= tick) {
            r.before = samples.front();
            samples.pop_front();
        }
        auto [t, p, sampleVelocity, moving] = samples.front();
        Velocity v{};  // per tick until presented: the slope of the segment drawn (smooth sync, 0.2.43)
        ++r.counts.frames;
        r.counts.leadTicks += double(samples.back().tick) - tick;
        const bool late = samples.size() == 1 && tick > t;
        bool held = false;
        if (late) {
            ++r.counts.late;
            const double limit = moving ? double(smoothReckonS) * tickRate : maxReckonTicks;
            held = (!moving && !(r.before.tick && r.before.tick < t && t - r.before.tick <= maxReckonGap)) || tick - double(t) > limit;
            if (held) ++r.counts.held;
        }
        bool perSecond = false;
        if (moving && (samples.size() == 1 || samples[1].moving)) {
            // Smooth sync B: the curve through the velocities, and the decaying error of an earlier guess.
            if (r.reconcile) {
                const auto before = trackAt(r, previousTick, tickRate).pose;
                r.predictionError = {r.shown.x - before.x, r.shown.y - before.y, angleDelta(before.heading, r.shown.heading),
                                     r.shown.z - before.z};
                if (!std::isfinite(r.predictionError.x) || std::hypot(r.predictionError.x, r.predictionError.y, r.predictionError.z) > 10.f)
                    r.predictionError = {};  // too far to glide: placed
                r.reconcile = false;
            }
            const auto value = trackAt(r, tick, tickRate);
            r.predicted = tick > double(samples.back().tick);
            auto &e = r.predictionError;
            const float off = std::hypot(e.x, e.y, e.z);
            const float speed = std::hypot(value.motion.vx, value.motion.vy, value.motion.vz);
            const float rate = std::max(errorRateMps, .5f * speed);
            const float scale = off > 0.f ? std::max(decay, 1.f - rate * elapsed / off) : decay;
            const float turn = std::clamp(e.heading * (1.f - decay), -180.f * elapsed, 180.f * elapsed);
            const auto previousError = e;
            e = {e.x * scale, e.y * scale, e.heading - turn, e.z * scale};
            p = {value.pose.x + e.x, value.pose.y + e.y, std::remainder(value.pose.heading + e.heading, 360.f), value.pose.z + e.z};
            v = {value.motion.vx, value.motion.vy, value.motion.vz};
            // The body follows the corrected track. A zero velocity while
            // walking back from a prediction otherwise leaves the feet still.
            if (off > .03f && elapsed > 0 && elapsed <= .25f) {
                v.x += (e.x - previousError.x) / elapsed;
                v.y += (e.y - previousError.y) / elapsed;
                v.z += (e.z - previousError.z) / elapsed;
            }
            perSecond = true;
            ++r.smoothCounts.frames;
            const float shownOff = std::hypot(e.x, e.y, e.z);
            r.smoothCounts.errorM += shownOff;
            r.smoothCounts.errorMaxM = std::max(r.smoothCounts.errorMaxM, shownOff);
        } else if (samples.size() >= 2 && tick >= t) {
            // A frame aligned with the snapshot still has the segment's velocity.
            r.predictionError = {};
            r.predicted = false;
            auto [next, q, nv, nm] = samples[1];
            float f = static_cast<float>((tick - t) / (next - t));
            const float span = static_cast<float>(next - t);
            v = {(q.x - p.x) / span, (q.y - p.y) / span, (q.z - p.z) / span};
            p = interpolatePose(p, q, f);
        } else if (samples.size() == 1 && tick >= t && r.before.tick && r.before.tick < t && t - r.before.tick <= maxReckonGap) {
            r.predictionError = {};
            r.predicted = false;
            // The next snapshot is late: carry on at the last velocity for a moment instead of stopping dead, so a
            // late packet is not a visible stop and start (0.2.41). A stop arrives as two equal snapshots: no drift.
            const double ahead = std::min(tick - double(t), maxReckonTicks);
            const float f = 1.f + static_cast<float>(ahead / double(t - r.before.tick));
            const float heading = p.heading;
            if (tick - double(t) < maxReckonTicks) {  // still carried on; past the limit it is held (still)
                const float span = static_cast<float>(t - r.before.tick);
                v = {(p.x - r.before.pose.x) / span, (p.y - r.before.pose.y) / span, (p.z - r.before.pose.z) / span};
            }
            p = interpolatePose(r.before.pose, p, f);
            p.heading = heading;
        } else {
            r.predictionError = {};
            r.predicted = false;
        }
        if (!perSecond) {  // per tick so far
            const float hz = static_cast<float>(tickRate);
            v = {v.x * hz, v.y * hz, v.z * hz};
        }
        if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) v = {};
        // Keep the original all-frame counters for compatibility, but also
        // separate actual motion from intentional one-second idle refreshes.
        const auto &latest = samples.back();
        const auto &speed = latest.velocity;
        if (std::hypot(v.x,v.y,v.z) > .05f ||
            (latest.moving && std::hypot(speed.x,speed.y,speed.z) > .05f)) {
            ++r.counts.movingFrames;
            r.counts.movingLate += late;
            r.counts.movingHeld += held;
            r.counts.movingLeadTicks += double(latest.tick) - tick;
        }
        if (samples.size() == 1 && tick > t) {
            r.guessTick = tick;
            r.guessPose = p;
            r.guessVelocity = v;
        }
        r.shown = p;
        if (!r.handle) {
            r.handle = adapter.createReplica(session, id, r.generation, p);
            if (r.handle && (r.player || !r.playerName.empty())) adapter.setPlayerName(r.handle, r.playerName, r.player);
            if (r.handle && r.hasWeapon) {  // 0.2.43: a replica made again (a world reload) starts from the last state
                adapter.presentWeapon(r.handle, r.weapon, true);
                r.weaponRebase = false;
            }
            if (r.handle && r.hasState) adapter.presentState(r.handle, r.state, true);  // 0.2.44: as it is now
            if (r.handle && r.hasPower) adapter.presentPower(r.handle, r.power, true);
            if (r.handle && r.aim) adapter.presentAim(r.handle, *r.aim);
        }
        while (r.handle && !r.pendingPowers.empty() && tick >= double(r.pendingPowers.front().first)) {
            r.hasPower = true;
            r.power = r.pendingPowers.front().second;
            r.pendingPowers.erase(r.pendingPowers.begin());
            adapter.presentPower(r.handle, r.power, false);
        }
        // With the body it belongs to; of several that are due only the newest matters.
        std::size_t due = 0;
        while (due < r.pendingAims.size() && tick >= double(r.pendingAims[due].first)) ++due;
        if (r.handle && due) {
            r.aim = r.pendingAims[due - 1].second;
            r.pendingAims.erase(r.pendingAims.begin(), r.pendingAims.begin() + std::ptrdiff_t(due));
            adapter.presentAim(r.handle, *r.aim);
        }
        // Dispatch on the same clock as the body. Discard old events after
        // a stall and keep a fresh one until a handle becomes available.
        if (r.pendingJumpTick && tick >= double(r.pendingJumpTick)) {
            if (tick - double(r.pendingJumpTick) > .4 * tickRate) r.pendingJumpTick = 0;
            else if (r.handle) {
                adapter.presentJump(r.handle, r.pendingJumpTick);
                r.pendingJumpTick = 0;
            }
        }
        if (r.handle) adapter.presentMoving(r.handle, p, v);
    }
    adapter.replicasPresented();
}
std::string Replicas::report(Id now, unsigned hz, double delayMs, double jitterMs, unsigned snaps) {
    if (!reportedAt) reportedAt = now;
    if (now < reportedAt + reportMs) return {};
    reportedAt = now;
    std::ostringstream o;
    bool any = false;
    auto r2 = [](double v) { return std::round(v * 100) / 100; };
    o << "{\"event\":\"replica_stats\",\"delay_ms\":" << std::lround(delayMs) << ",\"jitter_ms\":" << r2(jitterMs)
      << ",\"clock_snaps\":" << snaps << ",\"remotes\":[";
    for (auto &[id, r] : entities) {
        auto &c = r.counts;
        if (!c.frames) continue;
        o << (any ? "," : "") << "{\"entity\":" << id << ",\"frames\":" << c.frames
          << ",\"late_pct\":" << r2(100.0 * c.late / c.frames) << ",\"held_pct\":" << r2(100.0 * c.held / c.frames)
          << ",\"lead_ms\":" << std::lround(hz ? c.leadTicks / c.frames * 1000.0 / hz : 0)
          << ",\"moving_frames\":" << c.movingFrames
          << ",\"moving_late_pct\":" << r2(c.movingFrames ? 100.0 * c.movingLate / c.movingFrames : 0)
          << ",\"moving_held_pct\":" << r2(c.movingFrames ? 100.0 * c.movingHeld / c.movingFrames : 0)
          << ",\"moving_lead_ms\":" << std::lround(hz && c.movingFrames ? c.movingLeadTicks / c.movingFrames * 1000.0 / hz : 0)
          << ",\"teleports\":" << c.teleports << ",\"corrections\":" << c.corrections
          << ",\"correction_mean_m\":" << r2(c.corrections ? c.correctionM / c.corrections : 0)
          << ",\"correction_max_m\":" << r2(c.correctionMaxM);
        // Smooth sync F: the share drawn on the velocity curve, the mean and largest decaying error shown there, and
        // how far off the guessed velocity was when the next sample came.
        auto &q = r.smoothCounts;
        o << ",\"smooth_pct\":" << r2(100.0 * q.frames / c.frames) << ",\"error_mean_m\":" << r2(q.frames ? q.errorM / q.frames : 0)
          << ",\"error_max_m\":" << r2(q.errorMaxM) << ",\"velocity_error_mps\":" << r2(q.velocityChecks ? q.velocityError / q.velocityChecks : 0) << "}";
        any = true;
        c = {};
        q = {};
    }
    o << "]}\n";
    return any ? o.str() : std::string();
}
} // namespace sixm
