#pragma once
// The boxes SixM's hosts draw over the game, as plain drawing from plain values: minigolf's panel and score card, the
// pool table's box, the hover car's bar, the line under the death screen, the creator's cards and the loose lines at the
// bottom. The hosts (*_host.inl) decide when and with what; tools/hud-preview renders the same code without the game.
// Include after <main.h> (drawRect, drawText).
#include "golf_records.hpp"
#include "hud_box.hpp"
#include "pool_records.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace sixm::larp::boxes {

/// One loose line in the middle, over the world: spectating, the way to the server's spawn, the wait for a respawn.
inline void looseLine(const char *text, float x, float y, std::uint32_t rgb = 0xFFFFFFu) {
    readable(overlayText(), text, x, y, .019f, rgb, 1, 1);
}

// ---- death ---------------------------------------------------------------------------------------------------------
/// Under the game's own death screen: who did it, and that the respawn comes.
inline void deathCard(const char *title, const char *sub) {
    HudText &hud = overlayText();
    const float y = hud.snapY(.80f), bar = hud.snapY(.004f);
    Column col(hud, y + bar, .0170f, .0130f);
    const float titleY = col.line(.032f), subY = col.line(.019f);
    fillBox(hud, 0.f, y, 1.f, col.bottom() - y, 0x000000B4u);
    fillBox(hud, 0.f, y, 1.f, bar, 0xC81E1EFFu);
    shadowed(hud, title, .5f, titleY, .032f, 0xFFFFFF, 1, 1);
    shadowed(hud, sub, .5f, subY, .019f, 0xD8D8D8, 1, 1);
}

// ---- hover car -----------------------------------------------------------------------------------------------------
/// The flying car's bar: what it does, its speed and boost (charge 0..1). `hint`: the keys under it, null while flying.
inline void pilot(const char *label, float charge, const char *hint) {
    HudText &hud = overlayText();
    const float w = hud.wide(.27f), x = hud.snapX(.95f) - w, y = hud.snapY(.866f), h = hud.snapY(.044f), bar = hud.snapY(.005f), pad = hud.wide(.01f);
    fillBox(hud, x, y, w, h, 0x110718D8u);
    fillBox(hud, x, y + h - bar, w, bar, 0xFFFFFF20u);  // the whole boost, dim
    fillBox(hud, x, y + h - bar, w * std::clamp(charge, 0.f, 1.f), bar, 0xFF3D8BFFu);
    shadowed(hud, label, x + pad, hud.capsIn(y, h - bar, .018f), .018f, 0xFFFFFF);
    if (hint) {
        const float hy = y + h + 3 * hud.thin() * hud.pixelH(), hh = hud.snapY(.032f);
        fillBox(hud, x, hy, w, hh, 0x110718D8u);
        shadowed(hud, hint, x + pad, hud.capsIn(hy, hh, .014f), .014f, 0xFFFFFF);
    }
}

