#pragma once
// The game module's side of the game-drawn lobby chat box (chat_box.hpp, 0.2.41.2). Include after <main.h> and
// presenter_text.hpp (ViceHook's keyboard handler, blockGameInput and drawing; RecordChannel).
//
// Runs on ViceHook's tick thread only: its keyboard handler (key) is called right before the script fibers in the same
// tick (update, and the presenter's drawing), so nothing here needs a lock.
//
//   * The chat key (Y unless the player changed it) opens the box while a SixM Online session is live and the player
//     is in the world. The game window keeps the focus; nothing else opens.
//   * While it is open every key goes to the box and none to the game (blockGameInput every frame) or to SixM's pages.
//     Enter sends and closes, Esc (or a pad's B) closes. Characters come from the player's keyboard layout
//     (ToUnicodeEx), so Shift, Caps Lock and AltGr type what they type in any text box.
//   * After it closes the game still gets no keys until Esc / Enter / Backspace are released (adapters/ui/overlay_input.hpp
//     CloseGuard): the game reads the keyboard by polling, so a held Esc would open its pause menu.
//   * A box that was not drawn for half a second (no SixM text on screen: loading, a cutscene) closes: an invisible
//     box never keeps the player's keys.
#include "chat_box.hpp"
#include "observation_channel.hpp"
#include "../ui/overlay_input.hpp"

#include <cstdio>
#include <deque>
#include <string>

namespace sixm::larp {

class ChatBoxHost {
  public:
    /// Set every tick: a SixM Online session is live, the player is in the world, nothing else (the creator) has the
    /// controls. A box open when this goes false closes.
    void setAllowed(bool allowed, std::uint64_t now) {
        allowed_ = allowed;
        if (!allowed && box_.isOpen()) close(now, "no world");
    }
    [[nodiscard]] bool isOpen() const { return box_.isOpen(); }
    /// Closed, but the game still gets no keys until the closing key is up (CloseGuard).
    [[nodiscard]] bool closing() const { return !box_.isOpen() && guard_.active(); }
    /// The client speaks the game-drawn chat (its book is fresh).
    [[nodiscard]] bool native() const { return bookOn_; }

    /// A key transition from ViceHook's keyboard handler (only while the game window has the focus). True: the box took
    /// it, nothing else may act on it.
    bool key(std::uint32_t vk, bool down, std::uint64_t now) {
        if (vk == 0 || vk > 0xFF) return false;
        if (vk == VK_CAPITAL && down) caps_ = !caps_;
        held_[vk] = down;
        if (!down) {
            repeat_.up(vk);
            return box_.isOpen() || guard_.active();
        }
        if (!box_.isOpen()) {
            if (!usable() || vk != chatKey() || ctrl() || alt() || shift() || guard_.active()) return false;
            open(now);
            return true;
        }
        apply(vk, now);
        return true;
    }

    /// Every frame. Reads the client's book (10 times a second), writes the typed record, repeats a held key, keeps the
    /// game's input while the box is open or a closing key is held. Returns whether it needs every frame.
    bool update(std::uint64_t now) {
        const auto pid = GetCurrentProcessId();
        if (now >= bookReadAt_) {
            bookReadAt_ = now + 100;
            readBook(pid, now);
        }
        if (box_.isOpen()) {
            if (const auto vk = repeat_.due(now)) apply(vk, now);
            if (now > drawnAt_ + 500 && now > openedAt_ + 500) close(now, "not on screen");
        }
        const bool held = guard_.update(now, box_.isOpen(), closeKeyHeld());
        if (box_.isOpen() || held) blockGameInput(VH_BLOCK_KEYBOARD | VH_BLOCK_PAD_NAV);
        if (bookOn_ && (typedDirty_ || now >= typedAt_)) {
            ChatTyped t{};
            t.pid = pid;
            t.stamp = now;
            t.open = box_.isOpen() ? 1 : 0;
            t.openedSerial = openedSerial_;
            outbox_.offer(t);
            if (typed_.write(pid, t)) {
                typedDirty_ = false;
                typedAt_ = now + 500;
            }
        }
        return box_.isOpen() || held;
    }

