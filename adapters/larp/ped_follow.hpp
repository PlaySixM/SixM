#pragma once
// Smooth sync (0.2.43, DESIGN-SMOOTH-SYNC section 3A, steps 3 and 4): how the game moves another player's ped on every
// frame. Pure logic, no Windows or game headers: tests/ped_follow.cpp drives it headlessly against a simulated ped.
//
// Before: the game re-aimed a walk/run task at the client's pose 20 times a second at best (TravelPlan, its speed read
// from two 50 ms-apart poses), never corrected the body and never placed it: players lagged, rubber-banded, could not
// go faster than a sprint and stood still beyond 256 m (a driver of a street car, a respawn far away).
// Now the client hands over each remote's pose with its velocity and the time it was presented (RemotePlacementV8) on
// every pass, and the game, on every frame:
//   * carries that pose on to the frame's time (leadPed);
//   * keeps a travel task running toward a point on the player's line, lookS of its motion ahead (2-8 m), its move
//     blend from the target's speed (between the walk, run and sprint reference speeds, plus a boost when behind),
//     started again only when the direction turned, the player brakes, left that line, the body used half of the way,
//     the viewer moved, or once a second (each dispatch restarts the task's locomotion);
//   * takes out only large errors under a travel task (travelNudgeFromM, slowly); standing it nudges the
//     body toward the target by at most (nudgeBase + nudgePerSpeed x speed) m/s, keeping the body's own heading (in
//     -pi..pi: ViceHook refuses any other);
//   * briefly waits for a new sideways step to settle, then walks it even if the facing is still stale;
//   * snaps (places) the body on the target when it is too far off (snapBaseM + snapLeadS x speed, or snapHeightM);
//   * places it on the target on every frame while the player moves faster than any gait (fastAbove, back under
//     fastBelow for fastHoldUs: hysteresis), or while the target is beyond what a travel task accepts (farM);
//   * standing (under moveExit for stopHoldUs: hysteresis, so one quiet sample neither stops a walk nor turns it):
//     stands, turns in place to the network heading (TravelPlan's thresholds), walks back from further than walkToM and
//     nudges the rest (this replaces TravelPlan's parking).
// What is not known yet and needs the in-game check: whether placing the ped (remotePedPresent: queued, applied by
// ViceHook's engine) cancels or restarts the travel task, whether it lands this frame or the next, and the real speed of
// each move blend on this build (the reference speeds below are guesses; the nudge takes out the difference).
#include "native_pose.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace sixm::larp {

inline float wrapPedRadians(float a) { return std::remainder(a, 2.f * std::numbers::pi_v<float>); }

/// The pose `poseUs` was for, carried on at `velocity` to `nowUs`: never back, at most maxLeadUs ahead (a client that
/// stopped writing leaves the ped where it was going, not running off).
inline constexpr std::uint64_t pedMaxLeadUs = 150000;
// The mailbox contains a pose already interpolated by the client. Its velocity is
// only valid for the remaining trip to the game frame, never beyond the lead cap.
inline Vec3f playerFrameVelocity(Vec3f v, std::uint64_t poseUs, std::uint64_t nowUs) {
    return poseUs && (nowUs <= poseUs || nowUs - poseUs < pedMaxLeadUs) ? v : Vec3f{};
}
inline NativePose leadPed(NativePose pose, Vec3f velocity, std::uint64_t poseUs, std::uint64_t nowUs, std::uint64_t maxLeadUs = pedMaxLeadUs) {
    if (!poseUs || nowUs <= poseUs) return pose;
    const float s = float(std::min<std::uint64_t>(nowUs - poseUs, maxLeadUs)) / 1e6f;
    pose.x += velocity.x * s;
    pose.y += velocity.y * s;
    pose.z += velocity.z * s;
    return pose;
}

/// How far a travel task's world target moved since it was dispatched (the task aims at an offset from the LOCAL player,
/// held in the local player's frame): the viewer's own move plus the swing of (goal - viewer) by the viewer's turn.
inline float pedAnchorDrift(NativePose at, NativePose now, NativePose goal) {
    const float moved = std::hypot(now.x - at.x, now.y - at.y, now.z - at.z);
    const float arm = std::hypot(goal.x - at.x, goal.y - at.y);
    const float turn = std::abs(wrapPedRadians(now.radians - at.radians));
    return moved + 2.f * arm * std::sin(turn / 2.f);
}

