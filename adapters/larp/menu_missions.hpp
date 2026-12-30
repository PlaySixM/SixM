#pragma once
// SixM Menu (F8) Online > Missions <-> network client: SixM Online co-op missions (server resource online.missions).
// Data only, like the other menu records (menu_mailbox.hpp): the menu posts MenuRequest with a mission action
// (missionsList, missionStart with MenuRequest::model = the mission id, missionReady); the client sends the matching
// UI method (online.missions.list / start / ready) on its own connection and writes the server's answer here
// (MenuMissions, owned by the client). Leaving uses the existing leaveActivity (online.activities.leave).
// C++17: the menu module builds with it.
#include "menu_mailbox.hpp"
#include <array>
#include <cstdint>
#include <type_traits>

namespace sixm::larp {

/// One mission of the server's list, as this player sees it.
struct MenuMission {
    enum State : std::uint8_t { none = 0, lobby = 1, full = 2, starting = 3, running = 4 };
    char id[32]{};           ///< the mission id (MenuRequest::model for missionStart)
    char name[40]{};
    char description[120]{};
    char reward[32]{};       ///< "$6,000 + 800 RP" (the full-team reward)
    char note[48]{};         ///< why this player would get no reward now ("cooldown 8:12"), else ""
    std::uint8_t minPlayers{}, maxPlayers{}, players{}, state{};  ///< players: in this session's lobby or run
    std::uint8_t joined{};   ///< the player is in this mission's lobby or run
    std::uint8_t reserved[3]{};
};

/// Client -> menu: the server's answer to online.missions.* (the mission list and the run the player is in).
struct MenuMissions {
    static constexpr auto channelName = L"MenuMissions";
    static constexpr std::size_t maxMissions = 12;
    std::uint32_t version{1}, pid{};
    std::uint64_t connection{};  ///< the live admission it belongs to (MenuResult::connection)
    std::uint64_t stamp{};       ///< client uptime (ms) of the last write
    std::uint64_t listedAt{};    ///< client uptime (ms) when the answer arrived; 0: never
    std::uint32_t count{};
    std::uint8_t inMission{};    ///< the player is in a mission's lobby or run (current* below)
    std::uint8_t currentState{}; ///< MenuMission::State of that run
    std::uint8_t currentPlayers{}, currentMax{}, currentReady{}, youReady{};
    std::uint8_t reserved[2]{};
    char currentName[40]{};
    char text[160]{};            ///< the server's sentence for the last action, or why the list failed
    std::array<MenuMission, maxMissions> rows{};
};
static_assert(std::is_trivially_copyable_v<MenuMissions>);

/// Actions whose answer is the mission list (MenuMissions).
inline bool menuMissionsAction(MenuAction a) noexcept {
    return a == MenuAction::missionsList || a == MenuAction::missionStart || a == MenuAction::missionReady;
}

}  // namespace sixm::larp
