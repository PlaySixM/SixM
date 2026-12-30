#pragma once
// SixM Online, drawn in game by the SixM module (ViceHook's overlay, the same text as the name tags and the feed):
//   * the multiplayer panel beside the minimap: SixM's mark, a large microphone, the time, the date, ping with
//     signal bars and cash with a "+$X" pop;
//   * the lobby status right above it: SixM's mark with the server and the players, or the state while joining (with a
//     failed join's reason) and at the end. Not at the top: the game has its ammo, stars and cash on the right there
//     and its compass in the middle (game test 12-24: the bar hid the ammo);
//   * the key hint (top left) for the first 12 s after joining.
// What they say is in hud_panel.hpp; this places and draws it. Include after <main.h> (drawRect, drawText,
// createTexture, drawImage, getGameBase) and hud_text.hpp.
#include "shared/service.hpp"
#include "hud_box.hpp"
#include "hud_icons.hpp"
#include "hud_panel.hpp"
#include "hud_text.hpp"
#include "native_cash.hpp"
#include "observation_channel.hpp"
#include "../../shared/text_wrap.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace sixm::larp {

class NativeHud {
    // SixM Online palette (the same as the presenter's and the F8 menu's): text, money and good (one green), fair,
    // poor, dim.
    static constexpr std::uint32_t kWhite = 0xF2F2F2, kMoney = 0x5BE38A, kGood = 0x5BE38A, kFair = 0xF2C230,
                                   kPoor = 0xE5484D, kGrey = 0xB3B3B3;
    // SixM's brand: the one hot-pink accent edge (#FF3D8B, as the presenter and the F8 menu draw it), its dim text,
    // and the sunset of its logo and banner (purple sky, magenta, pink horizon, orange, the sun's gold).
    static constexpr std::uint32_t kPink = 0xFF3D8B, kDim = 0xB9A8C3;
    static constexpr std::uint32_t kSunset[5] = {0x6A1C78, 0xB8217F, 0xEF3B72, 0xFF7A3C, 0xFFB444};
    enum Texture { idle, talking, off, muted, textureCount };
    std::array<int, textureCount> textures_{-1, -1, -1, -1};
    bool texturesTried_{};
    voice::StatusRecord voice_{};
    bool voiceFresh_{};
    std::uint64_t nextVoice_{}, nextCash_{}, connectedAt_{};
    hud::CashPop cash_;
    std::map<std::pair<std::string, int>, float> widths_;  // measured text, by size in pixels
    float panelW_{};  // the strip under the server bar, without what a money change adds
    float measuredFor_{};
    bool fed_{};  // tools/hud-preview: a fixed voice status and cash instead of the client's record and the game
    // SixM Online (0.2.42 loot fix): the server's cash (PresentationRecord::serverCash, -1 unknown) is the money shown;
    // where the loot float is on, the game's own wallet only holds the float and is never shown.
    std::int64_t serverCash_{-1};
    bool floatOn_{};