    /// Draws the open box (presenter_text.hpp drawChatBox). Returns whether it drew.
    bool draw(PresenterText &text, std::uint64_t now) {
        if (!box_.isOpen()) return false;
        PresenterText::ChatBoxView v;
        v.lines = book_.lines.data();
        v.count = bookOn_ ? book_.count : 0;
        v.text = box_.text();
        v.caret = box_.caret();
        v.selectedAll = box_.selectedAll();
        v.scroll = box_.scroll();
        v.place = bookOn_ ? book_.place : 0;
        v.caretOn = now - editAt_ < 500 || (now / 530) % 2 == 0;
        int maxScroll = 0;
        const bool drew = text.drawChatBox(v, maxScroll);
        maxScroll_ = maxScroll;
        if (box_.scroll() > maxScroll) box_.scrollTo(maxScroll);
        if (drew) drawnAt_ = now;
        return drew;
    }

  private:
    [[nodiscard]] bool usable() const { return allowed_ && bookOn_ && book_.enabled; }
    [[nodiscard]] std::uint32_t chatKey() const { return book_.chatKey ? book_.chatKey : 'Y'; }
    [[nodiscard]] bool shift() const { return held_[VK_SHIFT] || held_[VK_LSHIFT] || held_[VK_RSHIFT]; }
    [[nodiscard]] bool ctrl() const { return held_[VK_CONTROL] || held_[VK_LCONTROL] || held_[VK_RCONTROL]; }
    [[nodiscard]] bool alt() const { return held_[VK_MENU] || held_[VK_LMENU] || held_[VK_RMENU]; }
    [[nodiscard]] bool closeKeyHeld() const {
        for (std::uint32_t vk = 1; vk < 0xFF; ++vk)
            if (held_[vk] && sixm::ui::closeKey(vk)) return true;
        return false;
    }

    void open(std::uint64_t now) {
        box_.open();
        repeat_.clear();
        openedAt_ = drawnAt_ = editAt_ = now;
        // Caps Lock as Windows has it now; toggled by the presses the box sees.
        caps_ = (GetKeyState(VK_CAPITAL) & 1) != 0;
        typedDirty_ = true;
        ::logLine("SixM chat box: opened");
    }
    void close(std::uint64_t now, const char *why) {
        (void)now;
        box_.close();
        repeat_.clear();
        typedDirty_ = true;
        char line[96];
        std::snprintf(line, sizeof(line), "SixM chat box: closed (%s)", why);
        ::logLine(line);
    }

    void apply(std::uint32_t vk, std::uint64_t now) {
        const bool c = ctrl(), a = alt();
        const ChatKey k = chatKeyAction(vk, c, a);
        bool edited = true;
        switch (k) {
        case ChatKey::close: close(now, "Esc"); return;
        case ChatKey::send: {
            const std::string text = box_.submit();
            if (!text.empty() && !outbox_.push(text)) ::logLine("SixM chat box: message dropped (four still waiting for the client)");
            close(now, text.empty() ? "Enter, nothing typed" : "sent");
            return;
        }
        case ChatKey::backspace: box_.backspace(c); break;
        case ChatKey::del: box_.erase(c); break;
        case ChatKey::left: box_.left(c); break;
        case ChatKey::right: box_.right(c); break;
        case ChatKey::home: box_.home(); break;
        case ChatKey::end: box_.end(); break;
        case ChatKey::older: box_.older(sent_); break;
        case ChatKey::newer: box_.newer(sent_); break;
        case ChatKey::pageUp: box_.scrollBy(ChatBox::pageLines, maxScroll_); edited = false; break;
        case ChatKey::pageDown: box_.scrollBy(-ChatBox::pageLines, maxScroll_); edited = false; break;
        case ChatKey::top: box_.scrollTo(maxScroll_); edited = false; break;
        case ChatKey::bottom: box_.scrollTo(0); edited = false; break;
        case ChatKey::paste: box_.insert(clipboardLine()); break;
        case ChatKey::selectAll: box_.selectAll(); break;
        case ChatKey::none: {
            const std::string s = typed(vk);
            if (s.empty()) return;  // a modifier, a dead key, an F-key: nothing to type
            box_.insert(s);
            repeat_.down(vk, now);
            editAt_ = now;
            return;
        }
        }
        if (chatKeyRepeats(k)) repeat_.down(vk, now);
        if (edited) editAt_ = now;
    }

