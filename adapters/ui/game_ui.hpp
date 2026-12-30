#pragma once
// The game side of SixM's in-game UI (C010): UI resources (msix_ui pages) in isolated UI
// hosts, each UI host its own AppContainer trust domain through the runtime's UI bridge, with every page
// call answered by the SixM server. Moved out of the A009/C005 SynthApp consumer (cef_gameplay.cpp) and
// generalised so community developers can ship their own interfaces:
//
// - Resources are the folders installed beside the UI host (ui/<id>/manifest.json). Each manifest's
//   optional "sixm" block says how the game shows it: hud (full surface, no input), panel (a centred box)
//   or fullscreen; its z order, hotkey (F2-F12) and trust domain. First-party resources share the "menus"
//   and "hud" domains; every other resource gets its own UI host and AppContainer.
// - Permissions: each page call must be granted by its resource's installed manifest (the method's
//   declared app.call permission), and each event must be granted (app.events / script.events) before it
//   is sent. The UI host enforces the same rules; the game enforces them again because the UI host is
//   untrusted (msix::rt::ui::ResourcePolicy).
// - Server events (notices carrying BRIDGE event JSON) go to the views granted them; an event naming a
//   "resource" goes only to that resource. Events that do not parse are dropped, never passed on in part.
// - The runtime's own events: runtime.world_lost / runtime.world_ready {generation}.
// - Server pages (docs/developers/CLIENT_CONTENT.md): pages the game server sent, downloaded and verified
//   by the client (set_server_pages). Each runs in a UI host and AppContainer of its own that reads it from
//   its download folder (the UI host's --content-root), never in the first-party "menus"/"hud" domains,
//   and may only call and hear its own server resource's methods and events ("<resource>.*").
//
// Threading: everything runs on the caller's one thread (the runtime's presentation thread in SynthApp,
// the client loop with the overlay); render() is the bridge's [render] role on that same thread.
#include "msix/runtime/ui_bridge/bridge.hpp"
#include "msix/runtime/ui_bridge/resource_policy.hpp"
#include "msix/runtime/sdk/json.hpp"
#include "adapters/ui/container_acl.hpp"
#include "adapters/ui/overlay_input.hpp"
#include "adapters/ui/peek_hotkey.hpp"

#include <d3d11.h>
#include <wrl/client.h>

#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace sixm::ui {
namespace mui = msix::rt::ui;

/// The server side of the pages: page calls and UI events of this player's session.
class UiServer {
  public:
    virtual ~UiServer() = default;
    /// A page's BRIDGE call (JSON, untrusted); `done` receives the BRIDGE reply (asynchronously).
    virtual void forward(std::string call_json, std::function<void(std::string)> done) = 0;
    /// UI events (BRIDGE event JSON from server notices) since the last call.
    virtual void take_events(std::vector<std::string>& out) = 0;
};

/// One UI host: a trust domain with its own AppContainer and resources.
struct Domain {
    std::string name;
    std::wstring container;
    std::wstring resources;
    std::unique_ptr<mui::UiBridge> bridge;
    std::map<std::string, mui::ViewId> open;  // resource -> view
    std::map<mui::ViewId, std::string> names; // view -> resource
    std::set<mui::ViewId> ready;
    bool host_ready = false;
    int sessions = 0;
    bool started = false;                       ///< its UI host was started (lazy domains start on first open)
    std::uint64_t serial = 0;                   ///< unique for the GameUi's life: a reply finds its domain by it
    std::chrono::steady_clock::time_point idle_since{}; ///< no open view since (for idle stop)
    /// Views that are ready but have not shown a frame yet: since when, and GameUi's render count then.
    struct Blank {
        std::chrono::steady_clock::time_point since{};
        std::uint64_t renders = 0;
    };
    std::map<mui::ViewId, Blank> blank;
    std::map<mui::ViewId, Blank> loading; ///< open menus whose page is not ready yet, the same way
    std::set<mui::ViewId> failed; ///< views closed because they cannot be shown (the player was told)
    std::set<mui::ViewId> shown; ///< views that showed at least one frame (never closed as blank)
};

/// A resource the game can show.
struct Resource {
    std::string id;
    mui::ResourcePolicy policy;
    mui::ResourcePlacement placement;
    int domain = 0; ///< index into GameUi::domains
    std::string server_resource; ///< a server page: the server resource that sent it (empty: installed)
    std::string digest;          ///< a server page: its digest (a changed page is replaced)
    std::string title;           ///< a server page: its manifest's title
    bool listed = true;          ///< a server page: false with its manifest's sixm.listed = false (not in the F8 menu)
};

