// SixM HUD preview: renders the game-drawn UI (adapters/larp/native_hud.hpp, presenter_text.hpp) to PNG without the
// game. The ViceHook overlay calls are stand-ins that record a draw list and paint it the way ViceHook's overlay does
// (Direct2D, DirectWrite "Segoe UI" SemiBold at size x window height, grayscale text antialiasing), over a background
// image. The drawing code itself is the module's own, so a preview is what the module draws, up to the game's frame.
//
//   hud-preview <out dir> [--background <image>] [--sizes 1280x720,1920x1080,2560x1440] [--zones] [--only <state>] [--cost] [--check]
//
// --check writes no pictures: it measures where the words sit in their boxes, in drawn pixels (hud_check.hpp), and fails
// when they are not in the middle.
// --cost also times one overlay repaint of each state's draw list, as ViceHook's overlay thread paints it (cost()).
// --zones outlines where the game's own HUD sits (minimap, cash and bank, compass), approximately, to check overlap.
// Nothing here touches the game, the network or the user's SixM folders (the microphone images go to <out dir>).
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

// ---- ViceHook overlay stand-ins (the signatures of ViceHook's sdk/inc/main.h) ---------------------------------------
namespace preview {
enum Kind { rect, text, image };
struct Item {
    Kind kind;
    float x, y, w, h;
    std::uint32_t rgba;
    int align;  // text: alignment; image: texture id
    std::wstring str;
};
std::vector<Item> items;
std::vector<std::wstring> textures;
std::wstring wide(const char *utf8) {
    std::wstring out(std::strlen(utf8), L'\0');
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8, int(std::strlen(utf8)), out.data(), int(out.size()));
    out.resize(n > 0 ? std::size_t(n) : 0);
    return out;
}
}  // namespace preview

void drawRect(float x, float y, float w, float h, std::uint32_t rgba) {
    if (rgba & 0xFF) preview::items.push_back({preview::rect, x, y, w, h, rgba, 0, {}});
}
void drawText(const char *utf8, float x, float y, float size, std::uint32_t rgba, int align) {
    if (utf8 && *utf8 && (rgba & 0xFF)) preview::items.push_back({preview::text, x, y, 0, size, rgba, align, preview::wide(utf8)});
}
int createTexture(const char *utf8Path) {
    if (!std::filesystem::exists(std::filesystem::path(preview::wide(utf8Path)))) return -1;
    preview::textures.push_back(preview::wide(utf8Path));
    return int(preview::textures.size()) - 1;
}
void drawImage(int texture, float x, float y, float w, float h, float opacity) {
    const auto a = std::uint32_t(std::clamp(opacity, 0.f, 1.f) * 255);
    if (texture >= 0 && a) preview::items.push_back({preview::image, x, y, w, h, a, texture, {}});
}
void *getGameBase() { return nullptr; }

#include "adapters/larp/arena_hud.hpp"
#include "adapters/larp/hud_boxes.hpp"
#include "adapters/larp/interact_records.hpp"
#include "adapters/larp/native_hud.hpp"
#include "adapters/larp/presenter_text.hpp"
#include "shared/player_tag.hpp"

