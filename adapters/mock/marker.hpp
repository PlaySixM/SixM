#pragma once
#include "adapters/contract/adapter.hpp"
#include <functional>
#include <map>
#include <set>
#include <string>
namespace sixm {
class MarkerAdapter : public Adapter {
    bool limited, started{};
    float pace;
    bool gaitTrial;
    Id next{}, origin{};
    std::map<Handle, Pose> poses;
    // C013: vehicle replicas, and the vehicles this client drives (a scripted circuit at driveSpeed m/s).
    std::map<Handle, VehicleSample> vehicles;
    struct Driven {
        VehicleSample sample;
        Id at{}, since{};
        bool jumped{};
    };
    std::map<Id, Driven> driven;
    float driveSpeed{}, jumpM{};
    std::string hoverDoes;
    std::map<Id, std::uint8_t> hoverMay;
    Id hoverNext{};
    std::uint32_t hoverSerial{};
    std::vector<hover::Ask> hoverFell;
    // Super strength (client/headless_moves.hpp): a player's car this client was lent, over its head or thrown.
    struct Loose { VehicleSample sample; Id at{}; bool held{}; };
    std::map<Id, Loose> loose;
    std::map<Id, Handle> carHandles;
    std::set<Id> controlled;
    std::optional<VehicleSample> looseCar(Id entity);
    std::optional<LocalObservation> readLocal() const override;
    // Smooth sync B: the walk input() describes, integrated from the server's first pose of this player.
    struct Track {
        bool anchored{};
        Pose at{};
        Id lastMs{};
    } track;
    std::string trial;
    Id trialStart{};
    PlayerState trialState{};
    Id trialSince{};
    pstate::Reports trialReports;
    struct PowerTrial {
        bool on{}, flies{}, stands{}, holds{}, wasFlying{};
        std::uint8_t was{};  ///< the active bits last reported
        std::optional<PowerAim> shines;
        power::BeamEnergy energy;
        Id startMs{}, lastMs{};
        float mps{};
        std::uint16_t serial{};
        Id since{}, nextTrace{};
        std::optional<Pose> goal;
        power::Reports reports;
    } powerRun;
    power::ClientGrant powerGrant{};
    std::map<Handle, PowerState> shownPowers;
    std::optional<LocalSample> trialFlight(Id elapsedMs) const;