/// A page the game server sent, downloaded and verified by the client (client/content_fetch.hpp).
struct ServerPage {
    std::string id;             ///< its manifest id
    std::string resource;       ///< the server resource that ships it
    std::string digest;         ///< SHA-256 of its file list: changes when any file changes
    std::filesystem::path root; ///< holds <id>/manifest.json and the page's files
    /// The same page laid out anew in another folder, for when Windows does not let its UI host read `bad` (empty: no more).
    std::function<std::filesystem::path(const std::filesystem::path& bad)> another;
};

struct GameUiConfig {
    std::filesystem::path host;                    ///< msix_cef_ui_host.exe (a copy SixM owns)
    std::wstring container_prefix = L"sixm.synthapp.ui"; ///< + ".<domain>.<player>"
    std::string profileId;                         ///< local non-secret container suffix
    /// Stable container suffix for one installation (install_container_id of the UI host folder); wins over
    /// profileId. The containers are then shared by every client of that installation: their profiles are
    /// deleted by the last one, and the ACEs earlier joins left on the UI host folder are removed (0.2.43).
    std::string container_id;
    bool keep_profiles = false;                    ///< leave the AppContainer profiles for diagnosis
    std::function<void(const std::string&)> say;   ///< log lines
    /// A line for the player that no page can show, because pages are what failed (docs/ERRORS.md, SIXM-UI-1003).
    std::function<void(const std::string&)> tell;
    /// Answers a page method locally with a result JSON (e.g. capabilities from the runtime); nullopt = server.
    std::function<std::optional<std::string>(const std::string& method)> local_result;
    /// Like local_result, with the call's params (the page's own JSON, untrusted) and the calling resource: the
    /// furniture editor's input (online.furniture.pointer, .close) never goes to the server. Asked after local_result.
    std::function<std::optional<std::string>(const std::string& resource, const std::string& method,
                                             const msix::rt::json::Value& params)> local_call;
    /// After a server reply reached the page: (resource, reply JSON).
    std::function<void(const std::string& resource, const std::string& reply)> on_reply;
    /// Resources that share the first-party "menus"/"hud" UI hosts; any other gets its own trust domain.
    std::set<std::string> first_party = {"hud", "notifications", "character", "inventory", "bank", "online", "players"};
    /// Start a community resource's UI host on its first open, not at start(). Domains holding a HUD that
    /// opens with the game always start at start().
    bool lazy_community = true;
    bool lazy_menus = false;        ///< the same for the first-party "menus" domain
    std::uint32_t idle_stop_ms = 0; ///< stop a lazily started UI host after this long with no open view (0 = never)
    bool debug_keys = true;         ///< F9 kills the menus UI host (recovery demonstrations)
    /// A menu or panel (not a HUD) whose page is ready but has shown no frame after this long, while the
    /// overlay kept drawing, is closed so it never holds the game's keyboard invisibly (0 = never).
    std::uint32_t blank_close_ms = 4000;
    /// The same for a page that is still not ready (its UI host does not start, its page never loads). Long: the first
    /// start of a UI host from a slow disk takes many seconds.
    std::uint32_t load_close_ms = 30000;
};

class GameUi {
  public:
    static constexpr int kMenus = 0, kHud = 1;

    GameUi(GameUiConfig config, UiServer& server);
    ~GameUi();
    GameUi(const GameUi&) = delete;
    GameUi& operator=(const GameUi&) = delete;

    /// Reads the installed resources, grants the UI host folder to every trust domain's container and
    /// creates the bridges (nothing starts yet).
    msix::rt::Status prepare();
    /// Starts the UI hosts on the adapter that composites them, for a surface of w x h physical pixels.
    void start(LUID adapter, std::uint32_t width, std::uint32_t height, float scale = 1.f);
    [[nodiscard]] bool started() const { return started_; }
    /// Stops the UI hosts (views close); the domains keep their counters.
    void stop();
    /// Destroys the bridges and, unless keep_profiles, deletes every AppContainer profile.
    void release();

    // [render]
    void device_created(ID3D11Device* device);
    void device_lost();
    /// Every domain's views by their z order (HUD domain first), premultiplied alpha into `target`.
    void render(ID3D11DeviceContext* context, ID3D11RenderTargetView* target, std::uint32_t width, std::uint32_t height);
    /// The surface changed size: every UI host and open view follows.
    void resize(std::uint32_t width, std::uint32_t height);
    /// The display scale changed (DPI / 96): pages keep their CSS size, views their physical bounds.
    void set_scale(float scale);
    /// The part of the surface the player can see (surface pixels; empty = all of it). A windowed game larger than
    /// its monitor shows only part of its client area: every view is laid out inside the visible part.
    void set_visible_area(Rect area);
    [[nodiscard]] Rect visible_area() const;
    /// Something on screen changed since the last render (a new page frame, a view opened, closed or
    /// moved): the caller can skip composition and Present otherwise.
    [[nodiscard]] bool dirty() const;

