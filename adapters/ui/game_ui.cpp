// SixM in-game UI core (C010). See game_ui.hpp. Moved from adapters/synthapp/cef_gameplay.cpp (A009/C005)
// and generalised to data-driven resources.
#include "adapters/ui/game_ui.hpp"

#include "msix/runtime/sdk/json.hpp"
#include "shared/page_rules.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace sixm::ui {
namespace json = msix::rt::json;
using Clock = std::chrono::steady_clock;

namespace {
// How the first-party demonstration resources (the UI library's, which carry no "sixm" block) are shown:
// exactly as A009/C005 showed them.
std::optional<mui::ResourcePlacement> builtin_placement(const std::string& id) {
    mui::ResourcePlacement p;
    if (id == "hud") {
        p.kind = mui::ResourceKind::hud;
        p.hotkey = VK_F5;
        p.open = true;
    } else if (id == "notifications") {
        p.kind = mui::ResourceKind::hud;
        p.z = 4;
    } else if (id == "character") {
        p.width = 1000;
        p.height = 660;
        p.z = 3;
        p.hotkey = VK_F2;
    } else if (id == "inventory") {
        p.hotkey = VK_F3;
    } else if (id == "bank") {
        p.hotkey = VK_F4;
    } else if (id == "online") {
        p.width = 560;
        p.height = 640;
        p.z = 3;
        p.hotkey = VK_F6;
    } else if (id == "chat") {
        // SixM Online lobby chat, bottom left above the game's minimap (2026-12-14). The box sits at the top
        // of this view; the view's lower part stays clear over the minimap.
        p.kind = mui::ResourceKind::anchored;
        p.anchor = mui::Anchor::bottom_left;
        p.margin = 20;
        p.width = 420;
        p.height = 480;
        p.z = 3;
        p.hotkey = 'Y';  // Enter is the game's confirm key and the F8 menu's select
    } else if (id == "players") {
        // SixM Online player list: Z shows everyone's name, ping and voice state for 4 s (peek_), like
        // ReVIvedMP's list. A HUD view: no focus, the game keeps the controls. Z goes to a page while a
        // menu is open (the chat box), see peek_hotkey.hpp.
        p.kind = mui::ResourceKind::hud;
        p.z = 4;
        p.hotkey = VK_PRIOR;  // Page Up: the game binds Z (vehicle reverse look); FiveM scoreboards use Page Up too
        p.open = false;
    } else {
        return std::nullopt;
    }
    return p;
}

std::string reply_error(std::int64_t id, const char* code, const std::string& message) {
    std::string r = "{\"t\":\"reply\",\"id\":" + std::to_string(id) + ",\"ok\":false,\"code\":\"" + code +
                    "\",\"message\":";
    json::quote(r, message);
    return r + "}";
}
} // namespace

GameUi::GameUi(GameUiConfig config, UiServer& server) : config_(std::move(config)), server_(server) {}
GameUi::~GameUi() { release(); }

const Resource* GameUi::resource(const std::string& id) const {
    for (auto& r : resources_)
        if (r.id == id)
            return &r;
    return nullptr;
}

Domain& GameUi::domain_of(const std::string& resource_id) {
    if (const Resource* r = resource(resource_id))
        return domains_[static_cast<std::size_t>(r->domain)];
    return domains_[kMenus];
}

void GameUi::load_resources() {
    resources_.clear();
    domains_.clear();
    domains_.resize(2);
    domains_[kMenus].name = "menus";
    domains_[kHud].name = "hud";
    host_args_.clear();
    const auto dir = config_.host.parent_path() / "ui";
    methods_ = mui::MethodTable::load(dir / "demo_api.json"); // the UI host's method table
    std::error_code ec;
    std::vector<std::string> ids;
    for (auto& e : std::filesystem::directory_iterator(dir, ec))
        if (e.is_directory(ec) && std::filesystem::exists(e.path() / "manifest.json", ec))
            ids.push_back(e.path().filename().string());
    std::sort(ids.begin(), ids.end());
    std::set<std::uint32_t> hotkeys;
    if (config_.debug_keys)
        hotkeys.insert(VK_F9);
    for (auto& id : ids) {
        // The old F8 overlay page: the in-game SixM Menu (SixMMenu.asi, F8) replaced it. A copy left in an older
        // install is never loaded, so it can't take F8 back.
        if (id == "freeroam") {
            say("resource freeroam: not loaded (replaced by the in-game SixM Menu on F8)");
            continue;
        }
        Resource r;
        r.id = id;
        r.policy = mui::ResourcePolicy::load(dir, id);
        if (!r.policy.ok()) {
            say("resource " + id + " refused: " + r.policy.error);
            continue;
        }
        for (auto& g : r.policy.rejected)
            say("resource " + id + ": permission \"" + g + "\" not granted (default policy)");
        const bool first_party = config_.first_party.count(id) != 0;
        if (r.policy.placement)
            r.placement = *r.policy.placement;
        else if (auto b = builtin_placement(id))
            r.placement = *b;
        // The trust domain: first-party resources share "menus" / "hud"; any other resource is its own UI
        // host and AppContainer, and may never join a first-party domain.
        std::string dname = r.placement.domain;
        if (first_party && dname.empty())
            dname = r.placement.kind == mui::ResourceKind::hud ? "hud" : "menus";
        if (!first_party && (dname.empty() || dname == "menus" || dname == "hud"))
            dname = id;
        if (r.placement.hotkey) {
            if (!hotkeys.insert(r.placement.hotkey).second) {
                say("resource " + id + ": hotkey " + hotkey_name(r.placement.hotkey) +
                    " is reserved or already used; it has none");
                r.placement.hotkey = 0;
            }
        }
        int index = -1;
        for (std::size_t i = 0; i < domains_.size(); ++i)
            if (domains_[i].name == dname)
                index = static_cast<int>(i);
        if (index < 0) {
            domains_.emplace_back();
            domains_.back().name = dname;
            index = static_cast<int>(domains_.size() - 1);
        }
        r.domain = index;
        resources_.push_back(std::move(r));
    }
}

msix::rt::Status GameUi::grant(const std::filesystem::path& folder, const std::wstring& container) {
    if (!persistent_acls(folder))
        return {}; // exFAT/FAT: no access lists, so nothing to grant (and the grant could not be written)
    return mui::grant_appcontainer_read_execute(folder, container);
}

