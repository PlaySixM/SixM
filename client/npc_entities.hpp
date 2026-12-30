#pragma once
// Shared pedestrians (0.2.43), client network side: the NPC
// entities the server sends (enter + tag 13, pose, leaveScope, destroy; tag 14 / own for the ones this game runs), kept
// in the server frame. client/main.cpp writes them into the game channel (shared/world_entities_channel.hpp) and sends the
// owned ones' samples (ownedSamples) from the game's report; a headless client (--population 1) walks its owned
// pedestrians itself so tests can run without a game.
#include "protocol/codec.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <map>
#include <string>
#include <vector>

namespace sixm {

/// 0.2.43 smooth replicas: a server person's velocity from its recent poses (the server sends none for people). Its
/// owner samples it every 100 ms; the server relays each on its next tick, so two poses were 1, 2 or 3 ticks apart for the
/// same 100 ms of walking and the velocity of the last pair was 2x, 1x or 0.67x the real one, at random: every viewer's
/// copy changed gait and lead at every sample. Now the slope spans at least windowS of ticks (the tick error is a sixth).
struct NpcPoseWindow {
    static constexpr float windowS = .25f;   ///< the slope spans at least this much (else the oldest pose kept)
    static constexpr float keepS = 1.f;      ///< poses older than this are dropped
    static constexpr float maxGapS = 1.5f;   ///< a longer silence starts again (velocity 0 until the next pose)
    static constexpr float maxSpeed = 15.f;  ///< m/s: faster is a correction, not a walk (starts again)
    static constexpr std::size_t capacity = 8;
    struct At {
        Id tick{};
        Pose pose{};
    };
    std::array<At, capacity> at{};
    std::size_t count{};

    void reset() { count = 0; }
    /// The pose of server tick `tick` (`hz` ticks a second); returns the velocity (server frame, m/s) to present it with.
    Velocity push(Pose p, Id tick, unsigned hz) {
        const float perTick = 1.f / float(hz ? hz : 20);
        if (count && (tick <= at[count - 1].tick || float(tick - at[count - 1].tick) * perTick > maxGapS)) count = 0;
        std::size_t drop = 0;
        while (drop < count && float(tick - at[drop].tick) * perTick > keepS) ++drop;
        if (count == capacity && drop == 0) drop = 1;
        if (drop) {
            for (std::size_t i = drop; i < count; ++i) at[i - drop] = at[i];
            count -= drop;
        }
        Velocity v{};
        if (count) {
            std::size_t base = 0;  // the newest pose at least windowS back, else the oldest
            for (std::size_t i = count; i-- > 0;)
                if (float(tick - at[i].tick) * perTick >= windowS) { base = i; break; }
            const float dt = float(tick - at[base].tick) * perTick;
            v = {(p.x - at[base].pose.x) / dt, (p.y - at[base].pose.y) / dt, (p.z - at[base].pose.z) / dt};
            if (!(std::hypot(v.x, v.y, v.z) <= maxSpeed)) v = {}, count = 0;
        }
        at[count++] = {tick, p};
        return v;
    }
};

class NpcEntities {
  public:
    struct Npc {
        bool thrown{}, carried{};        ///< headless only: launch(), carry()
        float floor{};
        Id entity{}, generation{};       ///< wire id and this viewer's generation
        std::uint8_t kind{};
        std::uint64_t model{};
        std::uint32_t look{}, spawnGeneration{};
        bool owner{};
        std::uint8_t intent{};
        Id grant{};
        Id retiredGrant{};  ///< Last revoked grant, scoped to this visibility generation.
        std::uint8_t behaviour{}, state{};  ///< tag 18 (0.2.43 police and sites)
        std::uint32_t arg{};
        Id link{}, target{};
        Pose pose{};                     ///< server frame, heading degrees (clockwise, as players)
        float vx{}, vy{}, vz{};          ///< server frame m/s (estimated from poses; the owner's own when it runs it)
        Id tick{}, receivedMs{};
        std::uint64_t poses{};
        // 0.2.43 cars (trafficCapability): tag 15 dress, tag 14 drive intent, tag 5 attitude and velocity.
        bool vehicle{};
        std::uint64_t driverModel{};
        std::uint32_t driverOutfit{};
        std::string paint;               ///< canonical vehicle look ("": the game's own)
        float cruise{};
        std::uint32_t style{};
        float pitch{}, roll{};
        bool serverVelocity{};           ///< vx/vy/vz came from tag 5 (not estimated)
        bool scripted{};                 ///< a script's car (tag 27)
        DriveOrder order{};              ///< ...what its driver does, for the game that runs it
        bool wreckSent{};                ///< this game said it is a wreck (once)
        bool jacked{};                   ///< carUpdate carJacked: its driver was pulled out and flees
        bool mayReportPaint() const {
            return vehicle && (owner || (kind == entityParkedVehicle && paint.empty()));
        }
        bool lookSent{};                 ///< this game reported the paint it read (once)
        NpcPoseWindow window;            ///< 0.2.43 smooth replicas: a person's recent poses (its velocity)
    };

