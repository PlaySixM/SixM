#pragma once
#include "adapters/contract/adapter.hpp"
#include "protocol/codec.hpp"
#include <deque>
#include <map>
#include <vector>
#include <string>
namespace sixm {
struct Sample {
    Id tick;
    Pose pose;
    /// Smooth sync B (playerSampleCapability): the player's velocity at this pose (m/s), when the server sent one.
    Velocity velocity{};
    bool moving{};  ///< velocity is known (tag 11): the replica follows a curve through the velocities
};
struct Replica {
    Handle handle;
    Id generation;
    std::deque<Sample> samples;
    std::string playerName;
    Id player{}, lastJumpTick{}, pendingJumpTick{};
    /// The sample just before samples.front() (0.2.41): the velocity for a short dead reckoning when the next
    /// snapshot is late. tick 0: none.
    Sample before{};
    /// 0.2.42 desync counters (Replicas::report). `guess`: the last pose drawn past the newest snapshot (dead
    /// reckoning or holding), so the snapshot that comes after it shows how far off the guess was.
    struct Counts {
        unsigned frames{}, late{}, held{}, teleports{}, corrections{};
        unsigned movingFrames{}, movingLate{}, movingHeld{};
        double movingLeadTicks{};
        double leadTicks{}, correctionM{};
        float correctionMaxM{};
    } counts;
    double guessTick{};  // 0: no guess
    Pose guessPose{};
    Velocity guessVelocity{};
    // Smooth sync B: what was drawn last (pose and velocity), and the error between it and the track after newer samples
    // arrived during dead reckoning, decaying (as client/vehicle_replicas.cpp does for cars).
    Pose shown{}, predictionError{};
    bool predicted{}, reconcile{};
    struct SmoothCounts {
        unsigned frames{}, velocityChecks{};
        double errorM{}, velocityError{};
        float errorMaxM{};
    } smoothCounts;
    /// 0.2.43 weapon sync: the latest weapon state the server sent for this player (hasWeapon: one was sent), handed to
    /// the adapter on arrival; `weaponRebase` until the adapter has the replica (a new one gets the state as a baseline).
    bool hasWeapon{}, weaponRebase{};
    WeaponState weapon{};
    /// 0.2.44 player states: the latest state the server sent for this player (hasState: one was sent), handed to the
    /// adapter on arrival and again when the replica is made again (a world reload) as a baseline.
    bool hasState{};
    PlayerState state{};
    /// Powers: the state shown now, and the ones whose moment has not been drawn yet. A take-off is shown when the replica
    /// is drawn at that tick (it is drawn 100 ms or more in the past), not on arrival: else it would lie down before it
    /// leaves the ground.
    bool hasPower{};
    PowerState power{};
    std::vector<std::pair<Id, PowerState>> pendingPowers;
    static constexpr std::size_t maxPendingPowers = 16;
    std::optional<PowerAim> aim;  ///< the last one shown
    std::vector<std::pair<Id, PowerAim>> pendingAims;
    static constexpr std::size_t maxPendingAims = 40;
};
/// How far past its newest snapshot a remote is carried on at its last velocity (ticks; 3 = 150 ms at 20 Hz). Past it,
/// the remote holds still until the next snapshot. The last two snapshots must be at most maxReckonGap ticks apart.
inline constexpr double maxReckonTicks = 3;
inline constexpr Id maxReckonGap = 4;
/// Smooth sync B: a replica with velocities is carried on for at most this long past its newest sample, then held; an
/// error after newer samples arrive decays with this half-life (at least errorRate m/s, half the speed when faster),
/// as cars do. Two samples further apart than hermiteGapS are joined by a straight line (their velocities are too old
/// to bend the curve with).
inline constexpr float smoothReckonS = .25f, errorHalfLifeS = .16f, errorRateMps = 3.f, hermiteGapS = .5f;
class Replicas final : private WorldListener {
    Adapter &adapter;
    Id session;
    Id activeWorld;
    unsigned tickRate;  ///< snapshot ticks per second: turns the presented track's per-tick velocity into per-second
    Id lifecycleTick{};
    std::map<Id, Id> retiredThisTick;
    std::map<Id, Replica> entities;
    double renderedTick{};
    Id renderedMs{};
    void worldChanged(WorldEvent event, Id generation) noexcept override;

  public:
    Replicas(Adapter &a, Id s, unsigned ticksPerSecond = 20)
        : adapter(a), session(s), activeWorld(a.world()), tickRate(ticksPerSecond ? ticksPerSecond : 20) {
        adapter.subscribe(*this);
    }
    Replicas(const Replicas &) = delete;
    Replicas &operator=(const Replicas &) = delete;
    ~Replicas();
    void apply(const Message &m);
    /// Presents every remote at `tick` with the velocity of the drawn track there (Adapter::presentMoving), then
    /// Adapter::replicasPresented once.
    /// `nowMs`: the client clock for the decay of prediction errors (0: millis()).
    void render(double tick, Id nowMs = 0);
    /// 0.2.42: one "replica_stats" line every reportMs (empty otherwise), per remote player: frames drawn
    /// late (past the newest snapshot, dead-reckoned) and held (past the reckoning limit: frozen), the mean
    /// buffer lead (newest snapshot tick minus the drawn tick, ms), teleports, and how far the late guesses were
    /// from where the next snapshot put the player (corrections, mean and max metres). `delayMs`/`jitterMs`: the
    /// render clock's.
    static constexpr Id reportMs = 10000;
    std::string report(Id now, unsigned hz, double delayMs, double jitterMs, unsigned snaps);
    Id reportedAt{};
    const auto &visible() const { return entities; }
};
} // namespace sixm