msix::rt::Status GameUi::prepare() {
    load_resources();
    std::wstring who;
    for (char ch : config_.container_id.empty() ? config_.profileId : config_.container_id)
        if (std::isalnum(static_cast<unsigned char>(ch)) && who.size() < 24)
            who += static_cast<wchar_t>(std::tolower(static_cast<unsigned char>(ch)));
    const std::wstring suffix = who.empty() ? L"" : L"." + who;
    container_suffix_ = suffix;
    // 0.2.43: a stable container per installation. The grant on the UI host folder now matches the one the last join
    // made (no new ACE per join); the ACEs earlier joins added under per-process names are removed once, unless another
    // client of this installation is running (its server pages' containers are not known here).
    const auto ui_folder = config_.host.parent_path();
    if (!config_.container_id.empty()) {
        container_users_.join(config_.container_id);
        if (!persistent_acls(ui_folder)) {
            say("UI host folder: its drive keeps no access lists (exFAT/FAT); no folder grant is needed");
        } else if (container_users_.others()) {
            say("UI host folder: another SixM client of this installation is running; its access list is left as it is");
        } else {
            std::vector<std::wstring> keep;
            for (auto& d : domains_) {
                const bool used = std::any_of(resources_.begin(), resources_.end(), [&](const Resource& r) {
                    return &domains_[static_cast<std::size_t>(r.domain)] == &d;
                });
                if (used)
                    keep.push_back(config_.container_prefix + L"." + std::wstring(d.name.begin(), d.name.end()) + suffix);
            }
            const auto cleaned = remove_stale_container_aces(ui_folder, keep);
            if (!cleaned.error.empty())
                say("UI host folder: old access entries not removed (" + cleaned.error + ")");
            else if (cleaned.removed > 0)
                say("UI host folder: removed " + std::to_string(cleaned.removed) + " access entries earlier joins left behind");
        }
    }
    for (auto& d : domains_) {
        d.serial = ++next_serial_;
        std::string list;
        for (auto& r : resources_)
            if (&domains_[static_cast<std::size_t>(r.domain)] == &d)
                list += (list.empty() ? "" : ",") + r.id;
        // A domain with no resources (no first-party HUD installed, say) gets no UI host.
        if (list.empty())
            continue;
        d.container = config_.container_prefix + L"." + std::wstring(d.name.begin(), d.name.end()) + suffix;
        d.resources = std::wstring(list.begin(), list.end());
        // Development stand-in for the installer: the container may read and execute the UI host's own
        // folder, nothing else.
        if (auto g = grant(ui_folder, d.container); !g.ok())
            return g;
        mui::BridgeConfig c;
        c.host_executable = config_.host;
        c.host_arguments = L"--domain " + std::wstring(d.name.begin(), d.name.end()) + L" --resources " + d.resources;
        host_args_[d.name] = c.host_arguments;
        c.container_name = d.container;
        c.handshake_timeout_ms = 30000; // CEF start-up inside the container
        c.max_starts_per_minute = 5;
        d.bridge = std::make_unique<mui::UiBridge>(c);
    }
    std::string summary;
    for (auto& r : resources_)
        summary += (summary.empty() ? "" : ", ") + r.id + " -> " + domains_[static_cast<std::size_t>(r.domain)].name;
    say("UI resources: " + summary);
    return {};
}

void GameUi::start(LUID adapter, std::uint32_t width, std::uint32_t height, float scale) {
    if (started_)
        return;
    started_ = true;
    adapter_ = adapter;
    width_ = std::max<std::uint32_t>(1, width);
    height_ = std::max<std::uint32_t>(1, height);
    scale_ = scale > 0 ? scale : 1.f;
    for (std::size_t i = 0; i < domains_.size(); ++i) {
        Domain& d = domains_[i];
        if (!d.bridge)
            continue;
        bool opens_hud = false;
        for (auto& r : resources_)
            if (r.domain == static_cast<int>(i) && r.placement.kind == mui::ResourceKind::hud && r.placement.open)
                opens_hud = true;
        const bool lazy = i == kMenus ? config_.lazy_menus : (i != kHud && config_.lazy_community);
        if (!lazy || opens_hud)
            start_domain(d);
    }
}

void GameUi::start_domain(Domain& d) {
    if (!started_ || !d.bridge || d.started)
        return;
    d.started = true;
    d.idle_since = Clock::now();
    if (auto st = d.bridge->start(adapter_, width_, height_, scale_); !st) {
        say(d.name + " UI host start failed: " + st.message());
        d.started = false; // the next page opened there tries again; this one closes soon (close_blank)
    }
}

void GameUi::stop() {
    for (auto& d : domains_)
        if (d.bridge) {
            d.bridge->stop();
            d.started = false;
            d.host_ready = false;
        }
    started_ = false;
}

void GameUi::release() {
    // Shared (stable) containers: another client of this installation still uses the profiles, so the last one deletes them.
    const bool shared = container_users_.leave();
    for (auto& d : domains_) {
        const bool had = d.bridge != nullptr;
        d.bridge.reset();
        d.started = false;
        if (had && !config_.keep_profiles && !shared) // keep: leave the profiles (and the UI hosts' logs in AC\Temp)
            (void)mui::delete_appcontainer(d.container);
    }
    started_ = false;
}

void GameUi::device_created(ID3D11Device* device) {
    device_ = device;
    for (auto& d : domains_)
        if (d.bridge)
            d.bridge->on_device_created(device);
    ++layout_serial_;
}
void GameUi::device_lost() {
    device_.Reset();
    for (auto& d : domains_)
        if (d.bridge)
            d.bridge->on_device_lost();
}

// HUD domain first (under everything), then the menus, then community domains in order.
void GameUi::render(ID3D11DeviceContext* context, ID3D11RenderTargetView* target, std::uint32_t width,
                    std::uint32_t height) {
    rendered_serial_ = layout_serial_;
    ++renders_;
    if (domains_.size() > kHud && domains_[kHud].bridge)
        domains_[kHud].bridge->render(context, target, width, height);
    for (std::size_t i = 0; i < domains_.size(); ++i)
        if (i != kHud && domains_[i].bridge)
            domains_[i].bridge->render(context, target, width, height);
}

bool GameUi::dirty() const {
    if (layout_serial_ != rendered_serial_)
        return true;
    for (auto& d : domains_)
        if (d.bridge && d.started && d.bridge->frames_pending())
            return true;
    return false;
}

void GameUi::relayout() {
    for (auto& d : domains_) {
        if (!d.bridge || !d.started)
            continue;
        (void)d.bridge->set_surface(width_, height_, scale_);
        for (auto& [r, id] : d.open)
            (void)d.bridge->set_layout(id, layout_for(r));
    }
    ++layout_serial_;
}

void GameUi::resize(std::uint32_t width, std::uint32_t height) {
    width = std::max<std::uint32_t>(1, width);
    height = std::max<std::uint32_t>(1, height);
    if (width == width_ && height == height_)
        return;
    width_ = width;
    height_ = height;
    if (started_)
        relayout();
}

