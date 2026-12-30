// SixM Menu preview: the whole F8 menu (SixMMenu.asi's own sources) without the game and without a window. ViceHook is a
// stand-in that answers every native with zero and records the draw list; the pictures are painted the way ViceHook's
// overlay paints them (overlay.cpp paint(): Direct2D, DirectWrite "Segoe UI" SemiBold at size x window height).
//
//   menu-preview <work dir> --out <dir> [--sizes 1280x720,...] [--widths 0.20,0.25,0.34] [--only <scene>] [--language de-DE] [--background <image>]
//   menu-preview <work dir> --check     every text of every scene sits in the middle of its box: the space above and
//                                       below its capitals differs by one pixel at most, at every size and menu width
//
// The menu reads its data (locales, themes, lists) from <work dir>/SixMMenu, copied there from the fork's data folder
// (--data <dir>), and writes its settings there. Nothing here touches the game, the network or SixM's own folders.
#include "kerosene.h"
#include "menu_bridge.hpp"

#undef GetForegroundWindow
#undef GetWindowThreadProcessId
#undef GetClientRect
#undef GetModuleFileNameW
#undef GetAsyncKeyState
#undef LoadLibraryW
#undef CreateFileW
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <set>
#include <string>
#include <vector>

BOOL APIENTRY DllMain(HMODULE, DWORD, LPVOID);  // main.cpp: registers the menu's two scripts

namespace fs = std::filesystem;

// ---- the stand-ins -------------------------------------------------------------------------------------------------
namespace menu_preview {
int g_w = 1920, g_h = 1080;
std::wstring g_module;
HWND WINAPI foreground() { return reinterpret_cast<HWND>(std::uintptr_t(0x51)); }  // never given to Windows
DWORD WINAPI windowProcess(HWND, LPDWORD pid) {
    if (pid) *pid = GetCurrentProcessId();
    return 1;
}
BOOL WINAPI clientRect(HWND, LPRECT r) {
    *r = {0, 0, g_w, g_h};
    return TRUE;
}
DWORD WINAPI modulePath(HMODULE, LPWSTR out, DWORD size) {
    wcsncpy_s(out, size, g_module.c_str(), _TRUNCATE);
    return DWORD(wcslen(out));
}
SHORT WINAPI noKey(int) { return 0; }
HMODULE WINAPI noLibrary(LPCWSTR) { return nullptr; }
HANDLE WINAPI openFile(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD how, DWORD flags, HANDLE like) {
    if (!wcsncmp(path, L"\\\\?\\", 4) || !wcsncmp(path, L"\\\\.\\", 4)) {  // a pad
        SetLastError(ERROR_ACCESS_DENIED);
        return INVALID_HANDLE_VALUE;
    }
    return ::CreateFileW(path, access, share, sa, how, flags, like);
}
}  // namespace menu_preview

namespace {
enum Kind { rect_, text_, image_ };
struct Item {
    Kind kind;
    float x, y, w, h;  // text: h is the size
    std::uint32_t rgba;
    int align;  // text: alignment; image: texture id
    std::wstring str;
    bool operator==(const Item &o) const {
        return kind == o.kind && x == o.x && y == o.y && w == o.w && h == o.h && rgba == o.rgba && align == o.align && str == o.str;
    }
};
std::vector<Item> g_items;
std::vector<std::wstring> g_textures;
std::vector<std::pair<HMODULE, void (*)()>> g_scripts;
KeyboardHandler g_keys = nullptr;
void *g_uiFiber = nullptr, *g_jobFiber = nullptr;
std::function<void()> g_frame;  // after each frame of the menu
bool g_verbose = false;

std::wstring wide(const char *s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    std::wstring out(n > 0 ? std::size_t(n) : 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, out.data(), n);
    out.pop_back();
    return out;
}
}  // namespace

