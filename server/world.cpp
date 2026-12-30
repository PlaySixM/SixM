#include "server/world.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
namespace sixm {
Grant World::reserve() { return {nextId++, nextId++, nextId++, 1}; }
void World::join(Grant g, std::optional<Pose> at) { markers.emplace(g.entity, Marker{g, at.value_or(spawn)}); }
void World::depart(Grant g) { markers.erase(g.entity); }
bool World::hold(Grant g) {
    auto it = markers.find(g.entity);
    if (it == markers.end() || it->second.grant.session != g.session) return false;
    auto &e = it->second;
    e.held = true;
    e.motion = {0, 0, e.pose.heading, 0};  // standing where it was until its player is back
    e.sampled = e.sampleBase = false;
    e.velocity = {};
    e.speedMps = 0;
    e.jumpHoldMs = 0;
    return true;
}
bool World::resume(Grant g, std::optional<Pose> at) {
    auto it = markers.find(g.entity);
    if (it == markers.end() || it->second.grant.session != g.session) return false;
    auto &e = it->second;
    e.held = false;
    e.grant = g;
    if (at && std::hypot(at->x - e.pose.x, at->y - e.pose.y, at->z - e.pose.z) > resumePlaceM) relocate(g, *at);
    else if (at) e.pose.heading = at->heading;
    return true;
}
bool World::relocate(Grant g, Pose to) {
    auto it = markers.find(g.entity);
    if (it == markers.end() || it->second.grant.session != g.session)
        return false;
    auto &e = it->second;
    e.pose = to;
    e.motion = {0, 0, to.heading, 0};  // the next intent moves it on from there
    e.speedMps = 0;
    e.relocatedTick = tick + 1;
    e.landUntilTick = tick + landS * hz;
    e.sampled = e.sampleBase = false;  // the next sample is measured from here
    e.velocity = {};
    e.jumpHoldMs = 0;
    return true;
}
bool World::intent(Grant sender, const Message &m, float limit) {
    auto it = markers.find(sender.entity);
    if (it == markers.end())
        return false;
    auto &e = it->second;
    if (m.kind != Kind::intent || sender.session != e.grant.session || m.session != sender.session ||
        m.entity != sender.entity || m.grant != e.grant.version || m.sequence <= e.sequence ||
        (e.sequence && m.stamp < e.stamp) || m.jump > 1 || !valid(m.motion, std::max(1.f, limit)))
        return false;
    if (m.jump == 1 && tick && (!e.lastJumpTick || tick - e.lastJumpTick >= hz))
        e.lastJumpTick = tick;
    e.motion = m.motion;
    e.sequence = m.sequence;
    e.stamp = m.stamp;
    e.lastInputTick = tick;
    // The client sends intents faster than some games render frames. An
    // intervening poll still carries actions and advances sequence, but it
    // must not erase a fresh sample or reset its movement envelope. Use
    // server ticks, never the sender's stamp, to bound this grace period.
    if (e.sampled && e.sampleBase && tick - e.sampleTick <= Id(std::ceil(sampleReckonS * float(hz))))
        return true;
    e.sampled = e.sampleBase = false;
    return true;
}
SampleVerdict World::sample(Grant sender, const Message &m, float limitMps, Id nowMs) {
    auto it = markers.find(sender.entity);
    if (it == markers.end())
        return SampleVerdict::refused;
    auto &e = it->second;
    if (m.kind != Kind::intent || !m.hasPlayerSample || sender.session != e.grant.session || m.session != sender.session ||
        m.entity != sender.entity || m.grant != e.grant.version || m.sequence <= e.sequence || (e.sequence && m.stamp < e.stamp) ||
        m.jump > 1 || !valid(m.playerSample) || !(limitMps > 0))
        return SampleVerdict::refused;
    if (m.jump == 1 && tick && (!e.lastJumpTick || tick - e.lastJumpTick >= hz))
        e.lastJumpTick = tick;
    // The envelope (see sampleSlackM): the client's time since the last sample, bounded by the server's clock.
    const std::int64_t stamp = std::int64_t(m.stamp), server = std::int64_t(nowMs), offset = stamp - server;
    Pose from = e.pose;
    float dt = .25f;
    std::int64_t clientTime = stamp;
    // Sync timing: how much later than this sender's best this sample arrived (its stamps against the server clock; the
    // offset follows the least delay seen, and gives way by half a millisecond a second so a slow client clock cannot
    // make every sample look late), and how often its samples come.
    std::int64_t lateMs = 0;
    if (e.timingKnown) {  // kept through intents and relocations: the sender's clock and pace do not change with them
        const double gapS = std::max(double(server - std::int64_t(e.sampleMs)) / 1000., 0.);
        e.timingOffset = std::max(double(offset), e.timingOffset - .5 * gapS);
        lateMs = std::clamp<std::int64_t>(std::int64_t(e.timingOffset - double(offset)), 0, sampleLateMaxMs);
        if (gapS > 1.) e.sampleEveryS = 0;  // a pause, not a pace
        else e.sampleEveryS = e.sampleEveryS > 0 ? e.sampleEveryS + (float(gapS) - e.sampleEveryS) * .25f : float(gapS);
    } else {
        e.timingOffset = double(offset);
        e.timingKnown = true;
        e.sampleEveryS = 0;
    }
    if (e.sampleBase) {
        from = e.samplePose;
        const auto elapsed = server - std::int64_t(e.sampleMs);
        if (double(offset) > e.clockOffset)  // the client's clock may run a little fast, its stamps not far ahead
            e.clockOffset += std::min(double(offset) - e.clockOffset, double(clockDrift) * double(std::max<std::int64_t>(elapsed, 0)));
        clientTime = std::min(stamp, server + std::int64_t(std::floor(e.clockOffset)) + stampLeewayMs);
        dt = std::clamp(float(clientTime - e.sampleTime) / 1000.f, 0.f, 1.f);
        e.sampleSlack = std::min(sampleSlackM, e.sampleSlack + sampleSlackMps * dt);
    } else {
        e.clockOffset = double(offset);
        e.sampleSlack = sampleSlackM;
    }
    Pose at = m.playerSample.pose;
    at.heading = std::remainder(at.heading, 360.f);
    const float dx = at.x - from.x, dy = at.y - from.y, dz = at.z - from.z, d = std::hypot(dx, dy, dz);
    const float allowed = limitMps * dt;
    auto verdict = SampleVerdict::accepted;
    Velocity v = m.playerSample.velocity;
    const Pose raw = m.playerSample.pose;
    const float rawStep = e.sampleBase ? std::hypot(raw.x - e.rawPose.x, raw.y - e.rawPose.y, raw.z - e.rawPose.z) : d;
    e.rawPose = raw;
    const bool jumped = rawStep > 2.f * (allowed + sampleSlackM) + jumpM;
    const bool landed = jumped && e.landUntilTick && tick <= e.landUntilTick && std::hypot(dx, dy) <= landM;
    if (jumped) e.jumpHoldMs = nowMs ? nowMs : 1;
    if (e.jumpHoldMs && nowMs - e.jumpHoldMs > jumpHoldMaxMs) e.jumpHoldMs = 0;  // no relocation came: follow again
    if (landed) {
        e.relocatedTick = tick + 1;  // viewers place it there too
        e.sampleSlack = 0;
    } else if (e.jumpHoldMs && d > allowed + sampleSlackM) {
        // A jump no movement explains (a teleport, a door, a respawn): held where it was, standing, until the client's
        // relocation (shared/relocation.hpp) takes it there. Chasing it at the speed limit would show the player flying
        // across the map to everyone meanwhile.
        at = from;
        v = {};
        verdict = SampleVerdict::clamped;
        ++e.samplesClamped;
    } else if (d > allowed + e.sampleSlack) {  // moved toward it by the envelope (faster than the limit: a car)
        const float k = (allowed + e.sampleSlack) / d;
        at.x = from.x + dx * k;
        at.y = from.y + dy * k;
        at.z = from.z + dz * k;
        e.sampleSlack = 0;
        verdict = SampleVerdict::clamped;
        ++e.samplesClamped;
    } else {
        e.sampleSlack -= std::max(0.f, d - allowed);
    }
    if (const float speed = std::hypot(v.x, v.y, v.z); speed > limitMps) {
        const float k = limitMps / speed;
        v = {v.x * k, v.y * k, v.z * k};
    }
    if (verdict == SampleVerdict::accepted) e.jumpHoldMs = 0;  // back within reach (it jumped back)
    e.pose = e.samplePose = at;
    e.velocity = v;
    e.motion = {0, 0, at.heading, 0};
    e.sequence = m.sequence;
    e.stamp = m.stamp;
    e.sampleTime = clientTime;
    e.sampleMs = nowMs;
    e.sampleAtMs = nowMs > Id(lateMs) ? nowMs - Id(lateMs) : nowMs;
    e.lastInputTick = e.sampleTick = tick;
    e.sampled = e.sampleBase = true;
    e.speedMps = std::hypot(v.x, v.y, v.z);
    return verdict;
}
Velocity World::velocityOf(const Marker &e) const {
    if (e.sampled && stepMs && e.sampleAtMs)  // moving for as long as step() carries it on (and the tick it stops on)
        return float(stepMs - std::min(stepMs, e.sampleAtMs)) / 1000.f <= reckonS(e) + 1.f / float(hz) ? e.velocity : Velocity{};
    if (e.sampled)
        return tick - e.sampleTick <= Id(std::ceil(sampleReckonS * float(hz))) + 1 ? e.velocity : Velocity{};
    if (!e.sequence || tick - e.lastInputTick > (hz + 3) / 4)
        return {};
    return {e.motion.dx * 10, e.motion.dy * 10, e.motion.dz * 10};
}
void World::pin(Marker &e, Pose at, Velocity v) {
    e.pose = e.samplePose = at;
    e.motion = {0, 0, at.heading, 0};
    if (e.sampled) {  // a sampled rider keeps reckoning with its car between samples
        e.velocity = v;
        e.sampleTick = tick;
        if (stepMs) e.sampleAtMs = stepMs;
    }
}
void World::step(Id nowMs) {
    ++tick;
    stepMs = nowMs;
    for (auto &[id, e] : markers) {
        if (e.sampled && nowMs && e.sampleAtMs) {
            // Where the sample puts the player at this tick's time: carried on for its real age, then held.
            const float age = float(nowMs - std::min(nowMs, e.sampleAtMs)) / 1000.f, limit = reckonS(e);
            const float ahead = std::min(age, limit);
            e.pose.x = e.samplePose.x + e.velocity.x * ahead;
            e.pose.y = e.samplePose.y + e.velocity.y * ahead;
            e.pose.z = e.samplePose.z + e.velocity.z * ahead;
            e.pose.heading = e.samplePose.heading;
            e.speedMps = age <= limit + 1.f / float(hz) ? std::hypot(e.velocity.x, e.velocity.y, e.velocity.z) : 0.f;
            continue;
        }
        if (e.sampled) {
            // Smooth sync B: at the last sample, carried on at its velocity for at most sampleReckonS (a sample taken
            // during the last tick is drawn where it was taken), then held.
            const float ahead = std::clamp(float(tick - e.sampleTick - 1) / float(hz), 0.f, sampleReckonS);
            e.pose.x = e.samplePose.x + e.velocity.x * ahead;
            e.pose.y = e.samplePose.y + e.velocity.y * ahead;
            e.pose.z = e.samplePose.z + e.velocity.z * ahead;
            e.pose.heading = e.samplePose.heading;
            const bool fresh = float(tick - e.sampleTick) / float(hz) <= sampleReckonS + 1.f / float(hz);
            e.speedMps = fresh ? std::hypot(e.velocity.x, e.velocity.y, e.velocity.z) : 0.f;
            continue;
        }
        e.speedMps = 0;
        if (!e.sequence || tick - e.lastInputTick > (hz + 3) / 4)
            continue;
        const auto before = e.pose;
        e.pose.x += e.motion.dx * 10 / hz;
        e.pose.y += e.motion.dy * 10 / hz;
        e.pose.z += e.motion.dz * 10 / hz;
        e.pose.heading = e.motion.heading;
        e.speedMps = hz * std::hypot(e.pose.x - before.x, e.pose.y - before.y, e.pose.z - before.z);
    }
}
bool World::following(Grant viewer, const View &view) const {
    if (!view.focus || view.focus == viewer.entity) return false;
    const auto f = markers.find(view.focus);
    if (f == markers.end()) return false;
    const auto self = markers.find(viewer.entity);
    return f->second.instance == (self == markers.end() ? std::string() : self->second.instance);
}
Pose World::interestOrigin(Grant viewer, const View &view) const {
    if (following(viewer, view)) return markers.at(view.focus).pose;
    const auto self = markers.find(viewer.entity);
    return self == markers.end() ? spawn : self->second.pose;
}
std::vector<Message> World::observe(Grant viewer, View &view, bool snapshots, size_t fullRateSlots, const std::set<Id> *riders,
                                   const ObserveOptions *options) const {
    std::vector<Message> out;
    auto emit = [&](Kind k, Id entity, Id gen, Pose pose = {}) {
        Message m{k};
        m.session = viewer.session;
        m.entity = entity;
        m.generation = gen;
        m.tick = tick;
        m.position = pose;
        out.push_back(m);
    };
    auto self = markers.find(viewer.entity);
    const Pose origin = interestOrigin(viewer, view);
    for (auto it = view.visible.begin(); it != view.visible.end();) {
        if (!markers.contains(it->first)) {
            emit(Kind::destroy, it->first, it->second);
            it = view.visible.erase(it);
        } else
            ++it;
    }
    // 0.2.41.1: between snapshots, the nearest `fullRateSlots` others in view (ties included) get a pose too.
    float fullRate = -1;
    if (!snapshots && fullRateSlots) {
        std::vector<float> near;
        for (const auto &[id, e] : markers)
            if (id != viewer.entity && view.visible.contains(id))
                near.push_back(std::hypot(e.pose.x - origin.x, e.pose.y - origin.y, e.pose.z - origin.z));
        if (near.size() <= fullRateSlots)
            fullRate = std::numeric_limits<float>::infinity();
        else {
            std::nth_element(near.begin(), near.begin() + std::ptrdiff_t(fullRateSlots - 1), near.end());
            fullRate = near[fullRateSlots - 1];
        }
    }
    const float enterM = options ? options->enterM : 50.f, leaveM = options ? options->leaveM : 60.f;
    auto sameInstanceOf = [&](const Marker &e) {
        return self == markers.end() ? e.instance.empty() : e.instance == self->second.instance;
    };
    // A shooter that retained us as we moved apart can still see us after we
    // lost its slot. Allow a checked, recent aim to restore reciprocal visibility
    // within the same outer radius. Spectators keep their focus's normal range.
    const bool reciprocal = options && self != markers.end() && !following(viewer, view);
    auto mayEnter = [&](const Marker &e, float distance) {
        return distance <= enterM || (reciprocal && distance <= leaveM && options->threatenedBy(e, viewer.entity));
    };
    // Under pressure, protect crew and active threats first.
    std::set<Id> wanted;
    const bool capped = options && options->maxOthers < markers.size();
    if (capped) {
        std::vector<std::pair<float, Id>> near;
        for (const auto &[id, e] : markers) {
            if (id == viewer.entity || !sameInstanceOf(e)) continue;
            const bool kept = riders && riders->contains(id);
            const float distance = kept ? 0.f : std::hypot(e.pose.x - origin.x, e.pose.y - origin.y, e.pose.z - origin.z);
            const bool present = view.visible.contains(id);
            if (present ? distance <= leaveM : mayEnter(e, distance)) {
                // Hysteresis at the last slot avoids rebuilding both replicas on centimetre-scale jitter.
                const bool crew = kept && options->coRiders && options->coRiders->contains(id);
                const float rank = crew || id == view.focus ? -3.f :
                                   options->threatenedBy(e, viewer.entity) ? -2.f :
                                   kept ? -1.f : distance + (present ? 0.f : 2.f);
                near.push_back({rank, id});
            }
        }
        std::sort(near.begin(), near.end());
        for (size_t i = 0; i < near.size() && i < options->maxOthers; ++i) wanted.insert(near[i].second);
    }
    // With options (smooth sync D) every leave goes before any enter, so a viewer at its cap (31 others) never holds 32
    // for a moment (a 0.2.43 client refuses a 33rd replica); without, one pass as before.
    for (int pass = options ? 0 : 1; pass < 2; ++pass)
    for (const auto &[id, e] : markers) {
        // The viewer's own entity is always in scope, also while it spectates someone far away.
        const bool kept = id == viewer.entity || (riders && riders->contains(id));
        const float distance = kept ? 0.f : std::hypot(e.pose.x - origin.x, e.pose.y - origin.y, e.pose.z - origin.z);
        auto it = view.visible.find(id);
        const bool relocated = e.relocatedTick && tick + 1 - e.relocatedTick <= relocationTicks();
        const bool sameInstance = sameInstanceOf(e);
        const bool room = !capped || id == viewer.entity || wanted.contains(id);
        const bool leaving = it != view.visible.end() && (!sameInstance || distance > leaveM || !room);
        if (pass == 0) {  // leaves only
            if (leaving) {
                emit(Kind::leaveScope, id, it->second);
                view.visible.erase(it);
            }
            continue;
        }
        if (it == view.visible.end()) {
            if (sameInstance && room && mayEnter(e, distance)) {
                auto gen = ++view.nextGeneration;
                view.visible[id] = gen;
                emit(Kind::enter, id, gen, e.pose);
            }
        } else if (leaving) {
            emit(Kind::leaveScope, id, it->second);
            view.visible.erase(it);
        } else if (options && options->chosen ? options->chosen->contains(id) :
                   snapshots || (fullRateSlots && (id == viewer.entity || id == view.focus || distance <= fullRate))) {
            emit(Kind::pose, id, it->second, e.pose);
            if (relocated) out.back().teleport = 1;  // replicas clear their samples: placed there, no walk across
        }
    }
    return out;
}
} // namespace sixm
