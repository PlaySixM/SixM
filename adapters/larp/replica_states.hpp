#pragma once
// Player states on the viewer (0.2.44, shared/player_state.hpp): what the game module does to another player's replica
// for each state the server forwards. Pure rules, no game calls, tested headless (tests/player_states.cpp);
// player_state_host.inl runs them on the game's script fiber and makes the native calls.
//
// Per replica, every outer tick, from its RemoteStatesV1 slot (player_state_channel.hpp):
//   * a new episode (another posture, scenario or serial) starts its action once: a scenario (facing the owner's heading
//     first, with its intro when the owner played it), a knockout for ragdoll / downed / dead (TASK_KNOCKED_OUT, the
//     build's tested ragdoll: there is no SET_PED_TO_RAGDOLL), the duck task for crouch, the climb task for a vault or a
//     climb, the ladder task, the sky dive and parachute tasks;
//   * leaving a knocked-out posture stands the replica up (CLEAR_PED_TASKS: about 1.7 s, the game's own get-up), and the
//     movement driver holds off for standUpMs so the get-up is not walked over (then it blends back to the owner's track);
//     leaving a scenario, a duck, a climb, a ladder or a fall task clears it;
//   * while knocked out, keepDown every knockOutEveryMs: the host knocks it out again only if it is no longer ragdolling;
//   * a transient posture (getting up, climbing, vaulting) older than PlayerState::transientMs when heard of is not
//     started (a late joiner does not see a vault that ended long ago);
//   * holds(): the movement driver (RemoteReservations::frame) does not walk the replica meanwhile, so an animation never
//     slides and a body never gets up to walk to the server's position. A ladder, a fall, a sky dive and a parachute are
//     not held: the driver carries the replica along the owner's track (the ladder has no task the build is known to
//     take yet).
#include "../../shared/player_state.hpp"
#include <array>
#include <cmath>
#include <cstdint>

namespace sixm::larp {

enum class ReplicaAction : std::uint8_t { none, clear, scenario, knockOut, keepDown, standUp, duck, climb, ladder, skyDive, parachute };

struct ReplicaStep {
    ReplicaAction start{};
    std::uint32_t arg{};     ///< scenario hash
    bool clearFirst{};       ///< end what the replica plays before starting this
    bool face{};             ///< turn it to the owner's heading first
    bool enterIntro{};       ///< scenario: with its intro
};

class ReplicaStateMachine {
  public:
    static constexpr std::uint64_t knockOutEveryMs = 1200;
    static constexpr std::uint64_t standUpMs = 1800;
    static constexpr std::uint64_t transientHoldMs = 1500;