extern "C" {
void scriptRegister(HMODULE m, void (*fn)()) { g_scripts.push_back({m, fn}); }
void scriptUnregister(HMODULE) {}
void scriptWait(DWORD) {
    if (GetCurrentFiber() == g_jobFiber) {
        SwitchToFiber(g_uiFiber);
        return;
    }
    SwitchToFiber(g_jobFiber);
    g_frame();
    g_items.clear();
}
void nativeInit(uint64_t) {}
void nativePush64(uint64_t) {}
uint64_t *nativeCall() {
    static uint64_t cells[16];
    std::memset(cells, 0, sizeof cells);
    return cells;
}
VHCallStatus nativeLastCallStatus() { return VHCallStatus::Returned; }
BOOL nativeExists(uint64_t) { return TRUE; }
void keyboardHandlerRegister(KeyboardHandler h) { g_keys = h; }
void keyboardHandlerUnregister(KeyboardHandler) {}
void blockGameInput(uint32_t) {}
void drawRect(float x, float y, float w, float h, uint32_t rgba) {
    if (rgba & 0xFF) g_items.push_back({rect_, x, y, w, h, rgba, 0, {}});
}
void drawText(const char *s, float x, float y, float size, uint32_t rgba, int align) {
    if (s && *s && (rgba & 0xFF)) g_items.push_back({text_, x, y, 0, size, rgba, align, wide(s)});
}
int createTexture(const char *path) {
    const std::wstring p = wide(path);
    if (!fs::exists(p)) return -1;
    g_textures.push_back(p);
    return int(g_textures.size()) - 1;
}
void drawImage(int t, float x, float y, float w, float h, float opacity) {
    const auto a = std::uint32_t(std::clamp(opacity, 0.f, 1.f) * 255.f + 0.5f);
    if (t >= 0 && a) g_items.push_back({image_, x, y, w, h, a, t, {}});
}
void showNotification(const char *s) { if (g_verbose) std::printf("notification: %s\n", s); }
BOOL spawnObject(uint64_t, Vector3, Object *) { return FALSE; }
BOOL spawnVehicle(uint64_t, Vector3, float, Vehicle *) { return FALSE; }
BOOL spawnPed(uint64_t, Vector3, float, Ped *) { return FALSE; }
uint32_t getGameVersion() { return KEROSENE_GAME_BUILD; }
uint32_t getHookVersion() { return 0x000306; }
void logLine(const char *s) { if (g_verbose) std::printf("%s\n", s); }
void *getGameBase() { return nullptr; }
}

namespace {
using namespace sixm;

template <class T> struct Com {
    T *p{};
    ~Com() { if (p) p->Release(); }
    T **operator&() { return &p; }
    T *operator->() const { return p; }
    operator T *() const { return p; }
};
[[noreturn]] void fail(const std::string &what) {
    std::fprintf(stderr, "menu-preview: %s\n", what.c_str());
    std::fflush(nullptr);
    ExitProcess(1);
}
void must(HRESULT hr, const char *what) {
    if (FAILED(hr)) fail(std::string(what) + " failed");
}

struct Gfx {
    Com<ID2D1Factory> d2d;
    Com<IDWriteFactory> dw;
    Com<IWICImagingFactory> wic;
    Gfx() {
        must(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "COM");
        must(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d.p), "Direct2D");
        must(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown **>(&dw.p)), "DirectWrite");
        must(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic.p)), "WIC");
    }
    ID2D1Bitmap *load(ID2D1RenderTarget *rt, const std::wstring &path) {
        Com<IWICBitmapDecoder> dec;
        Com<IWICBitmapFrameDecode> frame;
        Com<IWICFormatConverter> conv;
        ID2D1Bitmap *bmp{};
        if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &dec)) ||
            FAILED(dec->GetFrame(0, &frame)) || FAILED(wic->CreateFormatConverter(&conv)) ||
            FAILED(conv->Initialize(frame, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) ||
            FAILED(rt->CreateBitmapFromWicBitmap(conv, nullptr, &bmp)))
            return nullptr;
        return bmp;
    }
    void drawText(ID2D1RenderTarget *rt, ID2D1Brush *brush, const Item &it, const std::wstring &str, float W, float H, float ox = 0, float oy = 0) {
        Com<IDWriteTextFormat> fmt;
        const float px = std::max(6.f, it.h * H);
        must(dw->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                  px, L"en-us", &fmt), "text format");
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        fmt->SetTextAlignment(it.align == 1 ? DWRITE_TEXT_ALIGNMENT_CENTER : it.align == 2 ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
        const float x = it.x * W - ox, y = it.y * H - oy;
        const auto box = it.align == 1 ? D2D1::RectF(x - W, y, x + W, y + px * 2) : it.align == 2 ? D2D1::RectF(x - W, y, x, y + px * 2)
                                                                                  : D2D1::RectF(x, y, x + W, y + px * 2);
        rt->DrawText(str.c_str(), UINT32(str.size()), fmt, box, brush);
    }
    /// Where the text ends, in pixels: its width with the font's own advances.
    float width(const Item &it, float H) {
        Com<IDWriteTextFormat> fmt;
        Com<IDWriteTextLayout> layout;
        must(dw->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                  std::max(6.f, it.h * H), L"en-us", &fmt), "text format");
        must(dw->CreateTextLayout(it.str.c_str(), UINT32(it.str.size()), fmt, 1e5f, 1e4f, &layout), "text layout");
        DWRITE_TEXT_METRICS m{};
        layout->GetMetrics(&m);
        return m.widthIncludingTrailingWhitespace;
    }
    Com<ID2D1RenderTarget> &target(Com<IWICBitmap> &bmp, Com<ID2D1RenderTarget> &rt, int w, int h) {
        must(wic->CreateBitmap(UINT(w), UINT(h), GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bmp), "bitmap");
        must(d2d->CreateWicBitmapRenderTarget(bmp, D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                 D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96), &rt), "render target");
        rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        return rt;
    }
};

