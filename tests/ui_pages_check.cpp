// Server pages in the in-game UI (docs/developers/CLIENT_CONTENT.md), without a game, a window or a GPU:
// GameUi takes the pages the client downloaded, re-checks each page's grants and gives each accepted page a
// UI host of its own that reads it from the content cache (the UI host's --content-root). No UI host is
// started here; tests/client-ui-pages.py runs the UI host with the arguments printed below.
//
//   sixm-ui-pages-check <msix_cef_ui_host.exe> [<id> <resource> <digest> <root>]...
//
// Prints one JSON line per page ({"event":"page",...}), then sets an empty page list and prints
// {"event":"removed",...}. Exit 0 unless the arguments are wrong.
//
//   sixm-ui-pages-check --render <msix_cef_ui_host.exe> <id> <resource> <digest> <root>
//
// Runs the real UI host and draws into an offscreen texture on this machine's GPU (no window, nothing on
// the desktop), the way the overlay does: the device exists before the server's page arrives.
//   1. the page opens: its frames reach the composited surface (frames_shown > 0, its pixels in its box);
//   1b. input round trip: Tab+Enter, then a click in the middle of its box, go through GameUi::route_input
//      (the overlay's path) to the UI host and CEF; the page's button handler calls its own resource's method
//      each time, and both calls reach the game's server side (the page must load its code from a .js file and
//      declare the method in api.json; docs/developers/CLIENT_CONTENT.md);
//   2. the page's bridge loses the device (what 0.2.40 did to every server page): it is closed within
//      blank_close_ms and gives the keyboard back.
// Prints {"event":"render",...} lines; exit 0 when both hold, 1 otherwise.
//
//   sixm-ui-pages-check --no-load <empty folder>
//
// A UI host that cannot start (a text file in its place): the open page gives the keyboard and the mouse back by itself.
#include "adapters/ui/game_ui.hpp"

#include <d3d11.h>
#include <wrl/client.h>
#include <thread>
#pragma comment(lib, "d3d11.lib")

#include "msix/runtime/sdk/json.hpp"

#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

class NoServer final : public sixm::ui::UiServer {
  public:
    /// The calls a page made (what the game would send to the server), each answered at once.
    std::vector<std::string> calls;
    void forward(std::string text, std::function<void(std::string)> reply) override {
        calls.push_back(text);
        msix::rt::json::Value call;
        msix::rt::json::ParseError err;
        long long id = 0;
        if (msix::rt::json::parse(text, call, err) && call.is_object())
            if (auto* i = call.find("id"); i && i->is_number())
                id = static_cast<long long>(i->number());
        if (reply)
            reply("{\"t\":\"reply\",\"id\":" + std::to_string(id) + ",\"ok\":true,\"result\":{\"text\":\"pong\"}}");
    }
    void take_events(std::vector<std::string>&) override {}
};

std::string quote(const std::string& s) {
    std::string out;
    msix::rt::json::quote(out, s);
    return out;
}