    explicit NpcEntities(unsigned hz) : hz_(hz ? hz : 20) {}

    /// Whether `m` is an NPC record (the session passes it here instead of the player replicas).
    bool handles(const Message &m) const {
        if (m.kind == Kind::own || m.kind == Kind::carUpdate) return true;
        if (m.kind == Kind::enter) return m.hasIdentity;
        if (m.kind == Kind::pose || m.kind == Kind::leaveScope || m.kind == Kind::destroy) return npcs_.count(m.entity) != 0;
        return false;
    }

    /// `poseMs`: the client time a pose record is for (RenderClock::poseTime); 0: its arrival, as before.
    void apply(const Message &m, Id nowMs, Id poseMs = 0) {
        switch (m.kind) {
        case Kind::enter: {
            auto &n = npcs_[m.entity];
            n = {};
            n.entity = m.entity;
            n.generation = m.generation;
            n.kind = m.identity.kind;
            n.model = m.identity.model;
            n.look = m.identity.look;
            n.spawnGeneration = m.identity.generation;
            n.pose = m.position;
            n.tick = m.tick;
            n.receivedMs = nowMs;
            n.window.push(m.position, m.tick, hz_);
            vehicleFields(n, m);
            driveOrder(n, m);
            if (m.hasOwnership && m.ownership.role == 1)
                n.owner = true, n.grant = m.ownership.grant, n.intent = m.ownership.intent, n.cruise = m.ownership.cruise,
                n.style = m.ownership.style;
            behaviour(n, m);
            ++changes;
            log("npc", n);
            break;
        }
        case Kind::own: {
            auto it = npcs_.find(m.entity);
            if (it == npcs_.end() || it->second.generation != m.generation || !m.hasOwnership) break;
            auto &n = it->second;
            const auto grant = m.ownership.grant;
            if (!grant || grant <= n.retiredGrant || grant < n.grant) break;
            const bool sameLease = n.owner && m.ownership.role == 1 && n.grant == grant;
            if (m.ownership.role == 0) n.retiredGrant = grant;
            if (!sameLease) {
                n.window = {};
                n.tick = std::max(n.tick, m.tick);
                n.lookSent = false;
                ++ownChanges;
            }
            // This game stops running it: the record holds its own last sample (ownSample), a moment old, and is led
            // from now until the new owner's first pose. The stamp was left from before this game ran it, so the copy
            // was put a full lead ahead in one frame and stood there (6 m at 50 km/h).
            if (n.owner && m.ownership.role == 0) n.receivedMs = nowMs;
            n.owner = m.ownership.role == 1;
            n.grant = n.owner ? m.ownership.grant : 0;
            n.intent = m.ownership.intent;
            n.cruise = m.ownership.cruise;
            n.style = m.ownership.style;
            driveOrder(n, m);
            if (m.hasIdentity) n.model = m.identity.model, n.look = m.identity.look;
            if (m.hasDress) n.driverModel = m.dress.driverModel, n.driverOutfit = m.dress.driverOutfit, n.paint = m.dress.look;
            behaviour(n, m);
            ++changes;
            log("npc_role", n);
            if (m.hasHandover && n.owner && !sameLease) {  // shared world v1: promote once, never replay a handover
                const auto &h = m.handover;
                n.pose.x = h.x, n.pose.y = h.y, n.pose.z = h.z, n.pose.heading = h.heading;
                n.vx = h.vx, n.vy = h.vy, n.vz = h.vz;
                n.receivedMs = nowMs;
                ++handovers;
                std::cout << "{\"event\":\"npc_handover\",\"entity\":" << n.entity << ",\"x\":" << h.x << ",\"y\":" << h.y
                          << ",\"vx\":" << h.vx << ",\"vy\":" << h.vy << "}\n";
            }
            break;
        }
        case Kind::carUpdate: {  // 0.2.43 cars: the paint the first owner read, the jacked state
            auto it = npcs_.find(m.entity);
            if (it == npcs_.end() || it->second.generation != m.generation || !it->second.vehicle) break;
            auto &n = it->second;
            if (!m.text.empty()) n.paint = m.text;
            n.jacked = (m.status & carJacked) != 0;
            ++changes;
            std::cout << "{\"event\":\"car_update\",\"entity\":" << n.entity << ",\"paint\":\"" << n.paint << "\",\"jacked\":"
                      << (n.jacked ? "true" : "false") << "}\n";
            break;
        }
        case Kind::pose: {
            auto it = npcs_.find(m.entity);
            if (it == npcs_.end() || it->second.generation != m.generation) break;
            if (m.tick < it->second.tick) break;
            if (m.hasBehaviour && behaviour(it->second, m)) log("npc_state", it->second);
            if (it->second.owner) break;
            auto &n = it->second;
            if (n.vehicle && m.hasVehicle) {  // a car: the owner's velocity and attitude as sent
                n.vx = m.vehicle.motion.vx, n.vy = m.vehicle.motion.vy, n.vz = m.vehicle.motion.vz;
                n.pitch = m.vehicle.motion.pitch, n.roll = m.vehicle.motion.roll;
                n.serverVelocity = true;
                n.tick = std::max(n.tick, m.tick);
            } else if (m.tick > n.tick) {
                const auto v = n.window.push(m.position, m.tick, hz_);  // 0.2.43 smooth replicas (NpcPoseWindow)
                n.vx = v.x, n.vy = v.y, n.vz = v.z;
                n.tick = m.tick;
            }
            n.pose = m.position;
            n.receivedMs = poseMs && poseMs <= nowMs ? poseMs : nowMs;
            ++n.poses;
            break;
        }
        case Kind::leaveScope:
        case Kind::destroy: {
            auto it = npcs_.find(m.entity);
            if (it == npcs_.end() || it->second.generation != m.generation) break;
            if (m.kind == Kind::destroy)
                std::cout << "{\"event\":\"npc_destroyed\",\"entity\":" << m.entity << ",\"state\":" << int(it->second.state)
                          << ",\"ms\":" << nowMs << "}\n";
            // 0.2.43 no dead zone: a person or car the server takes off this screen within nearM of the player (never meant
            // to happen; the server's own line npc_near_release says why).
            if (haveViewer_) {
                const float d = std::hypot(it->second.pose.x - viewer_.x, it->second.pose.y - viewer_.y, it->second.pose.z - viewer_.z);
                if (std::isfinite(d) && d <= nearM) {
                    ++nearReleases;
                    std::cout << "{\"event\":\"npc_near_release\",\"entity\":" << m.entity << ",\"car\":" << (it->second.vehicle ? "true" : "false")
                              << ",\"record\":\"" << (m.kind == Kind::destroy ? "destroy" : "leave_scope") << "\",\"distance_m\":" << std::round(d)
                              << ",\"owner\":" << (it->second.owner ? "true" : "false") << "}\n";
                }
            }
            npcs_.erase(it);
            ++changes;
            break;
        }
        default:
            break;
        }
    }