struct Crop { int x, y, w, h; };

void savePng(Gfx &g, IWICBitmapSource *src, const Crop &c, const fs::path &out) {
    Com<IWICBitmapClipper> clip;
    must(g.wic->CreateBitmapClipper(&clip), "clipper");
    WICRect r{c.x, c.y, c.w, c.h};
    must(clip->Initialize(src, &r), "crop");
    Com<IWICStream> stream;
    Com<IWICBitmapEncoder> enc;
    Com<IWICBitmapFrameEncode> frame;
    must(g.wic->CreateStream(&stream), "stream");
    must(stream->InitializeFromFilename(out.wstring().c_str(), GENERIC_WRITE), "output file");
    must(g.wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc), "encoder");
    must(enc->Initialize(stream, WICBitmapEncoderNoCache), "encoder");
    must(enc->CreateNewFrame(&frame, nullptr), "frame");
    must(frame->Initialize(nullptr), "frame");
    must(frame->SetSize(UINT(c.w), UINT(c.h)), "frame size");
    WICPixelFormatGUID f = GUID_WICPixelFormat32bppBGRA;
    must(frame->SetPixelFormat(&f), "pixel format");
    must(frame->WriteSource(clip, nullptr), "pixels");
    must(frame->Commit(), "frame");
    must(enc->Commit(), "encoder");
}

void paint(Gfx &g, const std::vector<Item> &items, int w, int h, const std::wstring &background, bool whole, const fs::path &out) {
    Com<IWICBitmap> bmp;
    Com<ID2D1RenderTarget> rt;
    g.target(bmp, rt, w, h);
    const float W = float(w), H = float(h);
    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0.20f, 0.23f, 0.27f, 1));
    if (!background.empty()) {
        Com<ID2D1Bitmap> bg;
        bg.p = g.load(rt, background);
        if (bg) rt->DrawBitmap(bg, D2D1::RectF(0, 0, W, H), 1, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }
    Com<ID2D1SolidColorBrush> brush;
    must(rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &brush), "brush");
    std::vector<ID2D1Bitmap *> images(g_textures.size(), nullptr);
    float x0 = W, y0 = H, x1 = 0, y1 = 0;
    for (const auto &it : items) {
        if (it.kind != text_) {
            x0 = std::min(x0, it.x * W), y0 = std::min(y0, it.y * H);
            x1 = std::max(x1, (it.x + it.w) * W), y1 = std::max(y1, (it.y + it.h) * H);
        }
        if (it.kind == image_) {
            auto &b = images[std::size_t(it.align)];
            if (!b) b = g.load(rt, g_textures[std::size_t(it.align)]);
            if (b) rt->DrawBitmap(b, D2D1::RectF(it.x * W, it.y * H, (it.x + it.w) * W, (it.y + it.h) * H), float(it.rgba & 0xFF) / 255.f,
                                  D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            continue;
        }
        brush->SetColor(D2D1::ColorF(float(it.rgba >> 24) / 255.f, float((it.rgba >> 16) & 0xFF) / 255.f, float((it.rgba >> 8) & 0xFF) / 255.f,
                                     float(it.rgba & 0xFF) / 255.f));
        if (it.kind == rect_) rt->FillRectangle(D2D1::RectF(it.x * W, it.y * H, (it.x + it.w) * W, (it.y + it.h) * H), brush);
        else g.drawText(rt, brush, it, it.str, W, H);
    }
    for (auto *b : images)
        if (b) b->Release();
    must(rt->EndDraw(), "drawing");
    Crop c{0, 0, w, h};
    if (!whole && x1 > x0) {
        const int m = std::max(8, h / 90);
        c.x = std::max(0, int(x0) - m), c.y = std::max(0, int(y0) - m);
        c.w = std::min(w, int(x1) + m) - c.x, c.h = std::min(h, int(y1) + m) - c.y;
    }
    savePng(g, bmp, c, out);
}

