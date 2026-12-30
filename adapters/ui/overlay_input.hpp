#pragma once
// How SixM's in-game pages take the game's input and give it back (0.2.41.1).
// Plain rules and small state machines, no Windows, so tests run them without a game:
//
//   * visibleArea: the part of the game's client area the player can see. A windowed game may be larger than its
//     monitor (for example a 3840x2160 window on a 2560x1440 monitor); pages are laid out inside the visible part, or
//     the chat box at the bottom left was drawn off screen while the game had its keyboard taken.
//   * CloseGuard: after the last page closes, the game still gets no keys until the key that closed it is released.
//     The game reads the keyboard by polling (GetAsyncKeyState through ViceHook), so an Esc still held when the block
//     lifted opened the pause menu, a held Backspace Larp's map.
//   * Every: a rate for retried Windows calls (taking the foreground, staying above the game window).
//   * hostEchoKey: a host hotkey a SixM page key also presses (VODKA's F5 and F6), sent to the game window again.
//   * HoldReport: the game module's log of when and why SixM keeps the game's input (ViceHook.log "SixM input:").
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace sixm::ui {

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
    [[nodiscard]] bool empty() const { return w <= 0 || h <= 0; }
    friend bool operator==(const Rect &a, const Rect &b) { return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; }
    friend bool operator!=(const Rect &a, const Rect &b) { return !(a == b); }
};

/// `client`: the game's client area in screen pixels; `monitor`: the monitor that shows most of it. Returns the part
/// of the client area on that monitor, in client (surface) pixels; empty when none of it is.
inline Rect visibleArea(const Rect &client, const Rect &monitor) {
    const int left = std::max(client.x, monitor.x), top = std::max(client.y, monitor.y);
    const int right = std::min(client.x + client.w, monitor.x + monitor.w);
    const int bottom = std::min(client.y + client.h, monitor.y + monitor.h);
    if (right <= left || bottom <= top) return {};
    return {left - client.x, top - client.y, right - left, bottom - top};
}

/// Smallest visible part a page may use (a smaller one counts as "the UI cannot show"; the game keeps its input).
inline constexpr int minVisibleW = 480, minVisibleH = 320;
inline bool usable(const Rect &visible) { return visible.w >= minVisibleW && visible.h >= minVisibleH; }

/// Keys that close a page (Esc, Backspace, Enter after a chat line) or toggle one (F1-F12). Held while a page closes,
/// the game must not see them: Esc is the game's pause menu (VODKA Menu=Esc), Backspace Larp's map, Enter its confirm.
constexpr bool closeKey(std::uint32_t vk) {
    return vk == 0x1B || vk == 0x08 || vk == 0x0D || (vk >= 0x70 && vk <= 0x7B);
}

/// A pad button that was down when a page opened is not the page's: the A that chose it in the F8 menu pressed Enter
/// in it. Each one counts again once it was let go. `Pad`: MSix's PadState (its half-way marks for stick and triggers).
class HeldAtOpen {
    unsigned held_{};
    bool open_{};
    static constexpr int stick = 16384, trigger = 128;
    static constexpr unsigned lt = 1u << 16, rt = 1u << 17, sx = 1u << 18, sy = 1u << 19;

  public:
    /// No page has the pad.
    void closed() { open_ = false; }
    /// What the page may see of this reading.
    template <class Pad> Pad filter(Pad p) {
        const unsigned down = p.buttons | (p.left_trigger > trigger ? lt : 0) | (p.right_trigger > trigger ? rt : 0) |
                              (p.thumb_lx > stick || p.thumb_lx < -stick ? sx : 0) | (p.thumb_ly > stick || p.thumb_ly < -stick ? sy : 0);
        held_ = open_ ? held_ & down : down;
        open_ = true;
        p.buttons = static_cast<decltype(p.buttons)>(p.buttons & ~held_);
        if (held_ & lt) p.left_trigger = 0;
        if (held_ & rt) p.right_trigger = 0;
        if (held_ & sx) p.thumb_lx = 0;
        if (held_ & sy) p.thumb_ly = 0;
        return p;
    }
};

