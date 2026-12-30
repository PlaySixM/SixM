#pragma once
// Shared pedestrians (0.2.43): the client side of the two game channels (shared/world_entities_channel.hpp). The client
// creates both mappings; on every pass it writes the NPC entities it knows (client/npc_entities.hpp, server frame) in the
// game's native frame, and at 10 Hz it reads the game's report of the ones it runs and turns it back into ownedSamples.
// Windows only (the game module's channels).
#include "adapters/larp/observation_channel.hpp"
#include "adapters/larp/remote_placement.hpp"
#include "client/npc_combat.hpp"
#include "client/npc_entities.hpp"
#include "shared/npc_combat_channel.hpp"
#include "shared/world_entities_channel.hpp"
#include "shared/world_vehicles_channel.hpp"
#include <algorithm>
#include <numbers>
#include <optional>

namespace sixm {

class NpcChannel {
  public:
    /// `calibration`: the C007 profile the live adapter uses (--remote-config); empty: the native frame is the server's.
    /// `spots`: the server granted spotCapability (only then does the game's scout find a channel to write to).
    NpcChannel(DWORD pid, const std::string &calibration, bool spots = false) : pid_(pid) {
        if (!calibration.empty()) placement_ = larp::PlacementConfig::load(calibration);
        if (!entities_.openReceiver(pid) || !report_.openReceiver(pid))
            throw std::runtime_error("cannot create the shared pedestrian channels");
        // 0.2.43 fix: the game's spot scout writes here (best effort: without it the server learns from players and NPCs).
        spotsOpen_ = spots && spots_.openReceiver(pid);
        // Shared world v1 (shared/npc_combat_channel.hpp): an older game module never opens them.
        combatOpen_ = combat_.openReceiver(pid) && events_.openReceiver(pid);
        std::cout << "{\"event\":\"npc_channel\",\"pid\":" << pid << ",\"combat\":" << (combatOpen_ ? "true" : "false") << "}\n";
    }

    /// Shared world v1, every pass: what the server granted, forwarded hits and the crew view, for the game.
    void publishCombat(const NpcCombatClient &c, std::uint64_t epoch) {
        if (!combatOpen_) return;
        c.fill(combatRecord_, epoch, qpcUs());
        (void)combat_.transfer(combatRecord_, true);
    }
    /// Shared world v1: the game's new events as npc-* commands (positions turned into the server frame).
    std::vector<std::string> takeEvents(NpcCombatClient &c, std::uint64_t nowMs) {
        std::vector<std::string> out;
        if (!combatOpen_ || !events_.transfer(eventsRecord_, false)) return out;
        forNewEvents(eventsRecord_, eventsRun_, eventsSeen_, [&](const NpcEventV1 &e) {
            OwnedEntityReportV1 g{};
            g.x = e.x, g.y = e.y, g.z = e.z, g.heading = e.heading;
            OwnedSample s{};
            fromNative(g, s);
            if (!(std::isfinite(s.x) && std::isfinite(s.y) && std::isfinite(s.z) && std::isfinite(s.heading))) return;
            if (auto line = c.event(e, s.x, s.y, s.z, s.heading, nowMs); !line.empty()) out.push_back(std::move(line));
        });
        return out;
    }

    /// Every pass: what the game shows and runs now. `suppress`: the game shows only these pedestrians. `police`: the
    /// server runs police of its own (policeCapability, review fix 6). `viewer` (server frame): the local player, for the
    /// order of the plain pedestrians when there are more than the channel holds (pedestrianOrder: owned and police first).
    void publish(const NpcEntities &npcs, std::uint64_t epoch, bool suppress, Id nowMs, bool police = false, const Pose *viewer = nullptr) {
        auto &r = record_;
        r = {};
        r.epoch = epoch;
        r.suppressPeds = suppress ? 1 : 0;
        r.serverPolice = suppress && police ? 1 : 0;
        const std::uint64_t nowUs = qpcUs();
        r.writtenUs = nowUs;
        for (const auto *np : pedestrianOrder(npcs, viewer, WorldEntitiesV1::capacity)) {  // cars go to CarChannel
            const auto &n = *np;
            auto &e = r.entries[r.count++];
            e.entity = n.entity;
            e.generation = n.spawnGeneration;
            e.kind = n.kind;
            e.role = n.owner ? WorldEntityV1::roleOwner : WorldEntityV1::roleReplica;
            // 0.2.48: a copy says what the person is there for when that is more than strolling (a clerk, a guard, a site's
            // people): never one of the street, whoever runs it (AmbientPressure::background). Copies get no task from it.
            e.intent = n.owner ? n.intent : n.behaviour == WorldEntityV1::intentWander ? std::uint8_t{} : n.behaviour;
            e.state = n.state;
            e.arg = n.arg;
            e.link = std::uint32_t(n.link);
            e.model = n.model;
            e.look = n.look;
            e.grant = n.owner ? n.grant : 0;
            toNative(n, e);
            const Id ageMs = nowMs > n.receivedMs ? nowMs - n.receivedMs : 0;
            e.poseUs = nowUs > ageMs * 1000 ? nowUs - ageMs * 1000 : 0;
        }
        (void)entities_.transfer(r, true);
    }

