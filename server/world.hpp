#pragma once
#include "protocol/codec.hpp"
#include "server/weapon_rules.hpp"
#include "server/player_states.hpp"
#include "server/power_track.hpp"
#include <algorithm>
#include <bit>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <vector>
namespace sixm {
struct Grant {
    Id session, player, entity, version;
};
struct Marker {
    Grant grant;
    Pose pose{};
    Motion motion{};
    Id sequence{}, stamp{}, lastInputTick{}, lastJumpTick{};
    /// 0.2.41.3: tick + 1 of the last relocation (relocate(); 0: never). Poses within relocationTicks() of it go out
    /// flagged as a teleport, so viewers place the replica there instead of interpolating across the jump.
    Id relocatedTick{};
    Id landUntilTick{};  ///< until then a jump straight up or down is that move's end (World::sample): the ground had to load
    std::string instance;
    float speedMps{}; // Displacement during the most recently completed simulation step.
    /// 0.2.43 weapon sync: the player's checked weapon state (server/weapon_rules.hpp), from its intents' tag 12.
    weapons::Track weapon;
    /// 0.2.43 shared traffic: what the player is doing with a shared car (tag 17 on its intents), forwarded on its poses.
    EnteringState entering{};
    Id enteringMs{};
    Id intentMs{};  ///< when an intent of a client with shared traffic last came, with or without that report
    /// 0.2.44 player states: the player's checked posture, scenario and carry link (tag 19 on its intents).
    pstates::Track state;
    /// Powers: what the player does with a granted power, as others see it (tag 23 on its intents, server/power_track.hpp).
    powers::Track power;
    /// 0.2.44: the player's game stopped being ready for a moment (a body change, a death, a pause, a loading screen) and
    /// it may come back where it was (C016 resume): the marker stays in the world, still, so nobody's replica of it is
    /// destroyed and made again, and its own view is kept (World::hold, World::resume).
    bool held{};
    /// Smooth sync B (playerSampleCapability, World::sample): the game's own position and velocity of the player, the
    /// tick it was taken on (0: the marker follows intents, as before) and the client stamp / server time it came with.
    Pose samplePose{};
    Velocity velocity{};
    Id sampleTick{}, sampleMs{};
    std::int64_t sampleTime{};    ///< the last sample's client time, as far as the server's clock allows (ms)
    double clockOffset{};         ///< client stamp minus server ms, rising at most clockDrift (stamps cannot run ahead)
    float sampleSlack{};          ///< metres of slack left (refills at sampleSlackMps up to sampleSlackM)
    Pose rawPose{};               ///< the last sample as the client sent it (jumps are measured between these)
    /// Sync timing (World::step(nowMs)): the server time the last sample is taken to be true at (its arrival, less how
    /// much later than the sender's best it arrived), the sender's stamp-to-server offset that lateness is measured
    /// against (timing only: the movement envelope keeps clockOffset), and the smoothed time between its samples (s).
    Id sampleAtMs{};
    double timingOffset{};
    bool timingKnown{};
    float sampleEveryS{};
    Id jumpHoldMs{};              ///< server ms a jump began holding the marker (0: none); a relocation ends it
    bool sampled{};     ///< the marker follows samples (step() reckons from samplePose at most sampleReckonS)
    bool sampleBase{};  ///< samplePose/sampleTime/sampleMs/clockOffset are a baseline for the next sample's envelope
    std::uint64_t samplesClamped{};
    // The adaptive scheduler sends unchanged players only once a second.
    // A stop, takeoff, posture change or seat transition can happen without
    // changing position. Use the actual velocity sent, including expiry.
    std::uint64_t presentationVersion(Velocity v) const {
        std::uint64_t h = 1469598103934665603ull;
        const auto mix = [&](std::uint64_t value) { h = (h ^ value) * 1099511628211ull; };
        for (float f : {pose.x, pose.y, pose.z, pose.heading, v.x, v.y, v.z})
            mix(f == 0.f ? 0u : std::bit_cast<std::uint32_t>(f));
        mix(lastJumpTick);
        mix(state.changedMs);
        mix(power.changedMs);
        mix(entering.car);
        mix(entering.flags);
        mix(std::uint8_t(entering.seat));
        return h;
    }
};
/// What World::sample did with a player sample.
enum class SampleVerdict { accepted, clamped, refused };
/// Smooth sync D (adaptiveRateCapability): how a viewer's player interest works.
struct ObserveOptions {
    float enterM = 50, leaveM = 60;
    size_t maxOthers = std::numeric_limits<size_t>::max();  ///< others in view at most (nearest first)
    /// The entities whose pose goes out this tick (the rate scheduler's pick), instead of the snapshot / full-rate rule.
    const std::set<Id> *chosen = nullptr;
    Id nowMs{};  ///< server monotonic clock, for expiring checked weapon aim
    const std::set<Id> *coRiders = nullptr;  ///< occupants of this viewer's own vehicle
    bool threatenedBy(const Marker &other, Id viewer) const {
        const auto &weapon = other.weapon;
        return !other.held && weapon.seen && weapon.aimTarget == viewer &&
               (weapon.shown.flags & WeaponState::aiming) && weapon.aimMs &&
               nowMs >= weapon.aimMs && nowMs - weapon.aimMs <= 1000;
    }
};
struct View {
    Id nextGeneration{};
    std::map<Id, Id> visible;
    /// Spectate: the entity whose surroundings this viewer replicates instead of its own (0: its own). Only an entity of
    /// the viewer's own instance counts; the viewer's own entity always stays in scope.
    Id focus{};
};
class World {
    Id nextId{1};