void GameUi::set_scale(float scale) {
    if (!(scale > 0.f && scale <= 8.f) || scale == scale_)
        return;
    scale_ = scale;
    say("display scale " + std::to_string(scale));
    if (started_)
        relayout();
}

void GameUi::set_visible_area(Rect area) {
    if (area == visible_)
        return;
    visible_ = area;
    say(area.empty() ? std::string("visible area: the whole surface")
                     : "visible area: " + std::to_string(area.w) + "x" + std::to_string(area.h) + " at " +
                           std::to_string(area.x) + "," + std::to_string(area.y) + " of " + std::to_string(width_) +
                           "x" + std::to_string(height_));
    if (started_)
        relayout();
}

Rect GameUi::visible_area() const {
    const int w = static_cast<int>(width_), h = static_cast<int>(height_);
    if (visible_.empty())
        return {0, 0, w, h};
    // Clipped to the surface (the overlay may resize before the next visible area arrives).
    const int x = std::clamp(visible_.x, 0, std::max(0, w - 1)), y = std::clamp(visible_.y, 0, std::max(0, h - 1));
    return {x, y, std::max(1, std::min(visible_.w, w - x)), std::max(1, std::min(visible_.h, h - y))};
}

mui::ViewLayout GameUi::layout_for(const std::string& id) const {
    mui::ViewLayout l;
    const Resource* r = resource(id);
    const mui::ResourcePlacement p = r ? r->placement : mui::ResourcePlacement{};
    // Every view inside the part of the surface the player can see (0.2.41.1: a windowed game larger than its monitor
    // had the chat box, bottom left, off screen).
    const Rect a = visible_area();
    const int w = a.w, h = a.h;
    if (p.kind == mui::ResourceKind::panel) {
        // CSS pixels times the display scale, centred, at most the visible area less a 10-pixel margin.
        const int bw = std::max(1, std::min(static_cast<int>(p.width * scale_), w - 20));
        const int bh = std::max(1, std::min(static_cast<int>(p.height * scale_), h - 20));
        l.bounds = {a.x + std::max(10, (w - bw) / 2), a.y + std::max(10, (h - bh) / 2), bw, bh};
    } else {
        l.bounds = {a.x, a.y, w, h};
    }
    l.z = p.z;
    const bool hud = p.kind == mui::ResourceKind::hud;
    l.flags = (!hud || world_ready_ ? MSIX_UI_IPC_VIEW_VISIBLE : 0u) | MSIX_UI_IPC_VIEW_TRANSPARENT |
              (hud ? 0u : MSIX_UI_IPC_VIEW_INPUT);
    return l;
}

bool GameUi::is_open(const std::string& id) const {
    const Resource* r = resource(id);
    return r && domains_[static_cast<std::size_t>(r->domain)].open.contains(id);
}

bool GameUi::toggle(const std::string& id) {
    const Resource* r = resource(id);
    if (!r) {
        say("open " + id + " refused: no such resource");
        return false;
    }
    if (!enabled(id)) {
        say("open " + id + " refused: not enabled on this server");
        return false;
    }
    Domain& d = domains_[static_cast<std::size_t>(r->domain)];
    if (!d.bridge)
        return false;
    if (auto it = d.open.find(id); it != d.open.end()) {
        (void)d.bridge->close_view(it->second);
        say("closed " + id + " (by the game)");
        if (focus_next_ == id)
            forget_focus();
        ++layout_serial_;
        return true;
    }
    const bool hud = r->placement.kind == mui::ResourceKind::hud;
    if (!hud && !world_ready_) {
        say("open " + id + " refused: no world");
        return false;
    }
    if (!d.started) {
        start_domain(d); // lazy: its UI host starts now; the view opens when it is ready
        ++stats_.lazy_starts;
    }
    mui::ViewSpec s;
    s.resource_id = id;
    s.view_name = "main";
    s.layout = layout_for(id);
    auto view = d.bridge->open_view(s);
    if (!view) {
        say("open " + id + " failed: " + view.status().message());
        if (!hud)
            tell_not_shown(r->title);
        return false;
    }
    d.open[id] = *view;
    d.names[*view] = id;
    if (!hud) {
        if (focus_next_ != id)
            early_.clear(); // typed for another menu
        focus_next_ = id; // keys (and the controller) go to the focused view: focus the menu once ready
        last_menu_ = id;
    }
    ++layout_serial_;
    say("opened " + id);
    return true;
}

void GameUi::close_menus() {
    for (std::size_t i = 0; i < domains_.size(); ++i) {
        Domain& d = domains_[i];
        if (!d.bridge)
            continue;
        for (auto& [id, view] : d.open) {
            const Resource* r = resource(id);
            if (r && r->placement.kind == mui::ResourceKind::hud)
                continue;
            (void)d.bridge->close_view(view);
            say("closed " + id + " (by the game)");
        }
    }
    forget_focus();
    ++layout_serial_;
}

void GameUi::forget_focus() {
    focus_next_.clear();
    early_.clear();
}

void GameUi::replay_early(Domain& d, mui::ViewId view) {
    (void)view; // the bridge sends keys to its focused view, which is `view` now
    const auto now = Clock::now();
    std::size_t sent = 0;
    for (auto& k : early_) {
        if (now - k.at > std::chrono::milliseconds(kEarlyMs))
            continue;
        if (k.event.kind == MSIX_RT_INPUT_TEXT)
            k.event.text = {k.text.data(), k.text.size()};
        sent += d.bridge->route_input(k.event) ? 1 : 0;
    }
    if (!early_.empty())
        say("typed before the page was ready: " + std::to_string(sent) + " of " + std::to_string(early_.size()) +
            " key events given to it");
    early_.clear();
}

void GameUi::set_world(bool ready) {
    if (ready == world_ready_)
        return;
    world_ready_ = ready;
    ++world_generation_;
    if (!ready)
        close_menus();
    for (auto& d : domains_)
        if (d.bridge)
            for (auto& [id, view] : d.open)
                (void)d.bridge->set_layout(view, layout_for(id)); // HUDs hide / show
    ++layout_serial_;
    const std::string name = ready ? "runtime.world_ready" : "runtime.world_lost";
    send_event("{\"t\":\"event\",\"name\":\"" + name + "\",\"data\":{\"generation\":" + std::to_string(world_generation_) +
                   "},\"script\":false}",
               name, false, "");
    say(ready ? "world ready: HUD shown" : "world lost: menus closed, HUD hidden");
}

bool GameUi::enabled(const std::string& resource_id) const {
    if (!enabled_ || enabled_->count(resource_id) != 0)
        return true;
    const Resource* r = resource(resource_id); // the server sent it: the server enables it
    return r && !r->server_resource.empty();
}

