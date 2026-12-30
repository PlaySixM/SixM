#pragma once
// C013: spawned vehicles as replicated world entities.
//
// The gameplay vehicle service (MSix VehicleService) owns vehicle records, spawn generations,
// seats, locks, damage and the driver's movement envelope. This module gives each spawn of a
// vehicle a world entity id (from World, never reused) and replicates it with the existing
// lifecycle records: Enter (with the vehicle's model key and spawn generation), Pose
// snapshots, LeaveScope and Destroy, per viewer visibility generations, same instance only.
//
// Authority: the session in the driver's seat controls the vehicle when it negotiated
// vehicleCapability. Each change of controller issues a new control grant, sent only to the
// controller (tag 7). The controller proposes samples as intents for the vehicle entity that
// name the grant, with increasing sequence and stamp; the gameplay service then checks seat,
// generation and instance (never speed since 0.2.41.6: a jump is a relocation, shown to viewers
// as a teleport). Samples from an earlier controller, an old grant or another session
// are refused. Without a controller the vehicle keeps its last accepted transform, at rest.
// Occupants' own markers follow the vehicle (see Server::step).
#include "protocol/codec.hpp"
#include <functional>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace sixm {

// A client that owns a vehicle deliberately ignores its compact poses.
// Deliver grant changes and flight transitions on the ordered full-pose path.
inline bool canBatchVehicle(const Message &m, const Velocity &velocity) {
    return m.kind == Kind::pose && m.hasVehicle && !m.vehicleControl && !m.vehicleReleased &&
           !m.hasFlightState && batchable(m.entity, velocity);
}

/// What became of a driver's sample on the gameplay side.
struct VehicleDriveResult {
    bool ok{};         ///< accepted: the vehicle is where the sample says
    bool relocated{};  ///< accepted as a relocation (a jump no driving explains)
    double jumpM{};    ///< how far the relocation took it
};

/// One spawned vehicle as the gameplay service sees it this tick.
struct SpawnedVehicle {
    std::string id;          ///< vehicle_id
    Id spawn{};              ///< spawn generation (never 0)
    Id modelKey{};           ///< 64-bit game model key, 0 when the model names no asset
    VehicleSample sample{};  ///< last accepted transform
    std::string instance;    ///< resolved instance name
    Id driver{};             ///< session in seat 0, 0 for none
    std::vector<Id> occupants;
    bool air{};              ///< a plane or helicopter: seen from further and streamed every tick
    std::uint8_t flightSpeed{};
    std::uint8_t hoverGrant{};  ///< a Skyhook ([hoverbike]): what its rider may do (hover::Grant flags), only with flightSpeed
};

struct VehicleEntity {
    Id entity{};
    std::string vehicleId;
    Id spawn{}, modelKey{};
    VehicleSample sample{};
    std::string instance;
    Id driver{};      ///< session in seat 0 (0: none), whether or not it controls
    Id controller{};  ///< session that may propose samples (0: none)
    Id control{};     ///< its grant (0: none)
    Id sequence{}, stamp{};
    Id changedTick{}; ///< tick of the last transform or control change
    /// Counts every transform or control change (0.2.41.6). A viewer was sent this change when its Seen::version is
    /// as high: a sample settled after this tick's poses (same tick number) still counts as news on the next tick,
    /// which changedTick alone missed (vehicles meant to go every tick went every other).
    Id version{};
    Id drivenTick{};  ///< tick the controller's last sample was accepted (0: none under this control grant)
    bool correction{};  ///< the controller's last sample was refused: its next pose carries teleport
    Id controlTick{};   ///< tick the current control grant was issued (0: none)
    Id sampledTick{};   ///< tick the controller's last sample reached the gameplay service, accepted or not (0: none under this grant)
    Id relocatedVersion{}; ///< version of the last relocation (a jump): a viewer sent an older version gets a teleport
    bool staleReleased{};  ///< staleDrivers() already reported this grant's silent controller
    std::set<Id> occupants;
    bool air{};
    std::uint8_t flightSpeed{};
    std::uint8_t hoverGrant{};
    /// Super strength (lend()): the player whose game runs this car while nobody sits in it, until when, and where it was.
    Id lentTo{}, lentUntil{}, lentEnds{};
    Pose lentAt{};
    bool lentHeld{};  ///< over its borrower's head now
    bool lentAir{};   ///< it was, and its borrower's game has not yet said that it is down again
    Id lentDown{};    ///< let go: on its way down until then
    float lentHigh{}; ///< how high it was when it was let go
    /// It came to rest on its side or its roof after a loan: the gameplay record keeps no attitude, this does.
    bool tossed{};
    float tossedPitch{}, tossedRoll{};
    /// Accepted transforms of the last two seconds, oldest first, with the tick each was
    /// accepted on: where the vehicle was when a shooter saw it (air combat lag compensation).
    std::deque<std::pair<Id, VehicleSample>> history;
};