    static std::uint32_t toneColour(hud::Tone t) {
        return t == hud::Tone::good ? kGood : t == hud::Tone::fair ? kFair : t == hud::Tone::poor ? kPoor : kGrey;
    }
    float width(HudText &hud, const std::string &text, float size) {
        if (measuredFor_ != hud.pixelW()) {  // the window changed size
            widths_.clear();
            measuredFor_ = hud.pixelW();
        }
        const auto key = std::make_pair(text, int(size * 10000));
        if (auto it = widths_.find(key); it != widths_.end()) return it->second;
        if (widths_.size() > 256) widths_.clear();
        return widths_[key] = hud.width(text, size);
    }
    /// On a box (hud_box.hpp).
    static void outlined(HudText &hud, const std::string &text, float x, float y, float size, std::uint32_t rgb, float alpha, int align) {
        shadowed(hud, text.c_str(), x, y, size, rgb, alpha, align);
    }
    /// The server bar's own width while playing.
    float liveBar(HudText &hud, const PresentationRecord::Hud &h) {
        const auto c = hud::card(h);
        if (!c.live) return 0;
        const float textS = .0132f, tagS = std::max(.0122f, 10 * hud.pixelH());
        return std::min(.15f, brandWidth(hud, tagS) + .020f + width(hud, c.server, textS) + width(hud, hud::playersText(h.players, h.capacity), textS) +
                                  2 * hud.wide(.007f));
    }
    // The microphone images, made once per game run in %LOCALAPPDATA%\SixM\hud (ViceHook loads textures from files).
    void loadTextures() {
        if (texturesTried_) return;
        texturesTried_ = true;
        std::filesystem::path dir;
        if (const char *local = std::getenv("LOCALAPPDATA"); local && *local) dir = std::filesystem::path(local) / SIXM_SERVICE_FOLDER / "hud";
        else return;
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        struct Variant { Texture t; const char *file; hud::MicIcon kind; std::uint32_t rgb, slash; };
        const Variant variants[] = {{idle, "mic-idle-v1.png", hud::MicIcon::plain, kWhite, 0},
                                    {talking, "mic-talking-v1.png", hud::MicIcon::plain, 0x5BE38A, 0},
                                    {off, "mic-off-v1.png", hud::MicIcon::slashed, kGrey, kWhite},
                                    {muted, "mic-muted-v1.png", hud::MicIcon::slashed, kGrey, kPoor}};
        for (const auto &v : variants) {
            const auto path = dir / v.file;
            if (!std::filesystem::exists(path, ec)) {
                const auto bytes = hud::encodePng(hud::microphone(v.kind, v.rgb, v.slash));
                std::ofstream out(path, std::ios::binary);
                out.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
                if (!out) continue;
            }
            const auto utf8 = path.u8string();
            textures_[v.t] = createTexture(reinterpret_cast<const char *>(utf8.c_str()));
        }
    }
    // A plain microphone from rectangles, if the images could not be made.
    void rectMic(HudText &hud, float x, float y, float h, std::uint32_t rgb, bool slashed, float alpha) {
        const float u = h / 16.f, uw = u * hud.pixelW() / hud.pixelH();
        const std::uint32_t c = (rgb << 8) | unsigned(alpha * 255), dark = unsigned(alpha * 200);
        auto r = [&](float gx, float gy, float gw, float gh, std::uint32_t col) { drawRect(x + gx * uw, y + gy * u, gw * uw, gh * u, col); };
        r(4.5f, -.5f, 7, 11, dark); r(5, 0, 6, 10, c);           // capsule
        r(2, 6, 1.5f, 5, c); r(12.5f, 6, 1.5f, 5, c); r(2, 11, 12, 1.5f, c);  // holder
        r(7.25f, 12.5f, 1.5f, 2, c); r(4, 14.5f, 8, 1.5f, c);   // stem and base
        if (slashed)
            for (int i = 0; i < 16; ++i) r(float(i), float(i), 1.6f, 1.6f, (kPoor << 8) | unsigned(alpha * 255));
    }
    void drawMic(HudText &hud, hud::Mic state, float x, float y, float h) {
        loadTextures();
        const Texture t = state == hud::Mic::talking ? talking : state == hud::Mic::off ? off : state == hud::Mic::muted ? muted : idle;
        const float alpha = state == hud::Mic::idle ? .82f : 1.f;
        const float w = h * hud.pixelW() / hud.pixelH();
        if (textures_[t] >= 0) drawImage(textures_[t], x, y, w, h, alpha);
        else rectMic(hud, x, y, h, state == hud::Mic::talking ? 0x5BE38A : kWhite, state == hud::Mic::off || state == hud::Mic::muted, alpha);
    }
    // The sunset, left to right, in narrow strips (ViceHook draws flat rectangles only).
    static void sunset(const HudText &hud, float x, float y, float w, float h, unsigned alpha = 0xFF) {
        constexpr int strips = 32;
        const float sw = w / strips;
        for (int i = 0; i < strips; ++i) {
            const float t = (float(i) + .5f) / strips * 4.f;
            const int k = std::min(3, int(t));
            const float f = t - float(k);
            std::uint32_t c = 0;
            for (int sh = 0; sh <= 16; sh += 8) {
                const float a = float((kSunset[k] >> sh) & 0xFF), b = float((kSunset[k + 1] >> sh) & 0xFF);
                c |= std::uint32_t(a + (b - a) * f + .5f) << sh;
            }
            fillBox(hud, x + sw * float(i), y, sw, h, (c << 8) | alpha);  // whole pixels: no seams
        }
    }
    // SixM's mark: the wordmark in white, its capitals centred, on a sunset tag (the F8 menu's header in small).
    // h: the tag's height. Returns its width.
    float brandWidth(HudText &hud, float textSize) { return hud.snapX(width(hud, "SixM", textSize) + hud.wide(.0052f)); }
    float brand(HudText &hud, float x, float y, float h, float textSize) {
        const float w = brandWidth(hud, textSize);
        sunset(hud, x, y, w, h);
        const float ty = hud.capsIn(y, h, textSize);
        drawText("SixM", x + w / 2 + hud.pixelW(), ty + hud.pixelH(), textSize, 0x110718B0u, 1);
        drawText("SixM", x + w / 2, ty, textSize, 0xFFFFFFFFu, 1);
        return w;
    }
    // Signal bars at height h: bar and gap widths in whole pixels, in step with the text.
    static float barPixels(HudText &hud, float h) { return std::max(3.f, std::round(h / hud.pixelH() * .28f)); }
    static float barsWidth(HudText &hud, float h) {
        const float b = barPixels(hud, h);
        return (4 * b + 3 * std::max(1.f, std::round(b / 2))) * hud.pixelW();
    }
    // Four ascending signal bars, bottom aligned at y + h, on whole pixels.
    static void bars(HudText &hud, float x, float y, float h, int lit, std::uint32_t rgb) {
        const float b = barPixels(hud, h);
        const float bw = b * hud.pixelW(), gap = std::max(1.f, std::round(b / 2)) * hud.pixelW(), px = hud.pixelW(), py = hud.pixelH();
        x = hud.snapX(x);
        for (int i = 0; i < 4; ++i) {
            const float bh = std::max(py, hud.snapY(h * float(i + 1) / 4.f)), bx = x + float(i) * (bw + gap), by = y + h - bh;
            drawRect(bx - px, by - py, bw + 2 * px, bh + 2 * py, 0x000000A0u);
            drawRect(bx, by, bw, bh, i < lit ? (rgb << 8) | 0xFFu : 0xFFFFFF48u);
        }
    }
    // Words onto lines no wider than `max`, at most `lines`, the last ending in "..." when cut (shared/text_wrap.hpp).
    std::vector<std::string> wrap(HudText &hud, const std::string &text, float size, float max, std::size_t lines) {
        sixm::wrap::Options o;
        o.maxWidth = max;
        o.maxLines = lines;
        return sixm::wrap::lines(text, o, [&](std::string_view plain) { return hud.width(plain, size); });
    }