void GameUi::set_enabled(std::optional<std::set<std::string>> resources) {
    enabled_ = std::move(resources);
    refresh_server_keys();
    for (auto& d : domains_) {
        if (!d.bridge)
            continue;
        std::vector<std::string> closing;
        for (auto& [id, view] : d.open)
            if (!enabled(id))
                closing.push_back(id);
        for (auto& id : closing) {
            (void)d.bridge->close_view(d.open[id]);
            say("closed " + id + " (not enabled on this server)");
        }
    }
    std::string list;
    for (auto& r : resources_)
        if (enabled(r.id))
            list += (list.empty() ? "" : ", ") + r.id;
    say("enabled resources: " + (list.empty() ? std::string("none") : list));
    ++layout_serial_;
}

void GameUi::publish(const std::string& name, const std::string& data_json) {
    const std::string text = "{\"t\":\"event\",\"name\":\"" + name + "\",\"data\":" + data_json + ",\"script\":false}";
    for (auto& d : domains_) {
        if (!d.bridge)
            continue;
        for (auto& [id, view] : d.open) {
            const Resource* r = resource(id);
            if (!r || !config_.first_party.count(id) || !enabled(id) || !r->policy.may_receive(name, false)) {
                ++stats_.events_filtered;
                continue;
            }
            (void)d.bridge->send_bridge(view, text);
            ++stats_.events_published;
        }
    }
}

void GameUi::kill_host(int i) {
    Domain& d = domains_[static_cast<std::size_t>(i)];
    if (!d.bridge)
        return;
    if (HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, d.bridge->host_pid())) {
        say("killing the " + d.name + " UI host (recovery demonstration)");
        TerminateProcess(h, 7);
        CloseHandle(h);
    }
}

bool GameUi::game_key(std::uint32_t vk, bool alternate) {
    if (alternate && menu_open()) return false;
    if (!alternate && vk == VK_F9 && config_.debug_keys) {
        kill_host(kMenus);
        return true;
    }
    for (auto& r : resources_)
        if (hotkey_owned(r.placement.hotkey, vk, menu_open()) && enabled(r.id)) {
            if (r.id == "players") {
                // Each press shows the list again for 4 s: reopen it so its fade-in plays from the start.
                if (is_open(r.id))
                    toggle(r.id);
                if (toggle(r.id))
                    peek_[r.id].press(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count());
                return true;
            }
            toggle(r.id);
            return true;
        }
    return false;
}

std::string GameUi::first_server_page() const {
    const Resource* first = nullptr;
    for (const auto& r : resources_)
        if (!r.server_resource.empty() && r.placement.kind != mui::ResourceKind::hud && r.placement.hotkey >= VK_F1 &&
            r.placement.hotkey <= VK_F12 && enabled(r.id) && !is_open(r.id) &&
            (!first || r.placement.hotkey < first->placement.hotkey))
            first = &r;
    return first ? first->id : std::string();
}

bool GameUi::open_server_page() {
    const std::string id = first_server_page();
    return !id.empty() && toggle(id);
}

std::vector<GameUi::PageRow> GameUi::server_pages() const {
    std::vector<PageRow> out;
    for (const auto& r : resources_)
        if (!r.server_resource.empty() && r.placement.kind != mui::ResourceKind::hud && enabled(r.id))
            out.push_back({r.id, r.title.empty() ? r.id : r.title, r.placement.hotkey, r.listed});
    std::sort(out.begin(), out.end(), [](const PageRow& a, const PageRow& b) { return a.title != b.title ? a.title < b.title : a.id < b.id; });
    return out;
}

std::uint32_t GameUi::page_keys() const {
    std::uint32_t mask = 0;
    for (const auto& r : resources_)
        if (r.placement.hotkey >= VK_F1 && r.placement.hotkey <= VK_F12 && enabled(r.id))
            mask |= 1u << (r.placement.hotkey - VK_F1);
    return mask;
}

bool GameUi::set_hotkey(const std::string& id, std::uint32_t vk, std::string* why) {
    auto refuse = [&](std::string text) {
        if (why)
            *why = std::move(text);
        return false;
    };
    if (!vk || vk > 0xFE)
        return refuse("no key");
    if (vk == VK_F9 && config_.debug_keys)
        return refuse("F9 is the test build's recovery key");
    Resource* target = nullptr;
    for (auto& r : resources_) {
        if (r.id == id)
            target = &r;
        else if (r.placement.hotkey == vk)
            return refuse(hotkey_name(vk) + " already opens " + r.id);
    }
    if (target && target->placement.hotkey != vk) {
        say("resource " + id + ": hotkey " + hotkey_name(target->placement.hotkey) + " -> " + hotkey_name(vk) + " (key bindings)");
        target->placement.hotkey = vk;
    }
    return true;
}

bool GameUi::route_input(const msix_rt_input_event& e) {
    if (e.kind == MSIX_RT_INPUT_KEY_DOWN || e.kind == MSIX_RT_INPUT_KEY_UP) {
        const std::uint32_t vk = e.virtual_key;
        bool owned = vk == VK_F9 && config_.debug_keys;
        for (auto& r : resources_)
            owned = owned || (hotkey_owned(r.placement.hotkey, vk, menu_open()) && enabled(r.id));
        if (owned) {
            if (e.kind == MSIX_RT_INPUT_KEY_DOWN && !(e.flags & MSIX_RT_INPUT_FLAG_REPEAT))
                game_key(vk);
            return true; // game-owned keys never reach a page
        }
    }
    // A menu just opened whose page cannot take keys yet (its UI host may still be starting): what is typed now waits
    // for it (replay_early), so "Y, then type at once" loses no letters.
    const bool keyboard = e.kind == MSIX_RT_INPUT_KEY_DOWN || e.kind == MSIX_RT_INPUT_KEY_UP || e.kind == MSIX_RT_INPUT_TEXT;
    if (keyboard && !focus_next_.empty() && is_open(focus_next_)) {
        if (early_.size() < kEarlyMax) {
            EarlyInput k;
            k.event = e;
            if (e.kind == MSIX_RT_INPUT_TEXT && e.text.data)
                k.text.assign(e.text.data, e.text.size);
            k.event.text = {};
            k.at = Clock::now();
            early_.push_back(std::move(k));
        }
        return true;
    }
    // Topmost first: community domains (last first), the menus, then the HUD.
    for (std::size_t i = domains_.size(); i-- > 0;)
        if (i != kHud && domains_[i].bridge && domains_[i].started && domains_[i].bridge->route_input(e))
            return true;
    const bool hud = domains_.size() > kHud && domains_[kHud].bridge && domains_[kHud].bridge->route_input(e);
    // A click beside the open menu took the keyboard from it (the bridge: "clicking the game takes focus back"), but
    // the game's keys stay withheld while a menu is open: give the keyboard back to the menu, or typing went nowhere.
    if (e.kind == MSIX_RT_INPUT_MOUSE_DOWN && !hud && focus_next_.empty() && is_open(last_menu_)) {
        Domain& d = domain_of(last_menu_);
        if (auto it = d.open.find(last_menu_); it != d.open.end() && d.bridge)
            (void)d.bridge->set_focus(it->second);
    }
    return hud;
}