  public:
    explicit World(unsigned rate, Pose spawn = {}) : hz(rate), spawn(spawn) {}
    const unsigned hz;
    const Pose spawn;
    Id tick{};
    std::map<Id, Marker> markers;
    Grant reserve();
    /// A new entity id for a non-player entity (C013 vehicles); never reused in this world.
    Id allocate() { return nextId++; }
    /// `at`: where the entity enters (C016: a character coming back after a mid-session pause); default spawn.
    void join(Grant g, std::optional<Pose> at = std::nullopt);
    void depart(Grant g);
    /// 0.2.44: the entity stays in the world, still, while its player's game is away (see Marker::held). False when the
    /// entity is not in the world.
    bool hold(Grant g);
    /// The held entity is back: its grant (the movement grant may be newer) and, when `at` is given, the pose it comes back
    /// at (further than resumePlaceM: relocated, so viewers place it there instead of walking it). False when the entity
    /// is not in the world.
    static constexpr float resumePlaceM = .5f;
    bool resume(Grant g, std::optional<Pose> at);
    /// 0.2.41.3: the player's own game moved its avatar at once (a teleport, a door; shared/relocation.hpp, judged by the
    /// server first): the marker is there now, at rest. False when the entity is not in the world.
    bool relocate(Grant g, Pose to);
    /// How many ticks after a relocation its poses are flagged (every viewer gets at least one 10 Hz snapshot in it).
    Id relocationTicks() const { return (hz + 2) / 3; }
    /// `limit`: the longest intent accepted (units of 10 m/s): 1, or the granted fast motion (fastMotionCapability).
    bool intent(Grant sender, const Message &m, float limit = 1.f);
    /// Smooth sync B: an intent with tag 11 (the game's position and velocity). Checked as intent() is (session, entity,
    /// grant, sequence, stamp, jump); then the marker is put at the sample when the move from the last sample fits
    /// `limitMps` x dt plus the slack left (sampleSlackM, refilled at sampleSlackMps: over time no faster than the limit
    /// plus 2 m/s), else moved toward it by that much (clamped: a relocation takes it the rest of the way). dt comes
    /// from the client's stamps (its own capture times: network jitter does not count), at most 1 s, and the stamps may
    /// not run ahead of the server's clock: the client's offset to it is learned and rises at most clockDrift of the
    /// time passed (+ stampLeewayMs). Without a baseline (the first sample, after a relocation or intents): a quarter
    /// second from the marker. `nowMs`: the server clock.
    static constexpr float sampleSlackM = 2.f, sampleSlackMps = 2.f, sampleReckonS = .1f, clockDrift = .01f;
    static constexpr std::int64_t stampLeewayMs = 50;
    /// A sample further than twice the envelope plus jumpM from the client's previous one is a jump (a teleport): the
    /// marker holds where it is, standing, until a relocation takes it there (at most jumpHoldMs, then it follows).
    static constexpr float jumpM = 10.f;
    static constexpr Id jumpHoldMaxMs = 3000;
    /// Not so for landS after a relocation when it is straight up or down (within landM): a menu teleport holds the player
    /// in the air until the ground has loaded, then lets them stand on it, and no relocation comes for less than 30 m. The
    /// marker goes there at once (it hung in the air for 3 s and came down at walking speed, 0.2.48).
    static constexpr float landM = 3.f;
    static constexpr Id landS = 12;
    SampleVerdict sample(Grant sender, const Message &m, float limitMps, Id nowMs);
    /// The velocity viewers are sent for a player (tag 11): a fresh sample's, else its intent's (m/s), else none.
    Velocity velocityOf(const Marker &e) const;
    /// A rider's avatar at its vehicle (Server::pinOccupants): placed there with the vehicle's velocity.
    void pin(Marker &e, Pose at, Velocity v);
    /// `nowMs` (the server clock at this tick; 0: unknown, the tick-counted rule of 0.2.45): a sampled player is drawn
    /// where its sample puts it at this tick's time: the sample carried on at its velocity for its real age (the wait
    /// for the tick and a late arrival included), at most reckonS(). Before, the age was counted in whole ticks from the
    /// tick the sample arrived on, so every pose was 0 to 50 ms (and the network's jitter) older than its tick said and
    /// viewers saw a steady walk speed up and slow down with each sample.
    void step(Id nowMs = 0);
    Id stepMs{};  ///< nowMs of the last step (0: never given)
    /// How long a sample is carried on: one and a half of the sender's own sample intervals (a 10 fps game sends every
    /// 100 ms: holding it after 100 ms stopped its replica between every two samples), sampleReckonS..sampleReckonMaxS.
    static constexpr float sampleReckonMaxS = .3f;
    static constexpr std::int64_t sampleLateMaxMs = 100;  ///< a sample is taken to be at most this much older than its arrival
    float reckonS(const Marker &e) const { return std::clamp(1.5f * e.sampleEveryS, sampleReckonS, sampleReckonMaxS); }
    /// Lifecycle and pose records for one viewer. `snapshots`: every entity in view gets a pose. `fullRateSlots`
    /// (0.2.41.1, 0: none): on the ticks between snapshots, the viewer's own entity, the spectated one and the
    /// `fullRateSlots` nearest others get a pose too (a crowd beyond that stays at the snapshot rate).
    /// `riders` (0.2.41.6): entities kept in view whatever their distance (in the same instance): the players riding a
    /// vehicle the viewer sees. The vehicle is seen from hundreds of metres, its riders only from 50: a car or a jet
    /// went by with nobody in it, and a fast one's driver showed up only as it passed ("people stop showing up").
    std::vector<Message> observe(Grant viewer, View &view, bool snapshots, size_t fullRateSlots = 0,
                                 const std::set<Id> *riders = nullptr, const ObserveOptions *options = nullptr) const;
    /// Where a viewer's interest is centred: the spectated entity (View::focus) while it exists in the viewer's instance,
    /// else the viewer's own entity (the spawn before it has one).
    Pose interestOrigin(Grant viewer, const View &view) const;
    /// Whether the viewer's interest follows its spectated entity now (View::focus exists in the viewer's instance).
    bool following(Grant viewer, const View &view) const;
};
} // namespace sixm