    const std::map<Id, Npc> &all() const { return npcs_; }

    /// 0.2.43 no dead zone: where the local player is (server frame), for the near-release line and the census.
    void setViewer(const Pose &p) { viewer_ = p, haveViewer_ = true; }
    static constexpr float nearM = 80.f;
    std::uint64_t nearReleases{};
    /// Every censusEveryMs: the server's people and cars this game has, within 0-40, 40-80 and 80+ m of the player.
    void census(Id nowMs) {
        if (!haveViewer_ || nowMs < censusAt_) return;
        censusAt_ = nowMs + censusEveryMs;
        unsigned peds[3] = {}, cars[3] = {}, owned = 0;
        for (const auto &[id, n] : npcs_) {
            const float d = std::hypot(n.pose.x - viewer_.x, n.pose.y - viewer_.y, n.pose.z - viewer_.z);
            if (!std::isfinite(d)) continue;
            ++(n.vehicle ? cars : peds)[d < 40.f ? 0 : d < 80.f ? 1 : 2];
            owned += n.owner;
        }
        std::cout << "{\"event\":\"population_census\",\"peds_0_40\":" << peds[0] << ",\"peds_40_80\":" << peds[1] << ",\"peds_80\":" << peds[2]
                  << ",\"cars_0_40\":" << cars[0] << ",\"cars_40_80\":" << cars[1] << ",\"cars_80\":" << cars[2] << ",\"owned\":" << owned
                  << ",\"near_releases\":" << nearReleases << "}\n";
    }
    static constexpr Id censusEveryMs = 10000;
    std::map<Id, Npc> &mutableAll() { return npcs_; }