std::string utf8(const std::wstring& w) {
    if (w.empty())
        return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

using Microsoft::WRL::ComPtr;

int renderCheck(wchar_t** argv) {
    sixm::ui::GameUiConfig c;
    c.host = argv[2];
    c.container_prefix = L"sixm.test.pagesr";
    c.profileId = "render" + std::to_string(GetCurrentProcessId());
    c.blank_close_ms = 3000;
    c.say = [](const std::string& line) { std::cout << "{\"event\":\"ui\",\"text\":" << quote(line) << "}\n" << std::flush; };
    NoServer server;
    sixm::ui::GameUi ui(c, server);
    if (auto st = ui.prepare(); !st) {
        std::cout << "{\"event\":\"prepare_failed\",\"text\":" << quote(st.message()) << "}\n";
        return 1;
    }
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                 D3D11_SDK_VERSION, &device, nullptr, &ctx))) {
        std::cout << "{\"event\":\"no_device\"}\n";
        return 1;
    }
    const std::uint32_t w = 1280, h = 720;
    D3D11_TEXTURE2D_DESC td{};
    td.Width = w;
    td.Height = h;
    td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target, staging;
    ComPtr<ID3D11RenderTargetView> rtv;
    device->CreateTexture2D(&td, nullptr, &target);
    device->CreateRenderTargetView(target.Get(), nullptr, &rtv);
    td.BindFlags = 0;
    td.Usage = D3D11_USAGE_STAGING;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    device->CreateTexture2D(&td, nullptr, &staging);

    // The overlay's order: device, start, then (later) the server's pages.
    ui.device_created(device.Get());
    ui.start(msix::rt::ui::adapter_luid(device.Get()), w, h, 1.f);
    auto frame = [&] {
        ui.pump();
        const float clear[4] = {0, 0, 0, 0};
        ctx->ClearRenderTargetView(rtv.Get(), clear);
        ui.render(ctx.Get(), rtv.Get(), w, h);
        ctx->Flush();
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    };
    for (int i = 0; i < 60; ++i)
        frame();
    const std::string id = utf8(argv[3]);
    ui.set_server_pages({{id, utf8(argv[4]), utf8(argv[5]), std::filesystem::path(argv[6])}});
    if (!ui.resource(id)) {
        std::cout << "{\"event\":\"render\",\"step\":\"page refused\"}\n";
        ui.release();
        return 1;
    }
    auto& d = ui.domain_of(id);
    const auto box = ui.layout_for(id).bounds;

    // 1. The page reaches the surface.
    ui.toggle(id);
    std::uint32_t pixel = 0;
    bool keyboard = false;
    bool loneCursor = false; // a pointer before the page's first picture
    for (int i = 0; i < 1200 && d.bridge->stats().frames_shown.load() == 0; ++i) {
        loneCursor = loneCursor || ui.cursor() != MSIX_UI_IPC_CURSOR_NONE;
        frame();
    }
    for (int i = 0; i < 30; ++i) // a few more frames: the page's own paint after the first one
        frame();
    keyboard = (ui.capture() & MSIX_RT_CAPTURE_KEYBOARD) != 0;
    ctx->CopyResource(staging.Get(), target.Get());
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) {
        const auto y = static_cast<std::uint32_t>(box.y + box.height / 2), x = static_cast<std::uint32_t>(box.x + 8);
        if (x < w && y < h)
            pixel = static_cast<const std::uint32_t*>(m.pData)[y * (m.RowPitch / 4) + x];
        ctx->Unmap(staging.Get(), 0);
    }
    const auto shown = d.bridge->stats().frames_shown.load();
    char hex[16];
    std::snprintf(hex, sizeof hex, "#%06x", pixel & 0xFFFFFF);
    const bool cursorAfter = ui.cursor() != MSIX_UI_IPC_CURSOR_NONE;
    const bool step1 = shown > 0 && (pixel >> 24) != 0 && !loneCursor && cursorAfter;
    std::cout << "{\"event\":\"render\",\"step\":\"page shown\",\"ok\":" << (step1 ? "true" : "false")
              << ",\"cursor_before_first_picture\":" << (loneCursor ? "true" : "false") << ",\"cursor_after\":" << (cursorAfter ? "true" : "false")
              << ",\"frames_shown\":" << shown << ",\"rings_accepted\":" << d.bridge->stats().rings_accepted.load()
              << ",\"box\":[" << box.x << ',' << box.y << ',' << box.width << ',' << box.height << "],\"pixel\":\"" << hex
              << "\",\"alpha\":" << (pixel >> 24) << ",\"keyboard_to_page\":" << (keyboard ? "true" : "false") << "}\n";

    // 1b. Input reaches the page (the overlay's path: GameUi::route_input with the events the overlay window
    //     makes of its messages). Tab then Enter, then a click on the page's button: each makes the page call its
    //     own resource's method, which the game forwards to the server. 0.2.40 drew the page and none of this
    //     arrived.
    auto send = [&](std::uint32_t kind, int x, int y, std::uint32_t vk = 0, std::uint32_t scan = 0, const char* text = nullptr) {
        msix_rt_input_event e{};
        e.struct_size = sizeof(e);
        e.kind = kind;
        e.x = x;
        e.y = y;
        if (kind == MSIX_RT_INPUT_MOUSE_DOWN || kind == MSIX_RT_INPUT_MOUSE_UP)
            e.button = MSIX_RT_BUTTON_LEFT;
        if (kind == MSIX_RT_INPUT_MOUSE_DOWN)
            e.modifiers = MSIX_RT_MOD_LEFT_BUTTON;
        e.virtual_key = vk;
        e.scan_code = scan;
        if (text)
            e.text = {text, std::strlen(text)};
        const bool used = ui.route_input(e);
        frame();
        return used;
    };
    auto waitCalls = [&](std::size_t n) {
        for (int i = 0; i < 600 && server.calls.size() < n; ++i)
            frame();
        return server.calls.size() >= n;
    };
    const std::size_t before = server.calls.size();
    bool keysRouted = send(MSIX_RT_INPUT_KEY_DOWN, 0, 0, VK_TAB, 0x0F);
    keysRouted = send(MSIX_RT_INPUT_TEXT, 0, 0, 0, 0, "\t") && keysRouted;
    keysRouted = send(MSIX_RT_INPUT_KEY_UP, 0, 0, VK_TAB, 0x0F) && keysRouted;
    keysRouted = send(MSIX_RT_INPUT_KEY_DOWN, 0, 0, VK_RETURN, 0x1C) && keysRouted;
    keysRouted = send(MSIX_RT_INPUT_TEXT, 0, 0, 0, 0, "\r") && keysRouted;
    keysRouted = send(MSIX_RT_INPUT_KEY_UP, 0, 0, VK_RETURN, 0x1C) && keysRouted;
    const bool byKey = waitCalls(before + 1);
    const int cx = box.x + box.width / 2, cy = box.y + box.height / 2;
    bool clickRouted = send(MSIX_RT_INPUT_MOUSE_MOVE, cx, cy);
    clickRouted = send(MSIX_RT_INPUT_MOUSE_DOWN, cx, cy) && clickRouted;
    clickRouted = send(MSIX_RT_INPUT_MOUSE_UP, cx, cy) && clickRouted;
    const bool byClick = waitCalls(before + 2);
    std::string methods;
    for (std::size_t i = before; i < server.calls.size(); ++i)
        methods += (methods.empty() ? "" : ",") + quote(server.calls[i]);
    const bool step1b = byKey && byClick;
    std::cout << "{\"event\":\"render\",\"step\":\"input\",\"ok\":" << (step1b ? "true" : "false") << ",\"keys_routed\":"
              << (keysRouted ? "true" : "false") << ",\"call_by_key\":" << (byKey ? "true" : "false") << ",\"click_routed\":"
              << (clickRouted ? "true" : "false") << ",\"call_by_click\":" << (byClick ? "true" : "false") << ",\"frames_shown\":" << d.bridge->stats().frames_shown.load() << ",\"input_sent\":" << d.bridge->stats().input_sent.load() << ",\"input_dropped\":" << d.bridge->stats().input_dropped.load() << ",\"calls\":["
              << methods << "]}\n"
              << std::flush;
    ui.toggle(id);
    for (int i = 0; i < 60 && ui.is_open(id); ++i)
        frame();

    // 2. A page that cannot be shown never keeps the keyboard.
    d.bridge->on_device_lost();
    ui.toggle(id);
    bool focused = false;
    for (int i = 0; i < 1200 && ui.stats().blank_closed == 0; ++i) {
        frame();
        focused = focused || (ui.capture() & MSIX_RT_CAPTURE_KEYBOARD) != 0;
    }
    for (int i = 0; i < 60 && ui.is_open(id); ++i)
        frame();
    const bool released = (ui.capture() & MSIX_RT_CAPTURE_KEYBOARD) == 0;
    const bool step2 = ui.stats().blank_closed == 1 && !ui.is_open(id) && released;
    std::cout << "{\"event\":\"render\",\"step\":\"blank page closed\",\"ok\":" << (step2 ? "true" : "false")
              << ",\"blank_closed\":" << ui.stats().blank_closed << ",\"had_keyboard\":" << (focused ? "true" : "false")
              << ",\"open\":" << (ui.is_open(id) ? "true" : "false") << ",\"keyboard_released\":" << (released ? "true" : "false")
              << "}\n";
    ui.stop();
    ui.release();
    return step1 && step1b && step2 ? 0 : 1;
}