    /// The character(s) `vk` types with the modifiers held now, in the game window's keyboard layout. Flag 4: the
    /// keyboard's dead-key state is left alone (a dead key types nothing here).
    std::string typed(std::uint32_t vk) const {
        BYTE state[256]{};
        for (std::uint32_t i = 1; i < 0xFF; ++i)
            if (held_[i]) state[i] = 0x80;
        if (shift()) state[VK_SHIFT] = 0x80;
        if (ctrl()) state[VK_CONTROL] = 0x80;
        if (alt()) state[VK_MENU] = 0x80;
        if (caps_) state[VK_CAPITAL] |= 1;
        if (ctrl() && !alt()) return {};  // Ctrl+letter is a shortcut, not text
        const HKL layout = GetKeyboardLayout(GetWindowThreadProcessId(GetForegroundWindow(), nullptr));
        wchar_t buf[8]{};
        const int n = ToUnicodeEx(vk, MapVirtualKeyExW(vk, MAPVK_VK_TO_VSC, layout), state, buf, 8, 0x4, layout);
        if (n <= 0) return {};
        return utf8(buf, n);
    }
    static std::string utf8(const wchar_t *w, int n) {
        char out[64]{};
        const int m = WideCharToMultiByte(CP_UTF8, 0, w, n, out, sizeof(out), nullptr, nullptr);
        return m > 0 ? std::string(out, std::size_t(m)) : std::string();
    }
    /// The clipboard's text up to its first line break (a chat line is one line).
    static std::string clipboardLine() {
        std::string out;
        if (!OpenClipboard(nullptr)) return out;
        if (HANDLE h = GetClipboardData(CF_UNICODETEXT))
            if (const auto *w = static_cast<const wchar_t *>(GlobalLock(h))) {
                int n = 0;
                while (n < 512 && w[n] && w[n] != L'\r' && w[n] != L'\n') ++n;
                if (n > 0) {
                    std::string s(std::size_t(n) * 4, '\0');
                    const int m = WideCharToMultiByte(CP_UTF8, 0, w, n, s.data(), int(s.size()), nullptr, nullptr);
                    if (m > 0) out.assign(s.data(), std::size_t(m));
                }
                GlobalUnlock(h);
            }
        CloseClipboard();
        return out;
    }

    void readBook(DWORD pid, std::uint64_t now) {
        ChatBook &next = scratch_;  // 15 KB: not on the script fiber's stack
        next = {};
        const bool fresh = bookChannel_.read(pid, next) && chatBookUsable(next, pid, now);
        if (!fresh) {
            if (bookOn_) ::logLine("SixM chat box: the client's chat book is gone (the CEF chat page is the fallback)");
            bookOn_ = false;
            if (box_.isOpen()) close(now, "client gone");
            return;
        }
        if (!bookOn_) {
            ::logLine("SixM chat box: the client's chat book is here (Y opens the game-drawn chat)");
            openedSerial_ = next.openSerial;  // an old request does not open the box
            seq_ = next.seq;
        }
        bookOn_ = true;
        outbox_.ack(next.ackSerial);
        if (next.seq != seq_ && box_.isOpen())
            for (std::uint64_t i = seq_; i < next.seq && i < seq_ + 8; ++i) box_.lineArrived(maxScroll_ + 1);
        seq_ = next.seq;
        sent_.clear();
        for (std::uint32_t i = 0; i < next.sentCount; ++i) sent_.emplace_back(next.sent[i]);
        book_ = next;
        if (next.openSerial != openedSerial_) {  // F8 > Online > Open Chat
            openedSerial_ = next.openSerial;
            typedDirty_ = true;
            if (!box_.isOpen() && usable()) open(now);
        }
    }

    ChatBox box_;
    KeyRepeat repeat_;
    ChatOutbox outbox_;
    sixm::ui::CloseGuard guard_;
    ChatBook book_{}, scratch_{};
    std::deque<std::string> sent_;
    HeldChannel<ChatBook> bookChannel_;
    HeldChannel<ChatTyped> typed_;
    bool held_[256]{};
    bool allowed_ = false, bookOn_ = false, caps_ = false, typedDirty_ = true;
    std::uint64_t bookReadAt_ = 0, typedAt_ = 0, openedSerial_ = 0, seq_ = 0;
    std::uint64_t openedAt_ = 0, drawnAt_ = 0, editAt_ = 0;
    int maxScroll_ = 0;
};

}  // namespace sixm::larp
