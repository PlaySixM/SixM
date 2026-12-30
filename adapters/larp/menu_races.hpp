#pragma once
// SixM Menu (F8) Online > Races <-> network client: SixM Online races (server resource online.races, 0.2.43). Data only,
// like the other menu records (menu_mailbox.hpp): the menu posts MenuRequest with a race action (racesList; raceJoin and
// raceRoute with MenuRequest::model = the race id; raceLeave); the client sends the matching UI method
// (online.races.list / join / leave / route) on its own connection and writes the server's answer here (MenuRaces,
// owned by the client). Stopping in a start's circle also joins: the server decides that ([auto_join]).
// C++17: the menu module builds with it.
#include "menu_mailbox.hpp"
#include <array>
#include <cstdint>
#include <type_traits>

namespace sixm::larp {

/// One race of the server's list, as this player sees it.
struct MenuRace {
    /// open: nobody in its lobby; waiting: players in its lobby, waiting for more; racing: one is under way (its next
    /// lobby is open); closed: no lobby for this player's session.
    enum State : std::uint8_t { none = 0, open = 1, waiting = 2, racing = 3, closed = 4 };
    char id[32]{};            ///< the race id (MenuRequest::model for raceJoin and raceRoute)
    char name[48]{};
    std::uint8_t players{}, minPlayers{}, maxPlayers{}, state{};  ///< players: in its open lobby
    std::uint8_t joined{};    ///< the player is in this race (its lobby or the run)
    std::uint8_t foot{};      ///< an on-foot race (else in your own car)
    std::uint8_t reserved[2]{};
    std::int32_t distanceM{-1};  ///< metres from the player to its start (the server's position, horizontal); -1 unknown
    std::int32_t lengthM{};
};

/// Client -> menu: the server's answer to online.races.* (the race list and the race the player is in).
struct MenuRaces {
    static constexpr auto channelName = L"MenuRaces";
    static constexpr std::size_t maxRaces = 16;
    enum Current : std::uint8_t { notInRace = 0, lobby = 1, starting = 2, racing = 3, finished = 4 };
    std::uint32_t version{1}, pid{};
    std::uint64_t connection{};  ///< the live admission it belongs to (MenuResult::connection)
    std::uint64_t stamp{};       ///< client uptime (ms) of the last write
    std::uint64_t listedAt{};    ///< client uptime (ms) when the answer arrived; 0: never
    std::uint32_t count{};
    std::uint8_t current{};      ///< Current: the race the player is in (currentId / currentName)
    std::uint8_t reserved[3]{};
    char currentId[32]{};
    char currentName[48]{};
    char text[160]{};            ///< the server's sentence for the last action, or why the list failed
    std::array<MenuRace, maxRaces> rows{};
};
static_assert(std::is_trivially_copyable_v<MenuRaces>);

/// Actions whose answer is the race list (MenuRaces).
inline bool menuRacesAction(MenuAction a) noexcept {
    return a == MenuAction::racesList || a == MenuAction::raceJoin || a == MenuAction::raceLeave || a == MenuAction::raceRoute;
}

/// The Races page's value for a race: "1/2  1.4 km  Waiting" (players joined / needed, the distance to its start, the
/// state). `out` gets at most size - 1 characters.
inline void menuRaceSummary(const MenuRace &r, char *out, std::size_t size) {
    if (!out || !size) return;
    char where[24] = "";
    if (r.distanceM >= 1000) std::snprintf(where, sizeof where, "  %.1f km", r.distanceM / 1000.0);
    else if (r.distanceM >= 0) std::snprintf(where, sizeof where, "  %d m", int(r.distanceM));
    const char *state = r.joined ? "Joined" : r.state == MenuRace::waiting ? "Waiting" : r.state == MenuRace::racing ? "Racing"
                      : r.state == MenuRace::closed ? "Closed" : "Open";
    std::snprintf(out, size, "%u/%u%s  %s", unsigned(r.players), unsigned(r.minPlayers), where, state);
}

}  // namespace sixm::larp
