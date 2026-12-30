#pragma once
// How SixM draws a box and the words in it, for everything drawn over the game (0.2.47): boxes on whole pixels, words
// centred by HudText::capsIn, one shadow. Include after <main.h> (drawRect, drawText).
#include "hud_text.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sixm::larp {

/// A rectangle with its edges on whole pixels: no grey half lines, and the words in it are centred in what is seen.
inline void fillBox(const HudText &hud, float x, float y, float w, float h, std::uint32_t rgba) {
    const float x0 = hud.snapX(x), y0 = hud.snapY(y);
    drawRect(x0, y0, hud.snapX(x + w) - x0, hud.snapY(y + h) - y0, rgba);
}
inline unsigned alphaByte(float alpha) { return unsigned(std::clamp(alpha, 0.f, 1.f) * 255); }

/// Words on a dark box: a thin drop shadow (2026-12-14: the four-way outline looked heavy).
inline void shadowed(const HudText &hud, const char *text, float x, float y, float size, std::uint32_t rgb, float alpha = 1, int align = 0) {
    const unsigned a = alphaByte(alpha);
    if (!a || !text || !*text) return;
    drawText(text, x + hud.thin() * hud.pixelW(), y + hud.thin() * hud.pixelH(), size, a * 3 / 4, align);
    drawText(text, x, y, size, (rgb << 8) | a, align);
}
/// Words straight over the world (0.2.40: not readable on sunlit ground; the same on snow): a thin see-through edge
/// and a small soft shadow, so the inside of the letters stays open. Small lines belong on a box (native_hud.hpp).
inline void readable(const HudText &hud, const char *text, float x, float y, float size, std::uint32_t rgb, float alpha = 1, int align = 0) {
    const unsigned a = alphaByte(alpha);
    if (!a || !text || !*text) return;
    const float px = hud.thin() * hud.pixelW(), py = hud.thin() * hud.pixelH();
    drawText(text, x + px, y + py, size, a * 7 / 20, align);
    for (const auto [dx, dy] : {std::pair{-1.f, 0.f}, {1.f, 0.f}, {0.f, -1.f}, {0.f, 1.f}})
        drawText(text, x + dx * px, y + dy * py, size, a / 2, align);
    drawText(text, x, y, size, (rgb << 8) | a, align);
}
/// A light key cap from (x, y), with the key's name in the middle.
inline void keyCap(HudText &hud, const char *key, float x, float y, float w, float h, float size, float alpha = 1) {
    fillBox(hud, x, y, w, h, 0xF2F2F200u | alphaByte(alpha));
    drawText(key, hud.snapX(x) + (hud.snapX(x + w) - hud.snapX(x)) / 2, hud.capsIn(y, h, size), size, 0x0B0B0D00u | alphaByte(alpha), 1);
}

/// Lines of text one under another in a box, spaced by what is seen: `pad` from the box's top to the first capitals
/// and from the last line to the bottom, `gap` between one line and the next one's capitals.
class Column {
  public:
    Column(HudText &hud, float top, float pad, float gap) : hud_(hud), at_(hud.rows(top) + hud.rows(pad)), pad_(hud.rows(pad)), gap_(hud.rows(gap)) {}
    /// The y for drawText of the next line at `size`.
    float line(float size) {
        next();
        at_ += hud_.capRows(size);
        return hud_.onRow(at_, size);
    }
    /// The top of something else in the column, `height` tall (a bar).
    float block(float height) {
        next();
        const float top = float(at_) * hud_.pixelH();
        at_ += hud_.rows(height);
        return top;
    }
    void space(float more) { at_ += hud_.rows(more); }
    /// The row under the last line: its baseline.
    float under() const { return float(at_) * hud_.pixelH(); }
    /// Where the box ends.
    float bottom() const { return float(at_ + pad_) * hud_.pixelH(); }

  private:
    void next() {
        if (!first_) at_ += gap_;
        first_ = false;
    }
    HudText &hud_;
    int at_, pad_, gap_;
    bool first_{true};
};

}  // namespace sixm::larp
