#pragma once
// The lobby chat on screen while the chat box is closed (0.2.41.1).
//
// The chat page (ui_host/ui/chat) is a CEF view that exists only while Y has it open. Like FiveM's chat, the newest
// lines now also show where the box sits while it is closed: each for 10 s, then they fade; opening the box hides
// them (the box has the whole history). The client (client/ui_overlay.cpp) writes the lines it receives into this
// record; the game-side presenter (presenter_text.hpp drawChat) draws them over the game.
//
// Plain data only: bounded text, no pointers. Times are GetTickCount64 milliseconds, one clock for both processes.
#include "../../shared/text_markup.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sixm::larp {

/// Where a server puts the chat (online.chat.style {place}). The default is SixM's: above the notifications, over the
/// minimap.
enum class ChatPlace : std::uint32_t { bottomLeft, topLeft, topRight, right };
inline ChatPlace chatPlaceOf(std::string_view word) {
    return word == "top-left" ? ChatPlace::topLeft : word == "top-right" ? ChatPlace::topRight : word == "right" ? ChatPlace::right
                                                                                                                 : ChatPlace::bottomLeft;
}
/// The top left corner of a chat panel `w` by `h` (fractions of the screen). `above`: the bottom edge of the default
/// place. Always wholly on screen. top-right starts under the game's cash and wanted stars.
struct ChatSpot { float x, top; };
inline ChatSpot chatSpot(std::uint32_t place, float w, float h, float above) {
    const float left = .012f, right = std::max(left, 1.f - left - w);
    switch (ChatPlace(place)) {
    case ChatPlace::topLeft: return {left, .03f};
    case ChatPlace::topRight: return {right, std::clamp(.17f, .0f, std::max(0.f, 1.f - h))};
    case ChatPlace::right: return {right, std::clamp(.55f - h / 2, .0f, std::max(0.f, 1.f - h))};
    default: return {left, above - h};
    }
}

struct ChatFeed {
    static constexpr auto channelName = L"ChatFeed";
    static constexpr std::uint32_t currentVersion = 2;  ///< 2: colours, place, showMs
    static constexpr std::size_t maxLines = 8;
    static constexpr std::uint64_t defaultShowMs = 10000;  ///< a line stays this long, the last fadeMs fading out
    static constexpr std::uint64_t fadeMs = 1000;
    static constexpr std::uint64_t staleMs = 5000;  ///< the client rewrites at least this often while it runs
    /// error (0.2.41.2): your own message the server refused, only you see it (the game-drawn box shows it in red).
    enum Kind : std::uint8_t { player = 0, notice = 1, reply = 2, error = 3 };
    struct Line {
        std::uint64_t at{};  ///< when the client received it; 0: empty slot
        std::uint8_t kind{}, staff{};
        std::uint8_t earlier{};  ///< 0.2.41.2: said before you joined (the chat box dims it); the feed never has one
        std::uint8_t whole{};    ///< 1: `text` is the finished line the server wrote: drawn alone, without the sender
        char colour{}, nameColour{};  ///< markup letters the server chose; 0: SixM's own
        std::uint8_t reserved[2]{};
        char tag[8]{};       ///< operator tag (HOST, ADMIN, DEV, MOD, STAFF) or empty
        char from[32]{};
        char text[200]{};
    };
    std::uint32_t version{currentVersion}, pid{};
    std::uint64_t stamp{};  ///< last write
    std::uint32_t open{};   ///< 1 while the chat box (the page) is open: the feed is hidden
    std::uint32_t count{};
    std::uint32_t place{};    ///< ChatPlace
    std::uint32_t showMs{};   ///< how long a line stays; 0: defaultShowMs
    std::array<Line, maxLines> lines{};  ///< oldest first, `count` used
};