namespace {
using namespace sixm;
using namespace sixm::larp;
#include "adapters/larp/prompt_box.inl"

template <class T> struct Com {
    T *p{};
    ~Com() { if (p) p->Release(); }
    T **operator&() { return &p; }
    T *operator->() const { return p; }
    operator T *() const { return p; }
};
void must(HRESULT hr, const char *what) {
    if (FAILED(hr)) {
        std::fprintf(stderr, "hud-preview: %s failed (0x%08lX)\n", what, static_cast<unsigned long>(hr));
        std::exit(2);
    }
}
D2D1_COLOR_F colour(std::uint32_t rgba) {
    return D2D1::ColorF(float((rgba >> 24) & 0xFF) / 255.f, float((rgba >> 16) & 0xFF) / 255.f, float((rgba >> 8) & 0xFF) / 255.f,
                        float(rgba & 0xFF) / 255.f);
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
};

// One frame: the background, then the draw list as ViceHook paints it (overlay.cpp paint()), then the zones.
void paint(Gfx &g, int w, int h, const std::wstring &background, bool zones, const std::filesystem::path &out) {
    Com<IWICBitmap> target;
    must(g.wic->CreateBitmap(UINT(w), UINT(h), GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &target), "bitmap");
    const auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                                                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    Com<ID2D1RenderTarget> rt;
    must(g.d2d->CreateWicBitmapRenderTarget(target, props, &rt), "render target");
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0.18f, 0.20f, 0.24f, 1));
    if (!background.empty()) {
        Com<ID2D1Bitmap> bg;
        bg.p = g.load(rt, background);
        if (bg) rt->DrawBitmap(bg, D2D1::RectF(0, 0, float(w), float(h)), 1, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }
    Com<ID2D1SolidColorBrush> brush;
    must(rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &brush), "brush");
    std::vector<ID2D1Bitmap *> bitmaps(preview::textures.size(), nullptr);
    for (const auto &it : preview::items) {
        if (it.kind == preview::image) {
            auto &bmp = bitmaps[std::size_t(it.align)];
            if (!bmp) bmp = g.load(rt, preview::textures[std::size_t(it.align)]);
            if (!bmp) continue;
            const auto sz = bmp->GetSize();
            const float x = it.x * float(w), y = it.y * float(h), bw = it.w * float(w);
            const float bh = it.h > 0 ? it.h * float(h) : sz.width > 0 ? bw * sz.height / sz.width : 0;
            rt->DrawBitmap(bmp, D2D1::RectF(x, y, x + bw, y + bh), float(it.rgba & 0xFF) / 255.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            continue;
        }
        brush->SetColor(colour(it.rgba));
        if (it.kind == preview::rect) {
            rt->FillRectangle(D2D1::RectF(it.x * float(w), it.y * float(h), (it.x + it.w) * float(w), (it.y + it.h) * float(h)), brush);
            continue;
        }
        Com<IDWriteTextFormat> fmt;
        const float px = std::max(6.f, it.h * float(h));
        if (FAILED(g.dw->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                          DWRITE_FONT_STRETCH_NORMAL, px, L"en-us", &fmt)))
            continue;
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        fmt->SetTextAlignment(it.align == 1 ? DWRITE_TEXT_ALIGNMENT_CENTER : it.align == 2 ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
        const float x = it.x * float(w), y = it.y * float(h), span = float(w);
        const auto box = it.align == 1 ? D2D1::RectF(x - span, y, x + span, y + px * 2)
                         : it.align == 2 ? D2D1::RectF(x - span, y, x, y + px * 2)
                                         : D2D1::RectF(x, y, x + span, y + px * 2);
        rt->DrawText(it.str.c_str(), UINT32(it.str.size()), fmt, box, brush);
    }
    for (auto *b : bitmaps)
        if (b) b->Release();
    if (zones) {
        // Where GTA VI draws its own HUD at 16:9 (approximate, from the owner's screenshots): minimap bottom left,
        // cash and bank under the top right corner, compass top centre. Outlines only.
        struct Zone { float x0, y0, x1, y1; const wchar_t *name; };
        const Zone list[] = {{.014f, .795f, .192f, .972f, L"game minimap"}, {.86f, .045f, .988f, .115f, L"game cash / bank"},
                             {.40f, .012f, .60f, .045f, L"game compass"}};
        Com<IDWriteTextFormat> fmt;
        g.dw->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               std::max(10.f, float(h) * .011f), L"en-us", &fmt);
        Com<ID2D1StrokeStyle> dash;
        g.d2d->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT,
                                                             D2D1_LINE_JOIN_MITER, 10, D2D1_DASH_STYLE_DASH),
                                 nullptr, 0, &dash);
        brush->SetColor(D2D1::ColorF(0x00E5FF, .85f));
        for (const auto &z : list) {
            const auto r = D2D1::RectF(z.x0 * float(w), z.y0 * float(h), z.x1 * float(w), z.y1 * float(h));
            rt->DrawRectangle(r, brush, 1.5f, dash);
            if (fmt) rt->DrawText(z.name, UINT32(wcslen(z.name)), fmt, D2D1::RectF(r.left + 3, r.top + 1, r.right, r.bottom), brush);
        }
    }
    must(rt->EndDraw(), "drawing");
    // PNG
    Com<IWICStream> stream;
    Com<IWICBitmapEncoder> enc;
    Com<IWICBitmapFrameEncode> frame;
    must(g.wic->CreateStream(&stream), "stream");
    must(stream->InitializeFromFilename(out.wstring().c_str(), GENERIC_WRITE), "output file");
    must(g.wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc), "encoder");
    must(enc->Initialize(stream, WICBitmapEncoderNoCache), "encoder init");
    must(enc->CreateNewFrame(&frame, nullptr), "frame");
    must(frame->Initialize(nullptr), "frame init");
    must(frame->SetSize(UINT(w), UINT(h)), "frame size");
    WICPixelFormatGUID fmtId = GUID_WICPixelFormat32bppBGRA;
    must(frame->SetPixelFormat(&fmtId), "pixel format");
    must(frame->WriteSource(target, nullptr), "pixels");
    must(frame->Commit(), "frame commit");
    must(enc->Commit(), "encoder commit");
}

std::string utf8(const std::wstring &w) {
    std::string out(w.size() * 4, 0);
    out.resize(std::size_t(WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), out.data(), int(out.size()), nullptr, nullptr)));
    return out;
}
#include "hud_check.hpp"

// --cost: what one repaint of the draw list costs ViceHook's overlay thread (overlay.cpp): a Direct2D DC render target
// bound to a window-sized DIB, a DirectWrite text format made for every text item, every item painted again. The
// overlay repaints the whole list whenever any item changed, so world drawings that move with the camera repaint it
// every game frame and its rate is 1 / this time. Not counted: UpdateLayeredWindow handing the DIB to the compositor.
void cost(Gfx &g, const char *name, int w, int h) {
    std::size_t rects = 0, texts = 0, images = 0;
    for (const auto &it : preview::items) (it.kind == preview::rect ? rects : it.kind == preview::text ? texts : images)++;
    const auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                                                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    Com<ID2D1DCRenderTarget> rt;
    must(g.d2d->CreateDCRenderTarget(&props, &rt), "DC render target");
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    HDC mem = CreateCompatibleDC(nullptr);
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
    void *bits = nullptr;
    HBITMAP dib = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    SelectObject(mem, dib);
    RECT all{0, 0, w, h};
    std::vector<ID2D1Bitmap *> bitmaps(preview::textures.size(), nullptr);
    auto once = [&] {
        rt->BindDC(mem, &all);
        rt->BeginDraw();
        rt->Clear(D2D1::ColorF(0, 0, 0, 0));
        Com<ID2D1SolidColorBrush> brush;
        rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &brush);
        for (const auto &it : preview::items) {
            if (it.kind == preview::image) {
                auto &bmp = bitmaps[std::size_t(it.align)];
                if (!bmp) bmp = g.load(rt, preview::textures[std::size_t(it.align)]);
                if (!bmp) continue;
                const float x = it.x * float(w), y = it.y * float(h);
                rt->DrawBitmap(bmp, D2D1::RectF(x, y, x + it.w * float(w), y + it.h * float(h)), float(it.rgba & 0xFF) / 255.f,
                               D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                continue;
            }
            brush->SetColor(colour(it.rgba));
            if (it.kind == preview::rect) {
                rt->FillRectangle(D2D1::RectF(it.x * float(w), it.y * float(h), (it.x + it.w) * float(w), (it.y + it.h) * float(h)), brush);
                continue;
            }
            Com<IDWriteTextFormat> fmt;
            const float px = std::max(6.f, it.h * float(h));
            if (FAILED(g.dw->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                              DWRITE_FONT_STRETCH_NORMAL, px, L"en-us", &fmt)))
                continue;
            const float x = it.x * float(w), y = it.y * float(h);
            rt->DrawText(it.str.c_str(), UINT32(it.str.size()), fmt, D2D1::RectF(x - float(w), y, x + float(w), y + px * 2), brush);
        }
        rt->EndDraw();
    };
    once();  // textures decoded, caches warm
    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f);
    constexpr int runs = 40;
    QueryPerformanceCounter(&a);
    for (int i = 0; i < runs; ++i) once();
    QueryPerformanceCounter(&b);
    const double ms = double(b.QuadPart - a.QuadPart) * 1000.0 / double(f.QuadPart) / runs;
    std::printf("cost %s %dx%d: %zu rects, %zu texts, %zu images; overlay repaint %.2f ms (at most %.0f repaints/s)\n", name, w,
                h, rects, texts, images, ms, 1000.0 / ms);
    for (auto *bmp : bitmaps)
        if (bmp) bmp->Release();
    DeleteObject(dib);
    DeleteDC(mem);
}

