#pragma once
// SixM Menu (F8) Online > Server Pages <-> network client: the pages this server sent that a player can open, by title.
// With a controller, RB + D-pad Down opens only the page with the lowest key; this list reaches every one of them.
// Data only, like the other menu records (menu_mailbox.hpp). The client owns the mapping; the menu posts
// MenuAction::openPage with MenuRequest::model = the page id, and the client opens it once the menu is closed.
// C++17: the menu module builds with it.
#include "menu_mailbox.hpp"
#include <array>
#include <cstdint>
#include <type_traits>

namespace sixm::larp {

struct MenuPage {
    char id[48]{};         ///< the page id (MenuRequest::model for openPage)
    char title[48]{};      ///< its manifest's title, or the id
    std::uint32_t key{};   ///< the virtual key that opens it (F1-F12), 0 for none
};

/// Client -> menu.
struct MenuPages {
    static constexpr auto channelName = L"MenuPages";
    static constexpr std::size_t maxPages = 16;  // the server sends at most 16
    std::uint32_t version{1}, pid{};
    std::uint64_t connection{};  ///< the live admission it belongs to (MenuResult::connection)
    std::uint64_t stamp{};       ///< client uptime (ms) of the last write
    std::uint32_t count{}, reserved{};
    std::array<MenuPage, maxPages> rows{};
    friend bool operator==(const MenuPages &a, const MenuPages &b) {  // the list only, not who wrote it when
        return a.count == b.count && std::memcmp(a.rows.data(), b.rows.data(), sizeof(a.rows)) == 0;
    }
    friend bool operator!=(const MenuPages &a, const MenuPages &b) { return !(a == b); }
};
static_assert(std::is_trivially_copyable_v<MenuPages>);

}  // namespace sixm::larp
