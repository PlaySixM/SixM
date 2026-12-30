#pragma once
// SixM Menu (F8) Online > Heroes <-> network client: the heroes of this server (resource powers.freeroam, SixM Heroes).
// Data only, like the other menu records (menu_mailbox.hpp): the menu posts heroesList or heroChoose (MenuRequest::model = a
// hero's id, "on" or "off"), the client sends powers.freeroam.state / choose on its own connection and writes the server's
// answer here. Who may be what stays with the server. C++17: the menu module builds with it.
#include "menu_mailbox.hpp"
#include <array>
#include <cstdint>
#include <type_traits>

namespace sixm::larp {

struct MenuHero {
    char id[32]{};      ///< MenuRequest::model for heroChoose
    char name[40]{};
    char note[120]{};
    std::uint8_t mine{};  ///< the player is this one, with the powers on
    std::uint8_t reserved[3]{};
};

/// Client -> menu.
struct MenuHeroes {
    static constexpr auto channelName = L"MenuHeroes";
    static constexpr std::size_t maxHeroes = 24;
    std::uint32_t version{1}, pid{};
    std::uint64_t connection{};  ///< the live admission it belongs to (MenuResult::connection)
    std::uint64_t stamp{};       ///< client uptime (ms) of the last write
    std::uint64_t listedAt{};    ///< client uptime (ms) when the answer arrived; 0: never
    std::uint32_t count{};
    std::uint8_t on{};           ///< the player's powers are on
    std::uint8_t reserved[3]{};
    char unavailable[120]{};     ///< why this player can have no powers here, or ""
    char text[160]{};            ///< the server's sentence for the last choice, or why the list failed
    std::array<MenuHero, maxHeroes> rows{};
};
static_assert(std::is_trivially_copyable_v<MenuHeroes>);

/// Actions whose answer is the hero list (MenuHeroes).
inline bool menuHeroesAction(MenuAction a) noexcept { return a == MenuAction::heroesList || a == MenuAction::heroChoose; }

/// The page powers.freeroam sends: a server that has it has heroes.
inline constexpr const char *menuHeroesPage = "heroes";

}  // namespace sixm::larp
