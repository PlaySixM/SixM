#pragma once
// SixM Online in-game text layout for the game-side presenter.
// ViceHook draws text with DirectWrite in "Segoe UI" SemiBold (its overlay), and has no measuring call.
// This measures with the same font and size so colour-coded words, panels and feeds line up exactly:
// widths in fractions of the game window, as drawText takes positions.
//
// Words in a box (0.2.47): every box that holds text places it with capsIn(), never with a factor of its own. It puts
// the drawn capitals in the middle of the box to the pixel, from the glyph DirectWrite really draws at that size, so
// a word with g, y or p stands on the same line as one without. hud_box.hpp fills boxes on whole pixels to match.
#include <windows.h>
#include <dwrite.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>

namespace sixm::larp {

class HudText {
    IDWriteFactory *dw_{};
    std::map<int, IDWriteTextFormat *> formats_;  // by pixel size
    float w_ = 1920, h_ = 1080;
    ULONGLONG nextWindow_{};
    // Measured widths by pixel size and text. The same objective, race rows and notifications are drawn every
    // frame; laying each out again with DirectWrite cost tens of microseconds per span per frame.
    std::unordered_map<std::string, float> widths_;
    std::string key_;
    std::size_t layouts_{};
    IDWriteFontFace *face_{};       // the overlay's font, for the height its capitals are drawn at
    std::unordered_map<int, int> caps_;  // by size in 1/16 pixel

    static BOOL CALLBACK pick(HWND hwnd, LPARAM param) {
        auto *self = reinterpret_cast<std::pair<DWORD, RECT> *>(param);
        DWORD pid{};
        GetWindowThreadProcessId(hwnd, &pid);
        RECT r{};
        if (pid == self->first && IsWindowVisible(hwnd) && GetClientRect(hwnd, &r) &&
            (r.right - r.left) * (r.bottom - r.top) > (self->second.right - self->second.left) * (self->second.bottom - self->second.top))
            self->second = r;
        return TRUE;
    }
    IDWriteTextFormat *format(int px) {
        if (auto it = formats_.find(px); it != formats_.end()) return it->second;
        IDWriteTextFormat *f{};
        if (!dw_ || FAILED(dw_->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                                 DWRITE_FONT_STRETCH_NORMAL, static_cast<float>(px), L"en-us", &f)))
            return nullptr;
        f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        if (formats_.size() > 32) {  // bounded cache
            for (auto &[_, old] : formats_) old->Release();
            formats_.clear();
        }
        return formats_[px] = f;
    }

    void openFace() {
        IDWriteFontCollection *fonts{};
        IDWriteFontFamily *family{};
        IDWriteFont *font{};
        UINT32 at{};
        BOOL found{};
        if (dw_ && SUCCEEDED(dw_->GetSystemFontCollection(&fonts)) && SUCCEEDED(fonts->FindFamilyName(L"Segoe UI", &at, &found)) &&
            found && SUCCEEDED(fonts->GetFontFamily(at, &family)) &&
            SUCCEEDED(family->GetFirstMatchingFont(DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STRETCH_NORMAL, DWRITE_FONT_STYLE_NORMAL, &font)))
            (void)font->CreateFontFace(&face_);
        if (font) font->Release();
        if (family) family->Release();
        if (fonts) fonts->Release();
    }
    /// Pixel rows an H takes at `px`, as drawn: hinting rounds them up or down, so 0.7 em is a pixel off at one size in
    /// five. Above 100 pixels the letters are drawn as plain outlines, unhinted.
    int measureCaps(float px) const {
        const int nominal = std::max(1, int(px * kCaps + .55f));
        if (!face_ || px < 6.5f || px >= 100.f) return px < 6.5f ? std::max(1, int(px * kCaps)) : nominal;
        const UINT32 letter = 'H';
        UINT16 glyph{};
        if (FAILED(face_->GetGlyphIndices(&letter, 1, &glyph))) return nominal;
        DWRITE_GLYPH_RUN run{};
        run.fontFace = face_;
        run.fontEmSize = px;
        run.glyphCount = 1;
        run.glyphIndices = &glyph;
        IDWriteGlyphRunAnalysis *drawn{};
        RECT ink{};
        const bool ok = SUCCEEDED(dw_->CreateGlyphRunAnalysis(&run, 1, nullptr, DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC,
                                                              DWRITE_MEASURING_MODE_NATURAL, 0, 0, &drawn)) &&
                        SUCCEEDED(drawn->GetAlphaTextureBounds(DWRITE_TEXTURE_CLEARTYPE_3x1, &ink)) && ink.top < 0;
        if (drawn) drawn->Release();
        return ok ? int(-ink.top) : nominal;
    }
    static constexpr float kBaseline = 2210.f / 2048;  ///< Segoe UI: from the top of the line to the baseline, in em
    static constexpr float kCaps = 1434.f / 2048;      ///< and its capitals' height

