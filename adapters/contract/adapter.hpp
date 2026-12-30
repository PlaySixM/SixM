#pragma once
#include "shared/types.hpp"
#include "shared/vehicle.hpp"
#include "shared/weapon_state.hpp"
#include "shared/player_state.hpp"
#include "shared/hover_rocket.hpp"
#include "shared/power_moves.hpp"
#include "shared/power_beam.hpp"
#include "shared/power_state.hpp"
#include "shared/hex_power.hpp"
#include <compare>
#include <limits>
#include <optional>
#include <vector>
namespace sixm {
inline constexpr unsigned adapterMajor = 2;
struct Descriptor {
    std::string_view name;
    unsigned major, minor;
    Id capabilities;
};
struct Handle {
    Id world{}, slot{};
    auto operator<=>(const Handle &) const = default;
    explicit operator bool() const { return world != 0; }
};
struct LocalObservation {
    Pose pose;
    Id timestampMs;
    Id world;
};
enum class WorldEvent { lost, ready };
class WorldListener {
  public:
    virtual void worldChanged(WorldEvent event, Id generation) noexcept = 0;

  protected:
    ~WorldListener() = default;
};
class Adapter {
    WorldListener *listener{};
    Id sequence{}, current{};

  protected:
    // The implementation releases its owned host resources before announcing loss.
    void worldLost() noexcept {
        if (!current)
            return;
        auto expired = current;
        current = 0;
        if (listener)
            listener->worldChanged(WorldEvent::lost, expired);
    }
    void worldReady() {
        if (current)
            throw std::logic_error("world already available");
        if (sequence == std::numeric_limits<Id>::max())
            throw std::overflow_error("world generation exhausted");
        current = ++sequence;
        if (listener)
            listener->worldChanged(WorldEvent::ready, current);
    }
    virtual std::optional<LocalObservation> readLocal() const = 0;

  public:
    Adapter() = default;
    Adapter(const Adapter &) = delete;
    Adapter &operator=(const Adapter &) = delete;
    virtual ~Adapter() = default;
    Id world() const noexcept { return current; }
    void subscribe(WorldListener &l) {
        if (listener)
            throw std::logic_error("world listener already attached");
        listener = &l;
    }
    void unsubscribe(WorldListener &l) noexcept {
        if (listener == &l)
            listener = nullptr;
    }
    std::optional<LocalObservation> observeLocal() const {
        if (!current)
            return {};
        auto o = readLocal();
        if (!o || o->world != current || !std::isfinite(o->pose.x) || !std::isfinite(o->pose.y) ||
            !std::isfinite(o->pose.z) || !std::isfinite(o->pose.heading) || std::abs(o->pose.heading) > 180)
            return {};
        return o;
    }
    virtual Descriptor describe() const = 0;
    virtual void start() = 0;
    virtual Motion input(Id elapsedMs) = 0;
    virtual Handle create(Pose pose) = 0;
    virtual void present(Handle handle, Pose pose) = 0;
    virtual void retire(Handle handle) noexcept = 0;
    virtual void stop() noexcept = 0;
    // The local adapter may need the authoritative identity to deduplicate a host request.
    virtual bool takeLocalJump() { return false; }
    // A server replica left scope. A local world reload retains its desired appearance.
    virtual void forgetPeer(Id, Id) {}
    /// A zero event cancels any outstanding takeoff on relocation.
    virtual void presentJump(Handle, Id) {}
    /// Smooth sync (0.2.43): a remote player's presented pose with the velocity of the presented track at it (world
    /// units per second; zero while held or stopped). The default presents the pose alone.
    virtual void presentMoving(Handle handle, Pose pose, Velocity) { present(handle, pose); }
    /// After each presentation pass over the remote players (every client frame): a binding that batches what it was
    /// given hands it on now.
    virtual void replicasPresented() {}
    /// Smooth sync B (playerSampleCapability): the local player's position and velocity as the game has them now, in
    /// the server frame (metres, clockwise degrees, m/s), for the movement intent's tag 11; nullopt: none (the intent
    /// then goes without it, as before). `elapsedMs`: as input()'s; `server`: the server's latest pose of this player,
    /// if one arrived (a binding without its own position anchors on it).
    struct LocalSample {
        Pose pose{};
        Velocity velocity{};
    };
    virtual std::optional<LocalSample> localSample(Id /*elapsedMs*/, const Pose * /*server*/) { return std::nullopt; }
    virtual Handle createReplica(Id, Id, Id, Pose pose) { return create(pose); }
    virtual void setPlayerName(Handle, std::string_view, Id) {}
    /// 0.2.43 weapon sync (weaponCapability): another player's weapon state as the server checked it. `rebase`: a new
    /// replica or a teleport, so the counters are a new baseline (no burst of old shots). The default shows nothing.
    virtual void presentWeapon(Handle, const WeaponState &, bool /*rebase*/) {}
    /// The local player's weapon state for this movement intent (nullopt: none to send now). `nowMs`: the session clock.
    virtual std::optional<WeaponState> localWeapon(Id /*nowMs*/) { return std::nullopt; }
    /// 0.2.44 player states (playerStateCapability): another player's posture, scenario and carry link as the server
    /// checked it, its age included. `rebase`: a new replica (or one made again): the state is a baseline, shown as it is
    /// now rather than replayed. The default shows nothing.
    virtual void presentState(Handle, const PlayerState &, bool /*rebase*/) {}
    /// The local player's state for this movement intent (nullopt: none to send now). `nowMs`: the session clock.
    virtual std::optional<PlayerState> localState(Id /*nowMs*/) { return std::nullopt; }
    /// Powers (powersCapability, shared/power_state.hpp): another player's state as the server checked it, handed over when
    /// the replica is drawn at the time it belongs to; what this player does now; and what the server granted this player.
    virtual void presentPower(Handle, const PowerState &, bool /*rebase*/) {}
    virtual std::optional<PowerState> localPower(Id /*nowMs*/) { return std::nullopt; }
    /// Heat vision (shared/power_beam.hpp): where another player's beam goes, with that player's body; the local one's, while it is on.
    virtual void presentAim(Handle, const PowerAim &) {}
    virtual std::optional<PowerAim> localAim(Id /*nowMs*/) { return std::nullopt; }
    virtual void setPowerGrant(const power::ClientGrant &) {}
    /// Super strength (shared/power_moves.hpp): what the server told of a move near this player, and the moves this player
    /// asks for now (positions in the server's frame). `received`: the client's clock in milliseconds.
    virtual void moveBegun(const power::MoveStart &) {}
    virtual void moveLanded(const power::MoveImpact &) {}
    virtual void moveRefused(const power::MoveRefused &) {}
    virtual std::vector<power::MoveUse> takeMoves() { return {}; }
    /// The hexlord's powers (hexCapability, shared/hex_power.hpp): the server's word, and what this player asks for now.
    virtual void hexBolt(const hex::Bolt &) {}
    virtual void hexShown(const hex::Shown &) {}
    virtual void hexEnded(const hex::Ended &) {}
    virtual void hexStruck(const hex::Struck &) {}
    virtual void hexRefused(const hex::Refused &) {}
    virtual void hexOwn(const hex::Own &) {}
    virtual std::vector<hex::Ask> takeHexAsks() { return {}; }