// ---- the states ------------------------------------------------------------------------------------------------------
constexpr std::uint64_t kNow = 10'000'000;  // the presenter clock for every state

void copy(char *dst, std::size_t size, const char *src) { std::snprintf(dst, size, "%s", src); }

PresentationRecord::Hud connectedHud() {
    PresentationRecord::Hud h{};
    h.link = hud::connected;
    h.pingState = 1;
    h.pingMs = 38;
    h.players = 7;
    h.capacity = 32;
    h.chatKey = 'Y';
    h.playersKey = VK_PRIOR;
    copy(h.server, sizeof h.server, "SixM Online");
    return h;
}
voice::StatusRecord voiceStatus(std::uint8_t flags) {
    voice::StatusRecord v{};
    v.available = 1;
    v.serverVoice = 1;
    v.selfFlags = flags;
    v.settings.mode = voice::Mode::pushToTalk;
    v.settings.pttKey = 'N';
    return v;
}

struct State {
    const char *name;
    PresentationRecord::Hud hud{};
    bool hudShown = true, inWorld = true, minimap = false;
    bool voice = true;
    voice::StatusRecord status{};
    std::int64_t cash = 20000, cashBefore = -1;  // cashBefore: a lower value a moment ago, for the "+$X" pop
    std::uint64_t cashAge = 600;                  // ms since the rise
    PresentationRecord record{};
    bool text = false;
    struct Tag { const char *name; float x, y; double distance; bool speaking; };
    std::vector<Tag> tags;
    struct Mark { float x, y; };
    Mark next{-1, -1}, after{-1, -1};
    // A pinhole camera for scenes with world drawings (the race start gate, the finish, chevrons): heading clockwise
    // degrees from +y, like the server frame. Off: next/after are placed at the Mark positions above.
    struct Camera { bool on = false; float x = 0, y = 0, z = 0, heading = 0, fov = 1.1f; float meX = 0, meY = 0, meZ = 0; };
    Camera cam;
    // The lobby chat (0.2.41.2): its lines, and the game-drawn box (open: the input line, caret, scroll).
    std::vector<ChatFeed::Line> chat;
    bool chatOpen = false, chatAll = false;
    std::string typed;
    int chatScroll = 0;
    // The boxes the hosts draw (prompt_box.inl, hud_boxes.hpp).
    std::function<void()> boxes;
};

InteractPrompt promptOf(const char *title, std::initializer_list<const char *> labels) {
    InteractPrompt p{};
    copy(p.title, sizeof p.title, title);
    for (const char *label : labels) {
        auto &o = p.option[p.options];
        copy(o.label, sizeof o.label, label);
        o.slot = std::uint8_t(p.options++);
    }
    return p;
}
void drawOptions(const InteractPrompt &p, int lit = -1, bool pad = false) {
    promptBoard.pad = pad;
    promptOptions(p, lit);
    promptBoard.pad = false;
}
GolfView golfSample() {
    GolfView v{};
    v.active = 1;
    copy(v.course, sizeof v.course, "Pelican Minigolf");
    v.hole = 3; v.holes = 9; v.par = 3; v.turn = 7; v.stroke = 2;
    copy(v.shooter, sizeof v.shooter, "dockside_dan");
    v.deadlineAt = kNow + 41000;
    return v;
}
PoolState poolSample(std::uint32_t phase, std::uint32_t shooter) {
    PoolState st{};
    st.phase = phase; st.you = 1; st.shooter = shooter;
    copy(st.names[0], sizeof st.names[0], "Marisol");
    copy(st.names[1], sizeof st.names[1], "dockside_dan");
    st.groups[0] = 1; st.groups[1] = 2; st.left[0] = 4; st.left[1] = 6;
    st.turnEndsAt = kNow + 38000;
    copy(st.text, sizeof st.text, "Marisol potted 3; Marisol shoots again");
    return st;
}

ChatFeed::Line chatLine(const char *from, const char *text, std::uint8_t kind = ChatFeed::player, const char *tag = "",
                        std::uint64_t age = 2000, bool earlier = false) {
    ChatFeed f{};
    chatFeedAdd(f, kNow - age, kind == ChatFeed::notice ? "notice" : kind == ChatFeed::reply ? "reply" : kind == ChatFeed::error ? "error" : "",
                std::string_view(tag) == "HOST" ? "owner" : std::string_view(tag) == "MOD" ? "moderator" : "", from, text);
    f.lines[0].earlier = earlier ? 1 : 0;
    return f.lines[0];
}
std::vector<ChatFeed::Line> chatSample() {
    return {chatLine("dockside_dan", "anyone up for the marina race?", ChatFeed::player, "", 90000, true),
            chatLine("lena_v", "gg last round", ChatFeed::player, "", 80000, true),
            chatLine("", "Server restart in 30 minutes. Finish your races.", ChatFeed::notice, "", 60000),
            chatLine("Marisol", "omw to the dock, save me a spot", ChatFeed::player, "", 40000),
            chatLine("host_sam", "new cars are in the dealership, check F8 > Online > Vehicles", ChatFeed::player, "HOST", 30000),
            chatLine("", "Players online: 7", ChatFeed::reply, "", 20000),
            chatLine("Tommy", "this chat box finally sits where the HUD is, nice. a long message wraps under the name so it stays readable", ChatFeed::player, "", 9000),
            chatLine("", "Not sent: too many commands", ChatFeed::error, "", 4000),
            chatLine("dockside_dan", "lets go", ChatFeed::player, "", 1500)};
}

