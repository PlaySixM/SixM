// SixM in-game UI over a windowed game host (C010). See ui_overlay.hpp.
#include "client/ui_overlay.hpp"
#include "client/chat_book.hpp"
#include "client/hud_words.hpp"
#include "client/pages_way.hpp"
#include "client/furniture_mailbox.hpp"
#include "client/house_mailbox.hpp"

#include "adapters/larp/chat_feed.hpp"
#include "adapters/larp/observation_channel.hpp"
#include "adapters/ui/game_ui.hpp"
#include "adapters/ui/overlay_input.hpp"
#include "shared/chat_log.hpp"
#include "shared/command_keys.hpp"
#include "shared/page_open.hpp"
#include "shared/player_options.hpp"
#include "msix/runtime/msix_ui_ipc.h"
#include "msix/runtime/sdk/json.hpp"
#include "msix/runtime/ui_bridge/gamepad.hpp"
#if __has_include("msix/runtime/ui_bridge/pad_chord.hpp")  // an older runtime has neither the chord nor describe()
#include "msix/runtime/ui_bridge/pad_chord.hpp"
#define SIXM_PAD_CHORD 1
#endif
#if __has_include("msix/runtime/ui_bridge/overlay_present.hpp")  // an older runtime shows pages one way only
#include "msix/runtime/ui_bridge/overlay_present.hpp"
#define SIXM_PAGES_WAY 1
#endif
#include "msix/runtime/ui_bridge/host_input_link.hpp"
#include "msix/runtime/ui_bridge/overlay.hpp"
#include "shared/json.hpp"

#include <tlhelp32.h>

#include <chrono>
#include <cstdio>
#include <deque>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <vector>

#pragma comment(lib, "gdi32.lib")

namespace sixm::client {
namespace mui = msix::rt::ui;
namespace json = msix::rt::json;
using Clock = std::chrono::steady_clock;

namespace {

void uiSay(const std::string &s) { std::cout << "{\"event\":\"ui\",\"text\":\"" << jsonEscape(s) << "\"}\n"; }

std::string errorReply(std::int64_t id, const char *code, const char *message) {
    return "{\"t\":\"reply\",\"id\":" + std::to_string(id) + ",\"ok\":false,\"code\":\"" + code + "\",\"message\":\"" +
           message + "\"}";
}

/// The pages' server: this client's own session. Page calls become `ui` commands; replies are matched
/// by request id; notices carrying BRIDGE event JSON are UI events.
class SessionServer final : public sixm::ui::UiServer {
  public:
    explicit SessionServer(ClientSession &s) : session(s) {}
    std::vector<std::string> log; ///< "method ok" / "method failed: code"
    std::vector<std::string> seenEvents; ///< every UI event name received (script checks)
    /// Every UI event as the pages are about to get it (the lobby chat keeps its lines), and the text of each
    /// online.chat.send a page calls (Up recalls it).
    std::function<void(const std::string &)> onEvent;
    std::function<void(std::string_view)> onChatSent;

    void forward(std::string call, std::function<void(std::string)> done) override {
        json::Value v;
        json::ParseError err;
        std::int64_t id = 0;
        std::string method;
        if (json::parse(call, v, err) && v.is_object()) {
            if (auto *i = v.find("id"); i && i->is_number())
                id = static_cast<std::int64_t>(i->number());
            if (auto *m = v.find("method"); m && m->is_string())
                method = m->string();
            if (method == "online.chat.send" && onChatSent)
                if (auto *p = v.find("params"); p && p->is_object())
                    if (auto *t = p->find("text"); t && t->is_string())
                        onChatSent(t->string());
        }
        if (call.size() + 3 > maxText) { // refused, never truncated
            log.push_back(method + " failed: too_large");
            done(errorReply(id, "too_large", "the call is larger than 4 KiB"));
            return;
        }
        Pending p{id, method, "ui " + call, std::move(done)};
        if (!loggedIn)
            queue.push_back(std::move(p));
        else
            send(std::move(p));
    }
    /// A key of [client.command_keys]: the player's own command, and what the server answered.
    void command(std::string line, std::function<void(bool, std::string)> answered) {
        if (!loggedIn) return;
        try {
            commands[session.sendText(Kind::command, line)] = std::move(answered);
        } catch (const std::exception &) {
            answered(false, "the game server is not reachable");
        }
    }
    void take_events(std::vector<std::string> &out) override {
        // Taken right before the pages get them (GameUi::broadcast), with no page call answered in between: a chat page
        // that asked for the history has every line in it, and each later line arrives after the answer.
        if (onEvent)
            for (const auto &e : events)
                onEvent(e);
        out.insert(out.end(), std::make_move_iterator(events.begin()), std::make_move_iterator(events.end()));
        events.clear();
    }
    /// Scripted check only: an event as if the server had sent it (truncated or targeted ones).
    void inject(std::string event) { events.push_back(std::move(event)); }
    void pump() {
        while (loggedIn && !queue.empty()) {
            send(std::move(queue.front()));
            queue.pop_front();
        }
    }
    bool onText(const Message &m) {
        if (m.kind == Kind::notice) {
            if (!m.text.empty() && m.text.front() == '{') {
                events.push_back(m.text);
                json::Value v;
                json::ParseError err;
                if (json::parse(m.text, v, err))
                    if (auto *n = v.find("name"); n && n->is_string())
                        seenEvents.push_back(n->string());
            }
            return false; // the client logs notices as before
        }
        if (m.kind != Kind::result)
            return false;
        if (m.request == 0) { // the client's login: the UI may use the session once it succeeded
            loggedIn = m.status == 0;
            if (!loggedIn)
                failAll("not_logged_in", "login was refused");
            return false;
        }
        if (const auto c = commands.find(m.request); c != commands.end()) {
            const auto answered = std::move(c->second);
            commands.erase(c);
            answered(m.status == 0, m.text);
            return true;
        }
        auto it = pending.find(m.request);
        if (it == pending.end())
            return false; // one of the client's own commands
        Pending p = std::move(it->second);
        pending.erase(it);
        json::Value v;
        json::ParseError err;
        const bool parsed = json::parse(m.text, v, err) && v.is_object();
        const json::Value *ok = parsed ? v.find("ok") : nullptr;
        if (ok && ok->is_bool() && ok->boolean()) {
            log.push_back(p.method + " ok");
        } else {
            const json::Value *code = parsed ? v.find("code") : nullptr;
            log.push_back(p.method + " failed: " + (code && code->is_string() ? code->string() : std::string("error")));
        }
        p.done(parsed ? m.text : errorReply(p.id, "error", "invalid server reply"));
        return true;
    }
    void failAll(const char *code, const char *message) {
        for (auto &[r, p] : pending) {
            log.push_back(p.method + " failed: " + code);
            p.done(errorReply(p.id, code, message));
        }
        pending.clear();
        for (auto &p : queue) {
            log.push_back(p.method + " failed: " + code);
            p.done(errorReply(p.id, code, message));
        }
        queue.clear();
    }
    bool loggedIn = false;

  private:
    struct Pending {
        std::int64_t id;
        std::string method, line;
        std::function<void(std::string)> done;
    };
    void send(Pending p) {
        try {
            const Id request = session.sendText(Kind::command, p.line);
            pending[request] = std::move(p);
        } catch (const std::exception &) {
            log.push_back(p.method + " failed: server_unavailable");
            p.done(errorReply(p.id, "server_unavailable", "the game server is not reachable"));
        }
    }
    ClientSession &session;
    std::deque<Pending> queue;
    std::map<Id, Pending> pending;
    std::map<Id, std::function<void(bool, std::string)>> commands;
    std::vector<std::string> events;
};

// ---- screen evidence for the scripted check -----------------------------------------------------
struct Capture {
    int w = 0, h = 0;
    std::vector<std::uint32_t> px; // 0x00RRGGBB, top-down
};
Capture captureScreen(const RECT &r) {
    Capture c;
    c.w = r.right - r.left;
    c.h = r.bottom - r.top;
    if (c.w <= 0 || c.h <= 0)
        return c;
    HDC screen = GetDC(nullptr);
    if (!screen) return {};
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, c.w, c.h);
    HGDIOBJ old = mem && bmp ? SelectObject(mem, bmp) : nullptr;
    const bool copied=old && old!=HGDI_ERROR && BitBlt(mem, 0, 0, c.w, c.h, screen, r.left, r.top, SRCCOPY | CAPTUREBLT);
    if (old && old!=HGDI_ERROR) SelectObject(mem,old); // GetDIBits requires a deselected bitmap.
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = c.w;
    bi.bmiHeader.biHeight = -c.h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    c.px.resize(static_cast<std::size_t>(c.w) * c.h);
    if (!copied || GetDIBits(mem, bmp, 0, c.h, c.px.data(), &bi, DIB_RGB_COLORS)!=c.h) c.px.clear();
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    for (auto &p : c.px)
        p &= 0xFFFFFF;
    return c;
}
void saveBmp(const Capture &c, const std::filesystem::path &path) {
    if (c.px.empty())
        return;
    BITMAPFILEHEADER fh{};
    BITMAPINFOHEADER ih{};
    ih.biSize = sizeof(ih);
    ih.biWidth = c.w;
    ih.biHeight = -c.h;
    ih.biPlanes = 1;
    ih.biBitCount = 32;
    ih.biCompression = BI_RGB;
    const DWORD bytes = static_cast<DWORD>(c.px.size() * 4);
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(fh) + sizeof(ih);
    fh.bfSize = fh.bfOffBits + bytes;
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char *>(&fh), sizeof(fh));
    out.write(reinterpret_cast<const char *>(&ih), sizeof(ih));
    out.write(reinterpret_cast<const char *>(c.px.data()), bytes);
}
/// Pixels of the game's own colour (SynthApp's sky, the stand-in game window in the test) and others.
std::pair<std::size_t, std::size_t> skyAndOther(const Capture &c) {
    std::size_t sky = 0, other = 0;
    for (auto p : c.px) {
        const int r = (p >> 16) & 0xFF, g = (p >> 8) & 0xFF, b = p & 0xFF;
        (std::abs(r - 89) <= 3 && std::abs(g - 140) <= 3 && std::abs(b - 204) <= 3 ? sky : other) += 1;
    }
    return {sky, other};
}