    // [input]
    /// Game-owned keys first (resource hotkeys, F9 when debug_keys), then the views from the top.
    /// Returns whether the UI consumed the event.
    bool route_input(const msix_rt_input_event& event);
    /// A game-owned key press, from wherever it was observed. Returns false for other keys.
    bool game_key(std::uint32_t virtual_key, bool alternate = false);
    /// The F1-F12 keys an installed, enabled resource opens (or shows and hides) now: bit n is F(n+1).
    [[nodiscard]] std::uint32_t page_keys() const;
    /// The player's key bindings (F8 menu > Online > Controls): `resource` opens on `virtual_key` from now on.
    /// Refused (false, `why` says it) when another resource or the game already owns that key. An unknown resource
    /// is accepted: its key applies once such a resource is installed and loaded.
    bool set_hotkey(const std::string& resource, std::uint32_t virtual_key, std::string* why = nullptr);

    // [presentation]
    /// UI-host events, page calls to the server, server events to the views granted them, idle stops.
    void pump();
    /// Opens or closes a resource by id (false if it is unknown, unusable or refused).
    bool toggle(const std::string& resource);
    /// Opens the server's page with the lowest F-key (a controller has no F-keys). False: the server sent none.
    bool open_server_page();
    /// Every page the server sent that a player opens (no HUD, enabled), by title: the F8 menu's Server Pages (listed ones).
    struct PageRow {
        std::string id, title;
        std::uint32_t key = 0; ///< its F-key, 0 for none
        bool listed = true;    ///< false: only its resource opens it; the F8 menu leaves it out
    };
    [[nodiscard]] std::vector<PageRow> server_pages() const;
    /// The page open_server_page opens: enabled, closed, no HUD, with the lowest F-key. Empty: none.
    [[nodiscard]] std::string first_server_page() const;
    /// Whether the resource's view is open now.
    [[nodiscard]] bool is_open(const std::string& resource) const;
    void close_menus();
    /// The world went away (loading, reload, quit): menus close, the HUD hides, pages get
    /// runtime.world_lost; back with runtime.world_ready.
    void set_world(bool ready);
    void kill_host(int domain);
    /// C016: the resources the server enables (gameplay.toml [ui] resources); nullopt = every installed
    /// one (the default, and SynthApp's). A disabled resource is not opened, cannot call, receives no
    /// event and owns no hotkey (its key goes to the game). Open views of newly disabled ones close.
    void set_enabled(std::optional<std::set<std::string>> resources);
    [[nodiscard]] bool enabled(const std::string& resource) const;
    /// The pages the game server sent (the whole current list; valid after prepare()). Pages no longer
    /// listed, or changed, close and their UI hosts stop; each new page gets a UI host and AppContainer of
    /// its own, started like a community resource (on its first open; a HUD at once). A page is refused,
    /// with the reason said, when its manifest asks for more than its own resource's methods and events
    /// and ui.focus, or when its id is an installed resource's. Server pages are always enabled.
    void set_server_pages(const std::vector<ServerPage>& pages);
    /// The UI host's command line for a domain (tests and diagnostics).
    [[nodiscard]] std::wstring host_arguments(const Domain& d) const;
    /// C016: an event the client itself originates ("sixm.*", e.g. the session status). Only first-party
    /// resources granted it receive it; server events in the reserved "sixm." namespace are dropped.
    void publish(const std::string& name, const std::string& data_json);