std::vector<State> states() {
    std::vector<State> out;
    auto base = [](const char *name) {
        State s{name};
        s.hud = connectedHud();
        s.status = voiceStatus(voice::microphone);
        return s;
    };
    { auto s = base("connected"); out.push_back(s); }
    {
        auto s = base("chat-feed");  // the box closed: the newest lines for 10 s
        s.text = true;
        s.chat = chatSample();
        out.push_back(s);
    }
    {
        auto s = base("chat-box");
        s.text = true;
        s.chat = chatSample();
        s.chatOpen = true;
        s.typed = "see you at the dock in 2";
        out.push_back(s);
    }
    {
        auto s = base("chat-box-empty");
        s.text = true;
        s.chatOpen = true;
        out.push_back(s);
    }
    {
        auto s = base("chat-box-scrolled");
        s.text = true;
        s.chat = chatSample();
        s.chatOpen = true;
        s.chatScroll = 3;
        s.typed = "a long line that is longer than the box so the start of it scrolls out of view while you keep typing more";
        out.push_back(s);
    }
    { auto s = base("connected-vehicle"); s.minimap = true; out.push_back(s); }
    {
        auto s = base("joining");
        s.hud.link = hud::synchronisingWorld;
        s.hud.pingMs = -1;
        s.hud.pingState = 0;
        s.inWorld = false;
        s.voice = false;
        out.push_back(s);
    }
    {
        auto s = base("failed");
        s.hud.link = hud::failed;
        s.hud.wasConnected = 0;
        copy(s.hud.message, sizeof s.hud.message, "Couldn't reach the server: nobody answered at its address. It may be offline.");
        s.inWorld = false;
        s.voice = false;
        out.push_back(s);
    }
    { auto s = base("talking"); s.status = voiceStatus(voice::microphone | voice::talking); out.push_back(s); }
    { auto s = base("muted"); s.status = voiceStatus(voice::microphone | voice::operatorMuted); out.push_back(s); }
    { auto s = base("cash-pop"); s.cashBefore = 17500; out.push_back(s); }
    { auto s = base("key-hint"); s.hud.hintAt = kNow - 2000; out.push_back(s); }
    {
        auto s = base("race-active");
        s.minimap = true;
        s.text = true;
        auto &r = s.record;
        copy(r.objective, sizeof r.objective, "Race to the ~y~next checkpoint~s~.");
        r.raceActive = 1;
        copy(r.raceName, sizeof r.raceName, "Ocean Drive Sprint");
        r.position = 2; r.racers = 6; r.lap = 1; r.laps = 2; r.checkpoint = 4; r.checkpoints = 12;
        r.raceStart = kNow - 83400;
        r.next = {1, 120, 40, 2, 8};
        r.after = {1, 260, 90, 2, 8};
        s.next = {.56f, .46f};
        s.after = {.70f, .43f};
        out.push_back(s);
    }
    {
        auto s = base("race-countdown");
        s.minimap = true;
        s.text = true;
        auto &r = s.record;
        r.raceActive = 1;
        copy(r.raceName, sizeof r.raceName, "Ocean Drive Sprint");
        r.position = 1; r.racers = 6; r.checkpoint = 0; r.checkpoints = 12;
        r.countdown = 3;
        r.countdownAt = kNow - 150;
        out.push_back(s);
    }
    {
        auto s = base("race-lobby");
        s.minimap = true;
        s.text = true;
        auto &r = s.record;
        copy(r.objective, sizeof r.objective, "Wait at the ~y~start~s~ for the race to begin.");
        r.raceActive = 1;
        r.raceFoot = 1;
        copy(r.raceName, sizeof r.raceName, "Marina Dash");
        r.racers = 3; r.maxRacers = 8;
        r.lobbyEndsAt = kNow + 14200;
        out.push_back(s);
    }
    {
        // 0.2.42: the start gate across the road, the arrows down it and checkpoint 1, seen from the grid's second row.
        auto s = base("race-start-gate");
        s.minimap = true;
        s.text = true;
        auto &r = s.record;
        copy(r.objective, sizeof r.objective, "Wait at the ~y~start~s~ for the race to begin.");
        r.raceActive = 1;
        copy(r.raceName, sizeof r.raceName, "North Highway Sprint");
        r.racers = 4; r.maxRacers = 8; r.checkpoints = 4;
        r.lobbyEndsAt = kNow + 9000;
        r.raceStartAt = {1, 0, 0, 2, 30};
        r.raceStartAim = {1, 0, 10, 2, 0};
        r.raceFirstAt = {1, 3, 220, 2, 16};
        s.cam = {true, 1.9f, -14.f, 3.4f, 0.f, 1.1f, 1.9f, -12.f, 2.f};
        out.push_back(s);
    }
    {
        // 0.2.42: the next checkpoint's chevron points the way to the one after it (a right turn ahead).
        auto s = base("race-chevron");
        s.minimap = true;
        s.text = true;
        auto &r = s.record;
        r.raceActive = 1;
        copy(r.raceName, sizeof r.raceName, "Dockside Run");
        r.position = 1; r.racers = 3; r.checkpoint = 1; r.checkpoints = 4;
        r.raceStart = kNow - 21000;
        r.next = {1, 0, 120, 2, 16};
        r.after = {1, 180, 160, 2, 16};
        r.raceNextFrom = {1, 0, -100, 2, 0};
        s.cam = {true, 0.f, 50.f, 3.2f, 0.f, 1.1f, 0.f, 50.f, 2.f};
        out.push_back(s);
    }
    {
        // 0.2.42: the finish, a checkered gate across the last leg.
        auto s = base("race-finish-gate");
        s.minimap = true;
        s.text = true;
        auto &r = s.record;
        r.raceActive = 1;
        copy(r.raceName, sizeof r.raceName, "Dockside Run");
        r.position = 1; r.racers = 3; r.checkpoint = 3; r.checkpoints = 4;
        r.raceStart = kNow - 39000;
        r.next = {1, 0, 140, 2, 16};
        r.raceNextFrom = {1, 0, -80, 2, 0};
        r.raceNextFinish = 1;
        s.cam = {true, 1.5f, 95.f, 3.2f, 0.f, 1.1f, 1.5f, 95.f, 2.f};
        out.push_back(s);
    }
    {
        auto s = base("race-go");
        s.minimap = true;
        s.text = true;
        auto &r = s.record;
        r.raceActive = 1;
        copy(r.raceName, sizeof r.raceName, "Ocean Drive Sprint");
        r.position = 1; r.racers = 6; r.checkpoint = 0; r.checkpoints = 12;
        r.countdown = 0;
        r.countdownAt = kNow - 120;
        r.raceStart = kNow - 120;
        out.push_back(s);
    }
    {
        auto s = base("race-missed");
        s.minimap = true;
        s.text = true;
        auto &r = s.record;
        r.raceActive = 1;
        copy(r.raceName, sizeof r.raceName, "Ocean Drive Sprint");
        r.position = 3; r.racers = 6; r.lap = 2; r.laps = 3; r.checkpoint = 5; r.checkpoints = 12;
        r.raceStart = kNow - 95420;
        r.bestLapMs = 41200;
        r.missedAt = kNow - 600;
        out.push_back(s);
    }
    {
        auto s = base("race-finished");
        s.text = true;
        auto &r = s.record;
        r.raceActive = 1;
        copy(r.raceName, sizeof r.raceName, "Ocean Drive Sprint");
        r.position = 1; r.racers = 4; r.checkpoint = 12; r.checkpoints = 12;
        r.raceStart = kNow - 99000;
        r.raceTimeMs = 83450;
        copy(r.resultTitle, sizeof r.resultTitle, "WINNER");
        copy(r.result, sizeof r.result, "~y~1st~s~ of 4   01:23.45   ~g~+$1500~s~   ~b~+300 RP~s~");
        r.resultAt = kNow - 1500;
        r.resultRowCount = 1;
        r.resultRows[0] = {1, 83450, "Marisol"};
        out.push_back(s);
    }
    {
        auto s = base("race-results");
        s.text = true;
        auto &r = s.record;
        copy(r.resultTitle, sizeof r.resultTitle, "FINISHED");
        copy(r.result, sizeof r.result, "~y~2nd~s~ of 4   01:27.02   ~g~+$1000~s~   ~b~+220 RP~s~");
        r.resultsAt = kNow - 2000;
        r.resultRowCount = 4;
        r.resultRows[0] = {1, 83450, "Marisol"};
        r.resultRows[1] = {2, 87020, "dockside_dan"};
        r.resultRows[2] = {3, 91880, "Tommy"};
        r.resultRows[3] = {4, -1, "lena_v"};
        out.push_back(s);
    }
    {
        auto s = base("notifications");
        s.text = true;
        auto &n = s.record.notes;
        copy(n[0].text, sizeof n[0].text, "~b~Marisol~s~ joined SixM Online");
        n[0].at = kNow - 400;
        copy(n[1].text, sizeof n[1].text, "Race ~y~Ocean Drive Sprint~s~ starts in 30 s at ~y~Vice Dock~s~");
        n[1].at = kNow - 1800;
        copy(n[2].text, sizeof n[2].text, "~g~+$2,500~s~ race winnings");
        n[2].at = kNow - 3200;
        out.push_back(s);
    }
    {
        // 0.2.41: long lines wrap in their box (screenshot: a chat line ran past the feed's box); a long objective
        // takes two lines.
        auto s = base("notifications-long");
        s.text = true;
        auto &r = s.record;
        copy(r.objective, sizeof r.objective,
             "Drive to ~y~Vice Dock~s~ and wait at the marina for the other racers before the lobby closes, then follow the ~y~checkpoints~s~");
        auto &n = r.notes;
        copy(n[0].text, sizeof n[0].text, "heat: yo p sure chat history is bugged, gotta wait for next update or msg on discord if u wanna");
        n[0].at = kNow - 400;
        copy(n[1].text, sizeof n[1].text, "~b~Marisol~s~ joined SixM Online");
        n[1].at = kNow - 1800;
        copy(n[2].text, sizeof n[2].text,
             "lena_v: https://example.invalid/averyveryveryverylongunbrokenlinkwithoutanyspacesatallthatkeepsgoingandgoingandgoingandgoing");
        n[2].at = kNow - 2600;
        out.push_back(s);
    }
    {
        auto s = base("name-tags");
        // Up close and talking, mid range, far against the bright sky, and two close together (the nearer on top).
        s.tags = {{"Marisol", .30f, .46f, 6, true}, {"dockside_dan [4]", .66f, .42f, 18, false}, {"Tommy", .82f, .40f, 40, false},
                  {"lena_v", .45f, .22f, 46, false}, {"host_sam", .565f, .335f, 24, false}, {"mod_kay", .585f, .35f, 14, true}};
        out.push_back(s);
    }
    {
        // The server's bar with a long cash line, as on a full public server.
        auto s = base("server-bar");
        s.hud.players = 1;
        s.hud.capacity = 64;
        s.cash = 1234567;
        s.cashBefore = 1232080;
        out.push_back(s);
    }
    {
        auto s = base("notes-money");  // tips, a sale, a robbery: the feed's own boxes
        s.text = true;
        auto &r = s.record;
        copy(r.objective, sizeof r.objective, "Lose the ~r~police~s~. Then bring the goods to the ~y~dealer~s~.");
        auto &n = r.notes;
        copy(n[0].text, sizeof n[0].text, "~g~+$2,487~s~ sold 12 bags");
        n[0].at = kNow - 400;
        copy(n[1].text, sizeof n[1].text, "~r~Someone called the police~s~");
        n[1].at = kNow - 1800;
        copy(n[2].text, sizeof n[2].text, "Tip: hold ~y~E~s~ at the till and keep aiming at the clerk. Longer means more");
        n[2].at = kNow - 3200;
        out.push_back(s);
    }
    {
        auto s = base("race-circle");  // the start circle's words on the road
        s.text = true;
        auto &r = s.record;
        r.raceAreaCount = 1;
        r.raceAreas[0].at = {1, 0, 16, 0, 5};
        copy(r.raceAreas[0].name, sizeof r.raceAreas[0].name, "North Highway Sprint");
        s.cam = {true, 0.f, 0.f, 1.8f, 0.f, 1.1f, 0.f, 0.f, 1.f};
        out.push_back(s);
    }
    const auto box = [&](const char *name, std::function<void()> draw, bool hud = false) {
        auto s = base(name);
        s.hudShown = hud;
        s.boxes = std::move(draw);
        out.push_back(s);
    };
    const auto prompt = [&](const char *name, InteractPrompt p, int lit = -1, bool pad = false) {
        box(name, [=] { drawOptions(p, lit, pad); });
    };
    // msix.interact's prompt: the owner's two pictures first (0.2.47), then 1 to 4 options, long and short, on a pad.
    prompt("prompt-race", promptOf("North Highway Sprint", {"Join race"}));
    prompt("prompt-dealer", promptOf("Dealer", {"Sell all  $2,487", "Haggle", "Choose"}));
    prompt("prompt-1-plain", promptOf("", {"Sit"}));
    prompt("prompt-2", promptOf("Vice City Heights", {"View home", "Buy  $45,000"}), 0);
    prompt("prompt-4", promptOf("Washed Ashore Motel, room 12, by the bay", {"Enter", "Buy from player  $40,000", "Look inside", "Copy the key for somebody you know well"}));
    prompt("prompt-4-pad", promptOf("Juggling gypsum jay", {"ENTER", "gypsum pajama jay", "HAGGLE", "Ay, gjpqy"}), -1, true);
    box("prompt-keys", [] {  // every key a prompt can name, one row each
        const char *keys[] = {"E", "G", "B", "M", "H", "1", "2", "3", "4", "A", "X", "Y"};
        for (int i = 0; i < 12; ++i) promptRow(keys[i], nullptr, i % 2 ? "Enter Key Lento House" : "HOLD ON", .20f + .05f * float(i));
    });
    box("prompt-pool", [] {  // the pool table's three at once
        promptRow(nullptr, nullptr, "dockside_dan joins in 4 s", 0.76f);
        promptRow("E", "A", "Pool: play dockside_dan", 0.80f);
        promptRow(nullptr, nullptr, "That table is too far away. Walk up to it and press E again", 0.84f, 0xFF5D63u);
    });
    box("prompt-home", [] {
        promptRow("E", "A", "Leave Key Lento House", 0.84f);
        promptRow("H", nullptr, "Furnish your home", 0.885f);
    });
    // SixM Arcade's match HUD: a round, the end of a round, a race of cars, everything at its longest, the first seconds.
    {
        namespace w = sixm::arena::wire;
        using sixm::arena::Colour;
        const auto match = [&](const char *name, std::function<void(w::Hud &)> fill, std::int64_t age = 1000, std::vector<std::pair<const char *, w::Tone>> toasts = {}) {
            box(name, [=] {
                ArenaMatch m;
                w::Hud h;
                fill(h);
                m.apply(h, kNow - std::uint64_t(age));
                std::uint64_t at = kNow - 1500;
                for (const auto &t : toasts) {
                    w::Hud one;
                    one.toast.set({t.first, t.second});
                    m.apply(one, at), at += 500;
                }
                matchhud::draw(overlayText(), m, 100000, true, kNow, {"T", "B"});
            }, true);
        };
        const auto rows = [](int n) {
            const char *names[] = {"Marisol", "dockside_dan", "Tommy", "lena_v", "host_sam", "mod_kay", "gypsum_jay", "Ay_gjpqy", "Ana", "Bo", "KC", "nine", "ten", "eleven", "twelve", "a_name_as_long_as_they_come_32ch"};
            std::vector<w::Hud::Row> r;
            for (int i = 0; i < n; ++i)
                r.push_back({std::uint8_t(i + 1), names[i], std::to_string(24 - i) + " plates", Colour(1 + i % 7), i == 3, i > n / 2 && i % 2 == 0});
            return r;
        };
        match("match-round", [=](w::Hud &h) {
            h.top.set({{"Round", "2 / 3"}, {"Still up", "5 / 8"}});
            h.clock.set({145000, 10});
            h.board.set({"Trapdoor", rows(8)});
            h.goal.set({"Stay on the plates", "Amber plates fall next", -1});
            h.keys.set({{w::Key::action, "Shove"}});
        }, 1000, {{"Ana fell", w::Tone::info}, {"dockside_dan is out", w::Tone::bad}});
        match("match-colour", [=](w::Hud &h) {
            h.top.set({{"Round", "4 / 9"}, {"Speed", "x1.4"}, {"Still up", "11"}, {"Points", "320"}});
            h.clock.set({103400, 5});
            h.board.set({"", rows(16)});
            h.banner.set({"Cyan", "Stand on the wave", Colour::cyan, w::Tone::info, 2500});
        });
        match("match-won", [=](w::Hud &h) {
            h.top.set({{"Round", "3 / 3"}});
            h.board.set({"Final standings", rows(5)});
            h.banner.set({"You win", "Next match in 12 seconds", Colour::base, w::Tone::good, 0});
        });
        match("match-count", [=](w::Hud &h) {
            h.top.set({{"Match", "Last Space"}, {"Players", "16"}});
            h.count.set({102400, 3});
            h.goal.set({"Get to the free space", "Your car: amber bolt", .4f});
            h.keys.set({{w::Key::action, "Shove"}, {w::Key::alt, "Next player"}});
        });
        match("match-go", [=](w::Hud &h) { h.count.set({99900, 3}); });
        match("match-long", [=](w::Hud &h) {
            h.top.set({{"A label of thirty-two bytes here", "A value of the same size, 32 by."}, {"Gypsum jay", "jpqgy"}, {"Points", "1,234,567"}, {"Still up", "16 / 16"}});
            h.clock.set({3700000, 10});
            h.board.set({"A title that is much too long for the board it stands on, 64 b.", rows(16)});
            h.banner.set({"A title that is much too long for one line of the banner", "And a text under it that goes on for as long as the server lets a text of a banner go on, which is quite a while longer than this.", Colour::violet, w::Tone::bad, 0});
            h.goal.set({"A goal as long as a goal's title may be, sixty-four bytes of it.", "And the text under it, which explains at great length what everybody already knew from the title, up to one hundred and sixty bytes.", .85f});
            h.keys.set({{w::Key::action, "A key's label of 32 bytes, gjpqy"}, {w::Key::alt, "Alt"}});
        }, 1000, {{"One", w::Tone::good}, {"A toast that goes on and on until there is really nothing left to say about who fell off where", w::Tone::info}, {"Three", w::Tone::bad}});
    }
    // Minigolf.
    box("golf-lobby", [] {
        auto v = golfSample();
        v.active = 0; v.lobby = 1; v.lobbyPlayers = 2; v.lobbyMax = 4; v.lobbyEndsAt = kNow + 12000;
        sixm::larp::boxes::golfing::panel(v, kNow);
    });
    box("golf-turn", [] {
        auto v = golfSample();
        v.myTurn = 1;
        sixm::larp::boxes::golfing::panel(v, kNow);
        sixm::larp::boxes::golfing::putt(false, true, 0);
    });
    box("golf-charging", [] {
        auto v = golfSample();
        v.myTurn = 1;
        v.deadlineAt = kNow + 8000;
        v.shotAt = kNow - 900;
        copy(v.shotBy, sizeof v.shotBy, "dockside_dan");
        copy(v.shotReason, sizeof v.shotReason, "out");
        sixm::larp::boxes::golfing::panel(v, kNow);
        sixm::larp::boxes::golfing::putt(true, true, .62f);
    });
    for (const bool last : {false, true})
        box(last ? "golf-final" : "golf-card", [last] {
            auto v = golfSample();
            v.holes = last ? 9 : 18;
            v.cardAt = kNow - 500;
            v.cardFinal = last;
            v.rowCount = 3;
            const char *names[] = {"Marisol", "dockside_dan", "Tommy"};
            for (int i = 0; i < v.holes; ++i) v.par_[std::size_t(i)] = std::uint8_t(2 + i % 3);
            for (std::uint32_t r = 0; r < 3; ++r) {
                auto &row = v.rows[r];
                copy(row.name, sizeof row.name, names[r]);
                row.you = r == 1;
                row.position = std::uint8_t(last ? r + 1 : 0);
                for (int i = 0; i < v.holes; ++i) row.strokes[std::size_t(i)] = std::uint8_t(1 + (i * 7 + int(r) * 3) % 5);
                row.total = 24 + int(r) * 3;
                row.cash = r == 0 ? 1500 : r == 1 ? 600 : 0;
            }
            sixm::larp::boxes::golfing::card(v, kNow);
        });
    // Pool.
    box("pool-waiting", [] {
        auto st = poolSample(PoolState::waiting, 0);
        st.names[1][0] = 0;
        st.groups[0] = st.groups[1] = 0;
        st.text[0] = 0;
        sixm::larp::boxes::pool(st, "", kNow, false, false, 0, true);
    });
    box("pool-shot", [] { sixm::larp::boxes::pool(poolSample(PoolState::aiming, 1), "", kNow, true, false, 0, true); });
    box("pool-power", [] { sixm::larp::boxes::pool(poolSample(PoolState::aiming, 1), "", kNow, true, true, .7f, true); });
    // The flying car, the death card, the loose lines.
    box("pilot-hover", [] { sixm::larp::boxes::pilot("HOVER   0 km/h    BOOST 100%", 1.f, "Ctrl up   Shift down   Space brake   Q boost"); });
    box("pilot-flight", [] { sixm::larp::boxes::pilot("FLIGHT   212 km/h    BOOST 45%", .45f, nullptr); });
    box("death", [] { sixm::larp::boxes::deathCard("dockside_dan killed you", "Respawning at the hospital..."); });
    box("spectate", [] { sixm::larp::boxes::looseLine("Spectating dockside_dan   Backspace: stop   F8: menu", .5f, .90f); });
    // The character creator.
    box("creator-intro", [] { sixm::larp::boxes::creatorIntro("SixM Online", 1.f); });
    box("creator-welcome", [] { sixm::larp::boxes::creatorWelcome("You made it, Marisol   |   21:47", 1.f); });
    box("creator-steps", [] { sixm::larp::boxes::creatorFirstSteps(1.f); });
    return out;
}