/// Per-frame work cap (game module): a ped within nearM of the viewer is followed every frame; one further away only
/// when it was last followed farEveryUs ago (the old 20 Hz pace).
inline constexpr float pedNearM = 150.f;
inline constexpr std::uint64_t pedFarEveryUs = 50000;
inline bool pedDueThisFrame(float distanceM, std::uint64_t sinceLastUs) {
    return !(distanceM > pedNearM) || sinceLastUs >= pedFarEveryUs;
}

// A jump flag may clear before the descent ends. Let the native animation finish and
// require steady ground before the first walking task. A bad read can never latch a hold.
struct ReplicaJump {
    bool seen{};
    std::uint64_t groundedAt{};
    static bool cancelled(std::uint64_t cue, float separationM) {
        // A withdrawn cue or displacement beyond a full sprint during this bounded
        // jump is a relocation. Do not hold the old body until the jump times out.
        return !cue || separationM > 12.f;
    }
    bool holds(std::uint64_t ageMs, bool checked, bool jumping, bool airborne) {
        if (!checked) return false;
        seen |= jumping || airborne;
        if (ageMs >= 1500) return false;
        if (jumping || airborne) {
            groundedAt = 0;
            return true;
        }
        if (!seen) return ageMs < 450;
        if (!groundedAt) groundedAt = ageMs;
        return ageMs - groundedAt < 85;
    }
};

struct PedStep {
    enum class Place : std::uint8_t { none, nudge, snap };
    Place place{};        ///< write the ped's position this frame (remotePedPresent)
    NativePose at{};      ///< where to put it, with the heading to give it (a nudge keeps the body's own)
    int command{};        ///< 0: no task change; 1 stand, 2 turn in place, 3 travel (remotePedDrive)
    NativePose goal{};    ///< travel goal; goal.radians is the heading for every command
    float blend{};        ///< travel move blend, walkBlend..sprintBlend
};