    [[nodiscard]] bool menu_open() const;
    /// A page of ours (the menu, the chat, the character page) is open; HUD parts and the server's pages do not count.
    [[nodiscard]] bool own_page_open() const;
    /// The game lets `resource`'s pages call `method` (its installed grants, the method's declared permission).
    /// `script`: a BRIDGE call of kind "script" (needs script.call:<function>), else an app call (app.call
    /// with the method's declared permission).
    [[nodiscard]] bool call_permitted(const std::string& resource, const std::string& method, bool script = false) const;
    [[nodiscard]] bool world_ready() const { return world_ready_; }
    /// MSIX_RT_CAPTURE_* the UI wants (union of all hosts).
    [[nodiscard]] std::uint32_t capture() const;
    /// Cursor of the view under the pointer (topmost domain first), or mui::kGameCursor. None while the menu that was
    /// opened has not shown a picture yet.
    [[nodiscard]] std::uint32_t cursor() const;
    [[nodiscard]] mui::ViewLayout layout_for(const std::string& resource) const;
    [[nodiscard]] std::uint32_t width() const { return width_; }
    [[nodiscard]] std::uint32_t height() const { return height_; }
    [[nodiscard]] float scale() const { return scale_; }
    [[nodiscard]] const std::vector<Resource>& resources() const { return resources_; }
    [[nodiscard]] const Resource* resource(const std::string& id) const;
    [[nodiscard]] std::size_t domain_count() const { return domains_.size(); }
    Domain& domain(int i) { return domains_[static_cast<std::size_t>(i)]; }
    /// Valid after prepare() (which builds the domains) until release(); [0] menus, [1] HUD, then community.
    Domain* domains() { return domains_.data(); }
    Domain& domain_of(const std::string& resource);
    /// Counters for tests and diagnostics.
    struct Stats {
        std::uint64_t calls_denied = 0, events_delivered = 0, events_filtered = 0, events_invalid = 0,
                      idle_stops = 0, lazy_starts = 0, events_reserved = 0, events_published = 0,
                      server_pages_added = 0, server_pages_removed = 0, server_pages_refused = 0,
                      blank_closed = 0;
    };
    [[nodiscard]] const Stats& stats() const { return stats_; }

  private:
    void say(const std::string& s) const {
        if (config_.say)
            config_.say(s);
    }
    void load_resources();
    void drain(Domain& d);
    void broadcast();
    void send_event(const std::string& json, const std::string& name, bool script, const std::string& target);
    void start_domain(Domain& d);
    void relayout();
    void refresh_server_keys();
    bool add_server_page(const ServerPage& page);
    void remove_resource(std::size_t index);
    [[nodiscard]] bool menu_loading() const;
    void close_blank(Domain& d, std::chrono::steady_clock::time_point now);
    void tell_not_shown(const std::string& title);
    void close_failed(Domain& d);

    GameUiConfig config_;
    UiServer& server_;
    std::vector<Domain> domains_;
    std::vector<Resource> resources_;
    std::set<std::string> told_refused_; ///< digests of the pages the player was told cannot be shown
    mui::MethodTable methods_;
    std::vector<mui::Event> events_;
    std::vector<std::string> server_events_;
    std::uint32_t width_ = 1, height_ = 1;
    float scale_ = 1.f;
    bool started_ = false, world_ready_ = true;
    LUID adapter_{};
    /// The overlay's device ([render]): a UI host added later (a server page) gets it too, or its bridge
    /// never opens the page's shared textures and nothing of the page reaches the screen.
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    std::uint64_t renders_ = 0; ///< render() calls (the blank-view check counts the overlay's frames)
    std::uint64_t world_generation_ = 0, layout_serial_ = 0;
    mutable std::uint64_t rendered_serial_ = ~0ull;
    std::string focus_next_; ///< a menu resource to focus once its view is ready (controller users)
    std::string last_menu_;  ///< the menu opened last (a click beside it gives it the keyboard back)
    /// Keys and text typed after a menu opened but before its page could take them (its UI host may still be
    /// starting): kept, with their text, and given to the page once it has the focus, so the first letters typed
    /// into the chat box are not lost. At most kEarlyMax events and kEarlyMs old.
    struct EarlyInput {
        msix_rt_input_event event{};
        std::string text;
        std::chrono::steady_clock::time_point at{};
    };
    static constexpr std::size_t kEarlyMax = 64;
    static constexpr int kEarlyMs = 5000;
    std::vector<EarlyInput> early_;
    void replay_early(Domain& d, mui::ViewId view);
    void forget_focus();
    Rect visible_{};
    std::optional<std::set<std::string>> enabled_; ///< C016: nullopt = all installed resources
    std::map<std::string, PeekTimer> peek_;        ///< HUDs a key shows for a few seconds (the Z player list)
    Stats stats_;
    std::wstring container_suffix_;       ///< ".<player>" after prepare()
    SharedContainerUse container_users_;  ///< with container_id: the clients using these containers
    /// Grants a container read and execute on `folder`, unless its volume keeps no access lists (exFAT, FAT).
    msix::rt::Status grant(const std::filesystem::path& folder, const std::wstring& container);
    std::uint64_t next_serial_ = 0;
    std::map<std::string, std::wstring> host_args_; ///< domain name -> UI host arguments
};

} // namespace sixm::ui
