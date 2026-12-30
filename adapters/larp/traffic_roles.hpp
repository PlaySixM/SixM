#pragma once
// Shared traffic and parked cars (0.2.43 stages 5-6), the game
// module's pure rules: which server car the game creates first, what it releases, when a car needs its driver, when to
// report, when the local player claims a car, the density gate. No Windows or game headers: the game side is
// traffic_host.inl, the headless tests tests/traffic_roles.cpp.
//
// Frames: as npc_roles.hpp (WorldVehicleV1 and OwnedVehicleEntryV1 in the game's native frame, heading degrees).
// v0 role changes are in place: the same car and the same driver ped switch between "followed" (replica) and "driven
// by the game's AI" (owner), so a player who enters a car someone else's game drove is never pulled out of it.
#include "native_pose.hpp"
#include "ambient_rules.hpp"
#include "../../shared/drive_style.hpp"
#include "../../shared/world_vehicles_channel.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

namespace sixm::larp::traffic {

// A replica has no owner-report pose. Once its record disappears only a recent
// native sample from this ticket can tell us where the displayed body was.
struct ReleaseRange {
    float metres{-1.f};
    const char *source{"unknown"};
    bool nearby{};
};
inline ReleaseRange releaseRange(const NativePose *viewer, bool live, const NativePose &sample,
                                 std::uint64_t verifiedAt, std::uint64_t now, const NativePose *pending) {
    if (!viewer || !viewer->valid()) return {};
    if (live && !ambient::recentCarPose(verifiedAt, now)) return {};
    const auto *p = live ? &sample : pending;
    if (!p || !p->valid()) return {};
    const float d = std::hypot(p->x - viewer->x, p->y - viewer->y, p->z - viewer->z);
    return {d, live ? "native" : "target", live && d <= 80.f};
}

/// ViceHook reservation keys: a car and its driver, each in its own session space (never a player's, never an NPC
/// pedestrian's), so a car entity's driver can never collide with anything else.
struct Key { std::uint64_t session, entity, world, generation; };
inline constexpr std::uint64_t carSession = 0x5645480000000001ull;     // "VEH" + 1
inline constexpr std::uint64_t driverSession = 0x4452560000000001ull;  // "DRV" + 1
inline Key carKey(std::uint64_t entity, std::uint32_t generation) { return {carSession, entity, 1, generation ? generation : 1u}; }
inline Key driverKey(std::uint64_t entity, std::uint32_t generation) { return {driverSession, entity, 1, generation ? generation : 1u}; }

/// At most this many server cars at once in this game (ViceHook keeps 64 vehicle records; players' cars use up to 32).
inline constexpr unsigned maxCars = 32;

// Only the owner receives drive-chase. PopulationWorld::policeLook marks
// copies with the shared dispatch siren, distinct from a player's sirenOnSlot.
// This changes presentation priority only. It never grants AI control.
// A script's car is no ambient one either: it appears where the script put it, in view or not.
inline bool dispatchedCar(const WorldVehicleV1 &e) {
    return e.scripted || e.intent == WorldVehicleV1::intentDriveChase ||
           (e.kind == WorldVehicleV1::kindNpcVehicle && e.driverModel && e.hasLook &&
            e.look.itemIn(vlook::sirenSlot) == 1);
}

// Reservations can finish streaming together. Pace actual ambient submissions,
// with no accumulated credit after a hitch. Player interactions take priority.
inline bool ambientSpawn(const WorldVehicleV1 &e, const WorldVehiclesV1 &world, std::uint64_t localCar) {
    if (e.jacked || localCar == e.entity || dispatchedCar(e)) return false;
    for (unsigned i = 0; i < world.riders && i < WorldVehiclesV1::riderCapacity; ++i)
        if (world.riderStates[i].car == e.entity) return false;
    return e.kind == WorldVehicleV1::kindParkedVehicle || e.driverModel != 0;
}
inline bool paced(std::uint64_t now, std::uint64_t next, bool dark, bool ambient) {
    return dark || !ambient || now >= next;
}
// Even a distant car can be plainly visible down a straight road.
inline bool checkSpawnView(bool dark, bool ambient) { return !dark && ambient; }
// How far a car may appear in view. The server places a car a player can see from car_spawn_min_m (80 m) out, and its
// view test is a cone: a spot behind a building counts as on screen. Refusing those at every distance kept the road
// ahead of a driver empty for as long as the driver looked at it. From openSpawnM a car fades in; nearer, down to
// lateSpawnM, only one that has already waited; nearer still it waits until it is out of view, as before.
// 0.2.48: in plain sight only from 200 m at once, from 90 m after
// 3 s and from 55 m after 8 s. `covered`: something of the map stands before it (a house, a wall): from 25 m at once.
// The faster the player drives (`speed`, m/s) the nearer: the server puts cars from 80 m out, and one refused until then is
// passed before it may appear, so the road ahead of a driver stayed empty (entity-registry-road-ahead).
inline constexpr float openSpawnM = 200.f, drivingSpawnM = 80.f, farSpawnM = 90.f, lateSpawnM = 55.f, coveredSpawnM = 25.f;
inline constexpr std::uint64_t farSpawnMs = 3000, lateSpawnMs = 8000, drivingLateMs = 1500;
inline float openSpawnAt(float speed) {
    return std::isfinite(speed) ? std::clamp(220.f - 10.f * speed, drivingSpawnM, openSpawnM) : openSpawnM;
}
inline bool deferVisible(bool onScreen, float metres, std::uint64_t waitedMs, bool covered = false, float speed = 0) {
    if (!onScreen) return false;
    if (!std::isfinite(metres)) return true;
    if (metres >= openSpawnAt(speed) || (covered && metres >= coveredSpawnM)) return false;
    return !(metres >= farSpawnM && waitedMs >= farSpawnMs) && !(metres >= lateSpawnM && waitedMs >= (speed >= 14.f ? drivingLateMs : lateSpawnMs));
}
// Wait for terrain without monopolising one of the few creation tickets.
// A short wait near the viewer lets an approaching car requalify promptly.
inline unsigned streamRetryMs(const NativePose &at, const NativePose &viewer) {
    return std::hypot(at.x - viewer.x, at.y - viewer.y) > 100.f ? 1000u : 250u;
}
inline constexpr unsigned maxInFlight = 2;  ///< car creations queued at once (ours)
inline constexpr std::uint64_t staleUs = 2000000;

inline NativePose poseOf(const WorldVehicleV1 &e) {
    return {e.x, e.y, e.z, float(std::remainder(double(e.heading), 360.0) * std::numbers::pi / 180.0)};
}
inline float headingDegrees(float radians) { return float(double(radians) * 180.0 / std::numbers::pi); }

inline bool usable(const WorldVehiclesV1 &r, std::uint64_t nowUs) {
    if (!r.valid() || !r.writtenUs) return false;
    return nowUs >= r.writtenUs ? nowUs - r.writtenUs <= staleUs : r.writtenUs - nowUs < 1000000;
}
inline bool isCar(const WorldVehicleV1 &e) {
    return (e.kind == WorldVehicleV1::kindNpcVehicle || e.kind == WorldVehicleV1::kindParkedVehicle) && e.entity && e.model;
}

// The two clients can resolve very different numbers of parked handles (the
// nearby scan reaches only ~50-66 m). Count shared records for both thresholds.
// Require evidence of a real street before suppressing either native stream.
inline bool withinStreet(NativePose at, NativePose viewer) {
    return at.valid() && viewer.valid() && std::hypot(at.x-viewer.x, at.y-viewer.y, at.z-viewer.z) <= 150.f;
}
inline bool ticketReady(bool live, bool handle, bool shown, bool hidden, bool fading, bool parked,
                        bool seated, std::uint64_t verifiedAt, std::uint64_t now) {
    return ambient::recentCarPose(verifiedAt, now) &&
           ambient::replacementReady(live && (!handle || shown), hidden || fading, parked, seated);
}
struct Coverage {
    unsigned moving{}, parked{};
    void apply(ambient::Strict &trafficGate, ambient::Strict &parkingGate, bool trafficGranted,
               bool parkingGranted, bool trafficReady, bool parkingReady, std::uint64_t now) const {
        ambient::updateCars(trafficGate, parkingGate, trafficGranted, parkingGranted,
                            trafficReady ? moving : 0, parkingReady ? parked : 0, now);
    }
};
inline bool streetCar(const WorldVehicleV1 &e, NativePose viewer) {
    return isCar(e) && !e.scripted && !e.jacked && (e.kind == WorldVehicleV1::kindParkedVehicle || e.driverModel) &&
           withinStreet(poseOf(e), viewer);
}
inline bool nearbyLot(const WorldVehiclesV1 &world, NativePose viewer) {
    if (!world.valid() || !viewer.valid()) return false;
    std::uint64_t ids[4]{};
    unsigned used = 0;
    for (unsigned i=0; i<world.count; ++i) {
        const auto &e = world.entries[i];
        if (e.kind != WorldVehicleV1::kindParkedVehicle || !streetCar(e,viewer) ||
            !ambient::coveredBay(e.x-viewer.x,e.y-viewer.y,e.z-viewer.z)) continue;
        if (std::find(ids,ids+used,e.entity) != ids+used) continue;
        ids[used++] = e.entity;
        if (used == 4) return true;
    }
    return false;
}
inline Coverage sharedCoverage(const WorldVehiclesV1 &world, NativePose viewer) {
    Coverage out;
    if (!world.valid()) return out;
    for (unsigned i = 0; i < world.count; ++i) {
        const auto &e = world.entries[i];
        if (!streetCar(e, viewer)) continue;
        bool duplicate = false;
        for (unsigned j = 0; j < i; ++j)
            if (world.entries[j].entity == e.entity) { duplicate = true; break; }
        if (duplicate) continue;
        if (e.kind == WorldVehicleV1::kindParkedVehicle) ++out.parked;
        else ++out.moving;
    }
    return out;
}

/// Whether the car needs a driver ped now: an NPC car with a driver model, unless a player entered it (owner without
/// an AI intent: the local player drives it, or its driver was pulled out).
inline bool wantsDriver(const WorldVehicleV1 &e) {
    if (e.kind != WorldVehicleV1::kindNpcVehicle || !e.driverModel) return false;
    return !(e.role == WorldVehicleV1::roleOwner && !WorldVehicleV1::aiIntent(e.intent));
}

/// What the game holds for a car.
struct Held {
    std::uint64_t entity{};
    std::uint32_t generation{};
    std::uint64_t model{};
    bool creating{};
};
struct Plan {
    std::vector<std::uint64_t> release;  ///< gone, re-created by the server (generation), or another model
    std::vector<std::size_t> create;     ///< indexes into the record's entries, owners first, then nearest first
};

/// Release what the server no longer wants; create owned cars first (the server waits for their first sample), then the
/// nearest, one a pass, within maxCars and maxInFlight. A role change is not a release.
inline Plan plan(const std::vector<Held> &held, const WorldVehiclesV1 &record, NativePose viewer, unsigned maxCreates = 1,
                 unsigned inFlightLimit = maxInFlight, bool singleReservation = false) {
    Plan p;
    const unsigned count = std::min<unsigned>(record.count, WorldVehiclesV1::capacity);
    auto wanted = [&](std::uint64_t entity) -> const WorldVehicleV1 * {
        for (unsigned i = 0; i < count; ++i)
            if (record.entries[i].entity == entity && isCar(record.entries[i])) return &record.entries[i];
        return nullptr;
    };
    unsigned kept = 0, creating = 0;
    for (const auto &h : held) {
        const auto *e = wanted(h.entity);
        if (!e || e->generation != h.generation || e->model != h.model) {
            p.release.push_back(h.entity);
            continue;
        }
        ++kept;
        creating += h.creating;
    }
    struct Near { float d; std::size_t i; };
    std::vector<Near> todo;
    for (unsigned i = 0; i < count; ++i) {
        const auto &e = record.entries[i];
        if (!isCar(e)) continue;
        bool first = true;
        for (unsigned j = 0; j < i; ++j) first &= record.entries[j].entity != e.entity;
        if (!first) continue;
        const bool have = std::any_of(held.begin(), held.end(), [&](const Held &h) { return h.entity == e.entity; });
        const bool going = std::find(p.release.begin(), p.release.end(), e.entity) != p.release.end();
        if (have && !going) continue;
        float d = std::hypot(e.x - viewer.x, e.y - viewer.y, e.z - viewer.z);
        if (!std::isfinite(d)) d = 1e9f;
        if (e.role == WorldVehicleV1::roleOwner) d -= 1e6f;  // owners first
        if (dispatchedCar(e)) d -= 5e5f; // then patrols within each group
        todo.push_back({d, i});
    }
    std::stable_sort(todo.begin(), todo.end(), [](const Near &a, const Near &b) { return a.d < b.d; });
    for (const auto &t : todo) {
        if (p.create.size() >= maxCreates || kept >= maxCars || creating >= inFlightLimit) break;
        p.create.push_back(t.i);
        if (singleReservation) continue;  // all options compete for the same free slot
        ++kept;
        ++creating;
    }
    return p;
}

// At most three choices for ONE reservation. Failed probes consume no capacity,
// even when there is only one slot or ticket left.
inline Plan reservationChoices(const std::vector<Held> &held, const WorldVehiclesV1 &record,
                               NativePose viewer, unsigned inFlightLimit) {
    return plan(held, record, viewer, 3, inFlightLimit, true);
}

/// Owner report cadence (ARCHITECTURE.md 2.8): 10 Hz moving, 1 Hz stopped (the lease is 2 s idle).
// 105, not 100: with the reports of people (npc::reportEveryMs) under the 20 records a second an older server takes.
inline constexpr std::uint64_t movingReportMs = 105, stillReportMs = 1000, readEveryMs = 50, lifeEveryMs = 50;
// Called only on the shared 10 Hz report slot. Applying another 100 ms
// test per moving car discards a slot whenever a frame lands slightly early.
// A stop must reach observers immediately instead of waiting for the idle lease.
struct ReportState {
    std::uint64_t sentAt{};
    bool sent{}, moving{};
    bool dueOnSlot(std::uint64_t now, float speed) const {
        return !sent || moving || speed > .5f || now < sentAt || now - sentAt >= stillReportMs;
    }
    void published(std::uint64_t now, float speed) {
        sentAt = now;
        sent = true;
        moving = speed > .5f;
    }
};

// No server position may stand in for local evidence on a new grant.
/// `velocityKnown`: the car has been read twice since this game took it. A velocity takes two reads; the first report
/// after every hand-over went out with a velocity of zero, and each viewer's copy of a car at speed braked for a tenth of
/// a second and was pulled on again by the next sample. The first report now waits for the second read (50 ms).
/// Whether a car's velocity is known since this game took it: once the estimator has a slope (two reads at least 20 ms
/// apart; a report's own read can come a few ms after the first and gives none), or, for a game so slow that it never
/// gets one (reads over 300 ms apart are no slope), a read that long after the first.
struct FirstSpeed {
    static constexpr std::uint64_t slowGameMs = 300;  ///< MotionEstimator::windowUs
    std::uint64_t firstReadMs{};
    bool read_{}, known{};
    void reset() { *this = {}; }
    bool read(bool slope, std::uint64_t nowMs) {
        if (slope) known = true;
        else if (!read_) read_ = true, firstReadMs = nowMs;
        else if (nowMs >= firstReadMs && nowMs - firstReadMs > slowGameMs) known = true;
        return known;
    }
};
inline bool publishable(bool running, std::uint64_t lastPoseMs, std::uint64_t now, bool velocityKnown = true) {
    return running && velocityKnown && ambient::recentCarPose(lastPoseMs, now);
}

struct Owned {
    std::uint64_t entity{}, grant{};
    NativePose pose{};
    float pitch{}, roll{};
    Vec3f velocity{};
    bool created{}, failed{}, wrecked{};
};
// Include failures in the rotation. An oversized batch must not permanently
// hide later vehicles from the network client.
struct ReportWindow {
    std::size_t count{}, first{};
    ReportWindow(std::size_t size, std::size_t cursor)
        : count(std::min<std::size_t>(size, OwnedVehiclesReportV1::capacity)),
          first(size > count ? cursor % size : 0) {}
    std::size_t index(std::size_t i, std::size_t size) const {
        return first + i < size ? first + i : first + i - size;
    }
};
inline OwnedVehiclesReportV1 report(const std::vector<Owned> &owned, const std::vector<VehicleClaimV1> &claims,
                                    std::uint64_t sequence, std::size_t cursor = 0) {
    OwnedVehiclesReportV1 r{};
    r.sequence = sequence;
    const ReportWindow window(owned.size(), cursor);
    for (std::size_t i = 0; i < window.count; ++i) {
        const auto &o = owned[window.index(i, owned.size())];
        auto &e = r.entries[r.count++];
        e.entity = o.entity;
        e.grant = o.grant;
        e.x = o.pose.x; e.y = o.pose.y; e.z = o.pose.z;
        e.heading = headingDegrees(o.pose.radians);
        e.pitch = o.pitch; e.roll = o.roll;
        e.vx = o.velocity.x; e.vy = o.velocity.y; e.vz = o.velocity.z;
        e.created = o.created;
        e.failed = o.failed;
        e.wrecked = o.wrecked;
    }
    for (const auto &c : claims) {
        if (r.claims >= OwnedVehiclesReportV1::claimCapacity) break;
        r.claimed[r.claims++] = c;
    }
    return r;
}

/// Pitch and roll in degrees from GET_ENTITY_ROTATION order 2 (x pitch, y roll) in the build's units (RotationUnits
/// scale: units per radian; 0 unknown: no attitude).
inline void attitude(float rx, float ry, float unitsPerRadian, float &pitch, float &roll) {
    pitch = roll = 0;
    if (!(unitsPerRadian > 0) || !std::isfinite(rx) || !std::isfinite(ry)) return;
    const float toDeg = 180.f / std::numbers::pi_v<float> / unitsPerRadian;
    pitch = std::clamp(std::remainder(rx * toDeg, 360.f), -180.f, 180.f);
    roll = std::clamp(std::remainder(ry * toDeg, 360.f), -180.f, 180.f);
}

/// At most one claim per car per holdMs. Proximity alone does not prove an impact.
struct Claims {
    static constexpr std::uint64_t holdMs = 2000;
    /// Taking a car's wheel is asked again this soon while the server has not answered (an answer makes the car this
    /// game's with nobody driving, and the host stops asking). A claim the server never took (its claim limit, a hold of
    /// another player that ran out a moment later) left the car a player sat in with another game for 2 s. Under two a
    /// second: well inside the 4 claims a second every server takes.
    static constexpr std::uint64_t enteredRetryMs = 750;
    static constexpr float hitSpeed = 5.f, hitRange = 6.f;
    struct Last { std::uint64_t entity, ms; std::uint8_t reason{}; };
    std::vector<Last> last;
    std::vector<VehicleClaimV1> pending;
    bool raise(std::uint64_t entity, std::uint8_t reason, std::uint64_t nowMs) {
        std::erase_if(last, [&](const Last &l) {
            return nowMs - l.ms >= (l.entity == entity && l.reason == 1 && reason == 1 ? enteredRetryMs : holdMs);
        });
        for (const auto &l : last)
            if (l.entity == entity) return false;
        if (pending.size() >= OwnedVehiclesReportV1::claimCapacity) return false;
        last.push_back({entity, nowMs, reason});
        VehicleClaimV1 c{};
        c.entity = entity;
        c.reason = reason;
        pending.push_back(c);
        return true;
    }
    /// What the player does to one car this pass.
    static bool possibleHit(bool driving, float speed, float distance) {
        return driving && std::isfinite(speed) && speed > hitSpeed && distance >= 0 && distance < hitRange;
    }
    static std::uint8_t reasonFor(bool takingWheel, bool driving, float speed, float distance, bool touching) {
        if (takingWheel) return 1;
        if (touching && possibleHit(driving, speed, distance)) return 2;
        return 0;
    }
};

/// 0.2.43 r3 review fix 10: a car kept invisible until its server paint holds (vehicle_look_apply.hpp hideUntilPainted)
/// takes its driver with it: no driver floating in an unseen car. The driver is hidden only with a car this module hides
/// now (`carHidden`, bounded by showAfterMs), while it sits in it (not jacked, not leaving), and never again on that
/// slot once the watchdog had to show it (`watchdogShowed`): it is shown with the car, never later.
/// 0.2.43 world-sync fix: a driver is created 2 m above its car and seated a moment later; until it sits (`seated`
/// false) it is hidden too, so nobody sees a person float over a car.
inline bool hideDriver(bool carHidden, bool carValid, bool driverValid, bool jacked, bool watchdogShowed, bool seated = true) {
    return driverValid && !jacked && !watchdogShowed && ((carHidden && carValid) || !seated);
}

// A covered arrival clears stock cars before the first shared ticket is ready.
// Do not reopen native generators in that gap. Bound the wait if creation fails.
struct LotArrival {
    std::uint64_t until{};
    bool suppress(bool granted, bool coveredLot, bool ready, std::uint64_t now) {
        if (!granted || ready) until = 0;
        else if (coveredLot) until = now + ambient::Strict::emptyGraceMs;
        return now < until;
    }
};
/// The density gate: the game's own traffic off while the server's runs (every frame).
struct Gate {
    bool traffic{}, parked{};
    bool suppressGenerators() const { return parked; }
    bool suppressBoatsAndTrains() const { return traffic && parked; }
    /// True on the pass either turns on (for the log line).
    bool set(bool wantTraffic, bool wantParked) {
        const bool rise = (wantTraffic && !traffic) || (wantParked && !parked);
        traffic = wantTraffic;
        parked = wantParked;
        return rise;
    }
};

// ---- carjacking and getting in/out, seen by everyone (0.2.43) ---------------------------------------------------------
inline constexpr std::uint8_t enterIn = 1, enterJack = 2, enterOut = 4, enterSeated = 8;  // protocol entering* flags

/// The local player's state toward a shared car, from what the game says this pass. `car`: the wire entity of the car
/// the player uses (0: none or not shared). `wasSeated`: the last pass said seated in that car.
struct LocalEntering {
    bool operator==(const LocalEntering &) const = default;
    std::uint64_t car{};
    std::int8_t seat{-2};
    std::uint8_t flags{};
};
/// A passenger of a street car. Whether the game may slide them over to the wheel: wheelHeld.
inline bool sharedPassenger(const LocalEntering &local, std::uint64_t car, int ticketSeat) {
    if (!car || ticketSeat == -1) return false;
    if (ticketSeat >= 0 && ticketSeat <= 15) return true;
    return local.car == car && local.seat >= 0 && local.seat <= 15 &&
           (local.flags == enterSeated || local.flags == enterIn);
}
// The mailbox can advance between the 50 ms lifecycle passes. Do not drive
// a previous generation, or write its report under a replacement grant.
inline bool currentBinding(const WorldVehicleV1 *e, std::uint32_t generation, std::uint64_t model,
                           std::uint8_t role, std::uint64_t grant) {
    return e && e->generation == generation && e->model == model && e->role == role &&
           (role != WorldVehicleV1::roleOwner || e->grant == grant);
}
// Local entry reads can fail while the native vehicle ticket still reports the driver.
inline bool protectDriver(const LocalEntering &local, std::uint64_t entity, int ticketSeat) {
    return ticketSeat == -1 || (local.car == entity && local.seat == -1 &&
           (local.flags & (enterIn | enterSeated)));
}
/// The local player is getting into this car, or sits in it, on any seat. A game whose driver's door is blocked goes in
/// through the passenger side and slides across: a driver put at the free wheel meanwhile threw the player out again.
inline bool localAboard(const LocalEntering &local, std::uint64_t entity, int ticketSeat) {
    return ticketSeat >= -1 || (entity && local.car == entity && (local.flags & (enterIn | enterSeated)));
}
/// Another player sits at this car's wheel, or is getting in there (`entering`).
inline bool wheelHeld(const WorldVehiclesV1 &r, std::uint64_t car, bool entering = true) {
    for (unsigned i = 0; i < r.riders && i < WorldVehiclesV1::riderCapacity; ++i) {
        const auto &s = r.riderStates[i];
        if (car && s.car == car && s.seat == -1 && (s.flags & (enterSeated | (entering ? enterIn : 0)))) return true;
    }
    return false;
}
/// An NPC driver may be made and seated only in a car that needs one and no player is in, or getting into. One already
/// at the wheel stays there (`seated`): the player rides along, or jacks them as the game does.
inline bool mayPlaceDriver(const WorldVehiclesV1 &r, const WorldVehicleV1 &e, const LocalEntering &local, int ticketSeat) {
    return wantsDriver(e) && !e.jacked && !localAboard(local, e.entity, ticketSeat) && !wheelHeld(r, e.entity);
}
/// The driver's door of a street car. ViceHook locks it whenever it seats anyone but the local player at the wheel, and
/// nothing opened it again: once its driver was gone (jacked, replaced, lost) the empty car sent every player to the
/// passenger side. Locked only while another player has the wheel. `occupied`: somebody sits there in this game;
/// `npcOrLocal`: it is the car's own NPC driver or the local player.
inline bool driverDoorLocked(bool playerAtWheel, bool occupied, bool npcOrLocal) {
    return occupied ? !npcOrLocal : playerAtWheel;
}
inline constexpr float driverDoorRangeM = 25.f;             ///< cars the player could reach soon
inline constexpr std::uint64_t driverDoorAgainMs = 500;     ///< ViceHook locks it on its own time: said again
// A successful queue operation is not a seat observation. A distant ticket can
// bootstrap handle discovery once. Never retry blind or take an occupied seat.
enum class DriverSeat { wait, request, confirmed };
inline DriverSeat driverSeat(bool current, bool playerClaim, bool hasCar, bool queued,
                             bool readOk, bool occupied, bool sameDriver) {
    if (!current || playerClaim) return DriverSeat::wait;
    if (!hasCar) return queued ? DriverSeat::wait : DriverSeat::request;
    if (!readOk) return DriverSeat::wait;
    if (!occupied) return DriverSeat::request;
    return sameDriver ? DriverSeat::confirmed : DriverSeat::wait;
}
// Traffic cars can become player-driven before the next server ownership update.
// A cached look must never write the driver's own controls, damage or radio back.
inline bool canApplyTrafficLook(bool ticketCurrent, const LocalEntering &local,
                                std::uint64_t entity, int ticketSeat) {
    return ticketCurrent && entity && !protectDriver(local, entity, ticketSeat);
}
// A present request can be queued. Wait for a later ticket sample before
// retrying, and never equate queue acceptance with placement.
struct CorrectionProbe {
    std::uint64_t retryAt{}, sentAt{}, reserveUntil{};
    NativePose requested{};
    bool pending{};
    bool due(std::uint64_t now) const { return now >= retryAt && !reserved(now); }
    void defer(std::uint64_t now) { retryAt = now + 100; }
    void sent(std::uint64_t now, NativePose target) {
        requested = target;
        pending = true;
        sentAt = now;
        reserveUntil = retryAt = now + 100;
    }
    // A queued correction still occupies its destination even before the
    // ticket's coordinates catch up. Keep it through one retry window, or
    // until a later sample if delayed (with the same timeout as observe).
    bool reserved(std::uint64_t now) const {
        return now >= sentAt && (now < reserveUntil || (pending && now - sentAt <= 500));
    }
    // Residual to the requested point, not to the latest moving target.
    float observe(std::uint64_t now, NativePose body) {
        if (!pending || now <= sentAt || !body.valid()) return -1.f;
        pending = false;
        if (now - sentAt > 500) return -1.f;
        return std::hypot(body.x-requested.x, body.y-requested.y, body.z-requested.z);
    }
};
// A car nobody drives for the server any more (its owner went out of range) stays where the server last had it, but the
// game's own driver keeps driving it here. Once its server position has no terrain loaded it cannot be put back: cars were
// 1 km off after two minutes, on this screen only, and held the slots of traffic nearby. Such a car is let go, and made
// again at its server position when that is loaded. Never one near the player.
struct Astray {
    static constexpr float offMetres = 40.f, clearMetres = 80.f;
    static constexpr std::uint64_t holdMs = 2000;
    std::uint64_t since{};
    void back() { since = 0; }
    bool leave(float off, float fromPlayer, std::uint64_t now) {
        if (!(off > offMetres)) { since = 0; return false; }
        if (!since) since = now ? now : 1;
        return now >= since + holdMs && fromPlayer > clearMetres;
    }
};
// Empty parked replicas must not push through a newly occupied bay or accept
// the roof of another car as suspension travel. Reuse the checked snap path
// for material displacement. Moving, occupied and recently taken cars retain
// the ordinary vehicle follow rules.
inline bool recoverParked(std::uint8_t kind, float speed, bool ambient, int seat, NativePose actual, NativePose target) {
    return kind == WorldVehicleV1::kindParkedVehicle && ambient && seat == -2 && speed < .1f &&
           actual.valid() && target.valid() && (std::abs(target.z - actual.z) > 1.f ||
           std::hypot(target.x - actual.x, target.y - actual.y) > 1.2f);
}
inline bool parkedAtRest(std::uint8_t kind, float speed, bool resting, NativePose last, NativePose target,
                         NativePose atRest, NativePose observed) {
    // The server target may be unchanged after a local collision. Reuse the
    // ticket sample instead of calling game natives every frame on idle cars.
    return kind == WorldVehicleV1::kindParkedVehicle && speed < .1f && resting &&
           last.x == target.x && last.y == target.y && last.z == target.z && last.radians == target.radians &&
           atRest.valid() && observed.valid() && std::abs(atRest.x - observed.x) <= .1f &&
           std::abs(atRest.y - observed.y) <= .1f && std::abs(atRest.z - observed.z) <= .1f &&
           std::abs(std::remainder(atRest.radians - observed.radians, 2.f * std::numbers::pi_v<float>)) <= .04f;
}
inline bool takingWheel(const LocalEntering &e, std::uint64_t car) {
    return car && e.car == car && e.seat == -1 &&
           (e.flags == enterSeated || e.flags == (enterIn | enterJack));
}
inline LocalEntering localEntering(std::uint64_t car, bool gettingIn, bool jacking, int trySeat, bool inVehicle, int seat,
                                   bool wasSeated) {
    LocalEntering out;
    if (!car) return out;
    // An unknown seat (-2) must never be clamped to the driver (-1).
    const int requested = gettingIn ? trySeat : seat;
    if (requested < -1 || requested > 15) return out;
    out.car = car;
    if (inVehicle && !gettingIn) {
        out.flags = enterSeated;
        out.seat = std::int8_t(std::clamp(seat, -1, 15));
    } else if (gettingIn) {
        out.flags = std::uint8_t(enterIn | (jacking && trySeat == -1 ? enterJack : 0));
        out.seat = std::int8_t(std::clamp(trySeat, -1, 15));
    } else if (wasSeated) {
        out.flags = enterOut;  // was seated, uses the car, not in it: getting out
        out.seat = std::int8_t(std::clamp(seat, -1, 15));
    } else {
        out.car = 0;
    }
    return out;
}

/// What a viewer's game does with another player's replica for that player's state. `tasked`: the enter (or exit) task
/// already went out for this state; `inCar`: the replica sits in its copy of the car; `sinceMs`: how long this state
/// has lasted; `taskNatives`: TASK_ENTER_VEHICLE / TASK_LEAVE_VEHICLE exist.
enum class RiderAction : std::uint8_t { none, enter, enterJacking, seat, exit, unseat };
inline constexpr std::uint64_t seatFallbackMs = 6000;  ///< an enter that has not seated the replica by then: seat-swap
inline bool holdRider(std::uint8_t flags, bool haveReplica, bool haveCar, bool inCar) {
    return haveReplica && haveCar && (inCar || (flags & enterIn));
}
inline bool validRiderSeat(int seat, std::uint8_t flags) {
    return seat >= -1 && seat <= 15 && (flags == enterIn || flags == enterSeated ||
           flags == enterOut || (flags == (enterIn | enterJack) && seat == -1));
}
inline RiderAction riderAction(std::uint8_t flags, bool haveReplica, bool haveCar, bool inCar, bool tasked, std::uint64_t sinceMs,
                               bool taskNatives, bool wrongSeat = false) {
    if (!haveReplica || !haveCar) return RiderAction::none;
    if (flags & enterSeated) return inCar && !wrongSeat ? RiderAction::none : RiderAction::seat;
    if (flags & enterOut) {
        if (!inCar) return RiderAction::none;
        return taskNatives ? (tasked ? RiderAction::none : RiderAction::exit) : RiderAction::unseat;
    }
    if (flags & enterIn) {
        if (inCar) return RiderAction::none;
        if (!taskNatives || sinceMs >= seatFallbackMs) return RiderAction::seat;
        if (tasked) return RiderAction::none;
        return (flags & enterJack) ? RiderAction::enterJacking : RiderAction::enter;
    }
    return RiderAction::none;
}

/// The jacked NPC driver on every screen: out of the car (the jack animation, or TASK_LEAVE_VEHICLE), then flee, then
/// gone. `sinceMs`: since the jacked state arrived.
enum class DriverAction : std::uint8_t { none, leave, flee, release };
inline constexpr std::uint64_t leaveAfterMs = 2500, fleeAfterMs = 4000, releaseAfterMs = 20000;
inline DriverAction jackedDriver(bool driverInCar, bool left, bool fled, std::uint64_t sinceMs) {
    if (sinceMs >= releaseAfterMs) return DriverAction::release;
    if (driverInCar && !left && sinceMs >= leaveAfterMs) return DriverAction::leave;  // the jack did not pull it out
    if (!driverInCar && !fled) return DriverAction::flee;
    if (driverInCar && left && !fled && sinceMs >= fleeAfterMs) return DriverAction::flee;
    return DriverAction::none;
}

/// First owner's paint wins: an owner reads its copy's paint once, after it settled, when the server has none.
// Traffic can acquire paint after streaming in. Never hide a visible car again.
inline bool conflict(const NativePose &a, const NativePose &b) {
    return std::abs(a.z-b.z) < 3.f && std::hypot(a.x-b.x, a.y-b.y) < 6.f;
}
// A spawn needs a clear bubble. An already moving car in a verified
// adjacent lane only needs the space swept by its short step. Keep the
// full exclusion for crossings, long jumps and unverified vehicles.
inline bool parallelStep(NativePose from, NativePose to, NativePose other) {
    if (!from.valid() || !to.valid() || !other.valid() ||
        std::hypot(to.x-from.x, to.y-from.y) > 2.f || std::abs(to.z-from.z) > .3f ||
        std::cos(from.radians-to.radians) < .995f ||
        std::abs(std::cos(other.radians-to.radians)) < .995f) return false;
    auto clear = [&](float angle) {
        const float x = std::cos(angle), y = std::sin(angle);
        const float a = (from.x-other.x)*x + (from.y-other.y)*y;
        const float b = (to.x-other.x)*x + (to.y-other.y)*y;
        return (a >= 3.25f && b >= 3.25f) || (a <= -3.25f && b <= -3.25f);
    };
    return clear(from.radians) && clear(to.radians) && clear(other.radians);
}

// Only restore a sunken body when a road probe independently confirms
// the server's target. A brief suspension dip, stacked roads or old data
// must never be treated as permission to lift the vehicle.
struct RoadHeight {
    std::uint64_t lowSince{}, nextProbe{};
    bool probe(NativePose body, NativePose goal, bool fresh, float speed, std::uint64_t now) {
        const float dz = goal.z-body.z;
        if (!fresh || !body.valid() || !goal.valid() || !(speed < 2.f) ||
            dz < .6f || dz > 2.5f || std::hypot(goal.x-body.x,goal.y-body.y) > .75f) {
            lowSince = 0;
            return false;
        }
        if (!lowSince || now < lowSince) lowSince = now;
        if (now-lowSince < 400 || now < nextProbe) return false;
        nextProbe = now+1000;
        return true;
    }
    static bool embedded(NativePose body, NativePose goal, float ground) {
        return std::isfinite(ground) && body.z <= ground+.02f &&
               goal.z-ground >= .25f && goal.z-ground <= 1.4f;
    }
};

// If a replica falls behind on a straight road, keep following a short
// reachable point. Requiring distant terrain to load before taking even
// one step can leave a moving car permanently pinned to the same spot.
struct RoadRecovery {
    NativePose anchor{};
    std::uint64_t since{}, retry{};
    bool shorten(NativePose body, NativePose &goal, Vec3f v, std::uint64_t now) {
        const float dx = goal.x-body.x, dy = goal.y-body.y;
        const float gap = std::hypot(dx,dy), speed = std::hypot(v.x,v.y);
        if (!body.valid() || !goal.valid() || !(speed >= .5f && speed <= 60.f) ||
            !(gap > 4.f && gap <= 42.f) || std::abs(goal.z-body.z) > std::min(2.f, .75f + .035f*gap) ||
            std::abs(v.z) > 1.f || !std::isfinite(v.z) ||
            std::cos(body.radians-goal.radians) < .98f ||
            std::abs(dx*std::cos(goal.radians)+dy*std::sin(goal.radians)) > 1.4f ||
            dx*v.x+dy*v.y < .98f*gap*speed) {
            since = 0;
            return false;
        }
        if (now < retry) return false;
        if (!since || now < since || std::hypot(anchor.x-body.x, anchor.y-body.y) >= .5f) {
            anchor = body;
            since = now;
        } else if (now-since >= 1000) {
            // A real obstruction needs the usual checked relocation path.
            since = 0;
            retry = now+500;
            return false;
        }
        goal.x = body.x + dx*(3.5f/gap);
        goal.y = body.y + dy*(3.5f/gap);
        goal.z = body.z;
        return true;
    }
};
// A second check when the asynchronous ticket resolves. Only a definite
// overlap at the same bay, never a passing car in the wider creation buffer.
inline bool sameBay(const NativePose &a, const NativePose &b) {
    return a.valid() && b.valid() && std::abs(a.z-b.z) < 2.6f &&
           std::hypot(a.x-b.x, a.y-b.y) < 2.1f;
}
// Adjacent marked parking bays are often closer than the traffic safety radius.
// Only relax it across the width of both aligned stationary cars. Diagonal,
// moving and unknown vehicles keep the conservative overlap test.
inline bool parkedConflict(const NativePose &a, const NativePose &b) {
    if (!conflict(a,b)) return false;
    const float dx=a.x-b.x, dy=a.y-b.y;
    auto lateral=[&](float heading){return std::abs(dx*std::cos(heading)+dy*std::sin(heading));};
    return !(std::abs(std::cos(a.radians-b.radians))>.995f &&
             lateral(a.radians)>=3.f && lateral(b.radians)>=3.f);
}
/// How soon a car without a handle is looked for again. 0.2.48: a new one at once (it was every 500 ms: until then nothing
/// can hide it, so a car just outside the picture was seen for half a second, went away and came back).
inline constexpr std::uint64_t newCarMs = 1500;
inline constexpr std::uint64_t resolveAgainMs(std::uint64_t sinceLiveMs) { return sinceLiveMs <= newCarMs ? 40 : 500; }
/// A far car whose handle came late (its driver sat down first) and who stands in plain sight has been seen: hiding it now
/// is a blink, and its parts are small there. A near one is always hidden: its handle comes within 40 ms.
inline bool alreadySeen(std::uint64_t sinceLiveMs, float metres, bool inSight) {
    return inSight && sinceLiveMs > 150 && metres > 50.f;
}
/// An unseen car already collides: shown at once when the player could reach it before its look is on (10 m, and what they
/// drive in 2.5 s; `speed` in m/s).
inline bool immediateReveal(float metres, bool occupied, float speed = 0) {
    return occupied || !std::isfinite(metres) || metres <= 10.f + 2.5f * (std::isfinite(speed) ? std::clamp(speed, 0.f, 90.f) : 0.f);
}
/// 0.2.48: a new car stays unseen until it is the car it will be: its look holds, or (`settling`: SixM just put its first
/// preset on) its parts are swapped, which takes the game up to about 1 s. At most 2.5 s. It was 150 ms, so every car
/// was seen changing its wheels, body and paint.
inline constexpr std::uint64_t paintWaitMs = 2500, presetPartsMs = 1200;
inline bool waitForTrafficPaint(bool fresh, bool shown, bool hasPaint, bool supported, bool holds, std::uint64_t ageMs, bool settling = false) {
    return fresh && !shown && supported && ((hasPaint && !holds) || settling) && ageMs < paintWaitMs;
}
inline constexpr std::uint64_t paintReadAfterMs = 1500;
inline bool readPaintNow(bool owner, bool serverHasLook, bool handle, bool alreadyRead, std::uint64_t liveMs) {
    return owner && !serverHasLook && handle && !alreadyRead && liveMs >= paintReadAfterMs;
}

}  // namespace sixm::larp::traffic