// The rows of pixels a capital H fills when drawn where `it` is: top (first) and bottom (one past the last).
bool capitals(Gfx &g, const Item &it, int w, int h, int &top, int &bottom) {
    const float H = float(h), size = std::max(6.f, it.h * H);
    const int bh = int(size * 2.f) + 8, bw = int(size * 2.f) + 8;
    const int ox = int(it.x * float(w)) - bw / 2, oy = int(std::floor(it.y * H)) - 4;
    Com<IWICBitmap> bmp;
    Com<ID2D1RenderTarget> rt;
    g.target(bmp, rt, bw, bh);
    Com<ID2D1SolidColorBrush> brush;
    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0, 0, 0, 0));
    must(rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &brush), "brush");
    Item one = it;
    one.align = 1;
    g.drawText(rt, brush, one, L"H", float(w), H, float(ox), float(oy));
    must(rt->EndDraw(), "drawing");
    std::vector<BYTE> px(std::size_t(bw * bh * 4));
    must(bmp->CopyPixels(nullptr, UINT(bw * 4), UINT(px.size()), px.data()), "pixels");
    std::vector<int> ink(std::size_t(bh), 0);
    int most = 0;
    for (int y = 0; y < bh; ++y) {
        for (int x = 0; x < bw; ++x) ink[std::size_t(y)] = std::max(ink[std::size_t(y)], int(px[std::size_t((y * bw + x) * 4 + 3)]));
        most = std::max(most, ink[std::size_t(y)]);
    }
    top = -1;
    for (int y = 0; y < bh; ++y)
        if (ink[std::size_t(y)] * 2 > most) {
            if (top < 0) top = y + oy;
            bottom = y + oy + 1;
        }
    return top >= 0;
}

// ---- the server, as the network client's records tell it to the menu ---------------------------------------------------
struct Client {
    larp::RecordChannel<larp::MenuResult> results;
    larp::RecordChannel<larp::MenuPlayers> players;
    larp::RecordChannel<larp::MenuPolicy> policy;
    larp::RecordChannel<larp::MenuPages> pages;
    larp::RecordChannel<larp::MenuRequest> requests;
    larp::MenuResult r{};
    larp::MenuPlayers p{};
    larp::MenuPolicy pol{};
    larp::MenuPages pg{};
    larp::RecordChannel<larp::MenuHeroes> heroes;
    larp::MenuHeroes h{};
    std::uint64_t written = 0;

    void start() {
        const DWORD pid = GetCurrentProcessId();
        if (!results.open(pid, true) || !players.open(pid, true) || !policy.open(pid, true) || !pages.open(pid, true) || !heroes.open(pid, true) || !requests.open(pid, true))
            fail("the menu's records could not be made");
        r.pid = p.pid = pol.pid = pg.pid = h.pid = pid;
        r.connection = p.connection = pol.connection = pg.connection = h.connection = 7;
        const struct { const char *name; int ping, voice; bool me; } rows[] = {
            {"Alex", 31, 2, true}, {"WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW", 1240, 3, false}, {"xX_The_Longest_Player_Name_In_Vice_City_Xx", 88, 1, false},
            {"\xC3\x89lodie \xC3\x9Cnal", 45, 2, false}, {"\xE3\x82\xB5\xE3\x82\xAF\xE3\x83\xA9", 210, 0, false}, {"j", -1, 0, false}, {"gypsum_jaguar", 12, 1, false}};
        for (const auto &row : rows) {
            auto &q = p.rows[p.count++];
            larp::menuCopyText(q.name, sizeof q.name, row.name);
            larp::menuCopyText(q.session, sizeof q.session, std::to_string(100 + p.count).c_str());
            q.pingMs = row.ping, q.voice = std::uint8_t(row.voice), q.me = row.me, q.located = 1;
        }
        p.players = int(p.count), p.capacity = 32, p.myPingMs = 31;
        larp::menuCopyText(p.server, sizeof p.server, "Vice City Late Night Roleplay | Whitelist | English and French");
        larp::menuCopyText(p.profile, sizeof p.profile, "online");
        larp::menuCopyText(p.release, sizeof p.release, "0.2.46.1");
        const struct { const char *id, *title; int key; } list[] = {{"shop", "Store", VK_F2}, {"a", "The Very Long Name of a Page That a Server Sent", VK_F3}, {"b", "City", 0}, {"heroes", "Heroes", 0}};
        for (const auto &row : list) {
            auto &q = pg.rows[pg.count++];
            larp::menuCopyText(q.id, sizeof q.id, row.id);
            larp::menuCopyText(q.title, sizeof q.title, row.title);
            q.key = std::uint32_t(row.key);
        }
        const struct { const char *id, *name, *note; bool mine; } people[] = {
            {"paragon", "Paragon", "Flight, strength and heat vision", false}, {"skyward", "Skyward", "The fastest in the air", false},
            {"titan", "Titan", "Strength and the highest jump", false}, {"emberline", "Emberline", "Flight and heat vision", false},
            {"drdoom", "Dr Doom", "Lightning, a ward, a cage of light, gates, storms", true}};
        for (const auto &row : people) {
            auto &q = h.rows[h.count++];
            larp::menuCopyText(q.id, sizeof q.id, row.id);
            larp::menuCopyText(q.name, sizeof q.name, row.name);
            larp::menuCopyText(q.note, sizeof q.note, row.note);
            q.mine = row.mine;
        }
        h.on = 1;
        pol.serial = 1;
        pol.features = ~0u & ~((1u << 1) | (1u << 3));  // vehicle_spawn and god_mode are off: LOCKED rows
        larp::menuCopyText(pol.mode, sizeof pol.mode, "everyone");
    }
    void write() {
        const std::uint64_t now = GetTickCount64();
        if (now - written < 250) return;
        written = now;
        r.stamp = p.stamp = p.listedAt = pol.stamp = pg.stamp = h.stamp = h.listedAt = now;
        results.transfer(r, true), players.transfer(p, true), policy.transfer(pol, true), pages.transfer(pg, true), heroes.transfer(h, true);
    }
} g_client;

