#pragma once
// The SixM Online lobby chat box, drawn by the game (0.2.41.2).
// Y opens it over the game like GTA Online's and FiveM's chat: the game window keeps the
// focus, the game module reads the keys (ViceHook's keyboard handler) and keeps them from the game while the box is
// open, and draws the box with the HUD's own drawing (presenter_text.hpp drawChatBox). Nothing is a separate window,
// so it shows wherever the HUD shows (windowed, borderless, any monitor, after Alt+Tab).
//
// Two records, both mappings owned by the network client (client/ui_overlay.cpp), like the ChatFeed:
//   * ChatBook (client -> game): the session's chat lines and your sent messages (Up recalls them), whether this server
//     has the chat, its key, a request to open the box (F8 > Online > Open Chat), and which typed message the client
//     has taken.
//   * ChatTyped (game -> client): the box is open, and the oldest message typed but not yet taken. The client sends it
//     as online.chat.send, exactly as the chat page did; a refusal comes back as a red line only you see.
// The client's CEF chat page stays as the fallback: it opens on Y only while no game module answers on ChatTyped.
//
// Plain data and plain rules (no Windows, no game): the editing, recall, scrolling, key repeat and send queue here are
// what the game module runs and what tests check.
#include "chat_feed.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <string>
#include <string_view>

namespace sixm::larp {

struct ChatBook {
    static constexpr auto channelName = L"ChatBook";
    static constexpr std::uint32_t currentVersion = 2;  ///< 2: colours, place
    static constexpr std::size_t maxLines = 60, maxSent = 10, textBytes = 240;
    static constexpr std::uint64_t staleMs = 3000;  ///< the client rewrites at least once a second
    std::uint32_t version{currentVersion}, pid{};
    std::uint64_t stamp{};
    std::uint32_t enabled{};     ///< 1: this server has the lobby chat (its key opens the box)
    std::uint32_t chatKey{};     ///< the key that opens it (F8 > Online > Controls); 0: Y
    std::uint64_t openSerial{};  ///< bumped by the client: open the box now (F8 > Online > Open Chat)
    std::uint64_t ackSerial{};   ///< the newest ChatTyped::serial the client has taken
    std::uint64_t seq{};         ///< bumped whenever the lines change (the box follows new lines)
    std::uint32_t count{}, sentCount{};
    std::uint32_t place{}, reserved{};  ///< ChatPlace
    std::array<ChatFeed::Line, maxLines> lines{};  ///< oldest first, `count` used
    char sent[maxSent][textBytes]{};               ///< your messages, oldest first, `sentCount` used
};

struct ChatTyped {
    static constexpr auto channelName = L"ChatTyped";
    static constexpr std::uint32_t currentVersion = 1;
    static constexpr std::uint64_t staleMs = 3000;  ///< the game rewrites at least once a second while it runs
    std::uint32_t version{currentVersion}, pid{};
    std::uint64_t stamp{};         ///< fresh: the game draws the chat box itself (the client leaves its key alone)
    std::uint32_t open{};          ///< the box is open now
    std::uint32_t reserved{};
    std::uint64_t openedSerial{};  ///< the ChatBook::openSerial the game has acted on
    std::uint64_t serial{};        ///< the message in `text`; 0: none
    char text[ChatBook::textBytes]{};
};

/// The book as the game may use it: this game's, fresh, terminated, counts in range; false: no chat box.
inline bool chatBookUsable(ChatBook &b, std::uint32_t pid, std::uint64_t now) {
    if (b.version != ChatBook::currentVersion || b.pid != pid || !b.stamp || b.stamp > now + 1000 || now - b.stamp > ChatBook::staleMs)
        return false;
    b.count = std::min<std::uint32_t>(b.count, ChatBook::maxLines);
    b.sentCount = std::min<std::uint32_t>(b.sentCount, ChatBook::maxSent);
    for (auto &l : b.lines) {
        l.tag[sizeof(l.tag) - 1] = l.from[sizeof(l.from) - 1] = l.text[sizeof(l.text) - 1] = 0;
        if (l.kind > ChatFeed::error) l.kind = ChatFeed::player;
    }
    for (auto &s : b.sent) s[ChatBook::textBytes - 1] = 0;
    return true;
}

/// The typed record as the client may use it: this game's and fresh, its text terminated.
inline bool chatTypedUsable(ChatTyped &t, std::uint32_t pid, std::uint64_t now) {
    if (t.version != ChatTyped::currentVersion || t.pid != pid || !t.stamp || t.stamp > now + 1000 || now - t.stamp > ChatTyped::staleMs)
        return false;
    t.text[sizeof(t.text) - 1] = 0;
    return true;
}

// ---- the box ---------------------------------------------------------------------------------------------------

/// What a key does in the open box. Text keys are turned into characters by the game module (the player's keyboard
/// layout); everything else is here.
enum class ChatKey { none, close, send, backspace, del, left, right, home, end, older, newer, pageUp, pageDown, top, bottom, paste, selectAll };

constexpr ChatKey chatKeyAction(std::uint32_t vk, bool ctrl, bool alt) {
    if (alt && !ctrl) return ChatKey::none;  // Alt+Tab and friends: Windows' own
    switch (vk) {
    case 0x1B: return ChatKey::close;       // Esc
    case 0xC4: return ChatKey::close;       // pad B (VK_GAMEPAD_B): pads cannot type
    case 0x0D: return ChatKey::send;        // Enter
    case 0x08: return ChatKey::backspace;
    case 0x2E: return ChatKey::del;
    case 0x25: return ChatKey::left;
    case 0x27: return ChatKey::right;
    case 0x24: return ctrl ? ChatKey::top : ChatKey::home;
    case 0x23: return ctrl ? ChatKey::bottom : ChatKey::end;
    case 0x26: return ChatKey::older;       // Up: your previous message
    case 0x28: return ChatKey::newer;
    case 0x21: return ChatKey::pageUp;      // Page Up / Page Down scroll the history (Page Up is the player list only
    case 0x22: return ChatKey::pageDown;    // while the box is closed)
    case 'V': return ctrl && !alt ? ChatKey::paste : ChatKey::none;
    case 'A': return ctrl && !alt ? ChatKey::selectAll : ChatKey::none;
    default: return ChatKey::none;
    }
}

/// Keys the box repeats while held (ViceHook reports each key once): editing, moving and scrolling, and characters.
constexpr bool chatKeyRepeats(ChatKey k) {
    return k == ChatKey::backspace || k == ChatKey::del || k == ChatKey::left || k == ChatKey::right || k == ChatKey::pageUp ||
           k == ChatKey::pageDown;
}

inline bool utf8Continuation(char c) { return (static_cast<unsigned char>(c) & 0xC0) == 0x80; }

/// The input line, your message recall and the history scroll. Byte offsets into UTF-8, always on a character start.
class ChatBox {
  public:
    static constexpr std::size_t maxBytes = 238;  ///< the server takes 240
    static constexpr int pageLines = 4;