/// After the last page closed: keep the game's keyboard withheld (and the overlay's focus, so the key's release goes
/// to the overlay, not the game window) until no close key is held, for at least minMs (the game reads the block one
/// tick late) and at most maxMs (a stuck key never strands the player).
class CloseGuard {
  public:
    static constexpr std::uint64_t minMs = 60, maxMs = 1500;
    /// Call every loop. `pageOpen`: a page has the input now. Returns whether the game must still be kept from keys.
    bool update(std::uint64_t now, bool pageOpen, bool closeKeyHeld) {
        if (pageOpen) {
            wasOpen_ = true;
            active_ = false;
            return false;
        }
        if (wasOpen_) {
            wasOpen_ = false;
            active_ = true;
            closedAt_ = now;
        }
        if (active_) {
            const std::uint64_t since = now >= closedAt_ ? now - closedAt_ : 0;
            if (since >= maxMs || (since >= minMs && !closeKeyHeld)) active_ = false;
        }
        return active_;
    }
    [[nodiscard]] bool active() const { return active_; }

  private:
    bool wasOpen_ = false, active_ = false;
    std::uint64_t closedAt_ = 0;
};

/// True at most once per `period` ms (the first call is due).
class Every {
  public:
    explicit Every(std::uint64_t period) : period_(period) {}
    bool due(std::uint64_t now) {
        if (now < next_) return false;
        next_ = now + period_;
        return true;
    }
    void reset() { next_ = 0; }

  private:
    std::uint64_t period_, next_ = 0;
};

/// The host toggles these on the key's window message in the game window, and a SixM page key presses them too
/// (0.2.41.5: VODKA players could not aim or hit). VODKA (mnk.rs
/// window_message, WM_KEYDOWN): F5 flips its force on-foot mode, F6 its cursor lock; with the cursor unlocked the
/// mouse no longer turns the camera or aims and the cursor shows. SixM's HUD is on F5 and the Online page on F6
/// (game_ui.cpp builtin_placement; a server's page may take them too). The press that opens a page reaches the game
/// window, so VODKA flips. Since 0.2.41.2 the open page takes the foreground (the game module hands it over), so the
/// press that closes it goes to the page and VODKA never flips back: after F6 the cursor stays unlocked. Before
/// 0.2.41.2 the overlay was mostly refused the foreground and the closing press reached the game, flipping it back.
/// So every press of such a key that the game window got and SixM used is sent to the game window once more: the host's
/// toggle is left where it was. Only hosts whose handler is known (VODKA and its forks: family "vodka"); keys the host
/// reads by polling (VODKA's F7, F9, F10) cannot be put back this way and SixM does not bind them.
inline bool hostEchoKey(std::string_view hostProfile, std::uint32_t vk) {
    const std::string_view family = hostProfile.substr(0, hostProfile.find('/'));
    return family == "vodka" && (vk == 0x74 || vk == 0x75);  // F5, F6
}
/// The same from the port itself: a port that has these toggles says so in its log, so its program (or the library that
/// holds the game) carries the sentence. TEQUILA, the Hustler family and others flip the cursor lock on F6 too, LarpCity
/// and Larp More Better only the on-foot mode on F5 (all read 2026-12-30); a server owner's mouse stayed stuck because
/// only the "vodka" family was put back. Bit 1: F5, bit 2: F6. `program` may be given in parts that overlap by 64 bytes.
inline unsigned portToggles(std::string_view program) {
    return (program.find("on-foot mode toggled (F5)") != std::string_view::npos ? 1u : 0u) |
           (program.find("cursor lock toggled (F6)") != std::string_view::npos ? 2u : 0u);
}
inline bool portEchoKey(unsigned toggles, std::uint32_t vk) { return (vk == 0x74 && (toggles & 1u)) || (vk == 0x75 && (toggles & 2u)); }