/// Which of F5 and F6 the running port uses itself (adapters/ui/overlay_input.hpp portToggles): read from the files of its
/// program and of the libraries it loaded, not Windows' own. About 0.1 s for 100 MB, so off the overlay's thread.
unsigned togglesOf(DWORD game) {
    HANDLE snap = INVALID_HANDLE_VALUE;
    for (int i = 0; i < 20 && snap == INVALID_HANDLE_VALUE; ++i) {  // ERROR_BAD_LENGTH while libraries come and go
        snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, game);
        if (snap == INVALID_HANDLE_VALUE && GetLastError() != ERROR_BAD_LENGTH) return 0;
    }
    if (snap == INVALID_HANDLE_VALUE) return 0;
    wchar_t windows[MAX_PATH]{};
    const UINT n = GetWindowsDirectoryW(windows, MAX_PATH);
    unsigned found = 0;
    std::string part;
    MODULEENTRY32W me{sizeof(me)};
    for (BOOL ok = Module32FirstW(snap, &me); ok; ok = Module32NextW(snap, &me)) {
        if (me.modBaseSize < 1u << 20 || (n && _wcsnicmp(me.szExePath, windows, n) == 0)) continue;
        std::ifstream in(std::filesystem::path(me.szExePath), std::ios::binary);
        std::string tail;
        for (std::uint64_t left = 512ull << 20; in && left;) {
            part.assign(tail);
            const std::size_t had = part.size(), want = std::size_t(std::min<std::uint64_t>(left, 4u << 20));
            part.resize(had + want);
            in.read(part.data() + had, std::streamsize(want));
            part.resize(had + std::size_t(in.gcount()));
            left -= want;
            found |= sixm::ui::portToggles(part);
            tail.assign(part.size() > 64 ? part.substr(part.size() - 64) : part);
        }
        if (found == 3) break;
    }
    CloseHandle(snap);
    return found;
}

/// Running processes started from this executable file (the UI host copy this client uses).
int processesOf(const std::filesystem::path &exe) {
    int n = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return -1;
    PROCESSENTRY32W pe{sizeof(pe)};
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (_wcsicmp(pe.szExeFile, exe.filename().c_str()) != 0)
            continue;
        if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID)) {
            wchar_t path[MAX_PATH];
            DWORD len = MAX_PATH;
            if (QueryFullProcessImageNameW(p, 0, path, &len) && _wcsicmp(path, exe.c_str()) == 0)
                ++n;
            CloseHandle(p);
        }
    }
    CloseHandle(snap);
    return n;
}

} // namespace