    /// At 10 Hz: the game's report of the pedestrians it runs, as ownedSamples (only the ones this client owns with the
    /// grant it was given; the game's poses also become this client's own copy).
    std::vector<OwnedSample> takeSamples(NpcEntities &npcs) {
        std::vector<OwnedSample> out;
        OwnedReportV1 in{};
        if (!report_.transfer(in, false) || !in.valid() || in.sequence == lastSequence_) return out;
        lastSequence_ = in.sequence;
        for (std::uint32_t i = 0; i < in.count && out.size() < maxOwnedSamples; ++i) {
            const auto &g = in.entries[i];
            if (!g.created || g.failed) continue;
            OwnedSample s{g.entity, g.grant};
            fromNative(g, s);
            bool finite = true;
            for (float v : {s.x, s.y, s.z, s.heading, s.vx, s.vy, s.vz}) finite = finite && std::isfinite(v);
            if (finite && npcs.ownSample(s)) out.push_back(s);
        }
        return out;
    }

    /// Once a second (spotCapability): the places the game's scout found since the last read, in the server frame.
    std::vector<SpotReport> takeSpots() {
        std::vector<SpotReport> out;
        SpotReportV1 in{};
        if (!spotsOpen_ || !spots_.transfer(in, false) || !in.valid() || in.sequence == lastSpotSequence_) return out;
        lastSpotSequence_ = in.sequence;
        for (std::uint32_t i = 0; i < in.count && out.size() < maxSpotReports; ++i) {
            const auto &g = in.entries[i];
            if (g.kind < spotSidewalk || g.kind > spotKerb) continue;
            SpotReport s{g.kind};
            if (placement_) {
                const auto p = placement_->server(g.x, g.y, g.z, -g.heading);
                s.x = p.x, s.y = p.y, s.z = p.z, s.heading = p.heading;
            } else {
                s.x = g.x, s.y = g.y, s.z = g.z;
                s.heading = std::remainder(-g.heading, 360.f);
            }
            if (std::isfinite(s.x) && std::isfinite(s.y) && std::isfinite(s.z) && std::isfinite(s.heading)) out.push_back(s);
        }
        return out;
    }

  private:
    static std::uint64_t qpcUs() {
        LARGE_INTEGER t{}, f{};
        QueryPerformanceCounter(&t);
        QueryPerformanceFrequency(&f);
        return std::uint64_t(double(t.QuadPart) * 1e6 / double(f.QuadPart));
    }
    void toNative(const NpcEntities::Npc &n, WorldEntityV1 &e) const {
        if (placement_) {
            const auto p = placement_->native(n.pose);
            e.x = p.x, e.y = p.y, e.z = p.z;
            e.heading = float(p.radians * 180.0 / std::numbers::pi);
            float yawRate{};
            placement_->nativeMotion(n.vx, n.vy, n.vz, 0.f, e.vx, e.vy, e.vz, yawRate);
        } else {
            e.x = n.pose.x, e.y = n.pose.y, e.z = n.pose.z;
            e.heading = -std::remainder(n.pose.heading, 360.f);
            e.vx = n.vx, e.vy = n.vy, e.vz = n.vz;
        }
    }
    void fromNative(const OwnedEntityReportV1 &g, OwnedSample &s) const {
        if (placement_) {
            const auto p = placement_->server(g.x, g.y, g.z, -g.heading);
            const auto o = placement_->server(0, 0, 0, 0), v = placement_->server(g.vx, g.vy, g.vz, 0);
            s.x = p.x, s.y = p.y, s.z = p.z, s.heading = p.heading;
            s.vx = v.x - o.x, s.vy = v.y - o.y, s.vz = v.z - o.z;
        } else {
            s.x = g.x, s.y = g.y, s.z = g.z;
            s.heading = std::remainder(-g.heading, 360.f);
            s.vx = g.vx, s.vy = g.vy, s.vz = g.vz;
        }
    }