  public:
    HudText() {
        (void)DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown **>(&dw_));
        openFace();
    }
    HudText(const HudText &) = delete;
    HudText &operator=(const HudText &) = delete;
    ~HudText() {
        for (auto &[_, f] : formats_) f->Release();
        if (face_) face_->Release();
        if (dw_) dw_->Release();
    }
    /// Refreshes the game window size (once a second): the overlay covers its client area.
    void frame() {
        const auto now = GetTickCount64();
        if (now < nextWindow_) return;
        nextWindow_ = now + 1000;
        std::pair<DWORD, RECT> best{GetCurrentProcessId(), RECT{}};
        EnumWindows(pick, reinterpret_cast<LPARAM>(&best));
        const float bw = float(best.second.right - best.second.left), bh = float(best.second.bottom - best.second.top);
        if (bw >= 320 && bh >= 200 && (bw != w_ || bh != h_)) {
            w_ = bw;
            h_ = bh;
            widths_.clear();  // widths are fractions of the window
        }
    }
    /// A fixed window size (tools/hud-preview renders 720p to 1440p without a game window); frame() keeps it.
    void setWindow(float w, float h) {
        w_ = w;
        h_ = h;
        widths_.clear();
        nextWindow_ = ~0ull;
    }
    float pixelW() const { return 1.f / w_; }
    float pixelH() const { return 1.f / h_; }
    int rows(float y) const { return int(std::lround(y * h_)); }  ///< a height or a place, in whole pixels
    float snapX(float x) const { return std::round(x * w_) / w_; }
    float snapY(float y) const { return std::round(y * h_) / h_; }
    /// A width given as on a 16:9 screen, on this one: boxes hold text, and text follows the height. Whole pixels.
    float wide(float w) const { return snapX(w * (16.f / 9.f) * h_ / w_); }
    /// Thin lines, edges and shadows: 1 pixel up to 1440p, 2 at 2160p.
    float thin() const { return std::max(1.f, std::round(h_ / 1080.f - .1f)); }

    /// The rows the capitals of text at `size` take on screen.
    int capRows(float size) {
        const float px = std::max(6.f, size * h_);
        const int key = int(px * 16.f + .5f);
        if (const auto it = caps_.find(key); it != caps_.end()) return it->second;
        if (caps_.size() >= 512) caps_.clear();  // bounded: name tags and the countdown change size every frame
        return caps_[key] = measureCaps(px);
    }
    /// The y for drawText that stands text at `size` on pixel row `row` (the first row under its capitals).
    float onRow(int row, float size) const { return (float(row) - std::max(6.f, size * h_) * kBaseline) / h_; }
    /// The y for drawText that puts the capitals of text at `size` in the middle of the box from `top`, `height` tall:
    /// the space above and below them differs by one pixel at most.
    float capsIn(float top, float height, float size) {
        const int y0 = rows(top), room = rows(top + height) - y0, caps = capRows(size);
        return onRow(y0 + (room - caps) / 2 + caps, size);
    }
    /// The same for text without a box: its capitals centred on `centre`.
    float capsAt(float centre, float size) {
        const int caps = capRows(size);
        return onRow(int(std::lround(centre * h_ - float(caps) / 2)) + caps, size);
    }
    /// `utf8` cut to `room` with "..." when it is wider.
    std::string fit(std::string_view utf8, float size, float room) {
        if (width(utf8, size) <= room) return std::string(utf8);
        while (!utf8.empty()) {
            for (bool inside = true; inside && !utf8.empty(); utf8.remove_suffix(1))  // one whole character
                inside = (static_cast<unsigned char>(utf8.back()) & 0xC0) == 0x80;
            while (!utf8.empty() && utf8.back() == ' ') utf8.remove_suffix(1);
            std::string out = std::string(utf8) + "...";
            if (width(out, size) <= room) return out;
        }
        return "...";
    }
    /// Width of UTF-8 text drawn at `size` (fraction of the window height), as a fraction of the width.
    /// ViceHook draws at the exact size (size x height, not rounded); this measures at whole pixels (one format and
    /// cache entry per pixel size) and scales to the exact size, which DirectWrite's layout widths follow linearly.
    /// Measured at the rounded size alone, coloured words drifted apart or overlapped by up to 3 % of their width.
    float width(std::string_view utf8, float size) {
        if (utf8.empty()) return 0;
        const float exact = std::max(6.f, size * h_);
        const int px = std::max(6, int(exact + 0.5f));
        auto *fmt = format(px);
        if (!fmt) return float(utf8.size()) * size * 0.55f * h_ / w_;  // rough, if DirectWrite is missing
        key_.assign(reinterpret_cast<const char *>(&px), sizeof px);
        key_.append(utf8);
        const float scale = exact / float(px);
        if (auto it = widths_.find(key_); it != widths_.end()) return it->second * scale;
        const float measured = measure(utf8, px, fmt);
        if (widths_.size() >= 512) widths_.clear();  // bounded: countdowns and timers change every frame
        widths_.emplace(key_, measured);
        return measured * scale;
    }
    /// DirectWrite layouts created so far (each is one uncached measurement).
    std::size_t layouts() const { return layouts_; }
    /// For tests: the uncached measurement.
    float measureUncached(std::string_view utf8, float size) {
        if (utf8.empty()) return 0;
        const float exact = std::max(6.f, size * h_);
        const int px = std::max(6, int(exact + 0.5f));
        auto *fmt = format(px);
        return fmt ? measure(utf8, px, fmt) * exact / float(px) : 0.f;
    }

  private:
    float measure(std::string_view utf8, int px, IDWriteTextFormat *fmt) {
        ++layouts_;
        std::wstring wide(utf8.size(), L'\0');
        const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), wide.data(), int(wide.size()));
        if (n <= 0) return 0;
        IDWriteTextLayout *layout{};
        if (FAILED(dw_->CreateTextLayout(wide.c_str(), UINT32(n), fmt, 100000.f, float(px) * 2, &layout))) return 0;
        DWRITE_TEXT_METRICS m{};
        const bool ok = SUCCEEDED(layout->GetMetrics(&m));
        layout->Release();
        return ok ? m.widthIncludingTrailingWhitespace / w_ : 0;
    }
};

/// The overlay's text for everything the module draws on the script fiber: one window size, one set of measurements.
inline HudText &overlayText() {
    static HudText text;
    text.frame();
    return text;
}

}  // namespace sixm::larp