    /// The owner's own sample for an entity it runs (from the game's report, already in the server frame).
    bool ownSample(const OwnedSample &s) {
        auto it = npcs_.find(s.entity);
        if (it == npcs_.end() || !it->second.owner || it->second.grant != s.grant) return false;
        auto &n = it->second;
        n.pose.x = s.x, n.pose.y = s.y, n.pose.z = s.z, n.pose.heading = s.heading;
        n.vx = s.vx, n.vy = s.vy, n.vz = s.vz;
        n.pitch = s.pitch, n.roll = s.roll;
        return true;
    }

    /// Headless, super strength (client/headless_moves.hpp): a body this client runs flies off, or stands over a player's head.
    bool launch(Id entity, float vx, float vy, float vz) {
        auto it = npcs_.find(entity);
        if (it == npcs_.end() || !it->second.owner) return false;
        auto &n = it->second;
        if (!n.thrown && !n.carried) n.floor = n.pose.z;
        n.carried = false;
        n.thrown = true;
        n.vx = vx, n.vy = vy, n.vz = vz;
        return true;
    }
    void carry(Id entity, Pose at) {
        auto it = npcs_.find(entity);
        if (it == npcs_.end() || !it->second.owner) return;
        auto &n = it->second;
        if (!n.carried && !n.thrown) n.floor = n.pose.z;
        n.carried = true;
        n.pose = at;
    }

    /// Headless (--traffic 1, no game): every owned NPC car with drive_wander drives at its cruise speed along its
    /// heading; parked cars and cars a player entered stand. Returns the samples to send now (call at 10 Hz).
    std::vector<OwnedSample> drive(float dtSeconds) {
        std::vector<OwnedSample> out;
        for (auto &[id, n] : npcs_) {
            if (!n.owner || !n.vehicle || out.size() >= maxOwnedSamples) continue;
            if (n.thrown || n.carried) { out.push_back(fly(n, dtSeconds)); continue; }
            float speed = n.intent == intentDriveWander ? n.cruise : 0.f;
            if (n.intent == intentDriveOrder && n.order.order != DriveOrder::stop) {
                speed = n.order.speed;
                if (n.order.order == DriveOrder::to) {  // straight there
                    const float dx = n.order.x - n.pose.x, dy = n.order.y - n.pose.y, d = std::hypot(dx, dy);
                    if (d > .5f) n.pose.heading = std::fmod(std::atan2(dx, dy) * 180.f / 3.14159265f + 360.f, 360.f);
                    speed = std::min(speed, d / std::max(dtSeconds, .001f));
                }
            }
            const float a = n.pose.heading * 3.14159265f / 180.f;
            n.vx = speed * std::sin(a);
            n.vy = speed * std::cos(a);
            n.vz = 0;
            n.pose.x += n.vx * dtSeconds;
            n.pose.y += n.vy * dtSeconds;
            OwnedSample s{n.entity, n.grant, n.pose.x, n.pose.y, n.pose.z, n.pose.heading, n.vx, n.vy, n.vz};
            s.pitch = 1.5f;  // a constant tilt, so tests see attitude cross the wire
            out.push_back(s);
        }
        return out;
    }
    /// Headless (no game): the paint "read" from each owned car without one, once (tests: one look per client, so the
    /// first report visibly wins).
    std::vector<std::pair<Id, std::string>> readLooks(Id self) {
        std::vector<std::pair<Id, std::string>> out;
        for (auto &[id, n] : npcs_)
            if (n.owner && n.vehicle && n.paint.empty() && !n.lookSent) {
                n.lookSent = true;
                char look[32];
                std::snprintf(look, sizeof look, "FDB508CB:%08X", unsigned(self & 0xFFFFFFFFu));
                out.push_back({n.entity, look});
            }
        return out;
    }