  public:
    /// For tools/hud-preview: draw this voice status (nullptr: none) and cash (-1: unknown) instead of reading them.
    void feed(const voice::StatusRecord *v, std::int64_t cash, std::uint64_t now) {
        fed_ = true;
        voiceFresh_ = v != nullptr;
        if (v) voice_ = *v;
        cash_.update(cash, now);
    }
    /// The money to show (call before draw): the server's cash (-1 unknown) and whether the game's wallet holds only the
    /// loot float (then the game's wallet is never shown).
    void money(std::int64_t serverCash, bool floatOn) {
        serverCash_ = serverCash;
        floatOn_ = floatOn;
    }
    /// Reads the client's voice status (at most every 100 ms) and the cash (every 250 ms): the server's where it said
    /// it, else the game's own wallet.
    void update(std::uint64_t now, bool connected, bool inWorld) {
        if (!fed_ && now >= nextVoice_) {
            nextVoice_ = now + 100;
            RecordChannel<voice::StatusRecord> channel;  // the client owns it; opened for this read only
            voice::StatusRecord s{};
            voiceFresh_ = channel.open(GetCurrentProcessId(), false) && channel.transfer(s, false) &&
                          s.version == voice::StatusRecord::currentVersion && s.pid == GetCurrentProcessId() && s.stamp &&
                          s.stamp <= now && now - s.stamp <= 2000;
            if (voiceFresh_) voice_ = s;
        }
        if (!fed_ && connected && inWorld && now >= nextCash_) {
            nextCash_ = now + 250;
            std::int64_t v = serverCash_;
            if (v < 0 && !floatOn_ && !native_cash::read(getGameBase(), &v)) v = -1;
            cash_.update(v, now);
        }
        if (!connected) {
            connectedAt_ = 0;
            if (!fed_) cash_.update(-1, now);
        } else if (!connectedAt_) {
            connectedAt_ = now;
        }
    }