struct PedFollow {
    enum class Locomotion { player, walkingNpc };
    // Gait: the travel task's move blend (ViceHook accepts 1..2) from the target's horizontal speed, linear between the
    // speeds a walk, run and sprint are taken to have (design: walk under 2 m/s, run under 5.5, sprint above).
    static constexpr float walkBlend = 1.f, runBlend = 1.5f, sprintBlend = 2.f;
    static constexpr float walkSpeed = 1.5f, runSpeed = 4.5f, sprintSpeed = 7.f;  ///< m/s (guessed, in-game check)
    static float gaitBlend(float speed) {
        if (!(speed > walkSpeed)) return walkBlend;
        if (speed < runSpeed) return walkBlend + (runBlend - walkBlend) * (speed - walkSpeed) / (runSpeed - walkSpeed);
        if (speed < sprintSpeed) return runBlend + (sprintBlend - runBlend) * (speed - runSpeed) / (sprintSpeed - runSpeed);
        return sprintBlend;
    }
    static constexpr float blendRate = 4.f;                                ///< blend units per second
    // The travel goal (0.2.43 walk fix): a point lookS of the player's own motion ahead of where the player is, at least
    // lookMinM and at most lookMaxM away, so the task walks along the player's line instead of arriving every few
    // frames: the 0.2.43 test's goal (0.5 s ahead, under a metre at a walk) was re-aimed 4-9 times a second and turned
    // every 10-20 cm of sideways error into a 10-15 degree swing ("stuttering left right left right").
    static constexpr float lookS = 1.2f, lookMinM = 2.f, lookMaxM = 8.f;
    // Aimed at a fixed point of the world (world_walk.hpp) the task needs no starting again when the viewer moves, and it
    // runs longer. (A goal further off was tried: fewer starts, but the recorded run swung more and lagged its speed.)
    static constexpr std::uint64_t worldRefreshUs = 3000000;               ///< under world_walk::timeoutMs
    static constexpr float leftShare = .4f, leftMinM = 1.f;                ///< re-aimed once the body has this much left
    // On a curve the goal is put on the player's arc (its turn rate, smoothed over turnSmoothS), at most arcMaxRad of
    // turn ahead: a goal on the tangent pulled the body outwards and made it zig-zag back.
    static constexpr float turnSmoothS = .2f, arcMaxRad = .6f, turnRateMax = 4.f;
    static constexpr float arcSteadyBelow = 1.5f;                          ///< rad/s: a steady curve; a dodge turns faster
                                                                           ///< and its smoothed rate points the wrong way
    static constexpr float brakingLeadS = .15f;                            ///< while the player slows down (a stop: aim
                                                                           ///< near where it ends, not past it)
    static constexpr float slowingRatio = .6f;                             ///< slowing: under this share of the recent top
    static constexpr float easingRatio = .9f;                              ///< easing off: the goal shrinks to where the
    static constexpr float stopDecel = 6.f;                                ///< player would stop at this deceleration (m/s^2)
    static constexpr float peakDecay = 3.f;                                ///< m/s per s: the recent top speed fades
    static constexpr float speedSmoothS = .15f;                            ///< slowing and easing off read the speed
                                                                           ///< smoothed over this (a walk's samples are
                                                                           ///< +-25% noisy)
    // Re-aiming the travel task: every dispatch starts the task again (ViceHook driveOwnedPed), so it is kept for as long
    // as it still leads along the player's line.
    static constexpr std::uint64_t retargetMinUs = 150000;                 ///< never sooner (a turn, a brake)...
    static constexpr std::uint64_t retargetUs = 300000;                    ///< ...the other reasons not sooner than this
    static constexpr float retargetTurnRad = 20.f * std::numbers::pi_v<float> / 180.f;  ///< the direction turned this far
    static constexpr float lateralSlackM = .35f;                           ///< the player left the task's line this far
    static constexpr float retargetBlend = .3f;                            ///< or the blend changed this much
    static constexpr float anchorSlackM = .3f;                             ///< or the viewer moved the task's target
    static constexpr float brakeRatio = .6f;                               ///< or the speed fell under this share...
    static constexpr std::uint64_t brakeConfirmUs = 80000;                 ///< ...for this long (one late sample is no stop)
    static constexpr float lagGain = 1.5f;                                  ///< 1/s: the gait asked for = the player's speed
                                                                           ///< + lagGain x how far behind along its way
    static constexpr std::uint64_t refreshUs = 1000000;                    ///< and at least this often (the task times out
                                                                           ///< after 1.5 s: ViceHook's 1500 ms)
    // Moving or standing, with hysteresis: a slow step or one quiet sample neither starts a walk nor stops one.
    static constexpr float moveEnter = .35f, moveExit = .2f;               ///< m/s
    static constexpr std::uint64_t stopHoldUs = 300000;                    ///< under moveExit this long: standing
    // A lateral start can be a tiny adjustment or a full walk with a stale heading.
    // Wait briefly for a turn, then let the legs take over even if the heading never changes.
    static constexpr float sidewaysBelow = 1.6f;
    static constexpr float sidewaysAngle = 60.f * std::numbers::pi_v<float> / 180.f;
    static constexpr std::uint64_t turnGraceUs = 150000;
    // Standing (TravelPlan's rules).
    static constexpr float walkToM = .5f;                                  ///< a standing target further off is walked to
    static constexpr float turnRad = .12f, turnKeepRad = .035f;            ///< turn in place beyond; keep turning beyond
    static constexpr std::uint64_t turnRefreshUs = 1150000;
    // Nudges (remotePedPresent: SET_ENTITY_COORDS + SET_ENTITY_HEADING). Standing they place the body;
    // under a travel task only a large error is taken out, slowly: the task's own steering and gait carry the rest.
    static constexpr float nudgeFromM = .15f, nudgeToM = .05f;             ///< start beyond, stop under (hysteresis)
    static constexpr float travelNudgeFromM = .6f, travelNudgeToM = .3f;   ///< the same under a travel task
    static constexpr float nudgeGain = 8.f;                                ///< 1/s: an error closes in about 1/8 s...
    static constexpr float nudgeBase = .5f, nudgePerSpeed = .3f;           ///< ...at most this fast (m/s, + x speed:
                                                                           ///< the player's or the body's, the faster)
    static constexpr float travelNudgeBase = .3f, travelNudgePerSpeed = .15f;
    static constexpr float maxFrameS = .1f;                                ///< a longer frame nudges as one of 100 ms
    std::uint64_t strideUntil{};
    // Snaps and placing every frame (step 4).
    static constexpr float snapBaseM = 3.f, snapLeadS = .35f, snapHeightM = 3.f;
    // Ground speed, both thresholds above a sprint (about 7 m/s) so a sprint down a slope or one noisy sample never
    // turns a runner into a sliding, standing ped (audit 12-17); a long fall is placed on its vertical speed.
    static constexpr float fastAbove = 10.f, fastBelow = 8.5f;             ///< m/s on the ground (a car)
    static constexpr std::uint64_t fastEnterUs = 150000;                   ///< above fastAbove this long to enter
    static constexpr std::uint64_t fastHoldUs = 200000;                    ///< under fastBelow this long to leave
    static constexpr float fallAbove = 15.f;                               ///< m/s vertical: placed at once
    static constexpr float farM = 250.f, farLeaveM = 240.f;                ///< ViceHook refuses travel beyond 256 m