    ReplicaStep update(const PlayerState &s, bool rebase, std::uint64_t now) {
        now_ = now;
        const bool episode = !have_ || rebase || s.serial != shown_.serial || s.posture != shown_.posture || s.arg != shown_.arg;
        if (!episode) {
            if (active_ == ReplicaAction::knockOut && now - lastKnock_ >= knockOutEveryMs) {
                lastKnock_ = now;
                return {ReplicaAction::keepDown};
            }
            return {};
        }
        const ReplicaAction prev = active_;
        const bool sameEpisode = have_ && s.serial == shown_.serial && s.posture == shown_.posture && s.arg == shown_.arg;
        shown_ = s;
        have_ = true;
        if (sameEpisode && rebase && prev != ReplicaAction::none) return {};  // the replica already shows it
        ReplicaStep out{};
        auto leave = [&] {  // what ending the previous action takes
            if (prev == ReplicaAction::knockOut) {
                out.start = ReplicaAction::standUp;
                holdUntil_ = now + standUpMs;
                active_ = ReplicaAction::standUp;
                return;
            }
            if (prev == ReplicaAction::scenario || prev == ReplicaAction::duck || prev == ReplicaAction::climb ||
                prev == ReplicaAction::ladder || prev == ReplicaAction::skyDive || prev == ReplicaAction::parachute)
                out.start = ReplicaAction::clear;
            active_ = prev == ReplicaAction::standUp && now < holdUntil_ ? ReplicaAction::standUp : ReplicaAction::none;
        };
        switch (s.posture) {
        case PlayerState::ragdoll:
        case PlayerState::downed:
        case PlayerState::dead:
            out.start = ReplicaAction::knockOut;
            out.clearFirst = prev != ReplicaAction::none && prev != ReplicaAction::knockOut && prev != ReplicaAction::standUp;
            active_ = ReplicaAction::knockOut;
            lastKnock_ = now;
            break;
        case PlayerState::gettingUp:
            if (prev == ReplicaAction::knockOut || pstate::startable(s)) {
                out.start = ReplicaAction::standUp;
                holdUntil_ = now + standUpMs;
                active_ = ReplicaAction::standUp;
            } else {
                leave();
            }
            break;
        case PlayerState::scenario:
            out.clearFirst = prev != ReplicaAction::none;
            if (s.arg) {
                out.start = ReplicaAction::scenario;
                out.arg = s.arg;
                out.face = true;
                out.enterIntro = s.has(PlayerState::enterIntro);
                active_ = ReplicaAction::scenario;
            } else {
                // An unknown scenario (the respawn's wake-up reports arg 0): nothing played, nothing left over, and
                // nothing held: in the 0.2.43 two-client test the replica stood frozen for 5 minutes in one.
                if (prev != ReplicaAction::none && prev != ReplicaAction::standUp) {
                    out.start = ReplicaAction::clear;
                    out.clearFirst = false;
                }
                active_ = prev == ReplicaAction::standUp && now < holdUntil_ ? ReplicaAction::standUp : ReplicaAction::none;
            }
            break;
        case PlayerState::crouch:
            out.start = ReplicaAction::duck;
            out.clearFirst = prev == ReplicaAction::scenario || prev == ReplicaAction::knockOut;
            active_ = ReplicaAction::duck;
            break;
        case PlayerState::climbing:
        case PlayerState::vaulting:
            if (pstate::startable(s)) {
                out.start = ReplicaAction::climb;
                out.clearFirst = prev == ReplicaAction::scenario || prev == ReplicaAction::knockOut;
                holdUntil_ = now + transientHoldMs;
                active_ = ReplicaAction::climb;
            } else {
                leave();
            }
            break;
        case PlayerState::ladder:
            out.start = ReplicaAction::ladder;
            out.clearFirst = prev != ReplicaAction::none && prev != ReplicaAction::standUp;
            active_ = ReplicaAction::ladder;
            break;
        case PlayerState::skydiving:
            out.start = ReplicaAction::skyDive;
            active_ = ReplicaAction::skyDive;
            break;
        case PlayerState::parachuting:
            out.start = ReplicaAction::parachute;
            active_ = ReplicaAction::parachute;
            break;
        default:  // normal, swimming, diving, falling, cover, prone: the movement driver shows them
            leave();
            break;
        }
        return out;
    }
    /// The movement driver holds off (an animation, a knockout, a get-up, a climb).
    bool holds() const {
        switch (active_) {
        case ReplicaAction::knockOut:
        case ReplicaAction::scenario: return true;
        case ReplicaAction::standUp:
        case ReplicaAction::climb: return now_ < holdUntil_;
        default: return false;
        }
    }
    /// A new ped (a new replica, lease loss): the next state starts from scratch.
    void reset() { *this = ReplicaStateMachine{}; }
    const PlayerState &shown() const { return shown_; }
    ReplicaAction active() const { return active_; }