    /// Headless (--population 1, no game): every owned pedestrian walks 1.2 m/s along its heading; returns the samples
    /// to send now (call at 5 Hz).
    std::vector<OwnedSample> walk(float dtSeconds) {
        std::vector<OwnedSample> out;
        for (auto &[id, n] : npcs_) {
            if (!n.owner || n.vehicle || out.size() >= maxOwnedSamples) continue;
            if (n.thrown || n.carried) { out.push_back(fly(n, dtSeconds)); continue; }
            // Shared world v1: a body and an adopted clerk stand (the clerk is reported where it is).
            const bool still = n.kind == entityAdoptedPed || n.state == 4 || n.state == 5;
            const float a = n.pose.heading * 3.14159265f / 180.f;
            n.vx = still ? 0.f : 1.2f * std::sin(a);
            n.vy = still ? 0.f : 1.2f * std::cos(a);
            n.vz = 0;
            n.pose.x += n.vx * dtSeconds;
            n.pose.y += n.vy * dtSeconds;
            out.push_back({n.entity, n.grant, n.pose.x, n.pose.y, n.pose.z, n.pose.heading, n.vx, n.vy, n.vz});
        }
        return out;
    }

    /// One line per entity known now (tests compare these between clients).
    void summary() const {
        for (const auto &[id, n] : npcs_) {
            if (n.vehicle) {
                std::cout << "{\"event\":\"car_final\",\"entity\":" << n.entity << ",\"kind\":" << int(n.kind) << ",\"model\":\""
                          << hex(n.model) << "\",\"paint\":\"" << n.paint << "\",\"driver\":\"" << hex(n.driverModel)
                          << "\",\"outfit\":" << n.driverOutfit << ",\"role\":\"" << (n.owner ? "owner" : "replica")
                          << "\",\"intent\":" << int(n.intent) << ",\"scripted\":" << (n.scripted ? "true" : "false") << ",\"order\":" << int(n.order.order) << ",\"jacked\":" << (n.jacked ? "true" : "false") << ",\"poses\":" << n.poses << ",\"pitch\":" << n.pitch
                          << ",\"x\":" << n.pose.x << ",\"y\":" << n.pose.y << "}\n";
                continue;
            }
            std::cout << "{\"event\":\"npc_final\",\"entity\":" << n.entity << ",\"model\":\"" << hex(n.model) << "\",\"look\":" << n.look
                      << ",\"role\":\"" << (n.owner ? "owner" : "replica") << "\",\"kind\":" << int(n.kind) << ",\"state\":" << int(n.state)
                      << ",\"poses\":" << n.poses << ",\"x\":" << n.pose.x
                      << ",\"y\":" << n.pose.y << "}\n";
        }
    }

    std::uint64_t changes{}, ownChanges{}, samplesSent{}, handovers{};