// ---- the scenes ----------------------------------------------------------------------------------------------------
int pageNamed(const std::string &title, int nth = 0) {
    for (int i = 0; i < ui::menuCount(); ++i)
        if (ui::get(i).title == title && nth-- == 0) return i;
    fail("the menu has no page called " + title);
}
void press(int vk, int times = 1) {
    for (int i = 0; i < times; ++i) {
        g_keys(DWORD(vk), 1, 0, FALSE, FALSE, FALSE, FALSE);
        g_keys(DWORD(vk), 1, 0, FALSE, FALSE, TRUE, TRUE);
    }
}
bool t_on = true, t_off = false;
int t_int = 7, t_min = 0, t_max = 100, t_list = 0, t_long = 1, t_tab = 1;
float t_real = 1.25f;
int g_rowsPage = -1, g_tabsPage = -1, g_emptyPage = -1, g_shortPage = -1;
void buildPages() {
    g_shortPage = ui::create("A Page Whose Title Is Far Too Long for the Bar It Is Written In");
    ui::get(g_shortPage).action("One Row", "One line.", [] {});
    g_emptyPage = ui::create("Saved Vehicles Example");
    g_rowsPage = ui::create("Every Row");
    ui::get(g_rowsPage)
        .action("Action", "A plain row.", [] {})
        .toggle("Toggle On", &t_on, "On.")
        .toggle("Toggle Off", &t_off, "Off.")
        .integer("Number", &t_int, 0, 10, 1, "%d", "A number.")
        .integer("Number at Its End", &t_max, 0, 100, 1, "%d%%", "A number.")
        .real("Speed", &t_real, 0.f, 5.f, 0.05f, "%.2fx", "A number.")
        .list("List", &t_list, {"Automatic", "Other"}, "A list.")
        .list("List With a Long Choice", &t_long, {"a", "Ocean Drive Sunset With Palms"}, "A list.")
        .link("Page", g_shortPage, "Opens a page.")
        .link("Page With a Value", g_shortPage, "Opens a page.").val([] { return std::string("Connected"); })
        .link("A Link Whose Name Is Long Enough to Meet Its Value", g_shortPage, "Opens a page.").val([] { return std::string("Vice City Late Night Roleplay | Whitelist | English"); })
        .action("Action With a Long Value", "Long.", [] {}).val([] { return std::string("Vice City Late Night Roleplay | Whitelist | English"); })
        .info("Ping", "Info.", [] { return std::string("31 ms"); })
        .info("Server", "Info.", [] { return std::string("Vice City Late Night Roleplay | Whitelist | English"); })
        .action("Not Here", "N/A.", [] {}).na()
        .action("A Row With a Long Name That Is Not Available Here", "N/A.", [] {}).na()
        .toggle("Experimental", &t_off, "EXP.").exp()
        .action("New Row", "New.", [] {}).markNew("0.12.0")
        .toggle("New Toggle With a Long Name", &t_on, "New.").markNew("0.12.0")
        .action("gypsum jaguar (descenders)", "No capitals.", [] {});
    g_tabsPage = ui::create("Edit Appearance Example");
    auto &tabs = ui::get(g_tabsPage);
    tabs.tabs = {"Body", "Face", "Hair", "Clothes", "Tattoos"};
    tabs.tabActive = [] { return t_tab; };
    tabs.tabHintLeft = "Q", tabs.tabHintRight = "E";
    tabs.integer("Fat", &t_int, 0, 10, 1, "%d", "A tab.").action("Save", "Saves.", [] {});
}
struct Scene {
    const char *name;
    std::function<void()> open;
    int down = 0;               // rows below the first to select
    bool notices = false;       // messages over the game: the whole screen, at one menu width
};
void toPage(int id) {
    if (!ui::isOpen()) ui::open();
    for (int guard = 0; guard < 32 && ui::currentMenu() > 0; ++guard) ui::pop();
    if (id > 0) ui::push(id);
}
std::vector<Scene> scenes() {
    const auto page = [](const char *t, int nth = 0) { return [=] { toPage(pageNamed(t, nth)); }; };
    return {
        {"main-end", [] { toPage(0); }, 13},  // the first page keeps its row: from the last one, one further is the first
        {"main", [] { toPage(0); }, 1},
        {"online", page("Online")},
        {"players", page("Players"), 2},
        {"server-info", page("Server Info")},
        {"server-pages", page("Server Pages"), 1},
        {"heroes", page("Heroes"), 5},
        {"character", page("Character")},
        {"races", page("Races")},
        {"missions", page("Missions")},
        {"controls", page("Controls", ui::get(pageNamed("Controls")).image == "controls" ? 0 : 1), 2},
        {"voice", page("Voice"), 2},
        {"emotes", page("Emotes & Name Tags"), 3},
        {"player", [] { toPage(pageNamed("Player", ui::get(pageNamed("Player")).image == "players" ? 1 : 0)); }, 1},
        {"weapons", page("Weapons")},
        {"spawner", page("Spawner"), 1},
        {"settings", page("Settings"), 1},
        {"rows-top", [] { toPage(g_rowsPage); }, 0},
        {"rows-toggle", [] { toPage(g_rowsPage); }, 1},
        {"rows-number", [] { toPage(g_rowsPage); }, 4},
        {"rows-list", [] { toPage(g_rowsPage); }, 7},
        {"rows-link", [] { toPage(g_rowsPage); }, 10},
        {"rows-locked", [] { toPage(g_rowsPage); }, 14},
        {"rows-new", [] { toPage(g_rowsPage); }, 18},
        {"rows-end", [] { toPage(g_rowsPage); }, 19},
        {"tabs", [] { toPage(g_tabsPage); }},
        {"empty", [] { toPage(g_emptyPage); }},
        {"long-title", [] { toPage(g_shortPage); }},
        {"typing", [] { toPage(g_shortPage); ui::textInput("Name for this outfit", "Ocean Drive, night, white suit and a very long name after it", [](const std::string &) {}); }},
        {"notices", [] {
             toPage(0), ui::close();
             util::toast("Saved");
             util::toast("Vehicle spawned: Banshee");
             util::toast("The server does not let you spawn a vehicle this close to another player's home, so go a little further along the street first");
         }, 0, true},
    };
}