struct UiOverlay::Impl final : mui::OverlayHandler {
    UiOverlayOptions opt;
    ClientSession &session;
    SessionServer server;
    std::unique_ptr<sixm::ui::GameUi> ui;
    std::unique_ptr<mui::Overlay> overlay;
    mui::HostInputLink link;
    bool ended = false;
    std::vector<mui::HostKey> keys;
    // Controller navigation while a menu has the input (XInput; the scripted check injects its own pad).
    mui::PadState scriptPad{};
    std::unique_ptr<mui::GamepadNavigator> pad;
    mui::XInputPad xinput;
    sixm::ui::HeldAtOpen padHeld;  // the button that opened a page is not a key in it
    std::vector<mui::GamepadNavigator::Event> padEvents;
    std::vector<std::uint32_t> padHotkeys;
    // A controller opens the server's page: RB + D-pad Down (the F8 menu has RB + Left).
#ifdef SIXM_PAD_CHORD
    mui::PadChord pageChord{XINPUT_GAMEPAD_RIGHT_SHOULDER, XINPUT_GAMEPAD_DPAD_DOWN};
#endif
    PageReport pageReport;
    bool otherWay = false;      ///< F8 > Server Pages, last row: show pages the other way (client/pages_way.hpp)
    HMONITOR saidMonitor = nullptr;
    bool gameMenuOpen = false;  ///< the F8 menu has the controller (UiOverlay::setGameMenuOpen)
    Clock::time_point lastFrame{};
    std::string sessionJson = "null"; ///< C016: the latest session status (sixm.session.get)
    bool leaveRequested = false;      ///< SixM Online menu: the player chose Leave Online
    bool choosingCharacter = false, pickerShown = false;
    Clock::time_point nextPickerAttempt{};
    sixm::command_keys::Presses commandKeys;  ///< [client.command_keys]
    bool openCharacter = false;       ///< SixM Online menu: open the character page next frame
    bool openChat = false;            ///< F8 menu > Online > Open Chat: open the chat next frame
    sixm::content::PageWait pageWait;  ///< openPage asked for while still joining
    std::string openPage;             ///< 0.2.43: a server page the server asked to open (online.page.open), next frame
    sixm::content::PagePlace pagePlace;  ///< where a prompt opened it
    std::uint64_t swapUntil = 0;      ///< openPage waits until then for the server page it replaces to close
    // SixM Online furniture (online.furniture's editor page): its input goes to the game (FurnitureControl), the game's
    // status is the answer; Done / Property close it (and Property opens the Homes page once it is closed).
    client::FurnitureEditorLink furniture;
    std::string furniturePage;        ///< the editor page's id (the server page that called online.furniture.pointer)
    bool closeFurniture = false;
    std::string openAfterFurniture;   ///< a page to open once the editor closed ("homes")
    // SixM Builder (online.builder's page), the same way: its input and drawing go to the game (HouseControl).
    client::HouseEditorLink builder;
    std::string builderPage;
    bool closeBuilder = false;
    std::map<std::string, std::uint32_t> hotkeys;  ///< the player's key bindings, by resource (kept across reloads)
    // The lobby chat (0.2.41): the session's lines and your sent messages for the chat page (sixm.chat.history), and
    // the chat log on this PC (shared/chat_log.hpp; none with --chat-log off).
    sixm::chat::ChatHistory chat;
    std::unique_ptr<sixm::chat::ChatLog> chatLog;
    // 0.2.41.1: the newest lines also show over the game while the chat box is closed (adapters/larp/chat_feed.hpp).
    sixm::larp::RecordChannel<sixm::larp::ChatFeed> feedChannel;
    sixm::larp::ChatFeed feed{};
    bool feedBound = false, feedDirty = true;
    std::uint64_t feedNextWrite = 0, feedNextBind = 0;
    // 0.2.41.2: the chat box is drawn by the game (adapters/larp/chat_box.hpp). The client keeps the book (the session's
    // lines, your sent messages, whether the server has the chat and its key) and sends what the player typed there.
    // While the game module answers on ChatTyped, the chat key is the game's: the CEF chat page stays the fallback.
    sixm::larp::RecordChannel<sixm::larp::ChatBook> bookChannel;
    sixm::larp::RecordChannel<sixm::larp::ChatTyped> typedChannel;
    sixm::larp::ChatBook book{};
    bool bookBound = false, bookDirty = true, nativeChat = false;
    std::uint64_t bookNextWrite = 0, bookNextBind = 0, typedNextRead = 0, lastTaken = 0;
    bool chatBoxOpen = false;  ///< the player writes in the game's chat box
    std::int64_t nextSendId = 1'000'000'000;  // the pages' ids count from 1; these never meet them
    [[nodiscard]] std::uint32_t chatKey() const {
        const auto *r = ui ? ui->resource("chat") : nullptr;
        return r && r->placement.hotkey ? r->placement.hotkey : 'Y';
    }
    void publishBook(std::uint64_t now) {
        if (!bookBound) {
            if (now < bookNextBind || !opt.gamePid)
                return;
            bookNextBind = now + 2000;
            bookChannel.close();
            typedChannel.close();
            if (!(bookBound = bookChannel.open(opt.gamePid, true) && typedChannel.open(opt.gamePid, true)))
                return;
            book.pid = opt.gamePid;
            uiSay("chat box: the game draws it when its module answers (chat book open)");
        }
        // What the game typed: the oldest message it has not seen taken, ten times a second.
        if (now >= typedNextRead) {
            typedNextRead = now + 50;
            sixm::larp::ChatTyped t{};
            if (typedChannel.transfer(t, false)) {
                const bool fresh = sixm::larp::chatTypedUsable(t, opt.gamePid, now);
                chatBoxOpen = fresh && t.open;
                if (fresh != nativeChat) {
                    nativeChat = fresh;
                    uiSay(fresh ? "chat box: drawn by the game (its key opens it there)"
                                : "chat box: the game module does not answer; the chat page opens on its key");
                }
                if (fresh && t.serial > lastTaken && t.text[0]) {
                    lastTaken = t.serial;
                    book.ackSerial = t.serial;
                    bookDirty = true;
                    sendTyped(t.text);
                }
            }
        }
        const std::uint32_t enabled = ui && ui->resource("chat") && ui->enabled("chat") && server.loggedIn ? 1 : 0;
        const std::uint32_t key = chatKey();
        if (enabled != book.enabled || key != book.chatKey) {
            book.enabled = enabled;
            book.chatKey = key;
            bookDirty = true;
        }
        if (!bookDirty && now < bookNextWrite)
            return;
        book.stamp = now;
        if (bookDirty)
            sixm::client::fillChatBook(book, chat);
        if (bookChannel.transfer(book, true)) {
            bookDirty = false;
            bookNextWrite = now + 1000;
        }
    }
    void sendTyped(const std::string &text) {
        const std::int64_t id = nextSendId++;
        server.forward(sixm::client::chatSendCall(id, text), [this](std::string reply) {
            const std::string refusal = sixm::client::chatSendRefusal(reply);
            uiSay("chat box: " + (refusal.empty() ? std::string("message sent") : refusal));
            if (refusal.empty())
                return;
            sixm::chat::ChatLine line;
            line.text = refusal;
            line.kind = "error";
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::system_clock::now().time_since_epoch()).count();
            if (chat.add(std::move(line), ms)) {
                ++book.seq;
                sixm::larp::chatFeedAdd(feed, GetTickCount64(), "error", "", "", refusal);
                feedDirty = bookDirty = true;
            }
        });
    }
    // The words a server replaced in what the game module draws (client/hud_words.hpp): written once and on a change.
    sixm::larp::RecordChannel<sixm::words::HudWords> wordsChannel;
    sixm::words::HudWords words{};
    bool wordsBound = false, wordsDirty = true;
    std::uint64_t wordsNextBind = 0;
    void publishWords(std::uint64_t now) {
        if (!wordsBound) {
            if (now < wordsNextBind || !opt.gamePid) return;
            wordsNextBind = now + 2000;
            if (!(wordsBound = wordsChannel.open(opt.gamePid, true))) return;
            words.pid = opt.gamePid;
        }
        if (wordsDirty && wordsChannel.transfer(words, true)) wordsDirty = false;
    }
    void publishFeed(std::uint64_t now) {
        if (!feedBound) {
            if (now < feedNextBind || !opt.gamePid)
                return;
            feedNextBind = now + 2000;
            if (!(feedBound = feedChannel.open(opt.gamePid, true)))
                return;
            feed.pid = opt.gamePid;
        }
        static const std::string chatId = "chat";
        const std::uint32_t open = ui && ui->is_open(chatId) ? 1 : 0;
        if (open != feed.open) {
            feed.open = open;
            feedDirty = true;
        }
        if (!feedDirty && now < feedNextWrite)
            return;
        feed.stamp = now;
        if (feedChannel.transfer(feed, true)) {
            feedDirty = false;
            feedNextWrite = now + 1000;
        }
    }

    Impl(UiOverlayOptions o, ClientSession &s) : opt(std::move(o)), session(s), server(s) {}

    // ---- seamless input (0.2.41.1, adapters/ui/overlay_input.hpp) --------------------------------------
    sixm::ui::CloseGuard closeGuard;
    sixm::ui::UnseenPage unseen;
    sixm::ui::Every claimRate{150}, placeRate{250}, mouseRate{250};
    sixm::ui::Rect visible{};
    bool visibleUsable = true, underGame = false;
    int raisedInARow = 0;
    /// A key that closes a page is still down (the real keyboard: this process is not the game, so its
    /// GetAsyncKeyState is not ViceHook's blocked one).
    static bool closeKeyHeld() {
        for (std::uint32_t vk = 1; vk < 0xFF; ++vk)
            if (sixm::ui::closeKey(vk) && (GetAsyncKeyState(static_cast<int>(vk)) & 0x8000))
                return true;
        return false;
    }
    /// Whether the player can see the overlay's pages now: it is shown over the game, the part of the game window on
    /// its monitor is large enough (pages are laid out inside it), and the game window is not above it. Rechecked
    /// every 250 ms; the overlay is put back above the game window when the game rose over it (a game window that is
    /// itself top-most comes above every other top-most window each time it is activated).
    bool overlayShows(std::uint64_t now) {
        if (!overlay || overlay->state() != mui::OverlayState::shown)
            return false;
        if (placeRate.due(now)) {
            placePages();
            keepAboveGame();
        }
        return visibleUsable && !underGame;
    }
    void placePages() {
        const HWND target = overlay->target();
        if (!target || !IsWindow(target))
            return;
        RECT cr{};
        POINT tl{0, 0};
        if (!GetClientRect(target, &cr) || !ClientToScreen(target, &tl))
            return;
        const sixm::ui::Rect client{tl.x, tl.y, cr.right - cr.left, cr.bottom - cr.top};
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (!GetMonitorInfoW(MonitorFromWindow(target, MONITOR_DEFAULTTONEAREST), &mi))
            return;
        // A window covering its monitor is the game's full screen: the whole monitor. A smaller (windowed) one sits
        // inside the work area: the taskbar covers the rest.
        const RECT &m = overlay->target_covers_monitor() ? mi.rcMonitor : mi.rcWork;
        const sixm::ui::Rect area =
            sixm::ui::visibleArea(client, {m.left, m.top, m.right - m.left, m.bottom - m.top});
        const bool all = area.x == 0 && area.y == 0 && area.w == client.w && area.h == client.h;
        visibleUsable = sixm::ui::usable(area);
        if (area != visible) {
            visible = area;
            if (!visibleUsable)
                uiSay("only " + std::to_string(area.w) + "x" + std::to_string(area.h) +
                      " of the game window is on its monitor: SixM's pages cannot show, the game keeps its input");
            ui->set_visible_area(all || !visibleUsable ? sixm::ui::Rect{} : area);
        }
    }
    void keepAboveGame() {
        const HWND self = overlay->window(), target = overlay->target();
        bool under = false;
        int n = 0;
        for (HWND h = GetWindow(self, GW_HWNDPREV); h && n < 512; h = GetWindow(h, GW_HWNDPREV), ++n)
            if (h == target) {
                under = true;
                break;
            }
        if (!under) {
            underGame = false;
            raisedInARow = 0;
            return;
        }
        // Raise it once; it counts as not shown only when the game keeps coming back above it.
        SetWindowPos(self, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        underGame = ++raisedInARow > 2;
        if (raisedInARow == 1 || raisedInARow == 3)
            uiSay(raisedInARow == 1 ? "the game window was above the UI overlay: overlay raised"
                                    : "the game window keeps rising above the UI overlay: pages count as not shown");
    }
    /// A page has the input but the game kept the foreground (Windows refused the overlay the foreground: the key that
    /// opened the page reached it late, or the player clicked the game's title bar or Alt+Tabbed back): ask again,
    /// at most every 150 ms, while the game is in front. The game module hands it over too (vicehook_callback.cpp).
    /// A SixM page key the game window also got, that the host toggles something on (VODKA: F5 force on-foot, F6 cursor
    /// lock; sixm::ui::hostEchoKey): the game window gets the press once more, so the host's toggle is where it was. The
    /// page takes the foreground, so the press that closes it never reaches the game (0.2.41.2): without this, VODKA's
    /// cursor stayed unlocked after the F6 Online page and the mouse no longer aimed.
    void echoHostKey(std::uint32_t vk) {
        // Only F5 and F6 can be a port's own: no other key waits for the scan of the port's files.
        const bool ofPort = (vk == VK_F5 || vk == VK_F6) && sixm::ui::portEchoKey(portKeys(), vk);
        if (!(sixm::ui::hostEchoKey(opt.hostProfile, vk) || ofPort) || !overlay)
            return;
        const HWND target = overlay->target();
        if (!target || !IsWindow(target))
            return;
        const UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
        const bool sent = PostMessageW(target, WM_KEYDOWN, vk, static_cast<LPARAM>(sixm::ui::keyMessageLParam(scan, false))) &&
                          PostMessageW(target, WM_KEYUP, vk, static_cast<LPARAM>(sixm::ui::keyMessageLParam(scan, true)));
        uiSay("F" + std::to_string(vk - VK_F1 + 1) + " is a SixM page key and " + opt.hostProfile.substr(0, opt.hostProfile.find('/')) +
              "'s own toggle: " + (sent ? "sent to the game window again, so the game's toggle is left as it was"
                                        : "could not be sent to the game window again (error " + std::to_string(GetLastError()) + ")"));
    }
    std::future<unsigned> portScan;
    unsigned portKeys_ = 0;
    unsigned portKeys(bool wait = true) {
        if (portScan.valid() && (wait || portScan.wait_for(std::chrono::seconds(0)) == std::future_status::ready)) {
            portKeys_ = portScan.get();
            uiSay("keys the game port uses itself: " + std::string(portKeys_ == 3 ? "F5, F6" : portKeys_ == 2 ? "F6" : portKeys_ == 1 ? "F5" : "none found"));
        }
        return portKeys_;
    }
    sixm::ui::FreeMouse freeMouse;
    /// The port let go of the mouse (F6) and nothing of SixM is open: tell the player which key takes it back.
    void watchMouse(std::uint64_t now) {
        CURSORINFO c{sizeof(c)};
        RECT clip{};
        const HWND game = overlay->target();
        const bool free = game && !gameMenuOpen && !ui->menu_open() && ui->world_ready() && GetForegroundWindow() == game && GetCursorInfo(&c) &&
                          (c.flags & CURSOR_SHOWING) && GetClipCursor(&clip) && clip.right - clip.left >= GetSystemMetrics(SM_CXVIRTUALSCREEN) &&
                          clip.bottom - clip.top >= GetSystemMetrics(SM_CYVIRTUALSCREEN) &&
                          (sixm::ui::hostEchoKey(opt.hostProfile, VK_F6) || (portKeys(false) & 2u));
        if (!freeMouse.update(now, free)) return;
        uiSay("the game port has let go of the mouse (its F6): the player is told");
        sixm::larp::chatFeedAdd(feed, now, "notice", "", "", "Your mouse is free. Press F6 to control the camera again.");
        feedDirty = true;
    }
    /// [client.command_keys] of the server, or this player's own (msix.players.set_client_options).
    void readCommandKeys(const std::string &event) {
        const bool profile = event.find("\"ui.profile\"") != std::string::npos;
        if (!profile && event.find("\"client.options\"") == std::string::npos) return;
        json::Value v;
        json::ParseError err;
        if (!json::parse(event, v, err)) return;
        const auto *name = v.find("name"), *script = v.find("script"), *data = v.find("data");
        if (!name || !name->is_string() || !data || (script && script->is_bool() && script->boolean())) return;
        if (name->string() != "ui.profile" && name->string() != "client.options") return;
        auto keys = sixm::command_keys::read(name->string() == "ui.profile" ? data->find("options") : data);
        if (!keys && name->string() != "ui.profile") return;  // it changes something else
        commandKeys.set(keys ? std::move(*keys) : std::vector<sixm::command_keys::Key>{});
    }
    /// One press of such a key: the command, and its answer in the chat feed as a typed one's.
    void watchCommandKeys(std::uint64_t now) {
        if (commandKeys.empty()) return;
        const bool listening = !opt.script && !gameMenuOpen && !chatBoxOpen && !ui->menu_open() && ui->world_ready() && overlay->target() &&
                               GetForegroundWindow() == overlay->target() && !((GetAsyncKeyState(VK_MENU) | GetAsyncKeyState(VK_CONTROL)) & 0x8000);
        const auto line = commandKeys.update(now, listening, [this](std::uint32_t vk) {
            for (const auto &[resource, own] : hotkeys)
                if (own == vk) return false;  // the player's own chat or player list key comes first
            return (GetAsyncKeyState(static_cast<int>(vk)) & 0x8000) != 0;
        });
        if (line.empty()) return;
        uiSay("key command: " + line);
        server.command(line, [this](bool ok, std::string text) {
            if (text.empty() || text.front() == '{') return;
            uiSay(std::string("key command ") + (ok ? "ok" : "refused"));
            sixm::larp::chatFeedAdd(feed, GetTickCount64(), "notice", "", "", text.substr(0, 200));
            feedDirty = true;
        });
    }
    void claimKeyboard(std::uint64_t now) {
        if (overlay->has_keyboard() || !claimRate.due(now))
            return;
        DWORD pid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        if (pid == opt.gamePid)
            SetForegroundWindow(overlay->window());
    }

    // ---- overlay handler (client thread) ------------------------------------------------------------
    void on_overlay_device(ID3D11Device *device) override {
        if (!device) {
            ui->device_lost();
            return;
        }
        ui->device_created(device);
        if (!ui->started())
            ui->start(overlay->adapter(), overlay->width(), overlay->height(), overlay->scale());
    }
    void on_overlay_render(ID3D11DeviceContext *ctx, ID3D11RenderTargetView *rtv, std::uint32_t w,
                           std::uint32_t h) override {
        lastFrame = Clock::now();
        ui->render(ctx, rtv, w, h);
    }
    /// Draw only when a page published a frame or a view opened, closed or moved; at 4 Hz otherwise as a
    /// safety net. A static HUD then costs almost no GPU time.
    bool overlay_needs_frame() override {
        return ui->dirty() || Clock::now() - lastFrame > std::chrono::milliseconds(250);
    }
    void on_overlay_scale(float s) override { ui->set_scale(s); }
    bool on_overlay_input(const msix_rt_input_event &e) override {
        // The chat key while the overlay has the keyboard but no page is open (a page just closed): the game's chat box
        // opens on it once the game has the keyboard again, never the chat page.
        if (nativeChat && e.kind == MSIX_RT_INPUT_KEY_DOWN && e.virtual_key == chatKey() && !ui->menu_open())
            return true;
        // Esc closes the menus and gives the game its input back (the bridge also never forwards it).
        if (e.kind == MSIX_RT_INPUT_KEY_DOWN && e.virtual_key == VK_ESCAPE && ui->menu_open()) {
            ui->close_menus();
            return true;
        }
        return ui->route_input(e);
    }
    void on_overlay_resized(std::uint32_t w, std::uint32_t h) override { ui->resize(w, h); }
    std::uint32_t overlay_cursor() override { return ui->cursor(); }

    // ---- lifecycle ----------------------------------------------------------------------------------
    bool start() {
        if (opt.host.empty()) { // the UI host copy beside this client
            wchar_t self[MAX_PATH]{};
            GetModuleFileNameW(nullptr, self, MAX_PATH);
            opt.host = std::filesystem::path(self).parent_path() / L"ui_host" / L"msix_cef_ui_host.exe";
        }
        if (!std::filesystem::exists(opt.host)) {
            uiSay("no UI host at " + opt.host.string());
            return false;
        }
        sixm::ui::GameUiConfig c;
        c.host = opt.host;
        // 0.2.43: one container name per installation, not per client process (each join added an ACE to the UI
        // host folder that was never removed; see adapters/ui/container_acl.hpp).
        c.container_id = sixm::ui::install_container_id(opt.host.parent_path());
        c.keep_profiles = opt.keepProfiles;
        c.say = uiSay;
        c.tell = [this](const std::string &line) {
            uiSay("told the player: " + line);
            if (told.size() < 8) told.push_back(line);
        };
        c.on_reply = [this](const std::string &resource, const std::string &) {
            uiSay("call from " + resource + ": " + server.log.back());
        };
        // The lobby chat: every online.chat line is kept (and logged) as the pages get it; the chat page asks for them
        // when it opens.
        if (!opt.chatLogDir.empty()) {
            chatLog = std::make_unique<sixm::chat::ChatLog>(opt.chatLogDir);
            uiSay("chat log: " + opt.chatLogDir.string());
        }
        server.onEvent = [this](const std::string &event) {
            recordChat(event);
            if (sixm::client::applyTexts(event, words)) wordsDirty = true;
            readCommandKeys(event);
            if (auto page = sixm::content::pageToOpen(event); !page.empty()) {
                pagePlace.asked(page, GetTickCount64());
                openPage = std::move(page);
            }
        };
        server.onChatSent = [this](std::string_view text) {
            chat.sent(text);
            bookDirty = true;
        };
        // C016: the session status is the client's own; the game answers it without the server.
        c.local_result = [this](const std::string &method) -> std::optional<std::string> {
            if (method == "sixm.session.get")
                return sessionJson;
            if (method == "sixm.chat.history")
                return chat.json();
            // SixM Online F8 menu > Player: personal options the game applies to the local player only.
            namespace po = sixm::player_options;
            const auto toggle = [](po::Toggle t, const char *name) {
                return std::string("\"") + name + (po::flip(t) ? " on\"" : " off\"");
            };
            if (method == "online.wallet") {  // the server's cash where it said it (0.2.42: the game's wallet holds the loot float)
                const auto server = po::serverCash.load();
                const auto cash = server >= 0 ? server : po::nativeCash.load();
                return cash < 0 ? std::string("{\"cash\":null}") : "{\"cash\":" + std::to_string(cash) + "}";
            }
            if (method == "online.freeroam.god") return toggle(po::god, "God mode");
            if (method == "online.freeroam.never_wanted") return toggle(po::neverWanted, "Never wanted");
            if (method == "online.freeroam.infinite_ammo") return toggle(po::infiniteAmmo, "Infinite ammo");
            if (method == "online.freeroam.stamina") return toggle(po::stamina, "Unlimited stamina");
            if (method == "online.freeroam.clear_wanted") { po::request(po::clearHeat); return std::string("\"Wanted level and heat clearing\""); }
            if (method == "online.freeroam.clear_identification") { po::request(po::clearIdentification); return std::string("\"Police identification clearing\""); }
            if (method == "online.freeroam.weapons_basic") { po::request(po::weaponsBasic); return std::string("\"Basic weapons given\""); }
            if (method == "online.freeroam.weapons_gunslinger") { po::request(po::weaponsGunslinger); return std::string("\"Gunslinger weapons given\""); }
            if (method == "online.freeroam.weapons_heavy") { po::request(po::weaponsHeavy); return std::string("\"Heavy weapons given\""); }
            if (method == "online.freeroam.weapons_stealth") { po::request(po::weaponsStealth); return std::string("\"Stealth weapons given\""); }
            if (method == "sixm.session.leave") {  // SixM Online menu: Leave Online (the client leaves cleanly)
                leaveRequested = true;
                return std::string("{\"leaving\":true}");
            }
            if (method == "sixm.ui.open_character") {  // SixM Online menu: Character -> the character page (F2)
                openCharacter = true;  // done after this frame's UI processing, not inside the call
                return std::string("{\"opening\":true}");
            }
            return std::nullopt;
        };
        // The furniture editor (online.furniture's page): the page's input for the game, never sent to the server.
        c.local_call = [this](const std::string &resource, const std::string &method,
                              const msix::rt::json::Value &params) -> std::optional<std::string> {
            if (method == "online.builder.pointer" || method == "online.builder.close") {
                const auto *own = ui ? ui->resource(resource) : nullptr;
                if (!own || own->server_resource != "online.builder") return std::nullopt;
                builderPage = resource;
                if (method == "online.builder.pointer") return builder.pointer(params, GetTickCount64());
                closeBuilder = true;
                return std::string("{\"closing\":true}");
            }
            if (method != "online.furniture.pointer" && method != "online.furniture.close") return std::nullopt;
            const auto *r = ui ? ui->resource(resource) : nullptr;
            if (!r || r->server_resource != "online.furniture") return std::nullopt;  // the server answers (unknown)
            furniturePage = resource;
            if (method == "online.furniture.pointer") return furniture.pointer(params, GetTickCount64());
            closeFurniture = true;
            const auto *then = params.is_object() ? params.find("then") : nullptr;
            openAfterFurniture = then && then->is_string() && then->string() == "homes" ? "homes" : "";
            return std::string("{\"closing\":true}");
        };
        // Menu UI hosts start on the first open and stop after idleMs without an open menu; the HUD's host
        // runs for the whole session. F9 (kill the menus host) only for the scripted recovery check.
        c.lazy_menus = true;
        c.lazy_community = true;
        c.idle_stop_ms = opt.idleMs;
        c.debug_keys = opt.script;
        ui = std::make_unique<sixm::ui::GameUi>(std::move(c), server);
        if (auto st = ui->prepare(); !st) {
            uiSay(std::string("UI hosts not prepared: ") + st.message());
            return false;
        }
        for (const auto &[resource, vk] : hotkeys) {
            std::string why;
            if (!ui->set_hotkey(resource, vk, &why)) uiSay("key binding for " + resource + " not applied: " + why);
        }
        mui::OverlayConfig oc;
        oc.target_pid = opt.gamePid;
        oc.follow_foreground = !opt.script; // the scripted check runs in the background
        oc.title = L"SixM UI";
#ifdef SIXM_PAGES_WAY
        oc.layered = !opt.pagesFile.empty() && PagesWay::second(opt.pagesFile);
#endif
        overlay = std::make_unique<mui::Overlay>(oc, *this);
        if (auto st = overlay->create(); !st) {
            uiSay(std::string("overlay not created: ") + st.message());
            return false;
        }
        if (!opt.script) portScan = std::async(std::launch::async, togglesOf, DWORD(opt.gamePid));
        const bool linked = link.open(opt.gamePid, mui::HostInputLink::Role::overlay);
        if (!builder.bind(opt.gamePid)) uiSay("house builder link unavailable (the build camera will not follow the page)");
        if (!furniture.bind(opt.gamePid)) uiSay("furniture editor link unavailable (the editor camera will not follow the page)");
        uiSay(std::string("overlay over game process ") + std::to_string(opt.gamePid) + " (" +
              std::to_string(overlay->width()) + "x" + std::to_string(overlay->height()) + "), host input link " +
              (linked ? "open" : "unavailable"));
        if (overlay->target_covers_monitor())
            uiSay("the game window covers its monitor: the UI shows only if it is borderless (DWM-composed), "
                  "not exclusive full screen");
        if (opt.script)
            pad = std::make_unique<mui::GamepadNavigator>([this](mui::PadState &s) {
                s = padHeld.filter(scriptPad);
                return true;
            });
        else
            pad = std::make_unique<mui::GamepadNavigator>([this](mui::PadState &s) {
                if (!xinput.read(s)) return false;
                s = padHeld.filter(s);
                return true;
            });
        if (opt.script)
            scriptStart();
        return true;
    }
    void recordChat(const std::string &event) {
        if (sixm::client::ChatStyle style; sixm::client::parseChatStyle(event, style)) {
            feed.place = book.place = style.place;
            feed.showMs = style.showMs;
            feedDirty = bookDirty = true;
            return;
        }
        if (event.find("\"online.chat\"") == std::string::npos)
            return;  // cheap filter: most events are not chat
        sixm::chat::ChatLine line;
        if (!sixm::chat::parseChatEvent(event, line))
            return;
        const auto now = std::chrono::system_clock::now();
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
        const sixm::chat::ChatLine *kept = chat.add(std::move(line), ms);
        if (kept) {
            ++book.seq;
            bookDirty = true;
        }
        if (kept && !kept->earlier) {  // the lobby's recent lines sent on join stay in the box only
            sixm::larp::chatFeedAdd(feed, GetTickCount64(), kept->kind, kept->role, kept->from, kept->text, kept->line, kept->colour,
                                     kept->nameColour);
            feedDirty = true;
        }
        if (!kept || !chatLog)
            return;
        const std::time_t t = std::chrono::system_clock::to_time_t(now);
        std::tm local{};
        if (localtime_s(&local, &t) == 0)
            (void)chatLog->write(*kept, local);
    }
    void end(bool gameExited) {
        if (ended)
            return;
        ended = true;
        if (ui) {
            ui->stop();
            ui->release();
        }
        if (overlay)
            overlay->destroy();
        link.close();
        uiSay(gameExited ? "ui ended: the game window is gone (UI hosts stopped, profiles removed)" : "ui ended: client stopped");
        if (gameExited && opt.script)
            scriptGameGone();
    }
    // Every 10 s: what the overlay drew and what each UI host's pages sent (frames per second), for the owner's
    // performance runs (docs/PERFORMANCE.md). A page that animates makes its UI host paint up to 60 frames a second.
    std::uint64_t overlayTrouble = 0;
    std::uint64_t nextPadPoll = 0, perfAt = 0, perfFrames = 0, perfSkipped = 0;
    std::vector<std::uint64_t> perfShown;
    void reportPerf(std::uint64_t now) {
        if (!perfAt) perfAt = now;
        if (now - perfAt < 10000 || !overlay || !ui) return;
        const double seconds = double(now - perfAt) / 1000;
        const auto &st = overlay->stats();
#ifdef SIXM_PAD_CHORD
        // A support bundle must show why pages stayed blank: the adapter once, then only when something went wrong.
        if (const auto trouble = 1 + st.raised + st.device_losses + st.present_failures; trouble != overlayTrouble) {
            overlayTrouble = trouble;
            uiSay("overlay: " + overlay->describe());
        }
#endif
        std::ostringstream line;
        line << "{\"event\":\"ui_perf\",\"seconds\":" << seconds << ",\"overlay_fps\":" << double(st.frames - perfFrames) / seconds
             << ",\"overlay_skipped_per_s\":" << double(st.frames_skipped - perfSkipped) / seconds << ",\"hosts\":{";
        perfShown.resize(ui->domain_count());
        for (std::size_t i = 0; i < ui->domain_count(); ++i) {
            auto &d = ui->domain(static_cast<int>(i));
            const std::uint64_t shown = d.bridge ? d.bridge->stats().frames_shown.load() : 0;
            line << (i ? "," : "") << '"' << jsonEscape(d.name) << "\":{\"running\":" << (d.started ? "true" : "false")
                 << ",\"views\":" << d.open.size() << ",\"frames_per_s\":" << double(shown - (std::min)(shown, perfShown[i])) / seconds << '}';
            perfShown[i] = shown;
        }
        line << "}}\n";
        std::cout << line.str();
        perfFrames = st.frames;
        perfSkipped = st.frames_skipped;
        perfAt = now;
    }
    std::vector<std::string> told; ///< for takeTold
#ifdef SIXM_PAGES_WAY
    void watchPages(std::uint64_t now) {
        if (std::exchange(otherWay, false) && !opt.pagesFile.empty()) {
            const bool second = !overlay->layered();
            const auto st = overlay->use_layered(second);
            uiSay(std::string("the player chose the ") + (second ? "second" : "normal") + " way of showing pages" +
                  (st ? "" : std::string(": ") + st.message()) + (PagesWay::keep(opt.pagesFile, overlay->layered()) ? "" : " (not kept)"));
        }
        if (const HMONITOR m = overlay->target() ? MonitorFromWindow(overlay->target(), MONITOR_DEFAULTTONULL) : nullptr; m && m != saidMonitor) {
            saidMonitor = m;
            uiSay("overlay on " + overlay->display());
        }
        PageReport::Now n{now, 0, overlay->stats().frames, overlay->stats().input_events};
        for (std::size_t i = 0; i < ui->domain_count(); ++i)
            if (const auto &d = ui->domain(static_cast<int>(i)); i != sixm::ui::GameUi::kHud && d.bridge) n.pictures += d.bridge->stats().frames_shown.load();
        if (const auto line = pageReport.update(ui->menu_open(), n); !line.empty()) uiSay(line + "; overlay: " + overlay->describe());
    }
#endif
    bool pump() {
        if (ended)
            return false;
        const auto state = overlay->pump();
        if (state == mui::OverlayState::target_gone)
            return false;
        server.pump();
        if (link.is_open()) {
            link.read_keys(keys);
            for (auto &k : keys)
                if (
                    k.down && !k.repeat && !(nativeChat && k.virtual_key == chatKey()))  // the game opens its own chat box
                    if (ui->game_key(k.virtual_key, k.alternate) && !k.alternate) // Only undo a physical host toggle.
                        echoHostKey(k.virtual_key);
            const bool world = !link.host_attached() || link.world() != mui::HostWorld::lost;
            if (!world && ui->world_ready())
                if (auto again = pageWait.lost(GetTickCount64(), [&](const std::string &id) { return ui->is_open(id); }); !again.empty() && openPage.empty()) {
                    uiSay("page " + again + ": the world went as it opened; it opens again when the world is back");
                    openPage = std::move(again);
                }
            ui->set_world(world);
        }
        ui->pump();
        // Open once per selection phase, even when the profile and CEF arrive out of order.
        // Closing the page manually leaves it closed until F2 or the next selection.
        if (choosingCharacter && !pickerShown && server.loggedIn && ui->enabled("character")) {
            if (ui->is_open("character")) pickerShown = true;
            else if (!ui->menu_open() && Clock::now() >= nextPickerAttempt) {
                nextPickerAttempt = Clock::now() + std::chrono::seconds(1);
                pickerShown = ui->toggle("character");
            }
        }
        if (openChat && nativeChat) {  // F8 menu > Online > Open Chat: the game opens its chat box
            openChat = false;
            ++book.openSerial;
            bookDirty = true;
        }
        if (openChat) {  // F8 menu > Online > Open Chat: the chat opens as if its key was pressed
            openChat = false;
            if (!ui->is_open("chat")) (void)ui->toggle("chat");  // refused (and said so) when the server does not enable it
        }
        if (!openPage.empty()) {  // one of the server's pages: online.page.open, or the F8 menu's Server Pages
            const std::string id = openPage;
            const auto *r = ui->resource(id);
            const std::uint64_t at = GetTickCount64();
            bool wait = false;
            if (pageWait.early(id, r != nullptr, ui->world_ready(), at))
                wait = true;
            else if (!r || r->server_resource.empty())
                uiSay("open page " + id + ": not a page this server sent; ignored");
            else if (!ui->is_open(id) && !ui->menu_open()) {
                if (ui->toggle(id)) pageWait.opened(id, at);  // refused (and said so) when the page is not ready
            } else if (ui->is_open(id))
                wait = swapUntil && at < swapUntil;  // asked for again while it closes: it opens once it is gone
            else if (!ui->own_page_open() && (furniturePage.empty() || !ui->is_open(furniturePage)) &&
                     !builder.control().open) {
                // Another of the server's pages is open (City > Homes): it closes first, this one opens once it is gone.
                // With a page of ours, the chat or the furniture editor open, everything stays as it is.
                for (const auto &page : ui->server_pages())
                    if (ui->is_open(page.id)) {
                        wait = !swapUntil || at < swapUntil;
                        if (!swapUntil) (void)ui->toggle(page.id);
                    }
                if (wait && !swapUntil) swapUntil = at + 2000;
                if (!wait) uiSay("open page " + id + ": the page before it did not close; ignored");
            }
            if (!wait) {
                openPage.clear();
                pageWait.done();
                swapUntil = 0;
            }
        }
        if (closeFurniture) {  // the editor's Done / Property: close it after this frame's call
            closeFurniture = false;
            if (!furniturePage.empty() && ui->is_open(furniturePage)) (void)ui->toggle(furniturePage);
        }
        if (!openAfterFurniture.empty() && !ui->menu_open()) {  // Property: the Homes page once the editor is gone
            const std::string id = std::move(openAfterFurniture);
            openAfterFurniture.clear();
            const auto *r = ui->resource(id);
            if (r && !r->server_resource.empty()) (void)ui->toggle(id);
        }
        furniture.tick(GetTickCount64(), !furniturePage.empty() && ui->is_open(furniturePage));
        if (closeBuilder) {  // the builder's Leave: close it after this frame's call
            closeBuilder = false;
            if (!builderPage.empty() && ui->is_open(builderPage)) (void)ui->toggle(builderPage);
        }
        builder.tick(GetTickCount64(), !builderPage.empty() && ui->is_open(builderPage));
        if (openCharacter) {  // SixM Online menu asked for the character page: close the menu, open the page
            openCharacter = false;
            if (ui->is_open("online")) (void)ui->toggle("online");  // toggle would open it if closed
            (void)ui->toggle("character");  // refused (and said so) when the server does not enable it
        }
        const std::uint64_t now = GetTickCount64();
        if (!opt.script && mouseRate.due(now)) watchMouse(now);
        watchCommandKeys(now);
#ifdef SIXM_PAD_CHORD
        if (opt.script || gameMenuOpen || ui->menu_open() || !overlay->target() || GetForegroundWindow() != overlay->target())
            pageChord.reset();
        else if (pageChord.poll(now))
            uiSay(ui->open_server_page() ? "controller: RB + D-pad Down opened the server's page"
                                         : "controller: RB + D-pad Down: the server has no page to open");
#endif
        // 0.2.41.1 (the chat box did not show, the game took no keys, Esc opened the pause menu). A page takes
        // the game's input only while the player can see it; it gives it back only once the key that closed it is up.
        const bool shows = overlayShows(now);
        // Only while the game is in front: a player who Alt+Tabbed away finds the page as they left it.
        if (unseen.update(now, ui->menu_open() && overlay->state() == mui::OverlayState::shown, shows)) {
            ui->close_menus();
            uiSay("the open page could not be shown over the game for 2 s (off screen or under the game window): closed, "
                  "the game has its input back");
        }
        const bool menu = ui->menu_open() && shows;
        const bool held = closeGuard.update(now, menu,
            closeKeyHeld());
        overlay->set_input(menu || (held && shows) ? mui::OverlayInput::keyboard_mouse : mui::OverlayInput::none);
        auto flags = menu || held ? mui::kHostBlockKeyboard | mui::kHostBlockPadNavigation : 0u;
        link.request_block(flags);
        if (menu)
            claimKeyboard(now);
        else
            claimRate.reset();
        // Controller: while a menu has the input the pad navigates it (the game was asked to withhold its
        // pad navigation); View or Menu closes the menus. Otherwise the game owns the pad.
        padEvents.clear();
        padHotkeys.clear();
        // This loop runs about 1000 times a second; XInput costs about 25 us per empty slot (four slots, no pad
        // connected: 100 ms of CPU a second). 125 Hz is ample for menu navigation and its key repeats.
        if (menu && now >= nextPadPoll) {
            nextPadPoll = now + 8;
            pad->poll(now, padEvents, &padHotkeys);
            for (auto &e : padEvents)
                on_overlay_input(e.get());
            if (!padHotkeys.empty())
                ui->close_menus();
        } else if (!menu) {
            padHeld.closed();
            pad->reset(now, padEvents); // releases held keys; nothing reaches a page
        }
        reportPerf(now);
#ifdef SIXM_PAGES_WAY
        watchPages(now);
#endif
        publishFeed(now);
        publishWords(now);
        publishBook(now);
        // Focus return: with no menu open the overlay never keeps the foreground (Alt+Tab back to it, a
        // click during a race, a menu closed by the server or a reload), once the closing key is up.
        if (!menu && !held && overlay->has_keyboard())
            overlay->return_focus();
        if (opt.script)
            scriptStep();
        return true;
    }

    // ---- scripted check (tests) -----------------------------------------------------------------------
    // Drives the real Win32 path: the host input link (as the game extension writes it) and window
    // messages to the overlay window (as the system delivers mouse and keyboard input).
    mui::HostInputLink game; // the game extension's side of the link, played by the check
    std::vector<std::pair<std::string, std::function<bool()>>> plan;
    std::size_t at = 0;
    Clock::time_point stepStart{};
    double stepTimeout = 90;
    int passes = 0, fails = 0;
    bool done = false, waiting = false, scanning = false;
    Clock::time_point waitUntil{}, nextPost{};
    std::uint64_t worldGen = 1;
    std::vector<std::pair<int, int>> hands, beams;
    int scanX = 0, scanY = 0;
    std::size_t logMark = 0, eventMark = 0;
    std::uint64_t stepFrameStart = 0;
    int sessionsBefore = 0;
    std::deque<std::pair<UINT, std::pair<WPARAM, LPARAM>>> posts;

    void check(bool ok, const std::string &what) {
        (ok ? passes : fails) += 1;
        uiSay(std::string(ok ? "PASS " : "FAIL ") + what);
    }
    /// True once `ms` have passed since the first call of this wait (the client loop runs every ~1 ms).
    bool waitMs(int ms) {
        const auto now = Clock::now();
        if (!waiting) {
            waiting = true;
            waitUntil = now + std::chrono::milliseconds(ms);
        }
        if (now < waitUntil)
            return false;
        waiting = false;
        return true;
    }
    bool calledSince(const std::string &line) const {
        for (std::size_t i = logMark; i < server.log.size(); ++i)
            if (server.log[i] == line)
                return true;
        return false;
    }
    bool eventSince(const std::string &name) const {
        for (std::size_t i = eventMark; i < server.seenEvents.size(); ++i)
            if (server.seenEvents[i] == name)
                return true;
        return false;
    }
    bool viewReady(const std::string &r) {
        auto &d = ui->domain_of(r);
        auto it = d.open.find(r);
        if (it == d.open.end() || !d.ready.count(it->second))
            return false;
        for (auto &vi : d.bridge->views())
            if (vi.id == it->second)
                return vi.shown_seq >= 1;
        return false;
    }
    RECT overlayRect() const {
        RECT r{};
        GetWindowRect(overlay->window(), &r);
        return r;
    }
    void post(UINT msg, WPARAM wp, LPARAM lp) { posts.push_back({msg, {wp, lp}}); }
    bool flushPosts() { // one message every 16 ms, so pages see real input timing
        if (posts.empty())
            return true;
        const auto now = Clock::now();
        if (now < nextPost)
            return false;
        nextPost = now + std::chrono::milliseconds(16);
        auto [msg, a] = posts.front();
        posts.pop_front();
        PostMessageW(overlay->window(), msg, a.first, a.second);
        return posts.empty();
    }
    static LPARAM keyLparam(UINT vk, bool up) {
        const UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
        return static_cast<LPARAM>(1 | (scan << 16) | (up ? (3u << 30) : 0u));
    }
    void pressKey(UINT vk) { // TranslateMessage adds the WM_CHAR a real key press produces
        post(WM_KEYDOWN, vk, keyLparam(vk, false));
        post(WM_KEYUP, vk, keyLparam(vk, true));
    }
    void typeText(const std::string &s) {
        for (char ch : s)
            post(WM_CHAR, static_cast<WPARAM>(static_cast<unsigned char>(ch)), 1);
    }
    void click(int x, int y) {
        post(WM_MOUSEMOVE, 0, MAKELPARAM(x, y));
        post(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y));
        post(WM_LBUTTONUP, 0, MAKELPARAM(x, y));
    }
    void hostKey(UINT vk) { // a key the game saw while it had focus
        game.post_key(vk, true, false);
        game.post_key(vk, false, false);
    }

    void scriptStart() {
        if (!opt.evidence.empty())
            std::filesystem::create_directories(opt.evidence);
        if (!game.open(opt.gamePid, mui::HostInputLink::Role::host))
            uiSay("FAIL the check cannot open the game side of the host input link");
        game.set_window(overlay->target());
        game.set_world(worldGen, true);
        // The screen check must see the game window: bring it to the front (the overlay stays above it).
        SetWindowPos(overlay->target(), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        buildPlan();
        stepStart = Clock::now();
    }

    std::pair<std::size_t, std::size_t> hudShot{}, hiddenShot{};
    void buildPlan() {
        auto &P = plan;
        P.push_back({"the HUD's UI host ready, the HUD shown over the game window", [this] {
                         if (!(ui->domain(1).host_ready && viewReady("hud") &&
                               overlay->state() == mui::OverlayState::shown && server.loggedIn))
                             return false;
                         // Menu and community UI hosts start only when one of their interfaces opens.
                         int lazy = 0;
                         for (std::size_t i = 0; i < ui->domain_count(); ++i)
                             lazy += i != sixm::ui::GameUi::kHud && !ui->domain(static_cast<int>(i)).started;
                         check(lazy == static_cast<int>(ui->domain_count()) - 1 && ui->domain_count() >= 3,
                               "only the HUD's UI host runs at start: " + std::to_string(ui->domain_count()) +
                                   " trust domains for " + std::to_string(ui->resources().size()) +
                                   " installed resources, " + std::to_string(lazy) + " not started until needed");
                         return true;
                     }});
        P.push_back({"HUD composited over the game, transparent elsewhere", [this] {
                         if (!waitMs(250))
                             return false;
                         const auto c = captureScreen(overlayRect());
                         hudShot = skyAndOther(c);
                         const double total = static_cast<double>(c.px.size());
                         const bool composed=!c.px.empty() && hudShot.second > 300 && hudShot.first > 0.7 * total;
                         if (!composed && Clock::now()-stepStart<std::chrono::seconds(5)) return false;
                         if (!opt.evidence.empty()) saveBmp(c,opt.evidence / "01_hud_over_game.bmp");
                         if (!composed) {
                             DWORD foreground{};
                             GetWindowThreadProcessId(GetForegroundWindow(),&foreground);
                             uiSay("HUD capture foreground_pid="+std::to_string(foreground)+" minimized="+
                                   std::to_string(IsIconic(overlay->target()))+" captured_pixels="+std::to_string(c.px.size()));
                         }
                         check(composed,
                               "HUD on screen: " + std::to_string(hudShot.second) + " pixels drawn by the page over the game, " +
                                   std::to_string(hudShot.first) + " of " + std::to_string(c.px.size()) +
                                   " showing the game through the overlay");
                         return true;
                     }});
        P.push_back({"world lost (host link): HUD hidden", [this] {
                         if (!waiting)
                             game.set_world(worldGen, false);
                         if (!waitMs(800))
                             return false;
                         const auto c = captureScreen(overlayRect());
                         if (!opt.evidence.empty())
                             saveBmp(c, opt.evidence / "02_world_lost.bmp");
                         hiddenShot = skyAndOther(c);
                         check(!c.px.empty() && !ui->world_ready() && hiddenShot.second < 50,
                               "world lost: HUD hidden, " + std::to_string(hiddenShot.second) + " non-game pixels left");
                         return true;
                     }});
        P.push_back({"world ready again: HUD back", [this] {
                         if (!waiting)
                             game.set_world(++worldGen, true);
                         if (!waitMs(800))
                             return false;
                         const auto again = skyAndOther(captureScreen(overlayRect()));
                         check(ui->world_ready() && again.second > 300,
                               "world reloaded: HUD shown again (" + std::to_string(again.second) + " page pixels)");
                         return true;
                     }});
        P.push_back({"hotkey F4 pressed in the game opens the bank", [this] {
                         logMark = server.log.size();
                         hostKey(VK_F4);
                         return true;
                     }});
        P.push_back({"bank loaded from the server; the overlay takes the input", [this] {
                         if (!viewReady("bank") || !calledSince("bank.summary ok"))
                             return false;
                         if (!waitMs(800)) // let the page draw the summary
                             return false;
                         if (!opt.evidence.empty())
                             saveBmp(captureScreen(overlayRect()), opt.evidence / "03_bank_menu_over_game.bmp");
                         check(overlay->input() == mui::OverlayInput::keyboard_mouse &&
                                   (game.host_block_flags() & mui::kHostBlockKeyboard) != 0,
                               "menu open: overlay takes mouse and keyboard, the game is asked to withhold its input"
                               " (foreground " + std::string(overlay->has_keyboard() ? "granted" : "not granted in this background run") +
                                   ")");
                         return true;
                     }});
        // Moves the pointer over a grid of the bank panel with real WM_MOUSEMOVE messages to the overlay
        // window, recording where the page reports a hand (clickable) or an I-beam (text).
        P.push_back({"mouse: find the bank's controls through the overlay window", [this] {
                         const auto &b = ui->layout_for("bank").bounds;
                         if (!scanning) {
                             scanning = true;
                             scanX = b.x + 14;
                             scanY = b.y + 14;
                             hands.clear();
                             beams.clear();
                             stepTimeout = 180;
                             PostMessageW(overlay->window(), WM_MOUSEMOVE, 0, MAKELPARAM(scanX, scanY));
                             return false;
                         }
                         if (!waitMs(40)) // the page reports the cursor shape asynchronously
                             return false;
                         const std::uint32_t c = ui->cursor();
                         cursorsSeen.insert(c);
                         if (c == MSIX_UI_IPC_CURSOR_HAND)
                             hands.emplace_back(scanX, scanY);
                         else if (c == MSIX_UI_IPC_CURSOR_IBEAM)
                             beams.emplace_back(scanX, scanY);
                         scanX += 28;
                         if (scanX >= b.x + b.width) {
                             scanX = b.x + 14;
                             scanY += 28;
                         }
                         if (scanY >= b.y + b.height) {
                             check(!hands.empty() && !beams.empty(),
                                   "mouse through the overlay window reaches the page: " + diagnoseScan() + std::to_string(hands.size()) +
                                       " points show a hand, " + std::to_string(beams.size()) + " an I-beam");
                             stepTimeout = 90;
                             return true;
                         }
                         PostMessageW(overlay->window(), WM_MOUSEMOVE, 0, MAKELPARAM(scanX, scanY));
                         return false;
                     }});
        P.push_back({"keyboard: type an amount, Tab to Deposit, Enter", [this] {
                         if (posts.empty() && !typed) {
                             typed = true;
                             logMark = server.log.size();
                             eventMark = server.seenEvents.size();
                             if (beams.empty())
                                 return true;
                             // The C010 fixture captures a 1280x720 window. Static labels also return
                             // an I-beam, so its first occurrence is not an input selector.
                             click(int(overlay->width()*0.30), int(overlay->height()*0.42));
                             typeText("45");
                             for (int i = 0; i < 5; ++i) // past the four quick-amount buttons to Deposit
                                 pressKey(VK_TAB);
                             pressKey(VK_RETURN);
                         }
                         return flushPosts();
                     }});
        P.push_back({"the deposit reached the server and its event came back", [this] {
                         if (!calledSince("bank.deposit ok") || !eventSince("wallet.changed"))
                             return false;
                         check(true, "keyboard through the overlay: typed 45, Tab x5, Enter -> bank.deposit on the SixM "
                                     "server; wallet.changed event delivered to the open pages");
                         return true;
                     }});
        P.push_back({"Esc closes the menu and gives the game its input back", [this] {
                         if (!waiting)
                             pressKey(VK_ESCAPE);
                         flushPosts();
                         if (!waitMs(400))
                             return false;
                         return true;
                     }});
        P.push_back({"bank closed, overlay click-through again", [this] {
                         if (ui->menu_open())
                             return false;
                         check(overlay->input() == mui::OverlayInput::none && game.host_block_flags() == 0,
                               "menu closed by Esc: overlay click-through, the game's input no longer withheld");
                         return true;
                     }});
        P.push_back({"recovery: F9 in the game kills the menus UI host", [this] {
                         sessionsBefore = ui->domain(0).sessions;
                         hostKey(VK_F9);
                         return true;
                     }});
        P.push_back({"the menus UI host is back; F3 opens the inventory", [this] {
                         if (ui->domain(0).sessions <= sessionsBefore || !ui->domain(0).host_ready)
                             return false;
                         if (!waiting) {
                             logMark = server.log.size();
                             hostKey(VK_F3);
                         }
                         if (!waitMs(50))
                             return false;
                         return true;
                     }});
        P.push_back({"inventory page has its server reply and a presented frame after host restart", [this] {
                         if (!viewReady("inventory") || !calledSince("inventory.list ok"))
                             return false;
                         check(ui->domain(1).host_ready, "recovery: menus UI host restarted (session " +
                                                             std::to_string(ui->domain(0).sessions) +
                                                             "), inventory opened from the game; HUD host unaffected");
                         return true;
                     }});
        P.push_back({"a world reload closes the open menu", [this] {
                         if (!waiting)
                             game.set_world(worldGen, false);
                         if (!waitMs(500))
                             return false;
                         return true;
                     }});
        P.push_back({"menu closed by the reload", [this] {
                         if (ui->menu_open())
                             return false;
                         game.set_world(++worldGen, true);
                         check(overlay->input() == mui::OverlayInput::none,
                               "world reload: the open inventory closed, input back to the game");
                         return true;
                     }});
        buildPhase2();
    }

    // ---- C010 phase 2: many resources, permissions, events, controller, focus, scale, performance ----
    bool foregroundWasGranted = false;
    std::uint64_t delivered0 = 0, filtered0 = 0, reserved0 = 0, invalid0 = 0, input0 = 0, frames0 = 0, skipped0 = 0;
    std::uint64_t idleStops0 = 0;
    void buildPhase2() {
        auto &P = plan;
        P.push_back({"world settles, then F4 opens the bank", [this] {
                         if (!waitMs(800)) // the HUD comes back after the reload
                             return false;
                         hostKey(VK_F4);
                         return true;
                     }});
        P.push_back({"a community resource opens beside it, in its own UI host", [this] {
                         if (!viewReady("bank"))
                             return false;
                         foregroundWasGranted = overlay->has_keyboard();
                         return ui->toggle("dealership");
                     }});
        P.push_back({"three interfaces from three UI hosts at once", [this] {
                         if (!viewReady("dealership") || !waitMs(800))
                             return false;
                         const auto &dealer = ui->domain_of("dealership");
                         const auto &menus = ui->domain(sixm::ui::GameUi::kMenus);
                         const auto &hud = ui->domain(sixm::ui::GameUi::kHud);
                         if (!opt.evidence.empty())
                             saveBmp(captureScreen(overlayRect()), opt.evidence / "04_three_resources.bmp");
                         check(&dealer != &menus && dealer.container != menus.container && dealer.container != hud.container &&
                                   dealer.host_ready && menus.host_ready && hud.host_ready && viewReady("bank") &&
                                   viewReady("hud"),
                               "multiple resources: bank (menus host), dealership (its own UI host and AppContainer) and "
                               "the HUD shown at once");
                         return true;
                     }});
        P.push_back({"display scale and panel size", [this] {
                         const float s = overlay->scale();
                         const auto b = ui->layout_for("bank").bounds;
                         const int want = std::min(static_cast<int>(980 * s), static_cast<int>(ui->width()) - 20);
                         check(s > 0 && ui->scale() == s && s == static_cast<float>(GetDpiForWindow(overlay->target())) / 96.f &&
                                   b.width == want,
                               "display scale " + std::to_string(s) + " from the game window's DPI; the bank panel is " +
                                   std::to_string(b.width) + "x" + std::to_string(b.height) + " physical pixels");
                         return true;
                     }});
        P.push_back({"resource permissions from the installed manifests", [this] {
                         const bool ok = ui->call_permitted("bank", "bank.deposit") && ui->call_permitted("bank", "bank.summary") &&
                                         !ui->call_permitted("bank", "inventory.drop") &&
                                         !ui->call_permitted("hud", "bank.deposit") &&
                                         !ui->call_permitted("dealership", "bank.deposit") &&
                                         ui->call_permitted("inventory", "inventory.drop") &&
                                         ui->call_permitted("character", "characters.create", true) &&
                                         !ui->call_permitted("character", "characters.create", false) &&
                                         !ui->call_permitted("nonexistent", "bank.summary");
                         check(ok && ui->stats().calls_denied == 0,
                               "permissions: each resource may call only what its installed manifest grants (bank: bank.*; character: "
                               "script functions characters.*, not as app calls; "
                               "not inventory.drop; HUD and dealership: no bank calls); no page call was refused in this run");
                         return true;
                     }});
        P.push_back({"server events: targeted, filtered, truncated", [this] {
                         if (!waiting) {
                             delivered0 = ui->stats().events_delivered;
                             filtered0 = ui->stats().events_filtered;
                             invalid0 = ui->stats().events_invalid;
                             // Only the HUD is granted wallet.changed among the HUD/bank/dealership... and the bank:
                             // target the HUD only.
                             server.inject("{\"t\":\"event\",\"name\":\"wallet.changed\",\"data\":{\"cash\":455,\"bank\":45},"
                                           "\"script\":false,\"resource\":\"hud\"}");
                             server.inject("{\"t\":\"event\",\"name\":\"inventory.changed\",\"data\":{\"items\":[{\"id\":\"wa");
                         }
                         if (!waitMs(200))
                             return false;
                         const auto &st = ui->stats();
                         check(st.events_delivered - delivered0 == 1 && st.events_filtered - filtered0 >= 2 &&
                                   st.events_invalid - invalid0 == 1,
                               "server events: a targeted wallet.changed reached only the HUD (" +
                                   std::to_string(st.events_filtered - filtered0) +
                                   " other views skipped); a truncated notice was dropped, not passed on");
                         return true;
                     }});
        P.push_back({"controller: RB and A reach the focused menu", [this] {
                         auto &dealer = ui->domain_of("dealership");
                         if (!waiting) {
                             input0 = dealer.bridge->stats().input_sent.load();
                             scriptPad.connected = true;
                             scriptPad.buttons = XINPUT_GAMEPAD_RIGHT_SHOULDER;
                         }
                         if (!waitMs(150))
                             return false;
                         scriptPad.buttons = 0;
                         return true;
                     }});
        P.push_back({"controller keys delivered", [this] {
                         if (!waitMs(150))
                             return false;
                         const auto sent = ui->domain_of("dealership").bridge->stats().input_sent.load() - input0;
                         check(sent >= 3, "controller: RB (Tab) reached the focused interface as key and text events (" +
                                              std::to_string(sent) + " input messages to its UI host)");
                         return true;
                     }});
        P.push_back({"controller: B closes the menus", [this] {
                         if (!waiting)
                             scriptPad.buttons = XINPUT_GAMEPAD_B;
                         if (!waitMs(150))
                             return false;
                         scriptPad.buttons = 0;
                         return true;
                     }});
        P.push_back({"menus closed by the controller; focus back with the game", [this] {
                         if (ui->menu_open())
                             return false;
                         if (!waitMs(400))
                             return false;
                         const bool back = !overlay->has_keyboard() &&
                                           (!foregroundWasGranted || GetForegroundWindow() == overlay->target());
                         check(back && overlay->input() == mui::OverlayInput::none && game.host_block_flags() == 0,
                               std::string("controller: B closed both menus; focus and input returned to the game") +
                                   (foregroundWasGranted ? " (foreground back on the game window)" : ""));
                         idleStops0 = ui->stats().idle_stops;
                         frames0 = overlay->stats().frames;
                         skipped0 = overlay->stats().frames_skipped;
                         return true;
                     }});
        P.push_back({"idle: little drawing, then idle UI hosts stop", [this] {
                         if (!waitMs(2000))
                             return false;
                         const auto drawn = overlay->stats().frames - frames0, skipped = overlay->stats().frames_skipped - skipped0;
                         check(drawn < 60 && skipped > drawn,
                               "idle HUD: " + std::to_string(drawn) + " frames drawn and " + std::to_string(skipped) +
                                   " skipped in 2 s (drawing only when a page changes)");
                         return true;
                     }});
        P.push_back({"menu UI hosts stopped after the idle time", [this] {
                         if (ui->stats().idle_stops - idleStops0 < 2)
                             return false;
                         check(!ui->domain(sixm::ui::GameUi::kMenus).started && !ui->domain_of("dealership").started &&
                                   ui->domain(sixm::ui::GameUi::kHud).host_ready,
                               "memory: the menus and dealership UI hosts stopped after " + std::to_string(opt.idleMs) +
                                   " ms without an open interface; the HUD host keeps running");
                         return true;
                     }});
        P.push_back({"F3 starts the menus host again", [this] {
                         if (!waiting) {
                             logMark = server.log.size();
                             hostKey(VK_F3);
                         }
                         if (!waitMs(50))
                             return false;
                         return true;
                     }});
        P.push_back({"inventory open on a restarted host", [this] {
                         if (!viewReady("inventory") || !calledSince("inventory.list ok"))
                             return false;
                         check(ui->domain(sixm::ui::GameUi::kMenus).started,
                               "a stopped UI host starts again on the next open (inventory loaded from the server)");
                         pressKey(VK_ESCAPE);
                         return true;
                     }});
        P.push_back({"inventory closed", [this] {
                         flushPosts();
                         return !ui->menu_open();
                     }});
        // Last: with no menu open (disabling a resource closes its open views).
        P.push_back({"C016: session status from the client only; resources the server enables", [this] {
                         if (!waiting) {
                             reserved0 = ui->stats().events_reserved;
                             // A server (or a script on it) cannot speak for the client's session status.
                             server.inject("{\"t\":\"event\",\"name\":\"sixm.session.changed\",\"data\":{\"state\":\"connected\"},"
                                           "\"script\":false}");
                         }
                         if (!waitMs(200))
                             return false;
                         const auto &st = ui->stats();
                         check(st.events_reserved - reserved0 == 1 && st.events_published >= 1 &&
                                   ui->call_permitted("hud", "sixm.session.get") && !ui->call_permitted("bank", "sixm.session.get") &&
                                   !ui->call_permitted("dealership", "sixm.session.get"),
                               "session status: the client's own status reached the HUD (" + std::to_string(st.events_published) +
                                   " updates); a server event in the reserved sixm. namespace was dropped; only the HUD may ask for it");
                         ui->set_enabled(std::set<std::string>{"hud", "notifications", "character"});
                         const bool off = !ui->game_key(VK_F4) && !ui->call_permitted("bank", "bank.summary") && !ui->toggle("bank") &&
                                          ui->call_permitted("hud", "hud.snapshot");
                         ui->set_enabled(std::nullopt);
                         check(off && ui->call_permitted("bank", "bank.summary"),
                               "freeroam profile: F4 is the game's, the bank page cannot open or call; enabling it again restores it");
                         return true;
                     }});
    }
    bool typed = false;
    std::set<std::uint32_t> cursorsSeen;
    std::string diagnoseScan() {
        if (!hands.empty() && !beams.empty())
            return "";
        std::string s = "[diagnosis: cursors seen";
        for (auto c : cursorsSeen)
            s += " " + std::to_string(c);
        s += "; input to the menus host " + std::to_string(ui->domain(0).bridge->stats().input_sent.load()) +
             ", dropped " + std::to_string(ui->domain(0).bridge->stats().input_dropped.load()) +
             "; overlay input events " + std::to_string(overlay->stats().input_events) + "] ";
        return s;
    }

    void logScriptTimeout() {
        const auto target = overlay->target();
        const auto &stats = overlay->stats();
        std::ostringstream line;
        line << "UI timeout evidence: overlay_shown=" << (overlay->state() == mui::OverlayState::shown)
             << " target_visible=" << !!IsWindowVisible(target) << " target_minimized=" << !!IsIconic(target)
             << " target_foreground=" << (GetForegroundWindow() == target)
             << " overlay_foreground=" << overlay->has_keyboard()
             << " surface=" << overlay->width() << 'x' << overlay->height()
             << " step_presents=" << (stats.frames - stepFrameStart)
             << " device_losses=" << stats.device_losses
             << " world_ready=" << ui->world_ready() << " inventory_reply_since_mark=" << calledSince("inventory.list ok");
        uiSay(line.str());
        for (std::size_t i = 0; i < ui->domain_count(); ++i) {
            const auto &domain = ui->domain(static_cast<int>(i));
            if (!domain.started || !domain.bridge) continue;
            const auto &bridge = domain.bridge->stats();
            std::ostringstream state;
            state << "UI timeout domain=" << domain.name << " session=" << domain.sessions << " host_ready=" << domain.host_ready
                  << " open_views=" << domain.open.size() << " rings_accepted=" << bridge.rings_accepted.load()
                  << " frames_shown=" << bridge.frames_shown.load() << " frames_stale=" << bridge.frames_stale.load()
                  << " acquire_timeouts=" << bridge.acquire_timeouts.load() << " protocol_errors=" << bridge.protocol_errors.load()
                  << " frames_pending=" << domain.bridge->frames_pending();
            uiSay(state.str());
            for (const auto &view : domain.bridge->views()) {
                const auto name = domain.names.find(view.id);
                std::ostringstream details;
                details << "UI timeout view=" << (name == domain.names.end() ? "unknown" : name->second)
                        << " id=" << view.id << " page_ready=" << domain.ready.count(view.id)
                        << " visible_layout=" << !!(view.layout.flags & MSIX_UI_IPC_VIEW_VISIBLE)
                        << " ring_generation=" << view.ring_generation << " texture=" << view.texture_width << 'x' << view.texture_height
                        << " presented_sequence=" << view.shown_seq;
                uiSay(details.str());
            }
        }
    }

    void scriptStep() {
        if (done || plan.empty())
            return;
        if (at >= plan.size()) {
            done = true;
            uiSay(std::string("ui scenario complete: ") + (fails == 0 ? "all checks passed" : "FAILURES") +
                  "; waiting for the game to exit");
            return;
        }
        if (plan[at].second()) {
            ++at;
            stepStart = Clock::now();
            stepFrameStart = overlay->stats().frames;
            waiting = false;
        } else if (std::chrono::duration<double>(Clock::now() - stepStart).count() > stepTimeout) {
            logScriptTimeout();
            check(false, "timed out: " + plan[at].first);
            done = true;
        }
    }
    void scriptGameGone() {
        game.close();
        Sleep(1500); // UI host processes leave their job
        const int left = processesOf(std::filesystem::absolute(opt.host).lexically_normal());
        check(left == 0, "game exited: UI ended cleanly, " + std::to_string(left) + " UI host processes left");
        done = true;
    }
};