    struct Stats {
        unsigned frames{}, nudges{}, snaps{}, placed{}, dispatches{}, lateralStarts{}, gaitRetries{};
        double errorM{};
        float errorMaxM{}, stepMaxM{};
    } stats;

    bool have{}, fast{}, falling{}, farOff{}, nudging{}, placedLast{}, moving{};
    std::uint64_t lastUs{}, slowSince{}, fastSince{}, quietSince{}, brakeSince{}, sidewaysSince{};
    NativePose lastActual{};
    float nudgedX{}, nudgedY{}, peak{}, turnRate{}, lastAngle{}, smooth{};
    bool angled{};
    // The last task this game accepted (accepted()), and what it was aimed with.
    int lastCommand{-1};
    std::uint64_t dispatchedUs{};
    NativePose lastGoal{}, lastFrom{}, anchor{};
    bool anchored{};
    float lastBlend{}, lastSpeed{}, lastDirX{}, lastDirY{}, lastLook{}, blend{};
    // What step() aimed with, for accepted().
    NativePose pendingAnchor{}, pendingFrom{};
    bool pendingAnchored{};
    bool worldGoal{};  ///< set by the host before step(): this frame's travel goes out as a fixed point, not relative to the viewer
    float pendingSpeed{}, pendingDirX{}, pendingDirY{}, pendingLook{};
    bool forceRetarget{};
    std::uint64_t stalledSinceUs{};
    bool halted{}, pendingHalt{};  ///< stopped where it ran on to (passed): no new travel until the player moves again

    void reset() { *this = {}; }

    bool keepTravel(const PedStep &s) const {
        return s.place == PedStep::Place::nudge && (s.command ? s.command : lastCommand) == 3;
    }

    // Drive reports the state before dispatch. Sample during travel, without restarting it.
    std::uint64_t nextProbeUs{};
    bool probeTravel(std::uint64_t nowUs) {
        if (lastCommand != 3 || falling || fast || farOff || nowUs < dispatchedUs + 150000 || nowUs < nextProbeUs) return false;
        nextProbeUs = nowUs + 250000;
        return true;
    }
    // Some character models stay in a walk after accepting a run task. Assist only on
    // confirmed mismatches, at the bounded probe cadence and never from failed reads (-1).
    bool assistGait(float speed, int walk, int run, int sprint) const {
        if (!moving || lastCommand != 3 || speed <= moveEnter ||
            walk < 0 || run < 0 || sprint < 0 || run || sprint) return false;
        return !walk || (speed >= runSpeed && lastBlend >= runBlend);
    }

    // An accepted task can finish early or be interrupted. A blend adjustment
    // alone cannot restart a missing task. Require two spaced, in-task reads
    // with no gait and real tracking error before requesting a fresh walk.
    std::uint64_t noGaitUs{}, retryAfterUs{};
    void observeGait(std::uint64_t nowUs, float speed, float errorM, int walk, int run, int sprint) {
        if (lastCommand != 3 || !moving || !(speed > moveEnter) || !(errorM > nudgeFromM) ||
            walk != 0 || run != 0 || sprint != 0 || nowUs < retryAfterUs || nowUs < dispatchedUs + 150000) {
            noGaitUs = 0;
            return;
        }
        if (!noGaitUs || nowUs - noGaitUs > 600000) noGaitUs = nowUs;
        if (nowUs - noGaitUs < 250000) return;
        forceRetarget = true;
        ++stats.gaitRetries;
        noGaitUs = 0;
        retryAfterUs = nowUs + refreshUs;
    }

