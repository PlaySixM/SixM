#pragma once
// Player states (0.2.44, shared/player_state.hpp), the local channels between the game module and the networking client.
// Same-machine shared memory like the other larp channels (observation_channel.hpp); a client and a game module of
// different releases do not open the other's channel (another name or `layout`), so they show no states instead of a
// misread record.
//
//   PlayerStateObservation (game module -> client): what the local player's body does, written by the game module's
//     state capture (player_state_host.inl) at its 50 ms tick: the posture, the scenario, when the episode began, and a
//     carry link to another player's replica (its server entity and visibility generation) with the held body's offset
//     in the game's units and the holder's frame.
//   RemoteStatesV1 (client -> game module): each remote player's state as the server checked it, keyed by the replica's
//     server entity and visibility generation, offsets in game units, rotations in radians; and the local player's own
//     entity (a link may name it: someone carries this player).
//
// StateReports is the client's side of PlayerStateObservation: pure logic, tested headless (tests/player_states.cpp).
#include "../../shared/player_state.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <type_traits>

namespace sixm::larp {

struct PlayerStateObservation {
    static constexpr auto channelName = L"PlayerStateObservation";
    static constexpr std::uint32_t currentVersion = 1;
    std::uint32_t version{}, pid{}, interval{}, reserved0{};
    std::uint64_t epoch{}, stamp{};   ///< the observation epoch and the time of the write (GetTickCount64)
    std::uint64_t since{};            ///< when this episode began (GetTickCount64)
    std::uint8_t posture{}, flags{};
    std::uint16_t serial{};
    std::uint32_t arg{};
    std::uint64_t link{}, linkGeneration{};  ///< the replica held or holding: its server entity and generation; 0 none
    std::uint8_t linkRole{}, linkKind{};
    std::uint8_t reserved1[6]{};
    float offset[3]{};    ///< holding: the held body's root in the player's frame (x right, y forward, z up), game units
    float rotation[3]{};  ///< holding: its pitch, roll, yaw relative to the player, degrees
};
static_assert(std::is_trivially_copyable_v<PlayerStateObservation> && sizeof(PlayerStateObservation) == 96,
              "the channel's layout must not change within a release");

struct RemoteStateSlot {
    std::uint64_t entity{}, generation{};  ///< the remote player's server entity and visibility generation
    std::uint32_t epoch{};                 ///< bumped on a new baseline (a new replica): shown as it is, not replayed
    std::uint32_t elapsedMs{};             ///< the state's age when the client received it
    std::uint64_t received{};              ///< GetTickCount64 when the client received it
    std::uint8_t posture{}, flags{};
    std::uint16_t serial{};
    std::uint32_t arg{};
    std::uint64_t link{};                  ///< the other player's server entity (it may be the local player: RemoteStatesV1::self)
    std::uint8_t linkRole{}, linkKind{};
    std::uint8_t reserved[6]{};
    float offset[3]{};                     ///< holding: game units, the holder's frame
    float rotation[3]{};                   ///< holding: radians (pitch, roll, yaw relative to the holder)
    float heading{};                       ///< the replica's heading on the server's track, game radians
    std::uint32_t reserved2[3]{};
    /// The state as the protocol has it (offsets back in centimetres of the given scale only for the rules: pairAgreed
    /// and acceptHold look at roles, links and postures).
    PlayerState state() const {
        PlayerState s{};
        s.posture = posture;
        s.flags = flags;
        s.serial = serial;
        s.arg = arg;
        s.elapsedMs = elapsedMs;
        s.link = link;
        s.linkRole = linkRole;
        s.linkKind = linkKind;
        return s;
    }
};
static_assert(std::is_trivially_copyable_v<RemoteStateSlot> && sizeof(RemoteStateSlot) == 96);

struct RemoteStatesV1 {
    static constexpr auto channelName = L"RemoteStatesV1";
    std::uint32_t layout{sizeof(RemoteStatesV1)}, count{};
    std::uint64_t epoch{};      ///< the local observation's epoch and interval it belongs to
    std::uint32_t interval{}, reserved{};
    std::uint64_t stamp{};      ///< GetTickCount64 of the write
    std::uint64_t self{};       ///< the local player's own server entity (0 unknown)
    std::array<RemoteStateSlot, 32> slots{};
    bool validFor(std::uint64_t e, std::uint32_t i, std::uint64_t now) const {
        return layout == sizeof(RemoteStatesV1) && count <= slots.size() && e && epoch == e && i && interval == i && stamp &&
               stamp <= now && now - stamp <= 2000;
    }
    const RemoteStateSlot *find(std::uint64_t entity) const {
        for (std::uint32_t k = 0; k < count && k < slots.size(); ++k)
            if (slots[k].entity == entity) return &slots[k];
        return nullptr;
    }
};
static_assert(std::is_trivially_copyable_v<RemoteStatesV1> && sizeof(RemoteStatesV1) == 40 + 32 * sizeof(RemoteStateSlot));

/// The SixM Menu (adapters/menu/sixm_menu.cpp) writes this when one of its Animations rows starts a scenario: the game
/// module (the channel's owner) asks the game whether the local player plays that hash (IS_PED_USING_SCENARIO_HASH),
/// since the game has no read of the scenario a ped plays.
struct ScenarioHint {
    static constexpr auto channelName = L"ScenarioHint";
    static constexpr std::uint32_t currentVersion = 1;
    std::uint32_t version{}, pid{};
    std::uint64_t stamp{};     ///< GetTickCount64 of the row's press
    std::uint32_t hash{};      ///< the scenario hash
    std::uint32_t flags{};     ///< 1: played with its intro
};
static_assert(std::is_trivially_copyable_v<ScenarioHint> && sizeof(ScenarioHint) == 24);
/// The same hint inside the game module: a scenario SixM's own code started on the local player (an emote).
struct SelfScenarioHint {
    std::uint32_t hash{};
    std::uint64_t at{};
    bool intro{};
};
inline SelfScenarioHint selfScenarioHint{};

/// Client side of PlayerStateObservation: the state each movement intent carries (pstate::Reports' cadence).
class StateReports {
  public:
    /// Reads one record. `epoch`/`interval`: the observation the client tracks; `pid`: the game process.
    void take(const PlayerStateObservation &r, std::uint32_t pid, std::uint64_t epoch, std::uint32_t interval, std::uint64_t now) {
        if (r.version != PlayerStateObservation::currentVersion || r.pid != pid || !epoch || r.epoch != epoch || !interval ||
            r.interval != interval || !r.stamp || r.stamp > now || now - r.stamp > 1000 || r.since > r.stamp)
            return;
        rec_ = r;
        at_ = now;
        have_ = true;
    }
    /// The state for this intent, or nothing. `metresPerUnit`: the frame's scale (game units -> metres).
    std::optional<PlayerState> next(std::uint64_t now, double metresPerUnit) {
        const bool fresh = have_ && now >= at_ && now - at_ <= 1000;
        if (!fresh) return reports_.next(std::nullopt, 0, now);  // the server keeps the last one
        PlayerState s{};
        s.posture = rec_.posture;
        s.flags = rec_.flags;
        s.serial = rec_.serial;
        s.arg = rec_.arg;
        if (rec_.linkRole && rec_.link) {
            s.link = rec_.link;
            s.linkRole = rec_.linkRole;
            s.linkKind = rec_.linkKind;
            if (s.linkRole == PlayerState::holding)
                for (int i = 0; i < 3; ++i) {
                    s.offset[i] = pstate::cm(float(double(rec_.offset[i]) * metresPerUnit));
                    s.rotation[i] = pstate::angle(rec_.rotation[i]);
                }
        }
        if (!s.valid()) s = PlayerState{s.posture <= PlayerState::maxPosture ? s.posture : std::uint8_t(0)};
        return reports_.next(s, rec_.since, now);  // the game module's clock is this machine's GetTickCount64 too
    }
    /// Leaving the world: the next session starts afresh.
    void reset() { *this = StateReports{}; }

  private:
    PlayerStateObservation rec_{};
    std::uint64_t at_{};
    bool have_{};
    pstate::Reports reports_;
};

}  // namespace sixm::larp