  private:
    static OwnedSample fly(Npc &n, float dt) {
        if (n.carried) n.vx = n.vy = n.vz = 0;
        if (n.thrown) {
            n.pose.x += n.vx * dt, n.pose.y += n.vy * dt, n.pose.z += n.vz * dt - 4.9f * dt * dt;
            n.vz -= 9.8f * dt;
            if (n.pose.z <= n.floor && n.vz < 0) n.pose.z = n.floor, n.vx = n.vy = n.vz = 0, n.thrown = false, n.cruise = 0;
        }
        return {n.entity, n.grant, n.pose.x, n.pose.y, n.pose.z, n.pose.heading, n.vx, n.vy, n.vz};
    }
    /// Tag 18; true when the state changed.
    static bool behaviour(Npc &n, const Message &m) {
        if (!m.hasBehaviour) return false;
        const bool changed = n.state != m.behaviour.state;
        n.behaviour = m.behaviour.behaviour, n.state = m.behaviour.state, n.arg = m.behaviour.arg;
        n.link = m.behaviour.link, n.target = m.behaviour.target;
        return changed;
    }
    /// Tag 27: what a script's driver does now.
    static void driveOrder(Npc &n, const Message &m) {
        if (!m.hasDriveOrder) return;
        n.scripted = true;
        n.order = m.driveOrder;
        std::cout << "{\"event\":\"drive_order\",\"entity\":" << n.entity << ",\"order\":" << int(n.order.order) << ",\"style\":" << int(n.order.style)
                  << ",\"speed\":" << n.order.speed << ",\"x\":" << n.order.x << ",\"y\":" << n.order.y << "}\n";
    }
    static void vehicleFields(Npc &n, const Message &m) {
        n.vehicle = m.identity.kind == entityNpcVehicle || m.identity.kind == entityParkedVehicle;
        if (!n.vehicle) return;
        if (m.hasDress) n.driverModel = m.dress.driverModel, n.driverOutfit = m.dress.driverOutfit, n.paint = m.dress.look;
        if (m.hasVehicle) {
            n.vx = m.vehicle.motion.vx, n.vy = m.vehicle.motion.vy, n.vz = m.vehicle.motion.vz;
            n.pitch = m.vehicle.motion.pitch, n.roll = m.vehicle.motion.roll;
            n.serverVelocity = true;
        }
    }
    static std::string hex(std::uint64_t v) {
        static const char *d = "0123456789ABCDEF";
        std::string s(16, '0');
        for (int i = 15; i >= 0; --i, v >>= 4) s[std::size_t(i)] = d[v & 15];
        return s;
    }
    static void log(const char *event, const Npc &n) {
        std::cout << "{\"event\":\"" << event << "\",\"entity\":" << n.entity << ",\"model\":\"" << hex(n.model) << "\",\"look\":" << n.look
                  << ",\"role\":\"" << (n.owner ? "owner" : "replica") << "\",\"grant\":" << n.grant << ",\"kind\":" << int(n.kind)
                  << ",\"behaviour\":" << int(n.behaviour) << ",\"state\":" << int(n.state) << ",\"target\":" << n.target << "}\n";
    }
    unsigned hz_;
    std::map<Id, Npc> npcs_;
    Pose viewer_{};
    bool haveViewer_{};
    Id censusAt_{};
};

/// Review fix 1 (wanted players saw almost no police): the order the client writes NPC pedestrians into the game's channel
/// (64 entries, shared/world_entities_channel.hpp). The ones this game runs first, then police officers, then robbery
/// clerks' copies, then the other pedestrians nearest `viewer` first (id order without a viewer). Before, the list was cut
/// in id order, and police are the server's newest ids. Cars are left out (they travel in SixMWorldVehiclesV1).
inline std::vector<const NpcEntities::Npc *> pedestrianOrder(const NpcEntities &npcs, const Pose *viewer, std::size_t limit) {
    struct Item { unsigned rank; float d; const NpcEntities::Npc *n; };
    std::vector<Item> items;
    for (const auto &[id, n] : npcs.all()) {
        if (n.vehicle) continue;
        const unsigned rank = n.owner ? 0 : n.kind == entityPolicePed ? 1 : n.kind == entityAdoptedPed ? 2 : 3;
        float d = 0.f;
        if (viewer) {
            d = std::hypot(n.pose.x - viewer->x, n.pose.y - viewer->y, n.pose.z - viewer->z);
            if (!std::isfinite(d)) d = 1e9f;
        }
        items.push_back({rank, d, &n});
    }
    std::stable_sort(items.begin(), items.end(), [](const Item &a, const Item &b) { return a.rank != b.rank ? a.rank < b.rank : a.d < b.d; });
    std::vector<const NpcEntities::Npc *> out;
    for (const auto &i : items) {
        if (out.size() >= limit) break;
        out.push_back(i.n);
    }
    return out;
}

}  // namespace sixm