    /// One frame: the body is at `actual` (its heading as the game reads it, any range); the client has the player at
    /// `target` (already led to `nowUs`) moving at `velocity` (native units per second). `viewer`: the local player (the
    /// travel task's anchor), if known.
    PedStep step(NativePose actual, NativePose target, Vec3f velocity, std::uint64_t nowUs, const NativePose *viewer = nullptr,
                 Locomotion mode = Locomotion::player) {
        PedStep out;
        pendingHalt = false;
        out.goal = target;
        // ViceHook reads a heading in 0..2 pi but refuses one outside -pi..pi (remotePose): 0.2.43 had every correction
        // of a body facing the other half of the compass refused.
        actual.radians = wrapPedRadians(actual.radians);
        const float dt = have && nowUs > lastUs ? std::min(float(nowUs - lastUs) / 1e6f, maxFrameS) : 0.f;
        lastUs = nowUs;
        have = true;
        pendingAnchored = viewer != nullptr && !worldGoal;
        if (viewer) pendingAnchor = *viewer;
        const float ground = std::hypot(velocity.x, velocity.y);
        // Faster than any gait: placed every frame. Entering needs fastEnterUs above fastAbove (or a long fall), leaving
        // fastHoldUs under fastBelow, so neither a noisy sample nor a car slowing through the band flaps.
        // Preserve the native fall task through descent and release directly to
        // the first grounded stride. Ignore noisy downhill running.
        falling = mode == Locomotion::player && velocity.z < -(falling ? 4.f : fallAbove);
        if (falling) {
            fast = false;
            slowSince = fastSince = 0;
        } else if (std::fabs(velocity.z) > fallAbove) {
            fast = true;
            slowSince = 0;
        } else if (!fast) {
            if (ground <= fastAbove) fastSince = 0;
            else if (!fastSince) fastSince = nowUs;
            else if (nowUs - fastSince >= fastEnterUs) { fast = true; slowSince = 0; }
        } else {
            fastSince = 0;
            if (ground >= fastBelow) slowSince = 0;
            else if (!slowSince) slowSince = nowUs;
            else if (nowUs - slowSince >= fastHoldUs) fast = false;
        }
        // Beyond farM of the viewer (with a 10 m band, the viewer's pose is 20 Hz): placed as well.
        if (viewer) {
            const float d = std::hypot(target.x - viewer->x, target.y - viewer->y, target.z - viewer->z);
            if (d > farM) farOff = true;
            else if (d < farLeaveM) farOff = false;
        } else farOff = false;
        const bool beyond = farOff;
        const float dx = target.x - actual.x, dy = target.y - actual.y, dz = target.z - actual.z;
        const float off = std::hypot(dx, dy);
        // The body's own speed (task motion and nudges; not across a placement): a body still running when the player
        // stopped is pulled back as fast as it overshoots.
        const float body = dt > 0.f && !placedLast
            ? std::min(std::hypot(actual.x - lastActual.x - nudgedX, actual.y - lastActual.y - nudgedY) / dt, 15.f) : 0.f;
        const float bodyAlong = !placedLast && ground > moveEnter
            ? ((actual.x - lastActual.x - nudgedX) * velocity.x + (actual.y - lastActual.y - nudgedY) * velocity.y) / ground : 0.f;
        lastActual = actual;
        placedLast = false;
        nudgedX = nudgedY = 0;
        // Slowing down: the speed under half its recent top (which fades at peakDecay, so a steady slow walk, and the
        // +-25% noise of a walk's samples, are not).
        smooth = dt > 0.f ? smooth + (ground - smooth) * std::min(1.f, dt / speedSmoothS) : ground;
        peak = std::max(smooth, peak - peakDecay * dt);
        const bool slowing = smooth < slowingRatio * peak;
        if (ground > moveEnter && dt > 0.f) {
            const float angle = std::atan2(velocity.y, velocity.x);
            if (angled) {
                const float raw = std::clamp(wrapPedRadians(angle - lastAngle) / dt, -turnRateMax, turnRateMax);
                turnRate += (raw - turnRate) * std::min(1.f, dt / turnSmoothS);
            }
            lastAngle = angle;
            angled = true;
        } else if (ground <= moveExit) {
            angled = false;
            turnRate = 0;
        }
        // Moving, with hysteresis: enters over moveEnter, leaves after stopHoldUs under moveExit.
        if (ground > moveEnter) { moving = true; quietSince = 0; }
        else if (moving && ground < moveExit) {
            if (!quietSince) quietSince = nowUs;
            else {
                // A sideways start that ended before we could classify it never had a travel
                // task to keep alive. Resolve it as a short step once the stop is confirmed.
                const bool briefStep = mode == Locomotion::player && sidewaysSince && lastCommand != 3;
                if (nowUs - quietSince >= (briefStep ? brakeConfirmUs : stopHoldUs)) moving = false;
            }
        } else if (moving) quietSince = 0;
        ++stats.frames;
        stats.errorM += off;
        stats.errorMaxM = std::max(stats.errorMaxM, off);
        if (fast || beyond || falling) {
            halted = false;
            stalledSinceUs = 0;
            out.place = PedStep::Place::snap;
            out.at = target;
            ++stats.placed;
            nudging = false;
            placedLast = true;
            // No travel task under the placement (it would fight it, and is refused beyond 256 m): stand, once.
            if (!falling && lastCommand != 1) {
                out.command = 1;
                pendingSpeed = 0;
            }
            forceRetarget = true;
            return out;
        }
        const float dirX = ground > 0.f ? velocity.x / ground : 0.f, dirY = ground > 0.f ? velocity.y / ground : 0.f;
        if (!moving || lastCommand == 3 || mode != Locomotion::player) sidewaysSince = 0;
        else if (ground > moveExit) {
            const float across = std::abs(wrapPedRadians(std::atan2(-velocity.x, velocity.y) - target.radians));
            if (ground >= sidewaysBelow || across <= sidewaysAngle) sidewaysSince = 0;
            else if (!sidewaysSince) {
                sidewaysSince = nowUs;
                ++stats.lateralStarts;
            }
        }
        const bool pending = sidewaysSince && (ground <= moveExit || nowUs - sidewaysSince < turnGraceUs);
        const bool travel = moving && !pending;
        // A body that is behind on a straight walk can catch up with the task's
        // own blend. Placing it every frame can keep restarting its first step.
        // Protect only along-track lag. Preserve sideways corrections, braking,
        // hard divergence, and the fallback for a genuinely blocked task.
        const float lag = dx * dirX + dy * dirY;
        const bool behind = travel && !slowing && ground > moveEnter && ground < 2.25f &&
                            lag > 0.f && lag >= .85f * off && off < 2.4f;
        const float forward = dt > 0.f ? bodyAlong / dt : 0.f;
        if (!behind || forward >= .8f * ground) stalledSinceUs = 0;
        else if (!stalledSinceUs || nowUs < stalledSinceUs) stalledSinceUs = nowUs;
        const bool letWalk = behind && (!stalledSinceUs || nowUs - stalledSinceUs < 600000);
        // Braking can carry the body just past the recovery boundary. Avoid
        // walking back, turning and walking again as it crosses that boundary.
        // A new stride or a real displacement still releases the stop.
        const float releaseM = mode == Locomotion::player ? walkToM + nudgeFromM : walkToM;
        if (ground > moveEnter || (!moving && (off < nudgeFromM || off > releaseM))) halted = false;
        // A short step can begin and end between network samples. Let the
        // native walk finish even if a correction crosses the walk threshold.
        const bool finishingStep = lastCommand == 3 && lastLook == 0.f && lastSpeed == 0.f;
        const bool shortStep = mode == Locomotion::player && !moving && !halted &&
            off <= (finishingStep ? releaseM : walkToM) && off > (finishingStep ? .10f : nudgeFromM) &&
            (lastCommand != 3 || finishingStep);
        const bool grantStep = shortStep && (!finishingStep || nowUs - dispatchedUs < 450000);
        float residual = off;
        // A late stride followed by an idle packet must not collapse the
        // snap threshold mid-recovery. Keep true relocations immediate.
        if (mode == Locomotion::player && ground > moveEnter) strideUntil = nowUs + 750000;
        const bool stride = mode == Locomotion::player && dt > 0 && nowUs < strideUntil;
        const float snapDistance = snapBaseM + snapLeadS * ground;
        if (off > (stride ? std::max(snapDistance, 7.f) : snapDistance) || std::abs(dz) > snapHeightM) {
            out.place = PedStep::Place::snap;
            out.at = target;
            stalledSinceUs = 0;
            ++stats.snaps;
            nudging = false;
            placedLast = true;
            forceRetarget = true;
            residual = 0;
        } else {
            // After a confirmed brake the native task is already standing,
            // even while the velocity filter waits for its stop hold to expire.
            const bool walking = travel && !(halted && mode == Locomotion::player);
            const float from = walking ? travelNudgeFromM : nudgeFromM, to = walking ? travelNudgeToM : nudgeToM;
            nudging = off > (nudging ? to : from);
            if (nudging && !letWalk && !grantStep && !(pending && off <= walkToM) && dt > 0.f) {
                // Under a travel task a large error (a dodge the legs cannot follow) is closed faster the larger it is.
                // Only assist a running player already well off course. Bound
                // the extra correction in m/s so it scales with frame time.
                const float catchUp = mode == Locomotion::player && ground >= 2.25f
                    ? std::clamp(2.f * (off - 1.5f), 0.f, 2.f) : 0.f;
                const float limit = walking
                    ? travelNudgeBase + travelNudgePerSpeed * std::max(ground, body) + std::max(0.f, off - 1.f) + catchUp
                    : nudgeBase + nudgePerSpeed * std::max(ground, body);
                const float rate = std::min(nudgeGain * off, limit);
                const float move = std::min(rate * dt, stride ? std::min(off, .30f) : off);
                out.place = PedStep::Place::nudge;
                out.at = {actual.x + dx / off * move, actual.y + dy / off * move, actual.z, actual.radians};
                nudgedX = dx / off * move;
                nudgedY = dy / off * move;
                ++stats.nudges;
                stats.stepMaxM = std::max(stats.stepMaxM, move);
                residual = off - move;
            }
        }
        const bool recover = !moving && !halted && (residual > walkToM || (shortStep && residual > .10f));
        const auto age = nowUs - dispatchedUs;
        if (travel || recover) {
            float desired = walkBlend;
            if (travel) {
                // Behind (or ahead) along the way: a faster (slower) gait, so the task's own legs take out the error the
                // nudges no longer do under a travel task. Never past a sprint, never under a walk.
                desired = gaitBlend(std::max(0.f, ground + std::clamp(lag * lagGain, -.5f * ground, 2.5f)));
            }
            if (lastCommand != 3) blend = desired;
            else blend += std::clamp(desired - blend, -blendRate * dt, blendRate * dt);
            NativePose goal = target;
            float look = 0;
            if (travel && ground > moveExit) {
                // Footfall speed dips at a slow walk are not stops. A goal just
                // centimetres ahead can turn the walking task back on itself.
                const bool stride = mode == Locomotion::player && ground > moveExit && peak < walkSpeed;
                if (!stride && slowing && (!brakeSince || nowUs - brakeSince >= brakeConfirmUs)) {
                    goal.x += velocity.x * brakingLeadS;
                    goal.y += velocity.y * brakingLeadS;
                } else {
                    look = std::clamp(ground * lookS, lookMinM, lookMaxM);
                    // Easing off (a stop coming): no further than where the player would come to rest, so the task
                    // slows down with it instead of running on past the stop.
                    if (!stride && smooth < easingRatio * peak) look = std::min(look, std::max(smooth * smooth / (2.f * stopDecel), .3f));
                    const float w = std::abs(turnRate) > .05f && std::abs(turnRate) < arcSteadyBelow ? turnRate : 0.f;
                    if (w != 0.f) look = std::min(look, std::max(arcMaxRad / std::abs(w) * ground, std::min(look, .5f * lookMinM)));
                    // A sharp dodge invalidates the long straight-line forecast.
                    // Aim at most two retarget intervals along that tangent.
                    if (mode == Locomotion::player && ground > 2.25f && std::abs(turnRate) >= arcSteadyBelow)
                        look = std::min(look, std::max(1.f, ground * (2.f * retargetUs / 1e6f)));
                    if (w == 0.f) {
                        goal.x += dirX * look;
                        goal.y += dirY * look;
                    } else {  // along the arc: forward sin(wt)/w, sideways (1 - cos(wt))/w, in the direction of the turn
                        const float a = w * look / ground, r = ground / w;
                        const float fwd = r * std::sin(a), side = r * (1.f - std::cos(a));
                        goal.x += dirX * fwd - dirY * side;
                        goal.y += dirY * fwd + dirX * side;
                    }
                }
            }
            const bool turned = lastCommand == 3 && travel && ground > moveEnter && lastSpeed > moveExit &&
                dirX * lastDirX + dirY * lastDirY < std::cos(retargetTurnRad);
            const bool slowStop = mode == Locomotion::player && ground <= moveExit && lastSpeed > moveExit;
            const bool under = lastCommand == 3 && (slowStop || (lastSpeed > 1.f && ground < brakeRatio * lastSpeed));
            if (!under) brakeSince = 0;
            else if (!brakeSince) brakeSince = nowUs;
            const bool braking = under && nowUs - brakeSince >= brakeConfirmUs;
            // How far the player is off the line the task walks (from where it was aimed to its goal), and how much of
            // the way to the goal the body has left.
            const float lx = lastGoal.x - lastFrom.x, ly = lastGoal.y - lastFrom.y, ll = std::hypot(lx, ly);
            const float lateral = ll > .01f ? std::abs((target.x - lastFrom.x) * ly - (target.y - lastFrom.y) * lx) / ll
                                            : std::hypot(target.x - lastGoal.x, target.y - lastGoal.y);
            const float left = std::hypot(lastGoal.x - actual.x, lastGoal.y - actual.y);
            const bool due = age >= retargetUs &&
                (lateral >= lateralSlackM || std::abs(blend - lastBlend) >= retargetBlend || age >= (worldGoal ? worldRefreshUs : refreshUs) ||
                 (lastLook > 0.f ? left < std::max(leftMinM, leftShare * lastLook) : std::hypot(goal.x - lastGoal.x, goal.y - lastGoal.y) >= lateralSlackM) ||
                 (travel && lastLook == 0.f && look > 0.f) || (lastLook > 0.f && look > 0.f && look < .6f * lastLook) ||
                 (anchored && pendingAnchored && pedAnchorDrift(anchor, pendingAnchor, lastGoal) > anchorSlackM));
            // Quiet under a travel task (a late sample, a gap the client holds, the first moment of a stop): the task
            // goes on as it is until the stop is confirmed (braking) or the hold ends (moving false): one quiet frame
            // aimed the 0.2.43 task at the player's last point and the body stopped there, then walked on.
            const bool quiet = travel && ground <= moveExit && lastCommand == 3 && !braking;
            // The player stops behind the body (it ran on): the body stops where it is rather than turning round to
            // walk back; standing, the nudges take it the rest of the way, facing as it was.
            // A completed stop has no velocity. Project along the last accepted travel direction
            // so a body that already crossed the stop is not sent walking back through a 180 turn.
            const bool stopped = slowStop && lastSpeed <= 2.25f;
            const bool passed = braking && ((goal.x - actual.x) * (stopped ? lastDirX : dirX) +
                                             (goal.y - actual.y) * (stopped ? lastDirY : dirY)) < 0.f;
            if (halted && !forceRetarget) {
                // stopped already: the nudges finish it
            } else if (passed) {
                out.command = 1;
                pendingSpeed = 0;
                pendingHalt = true;
            } else if (lastCommand != 3 || forceRetarget || braking || (!quiet && ((age >= retargetMinUs && turned) || due))) {
                out.command = 3;
                out.goal = goal;
                out.blend = blend;
                // A stop is re-aimed once: the speed it was aimed at is the one it fell to.
                pendingSpeed = travel ? (braking ? ground : smooth) : 0.f;
                pendingDirX = travel ? dirX : 0.f;
                pendingDirY = travel ? dirY : 0.f;
                pendingLook = look;
                pendingFrom = target;
            }
        } else if (!moving) {
            // Once the stop is confirmed, face the owner's heading again.
            const float angle = std::abs(wrapPedRadians(target.radians - actual.radians));
            const int command = angle > (lastCommand == 2 ? turnKeepRad : turnRad) ? 2 : 1;
            const bool newHeading = mode == Locomotion::player && age >= retargetMinUs &&
                std::abs(wrapPedRadians(target.radians - lastGoal.radians)) > turnRad;
            if (command != lastCommand || forceRetarget || (command == 2 && (age >= turnRefreshUs || newHeading))) {
                out.command = command;
                pendingSpeed = 0;
            }
        }
        return out;
    }
    /// The game accepted `s.command` (remotePedDrive returned TRUE) at `nowUs`. A refused command is asked for again.
    void accepted(const PedStep &s, std::uint64_t nowUs) {
        if (!s.command) return;
        ++stats.dispatches;
        noGaitUs = 0;
        lastCommand = s.command;
        dispatchedUs = nowUs;
        lastGoal = s.goal;
        lastBlend = s.blend;
        lastSpeed = pendingSpeed;
        lastDirX = pendingDirX;
        lastDirY = pendingDirY;
        lastLook = s.command == 3 ? pendingLook : 0.f;
        // Facing the owner after a stop must not re-enable a walk back.
        halted = s.command != 3 && (halted || pendingHalt);
        brakeSince = 0;
        lastFrom = pendingFrom;
        anchored = s.command == 3 && pendingAnchored;
        if (anchored) anchor = pendingAnchor;
        forceRetarget = false;
    }
    /// The per-remote summary of the last report window (taken: counters restart; the state stays).
    Stats take() {
        const auto s = stats;
        stats = {};
        return s;
    }
};

}  // namespace sixm::larp