    [[nodiscard]] bool isOpen() const { return open_; }
    [[nodiscard]] const std::string &text() const { return text_; }
    [[nodiscard]] std::size_t caret() const { return caret_; }
    [[nodiscard]] bool selectedAll() const { return all_; }
    /// Lines scrolled up from the newest (0: following new lines).
    [[nodiscard]] int scroll() const { return scroll_; }

    void open() {
        open_ = true;
        text_.clear();
        caret_ = 0;
        scroll_ = 0;
        recall_ = -1;
        draft_.clear();
        all_ = false;
    }
    void close() {
        open_ = false;
        text_.clear();
        caret_ = 0;
        all_ = false;
    }
    /// Typed text at the caret: control characters dropped, cut to maxBytes on a character boundary. Returns whether
    /// anything went in.
    bool insert(std::string_view utf8) {
        std::string clean;
        for (char c : utf8)
            if (static_cast<unsigned char>(c) >= 0x20 && c != 0x7F) clean += c;
        if (clean.empty()) return false;
        if (all_) clearAll();
        std::size_t room = maxBytes > text_.size() ? maxBytes - text_.size() : 0;
        if (clean.size() > room) {
            while (room > 0 && utf8Continuation(clean[room])) --room;
            clean.resize(room);
        }
        if (clean.empty()) return false;
        text_.insert(caret_, clean);
        caret_ += clean.size();
        recall_ = -1;
        return true;
    }
    void backspace(bool word) {
        if (all_) return clearAll();
        const std::size_t from = word ? wordLeft(caret_) : prev(caret_);
        text_.erase(from, caret_ - from);
        caret_ = from;
    }
    void erase(bool word) {
        if (all_) return clearAll();
        const std::size_t to = word ? wordRight(caret_) : next(caret_);
        text_.erase(caret_, to - caret_);
    }
    void left(bool word) {
        all_ = false;
        caret_ = word ? wordLeft(caret_) : prev(caret_);
    }
    void right(bool word) {
        all_ = false;
        caret_ = word ? wordRight(caret_) : next(caret_);
    }
    void home() {
        all_ = false;
        caret_ = 0;
    }
    void end() {
        all_ = false;
        caret_ = text_.size();
    }
    void selectAll() { all_ = !text_.empty(); }
    /// Enter: the message to send (trimmed; empty: nothing to send) and the box closes.
    std::string submit() {
        std::string t = text_;
        const auto b = t.find_first_not_of(' ');
        t = b == std::string::npos ? std::string() : t.substr(b, t.find_last_not_of(' ') - b + 1);
        close();
        return t;
    }
    /// Up / Down through your sent messages (`sent` oldest first); Down past the newest gives back what you were typing.
    void older(const std::deque<std::string> &sent) {
        if (sent.empty()) return;
        if (recall_ < 0) {
            draft_ = text_;
            recall_ = static_cast<int>(sent.size());
        }
        if (recall_ == 0) return;
        --recall_;
        show(sent[static_cast<std::size_t>(recall_)]);
    }
    void newer(const std::deque<std::string> &sent) {
        if (recall_ < 0) return;
        if (++recall_ >= static_cast<int>(sent.size())) {
            recall_ = -1;
            show(draft_);
            return;
        }
        show(sent[static_cast<std::size_t>(recall_)]);
    }
    /// Scrolls the history by `lines` (positive: older), within 0..maxScroll.
    void scrollBy(int lines, int maxScroll) { scroll_ = std::clamp(scroll_ + lines, 0, std::max(0, maxScroll)); }
    void scrollTo(int lines) { scroll_ = std::max(0, lines); }
    /// A line arrived: a reader scrolled up keeps the same lines in view (they moved up by one).
    void lineArrived(int maxScroll) {
        if (scroll_ > 0) scroll_ = std::min(scroll_ + 1, std::max(0, maxScroll));
    }