    // C013 networked vehicles (client/vehicle_replicas.hpp). The defaults present no vehicle and
    // drive none, so an adapter without vehicle support still joins a vehicle server.
    struct VehicleIdentity {
        Id entity{}, modelKey{}, spawn{};  ///< world entity, 64-bit game model key (0: none), spawn generation
    };
    /// Creates a vehicle replica of the model at `sample`; an empty handle when it cannot. The
    /// title creates vehicles asynchronously: a binding may return a reservation (a C006
    /// lifecycle ticket) at once, ignore presentVehicle until the vehicle exists, and release the
    /// reservation on retireVehicle whether or not creation finished.
    virtual Handle createVehicle(const VehicleIdentity &, const VehicleSample &) { return {}; }
    virtual void presentVehicle(Handle, const VehicleSample &) {}
    /// After each presentation pass over the vehicles (every client frame): a binding that batches what it was given
    /// hands it on now.
    virtual void vehiclesPresented() {}
    virtual void retireVehicle(Handle) noexcept {}
    /// This client now drives (true) or no longer drives (false) the vehicle `handle`: the local
    /// game simulates it instead of following presented samples.
    virtual void vehicleControl(Id /*entity*/, Handle, bool) {}
    virtual void vehicleFlight(Id /*entity*/, Handle, std::uint8_t /*speed*/) {}
    /// Skyhook hoverbike (hoverbikeCapability): what the server allows its rider (hover::Grant flags). After vehicleFlight.
    virtual void vehicleHover(Id /*entity*/, Handle, std::uint8_t /*flags*/) {}
    /// Its rockets and flares: what the server told, and what the local game asks (each once, for the server).
    virtual void hoverLaunched(const hover::Launch &) {}
    virtual void hoverFlares(const hover::Decoy &) {}
    virtual void hoverEnded(const hover::End &) {}
    virtual void hoverAmmo(const hover::Ammo &) {}
    virtual void hoverRefused(const hover::Refused &) {}
    virtual std::vector<hover::Ask> takeHoverAsks() { return {}; }
    /// The driven vehicle's transform in the local game (`last`: the server's latest), or nullopt.
    virtual std::optional<VehicleSample> controlledVehicle(Id /*entity*/, Handle, const VehicleSample & /*last*/) { return std::nullopt; }
    /// The server refused this client's samples: put the driven vehicle back at `sample`.
    virtual void correctVehicle(Id /*entity*/, Handle, const VehicleSample &) {}
    /// What the local game reads for the driven vehicle: damage per part (0-1000), whether it
    /// is wrecked, and the game model key of the vehicle actually shown (0: unknown).
    struct VehicleCondition {
        int engine = 1000, body = 1000, tank = 1000;
        bool wrecked{};
        Id modelKey{};
        bool operator==(const VehicleCondition &) const = default;
    };
    virtual std::optional<VehicleCondition> vehicleCondition(Id /*entity*/, Handle) { return std::nullopt; }
};
} // namespace sixm