/// What one viewer was sent.
struct VehicleScope {
    struct Seen {
        Id generation{}, sentTick{}, control{}, version{};
        bool flying{}, boosting{}, hasHover{};
        std::uint8_t hover{};
    };
    bool hoverbikes{};  ///< the viewer negotiated hoverbikeCapability: it is sent tags 25 and 26
    Id nextGeneration{};
    std::map<Id, Seen> visible;
    /// Vehicles this viewer rode, kept in scope until the tick given whatever the distance: the avatar's
    /// own position lags behind its car while it drives, so on getting out the car looked far away and was
    /// streamed out, deleted and re-created at the server pose (report 2026-12-14).
    std::map<Id, Id> rodeUntil;
};

struct VehicleCounters {
    std::uint64_t samples = 0, accepted = 0, refusedGrant = 0, refusedSequence = 0, refusedGameplay = 0, controlChanges = 0;
};

class VehicleWorld {
  public:
    /// Viewers within `enterRadius` (metres, same instance) see a vehicle; beyond
    /// `leaveRadius` it leaves their scope. Occupants always see their vehicle.
    explicit VehicleWorld(float enterRadius = 400, float leaveRadius = 440);
    /// Aircraft are seen within `enterRadius` and leave beyond `leaveRadius` (a dogfight spans
    /// kilometres), and every changed transform goes out each tick, not only with the 10 Hz
    /// snapshots. Radii below the ground ones are raised to them.
    void setAirRadius(float enterRadius, float leaveRadius);
    /// The transform of `entity` at `tick` (fractional), blended between the accepted samples
    /// around it, within the kept history. nullopt: unknown entity or tick outside the history.
    std::optional<VehicleSample> sampleAt(Id entity, double tick) const;
    /// Ticks of history kept per vehicle.
    static constexpr Id historyTicks = 40;

    /// Reconciles the entities with the spawned vehicles. `allocate` returns a new world
    /// entity id; `canControl` tells whether a session negotiated vehicleCapability.
    /// Returns the (vehicle_id, entity) links created and the vehicle ids that went away.
    struct SyncResult {
        std::vector<std::pair<std::string, Id>> linked;
        std::vector<std::string> unlinked;
        /// Loans that ended with the car in the air (its borrower left, was put elsewhere, or its game fell silent): no game brings it down, so
        /// it goes back to where it was taken from.
        struct Back { std::string vehicle; Id spawn{}, entity{}; Pose pose; };
        std::vector<Back> back;
    };
    SyncResult sync(const std::vector<SpawnedVehicle> &spawned, const std::function<Id()> &allocate,
                    const std::function<bool(Id)> &canControl, Id tick);

    /// First check of a driver's intent for a vehicle entity: the sender must be its
    /// controller and name the current grant, with a newer sequence and stamp. Returns the
    /// entity to validate with the gameplay service, or nullptr (counted).
    const VehicleEntity *propose(Id session, const Message &m);
    /// The gameplay service accepted (true) or refused (false) the proposal `m` for `entity`.
    void settle(Id entity, const Message &m, bool accepted, Id tick);

    /// Lifecycle and snapshot records for one viewer at `origin` in `instance`. `snapshots`: a snapshot tick (every
    /// visible vehicle that moved). `fullRateRadius` (0.2.41.1, 0: none): on the ticks between snapshots, a vehicle that
    /// moved within this many metres of the viewer (and the one it rides) is sent too; the vehicle the viewer controls
    /// keeps the snapshot rate.
    /// `chosen` (smooth sync D, adaptiveRateCapability): the vehicles whose pose goes out this tick (the rate scheduler's
    /// pick) instead of the snapshot / full-rate / aircraft rules; a control change, the controller's own rules and a
    /// relocation still go out at once.
    std::vector<Message> observe(Id viewer, const Pose &origin, const std::string &instance, VehicleScope &scope, bool snapshots,
                                 Id tick, float fullRateRadius = 0, const std::set<Id> *chosen = nullptr) const;