// ---- the character creator ---------------------------------------------------------------------------------------------
/// The intro's title card: the place, square and bold, a pink bar under it; "Enter: skip" in the corner.
inline void creatorIntro(const char *sub, float a) {
    HudText &hud = overlayText();
    const float band = hud.snapY(.07f), x = hud.snapX(.06f);
    fillBox(hud, 0.f, 0.f, 1.f, band, 0xFFu);  // letterbox
    fillBox(hud, 0.f, 1.f - band, 1.f, band, 0xFFu);
    Column col(hud, .728f, 0.f, .0150f);
    readable(hud, "LEONIDA", x, col.line(.075f), .075f, 0xFFFFFF, a);
    fillBox(hud, x, col.block(.008f), hud.wide(.16f), .008f, 0xFF3D8B00u | alphaByte(a));
    readable(hud, sub, x, col.line(.03f), .03f, 0xE6E6E6, a);
    const float size = .020f, capH = hud.snapY(.034f), skipW = hud.width("Skip", size), keyW = hud.snapX(hud.width("Enter", size) + hud.wide(.010f));
    const float skipX = .96f - skipW, keyY = hud.snapY(1.f - band + (band - capH) / 2);
    keyCap(hud, "Enter", skipX - hud.wide(.007f) - keyW, keyY, keyW, capH, size, .85f);
    shadowed(hud, "Skip", skipX, hud.capsIn(keyY, capH, size), size, 0xD0D0D0);
}
/// After a first save: the welcome card.
inline void creatorWelcome(const char *line, float a) {
    HudText &hud = overlayText();
    const float y = hud.snapY(.36f), barW = hud.wide(.12f);
    Column col(hud, y, .0460f, .0220f);
    const float titleY = col.line(.07f), barY = col.block(.007f), lineY = col.line(.032f);
    fillBox(hud, 0.f, y, 1.f, col.bottom() - y, unsigned(150 * a));
    readable(hud, "LEONIDA", .5f, titleY, .07f, 0xFFFFFF, a, 1);
    fillBox(hud, .5f - barW / 2, barY, barW, .007f, 0xFF3D8B00u | alphaByte(a));
    readable(hud, line, .5f, lineY, .032f, 0xE6E6E6, a, 1);
}
/// Then the first steps box, as wide as its longest line.
inline void creatorFirstSteps(float a) {
    HudText &hud = overlayText();
    static constexpr const char *lines[] = {"F8   SixM menu: your character, apartment, car", "F8 > Online > Controls   chat and player list keys",
                                            "Your look is kept by the server: everyone sees it", "Change it any time: F8 > Online > Character"};
    const float x = hud.snapX(.03f), y = hud.snapY(.30f), edge = hud.wide(.004f), pad = hud.wide(.012f), size = .021f;
    float w = 0;
    for (const char *l : lines) w = std::max(w, hud.width(l, size));
    w = hud.snapX(edge + 2 * pad + w);
    for (const bool draw : {false, true}) {  // once for the height, then for real
        Column col(hud, y, .0230f, .0190f);
        const float titleY = col.line(.03f);
        if (draw) shadowed(hud, "FIRST STEPS", x + edge + pad, titleY, .03f, 0xFFFFFF, a);
        col.space(.006f);
        for (const char *l : lines) {
            const float ly = col.line(size);
            if (draw) shadowed(hud, l, x + edge + pad, ly, size, l == lines[3] ? 0xC8C8C8 : 0xE6E6E6, a);
        }
        if (draw) break;
        fillBox(hud, x, y, w, col.bottom() - y, 0x11071800u | unsigned(0xDB * a));
        fillBox(hud, x, y, edge, col.bottom() - y, 0xFF3D8B00u | alphaByte(a));
    }
}