bool GameUi::call_permitted(const std::string& resource_id, const std::string& method, bool script) const {
    const Resource* r = resource(resource_id);
    if (!r || method.empty() || !enabled(resource_id))
        return false;
    if (!r->server_resource.empty() && (script || !method.starts_with(r->server_resource + ".")))
        return false; // a server's page calls its own resource's methods and nothing else
    if (script)
        return r->policy.may_script_call(method);
    const auto required = methods_.required_scope(method);
    return required && r->policy.may_call(*required);
}

bool GameUi::own_page_open() const {
    for (auto& d : domains_)
        for (auto& [id, view] : d.open) {
            const Resource* r = resource(id);
            if (!r || (r->server_resource.empty() && r->placement.kind != mui::ResourceKind::hud))
                return true;
        }
    return false;
}

bool GameUi::menu_open() const {
    for (auto& d : domains_)
        for (auto& [id, view] : d.open) {
            const Resource* r = resource(id);
            if (!r || r->placement.kind != mui::ResourceKind::hud)
                return true;
        }
    return false;
}

std::uint32_t GameUi::capture() const {
    std::uint32_t c = 0;
    for (auto& d : domains_)
        if (d.bridge && d.started)
            c |= d.bridge->desired_capture();
    return c;
}

// A menu is open and none has shown a picture yet (its UI host starts, its page loads: seconds the first time).
bool GameUi::menu_loading() const {
    bool loading = false;
    for (auto& d : domains_) {
        if (!d.bridge || d.open.empty())
            continue;
        std::vector<mui::ViewInfo> views; // read only until each menu has shown its first frame
        for (auto& [id, view] : d.open) {
            const Resource* r = resource(id);
            if (r && r->placement.kind == mui::ResourceKind::hud)
                continue;
            if (d.shown.count(view))
                return false;
            if (views.empty())
                views = d.bridge->views();
            for (auto& v : views)
                if (v.id == view && v.shown_seq > 0)
                    return false;
            loading = true;
        }
    }
    return loading;
}

std::uint32_t GameUi::cursor() const {
    if (menu_loading())
        return MSIX_UI_IPC_CURSOR_NONE; // a lone pointer over the game says nothing (F4, game test 12-24: 2.7 s of it)
    for (std::size_t i = domains_.size(); i-- > 0;)
        if (i != kHud && domains_[i].bridge && domains_[i].started)
            if (const std::uint32_t c = domains_[i].bridge->cursor(); c != mui::kGameCursor)
                return c;
    if (domains_.size() > kHud && domains_[kHud].bridge)
        return domains_[kHud].bridge->cursor();
    return mui::kGameCursor;
}

void GameUi::pump() {
    const auto now = Clock::now();
    const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    for (auto& [id, timer] : peek_)
        if (timer.expire(now_ms) && is_open(id))
            toggle(id);
    for (std::size_t i = 0; i < domains_.size(); ++i) {
        Domain& d = domains_[i];
        if (!d.bridge)
            continue;
        drain(d);
        close_blank(d, now);
        // Idle stop: a lazily started UI host with no open view for idle_stop_ms gives its memory back.
        const bool lazy = i == kMenus ? config_.lazy_menus : (i != kHud && config_.lazy_community);
        if (!d.open.empty())
            d.idle_since = now;
        else if (lazy && d.started && config_.idle_stop_ms &&
                 now - d.idle_since > std::chrono::milliseconds(config_.idle_stop_ms)) {
            d.bridge->stop();
            d.started = false;
            d.host_ready = false;
            d.ready.clear();
            ++stats_.idle_stops;
            say(d.name + " UI host stopped after " + std::to_string(config_.idle_stop_ms) + " ms without an open view");
        }
    }
    broadcast();
}

// A menu or panel whose page loaded but never reached the screen (no frame shown while the overlay kept
// drawing) would hold the keyboard invisibly: the player's game keys (F8, Y) go to a page nobody sees.
// It is closed, and the game has its input back.
void GameUi::close_blank(Domain& d, Clock::time_point now) {
    if (!config_.blank_close_ms || !d.bridge || !device_)
        return;
    for (auto it = d.blank.begin(); it != d.blank.end();)
        it = d.ready.count(it->first) ? std::next(it) : d.blank.erase(it);
    for (auto it = d.loading.begin(); it != d.loading.end();)
        it = d.names.count(it->first) && !d.ready.count(it->first) ? std::next(it) : d.loading.erase(it);
    for (const auto& [id, view] : d.open) {
        const Resource* r = resource(id);
        if (!config_.load_close_ms || !r || r->placement.kind == mui::ResourceKind::hud || d.ready.count(view) || d.shown.count(view))
            continue;
        auto [l, added] = d.loading.try_emplace(view, Domain::Blank{now, renders_});
        const auto limit = d.started ? config_.load_close_ms : std::min(config_.load_close_ms, 1000u);
        if (added || now - l->second.since < std::chrono::milliseconds(limit) || renders_ - l->second.renders < 8)
            continue;
        d.loading.erase(l);
        say("closed " + id + ": its page did not load in " + std::to_string(limit) + " ms (UI host " +
            (d.host_ready ? "running" : d.started ? "not ready" : "not started") + "); the game has its input back");
        ++stats_.blank_closed;
        ++layout_serial_;
        if (d.failed.insert(view).second)
            tell_not_shown(r->title);
        (void)d.bridge->close_view(view);
        break; // d.open may have changed
    }
    if (d.ready.empty())
        return;
    const auto views = d.bridge->views();
    for (const auto view : std::vector<mui::ViewId>(d.ready.begin(), d.ready.end())) {
        if (d.shown.count(view))
            continue;
        auto name = d.names.find(view);
        const Resource* r = name == d.names.end() ? nullptr : resource(name->second);
        if (!r || r->placement.kind == mui::ResourceKind::hud)
            continue;
        const auto info = std::find_if(views.begin(), views.end(), [&](const mui::ViewInfo& v) { return v.id == view; });
        if (info != views.end() && info->shown_seq > 0) {
            d.shown.insert(view);
            d.blank.erase(view);
            continue;
        }
        auto [b, added] = d.blank.try_emplace(view, Domain::Blank{now, renders_});
        if (added)
            continue;
        // Wall time and the overlay's own frames: a hidden or minimised overlay (no render) closes nothing.
        if (now - b->second.since < std::chrono::milliseconds(config_.blank_close_ms) || renders_ - b->second.renders < 8)
            continue;
        const std::string id = name->second;
        d.blank.erase(b);
        if (d.failed.insert(view).second)
            tell_not_shown(r->title);
        (void)d.bridge->close_view(view);
        ++stats_.blank_closed;
        ++layout_serial_;
        say("closed " + id + ": no frame of it reached the screen in " + std::to_string(config_.blank_close_ms) +
            " ms; the game has its input back");
    }
}