    DWORD pid_;
    std::optional<larp::PlacementConfig> placement_;
    larp::RecordChannel<WorldEntitiesV1> entities_;
    larp::RecordChannel<OwnedReportV1> report_;
    larp::RecordChannel<SpotReportV1> spots_;
    bool spotsOpen_{};
    std::uint64_t lastSpotSequence_{};
    WorldEntitiesV1 record_{};
    std::uint64_t lastSequence_{};
    larp::RecordChannel<NpcCombatV1> combat_;
    larp::RecordChannel<NpcEventsV1> events_;
    bool combatOpen_{};
    NpcCombatV1 combatRecord_{};
    NpcEventsV1 eventsRecord_{};
    std::uint64_t eventsRun_{};
    std::uint32_t eventsSeen_{};
};

/// 0.2.43 shared traffic and parked cars: the client side of SixMWorldVehiclesV1 / SixMOwnedVehiclesV1
/// (shared/world_vehicles_channel.hpp). Every pass the cars the client knows (server frame -> native), nearest first
/// when there are more than the channel holds; at 10 Hz the game's report of the cars it runs (ownedSamples with
/// attitude) and its claims.
class CarChannel {
  public:
    ParkingWindow parking{};
    CarChannel(DWORD pid, const std::string &calibration) {
        if (!calibration.empty()) placement_ = larp::PlacementConfig::load(calibration);
        if (!cars_.openReceiver(pid) || !report_.openReceiver(pid)) throw std::runtime_error("cannot create the shared traffic channels");
        std::cout << "{\"event\":\"car_channel\",\"pid\":" << pid << "}\n";
    }

