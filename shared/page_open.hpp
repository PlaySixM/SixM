#pragma once
// A server asks the player's game to open one of the pages it sent (0.2.43): the event online.page.open {page} that a
// resource sends with msix.ui.send (online.property's chat /homes). The client opens only a page the server itself sent
// (GameUi::resource(id)->server_resource not empty), never an installed one, and only while no menu is open.
#include "shared/page_rules.hpp"

#include <msix/runtime/sdk/json.hpp>

#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

namespace sixm::content {

/// The page id an online.page.open event names (a valid page id), or "" for any other event or a malformed one.
inline std::string pageToOpen(std::string_view eventJson) {
    if (eventJson.find("\"online.page.open\"") == std::string_view::npos) return {};  // cheap filter: most events are not
    namespace json = msix::rt::json;
    json::Value v;
    json::ParseError err;
    if (!json::parse(eventJson, v, err) || !v.is_object()) return {};
    const json::Value *name = v.find("name");
    const json::Value *data = v.find("data");
    if (!name || !name->is_string() || name->string() != "online.page.open" || !data || !data->is_object()) return {};
    const json::Value *page = data->find("page");
    if (!page || !page->is_string() || !validPageId(page->string())) return {};
    return page->string();
}

/// A page asked for while the player is still joining: the page itself is on its way, or the world is not there yet. The
/// request waits for both, up to a minute, instead of being lost (0.2.49: a server's character page on joining).
class PageWait {
  public:
    static constexpr std::uint64_t maxMs = 60000;
    /// Asked every frame while `page` is wanted. True: not yet, ask again.
    bool early(const std::string &page, bool sent, bool world, std::uint64_t now) {
        if (page != page_ || !since_) page_ = page, since_ = now ? now : 1;
        return !(sent && world) && now - since_ < maxMs;
    }
    /// The request is over, however it ended.
    void done() { page_.clear(), since_ = 0; }
    /// The server's page opened. The game may take the world away once more while the join ends (its loading screen),
    /// which closes every page: one that has been open for less than keepMs is wanted again.
    void opened(const std::string &page, std::uint64_t now) { open_ = page, openedAt_ = now; }
    /// The world is going: the page to ask for again, or "". `isOpen`: whether opened()'s page still is.
    template <class IsOpen> std::string lost(std::uint64_t now, IsOpen isOpen) {
        std::string again;
        if (!open_.empty() && now - openedAt_ < keepMs && isOpen(open_)) again = std::move(open_);
        open_.clear();
        return again;
    }
    static constexpr std::uint64_t keepMs = 5000;

  private:
    std::string page_, open_;
    std::uint64_t since_{}, openedAt_{};
};

/// A page a key press at a prompt opened belongs to the place the player stood at then, and closes when they end up far
/// from it (a teleport, a respawn, a car that drives on). One opened with its own key, from the menu or by a chat command
/// belongs to no place.
class PagePlace {
  public:
    static constexpr double farM = 30;
    static constexpr std::uint64_t answerMs = 3000, openMs = 5000;  ///< the server's answer to a press; the page to appear
    void pressed(double x, double y, std::uint64_t now) { x_ = x, y_ = y, pressedAt_ = now; }
    /// The server asked for `page`.
    void asked(const std::string &page, std::uint64_t now) {
        page_ = pressedAt_ && now - pressedAt_ <= answerMs ? page : std::string{};
        askedAt_ = now;
        seen_ = false;
    }
    [[nodiscard]] const std::string &page() const { return page_; }
    /// `open`: page() is open now. True: close it.
    bool left(bool open, double x, double y, std::uint64_t now) {
        if (page_.empty()) return false;
        if (!open) {
            if (seen_ || now - askedAt_ > openMs) page_.clear();
            return false;
        }
        seen_ = true;
        if (!(std::hypot(x - x_, y - y_) > farM)) return false;
        page_.clear();
        return true;
    }

  private:
    std::string page_;
    double x_{}, y_{};
    std::uint64_t pressedAt_{}, askedAt_{};
    bool seen_{};
};

}  // namespace sixm::content