/// The mouse is free in a port that locks it on F6: the pointer shows over the game, neither camera nor aim follow it, and
/// nothing of SixM is open. F6 pressed while SixM was not in the game yet does that, and only F6 undoes it. Says so once
/// it has lasted `afterMs`, at most every `againMs`.
class FreeMouse {
  public:
    static constexpr std::uint64_t afterMs = 5000, againMs = 60000;
    bool update(std::uint64_t now, bool free) {
        if (!free) { since_ = 0; return false; }
        if (!since_) since_ = now ? now : 1;
        if (now - since_ < afterMs || (said_ && now - said_ < againMs)) return false;
        said_ = now;
        return true;
    }

  private:
    std::uint64_t since_ = 0, said_ = 0;
};

/// lParam of the WM_KEYDOWN (`up` false) or WM_KEYUP sent with it: one press, the key's scan code, not a repeat
/// (VODKA ignores a WM_KEYDOWN with bit 30, the previous state, set).
constexpr std::uint32_t keyMessageLParam(std::uint32_t scanCode, bool up) {
    return 1u | ((scanCode & 0xFFu) << 16) | (up ? (1u << 30) | (1u << 31) : 0u);
}

/// The game module's evidence of SixM keeping the game's input (ViceHook's blockGameInput: every key the game polls,
/// and with them the mouse buttons it polls, which VODKA uses for aim and attack). Called every frame with why it is
/// kept now; returns a line for ViceHook.log when that starts, when it ends (how long, and every reason seen), and
/// every longMs while it lasts. Empty otherwise.
class HoldReport {
  public:
    enum Why : unsigned { chatBox = 1, chatClosing = 2, page = 4 };
    static constexpr std::uint64_t longMs = 10000;
    std::string update(std::uint64_t now, unsigned why) {
        if (!why) {
            if (!since_) return {};
            std::string line = "SixM input: the game has its keys and mouse buttons back after " + std::to_string(now - since_) +
                               " ms (" + names(seen_) + ")";
            since_ = 0;
            seen_ = 0;
            return line;
        }
        if (!since_) {
            since_ = now ? now : 1;
            seen_ = why;
            nextLong_ = since_ + longMs;
            return "SixM input: the game's keys and mouse buttons are kept from it (" + names(why) + ")";
        }
        seen_ |= why;
        if (now < nextLong_) return {};
        nextLong_ = now + longMs;
        return "SixM input: the game's keys and mouse buttons kept for " + std::to_string((now - since_) / 1000) + " s (" +
               names(why) + ")";
    }
    [[nodiscard]] bool holding() const { return since_ != 0; }

  private:
    static std::string names(unsigned why) {
        std::string s;
        auto add = [&](unsigned bit, const char *name) {
            if (!(why & bit)) return;
            if (!s.empty()) s += ", ";
            s += name;
        };
        add(chatBox, "chat box open");
        add(chatClosing, "chat box closing key held");
        add(page, "SixM page");
        return s;
    }
    std::uint64_t since_ = 0, nextLong_ = 0;
    unsigned seen_ = 0;
};

/// A page that cannot be seen must not keep the game's input: once a page has been open this long while the overlay
/// could not show it (off screen, under the game window), the pages close and the game gets its input back.
class UnseenPage {
  public:
    static constexpr std::uint64_t limitMs = 2000;
    /// Returns true once when the pages should close.
    bool update(std::uint64_t now, bool pageOpen, bool seen) {
        if (!pageOpen || seen) {
            since_ = 0;
            return false;
        }
        if (!since_) since_ = now ? now : 1;
        if (now - since_ < limitMs) return false;
        since_ = 0;
        return true;
    }

  private:
    std::uint64_t since_ = 0;
};

} // namespace sixm::ui