// ---- minigolf (square panel, thick bars) ---------------------------------------------------------------------------------
namespace golfing {
inline constexpr std::uint32_t kWhite = 0xF2F2F2, kYellow = 0xF2C230, kGreen = 0x5BE38A, kGrey = 0xB3B3B3, kRed = 0xE5484D;
inline void text(HudText &hud, const char *t, float x, float y, float size, std::uint32_t rgb, int align = 0) { shadowed(hud, t, x, y, size, rgb, 1, align); }
/// The course, the players or the hole, and whose putt it is; what the last shot did for 5 s.
inline void panel(const GolfView &v, std::uint64_t now) {
    HudText &hud = overlayText();
    const float w = hud.wide(.21f), x = hud.snapX(.985f) - w, y = hud.snapY(.30f), bar = hud.snapY(.006f), pad = hud.wide(.01f);
    const float left = x + pad, right = x + w - pad, room = w - 2 * pad;
    const auto seconds = [&](std::uint64_t until) { return std::to_string((until - now + 999) / 1000) + "s"; };
    for (const bool draw : {false, true}) {  // once for the height, then for real
        Column col(hud, y + bar, .0165f, .0145f);
        const auto line = [&](const std::string &words, float size, std::uint32_t rgb, const std::string &end = {}, std::uint32_t endRgb = kWhite) {
            const float ly = col.line(size);
            if (!draw) return;
            const float endW = end.empty() ? 0.f : hud.width(end, size) + pad;
            text(hud, hud.fit(words, size, room - endW).c_str(), left, ly, size, rgb);
            if (!end.empty()) text(hud, end.c_str(), right, ly, size, endRgb, 2);
        };
        char words[96];
        line(v.course[0] ? v.course : "Minigolf", .022f, kWhite);
        if (v.lobby) {
            std::snprintf(words, sizeof words, "Players %d / %d", v.lobbyPlayers, v.lobbyMax);
            line(words, .020f, kGrey, v.lobbyEndsAt > now ? seconds(v.lobbyEndsAt) : std::string(), kYellow);
        } else {
            std::snprintf(words, sizeof words, "HOLE %d/%d   PAR %d", v.hole, v.holes, v.par);
            line(words, .022f, kYellow);
            if (v.turn) {
                if (v.myTurn) std::snprintf(words, sizeof words, "YOUR PUTT   STROKE %d", v.stroke);
                else std::snprintf(words, sizeof words, "%s   STROKE %d", v.shooter, v.stroke);
                line(words, .020f, v.myTurn ? kGreen : kWhite, v.deadlineAt > now ? seconds(v.deadlineAt) : std::string(),
                     v.deadlineAt > now && v.deadlineAt - now < 10000 ? kRed : kGrey);
            }
            if (v.shotAt && now - v.shotAt < 5000) {
                const char *why = std::strcmp(v.shotReason, "out") == 0 ? "out of bounds +1" :
                                  std::strcmp(v.shotReason, "timeout") == 0 ? "out of time" :
                                  std::strcmp(v.shotReason, "implausible") == 0 ? "not accepted" :
                                  std::strcmp(v.shotReason, "max") == 0 ? "picked up" : v.shotHoled ? "in the hole" : "";
                std::snprintf(words, sizeof words, "%s: %s", v.shotBy, why);
                if (*why) line(words, .018f, v.shotHoled ? kGreen : kGrey);
            }
        }
        if (draw) break;
        fillBox(hud, x, y, w, col.bottom() - y, 0x110718D8u);
        fillBox(hud, x, y, w, bar, 0xFF3D8BFFu);
    }
}
/// Your putt: the power bar while E is held (`power` 0..1), else the line that says what to do.
inline void putt(bool charging, bool atBall, float power) {
    HudText &hud = overlayText();
    if (charging) {
        const float w = hud.wide(.20f), h = hud.snapY(.022f), x = hud.snapX(.5f - w / 2), y = hud.snapY(.80f), edge = hud.snapY(.004f);
        const float side = edge * hud.pixelW() / hud.pixelH();
        fillBox(hud, x - side, y - edge, w + 2 * side, h + 2 * edge, 0x110718D8u);
        fillBox(hud, x, y, w * std::clamp(power, 0.f, 1.f), h, (power > .85f ? 0xE5484DFFu : 0x5BE38AFFu));
        readable(hud, "Release to putt", .5f, y + .032f, .020f, kWhite, 1, 1);
    } else {
        readable(hud, atBall ? "Face the hole. Hold E for power, release to putt" : "Your putt: go to your ball", .5f, .82f, .022f, kWhite, 1, 1);
    }
}
/// The score card after a hole and at the end: one height for every row, everything in a row on one line.
inline void card(const GolfView &v, std::uint64_t now) {
    const bool show = v.cardAt && (v.cardFinal ? now - v.cardAt < 30000 : now - v.cardAt < 7000);
    if (!show || v.rowCount == 0) return;
    HudText &hud = overlayText();
    const int holes = std::clamp(v.holes, 1, int(GolfView::maxHoles));
    const std::uint32_t players = std::min<std::uint32_t>(v.rowCount, GolfView::maxPlayers);
    const float cell = hud.wide(holes > 9 ? .026f : .036f), nameW = hud.wide(.14f), totalW = hud.wide(.06f), cashW = v.cardFinal ? hud.wide(.09f) : 0.f;
    const float pad = hud.wide(.01f), w = nameW + cell * float(holes) + totalW + cashW + 2 * pad, rowH = hud.snapY(.034f), bar = hud.snapY(.006f);
    const float edge = hud.snapY(.008f), x = hud.snapX(.5f - w / 2), y = hud.snapY(.26f), size = .019f;
    fillBox(hud, x, y, w, bar + 2 * edge + rowH * float(players + 2), 0x110718E6u);
    fillBox(hud, x, y, w, bar, 0xFF3D8BFFu);
    float ry = y + bar + edge;
    const auto put = [&](const char *t, float at, float textSize, std::uint32_t rgb, int align) { text(hud, t, at, hud.capsIn(ry, rowH, textSize), textSize, rgb, align); };
    const auto centre = [&](int i) { return x + pad + nameW + cell * (float(i) + .5f); };
    const float totalX = x + pad + nameW + cell * float(holes) + totalW / 2;
    put(v.cardFinal ? "FINAL SCORECARD" : "SCORECARD", x + pad, .020f, kYellow, 0);
    ry += rowH;
    char words[48];
    put("PAR", x + pad, size, kGrey, 0);
    int parTotal = 0;
    for (int i = 0; i < holes; ++i) {
        std::snprintf(words, sizeof words, "%d", int(v.par_[std::size_t(i)]));
        parTotal += v.par_[std::size_t(i)];
        put(words, centre(i), size, kGrey, 1);
    }
    std::snprintf(words, sizeof words, "%d", parTotal);
    put(words, totalX, size, kGrey, 1);
    for (std::uint32_t r = 0; r < players; ++r) {
        const auto &row = v.rows[r];
        ry += rowH;
        if (row.you) fillBox(hud, x + pad / 2, ry, w - pad, rowH, 0xFFFFFF14u);
        if (row.position > 0) std::snprintf(words, sizeof words, "%d. %s", int(row.position), row.name);
        else std::snprintf(words, sizeof words, "%s", row.name);
        put(hud.fit(words, size, nameW).c_str(), x + pad, size, row.you ? kYellow : kWhite, 0);
        for (int i = 0; i < holes; ++i) {
            const int s = row.strokes[std::size_t(i)];
            if (!s) continue;
            std::snprintf(words, sizeof words, "%d", s);
            const int par = v.par_[std::size_t(i)];
            put(words, centre(i), size, s < par ? kGreen : s > par ? kRed : kWhite, 1);
        }
        std::snprintf(words, sizeof words, "%d", int(row.total));
        put(words, totalX, size, kWhite, 1);
        if (v.cardFinal && row.cash >= 0) {
            std::snprintf(words, sizeof words, row.cash > 0 ? "$%d" : "-", int(row.cash));
            put(words, x + w - pad, size, row.cash > 0 ? kGreen : kGrey, 2);
        }
    }
}
}  // namespace golfing