/// Copies `s` into a fixed field, cut between UTF-8 characters, always terminated.
template <std::size_t N> inline void chatFeedCopy(char (&out)[N], std::string_view s) {
    std::size_t n = std::min(s.size(), N - 1);
    while (n > 0 && n < s.size() && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;  // not inside a character
    std::copy_n(s.data(), n, out);
    out[n] = 0;
}

/// The operator tag the chat page shows for a role (chat-model.js ROLE); empty for players.
inline std::string_view chatFeedTag(std::string_view role) {
    if (role == "owner") return "HOST";
    if (role == "admin") return "ADMIN";
    if (role == "developer") return "DEV";
    if (role == "moderator") return "MOD";
    if (role == "viewer") return "STAFF";
    return {};
}

/// Adds a received line (already cleaned of control characters and colour codes: shared/chat_history.hpp); the oldest
/// goes when full. `line`: the server's own finished line, shown instead of the sender and the text.
inline void chatFeedAdd(ChatFeed &f, std::uint64_t now, std::string_view kind, std::string_view role, std::string_view from,
                        std::string_view text, std::string_view line = {}, char colour = 0, char nameColour = 0) {
    if (text.empty()) return;
    if (f.count > ChatFeed::maxLines) f.count = ChatFeed::maxLines;
    if (f.count == ChatFeed::maxLines) {
        std::move(f.lines.begin() + 1, f.lines.end(), f.lines.begin());
        --f.count;
    }
    auto &l = f.lines[f.count++];
    l = {};
    l.at = now ? now : 1;
    l.kind = kind == "notice" ? ChatFeed::notice : kind == "reply" ? ChatFeed::reply : kind == "error" ? ChatFeed::error
                                                                                                         : ChatFeed::player;
    const auto tag = chatFeedTag(role);
    l.staff = tag.empty() ? 0 : 1;
    chatFeedCopy(l.tag, tag);
    chatFeedCopy(l.from, from.empty() ? std::string_view("A player") : from);
    l.whole = line.empty() ? 0 : 1;
    l.colour = colour;
    l.nameColour = nameColour;
    chatFeedCopy(l.text, line.empty() ? text : line);
}

/// One chat line as markup: an operator's tag in red, the sender in blue, server notices in yellow, command replies
/// plain (drawn grey), your refused messages in red, a finished line as it is. No stray ~ from a player reaches the markup.
inline std::string chatFeedMarkup(const ChatFeed::Line &l) {
    const auto clean = [](const char *t) {
        std::string out(t);
        std::replace(out.begin(), out.end(), '~', '-');
        return out;
    };
    if (l.kind == ChatFeed::notice) return "~y~" + clean(l.text);
    if (l.kind == ChatFeed::reply) return clean(l.text);
    if (l.kind == ChatFeed::error) return "~r~" + clean(l.text);
    const auto in = [](char letter, char otherwise) {
        return std::string("~") + (letter == 's' || letter && markupColours.find(letter) != std::string_view::npos ? letter : otherwise) + "~";
    };
    const std::string body = l.colour ? in(l.colour, 's') + clean(l.text) : clean(l.text);
    if (l.whole) return body;
    std::string m;
    if (l.tag[0]) m += "~r~" + clean(l.tag) + "~s~ ";
    return m + in(l.nameColour, 'b') + clean(l.from) + "~s~: " + body;
}

/// How visible a line is at `now`: 1 while new, fading to 0 over the last second, 0 when gone or not yet arrived.
inline float chatFeedAlpha(const ChatFeed::Line &l, std::uint64_t now, std::uint64_t showMs = ChatFeed::defaultShowMs) {
    if (!l.at || now < l.at) return 0.f;
    const auto age = now - l.at;
    if (age >= showMs) return 0.f;
    if (age + ChatFeed::fadeMs <= showMs) return 1.f;
    return float(showMs - age) / float(ChatFeed::fadeMs);
}

/// The record as the game may use it: this game's, fresh, with terminated text; false: draw nothing.
inline bool chatFeedUsable(ChatFeed &f, std::uint32_t pid, std::uint64_t now) {
    if (f.version != ChatFeed::currentVersion || f.pid != pid || !f.stamp || f.stamp > now + 1000 || now - f.stamp > ChatFeed::staleMs)
        return false;
    if (f.count > ChatFeed::maxLines) f.count = ChatFeed::maxLines;
    for (auto &l : f.lines) {
        l.tag[sizeof(l.tag) - 1] = l.from[sizeof(l.from) - 1] = l.text[sizeof(l.text) - 1] = 0;
        if (l.kind > ChatFeed::error) l.kind = ChatFeed::player;
    }
    return true;
}

}  // namespace sixm::larp
