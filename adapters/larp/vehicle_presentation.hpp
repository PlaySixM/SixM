#pragma once
#include "desired_car.hpp"
#include "remote_placement.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace sixm::larp {
enum class DoorAccess { unknown, open, passengerOnly, locked };
inline DoorAccess doorAccess(const DesiredCar &car, Id self) {
    if (car.flags & carLocked) return DoorAccess::locked;
    return car.riders[0] && car.riders[0] != self ? DoorAccess::passengerOnly : DoorAccess::open;
}
/// Smooth sync C: the attitude of the car the local player drives, as the game reads it (GET_ENTITY_ROTATION, in degrees
/// with RotationUnits), for the driver's samples (LiveVehicles::readDriver). The client creates the mailbox; a client
/// without it never reads one.
struct DriverAttitude {
    static constexpr auto channelName=L"OwnedVehicleAttitude1";
    static constexpr unsigned rotationValid = 1, pilotFlying = 2, pilotBoosting = 4;
    static constexpr unsigned hoverValid = 8, hoverShift = 16;  ///< Skyhook: bits 16-23 are its state byte (hover::State)
    // Local sound control only. Older writers leave the high byte at zero.
    static unsigned throttleBits(float throttle) {
        return std::isfinite(throttle) ? unsigned(std::clamp(throttle, 0.f, 1.f) * 255.f + .5f) << 8 : 0;
    }
    Id epoch{}, stamp{};
    unsigned interval{}, valid{};
    CarKey key{};
    float pitch{}, roll{};  ///< degrees: nose up, right side down positive (IN-GAME CHECK of the roll's sign)
};
struct VehicleIntent {
    // 2: DesiredCar carries velocity and time (0.2.41.1). 3: 32 cars, reserved fields (0.2.43). A client and game of
    // different releases see no cars.
    static constexpr auto channelName=L"OwnedVehicleIntent3";
    Id epoch{}, stamp{}, self{};
    unsigned interval{}, count{};
    std::array<DesiredCar,maxTrialCars> cars{};
    bool validFor(Id hostEpoch, unsigned hostInterval, Id now) const {
        if (!epoch || !interval || epoch!=hostEpoch || interval!=hostInterval || !self ||
            !stamp || stamp>now || now-stamp>1000 || count>cars.size()) return false;
        for(unsigned i=0;i<count;++i) {
            const auto &c=cars[i];
            if(!c.key.entity || !c.key.spawn || !c.key.incarnation || !c.key.session || !c.key.world ||
               c.key.session!=cars[0].key.session || c.key.world!=cars[0].key.world ||
               !c.model || !c.pose.valid()) return false;
            for(unsigned j=0;j<i;++j) if(cars[j].key.entity==c.key.entity) return false;
        }
        return true;
    }
};
// A missed update is not a stream-out. Preserve the resident tickets, never
// replay an expired command. A fresh empty roster or explicit withdrawal wins.
struct CarStreamGrace {
    Id lastGood{}, self{};
    bool holding{};
    bool wait(const VehicleIntent &in, Id hostEpoch, unsigned hostInterval, Id now,
              bool authorized, bool fresh, bool reset) {
        if (reset) *this = {};
        if (!authorized || !in.count || !in.self || in.epoch != hostEpoch ||
            in.interval != hostInterval || !hostEpoch || !hostInterval) {
            *this = {};
            return false;
        }
        if (fresh) {
            lastGood = now;
            self = in.self;
            holding = false;
            return false;
        }
        if (!lastGood || self != in.self || now < lastGood || now - lastGood > 3000) {
            *this = {};
            return false;
        }
        holding = true;
        return true;
    }
};
struct ActualCar {
    CarKey key{};
    NativePose pose{};
    Id model{};
    int seat{-2};
};
struct VehicleFeedback {
    static constexpr auto channelName=L"OwnedVehicleReadback2";  // 2: 32 cars (0.2.43)
    Id epoch{}, stamp{};
    unsigned interval{}, count{};
    bool available{};
    std::array<ActualCar,maxTrialCars> cars{};
    /// `empty`: a car this player was lent (super strength): nobody sits in it, its own driver's seat is not asked for.
    const ActualCar *driver(CarKey key, Id hostEpoch, unsigned hostInterval, Id now, bool empty = false) const {
        if(!available || epoch!=hostEpoch || interval!=hostInterval || !hostInterval || !stamp ||
           stamp>now || now-stamp>250 || count>cars.size()) return nullptr;
        for(unsigned i=0;i<count;++i)
            if(cars[i].key==key && cars[i].seat==(empty ? -2 : -1) && cars[i].model && cars[i].pose.valid()) return &cars[i];
        return nullptr;
    }
};
// ---- riding together (0.2.41: two players could not share a car) ------------------------------------------------
// A remote submission can fail transiently while the world streams. Retry
// only a proven empty reservation or an absent ticket, never a pending,
// retiring, quarantined or unreadable live car. Local failures go to F8.
struct VehicleRecovery {
    unsigned attempts{};
    std::uint64_t next{};
    bool retry(bool localAuthority, bool absent, bool refusedWhileReserved, std::uint64_t now) {
        if (localAuthority || (!absent && !refusedWhileReserved)) { next = 0; return false; }
        if (!next) next = now + (500ull << std::min(attempts, 5u));
        if (now < next) return false;
        next = 0;
        if (attempts < 5) ++attempts;
        return true;
    }
};
// ViceHook unseats an actor, not a seat number. Never bind a second seat while an old
// binding can still issue an asynchronous leave against that same actor.
template<class Seats> bool boundElsewhere(const Seats &seats, std::size_t destination, Id rider) {
    for (std::size_t i=0;i<seats.size();++i)
        if (i!=destination && seats[i].rider==rider) return true;
    return false;
}
inline bool passengerRetryAllowed(const DesiredCar &car, int nativeSeat) {
    return !(car.flags & carLocked) && nativeSeat>=0 && nativeSeat<int(maxTrialSeats)-1 &&
           !car.riders[std::size_t(nativeSeat+1)];
}
// A native exit is asynchronous, and can be interrupted by the driver
// shuffling, a collision or a new seat assignment. Only time failed calls
// for a current, server-released remote rider, never a local character.
struct RemoteExit {
    uint64_t since{};
    unsigned polls{};
    bool stuck(uint64_t now, bool local, bool stillAssigned) {
        if (local || stillAssigned || now < since) { *this = {}; return false; }
        if (!polls) since = now;
        return ++polls >= 5 && now - since >= 2500;
    }
};
// Every remote player the server seats in a car is a rider: its replica ped is held (no on-foot movement) for as long
// as the car's intent names it, whether or not its seat has been confirmed in this game yet. Before this a rider whose
// seat failed or was undone kept walking to the pose the server pins to the car, and stood on its roof.
template <class Lookup, class Hold> void holdRiders(const DesiredCar &car, Id self, Lookup ticketFor, Hold hold) {
    for (const Id rider : car.riders)
        if (rider && rider != self)
            if (const auto ticket = ticketFor(rider)) hold(ticket);
}
// The local player sits in a SixM car's seat that is not theirs (seatRefused below: a locked car, a seat another player
// holds): the client asks again (vehicle_client.hpp seatClaim); if the server still has not seated them after strayMs the
// game takes them out, again every strayRetryMs.
struct StrayWatch {
    static constexpr uint64_t strayMs = 5000, strayRetryMs = 3000;
    uint64_t since{}, next{};
    bool due(bool stray, uint64_t now) {
        if (!stray) { since = next = 0; return false; }
        if (!since) since = now;
        if (now < since + strayMs || now < next) return false;
        next = now + strayRetryMs;
        return true;
    }
};
// A car's pose as the game reads it (0.2.41.3): GET_ENTITY_HEADING gives 0 to 2 pi here, NativePose wants -pi to pi.
inline NativePose readCarPose(float x, float y, float z, float heading) {
    if (std::isfinite(heading)) heading = std::remainder(heading, 2.f * 3.14159265358979f);
    return {x, y, z, heading};
}
// Riders are held only while this game has their car: read within carGoneMs (0.2.41.1). Covers the local player's
// own entry animation, which fails a read for a moment.
inline constexpr uint64_t carGoneMs = 3000;
inline bool riderHoldable(uint64_t readAt, uint64_t now) { return readAt && now >= readAt && now - readAt <= carGoneMs; }
inline bool seatedBy(const DesiredCar &car, Id self) {
    return self && std::find(car.riders.begin(), car.riders.end(), self) != car.riders.end();
}
/// The seat the local player sits in is refused: the car is locked for them, or another player has that seat. A seat the
/// server merely does not list (its answer is late, it still thought them too far away, its seat list is not here yet) is
/// theirs: the client keeps asking and the server corrects its list. They were thrown out of empty cars for that.
inline bool seatRefused(const DesiredCar &car, int nativeSeat, Id self) {
    if (nativeSeat < -1 || seatedBy(car, self)) return false;
    if (car.flags & carLocked) return true;
    const auto seat = std::size_t(nativeSeat + 1);
    return seat < car.riders.size() && car.riders[seat] && car.riders[seat] != self;
}