void GameUi::tell_not_shown(const std::string& title) {
    if (!config_.tell)
        return;
    std::string name = title.empty() ? "This page" : title;
    if (name.size() > 25) { // the game's note holds 95 bytes: the code and what to do must fit
        name.resize(25);
        while (!name.empty() && (static_cast<unsigned char>(name.back()) & 0xC0) == 0x80)
            name.pop_back();
        if (!name.empty() && static_cast<unsigned char>(name.back()) >= 0xC0)
            name.pop_back();
    }
    config_.tell(name + " could not open (SIXM-UI-1003). Make a support bundle in the launcher.");
}

// Its UI host does not come up: what the player opened is closed now, in words, not as an empty screen until it times out.
void GameUi::close_failed(Domain& d) {
    const auto open = d.open; // close_view changes it
    for (const auto& [id, view] : open) {
        const Resource* r = resource(id);
        if (!r || r->placement.kind == mui::ResourceKind::hud || d.ready.count(view) || !d.failed.insert(view).second)
            continue; // a HUD holds no keys and comes back with its UI host
        (void)d.bridge->close_view(view);
        tell_not_shown(r->title);
    }
}

void GameUi::drain(Domain& d) {
    events_.clear();
    d.bridge->pump(events_);
    for (auto& e : events_) {
        using K = mui::Event::Kind;
        const std::string rname = d.names.count(e.view) ? d.names[e.view] : "?";
        switch (e.kind) {
        case K::host_ready:
            d.host_ready = true;
            ++d.sessions;
            say(d.name + " UI host ready: " + e.text);
            for (auto& r : resources_) // HUDs that open with the game
                if (&domains_[static_cast<std::size_t>(r.domain)] == &d && r.placement.open && !d.open.count(r.id) && enabled(r.id))
                    toggle(r.id);
            break;
        case K::host_lost:
            d.host_ready = false;
            d.ready.clear();
            say(d.name + " UI host lost: " + e.text);
            // It refused the page's folder: it will again. (Exit code 3 before it ever ran is how a UI host up to 0.2.47
            // says that; later it is a crash, and the bridge brings the page back.)
            if (e.text.find("--content-root refused") != std::string::npos ||
                (d.sessions == 0 && d.name.starts_with("page-") && e.text.find("(exit code 3,") != std::string::npos))
                close_failed(d);
            break;
        case K::host_gave_up:
            say(d.name + " UI host gave up");
            close_failed(d);
            break;
        case K::view_state:
            if (e.state == mui::ViewState::ready) {
                d.ready.insert(e.view);
                say("view ready: " + rname);
                if (rname == focus_next_) { // keyboard and controller go to the menu just opened
                    (void)d.bridge->set_focus(e.view);
                    focus_next_.clear();
                    replay_early(d, e.view);
                }
            } else if (e.state == mui::ViewState::closed) {
                d.ready.erase(e.view);
                d.blank.erase(e.view);
                d.shown.erase(e.view);
                d.failed.erase(e.view);
                if (d.names.count(e.view)) {
                    say("view closed: " + rname);
                    d.open.erase(rname);
                    d.names.erase(e.view);
                }
                ++layout_serial_;
            } else if (e.state == mui::ViewState::failed) {
                say("view failed: " + rname);
            } else if (e.state == mui::ViewState::crashed) {
                say("view crashed (CEF recovers it): " + rname);
            }
            break;
        case K::bridge_message: {
            json::Value call;
            json::ParseError perr;
            std::int64_t call_id = 0;
            std::string method;
            bool script = false;
            if (json::parse(e.text, call, perr) && call.is_object()) {
                if (auto* i = call.find("id"); i && i->is_number())
                    call_id = static_cast<std::int64_t>(i->number());
                if (auto* m = call.find("method"); m && m->is_string())
                    method = m->string();
                if (auto* k = call.find("kind"); k && k->is_string())
                    script = k->string() == "script"; // a script function: script.call, not app.call
            }
            // Its own key ("F4", or "" without one), so no text names a wrong one. Nothing private: no grant needed.
            if (method == "sixm.page.key" && !script) {
                const Resource* own = resource(rname);
                const auto vk = own ? own->placement.hotkey : 0;
                (void)d.bridge->send_bridge(e.view, "{\"t\":\"reply\",\"id\":" + std::to_string(call_id) + ",\"ok\":true,\"result\":{\"key\":\"" +
                                                        (vk ? hotkey_name(vk) : std::string()) + "\"}}");
                break;
            }
            // The game enforces the resource's installed grants (the UI host is untrusted).
            if (!call_permitted(rname, method, script)) {
                ++stats_.calls_denied;
                say("permission denied: " + rname + " called \"" + method + "\"");
                (void)d.bridge->send_bridge(e.view, reply_error(call_id, "permission_denied",
                                                                "this interface may not call " + method));
                break;
            }
            // A method the game answers itself (e.g. capabilities from the runtime); everything else goes
            // to the server, which answers from the real services.
            if (config_.local_result)
                if (auto result = config_.local_result(method)) {
                    (void)d.bridge->send_bridge(e.view, "{\"t\":\"reply\",\"id\":" + std::to_string(call_id) +
                                                            ",\"ok\":true,\"result\":" + *result + "}");
                    break;
                }
            if (config_.local_call) {
                static const json::Value no_params{};
                const json::Value* params = call.is_object() ? call.find("params") : nullptr;
                if (auto result = config_.local_call(rname, method, params ? *params : no_params)) {
                    (void)d.bridge->send_bridge(e.view, "{\"t\":\"reply\",\"id\":" + std::to_string(call_id) +
                                                            ",\"ok\":true,\"result\":" + *result + "}");
                    break;
                }
            }
            // The reply finds its UI host by the domain's serial: a server page's domain may be gone by then.
            const std::uint64_t serial = d.serial;
            const auto view = e.view;
            server_.forward(e.text, [this, serial, view, rname](std::string reply) {
                for (auto& dd : domains_)
                    if (dd.serial == serial && dd.bridge) {
                        (void)dd.bridge->send_bridge(view, reply);
                        break;
                    }
                if (config_.on_reply)
                    config_.on_reply(rname, reply);
            });
            break;
        }
        case K::focus_request:
            (void)d.bridge->set_focus(e.view); // first-party menus may take focus
            break;
        case K::focus_changed: say("focus -> " + (e.view ? rname : std::string("game"))); break;
        case K::cursor_changed: break;
        case K::error: say(d.name + " UI host error " + std::to_string(e.code) + ": " + e.text); break;
        }
    }
}