  private:
    void clearAll() {
        text_.clear();
        caret_ = 0;
        all_ = false;
    }
    void show(const std::string &t) {
        text_ = t.substr(0, maxBytes);
        while (!text_.empty() && text_.size() < t.size() && utf8Continuation(t[text_.size()])) text_.pop_back();
        caret_ = text_.size();
        all_ = false;
    }
    [[nodiscard]] std::size_t prev(std::size_t i) const {
        if (i == 0) return 0;
        --i;
        while (i > 0 && utf8Continuation(text_[i])) --i;
        return i;
    }
    [[nodiscard]] std::size_t next(std::size_t i) const {
        if (i >= text_.size()) return text_.size();
        ++i;
        while (i < text_.size() && utf8Continuation(text_[i])) ++i;
        return i;
    }
    [[nodiscard]] std::size_t wordLeft(std::size_t i) const {
        while (i > 0 && text_[i - 1] == ' ') --i;
        while (i > 0 && text_[i - 1] != ' ') --i;
        return i;
    }
    [[nodiscard]] std::size_t wordRight(std::size_t i) const {
        while (i < text_.size() && text_[i] != ' ') ++i;
        while (i < text_.size() && text_[i] == ' ') ++i;
        return i;
    }
    bool open_ = false, all_ = false;
    std::string text_, draft_;
    std::size_t caret_ = 0;
    int scroll_ = 0, recall_ = -1;
};

/// ViceHook reports a key once when it goes down: the box repeats a held key itself, like a text field (first after
/// delayMs, then every rateMs).
class KeyRepeat {
  public:
    static constexpr std::uint64_t delayMs = 450, rateMs = 33;
    void down(std::uint32_t vk, std::uint64_t now) {
        vk_ = vk;
        next_ = now + delayMs;
    }
    void up(std::uint32_t vk) {
        if (vk == vk_) vk_ = 0;
    }
    void clear() { vk_ = 0; }
    /// The held key when a repeat is due (once per call at most), else 0.
    std::uint32_t due(std::uint64_t now) {
        if (!vk_ || now < next_) return 0;
        next_ += rateMs;
        if (next_ <= now) next_ = now + rateMs;  // a long frame repeats once, not a burst
        return vk_;
    }

  private:
    std::uint32_t vk_ = 0;
    std::uint64_t next_ = 0;
};

/// Messages typed but not yet taken by the client: the oldest is offered (ChatTyped) until the client acknowledges its
/// serial (ChatBook::ackSerial). A few at most; more are refused, as the server would rate-limit them anyway.
class ChatOutbox {
  public:
    static constexpr std::size_t maxPending = 4;
    bool push(std::string text) {
        if (pending_.size() >= maxPending || text.empty()) return false;
        pending_.push_back({++serial_, std::move(text)});
        return true;
    }
    void ack(std::uint64_t serial) {
        while (!pending_.empty() && pending_.front().serial <= serial) pending_.pop_front();
    }
    /// Fills the record's message: the oldest pending one, or the last serial with no text when none is pending.
    void offer(ChatTyped &t) const {
        if (pending_.empty()) {
            t.serial = 0;
            t.text[0] = 0;
            return;
        }
        t.serial = pending_.front().serial;
        chatFeedCopy(t.text, pending_.front().text);
    }
    [[nodiscard]] std::size_t size() const { return pending_.size(); }

  private:
    struct Item {
        std::uint64_t serial;
        std::string text;
    };
    std::deque<Item> pending_;
    std::uint64_t serial_ = 0;
};

}  // namespace sixm::larp