// ---- getting into another player's car, GTA Online style (0.2.43 fix) -------------------------------------------------
// Two-client test 2026-12-18: F at another player's car made the local player shake his head. ViceHook locks
// the driver's door of a copy whose driver is another player (so the local game cannot jack them, VI-MP lesson 3) and
// the game's own F goes for the driver's door. Now F or G within entryRangeM of another player's (unlocked) car is a
// TASK_ENTER_VEHICLE for the seat entrySeat picks; the client then asks the server for that seat ("getin", which checks
// the lock and the seat), the server's seat list seats the player on every screen, and the stray watch takes them out
// if the server says no.
inline constexpr float entryRangeM = 6.f;
/// The native seat to enter (-1 driver, 0.. passengers), or -2 for none. `driverKey`: F (the driver's seat when it is
/// free; else a passenger seat, as GTA Online does); G: a passenger seat. `free[i]`: passenger seat i is free (the
/// server's seat list and the game agree), `passengers` how many the model has. `rightSide`: the player stands on the
/// car's right (front right 0 and rear right 2 first; on the left rear left 1 first).
inline int entrySeat(bool driverKey, bool driverFree, const bool *free, int passengers, bool rightSide) {
    if (driverKey && driverFree) return -1;
    static constexpr int right[] = {0, 2, 1}, left[] = {1, 0, 2};
    const int *order = rightSide ? right : left;
    for (int i = 0; i < 3; ++i)
        if (order[i] < passengers && free[order[i]]) return order[i];
    for (int seat = 3; seat < passengers; ++seat)
        if (free[seat]) return seat;
    return -2;
}
/// The passenger seats a copy really has (0.2.43 fix 2). `passengers`: GET_VEHICLE_MAX_NUMBER_OF_PASSENGERS, which said 5
/// for a two-seat car; `modelSeats`: GET_VEHICLE_MODEL_NUMBER_OF_SEATS (driver included; 0 or less: unknown),
/// the cap ViceHook also applies (VI-MP lesson 4); `doors` (null: unknown): _DOES_VEHICLE_HAVE_DOOR for doors 0..3. A car
/// with both front doors offers seats 0..2 only with their own door (the game's scripts test doors 1 and 3 before
/// TASK_ENTER_VEHICLE); seats past 2 (vans, buses) and doorless vehicles (bikes, boats) count as the game counts them.
/// Returns the passenger count; usable[i] for each.
inline int usableSeats(int passengers, int modelSeats, const bool *doors, bool *usable) {
    passengers = std::clamp(passengers, 0, int(maxTrialSeats) - 1);
    if (modelSeats > 0 && modelSeats - 1 < passengers) passengers = modelSeats - 1;
    const bool doorCar = doors && doors[0] && doors[1];
    // Audit 2: seats past 2 only on a car with a rear door or a known seat count (a two-door car whose count is unknown kept
    // the wrong 5 and offered seats 3 and 4, which it does not have).
    for (int i = 0; i < passengers; ++i) usable[i] = !doorCar || (i < 3 ? doors[i + 1] : (doors[2] || doors[3] || modelSeats > 0));
    return passengers;
}
/// Whether the player at (px, py) stands on the right of a car at (cx, cy) facing `heading` (native radians: the car's
/// forward is (-sin h, cos h), as GTA's entity heading).
/// 0.2.43 fix (in-game test 2026-12-18): F at another player's car gave TASK_ENTER_VEHICLE for the rear seat by a
/// planter, and the player never moved (no getting-in, twice): the owner's "stood outside the car with no way to sit".
/// An entry that has not started within startMs tries the seat on the other side once, then puts the player in a free
/// passenger seat directly (SET_PED_INTO_VEHICLE), as long as the player is still by the car.
enum class EntryStep { wait, done, otherSeat, warp, cancel };
inline constexpr std::uint64_t entryStartMs = 1500;
inline EntryStep entryStep(std::uint64_t sinceMs, bool started, unsigned retries, float distanceM) {
    if (started) return EntryStep::done;
    if (distanceM > entryRangeM + 2.f) return EntryStep::cancel;  // walked away: their choice
    if (sinceMs < entryStartMs) return EntryStep::wait;
    return retries == 0 ? EntryStep::otherSeat : EntryStep::warp;
}
inline bool onRightSide(float px, float py, float cx, float cy, float heading) {
    const float fx = -std::sin(heading), fy = std::cos(heading);
    const float dx = px - cx, dy = py - cy;
    return fx * dy - fy * dx < 0.f;  // the cross product's sign: negative to the right of forward
}
// ---- the entry guard (0.2.43 fix 2, two-client test 2026-12-18) ------------------------------------------------
// Evidence (the second game's log): F at the friend's car issued TASK_ENTER_VEHICLE for seat 1, yet the
// game went for the driver's seat (local_entering seat=-1), sat the player in the front passenger seat for a moment
// (getin 1) and then shuffled across to jack the replica driver (local_entering flags=3: jacking). ViceHook keeps the
// driver's door of a car another player drives locked on this game (VI-MP lesson 3), and GTA's own entry for the driver's
// seat then goes in through the passenger door and shuffles across: the shuffle jack. The jack failed, the player was out
// again (exit_confirmed, getout), and a third F did nothing. Twice in 54 s.
// The guard watches the local player's entry into a SixM car another player drives, every frame, whoever started it (our
// task, the game's own F, an auto shuffle): an entry aimed at the driver's seat or a jack is turned into an entry for a
// free passenger seat; a player already in a passenger seat who starts to shuffle or jack is put back in that seat; an
// entry that hangs (the player stands at the door) is cleared so F works again.
struct EntryGuard {
    /// An entry still not in the car after this long has hung: it is cleared (F then starts a new one).
    static constexpr std::uint64_t stuckMs = 10000;
    /// At most one correction this often, and at most maxRedirects redirects per entry (then the entry is cleared).
    static constexpr std::uint64_t gapMs = 750;
    static constexpr unsigned maxRedirects = 3;
    enum class Action { none, redirect, reseat, clear };
    std::uint64_t since{}, lastAction{};
    unsigned redirects{};
    /// One frame. `remoteDriver`: the server seats another player at the wheel of this car (whether or not this game has
    /// seated that player's replica yet: the driver's seat is theirs either way). `gettingIn`, `jacking`, `trySeat` (-2:
    /// none): the local player's entry as the game reports it; `seat`: the seat the local player sits in (-2: none).
    /// `ownTask`: SixM's own TASK_ENTER_VEHICLE for a passenger seat of this car runs. GET_SEAT_PED_IS_TRYING_TO_ENTER
    /// says -1 for the driver's seat and, in GTA V, for "not decided": on SixM's own passenger entry only a jack counts.
    Action step(bool remoteDriver, bool gettingIn, bool jacking, int trySeat, int seat, std::uint64_t now, bool ownTask = false) {
        if (!gettingIn && !jacking) {
            since = 0;
            redirects = 0;
            return Action::none;
        }
        if (!since) since = now;
        if (remoteDriver && (jacking || (trySeat == -1 && !ownTask && seat < 0))) {
            if (lastAction && now - lastAction < gapMs) return Action::none;
            lastAction = now;
            if (seat >= 0) return Action::reseat;  // seated as a passenger: stay there, no shuffle across
            if (redirects >= maxRedirects) {
                since = now;
                return Action::clear;
            }
            ++redirects;
            return Action::redirect;
        }
        if (seat < -1 && now - since >= stuckMs) {
            since = now;
            lastAction = now;
            return Action::clear;
        }
        return Action::none;
    }
};
/// F or G pressed while the player is still getting in (not seated) for at least this long: the hung entry is cleared and
/// a new one started.
inline constexpr std::uint64_t entryRetryMs = 2500;
/// ePedScriptConfigFlags 51 PCF_PreventAutoShuffleToDriversSeat (VISE ped-flags 1.0.2.1, literal hash verified; GTA V 184):
/// set on the local player while a car it uses has another player at the wheel.
inline constexpr int pcfPreventAutoShuffleToDriversSeat = 51;
/// A key going down (pressed) from its readings: true once per press.
struct KeyEdge {
    bool was{true};  ///< a key already down when reading starts is no press
    bool pressed(bool down) {
        const bool edge = down && !was;
        was = down;
        return edge;
    }
};
} // namespace sixm::larp