  public:
    explicit MarkerAdapter(bool limited = false, bool walking = false, bool exerciseGait = false, bool standing = false)
        : limited(limited), pace(standing ? 0.f : walking ? 0.15f : 1.f), gaitTrial(exerciseGait) {}
    Descriptor describe() const override;
    void start() override;
    Motion input(Id elapsedMs) override;
    std::optional<LocalSample> localSample(Id elapsedMs, const Pose *server) override;
    Handle create(Pose pose) override;
    void present(Handle handle, Pose pose) override;
    void retire(Handle handle) noexcept override;
    void stop() noexcept override;
    void loseWorld() noexcept;
    void loadWorld();
    const auto &bindings() const { return poses; }
    // C013
    Handle createVehicle(const VehicleIdentity &identity, const VehicleSample &sample) override;
    void presentVehicle(Handle, const VehicleSample &sample) override;
    void retireVehicle(Handle) noexcept override;
    void vehicleControl(Id entity, Handle, bool controlled) override;
    std::optional<VehicleSample> controlledVehicle(Id entity, Handle, const VehicleSample &last) override;
    void correctVehicle(Id entity, Handle, const VehicleSample &sample) override;
    /// Stand-in readback: the engine loses 40 a second while driven; the model key echoes the
    /// replica's, as a runtime that read back the right model would.
    std::optional<VehicleCondition> vehicleCondition(Id entity, Handle) override;
    std::map<Id, Id> driveStarted, vehicleModels;  // entity -> ms, entity -> model key
    /// Drives a controlled vehicle round a circuit at `speedMps` (0: reports nothing).
    /// `jumpAfterM` (0.2.41.6): 3 s after a car is first driven, the game moves it this far ahead at once (a teleport).
    void driveVehicles(float speedMps, float jumpAfterM = 0) { driveSpeed = speedMps; jumpM = jumpAfterM; }
    const auto &vehicleBindings() const { return vehicles; }
    // Skyhook (tests/hoverbike-e2e.ps1, --hover-trial): a granted hoverbike lifts off and flies the circuit; "fire" sends
    // homing rockets at the other vehicle with the lowest entity, "flares" drops flares.
    void hoverTrial(std::string what) { hoverDoes = std::move(what); }
    void vehicleHover(Id entity, Handle, std::uint8_t flags) override { hoverMay[entity] = flags; }
    std::vector<hover::Ask> takeHoverAsks() override;
    std::map<Id, VehicleSample> carsShown() const;
    bool controlsCar(Id entity) const { return controlled.contains(entity); }
    /// False until this client controls the car.
    bool carryCar(Id entity, const Pose &at);
    bool launchCar(Id entity, float vx, float vy, float vz);
    // 0.2.44 player states (tests/player-states.ps1): a scripted state for this player (--state-trial): a posture name
    // ("dead", "ragdoll", ...), "scenario:<hex hash>", "hold" (carry the replica with the lowest entity) or "cycle"
    // (crouch, scenario, ragdoll, getting up, normal, 1.5 s each). Starts 1.5 s after the first intent; "" none.
    void stateTrial(std::string spec) { trial = std::move(spec); }
    Handle createReplica(Id session, Id entity, Id generation, Pose pose) override;
    std::optional<PlayerState> localState(Id nowMs) override;
    void presentState(Handle, const PlayerState &, bool rebase) override;
    /// Powers (tests/powers-e2e.ps1): a scripted flight for this player (--power-trial): "fly:<start ms>:<ms>:<m/s>" takes off
    /// from where it stands, circles and lands there; "stand" stays where it is; "watch" only looks. Both print where players are ten times a second
    /// (power_track), and what they are shown (power_presented), on the machine's own clock.
    void powerTrial(const std::string &spec);
    /// Something is over this player's head now (client/headless_moves.hpp).
    void trialHolds(bool on) { powerRun.holds = on; }
    void trialShines(std::optional<PowerAim> aim) { powerRun.shines = aim; }
    /// "stand": walks there at 8 m/s, up to 1.5 m from it.
    void trialGoal(std::optional<Pose> at) { powerRun.goal = at; }
    /// Through its gate (client/headless_hex.hpp): it stands there from now on.
    void trialStep(Pose to) { track.at = to; }
    std::map<Id, Pose> playersShown() const {  ///< by entity, itself too
        std::map<Id, Pose> out;
        for (const auto &[h, entity] : replicaEntities)
            if (const auto at = poses.find(h); at != poses.end()) out[entity] = at->second;
        return out;
    }
    std::optional<PowerState> localPower(Id nowMs) override;
    void presentPower(Handle, const PowerState &, bool rebase) override;
    void presentAim(Handle, const PowerAim &) override;
    std::optional<PowerAim> localAim(Id) override { return powerRun.was & PowerState::beam ? powerRun.shines : std::nullopt; }
    void setPowerGrant(const power::ClientGrant &g) override { powerGrant = g; }
    void replicasPresented() override;
    /// SixM Arcade (client/arena_trial.hpp): where this player's body is, and the car it drives; unset: as without arenas.
    std::function<std::optional<LocalSample>(Pose from)> body;
    std::function<std::optional<VehicleSample>(Id entity, const VehicleSample &last)> drives;
    std::map<Id, Id> replicaGenerations;  ///< mock: by entity
    std::map<Handle, Id> replicaEntities;  ///< mock: which entity each replica handle shows
    unsigned statesPresented{}, stateRebases{};
};
} // namespace sixm