UiOverlay::UiOverlay(UiOverlayOptions options, ClientSession &session)
    : d_(std::make_unique<Impl>(std::move(options), session)) {}
UiOverlay::~UiOverlay() { stop(); }
bool UiOverlay::start() { return d_->start(); }
bool UiOverlay::pump() { return d_->pump(); }
bool UiOverlay::onText(const Message &m) { return d_->server.onText(m); }
bool UiOverlay::scriptDone() const { return d_->done; }
int UiOverlay::failures() const { return d_->fails; }
void UiOverlay::stop(bool gameExited) {
    if (d_)
        d_->end(gameExited);
}
bool UiOverlay::leaveRequested() const { return d_ && d_->leaveRequested; }
bool UiOverlay::setHotkey(const std::string &resource, std::uint32_t virtualKey, std::string &why) {
    if (!d_ || d_->ended) return true;  // nothing to rebind
    if (d_->ui && !d_->ui->set_hotkey(resource, virtualKey, &why)) return false;
    d_->hotkeys[resource] = virtualKey;
    return true;
}
void UiOverlay::openChat() {
    if (d_ && !d_->ended) d_->openChat = true;
}

std::vector<UiOverlay::PageRow> UiOverlay::serverPages() const {
    std::vector<PageRow> out;
    if (d_ && !d_->ended && d_->ui)
        for (auto &p : d_->ui->server_pages()) out.push_back({std::move(p.id), std::move(p.title), p.key, p.listed});
#ifdef SIXM_PAGES_WAY
    if (!out.empty() && !d_->opt.pagesFile.empty()) out.push_back({PagesWay::row, PagesWay::title(d_->overlay && d_->overlay->layered()), 0, true});
#endif
    return out;
}
void UiOverlay::openServerPage(const std::string &id) {
    if (!d_ || d_->ended) return;
    if (id == PagesWay::row) d_->otherWay = true;
    else d_->openPage = id;
}
void UiOverlay::promptPressed(double x, double y) {
    if (d_ && !d_->ended) d_->pagePlace.pressed(x, y, GetTickCount64());
}
void UiOverlay::playerAt(double x, double y) {
    if (!d_ || d_->ended || !d_->ui || d_->pagePlace.page().empty()) return;
    const std::string page = d_->pagePlace.page();
    if (!d_->pagePlace.left(d_->ui->is_open(page), x, y, GetTickCount64())) return;
    (void)d_->ui->toggle(page);
    uiSay("page " + page + " closed: the player is far from where it was opened");
}