    /// Draws what the Hud block asks for. inWorld: the local character is there (not a loading screen). minimap: the
    /// game shows its minimap now (in a vehicle; on foot the game hides it), so the panel sits beside it.
    /// noStatus: the server hides the panel and the bar with its name ([client.hud] hide = "status"); joining and
    /// connection problems are always said. Returns whether it drew (the frame loop keeps drawing then).
    bool draw(HudText &hud, const PresentationRecord::Hud &h, bool inWorld, bool dark, bool minimap, std::uint64_t now, bool noStatus = false) {
        // r3 review fix 5: a connection problem (reconnecting) is still the session: the panel stays.
        const bool connected = h.link == hud::connected || h.link == hud::reconnecting;
        update(now, connected, inWorld);
        bool drew = false;
        const voice::StatusRecord *v = voiceFresh_ ? &voice_ : nullptr;
        const float ratio = hud.pixelW() / hud.pixelH();  // a square of height s is s * ratio wide
        const float aspect = hud.pixelH() / hud.pixelW();  // width / height of the game window
        const float x0 = hud.snapX(0.014f + 0.178f * std::clamp(1.7778f / aspect, 0.55f, 1.35f));  // right of the minimap
        const float top = hud.snapY(.872f);
        // ---- the panel (bottom left): compact, always to the right of the minimap (smaller, tighter). The game also
        // shows its minimap on foot (a GPS route, a mission), and no native says when, so the panel never takes its place
        // (15 Dec: the panel drawn over the minimap). ----
        if (connected && !noStatus && hud::onScreen(true, inWorld, dark)) {
            drew = true;
            (void)minimap;
            const hud::Mic mic = hud::micState(v);
            // A quiet strip behind the lines, under the server bar and as wide: small words are not readable straight
            // over snow, and an outline strong enough fills the gaps between the digits.
            const float pad = hud.wide(.007f), panel = hud.snapY(top - .003f);
            const float left = x0 + pad;
            float x1 = left;
            // Small text never goes under 10 pixels (720p).
            const float floor10 = 10 * hud.pixelH();
            // The microphone's column: as wide as its widest caption, the icon and the caption centred in it, so the
            // time, date and cash keep their place whatever the microphone says.
            const float captionS = std::max(.0105f, floor10);
            float micW = 0;
            if (mic != hud::Mic::hidden) {
                const float micH = .034f;
                micW = std::max(micH * ratio, width(hud, hud::micCaption(mic, v).c_str(), captionS));
                for (const auto w : {words::micTalking, words::micMuted, words::micOff}) micW = std::max(micW, width(hud, words::word(w), captionS));
                x1 = hud.snapX(left + micW + .006f);
            }
            std::tm t{};
            const std::time_t wall = std::time(nullptr);
            localtime_s(&t, &wall);
            // Time, date with ping, cash: the same space between one line and the next (0.2.47).
            const float timeS = .026f, rowS = std::max(.0125f, floor10), cashS = .020f;
            Column col(hud, panel, .0105f, .0105f);
            const std::string date = hud::dateText(t), ping = hud::pingText(h.pingMs, h.pingState);
            const std::string money = cash_.known() ? hud::money(cash_.shown()) : std::string(), pop = "+" + hud::money(cash_.amount());
            const float popS = .015f, popX = x1 + width(hud, money, cashS) + .007f;
            {
                const float rowH = float(hud.capRows(rowS)) * hud.pixelH();
                float right = std::max(x1 + width(hud, date, rowS) + .010f + barsWidth(hud, rowH) + width(hud, ping, rowS), popX - .007f) + pad;
                right = std::max(right, x0 + liveBar(hud, h));
                panelW_ = hud.snapX(right - x0);
                // What was just added may be wider: the strip gives it room and closes as it fades.
                if (cash_.known() && cash_.active(now))
                    right += std::max(0.f, popX + width(hud, pop, popS) + pad - right) * std::min(1.f, 2 * cash_.alpha(now));
                Column lines = col;
                (void)lines.line(timeS), (void)lines.line(rowS);
                if (cash_.known()) (void)lines.line(cashS);
                fillBox(hud, x0, panel, right - x0, lines.bottom() - panel, 0x110718D2u);
            }
            if (mic != hud::Mic::hidden) drawMic(hud, mic, hud.snapX(left + (micW - .034f * ratio) / 2), hud.snapY(top + .004f), hud.snapY(.034f));
            outlined(hud, hud::clockText(t), x1, col.line(timeS), timeS, kWhite, 1, 0);
            const float rowY = col.line(rowS);
            outlined(hud, date, x1, rowY, rowS, kWhite, 1, 0);
            float px = x1 + width(hud, date, rowS) + .007f;
            const auto tone = hud::pingTone(h.pingMs, h.pingState);
            const float barH = float(hud.capRows(rowS)) * hud.pixelH();  // the bars stand on the text's baseline, as tall as its capitals
            bars(hud, px, col.under() - barH, barH, h.pingState == 2 ? 1 : hud::pingBars(h.pingMs), toneColour(tone));
            px += barsWidth(hud, barH) + .003f;
            outlined(hud, ping, px, rowY, rowS, tone == hud::Tone::off ? kGrey : toneColour(tone), 1, 0);
            // Cash, and what was just added: on the same line, then rising as it fades.
            if (cash_.known()) {
                outlined(hud, money, x1, col.line(cashS), cashS, kMoney, 1, 0);
                if (cash_.active(now)) {
                    const float a = cash_.alpha(now), lift = cash_.progress(now) * .010f;
                    outlined(hud, pop, popX, hud.onRow(hud.rows(col.under() - lift), popS), popS, kMoney, a, 0);
                }
            }
            // Push to talk, only while it says something useful (talking, muted, off): small, under the mic.
            if (mic == hud::Mic::talking || mic == hud::Mic::muted) {
                const std::string caption = hud::micCaption(mic, v);
                outlined(hud, caption, left + micW / 2, hud.capsAt(top + .0475f, captionS), captionS, mic == hud::Mic::talking ? kGood : kPoor, 1, 1);
            }
        }
        // ---- the lobby status (above the panel): one slim bar; a second small line only to explain a problem ----
        const auto c = hud::card(h);
        if (c.shown && !(c.live && noStatus) && hud::onScreen(c.live, inWorld, dark)) {
            drew = true;
            const float pad = hud.wide(.007f), barH = hud.snapY(.027f), textS = .0132f, detailS = std::max(.0118f, 10 * hud.pixelH()), tagS = std::max(.0122f, 10 * hud.pixelH());
            const std::string players = c.live ? hud::playersText(h.players, h.capacity) : std::string();
            std::string server = c.live ? c.server : c.title;
            const float tagW = brandWidth(hud, tagS);
            const float rightW = c.live ? width(hud, players, textS) : .03f;  // the ping is in the panel
            float w = std::max(c.live ? 0.f : .150f, tagW + .008f + width(hud, server, textS) + .012f + rightW + 2 * pad);
            // The detail line only to explain a failure: while joining the bar stays one line, clear of the game's own
            // cash (screenshot 2026-12-14).
            const auto lines = wrap(hud, c.live || (c.busy && !c.explain) ? std::string() : c.detail, detailS, .26f - 2 * pad, 2);
            for (const auto &l : lines) w = std::max(w, width(hud, l, detailS) + 2 * pad);
            w = std::min(w, c.live ? .15f : .26f);  // live: clear of the objective text (presenter_text.hpp)
            if (c.live) w = std::max(w, panelW_);  // one width with the strip under it
            w = hud.snapX(w);
            // The words of the bar, then the detail lines: as much space under the last line as over the first.
            const float edge = float((hud.rows(barH) - hud.capRows(textS)) / 2) * hud.pixelH();
            const auto column = [&](float from) { Column col(hud, from, edge, .0115f); (void)col.line(textS); return col; };
            Column size = column(0);
            for (std::size_t i = 0; i < lines.size(); ++i) (void)size.line(detailS);
            const float bodyH = lines.empty() ? barH : size.bottom();
            const float x = x0, y = hud.snapY(top - .006f) - bodyH;
            fillBox(hud, x, y, w, bodyH, 0x110718E0u);
            drawRect(x, y, 2 * hud.thin() * hud.pixelW(), bodyH, (kPink << 8) | 0xFFu);
            // The SixM tag: the sunset chip with the wordmark, inset from the bar's top and bottom (5 pixels at 1080p,
            // 3 at 720p, so the wordmark keeps room).
            const float inset = std::max(3.f, std::round(barH / hud.pixelH() * .18f)) * hud.pixelH();
            brand(hud, x + pad, y + inset, barH - 2 * inset, tagS);
            const float ty = hud.capsIn(y, barH, textS);
            float lx = x + pad + tagW + .008f;
            const float rx = x + w - pad;
            const float serverMax = rx - rightW - .010f - lx;
            while (server.size() > 4 && width(hud, server, textS) > serverMax) server = server.substr(0, server.size() - 4) + "...";
            const std::uint32_t stateTone = toneColour(c.tone);
            outlined(hud, server, lx, ty, textS, c.live ? kWhite : stateTone, 1, 0);
            if (c.live) {
                outlined(hud, players, rx, ty, textS, kWhite, 1, 2);
            } else if (c.busy) {  // three squares lighting up in turn
                const float sq = hud.snapY(.0056f);
                const int lit = int(now / 220 % 3);
                for (int i = 0; i < 3; ++i)
                    fillBox(hud, rx - float(3 - i) * (sq * ratio + .003f) + .003f, y + (barH - sq) / 2, sq * ratio, sq, (stateTone << 8) | (i == lit ? 0xFFu : 0x50u));
            }
            Column under = column(y);
            for (const auto &l : lines) outlined(hud, l, x + pad, under.line(detailS), detailS, kDim, 1, 0);
        }
        // ---- the key hint (top left), the first 12 s after joining: small ----
        if (inWorld && hud::hintShown(h, now)) {
            drew = true;
            const auto list = hud::hints(h, v);
            const std::uint64_t age = now - h.hintAt;
            const float a = age < 300 ? float(age) / 300.f : age > hud::hintMs - 800 ? float(hud::hintMs - age) / 800.f : 1.f;
            const float s = std::max(.0125f, 10 * hud.pixelH()), capH = hud.snapY(s * 1.4f), gapW = hud.wide(.009f), inset = hud.snapY(.005f), pad = hud.wide(.007f);
            const auto keyW = [&](const std::string &key) { return hud.snapX(width(hud, key, s) + hud.wide(.008f)); };
            float total = 2 * pad - gapW;
            for (const auto &e : list) total += keyW(e.key) + hud.wide(.004f) + width(hud, e.label, s) + gapW;
            const float x = hud.snapX(.012f), y = hud.snapY(.012f), boxH = capH + 2 * inset;
            fillBox(hud, x, y, total, boxH, 0x11071800u | unsigned(200 * a));
            drawRect(x, y, 2 * hud.thin() * hud.pixelW(), boxH, (kPink << 8) | unsigned(255 * a));
            float cx = x + pad;
            for (const auto &e : list) {
                const float kw = keyW(e.key);
                keyCap(hud, e.key.c_str(), cx, y + inset, kw, capH, s, a);
                cx += kw + hud.wide(.004f);
                outlined(hud, e.label, cx, hud.capsIn(y + inset, capH, s), s, kWhite, a, 0);
                cx += width(hud, e.label, s) + gapW;
            }
        }
        return drew;
    }
};

}  // namespace sixm::larp