void render(Gfx &g, const State &s, int w, int h, const std::wstring &background, bool zones, bool costs,
            const std::filesystem::path &dir, check::Meter *meter, int &faults) {
    preview::items.clear();
    HudText &text = overlayText();
    text.setWindow(float(w), float(h));
    NativeHud panel;
    // The cash pop: the lower value first, then the current one; the pop is cashAge into its run.
    if (s.cashBefore >= 0) {
        panel.feed(s.voice ? &s.status : nullptr, s.cashBefore, kNow - s.cashAge - 300);
        panel.feed(s.voice ? &s.status : nullptr, s.cash, kNow - s.cashAge);
    } else {
        panel.feed(s.voice ? &s.status : nullptr, s.cash, kNow);
    }
    // The module's order: the panel, the presenter's text, then the name tags.
    if (s.hudShown) panel.draw(text, s.hud, s.inWorld, false, s.minimap, kNow);
    PresenterText presenter{text};
    if (s.text) {
        auto r = s.record;
        r.flags = PresentationRecord::gameText;
        if (s.cam.on) {
            const float yaw = s.cam.heading * 3.14159265f / 180.f, f = 1.f / std::tan(s.cam.fov / 2);
            const float aspect = float(w) / float(std::max(1, h));
            const float fx = std::sin(yaw), fy = std::cos(yaw), rx = std::cos(yaw), ry = -std::sin(yaw);
            presenter.draw(r, kNow, {s.cam.meX, s.cam.meY, s.cam.meZ}, [&](float wx, float wy, float wz, float &x, float &y) {
                const float vx = wx - s.cam.x, vy = wy - s.cam.y, vz = wz - s.cam.z;
                const float depth = vx * fx + vy * fy;
                if (depth < .5f) return false;
                x = .5f + .5f * f * (vx * rx + vy * ry) / depth / aspect;
                y = .5f - .5f * f * vz / depth;
                return true;
            });
        } else {
            presenter.draw(r, kNow, {0, 0, 0}, [&](float wx, float, float, float &x, float &y) {
                const auto &m = wx == s.record.next.x ? s.next : s.after;
                x = m.x;
                y = m.y;
                return m.x >= 0;
            });
        }
    }
    if (!s.chat.empty() || s.chatOpen) {
        if (!s.text) presenter.feedTop_ = .705f;
        if (s.chatOpen) {
            PresenterText::ChatBoxView v;
            v.lines = s.chat.data();
            v.count = s.chat.size();
            v.text = s.typed;
            v.caret = s.typed.size();
            v.scroll = s.chatScroll;
            v.caretOn = true;
            v.selectedAll = s.chatAll;
            int maxScroll = 0;
            presenter.drawChatBox(v, maxScroll);
        } else {
            ChatFeed f{};
            f.count = std::uint32_t(std::min<std::size_t>(s.chat.size(), ChatFeed::maxLines));
            for (std::size_t i = 0; i < f.count; ++i) f.lines[i] = s.chat[s.chat.size() - f.count + i];
            presenter.drawChat(f, kNow);
        }
    }
    // Farthest first, as the module draws them; the opacity is the module's own (playerTagOpacity, 50 m reach).
    auto tags = s.tags;
    std::sort(tags.begin(), tags.end(), [](const State::Tag &a, const State::Tag &b) { return a.distance > b.distance; });
    for (const auto &t : tags)
        drawPlayerTag(text, t.name, t.x, t.y, t.distance, playerTagOpacity(t.x, t.y, t.distance, 50), t.speaking);
    if (s.boxes) s.boxes();
    if (meter) {
        faults += check::run(*meter, s.name, w, h);
        return;
    }
    char file[128];
    std::snprintf(file, sizeof file, "%s-%dx%d.png", s.name, w, h);
    paint(g, w, h, background, zones, dir / file);
    std::printf("%s\n", (dir / file).string().c_str());
    if (costs) cost(g, s.name, w, h);
}
}  // namespace