  private:
    PlayerState shown_{};
    bool have_{};
    ReplicaAction active_{};
    std::uint64_t now_{}, lastKnock_{}, holdUntil_{};
};

/// The remote players whose replicas a state holds now (an animation, a knockout, a carry): their movement driver
/// (RemoteReservations::frame) leaves them be. player_state_host.inl writes it every outer tick.
struct StateGate {
    // A dead replica has no nameplate until the next living state. Keep
    // death separate from temporary knockouts, carries and movement holds.
    std::array<std::uint64_t, 32> deadEntities{};
    unsigned deadCount{};
    void notePosture(std::uint64_t entity, std::uint8_t posture) noexcept {
        if (entity && posture == PlayerState::dead && deadCount < deadEntities.size()) deadEntities[deadCount++] = entity;
    }
    bool hideTag(std::uint64_t entity) const noexcept {
        for (unsigned i = 0; i < deadCount; ++i) if (deadEntities[i] == entity) return true;
        return false;
    }
    std::array<std::uint64_t, 32> held{};
    std::array<bool, 32> attached{};  ///< held by a carry (attached to a ped) or a knockout (kept down by the state host)
    std::array<std::uint64_t, 32> episodes{};
    unsigned heldCount{};
    std::uint64_t episode(std::uint64_t entity) const noexcept {
        const int i = find(entity);
        return i < 0 ? 0 : episodes[std::size_t(i)];
    }
    void holdAction(std::uint64_t entity, bool attachedNow, const ReplicaStateMachine &sm) noexcept {
        const auto &state = sm.shown();
        const auto key = (std::uint64_t(sm.active()) << 48) | (std::uint64_t(state.serial) << 32) | state.arg;
        hold(entity, attachedNow || sm.active() == ReplicaAction::knockOut, key);
    }
    bool holds(std::uint64_t entity) const noexcept { return find(entity) >= 0; }
    /// Held by an animation alone (a scenario, a duck, a climb, a get-up): the movement driver may override a hold the
    /// player has plainly left (PostureHoldCheck), never a carry or a knockout.
    bool posedOnly(std::uint64_t entity) const noexcept {
        const int i = find(entity);
        return i >= 0 && !attached[std::size_t(i)];
    }
    void hold(std::uint64_t entity, bool carry = false, std::uint64_t episodeKey = 0) noexcept {
        if (!entity) return;
        if (const int i = find(entity); i >= 0) {
            attached[std::size_t(i)] = attached[std::size_t(i)] || carry;
            return;
        }
        if (heldCount >= held.size()) return;
        episodes[heldCount] = episodeKey;
        attached[heldCount] = carry;
        held[heldCount++] = entity;
    }
    void clear() noexcept { heldCount = deadCount = 0; }
  private:
    int find(std::uint64_t entity) const noexcept {
        if (!entity) return -1;
        for (unsigned i = 0; i < heldCount && i < held.size(); ++i)
            if (held[i] == entity) return int(i);
        return -1;
    }
};
/// A posture hold the player has plainly left (0.2.43: a state the viewer never got, "normal" after a respawn): the
/// player's own track moves on for longer than any animation moves it. The movement driver then follows it again.
/// Knockouts and carries are never overridden (StateGate::posedOnly).
struct PostureHoldCheck {
    static constexpr float movingAbove = .8f;               ///< m/s, the player's own track (a scenario never moves it)
    static constexpr std::uint64_t overrideAfterUs = 1000000;
    std::uint64_t since{};
    // A dropped normal-state message can outlive a short walk. A zero
    // velocity sample must not pin the replica back at its previous stop.
    std::uint64_t episode{}, began{};
    float startX{}, startY{};
    bool tracking{}, departed{};
    bool movedOn(bool animation, std::uint64_t key, float x, float y, float speed, std::uint64_t nowUs) {
        if (!animation || !std::isfinite(x) || !std::isfinite(y)) {
            *this = {};
            return false;
        }
        if (!tracking || episode != key || nowUs < began) {
            *this = {};
            tracking = true;
            episode = key;
            began = nowUs;
            startX = x;
            startY = y;
        }
        if (!departed) {
            const float distance = std::hypot(x - startX, y - startY);
            const bool sustained = stale(true, speed, nowUs);
            // A repeated old velocity on an unchanged pose cannot end a real animation.
            departed = (distance >= 2.f && nowUs - began >= overrideAfterUs) || (sustained && distance >= .5f);
        }
        return departed;
    }
    /// True when the hold is to be ignored now.
    bool stale(bool posedOnly, float trackSpeed, std::uint64_t nowUs) {
        if (!posedOnly || !(trackSpeed > movingAbove)) {
            since = 0;
            return false;
        }
        if (!since) since = nowUs ? nowUs : 1;
        return nowUs >= since && nowUs - since >= overrideAfterUs;
    }
};
inline StateGate stateGate;

}  // namespace sixm::larp