// ---- pool ------------------------------------------------------------------------------------------------------------
/// The match's box: the two players (the shooter in yellow), their groups, the state line, the server's last line (or
/// `why`, the module's own) and, on your shot, the keys. `keys`: aim and shoot with the keyboard; else on the menu's page.
/// The box is as tall as its lines.
inline void pool(const PoolState &st, const char *why, std::uint64_t now, bool mine, bool charging, float power, bool keys) {
    HudText &hud = overlayText();
    constexpr std::uint32_t kGold = 0xF0C419, kWhite = 0xFFFFFF, kGrey = 0xC8C8C8;
    const float x = hud.snapX(.012f), y = hud.snapY(.30f), w = hud.wide(.25f), pad = hud.wide(.008f), bar = hud.snapY(.005f), room = w - 2 * pad;
    char state[96];
    if (st.phase == PoolState::waiting) {
        if (st.nearby.autoAt && st.nearby.autoWith[0] && st.nearby.autoAt > now)
            std::snprintf(state, sizeof state, "%.31s joins in %u s", st.nearby.autoWith, unsigned((st.nearby.autoAt - now + 999) / 1000));
        else
            std::snprintf(state, sizeof state, "Waiting for an opponent at this table");
    } else if (st.phase == PoolState::aiming) {
        const unsigned left = st.turnEndsAt > now ? unsigned((st.turnEndsAt - now) / 1000) : 0;
        if (mine && charging) std::snprintf(state, sizeof state, "YOUR SHOT   %u:%02u   power %d%%", left / 60, left % 60, int(power * 100.f + 0.5f));
        else if (mine) std::snprintf(state, sizeof state, "YOUR SHOT   %u:%02u", left / 60, left % 60);
        else std::snprintf(state, sizeof state, "%s's shot   %u:%02u", st.names[st.shooter == 2 ? 1 : 0], left / 60, left % 60);
    } else if (st.phase == PoolState::rolling) {
        std::snprintf(state, sizeof state, "Rolling...");
    } else {
        std::snprintf(state, sizeof state, "%s", st.winner && st.winner == st.you ? "YOU WIN" : st.winner && st.you ? "YOU LOSE" : "GAME OVER");
    }
    for (const bool draw : {false, true}) {  // once for the height, then for real
        Column col(hud, y + bar, .0125f, .0125f);
        const auto line = [&](const char *words, float size, std::uint32_t rgb) {
            const float ly = col.line(size);
            if (draw) shadowed(hud, hud.fit(words, size, room).c_str(), x + pad, ly, size, rgb);
        };
        line("8-BALL", .020f, kGold);
        for (int i = 0; i < 2; ++i) {
            char words[96];
            const char *group = st.groups[i] == 1 ? "solids" : st.groups[i] == 2 ? "stripes" : "open";
            const char *name = st.names[i][0] ? st.names[i] : (i == 1 && st.phase == PoolState::waiting ? "waiting for a player" : "-");
            if (st.groups[i]) std::snprintf(words, sizeof words, "%s%s   %s %u left", name, st.you == unsigned(i + 1) ? " (you)" : "", group, st.left[i]);
            else std::snprintf(words, sizeof words, "%s%s", name, st.you == unsigned(i + 1) ? " (you)" : "");
            const bool shooting = (st.phase == PoolState::aiming || st.phase == PoolState::rolling) && st.shooter == unsigned(i + 1);
            line(words, .018f, shooting ? kGold : kWhite);
        }
        line(state, .018f, kWhite);
        if (st.text[0]) line(st.text, .015f, kGrey);
        else if (why[0]) line(why, .015f, kGrey);
        if (mine) {
            if (charging) {  // the power bar
                const float by = col.block(.012f);
                if (draw) {
                    fillBox(hud, x + pad, by, room, .012f, 0x303036FFu);
                    fillBox(hud, x + pad, by, room * std::clamp(power, 0.f, 1.f), .012f, 0xF0C419FFu);
                }
            } else {
                line(keys ? "Left/Right aim (Shift: fine)   hold E: power, let go: shoot" : "Aim and Shoot on this page (F8 > Online > Pool)", .0145f, kGold);
            }
            line("F8 > Online > Pool: spin, English, camera, leave", .0125f, kGrey);
        }
        if (draw) break;
        fillBox(hud, x, y, w, col.bottom() - y, 0x101014E0u);
        fillBox(hud, x, y, w, bar, 0xF0C419FFu);
    }
}

}  // namespace sixm::larp::boxes