// ---- the check -----------------------------------------------------------------------------------------------------
// The box a text belongs to: the lowest of the boxes under it that hold it (its line of capitals inside, its anchor
// between the sides), down to the first one that hides what is below. Lines, bars and switches do not hold a text.
constexpr std::uint32_t kBar = 0xFF3E9AA8;  // the SixM theme's selection bar (ui.cpp drawMenu)
int g_checked = 0, g_faults = 0, g_worst = 0;
std::set<std::string> g_seen;
void check(Gfx &g, const std::vector<Item> &items, const std::string &scene, int w, int h, float width) {
    const auto px = [](float v) { return int(std::lround(v)); };
    for (std::size_t i = 0; i < items.size(); ++i) {
        const Item &t = items[i];
        if (t.kind != text_ || (t.rgba >> 8) == 0) continue;  // a black text is the shadow of the next one
        int top = 0, bottom = 0;
        if (!capitals(g, t, w, h, top, bottom)) continue;
        const Item *box = nullptr;
        for (std::size_t k = i; k-- > 0;) {
            const Item &r = items[k];
            if (r.kind != rect_) continue;
            const float slack = 1.5f / float(w);
            if (t.x < r.x - slack || t.x > r.x + r.w + slack || px(r.y * float(h)) > top || px((r.y + r.h) * float(h)) < bottom) continue;
            if (!box || r.h < box->h - 0.2f / float(h)) box = &r;
            if ((r.rgba & 0xFF) >= 0xE0) break;
        }
        if (!box || t.h > 0.04f) continue;  // the banner's wordmark is placed by eye
        int bt = px(box->y * float(h)), bb = px((box->y + box->h) * float(h));
        // A row without a stripe lies on the list itself: its band is the selection bar's, moved by whole rows.
        if (float(bb - bt) > t.h * float(h) * 2.6f) {
            const Item *bar = nullptr;
            for (std::size_t k = 0; k < i && !bar; ++k)
                if (items[k].kind == rect_ && items[k].rgba == kBar && items[k].x == box->x && items[k].w == box->w && items[k].y >= box->y - 1e-4f &&
                    items[k].y < box->y + box->h)
                    bar = &items[k];
            if (!bar) continue;  // the description, the footer and the banner hold several lines
            const int rowH = px(bar->h * float(h)), first = px(bar->y * float(h));
            if ((bb - bt) % rowH) {
                ++g_faults;
                std::printf("%s %dx%d: the list is %d px high, its rows %d px\n", scene.c_str(), w, h, bb - bt, rowH);
                continue;
            }
            const int middle = (top + bottom) / 2;
            bt = first + int(std::floor(float(middle - first) / float(rowH))) * rowH, bb = bt + rowH;
        }
        const int above = top - bt, below = bb - bottom, off = std::abs(above - below);
        ++g_checked;
        g_worst = std::max(g_worst, off);
        // every text ends inside the menu's sides too, with the font's own widths
        const float tw = g.width(t, float(h)), left = t.x * float(w) - (t.align == 2 ? tw : t.align == 1 ? tw / 2.f : 0.f);
        const bool over = left < box->x * float(w) - 1.f || left + tw > (box->x + box->w) * float(w) + 1.f;
        if (over) {
            ++g_faults;
            std::printf("%s %dx%d width %.2f: \"%s\" runs over its box by %.0f px\n", scene.c_str(), w, h, width, util::toUtf8(t.str).c_str(),
                        std::max(box->x * float(w) - left, left + tw - (box->x + box->w) * float(w)));
        }
        if (off > 1) {
            ++g_faults;
            const std::string label = util::toUtf8(t.str);
            char line[256];
            std::snprintf(line, sizeof line, "%s %dx%d width %.2f: \"%.40s\" has %d px above and %d px below its capitals (box %d px)",
                          scene.c_str(), w, h, width, label.c_str(), above, below, bb - bt);
            if (g_seen.insert(line).second && g_seen.size() <= 60) std::printf("%s\n", line);
        }
    }
}