// Server events go to the views granted them; an event naming a resource only to that resource. An event
// that does not parse (a truncated notice, say) is dropped, never passed on in part.
void GameUi::broadcast() {
    server_events_.clear();
    server_.take_events(server_events_);
    for (auto& m : server_events_) {
        json::Value v;
        json::ParseError err;
        const json::Value* name = nullptr;
        if (!json::parse(m, v, err) || !v.is_object() || !(name = v.find("name")) || !name->is_string() ||
            name->string().empty()) {
            ++stats_.events_invalid;
            continue;
        }
        if (name->string().rfind("sixm.", 0) == 0) { // C016: reserved for events the client originates
            ++stats_.events_reserved;
            continue;
        }
        const json::Value* script = v.find("script");
        const json::Value* target = v.find("resource");
        send_event(m, name->string(), script && script->is_bool() && script->boolean(),
                   target && target->is_string() ? target->string() : std::string());
    }
}

void GameUi::send_event(const std::string& json_text, const std::string& name, bool script, const std::string& target) {
    for (auto& d : domains_) {
        if (!d.bridge)
            continue;
        for (auto& [id, view] : d.open) {
            const Resource* r = resource(id);
            if (!r || !enabled(id) || (!target.empty() && target != id) || !r->policy.may_receive(name, script)) {
                ++stats_.events_filtered;
                continue;
            }
            (void)d.bridge->send_bridge(view, json_text);
            ++stats_.events_delivered;
        }
    }
}

} // namespace sixm::ui