    /// Super strength (server/power_moves.hpp): hands a car with nobody in it to this player's game, which then sends its
    /// samples as a driver's does, for `ticks`, and after that until it has come to rest (at most loanExtraS more). Asked again by
    /// the same player it lasts longer. False: somebody sits in it, it flies, it is another player's loan, or this player
    /// has loansEach already. Ends at once when somebody gets in, or when the borrower drives or may not control.
    bool lend(Id entity, Id session, Id tick, Id ticks, unsigned hz);
    /// A lent car is taken over its borrower's head, or let go: then the loan is only for its way down.
    void carried(Id entity, bool held, Id tick, unsigned hz);
    static constexpr std::size_t loansEach = 4;
    static constexpr unsigned loanExtraS = 8;
    /// A borrowed car's samples further from where it stood are refused: held for power::holdMs by somebody flying at the fastest, and thrown.
    static constexpr float loanReachM = 2700.f, loanMps = 100.f;
    /// Whether a borrower's sample may be taken: not faster than loanMps since the last one (a carried car reports no speed of
    /// its own, and after a stall it may be far), and not carried off across the map.
    bool lentAllows(Id entity, const VehicleSample &to, Id tick, unsigned hz) const;

    /// The vehicle a session sits in, if any.
    const VehicleEntity *seatOf(Id session) const;
    /// Whether a session's avatar rides with its vehicle: every occupant except a driver whose
    /// client drives by avatar (no vehicle support; [vehicles] track_driver_pose).
    bool rides(Id session) const;
    /// Whether a session's avatar is held at its vehicle this tick: a rider (rides()), except a controlling driver
    /// whose client has sent no accepted sample for `staleTicks`. That client no longer drives the car (it lost or
    /// removed it while the player went on, report 0.2.40: the server kept the player at the parked car 46 m
    /// from a race start), so its avatar follows the player's own movement again.
    bool holds(Id session, Id tick, Id staleTicks) const;
    /// Whether `to` is a jump from the vehicle's last accepted transform at `tick` (`hz` ticks a second): further than
    /// relocateSlackM plus twice the distance its speed (before or after) covers in the time since. False for an
    /// unknown vehicle.
    static constexpr float relocateSlackM = 20.f;
    bool isJump(Id entity, const VehicleSample &to, Id tick, unsigned hz) const;
    /// The vehicle was relocated at `tick` (a teleport, a respawn, a burst no driving explains): every viewer gets its
    /// next pose as a teleport (its replica is placed there instead of driving across), and the lag compensation
    /// history starts again (no blend across the jump).
    void noteRelocated(Id entity, Id tick);
    /// A vehicle faster than this (m/s) goes to every viewer on every tick it moved, as an aircraft does (0.2.41.6:
    /// a boosted car or a jet covers 5+ m a tick).
    static constexpr float fastMps = 30.f;
    /// Controllers that stopped driving their vehicle: no sample for `silentTicks` after one arrived under the
    /// grant, or none at all for `neverTicks` since the grant. Each grant's controller is reported once
    /// (session, vehicle_id); the server then frees the seat so no stale driver stays at a frozen car (0.2.41).
    std::vector<std::pair<Id, std::string>> staleDrivers(Id tick, Id silentTicks, Id neverTicks);
    const std::map<Id, VehicleEntity> &entities() const { return entities_; }
    const VehicleCounters &counters() const { return counters_; }

  private:
    float enter_, leave_;
    float airEnter_{}, airLeave_{};
    void remember(VehicleEntity &e, Id tick);
    bool keepsLoan(const VehicleEntity &e, const std::function<bool(Id)> &canControl, Id tick) const;
    std::map<Id, VehicleEntity> entities_;    // by entity
    std::map<std::string, Id> byVehicle_;     // vehicle_id -> entity
    Id nextControl_{1};
    std::size_t maxVehicles_ = 4096;  // entities kept; more spawns are not replicated
    VehicleCounters counters_;
};

} // namespace sixm
