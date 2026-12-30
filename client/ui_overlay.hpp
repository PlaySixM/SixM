#pragma once
// SixM in-game UI for game hosts that render in their own window (C010): the client shows the
// game UI (sixm::ui::GameUi: the UI library's CEF pages in isolated UI hosts, the runtime's UI bridge)
// in a transparent overlay window over the game window (msix::rt::ui::Overlay), and sends every page
// call through this client's own server session. Nothing is injected into the game: hotkeys pressed
// while the game has focus, the request to withhold game input while a menu is open, and world
// reload/quit come through the host input link (msix/runtime/ui_bridge/host_input_link.hpp), which
// the game-side extension writes through its host's supported interfaces.
//
// Windows only (SIXM_UI_OVERLAY). Everything runs on the client loop's thread: call pump() every
// iteration and give every session text record to onText() first.
#include "client/session.hpp"

#include <windows.h>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace sixm::client {

struct UiOverlayOptions {
    DWORD gamePid = 0;              ///< the game process: its main window carries the overlay
    std::filesystem::path host;     ///< msix_cef_ui_host.exe (the copy beside this client)
    bool keepProfiles = false;
    bool script = false;            ///< run the scripted check (tests): prints "ui PASS/FAIL ..."
    std::filesystem::path evidence; ///< script: folder for screen captures (BMP)
    std::uint32_t idleMs = 120000;  ///< stop a menu UI host after this long without an open menu (0 = never)
    std::filesystem::path chatLogDir; ///< the lobby chat's log folder (shared/chat_log.hpp); empty: no chat log
    std::filesystem::path pagesFile;  ///< how pages are shown (client/pages_way.hpp); empty: the normal way, no row for it
    std::string hostProfile;        ///< the game's host, as --host-profile names it ("vodka/0.7.6"); empty: unknown
};

/// A page the game server sent, downloaded and verified (client/content_fetch.hpp): the UI shows it from `root`.
struct UiServerPage {
    std::string id, resource, digest;
    std::filesystem::path root; ///< holds <id>/manifest.json
    /// The page laid out anew elsewhere (ContentFetcher::another); called only inside setServerPages.
    std::function<std::filesystem::path(const std::filesystem::path &)> another;
};

class UiOverlay {
  public:
    UiOverlay(UiOverlayOptions options, ClientSession &session);
    ~UiOverlay();
    UiOverlay(const UiOverlay &) = delete;
    UiOverlay &operator=(const UiOverlay &) = delete;

    /// Creates the overlay over the game window and prepares the UI hosts (they start with the first frame).
    bool start();
    /// Returns false when the target is gone. The caller can leave the network before stopping UI hosts.
    bool pump();
    /// Session text records: true if the record answered a UI call (the client must not handle it).
    /// UI events (notices carrying BRIDGE event JSON) are taken and also left to the client.
    bool onText(const Message &m);
    /// The scripted check has finished (passed or failed).
    [[nodiscard]] bool scriptDone() const;
    [[nodiscard]] int failures() const;
    /// Stops the UI hosts and removes the overlay.
    void stop(bool gameExited = false);
    /// C016: the session status (client/session_status.hpp JSON): sent to first-party pages granted
    /// sixm.session.changed and kept as the answer to sixm.session.get (a HUD opened later).
    void sessionChanged(const std::string &dataJson, bool chooseCharacter = false);
    /// SixM Online menu: the player chose Leave Online.
    [[nodiscard]] bool leaveRequested() const;
    /// The player's key bindings: `resource` opens on `virtualKey` (false and `why` when another key owner has it).
    bool setHotkey(const std::string &resource, std::uint32_t virtualKey, std::string &why);
    /// The F-keys that open a SixM page on this server now (bit n: F(n+1)), for the F8 menu's Controls.
    [[nodiscard]] std::uint32_t pageKeys() const;
    /// The F8 menu is open and has the controller: RB + D-pad Down opens no page.
    void setGameMenuOpen(bool open);
    /// The player writes in the game's chat box, or a page has the keyboard: a letter is text and no key of SixM.
    [[nodiscard]] bool typing() const;
    /// F8 menu > Online > Open Chat: opens the chat on the next pump.
    void openChat();
    /// F8 menu > Online > Server Pages: the pages this server sent, and opening one of them on the next pump.
    struct PageRow {
        std::string id, title;
        std::uint32_t key{};
        bool listed = true;  // false: only its resource opens it
    };
    [[nodiscard]] std::vector<PageRow> serverPages() const;
    void openServerPage(const std::string &id);
    /// A prompt's key went to the server, and where the player is: the page it opens closes when they are far from there.
    void promptPressed(double x, double y);
    void playerAt(double x, double y);
    /// C016: the resources the server enables (ui.profile); the client starts with freeroam's.
    void enableResources(const std::vector<std::string> &resources);
    /// Server content (docs/developers/CLIENT_CONTENT.md): the pages the server sent, the whole current list.
    void setServerPages(const std::vector<UiServerPage> &pages);
    /// Lines for the player that the game must show itself: a page could not (docs/ERRORS.md, SIXM-UI-1003).
    [[nodiscard]] std::vector<std::string> takeTold();

  private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

} // namespace sixm::client