    /// `riders`: other players' enter/jack/exit states (player entity -> state, received at ms), fresh ones only.
    template <class Riders>
    void publish(const NpcEntities &npcs, std::uint64_t epoch, bool suppress, Pose viewer, Id nowMs, const Riders &riders, bool offerParking, bool placed) {
        auto &r = record_;
        r = {};
        r.epoch = epoch;
        r.parkingOffer = parking.offer(epoch, GetTickCount64(), offerParking && suppress, placed);
        r.suppressTraffic = r.suppressParked = suppress ? 1 : 0;
        const std::uint64_t nowUs = qpcUs();
        r.writtenUs = nowUs;
        std::vector<std::pair<float, const NpcEntities::Npc *>> order;
        for (const auto &[id, n] : npcs.all())
            if (n.vehicle) order.push_back({n.owner ? -1.f : std::hypot(n.pose.x - viewer.x, n.pose.y - viewer.y), &n});
        std::stable_sort(order.begin(), order.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
        for (const auto &[d, np] : order) {
            if (r.count >= WorldVehiclesV1::capacity) break;
            const auto &n = *np;
            auto &e = r.entries[r.count++];
            e.entity = n.entity;
            e.generation = n.spawnGeneration;
            e.kind = n.kind;
            e.role = n.owner ? WorldVehicleV1::roleOwner : WorldVehicleV1::roleReplica;
            e.intent = n.owner ? n.intent : 0;
            e.model = n.model;
            e.driverModel = n.driverModel;
            e.driverOutfit = n.driverOutfit;
            e.cruise = n.scripted ? n.order.speed : n.cruise;
            e.style = n.style;
            e.scripted = n.scripted ? 1 : 0;
            if (n.owner) e.order = n.order.order, e.driveStyle = n.order.style;
            e.grant = n.owner ? n.grant : 0;
            e.pitch = n.pitch;
            e.roll = n.roll;
            e.jacked = n.jacked ? 1 : 0;
            if (!n.paint.empty())
                if (const auto look = vlook::parse(n.paint)) e.look = *look, e.hasLook = 1;
            toNative(n, e);
            const Id ageMs = nowMs > n.receivedMs ? nowMs - n.receivedMs : 0;
            e.poseUs = nowUs > ageMs * 1000 ? nowUs - ageMs * 1000 : 0;
        }
        fillRiders(r, riders, nowMs, [&](std::uint64_t car) {
            const auto n = npcs.all().find(car);  // a player's car is not in this list: after the near street cars
            return n == npcs.all().end() ? 50.f : std::hypot(n->second.pose.x - viewer.x, n->second.pose.y - viewer.y);
        });
        (void)cars_.transfer(r, true);
    }

    /// At 10 Hz: the owned cars' samples (server frame, with attitude), the claims the game raised, the paint it read
    /// (canonical text) and the local player's enter/jack/exit state (when the report changed).
    std::vector<OwnedSample> take(NpcEntities &npcs, std::vector<std::pair<Id, std::uint8_t>> &claims,
                                  std::vector<std::pair<Id, std::string>> &looks, std::optional<EnteringState> &entering, std::vector<Id> &wrecks) {
        std::vector<OwnedSample> out;
        OwnedVehiclesReportV1 in{};
        if (!report_.transfer(in, false) || !in.valid() || in.sequence == lastSequence_) return out;
        lastSequence_ = in.sequence;
        parking.echo = in.parkingEcho;
        for (std::uint32_t i = 0; i < in.claims; ++i) claims.push_back({in.claimed[i].entity, in.claimed[i].reason});
        for (std::uint32_t i = 0; i < in.looks; ++i)
            if (in.lookReads[i].entity && !in.lookReads[i].look.empty() && in.lookReads[i].look.count <= vlook::maxSlots)
                looks.push_back({in.lookReads[i].entity, vlook::format(in.lookReads[i].look)});
        EnteringState e;
        e.car = in.enteringCar;
        e.seat = in.enteringSeat;
        e.flags = in.enteringCar && in.enteringFlags <= 15 ? in.enteringFlags : 0;
        entering = e;
        for (std::uint32_t i = 0; i < in.count && out.size() < maxOwnedSamples; ++i) {
            const auto &g = in.entries[i];
            if (!g.created || g.failed) continue;
            if (g.wrecked) wrecks.push_back(g.entity);
            OwnedSample s{g.entity, g.grant};
            fromNative(g, s);
            s.pitch = std::clamp(g.pitch, -180.f, 180.f);
            s.roll = std::clamp(g.roll, -180.f, 180.f);
            bool finite = true;
            for (float v : {s.x, s.y, s.z, s.heading, s.vx, s.vy, s.vz, s.pitch, s.roll}) finite = finite && std::isfinite(v);
            if (finite && npcs.ownSample(s)) out.push_back(s);
        }
        return out;
    }

  private:
    static std::uint64_t qpcUs() {
        LARGE_INTEGER t{}, f{};
        QueryPerformanceCounter(&t);
        QueryPerformanceFrequency(&f);
        return std::uint64_t(double(t.QuadPart) * 1e6 / double(f.QuadPart));
    }
    void toNative(const NpcEntities::Npc &n, WorldVehicleV1 &e) const {
        if (n.order.order == DriveOrder::to) {
            e.goX = n.order.x, e.goY = n.order.y, e.goZ = n.order.z;
            if (placement_) {
                const auto go = placement_->native({n.order.x, n.order.y, 0.f, n.order.z});
                e.goX = go.x, e.goY = go.y, e.goZ = go.z;
            }
        }
        if (placement_) {
            const auto p = placement_->native(n.pose);
            e.x = p.x, e.y = p.y, e.z = p.z;
            e.heading = float(p.radians * 180.0 / std::numbers::pi);
            float yawRate{};
            placement_->nativeMotion(n.vx, n.vy, n.vz, 0.f, e.vx, e.vy, e.vz, yawRate);
        } else {
            e.x = n.pose.x, e.y = n.pose.y, e.z = n.pose.z;
            e.heading = -std::remainder(n.pose.heading, 360.f);
            e.vx = n.vx, e.vy = n.vy, e.vz = n.vz;
        }
    }
    void fromNative(const OwnedVehicleEntryV1 &g, OwnedSample &s) const {
        if (placement_) {
            const auto p = placement_->server(g.x, g.y, g.z, -g.heading);
            const auto o = placement_->server(0, 0, 0, 0), v = placement_->server(g.vx, g.vy, g.vz, 0);
            s.x = p.x, s.y = p.y, s.z = p.z, s.heading = p.heading;
            s.vx = v.x - o.x, s.vy = v.y - o.y, s.vz = v.z - o.z;
        } else {
            s.x = g.x, s.y = g.y, s.z = g.z;
            s.heading = std::remainder(-g.heading, 360.f);
            s.vx = g.vx, s.vy = g.vy, s.vz = g.vz;
        }
    }
    std::optional<larp::PlacementConfig> placement_;
    larp::RecordChannel<WorldVehiclesV1> cars_;
    larp::RecordChannel<OwnedVehiclesReportV1> report_;
    WorldVehiclesV1 record_{};
    std::uint64_t lastSequence_{};
};

}  // namespace sixm