std::vector<std::string> split(const std::string &s) {
    std::vector<std::string> out(1);
    for (const char c : s)
        if (c == ',') out.emplace_back();
        else out.back() += c;
    return out;
}
}  // namespace

int wmain(int argc, wchar_t **argv) {
    std::wstring work, data, background;
    fs::path out;
    std::string only, language;
    bool checking = false;
    std::vector<std::string> sizes = {"1280x720", "1920x1080", "2560x1440", "3840x2160"}, widths = {"0.20", "0.25", "0.34"};
    for (int i = 1; i < argc; ++i) {
        const std::wstring a = argv[i];
        const auto next = [&] { return i + 1 < argc ? std::wstring(argv[++i]) : std::wstring(); };
        const auto narrow = [](const std::wstring &s) { return fs::path(s).string(); };
        if (a == L"--out") out = next();
        else if (a == L"--data") data = next();
        else if (a == L"--background") background = next();
        else if (a == L"--sizes") sizes = split(narrow(next()));
        else if (a == L"--widths") widths = split(narrow(next()));
        else if (a == L"--only") only = narrow(next());
        else if (a == L"--language") language = narrow(next());
        else if (a == L"--check") checking = true;
        else if (a == L"--verbose") g_verbose = true;
        else work = a;
    }
    if (work.empty() || data.empty() || (out.empty() && !checking)) {
        std::fprintf(stderr, "usage: menu-preview <work dir> --data <the fork's data folder> (--check | --out <dir>) [--sizes ..] [--widths ..] [--only scene] [--language de-DE]\n");
        return 2;
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    std::error_code ec;
    fs::remove_all(fs::path(work) / "SixMMenu", ec);
    fs::create_directories(fs::path(work) / "SixMMenu");
    fs::copy(data, fs::path(work) / "SixMMenu", fs::copy_options::recursive | fs::copy_options::overwrite_existing);
    // Not in SixM's package (New-FreeroamPackage.ps1): the menu draws the SixM wordmark and its headings itself.
    fs::remove(fs::path(work) / "SixMMenu" / "banner.png", ec);
    fs::remove_all(fs::path(work) / "SixMMenu" / "pricedown", ec);
    if (!language.empty()) {  // the menu reads it once, when it starts
        FILE *f = nullptr;
        if (_wfopen_s(&f, (fs::path(work) / "SixMMenu" / "settings.ini").c_str(), L"wb") || !f) fail("settings.ini");
        std::fprintf(f, "language=%s\n", language.c_str());
        std::fclose(f);
    }
    if (!out.empty()) fs::create_directories(out);
    menu_preview::g_module = (fs::absolute(work) / "SixMMenu.asi").wstring();

    static Gfx gfx;
    g_client.start();
    g_client.write();
    DllMain(GetModuleHandleW(nullptr), DLL_PROCESS_ATTACH, nullptr);
    if (g_scripts.size() < 2) fail("the menu registered no scripts");

    // One pass over every scene, size and width, driven by the menu's own frames.
    struct Shot { std::size_t scene; std::string size, width; };
    static std::vector<Scene> list;
    static std::vector<Shot> shots;
    static std::size_t at = 0;
    static int frame = -40;
    static bool opened = false;
    static int still = 0;
    static double quiet = 0;
    static std::vector<Item> last;
    static double shotAt = 0;
    static const double begun = util::now();
    g_frame = [&, sizes, widths, only, language, out, background, checking] {
        g_client.write();
        Sleep(4);
        if (++frame < 0 || util::now() < std::max(begun + 5.5, quiet)) return;  // the menu's own "ready" notice is gone by then
        if (list.empty()) {
            buildPages();
            list = scenes();
            for (const auto &z : sizes)
                for (const auto &wd : widths)
                    for (std::size_t s = 0; s < list.size(); ++s)
                        if ((only.empty() || only == list[s].name) && (!list[s].notices || wd == widths.front())) shots.push_back({s, z, wd});
            if (shots.empty()) fail("no such scene: " + only);
        }
        if (at == shots.size()) {
            if (checking) std::printf("%d texts checked, %d off centre, worst difference %d px\n", g_checked, g_faults, g_worst);
            std::fflush(nullptr);
            ExitProcess(checking && (g_faults || !g_checked) ? 1 : 0);
        }
        const Shot &shot = shots[at];
        const Scene &scene = list[shot.scene];
        if (!opened) {
            opened = true, frame = 0;
            if (std::sscanf(shot.size.c_str(), "%dx%d", &menu_preview::g_w, &menu_preview::g_h) != 2) fail("a size is <width>x<height>");
            ui::settings.width = std::stof(shot.width);
            scene.open();
            // The window size is read twice a second.
            shotAt = util::now() + (at == 0 || shots[at - 1].size != shot.size ? 0.75 : 0.2);
            still = 0;
            return;
        }
        if (frame <= scene.down) press(VK_DOWN);
        // Drawn once the menu stands still: the fade is over and the selection bar has reached its row.
        still = g_items == last ? still + 1 : 0;
        last = g_items;
        if (frame <= scene.down + 2 || util::now() < shotAt || (still < 6 && util::now() < shotAt + 3)) return;
        const int w = menu_preview::g_w, h = menu_preview::g_h;
        if (checking) check(gfx, g_items, scene.name, w, h, ui::settings.width);
        else paint(gfx, g_items, w, h, background, scene.notices, out / (std::string(scene.name) + (language.empty() ? "" : "-" + language) + "-" + shot.size + (widths.size() > 1 ? "-w" + shot.width : "") + ".png"));
        if (ui::textInputActive()) press(VK_ESCAPE);
        if (scene.notices) quiet = util::now() + 5;  // until they are gone
        ++at;
        opened = false;
        frame = -1 - 3;
    };
    g_uiFiber = ConvertThreadToFiber(nullptr);
    g_jobFiber = CreateFiber(4 << 20, [](void *) { g_scripts[1].second(); }, nullptr);
    g_scripts[0].second();
    return 0;
}