namespace sixm::ui {

std::wstring GameUi::host_arguments(const Domain& d) const {
    auto it = host_args_.find(d.name);
    return it == host_args_.end() ? std::wstring() : it->second;
}

void GameUi::refresh_server_keys() {
    std::uint32_t used = config_.debug_keys ? 1u << (VK_F9 - VK_F1) : 0;
    auto reserve = [&](std::uint32_t vk) {
        used |= server_page_bit(vk);
    };
    for (const auto& r : resources_)
        if (r.server_resource.empty() && enabled(r.id)) reserve(r.placement.hotkey);
    // Honour explicit requests before allocating fallbacks. A disabled installed page takes no key.
    std::vector<Resource*> conflicts;
    auto assign = [&](Resource& r, std::uint32_t vk) {
        reserve(vk);
        if (r.placement.hotkey != vk) {
            r.placement.hotkey = vk;
            say("server page " + r.id + " requested " + hotkey_name(r.policy.placement->hotkey) +
                (vk ? ", " + hotkey_name(vk) + " opens it" : ", no available page key"));
        }
    };
    for (auto& r : resources_) {
        if (r.server_resource.empty() || !r.policy.placement || !r.policy.placement->hotkey) continue;
        const auto requested = r.policy.placement->hotkey;
        if (server_page_key(requested, used) == requested) assign(r, requested);
        else conflicts.push_back(&r);
    }
    for (auto* r : conflicts) assign(*r, server_page_key(r->policy.placement->hotkey, used));
}

void GameUi::set_server_pages(const std::vector<ServerPage>& pages) {
    // Pages no longer sent, or changed: close them and stop their UI hosts.
    for (std::size_t i = resources_.size(); i-- > 0;) {
        const Resource& r = resources_[i];
        if (r.server_resource.empty())
            continue;
        const bool kept = std::any_of(pages.begin(), pages.end(),
                                      [&](const ServerPage& p) { return p.id == r.id && p.digest == r.digest; });
        if (!kept) {
            say("server page " + r.id + " removed" + (std::any_of(pages.begin(), pages.end(), [&](const ServerPage& p) { return p.id == r.id; })
                                                         ? std::string(" (changed: the new version replaces it)")
                                                         : std::string()));
            remove_resource(i);
            ++stats_.server_pages_removed;
        }
    }
    for (const auto& p : pages) {
        const Resource* existing = resource(p.id);
        if (existing && existing->server_resource == p.resource && existing->digest == p.digest)
            continue;
        if (add_server_page(p))
            ++stats_.server_pages_added;
        else
            ++stats_.server_pages_refused;
    }
    refresh_server_keys();
    ++layout_serial_;
}

void GameUi::remove_resource(std::size_t index) {
    const Resource r = resources_[index];
    const auto di = static_cast<std::size_t>(r.domain);
    Domain& d = domains_[di];
    if (d.bridge) {
        d.bridge->stop();
        d.bridge.reset();
        if (!config_.keep_profiles && !container_users_.others())
            (void)mui::delete_appcontainer(d.container);
    }
    host_args_.erase(d.name);
    peek_.erase(r.id);
    if (focus_next_ == r.id)
        focus_next_.clear();
    resources_.erase(resources_.begin() + static_cast<std::ptrdiff_t>(index));
    // A server page's domain holds only that page; installed resources never share it.
    const bool alone = std::none_of(resources_.begin(), resources_.end(), [&](const Resource& o) { return o.domain == r.domain; });
    if (alone && di > static_cast<std::size_t>(kHud)) {
        domains_.erase(domains_.begin() + static_cast<std::ptrdiff_t>(di));
        for (auto& o : resources_)
            if (o.domain > r.domain)
                --o.domain;
    }
    ++layout_serial_;
}

namespace {

std::string read_file(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

} // namespace

// What makes a server's page draw but do nothing (docs/developers/CLIENT_CONTENT.md, "Scripts and methods"); the
// page is still shown. The server reports the same at start; this line is for the player's log.
//  - inline code in an HTML file: the page's Content-Security-Policy (script-src 'self') blocks it, so a click
//    handler written there never runs (0.2.40's acme.hello test page);
//  - app.call granted but a method missing from api.json, or declared with a permission other than
//    "app.call:<method>": the UI host does not know it, so msix.request fails before anything reaches the game.
static std::vector<std::string> server_page_warnings(const std::filesystem::path& folder, const std::string& resource, bool grants_calls) {
    std::vector<std::string> out;
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(folder, ec); !ec && it != std::filesystem::recursive_directory_iterator();
         it.increment(ec)) {
        if (!it->is_regular_file(ec))
            continue;
        std::string ext = it->path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (ext != ".html" && ext != ".htm")
            continue;
        if (const auto what = content::inlineScriptIn(read_file(it->path())); !what.empty())
            out.push_back(it->path().lexically_relative(folder).generic_string() + " has " + what +
                          ": the page's Content-Security-Policy blocks it (script-src 'self'), so that code never runs; "
                          "put it in a .js file");
    }
    if (!grants_calls)
        return out;
    const auto api = folder / "api.json";
    if (!std::filesystem::is_regular_file(api, ec)) {
        out.push_back("no api.json: its msix.request calls fail before they reach the game (list each method as "
                      "\"" + resource + ".name\": {\"permission\": \"app.call:" + resource + ".name\"})");
        return out;
    }
    json::Value doc;
    json::ParseError err;
    const json::Value* methods = json::parse(read_file(api), doc, err) && doc.is_object() ? doc.find("methods") : nullptr;
    if (!methods || !methods->is_object()) {
        out.push_back("api.json has no \"methods\" object: its msix.request calls fail");
        return out;
    }
    for (const auto& [name, def] : methods->object()) {
        const json::Value* perm = def.is_object() ? def.find("permission") : nullptr;
        const std::string p = perm && perm->is_string() ? perm->string() : std::string();
        if (!content::apiMethodPermission(name, p))
            out.push_back("api.json method " + name + " needs \"permission\": \"app.call:" + name + "\" (it has \"" + p +
                          "\"): the UI host leaves it out and msix.request(\"" + name + "\") fails");
    }
    return out;
}

bool GameUi::add_server_page(const ServerPage& p) {
    auto refuse = [&](const std::string& why) {
        say("server page " + p.id + " (" + p.resource + ") refused: " + why);
        return false;
    };
    if (domains_.size() <= static_cast<std::size_t>(kHud))
        return refuse("the in-game UI is not prepared");
    if (!content::validPageId(p.id))
        return refuse("its id is not a page id");
    if (p.resource.empty() || p.resource.size() > 64)
        return refuse("no server resource");
    if (const Resource* existing = resource(p.id))
        return refuse(existing->server_resource.empty() ? "an installed interface has that id"
                                                        : "the server's resource " + existing->server_resource + " sends that id");
    std::error_code ec;
    auto root = std::filesystem::absolute(p.root, ec);
    if (ec || !std::filesystem::is_regular_file(root / p.id / "manifest.json", ec))
        return refuse("its files are not in the content cache");
    Resource r;
    r.id = p.id;
    r.server_resource = p.resource;
    r.digest = p.digest;
    r.policy = mui::ResourcePolicy::load(root, p.id);
    if (!r.policy.ok())
        return refuse(r.policy.error);
    // The game checks the page's grants itself (the server checked them too, but the client trusts only
    // what it verifies): its own resource's methods and events and ui.focus, nothing else.
    json::Value doc;
    json::ParseError err;
    if (!json::parse(r.policy.manifest_text, doc, err) || !doc.is_object())
        return refuse("its manifest is not JSON");
    if (const auto* title = doc.find("title"); title && title->is_string())
        r.title = title->string().substr(0, 80);
    if (const auto* sixm = doc.find("sixm"); sixm && sixm->is_object())
        if (const auto* listed = sixm->find("listed"); listed && listed->is_bool())
            r.listed = listed->boolean();
    bool grants_calls = false;
    if (const auto* perms = doc.find("permissions"))
        for (const auto& v : perms->array()) {
            grants_calls = grants_calls || (v.is_string() && v.string().starts_with("app.call:"));
            if (!v.is_string() || !content::serverPagePermission(v.string(), p.resource))
                return refuse("it asks for \"" + (v.is_string() ? v.string().substr(0, 80) : std::string("?")) +
                              "\"; a server's page may use app.call:" + p.resource + ".*, app.events:" + p.resource +
                              ".* and ui.focus");
        }
    if (!r.policy.rejected.empty())
        return refuse("it asks for \"" + r.policy.rejected.front() + "\"");
    if (r.policy.placement)
        r.placement = *r.policy.placement;
    r.placement.domain.clear(); // always a UI host of its own, whatever the manifest says
    r.placement.hotkey = 0; // assigned after all page requests have been collected
    Domain d;
    d.name = "page-" + p.id;
    d.serial = ++next_serial_;
    // AppContainer names are at most 64 characters: the digest's start keeps them short and tells versions apart.
    d.container = config_.container_prefix + L".pg" + std::wstring(p.digest.begin(), p.digest.begin() + std::min<std::size_t>(12, p.digest.size())) +
                  container_suffix_;
    d.resources = std::wstring(p.id.begin(), p.id.end());
    // The container may read and execute the UI host's folder and read this page's folder, nothing else.
    if (auto g = grant(config_.host.parent_path(), d.container); !g.ok())
        return refuse("the UI host folder could not be granted: " + g.message());
    const auto unreadable = [&](const std::filesystem::path& folder) {
        const auto g = grant(folder, d.container);
        return g.ok() ? unreadable_by(folder, d.container) : "it could not be granted: " + g.message();
    };
    auto why = unreadable(root);
    while (!why.empty()) {
        say("server page " + p.id + ": its UI host cannot read " + root.filename().string() + " (" + why + ")");
        root = p.another ? p.another(root) : std::filesystem::path();
        if (root.empty()) {
            if (told_refused_.insert(p.digest).second)
                tell_not_shown(r.title);
            return refuse("no folder its UI host can read");
        }
        why = unreadable(root);
        if (why.empty())
            say("server page " + p.id + ": laid out anew in " + root.filename().string());
    }
    mui::BridgeConfig c;
    c.host_executable = config_.host;
    c.host_arguments = L"--domain " + std::wstring(d.name.begin(), d.name.end()) + L" --resources " + d.resources +
                       L" --content-root \"" + root.wstring() + L"\"";
    c.container_name = d.container;
    c.handshake_timeout_ms = 30000;
    c.max_starts_per_minute = 5;
    d.bridge = std::make_unique<mui::UiBridge>(c);
    // The overlay's device was handed out before this UI host existed: without it the bridge never opens
    // the page's frames (its ring is never acknowledged), so the page would stay invisible.
    if (device_)
        d.bridge->on_device_created(device_.Get());
    host_args_[d.name] = c.host_arguments;
    domains_.push_back(std::move(d));
    r.domain = static_cast<int>(domains_.size() - 1);
    const bool opens_now = r.placement.kind == mui::ResourceKind::hud && r.placement.open;
    const std::string hotkey = r.placement.hotkey ? ", " + hotkey_name(r.placement.hotkey) + " opens it" : std::string();
    resources_.push_back(std::move(r));
    if (started_ && (opens_now || !config_.lazy_community))
        start_domain(domains_.back());
    say("server page " + p.id + " (" + p.resource + ") -> " + domains_.back().name + hotkey);
    for (const auto& w : server_page_warnings(root / p.id, p.resource, grants_calls))
        say("server page " + p.id + ": " + w);
    return true;
}

} // namespace sixm::ui