int noLoadCheck(const std::filesystem::path& folder) {
    std::filesystem::create_directories(folder / "host" / "ui");
    std::filesystem::create_directories(folder / "pages" / "still");
    std::ofstream(folder / "host" / "msix_cef_ui_host.exe") << "not a program";
    std::ofstream(folder / "pages" / "still" / "manifest.json")
        << R"({"id":"still","version":"1.0.0","title":"Still","entry":"index.html","permissions":[]})";
    std::ofstream(folder / "pages" / "still" / "index.html") << "<!doctype html><title>still</title>";
    sixm::ui::GameUiConfig c;
    c.host = folder / "host" / "msix_cef_ui_host.exe";
    c.container_prefix = L"sixm.test.pagesn";
    c.profileId = "noload" + std::to_string(GetCurrentProcessId());
    c.load_close_ms = 600;
    std::string said;
    c.say = [&](const std::string& line) { said += line + "\n"; };
    NoServer server;
    sixm::ui::GameUi ui(c, server);
    if (auto st = ui.prepare(); !st) {
        std::cout << "prepare: " << st.message() << "\n";
        return 1;
    }
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                 &device, nullptr, &ctx)))
        return 1;
    ui.device_created(device.Get());
    ui.start(msix::rt::ui::adapter_luid(device.Get()), 1280, 720, 1.f);
    ui.set_server_pages({{"still", "online.still", "0", folder / "pages"}});
    const auto t0 = std::chrono::steady_clock::now();
    const auto ms = [&] { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count(); };
    const bool opened = ui.toggle("still") && ui.menu_open();
    while (ui.menu_open() && ms() < 5000) {
        ui.pump();
        ui.render(ctx.Get(), nullptr, 1280, 720);
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
    const auto took = ms();
    const bool closed = !ui.menu_open();
    const bool again = ui.toggle("still"); // the start is tried once more
    const auto first = said.find("start failed"), second = said.rfind("start failed");
    const bool ok = opened && closed && again && first != second && took >= 600 && ui.stats().blank_closed == 1 &&
                    said.find("closed still: its page did not load") != std::string::npos;
    ui.stop();
    ui.release();
    std::cout << said << (ok ? "passed" : "FAILED") << " no-load: open " << took << " ms\n";
    return ok ? 0 : 1;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc == 7 && std::wstring(argv[1]) == L"--render")
        return renderCheck(argv);
    if (argc == 3 && std::wstring(argv[1]) == L"--no-load")
        return noLoadCheck(argv[2]);
    if (argc < 2 || (argc - 2) % 4 != 0) {
        std::cerr << "usage: sixm-ui-pages-check <msix_cef_ui_host.exe> [<id> <resource> <digest> <root>]...\n";
        return 2;
    }
    sixm::ui::GameUiConfig c;
    c.host = argv[1];
    c.container_prefix = L"sixm.test.pages";
    c.profileId = "check" + std::to_string(GetCurrentProcessId());
    c.say = [](const std::string& line) { std::cout << "{\"event\":\"ui\",\"text\":" << quote(line) << "}\n"; };
    NoServer server;
    sixm::ui::GameUi ui(c, server);
    if (auto st = ui.prepare(); !st) {
        std::cout << "{\"event\":\"prepare_failed\",\"text\":" << quote(st.message()) << "}\n";
        return 1;
    }
    std::vector<sixm::ui::ServerPage> pages;
    for (int i = 2; i + 3 < argc; i += 4)
        pages.push_back({utf8(argv[i]), utf8(argv[i + 1]), utf8(argv[i + 2]), std::filesystem::path(argv[i + 3])});
    ui.set_server_pages(pages);
    // The installed first-party resources stay as they were: never disabled, moved or replaced by a page.
    for (const auto& r : ui.resources()) {
        if (r.server_resource.empty())
            continue;
        auto& d = ui.domain_of(r.id);
        const std::string own = r.server_resource + ".ping";
        std::cout << "{\"event\":\"page\",\"id\":" << quote(r.id) << ",\"resource\":" << quote(r.server_resource)
                  << ",\"domain\":" << quote(d.name) << ",\"container\":" << quote(utf8(d.container))
                  << ",\"args\":" << quote(utf8(ui.host_arguments(d))) << ",\"hotkey\":" << r.placement.hotkey
                  << ",\"enabled\":" << (ui.enabled(r.id) ? "true" : "false")
                  << ",\"own_call\":" << (ui.call_permitted(r.id, own) ? "true" : "false")
                  << ",\"other_call\":" << (ui.call_permitted(r.id, "bank.summary") ? "true" : "false")
                  << ",\"script_call\":" << (ui.call_permitted(r.id, own, true) ? "true" : "false") << "}\n";
    }
    // With a server profile that enables only freeroam's HUD, the server's pages stay enabled.
    ui.set_enabled(std::set<std::string>{"hud"});
    for (const auto& page : ui.resources()) {
        if (page.server_resource.empty()) continue;
        const auto withHud = page.placement.hotkey;
        ui.set_enabled(std::set<std::string>{});
        const auto withoutHud = page.placement.hotkey;
        ui.set_enabled(std::set<std::string>{"hud"});
        std::cout << "{\"event\":\"binding\",\"id\":" << quote(page.id)
                  << ",\"withHud\":" << withHud << ",\"withoutHud\":" << withoutHud
                  << ",\"restored\":" << page.placement.hotkey << "}\n";
    }
    for (const auto& p : ui.server_pages())
        std::cout << "{\"event\":\"menu\",\"id\":" << quote(p.id) << ",\"listed\":" << (p.listed ? "true" : "false") << "}\n";
    std::cout << "{\"event\":\"controller\",\"opens\":" << quote(ui.first_server_page()) << "}\n";
    std::size_t still = 0;
    for (const auto& r : ui.resources())
        still += !r.server_resource.empty() && ui.enabled(r.id);
    const auto st = ui.stats();
    std::cout << "{\"event\":\"summary\",\"added\":" << st.server_pages_added << ",\"refused\":" << st.server_pages_refused
              << ",\"enabled_under_profile\":" << still << ",\"domains\":" << ui.domain_count() << "}\n";
    const auto before = ui.domain_count();
    ui.set_server_pages({});
    std::cout << "{\"event\":\"removed\",\"removed\":" << ui.stats().server_pages_removed << ",\"domains_before\":" << before
              << ",\"domains\":" << ui.domain_count() << "}\n";
    ui.release();
    return 0;
}
