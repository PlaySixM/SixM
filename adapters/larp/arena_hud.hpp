#pragma once
// SixM Arcade: the match HUD's drawing (docs/developers/ARENA.md): the clock at the top with up to four values beside it,
// the board on the right, the goal at the bottom, banner, toasts, countdown and keys. Square boxes, thick bars, words
// exactly in the middle of theirs. arena_match.hpp says what there is; tools/hud-preview draws the same without the game.
// Include after <main.h> (drawRect, drawText).
//
// Places at 16:9, clear of the game's compass (to .045), its cash (.86-.99, to .115), its map (to .192, from .795) and
// SixM's own clock and cash beside the map (from .869).
#include "arena_match.hpp"
#include "arena_symbols.hpp"
#include "hud_box.hpp"

namespace sixm::larp::matchhud {

inline constexpr std::uint32_t kBox = 0x110718DEu, kBoxStrong = 0x110718EEu, kWhite = 0xF4EFFF, kGrey = 0xB9B0CC, kPink = 0xFF3D8B, kGood = 0x5BE38A, kBad = 0xFF4E45,
                               kInfo = 0x35C9F0, kAmber = 0xFFB238;

inline std::uint32_t toneRgb(arena::wire::Tone t) { return t == arena::wire::Tone::good ? kGood : t == arena::wire::Tone::bad ? kBad : kInfo; }
/// A colour's own on a dark box; dark and base would not be seen there.
inline std::uint32_t inkOf(arena::Colour c) { return c == arena::Colour::base ? kPink : arenaGlow(c); }

/// The colour's symbol in a square of its colour: `h` tall.
inline void sign(const HudText &hud, arena::Colour c, float x, float y, float h, float alpha = 1) {
    if (arenaSymbol(c).empty()) return;
    const float w = h * hud.pixelW() / hud.pixelH();
    fillBox(hud, x, y, w, h, arenaGlow(c) << 8 | alphaByte(alpha));
    const float px = hud.pixelW(), py = hud.pixelH(), x0 = hud.snapX(x), y0 = hud.snapY(y), W = std::round(w / px), H = std::round(h / py);
    const float thick = std::max(1.f, std::round(H / 11));
    const std::uint32_t ink = 0x1A102C00u | alphaByte(alpha);
    // Every pixel once: strokes that cross would show through each other while it fades.
    for (int r = 0; r < int(H); ++r) {
        const float v = 1.28f - 2.56f * (float(r) + .5f) / H;
        int from = -1;
        for (int i = 0; i <= int(W); ++i) {
            bool on = false;
            if (i < int(W)) {
                const float u = 2.56f * (float(i) + .5f) / W - 1.28f, reach = 1.28f * thick / H;
                for (const auto &s : arenaSymbol(c)) {
                    const float dx = s.x1 - s.x0, dy = s.y1 - s.y0, k = std::clamp(((u - s.x0) * dx + (v - s.y0) * dy) / (dx * dx + dy * dy), 0.f, 1.f);
                    if (std::hypot(u - s.x0 - dx * k, v - s.y0 - dy * k) <= reach) {
                        on = true;
                        break;
                    }
                }
            }
            if (on && from < 0) from = i;
            if (!on && from >= 0) drawRect(x0 + float(from) * px, y0 + float(r) * py, float(i - from) * px, py, ink), from = -1;
        }
    }
}

inline std::string upper(std::string s) {
    for (auto &c : s)
        if (c >= 'a' && c <= 'z') c = char(c - 32);
    return s;
}

inline std::vector<std::string> twoLines(HudText &hud, const std::string &text, float size, float room) {
    return arenaLines(text, room, [&](std::string_view s) { return hud.width(s, size); });
}
inline float widest(HudText &hud, const std::vector<std::string> &lines, float size) {
    float w = 0;
    for (const auto &l : lines) w = std::max(w, hud.width(l, size));
    return w;
}

/// The clock and its values. Returns the row under them.
inline float top(HudText &hud, const ArenaMatch &m, std::int64_t ms, bool clockKnown) {
    const float y = hud.snapY(.056f), h = hud.snapY(.062f), bar = hud.snapY(.005f), gap = hud.wide(.003f);
    const float clockW = m.clock() ? hud.wide(.082f) : 0, labelS = .0125f, valueS = .023f;
    if (!m.top() && !m.clock()) return y;
    if (m.clock()) {
        const bool urgent = m.urgent(ms), beat = urgent && (m.clock()->ends - ms) % 1000 > 500;
        const float x = hud.snapX(.5f - clockW / 2);
        fillBox(hud, x, y, clockW, h, kBoxStrong);
        fillBox(hud, x, y + h - bar, clockW, bar, (urgent ? kBad : kPink) << 8 | 0xFF);
        const std::string t = clockKnown ? ArenaMatch::clockText(m.clock()->ends - ms) : "-:--";
        shadowed(hud, t.c_str(), .5f, hud.capsIn(y, h - bar, .038f), .038f, urgent ? (beat ? kBad : kWhite) : kWhite, 1, 1);
    }
    if (m.top()) {
        const auto &list = *m.top();
        // Left and right of the clock in turn: 1 | 2, or 1 2 | 3 4. Without a clock all in the middle.
        const std::size_t left = m.clock() ? (list.size() + 1) / 2 : list.size();
        const auto wide = [&](const auto &v) {
            return hud.snapX(std::clamp(std::max(hud.width(upper(v.label), labelS), hud.width(v.value, valueS)) + hud.wide(.018f), hud.wide(.062f), hud.wide(.125f)));
        };
        const auto box = [&](const auto &v, float x, float w) {
            fillBox(hud, x, y, w, h, kBox);
            fillBox(hud, x, y + h - bar, w, bar, 0xF4EFFF40u);
            const float mid = hud.snapX(x + w / 2), room = w - hud.wide(.010f);
            Column col(hud, y, .0105f, .0110f);
            shadowed(hud, hud.fit(upper(v.label), labelS, room).c_str(), mid, col.line(labelS), labelS, kGrey, 1, 1);
            shadowed(hud, hud.fit(v.value, valueS, room).c_str(), mid, col.line(valueS), valueS, kWhite, 1, 1);
        };
        if (!m.clock()) {
            float all = -gap;
            for (const auto &v : list) all += wide(v) + gap;
            float x = hud.snapX(.5f - all / 2);
            for (const auto &v : list) box(v, x, wide(v)), x += wide(v) + gap;
        } else {
            float x = hud.snapX(.5f - clockW / 2);
            for (std::size_t i = left; i-- > 0;) x -= wide(list[i]) + gap, box(list[i], x, wide(list[i]));
            x = hud.snapX(.5f - clockW / 2) + clockW + gap;
            for (std::size_t i = left; i < list.size(); ++i) box(list[i], x, wide(list[i])), x += wide(list[i]) + gap;
        }
    }
    return y + h;
}

inline void board(HudText &hud, const arena::wire::Hud::Board &b) {
    const float w = hud.wide(.205f), x = hud.snapX(.985f) - w, y = hud.snapY(.150f), bar = hud.snapY(.005f), rowH = hud.snapY(.0285f), titleH = b.title.empty() ? 0 : hud.snapY(.036f);
    const float pad = hud.wide(.008f), size = .0165f, right = x + w - pad;
    const float lead = titleH > 0 ? 0 : hud.snapY(.004f), foot = b.rows.empty() ? 0 : hud.snapY(titleH > 0 ? .003f : .004f);
    const float h = bar + titleH + lead + rowH * float(b.rows.size()) + foot;
    fillBox(hud, x, y, w, h, kBox);
    fillBox(hud, x, y, w, bar, kPink << 8 | 0xFF);
    if (titleH > 0) shadowed(hud, hud.fit(b.title, .0185f, w - 2 * pad).c_str(), x + pad, hud.capsIn(y + bar, titleH, .0185f), .0185f, kWhite);
    float placeW = 0;
    for (const auto &r : b.rows)
        if (r.place) placeW = std::max(placeW, hud.width(std::to_string(r.place), size));
    float ry = y + bar + titleH + lead;
    for (const auto &r : b.rows) {
        const float alpha = r.out ? .45f : 1;
        if (r.me) fillBox(hud, x, ry, w, rowH, 0xF4EFFF1Eu), fillBox(hud, x, ry, hud.wide(.0035f), rowH, kPink << 8 | 0xFF);
        float at = x + pad;
        const float ty = hud.capsIn(ry, rowH, size);
        if (placeW > 0) {
            if (r.place) shadowed(hud, std::to_string(r.place).c_str(), at + placeW, ty, size, r.place == 1 ? kAmber : kGrey, alpha, 2);
            at += placeW + hud.wide(.006f);
        }
        if (r.colour != arena::Colour::base) {
            const float s = hud.snapY(.0185f);
            sign(hud, r.colour, at, hud.snapY(ry + (rowH - s) / 2), s, alpha);
            at += s * hud.pixelW() / hud.pixelH() + hud.wide(.005f);
        }
        const std::string note = hud.fit(r.note, size, w * .42f);
        const float noteW = note.empty() ? 0 : hud.width(note, size) + hud.wide(.008f);
        shadowed(hud, hud.fit(r.name, size, right - noteW - at).c_str(), at, ty, size, kWhite, alpha);
        if (!note.empty()) shadowed(hud, note.c_str(), right, ty, size, r.me ? kWhite : kGrey, alpha, 2);
        if (r.out) {  // struck through: out of the round
            const float nameW = std::min(hud.width(r.name, size), right - noteW - at);
            fillBox(hud, at, hud.snapY(ry + rowH / 2), nameW, std::max(1.f, hud.thin()) * hud.pixelH(), 0xF4EFFF90u);
        }
        ry += rowH;
    }
}

inline void goal(HudText &hud, const arena::wire::Hud::Goal &g) {
    const float titleS = .0215f, textS = .0175f, pad = hud.wide(.014f), bar = hud.snapY(.006f);
    const float most = std::min(hud.wide(.32f), .92f - 2 * hud.wide(.302f) - 2 * pad);  // never as far as the panel beside the map
    const auto title = twoLines(hud, g.title, titleS, most), text = twoLines(hud, g.text, textS, most);
    const float w = hud.snapX(std::max({widest(hud, title, titleS), widest(hud, text, textS), g.progress >= 0 ? hud.wide(.24f) : hud.wide(.10f)}) + 2 * pad);
    float height = 0;
    for (const bool draw : {false, true}) {  // once for the height, then for real: its foot stays where it is
        const float y = hud.snapY(.955f) - height, x = hud.snapX(.5f - w / 2);
        if (draw) fillBox(hud, x, y, w, height, kBox), fillBox(hud, x, y, hud.wide(.004f), height, kPink << 8 | 0xFF);
        Column col(hud, y, .0120f, .0105f);
        for (const auto &line : title) {
            const float ly = col.line(titleS);
            if (draw) shadowed(hud, line.c_str(), .5f, ly, titleS, kWhite, 1, 1);
        }
        for (const auto &line : text) {
            const float ly = col.line(textS);
            if (draw) shadowed(hud, line.c_str(), .5f, ly, textS, title.empty() ? kWhite : kGrey, 1, 1);
        }
        const float foot = g.progress >= 0 ? bar : 0;  // the progress runs along the box's foot
        if (draw && foot > 0) {
            fillBox(hud, x, y + height - bar, w, bar, 0xF4EFFF30u);
            fillBox(hud, x, y + height - bar, w * std::clamp(g.progress, 0.f, 1.f), bar, kPink << 8 | 0xFF);
        }
        height = col.bottom() - y + foot;
    }
}

inline void banner(HudText &hud, const arena::wire::Hud::Banner &b, float alpha) {
    const std::uint32_t rgb = b.colour != arena::Colour::base ? inkOf(b.colour) : toneRgb(b.tone);
    const float titleS = .052f, textS = .023f, pad = hud.wide(.022f), bar = hud.snapY(.007f), y = hud.snapY(.240f), room = std::min(hud.wide(.44f), .95f - 2 * hud.wide(.205f) - 2 * hud.wide(.030f));  // under three toasts, clear of the board
    const std::string title = hud.fit(upper(b.title), titleS, room);
    const auto text = twoLines(hud, b.text, textS, room);
    const float ratio = hud.pixelW() / hud.pixelH(), signH = b.colour != arena::Colour::base ? hud.snapY(.052f) : 0;
    const float signW = signH > 0 ? hud.snapX(signH * ratio) + hud.wide(.012f) : 0, titleW = hud.width(title, titleS);
    const float w = hud.snapX(std::max(titleW + signW, widest(hud, text, textS)) + 2 * pad), x = hud.snapX(.5f - w / 2);
    Column col(hud, y + bar, .0200f, .0160f);
    const float titleY = title.empty() ? 0 : col.line(titleS), mid = col.under() - float(hud.capRows(titleS)) * hud.pixelH() / 2;
    std::vector<float> textY;
    for (std::size_t i = 0; i < text.size(); ++i) textY.push_back(col.line(textS));
    fillBox(hud, x, y, w, col.bottom() - y, 0x11071800u | alphaByte(.90f * alpha));
    fillBox(hud, x, y, w, bar, rgb << 8 | alphaByte(alpha));
    const float left = hud.snapX(.5f - (titleW + signW) / 2);
    if (signH > 0) sign(hud, b.colour, left, hud.snapY(mid - signH / 2), signH, alpha);
    shadowed(hud, title.c_str(), left + signW, titleY, titleS, signH > 0 || b.tone == arena::wire::Tone::info ? kWhite : rgb, alpha);
    for (std::size_t i = 0; i < text.size(); ++i) shadowed(hud, text[i].c_str(), .5f, textY[i], textS, 0xDDD5EC, alpha, 1);
}

inline void toasts(HudText &hud, const ArenaMatch &m, float under, std::uint64_t now) {
    const float size = .0175f, h = hud.snapY(.032f), pad = hud.wide(.010f), edge = hud.wide(.004f);
    float y = hud.snapY(under + .008f);
    for (auto it = m.toasts().rbegin(); it != m.toasts().rend(); ++it) {  // the newest nearest to the clock
        const float a = ArenaMatch::shown(now - it->at, ArenaMatch::toastMs);
        const std::string text = hud.fit(it->it.text, size, hud.wide(.36f));
        const float w = hud.snapX(hud.width(text, size) + 2 * pad + edge), x = hud.snapX(.5f - w / 2);
        fillBox(hud, x, y, w, h, 0x11071800u | alphaByte(.85f * a));
        fillBox(hud, x, y, edge, h, toneRgb(it->it.tone) << 8 | alphaByte(a));
        shadowed(hud, text.c_str(), x + edge + (w - edge) / 2, hud.capsIn(y, h, size), size, kWhite, a, 1);
        y += h + hud.thin() * 3 * hud.pixelH();
    }
}

inline void count(HudText &hud, const std::pair<std::string, float> &c) {
    if (c.first.empty()) return;
    const bool go = c.first == "GO";
    const float size = .13f, h = hud.snapY(.150f), w = hud.snapX(std::max(hud.width(c.first, size) + hud.wide(.05f), hud.wide(.10f))), x = hud.snapX(.5f - w / 2), y = hud.snapY(.40f), bar = hud.snapY(.010f);
    const float a = go ? 1 - std::max(0.f, c.second - .6f) / .4f : 1;
    fillBox(hud, x, y, w, h, 0x11071800u | alphaByte(.84f * a));
    fillBox(hud, x, y + h - bar, w, bar, 0xF4EFFF00u | alphaByte(.2f * a));
    fillBox(hud, x, y + h - bar, go ? w : w * (1 - c.second), bar, (go ? kGood : kPink) << 8 | alphaByte(a));  // the second runs out
    shadowed(hud, c.first.c_str(), .5f, hud.capsIn(y, h - bar, size), size, go ? kGood : kWhite, a, 1);
}

/// `caps`: the names on the keys for action and alt.
inline void keys(HudText &hud, const std::vector<arena::wire::Hud::KeyHint> &list, const char *const (&caps)[2]) {
    const float size = .0175f, h = hud.snapY(.036f), pad = hud.wide(.007f), capH = hud.snapY(.026f), right = hud.snapX(.985f);
    float y = hud.snapY(.955f) - h;
    for (auto it = list.rbegin(); it != list.rend(); ++it) {
        const char *cap = caps[it->key == arena::wire::Key::alt ? 1 : 0];
        const float capW = hud.snapX(std::max(hud.width(cap, .0165f) + hud.wide(.008f), capH * hud.pixelW() / hud.pixelH()));
        const std::string label = hud.fit(it->label, size, hud.wide(.20f));
        const float w = hud.snapX(capW + 3 * pad + hud.width(label, size)), x = right - w;
        fillBox(hud, x, y, w, h, kBox);
        keyCap(hud, cap, x + pad, hud.snapY(y + (h - capH) / 2), capW, capH, .0165f);
        shadowed(hud, label.c_str(), x + capW + 2 * pad, hud.capsIn(y, h, size), size, kWhite);
        y -= h + hud.thin() * 3 * hud.pixelH();
    }
}

/// All of it, once a frame. ms: the arena clock. True: it drew.
inline bool draw(HudText &hud, const ArenaMatch &m, std::int64_t ms, bool clockKnown, std::uint64_t now, const char *const (&caps)[2]) {
    if (!m.any()) return false;
    const float under = top(hud, m, ms, clockKnown);
    if (m.board()) board(hud, *m.board());
    if (m.goal() && !(m.goal()->title.empty() && m.goal()->text.empty() && m.goal()->progress < 0)) goal(hud, *m.goal());
    if (m.keys()) keys(hud, *m.keys(), caps);
    toasts(hud, m, under, now);
    const auto c = clockKnown ? m.counting(ms) : std::pair<std::string, float>{};
    if (m.banner()) banner(hud, *m.banner(), m.bannerShown(now));
    count(hud, c);
    return true;
}

}  // namespace sixm::larp::matchhud