void UiOverlay::sessionChanged(const std::string &dataJson, bool chooseCharacter) {
    if (!d_ || d_->ended || !d_->ui)
        return;
    if (chooseCharacter != d_->choosingCharacter) {
        d_->choosingCharacter = chooseCharacter;
        d_->pickerShown = false;
        d_->nextPickerAttempt = {};
    }
    if (dataJson == d_->sessionJson)
        return; // nothing new: no event, no repaint
    d_->sessionJson = dataJson;
    d_->ui->publish("sixm.session.changed", dataJson);
}
void UiOverlay::setServerPages(const std::vector<UiServerPage> &pages) {
    if (!d_ || d_->ended || !d_->ui)
        return;
    std::vector<sixm::ui::ServerPage> list;
    for (const auto &p : pages)
        list.push_back({p.id, p.resource, p.digest, p.root, p.another});
    d_->ui->set_server_pages(list);
}
std::vector<std::string> UiOverlay::takeTold() { return d_ ? std::exchange(d_->told, {}) : std::vector<std::string>{}; }
bool UiOverlay::typing() const { return d_ && !d_->ended && (d_->chatBoxOpen || (d_->ui && d_->ui->menu_open())); }
void UiOverlay::setGameMenuOpen(bool open) {
    if (d_) d_->gameMenuOpen = open;
}
std::uint32_t UiOverlay::pageKeys() const { return d_ && !d_->ended && d_->ui ? d_->ui->page_keys() : 0; }
void UiOverlay::enableResources(const std::vector<std::string> &resources) {
    if (!d_ || d_->ended || !d_->ui)
        return;
    d_->ui->set_enabled(std::set<std::string>(resources.begin(), resources.end()));
}

} // namespace sixm::client