int main(int argc, char **argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: hud-preview <out dir> [--background <image>] [--sizes WxH,...] [--zones] [--only <state>] [--cost] [--check]\n");
        return 1;
    }
    const std::filesystem::path dir = argv[1];
    std::wstring background;
    std::vector<std::pair<int, int>> sizes{{1280, 720}, {1920, 1080}, {2560, 1440}};
    bool zones = false, costs = false, checks = false;
    std::string only;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--background" && i + 1 < argc) background = std::filesystem::path(argv[++i]).wstring();
        else if (a == "--zones") zones = true;
        else if (a == "--cost") costs = true;
        else if (a == "--check") checks = true;
        else if (a == "--only" && i + 1 < argc) only = argv[++i];
        else if (a == "--sizes" && i + 1 < argc) {
            sizes.clear();
            std::string list = argv[++i];
            for (std::size_t at = 0; at < list.size();) {
                const auto end = std::min(list.find(',', at), list.size());
                int w = 0, h = 0;
                if (sscanf_s(list.substr(at, end - at).c_str(), "%dx%d", &w, &h) == 2 && w >= 320 && h >= 200) sizes.push_back({w, h});
                at = end + 1;
            }
        } else {
            std::fprintf(stderr, "hud-preview: unknown argument %s\n", a.c_str());
            return 1;
        }
    }
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    // The microphone images go beside the renders, not into the user's %LOCALAPPDATA%\SixM\hud.
    const auto icons = std::filesystem::absolute(dir).string();
    _putenv_s("LOCALAPPDATA", icons.c_str());
    Gfx g;
    int count = 0, faults = 0;
    check::Meter meter(g);
    for (const auto &s : states()) {
        if (!only.empty() && only != s.name) continue;
        for (const auto &[w, h] : sizes) {
            render(g, s, w, h, background, zones, costs, dir, checks ? &meter : nullptr, faults);
            ++count;
        }
    }
    if (checks) std::printf("%d pictures measured, %d faults\n", count, faults);
    return count && !faults ? 0 : 1;
}
