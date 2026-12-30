#pragma once
// SixM Online text over the world, drawn by the game-side presenter: the objective line, checkpoint markers, race
// panel, countdown, result card, notification feed and player name tags. Plain drawing from the presentation record
// through ViceHook's overlay (include after <main.h>: drawRect, drawText). The game calls stay in
// vicehook_callback.cpp, which hands in the world-to-screen projection; tools/hud-preview renders this headless.
#include "chat_box.hpp"
#include "hud_box.hpp"
#include "hud_panel.hpp"
#include "hud_text.hpp"
#include "../../shared/presentation_record.hpp"
#include "../../shared/text_markup.hpp"
#include "../../shared/text_wrap.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace sixm::larp {

class PresenterText {
    HudText &hud_;
    // Wrapped lines by text, size, width and window (shared/text_wrap.hpp): the same notifications are drawn every
    // frame, and wrapping measures many candidate lines.
    std::unordered_map<std::string, std::vector<std::string>> wraps_;

  public:
    // SixM Online palette (original): normal, places/objectives, friendly/RP, danger, money.
    static constexpr std::uint32_t kWhite = 0xF2F2F2, kYellow = 0xF2C230, kBlue = 0x5AAEEA, kRed = 0xE5484D, kGreen = 0x5BE38A,
                                   kGrey = 0xB3B3B3, kOrange = 0xF08A3C, kPink = 0xFF7DB4, kPurple = 0xB58CF0, kCyan = 0x58D6D0;
    static std::uint32_t tint(char c, std::uint32_t normal) {
        return c == 'y' ? kYellow : c == 'b' ? kBlue : c == 'r' ? kRed : c == 'g' ? kGreen : c == 'o' ? kOrange :
               c == 'p' ? kPink : c == 'v' ? kPurple : c == 'c' ? kCyan : c == 'm' ? kGrey : normal;
    }
    explicit PresenterText(HudText &hud) : hud_(hud) {}
    /// `markup` in lines at most `maxW` wide in the overlay's font at `size` (continuation lines `indent` narrower), at
    /// most `maxLines`, the last ending in "..." when cut (shared/text_wrap.hpp).
    std::vector<std::string> wrapped(std::string_view markup, float size, float maxW, float indent, std::size_t maxLines) {
        std::string key(markup);
        const float params[] = {size, maxW, indent, float(maxLines), hud_.pixelW(), hud_.pixelH()};
        key.append(reinterpret_cast<const char *>(params), sizeof params);
        if (auto it = wraps_.find(key); it != wraps_.end()) return it->second;
        sixm::wrap::Options o;
        o.maxWidth = maxW;
        o.indent = indent;
        o.maxLines = maxLines;
        auto lines = sixm::wrap::lines(markup, o, [&](std::string_view plain) { return hud_.width(plain, size); });
        if (wraps_.size() >= 256) wraps_.clear();  // bounded: notifications come and go (the chat box wraps up to 60 lines)
        wraps_.emplace(std::move(key), lines);
        return lines;
    }
    /// The game's own mission HUD shows the race title ("RACES") and the race clock (vicehook_callback.cpp
    /// NativeRaceHud): the panel then leaves out its name line and TIME row. False: the overlay draws both.
    bool nativeRaceHud{};

    /// Words on a dark box, and straight over the world (hud_box.hpp).
    void outlined(const char *text, float x, float y, float size, std::uint32_t rgb, float alpha, int align) { shadowed(hud_, text, x, y, size, rgb, alpha, align); }
    void readable(const char *text, float x, float y, float size, std::uint32_t rgb, float alpha, int align) {
        sixm::larp::readable(hud_, text, x, y, size, rgb, alpha, align);
    }
    // Colour-coded text (shared/text_markup.hpp): each span placed right after the one before, measured in
    // the overlay's own font. align: 0 left of x, 1 centred on x, 2 ending at x. Returns its width.
    float spans(std::string_view markup, float x, float y, float size, float alpha, int align, std::uint32_t normal = kWhite,
                bool strong = false) {
        const auto parts = parseMarkup(markup);
        float total = 0;
        std::vector<float> widths;
        for (const auto &part : parts) total += widths.emplace_back(hud_.width(part.text, size));
        float left = align == 1 ? x - total / 2 : align == 2 ? x - total : x;
        for (std::size_t i = 0; i < parts.size(); ++i) {
            if (strong) readable(parts[i].text.c_str(), left, y, size, tint(parts[i].colour, normal), alpha, 0);
            else outlined(parts[i].text.c_str(), left, y, size, tint(parts[i].colour, normal), alpha, 0);
            left += widths[i];
        }
        return total;
    }
    // A dark panel row: label on the left (small, grey), value on the right (larger, white), both centred on the row.
    // The pink accent edge is drawn once for a block of rows (accent()).
    void row(float x, float y, float w, float h, const char *label, const std::string &value, std::uint32_t valueColour = kWhite) {
        fillBox(hud_, x, y, w, h, 0x110718DBu);
        const float labelS = std::max(h * .36f, 10 * hud_.pixelH()), valueS = h * .56f;
        outlined(label, x + 0.008f, hud_.capsIn(y, h, labelS), labelS, kGrey, 1, 0);
        spans(value, x + w - 0.008f, hud_.capsIn(y, h, valueS), valueS, 1, 2, valueColour);
    }
    // The one hot-pink edge on the left of a panel or a block of rows.
    void accent(float x, float y, float h, float alpha = 1) {
        fillBox(hud_, x, y, 2 * hud_.thin() * hud_.pixelW(), h, 0xFF3D8B00u | unsigned(255 * std::clamp(alpha, 0.f, 1.f)));
    }

    /// Where the local character is (game coordinates), for checkpoint distances: read by the module every frame it
    /// draws (vicehook_callback.cpp), so a distance or a gate's dot size does not step at the observation tick.
    struct Where { double x{}, y{}, z{}; };

    // ---- race start, finish and direction (presentation record 19) -----------------------------------------------------
    // The overlay draws rectangles and text only. Until 0.2.47 a line in the world was a row of loose squares of a fixed
    // size in pixels: standing at the start line they hung in the air as black and white bits (game test 12-24).
    /// Taller than this share of the screen a cell is right in front of the camera: not drawn (nothing there is worth
    /// covering the view, and a flat rectangle no longer passes for a cell on the road).
    static constexpr float kCellMax = .09f;
    /// A checkered band `metres` tall from a to b in `cells` cells that touch each other: each as wide as its own piece of
    /// the way and as tall as the band look there this frame. `phase` 1 starts with black. Returns whether any was drawn.
    template <class Project>
    bool checkerBand(Project &project, float ax, float ay, float az, float bx, float by, float bz, float metres, int cells,
                     float alpha, int phase = 0) {
        bool any = false;
        const unsigned a = unsigned(255 * std::clamp(alpha, 0.f, 1.f));
        cells = std::max(1, cells);
        float lastX = NAN, lastY = NAN;
        for (int i = 0; i <= cells; ++i) {
            const float t = float(i) / float(cells), wx = ax + (bx - ax) * t, wy = ay + (by - ay) * t, wz = az + (bz - az) * t;
            float x = NAN, y = NAN, topX = NAN, topY = NAN;
            const bool seen = project(wx, wy, wz, x, y) && project(wx, wy, wz + metres, topX, topY) && std::isfinite(x) &&
                              std::isfinite(y) && std::isfinite(topY);
            if (seen && std::isfinite(lastX)) {
                const float w = std::max(std::fabs(x - lastX), hud_.pixelW()), high = std::fabs(y - topY);
                const float h = std::max({high, std::fabs(y - lastY), 2 * hud_.pixelH()});
                const float left = std::min(x, lastX), top = (y + lastY - high - h) / 2;
                if (h <= kCellMax && left < 1 && left + w > 0 && top < 1 && top + h > 0) {
                    drawRect(left, top, w, h, ((((i + phase) & 1) ? 0xF2F2F2u : 0x141414u) << 8) | a);
                    any = true;
                }
            }
            lastX = seen ? x : NAN;
            lastY = seen ? y : NAN;
        }
        return any;
    }
    /// A post `metres` tall and 15 cm thick at (x, y, z), one rectangle; none right in front of the camera.
    template <class Project>
    bool post(Project &project, float x, float y, float z, float metres, std::uint32_t rgb, float alpha) {
        float x0 = NAN, y0 = NAN, x1 = NAN, y1 = NAN;
        if (!project(x, y, z, x0, y0) || !project(x, y, z + metres, x1, y1)) return false;
        const float high = std::fabs(y1 - y0), ph = hud_.pixelH();
        if (!std::isfinite(high) || !std::isfinite(x0) || ph <= 0 || high / metres > kCellMax) return false;
        const float w = std::max(high / metres * .15f / ph * hud_.pixelW(), 2 * hud_.pixelW());
        if (x0 < -.05f || x0 > 1.05f) return false;
        drawRect(x0 - w / 2, std::min(y0, y1), w, high, (rgb << 8) | unsigned(255 * std::clamp(alpha, 0.f, 1.f)));
        return true;
    }
    /// The screen direction of the world way from `from` toward `to` (6 m of it, on the road: a way along the ground reads as
    /// up the screen when it leads away; at eye height it would shrink toward the horizon): false when either end is off
    /// screen or the way runs straight at the camera.
    template <class Project>
    static bool screenDirection(Project &project, const PresentationRecord::Point &from, const PresentationRecord::Point &to,
                                float &dx, float &dy) {
        const float wx = to.x - from.x, wy = to.y - from.y, len = std::hypot(wx, wy);
        if (len < .5f) return false;
        float x0 = NAN, y0 = NAN, x1 = NAN, y1 = NAN;
        if (!project(from.x, from.y, from.z, x0, y0) || !project(from.x + wx / len * 6.f, from.y + wy / len * 6.f, from.z, x1, y1))
            return false;
        dx = x1 - x0;
        dy = y1 - y0;
        return std::isfinite(dx) && std::isfinite(dy) && (std::fabs(dx) > 1e-4f || std::fabs(dy) > 1e-4f);
    }
    /// How tall `metres` standing at `at` look on screen this frame (screen height units), from the projection alone:
    /// sizes follow the camera every frame as a world object's would, and nothing waits for the character's position
    /// (sampled on the 20 Hz observation tick: a size taken from it changed in steps while driving). Clamped to
    /// [lo, hi]; `hi` also when the height cannot be projected.
    template <class Project>
    static float worldSize(Project &project, const PresentationRecord::Point &at, float z, float metres, float lo, float hi) {
        float x0 = NAN, y0 = NAN, x1 = NAN, y1 = NAN;
        if (!project(at.x, at.y, z, x0, y0) || !project(at.x, at.y, z + metres, x1, y1)) return hi;
        const float s = std::hypot(x1 - x0, y1 - y0);
        return std::isfinite(s) ? std::clamp(s, lo, hi) : hi;
    }
    // Race chevrons (player report on 0.2.42: "the arrows ... take up a large portion of the screen"): as tall as 2 m
    // (checkpoints) or 1 m (the start arrows) at their place, never taller than 2.2% or 1.8% of the screen (24 and 19 px
    // at 1080p), never under 1% or 0.8% so a far one stays visible. 0.2.42 drew them up to 6.25%, 0.2.42.4 up to 3%.
    static constexpr float kCheckpointMetres = 2.0f, kCheckpointMin = .010f, kCheckpointMax = .022f;
    static constexpr float kStartMetres = 1.0f, kStartMin = .008f, kStartMax = .018f;
    /// Squares per arm of a chevron `sizePx` tall with a `strokePx` stroke: 0.9 stroke apart, so the arm stays solid with
    /// about half the overlay rectangles 0.2.42.4 drew (squares 0.6 stroke apart). ViceHook's overlay paints its whole
    /// list again whenever anything in it moves, which race chevrons do every frame; fewer items, cheaper repaints.
    static int chevronSteps(float sizePx, float strokePx) {
        const float arm = sizePx * 1.03f;  // tip (0.45 along) to an end (0.45 back, 0.5 across)
        return std::clamp(int(std::ceil(arm / (strokePx * .9f))), 3, 24);
    }
    /// A chevron (">") centred on (x, y) pointing along the screen direction (dx, dy), `size` tall (screen height units),
    /// with a dark shadow. Drawn in pixels so its angles hold on any aspect ratio.
    void chevron(float x, float y, float dx, float dy, float size, std::uint32_t rgb, float alpha) {
        const float pw = hud_.pixelW(), ph = hud_.pixelH();
        if (pw <= 0 || ph <= 0) return;
        float ux = dx / pw, uy = dy / ph;
        const float n = std::hypot(ux, uy);
        if (n <= 0) return;
        ux /= n; uy /= n;
        const float s = size / ph;               // pixels
        const float t = std::max(2.f, s / 7.f);  // stroke
        const float vx = -uy, vy = ux;           // across
        const unsigned a = unsigned(255 * std::clamp(alpha, 0.f, 1.f));
        auto stroke = [&](float ox, float oy, std::uint32_t c, unsigned alphaByte) {
            const float tipX = ux * s * .45f, tipY = uy * s * .45f;
            for (int side : {-1, 1}) {
                const float endX = -ux * s * .45f + side * vx * s * .5f, endY = -uy * s * .45f + side * vy * s * .5f;
                const int steps = chevronSteps(s, t);
                for (int i = 0; i <= steps; ++i) {
                    const float k = float(i) / float(steps);
                    const float px = tipX + (endX - tipX) * k + ox, py = tipY + (endY - tipY) * k + oy;
                    drawRect(x + (px - t / 2) * pw, y + (py - t / 2) * ph, t * pw, t * ph, (c << 8) | alphaByte);
                }
            }
        };
        const float shadow = std::max(1.f, std::round(t / 3));
        stroke(shadow, shadow, 0x000000u, a * 3 / 5);
        stroke(0, 0, rgb, a);
    }
    /// A gate across the road at `at`, facing `aim` (a point down the road): a checkered line on the road, two posts and a
    /// checkered banner 5 m up with `label` over it. Only within 600 m. Returns whether it drew.
    template <class Project>
    bool gate(Project &project, const PresentationRecord::Point &at, const PresentationRecord::Point &aim, float halfWidth,
              const char *label, std::uint32_t labelRgb, Where me) {
        float fx = aim.x - at.x, fy = aim.y - at.y;
        const float len = std::hypot(fx, fy);
        if (len < .01f) return false;
        fx /= len; fy /= len;
        const double d = std::hypot(at.x - me.x, at.y - me.y, at.z - me.z);
        if (d > 600) return false;
        const float px = -fy * halfWidth, py = fx * halfWidth;  // across the road
        const float lx = at.x - px, ly = at.y - py, rx = at.x + px, ry = at.y + py, z = at.z, top = z + 5.f;
        const int across = std::clamp(int(halfWidth * 2 / .5f), 8, 40);
        bool drew = false;
        drew |= checkerBand(project, lx, ly, z + .05f, rx, ry, z + .05f, .25f, across, .95f);
        drew |= post(project, lx, ly, z, 5.f, 0x2A2A2Au, .95f);
        drew |= post(project, rx, ry, z, 5.f, 0x2A2A2Au, .95f);
        drew |= checkerBand(project, lx, ly, top - .5f, rx, ry, top - .5f, .5f, across, 1);
        drew |= checkerBand(project, lx, ly, top - 1.f, rx, ry, top - 1.f, .5f, across, 1, 1);
        float x = NAN, y = NAN;
        if (label && project(at.x, at.y, top + 1.2f, x, y) && x >= 0 && x <= 1 && y >= 0 && y <= 1) {
            const float size = std::clamp(0.05f - float(d) / 7000.f, 0.022f, 0.05f);
            readable(label, x, y - size, size, labelRgb, 1, 1);
            drew = true;
        }
        return drew;
    }
    // ---- the game's own light: race start circles, grid slots and checkpoints (0.2.43) ----------------------------------
    // Test 12-17 on 0.2.43: the start circle, a ring of flat yellow squares drawn on the overlay, showed as a dotted
    // line across the road (and down the street from far away), flickered and did not look like the game. GTA VI has no
    // DRAW_MARKER or checkpoint native (_CREATE_MARKER takes
    // an unmapped script struct), so the circle is now a soft pool of the game's own light on the road
    // (DRAW_LIGHT_WITH_RANGE, lit and hidden by the game like any lamp) with a gentle pulse, plus, near it, a faint soft
    // ring image (hud_icons.hpp softRing) stretched over the circle's ellipse on screen. No squares, no lines.
    /// A light the game draws this frame: vicehook_callback.cpp calls DRAW_LIGHT_WITH_RANGE for each glow draw() left
    /// (every frame: a light not drawn again is gone the next frame). Position in the game's frame; rgb 0xRRGGBB;
    /// range in metres; intensity in the native's own units (the SixM Menu uses it: about 100 is dim, 1000 floods).
    struct Glow {
        float x{}, y{}, z{};
        std::uint32_t rgb{};
        float range{}, intensity{};
    };
    static constexpr std::size_t maxGlows = 16;
    std::array<Glow, maxGlows> glows{};
    std::size_t glowCount{};
    /// The soft ring image (createTexture of hud::softRing), -1: none (the light alone is drawn).
    int ringTexture = -1;

    // Start circles: the light within 150 m (fading in over the last 30 m), the soft ring within 60 m, the race's name
    // within 40 m. IN-GAME CHECK: the light's height, range and intensity (the native's units are not documented).
    static constexpr float kAreaReach = 150.f, kAreaFade = 30.f, kAreaRingReach = 60.f, kAreaLabelReach = 40.f;
    static constexpr float kGlowLift = 2.5f, kAreaIntensity = 80.f, kAreaRingAlpha = .30f;
    static constexpr float kCheckpointReach = 300.f, kCheckpointIntensity = 70.f, kCheckpointRingReach = 120.f;
    static constexpr float kGridReach = 80.f, kGridIntensity = 30.f;
    /// Where the soft ring's bright band sits in its image (softRing: 84% of the half size).
    static constexpr float kRingBand = .84f;
    static constexpr std::uint64_t kPulseMs = 2400;
    /// A slow breath, 0..1, from the clock alone (the same at the same time on every frame and every client).
    static float pulse(std::uint64_t now) {
        return .5f + .5f * std::sin(6.2831853f * float(now % kPulseMs) / float(kPulseMs));
    }
    void glow(float x, float y, float z, std::uint32_t rgb, float range, float intensity) {
        if (glowCount < maxGlows && range > 0 && intensity > 0 && std::isfinite(x) && std::isfinite(y) && std::isfinite(z))
            glows[glowCount++] = {x, y, z, rgb, range, intensity};
    }
    /// The light over a circle of `radius` on the ground at `c`: high enough that its pool covers the circle softly.
    void circleGlow(const PresentationRecord::Point &c, float radius, std::uint32_t rgb, float intensity) {
        glow(c.x, c.y, c.z + kGlowLift, rgb, std::hypot(radius, kGlowLift) * 1.2f, intensity);
    }
    /// The soft ring image over the circle of `radius` on the ground at `c`, stretched over the box of its outline as
    /// projected this frame (the shape on screen follows the camera every frame). Only when the whole circle is on
    /// screen: from inside the circle, or with part of it off screen, the light alone shows it. Returns whether it drew.
    template <class Project>
    bool groundRing(Project &project, const PresentationRecord::Point &c, float radius, float alpha) {
        if (ringTexture < 0 || radius <= 0 || alpha <= .004f) return false;
        constexpr int kSamples = 16;
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        for (int i = 0; i < kSamples; ++i) {
            const float a = 6.2831853f * float(i) / kSamples;
            float x = NAN, y = NAN;
            if (!project(c.x + radius * std::cos(a), c.y + radius * std::sin(a), c.z + .1f, x, y) || !std::isfinite(x) ||
                !std::isfinite(y))
                return false;
            x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y);
        }
        const float w = (x1 - x0) / kRingBand, h = (y1 - y0) / kRingBand;  // the band on the circle, its glow around it
        if (w < 8 * hud_.pixelW() || h < 2 * hud_.pixelH() || w > 1.5f || h > 1.5f) return false;
        drawImage(ringTexture, (x0 + x1) / 2 - w / 2, (y0 + y1) / 2 - h / 2, w, h, std::clamp(alpha, 0.f, 1.f));
        return true;
    }
    /// A race start's circle (21, online.race.areas; joining like GTA Online), not while in a race: the game's light in
    /// a soft yellow pool over the circle with a slow pulse, within 150 m and fading in with distance; near it (60 m) a
    /// faint soft ring on the road; within 40 m the race's name and "Stop here to race", small. Returns whether the
    /// light is drawn (the frame loop then runs every frame: the light is drawn again on each one) or anything is.
    template <class Project>
    bool raceCircle(Project &project, const PresentationRecord::RaceArea &area, Where me, std::uint64_t now) {
        const auto &at = area.at;
        if (!at.set || at.radius <= 0) return false;
        const double d = std::hypot(at.x - me.x, at.y - me.y, at.z - me.z);
        if (!(d <= kAreaReach)) return false;
        const float fade = std::clamp(float((kAreaReach - d) / kAreaFade), 0.f, 1.f);
        const float breath = pulse(now);
        circleGlow(at, at.radius, kYellow, kAreaIntensity * fade * (.75f + .25f * breath));
        const float nearFade = std::clamp(float((kAreaRingReach - d) / 15.0), 0.f, 1.f);
        if (nearFade > 0) groundRing(project, at, at.radius, kAreaRingAlpha * nearFade * (.7f + .3f * breath));
        float x = NAN, y = NAN;
        if (d < kAreaLabelReach && area.name[0] && project(at.x, at.y, at.z + 2.5f, x, y) && x >= 0 && x <= 1 && y >= 0 && y <= 1) {
            const float a = std::clamp(float((kAreaLabelReach - d) / 8.0), 0.f, 1.f);
            const float size = std::clamp(0.022f - float(d) / 4000.f, 0.015f, 0.022f);
            const float stopS = std::max(size * .62f, 10 * hud_.pixelH());
            readable(area.name, x, y - size, size, kYellow, a, 1);
            readable(words::word(words::raceStop), x, y + size * .15f, stopS, kWhite, a, 1);
        }
        return true;
    }
    /// The start grid's slots while waiting in the lobby (until GO): a small white glow of the game's light over each,
    /// as the server places racers (online.races grid_slot: two wide behind the start line facing its aim; cars 4 m
    /// apart and rows 8 m apart from 6 m back, on foot 1.8 m apart and rows 1.6 m apart from 2 m back). Within 80 m.
    /// Returns whether any was drawn.
    bool gridGlows(const PresentationRecord &r, Where me) {
        const auto &at = r.raceStartAt, &aim = r.raceStartAim;
        float fx = aim.x - at.x, fy = aim.y - at.y;
        const float len = std::hypot(fx, fy);
        if (len < .01f || std::hypot(at.x - me.x, at.y - me.y, at.z - me.z) > kGridReach) return false;
        fx /= len; fy /= len;
        const float rx = fy, ry = -fx;  // to the right of the way the race goes
        const float first = r.raceFoot ? 2.f : 6.f, row = r.raceFoot ? 1.6f : 8.f, half = r.raceFoot ? .9f : 2.f;
        int slots = std::clamp(r.racers, 2, 8);
        if (r.maxRacers > 0) slots = std::min(slots, std::max(r.maxRacers, 2));
        for (int i = 0; i < slots; ++i) {
            const float back = first + float(i / 2) * row, side = (i % 2) ? half : -half;
            glow(at.x - fx * back + rx * side, at.y - fy * back + ry * side, at.z + (r.raceFoot ? 1.f : 1.6f), 0xF2F2F2u,
                 r.raceFoot ? 1.4f : 3.0f, kGridIntensity);
        }
        return slots > 0;
    }
    /// Three green chevrons low over the road ahead of the start line (10, 30 and 60 m along its aim), the way to
    /// checkpoint 1. Steady and placed from this frame's projection only (0.2.42 lit them in turn every 250 ms, a 4 Hz
    /// step players read as arrows moving at 5 fps); one that would cover a nearer one on screen is left out (from a
    /// car on the grid the three line up near the horizon).
    template <class Project>
    bool startArrows(Project &project, const PresentationRecord::Point &at, const PresentationRecord::Point &aim, Where me) {
        const float fx = aim.x - at.x, fy = aim.y - at.y, len = std::hypot(fx, fy);
        if (len < .01f) return false;
        const double d = std::hypot(at.x - me.x, at.y - me.y, at.z - me.z);
        if (d > 300) return false;
        const float pw = hud_.pixelW(), ph = hud_.pixelH();
        struct Drawn { float x, y, size; };
        Drawn drawn[3];
        int count = 0;
        for (int i = 0; i < 3; ++i) {
            PresentationRecord::Point p = at;
            static constexpr float ahead[3] = {10.f, 30.f, 60.f};
            static constexpr float alpha[3] = {.9f, .8f, .7f};
            p.x += fx / len * ahead[i];
            p.y += fy / len * ahead[i];
            PresentationRecord::Point q = p;
            q.x += fx / len * 4.f;
            q.y += fy / len * 4.f;
            float x = NAN, y = NAN, dx = 0, dy = 0;
            if (!project(p.x, p.y, p.z + .6f, x, y) || !(x >= 0 && x <= 1 && y >= 0 && y <= 1)) continue;
            if (!screenDirection(project, p, q, dx, dy)) continue;
            const float size = worldSize(project, p, p.z + .6f, kStartMetres, kStartMin, kStartMax);  // farther ones smaller
            bool covered = false;
            for (int k = 0; k < count && !covered; ++k) {  // in pixels: the screen's aspect ratio does not matter
                const float gap = std::hypot((x - drawn[k].x) / pw, (y - drawn[k].y) / ph);
                covered = gap < (size + drawn[k].size) / ph * .6f;
            }
            if (covered) continue;
            chevron(x, y, dx, dy, size, kGreen, alpha[i]);
            drawn[count++] = {x, y, size};
        }
        return count > 0;
    }
    /// The objective, checkpoint markers, race panel, countdown, result card and notification feed. project(wx, wy,
    /// wz, &sx, &sy): the world point on screen (0..1), false when it is not. Returns whether it drew.
    template <class Project> bool draw(const PresentationRecord &r, std::uint64_t now, Where me, Project &&project) {
        bool drew = false;
        glowCount = 0;  // the lights of this frame only
        // Objective: bottom centre, like mission text; places in yellow. A long one wraps onto lines above (the
        // last line stays where one line is), never so wide that it runs over the panel beside the minimap.
        if (r.objective[0] && !dark_ && !match_) {  // on a black screen it leaves with the clock, cash and the server's bar
            const float size = .025f, lineH = hud_.snapY(size * 1.25f);
            // A quiet box behind it, as behind the clock: white words were lost on snow and bright streets (0.2.47).
            const auto lines = wrapped(partedText(r.objective), size, .34f, 0, 3);
            const float rowH = hud_.snapY(size * 1.55f), pad = hud_.wide(.012f);
            const float h = rowH + float(lines.size() ? lines.size() - 1 : 0) * lineH;
            float textW = 0;
            for (const auto &l : lines) textW = std::max(textW, hud_.width(stripMarkup(l), size));
            const float top = hud_.snapY(.880f + rowH) - h;  // the last line stays where one line is
            if (!lines.empty()) fillBox(hud_, .5f - textW / 2 - pad, top, textW + 2 * pad, h, 0x110718DBu);
            for (std::size_t i = 0; i < lines.size(); ++i)
                spans(lines[i], .5f, hud_.capsIn(top + float(i) * lineH, rowH, size), size, 1, 1);
            drew = true;
        }
        // Checkpoints: a yellow chevron over the next one pointing the way to the one after it (or a plain one), with its
        // distance; a dim one over the one after. 0.2.42:
        // the start gate with START and arrows down the road, checkpoint 1 from the lobby on, and the finish as a
        // checkered gate with FINISH.
        // The size comes from this frame's projection (worldSize), the distance from `me`, which the module reads every
        // frame.
        auto marker = [&](const PresentationRecord::Point &p, float alpha, bool label, const PresentationRecord::Point *toward) {
            if (!p.set) return;
            float x = NAN, y = NAN;
            if (!project(p.x, p.y, p.z + 2.0f, x, y) || !(x >= 0 && x <= 1 && y >= 0 && y <= 1)) return;
            const double d = std::hypot(p.x - me.x, p.y - me.y, p.z - me.z);
            const float size = worldSize(project, p, p.z + 2.0f, kCheckpointMetres, kCheckpointMin, kCheckpointMax);
            float dx = 0, dy = 0;
            if (toward && toward->set && screenDirection(project, p, *toward, dx, dy))
                chevron(x, y - size * .5f, dx, dy, size, kYellow, alpha);
            else
                outlined("\xE2\x96\xBC", x, y - size, size, kYellow, alpha, 1);
            if (label) {
                char text[32];
                std::snprintf(text, sizeof(text), d < 1000 ? "%.0f m" : "%.1f km", d < 1000 ? d : d / 1000);
                readable(text, x, y + .005f, .015f, kWhite, alpha, 1);  // under the chevron's tip
            }
            drew = true;
        };
        // Race start circles (21, [auto_join] 0.2.43): stop in one to join that race; nothing of them while in a race.
        if (!r.raceActive)
            for (std::uint32_t i = 0; i < r.raceAreaCount && i < r.raceAreas.size(); ++i)
                drew |= raceCircle(project, r.raceAreas[i], me, now);
        // The next checkpoint (or the finish): a soft pool of the game's light over it with the slow pulse, and near it
        // the soft ring on the road (0.2.43: checkpoints as the game would mark them; the chevron and distance stay).
        if (r.raceActive && r.next.set && r.next.radius > 0) {
            const double d = std::hypot(r.next.x - me.x, r.next.y - me.y, r.next.z - me.z);
            if (d <= kCheckpointReach) {
                const float breath = pulse(now), radius = std::clamp(r.next.radius, 3.f, 16.f);
                circleGlow(r.next, radius, r.raceNextFinish ? kWhite : kYellow, kCheckpointIntensity * (.75f + .25f * breath));
                const float nearFade = std::clamp(float((kCheckpointRingReach - d) / 30.0), 0.f, 1.f);
                if (nearFade > 0) groundRing(project, r.next, radius, kAreaRingAlpha * nearFade * (.7f + .3f * breath));
                drew = true;
            }
        }
        if (r.raceActive && r.raceStartAt.set && r.raceStartAim.set) {
            const float half = r.raceFoot ? 4.f : 6.5f;  // across the road from the start line's centre
            // Waiting in the lobby and through the countdown: the grid's slots, subtly (the game's light, no overlay).
            if (!r.raceStart && r.raceTimeMs < 0) drew |= gridGlows(r, me);
            // Before the start and for the first seconds: the gate, and arrows down the road, the way to checkpoint 1.
            const bool early = !r.raceStart || (now >= r.raceStart && now - r.raceStart < 8000);
            if (early) drew |= gate(project, r.raceStartAt, r.raceStartAim, half, words::word(words::raceStart), kWhite, me);
            if (early && r.raceTimeMs < 0) drew |= startArrows(project, r.raceStartAt, r.raceStartAim, me);
            if (!r.next.set && r.raceTimeMs < 0) marker(r.raceFirstAt, .85f, true, nullptr);  // the lobby: checkpoint 1
        }
        if (r.raceNextFinish && r.next.set && r.raceNextFrom.set) {
            // The finish: a checkered gate across the last leg, and the marker over it.
            PresentationRecord::Point aim = r.next;
            aim.x += r.next.x - r.raceNextFrom.x;
            aim.y += r.next.y - r.raceNextFrom.y;
            drew |= gate(project, r.next, aim, r.raceFoot ? 4.f : 6.5f, words::word(words::raceFinish), kYellow, me);
            marker(r.next, 1, true, nullptr);
        } else {
            marker(r.next, 1, true, &r.after);
        }
        marker(r.after, .4f, false, nullptr);
        // Race panel: bottom right, one dark row per value, labels in capitals as GTA Online's timer bars.
        if (r.raceActive) {
            const float w = hud_.wide(.16f), h = hud_.snapY(.028f), gap = 3 * hud_.thin() * hud_.pixelH(), x = hud_.snapX(.985f) - w;
            float y = hud_.snapY(.66f);
            const float top = y;
            std::string title = std::string("~y~") + (r.raceName[0] ? r.raceName : (r.raceFoot ? "Trial" : "Race")) + "~s~";
            if (!nativeRaceHud) spans(title, x + w, hud_.capsAt(y - .0130f, .016f), .016f, 1, 2, kWhite, true);
            char line[48];
            char clock[16];
            const bool started = r.raceStart != 0 || r.raceTimeMs >= 0;
            if (!started && r.countdown < 0) {  // the lobby: who is in, and when it starts
                if (r.racers) {
                    if (r.maxRacers) std::snprintf(line, sizeof(line), "%d~w~/%d", r.racers, r.maxRacers);
                    else std::snprintf(line, sizeof(line), "%d", r.racers);
                    row(x, y, w, h, words::word(words::racePlayers), line); y += h + gap;
                }
                if (r.lobbyEndsAt > now) {
                    const auto left = (r.lobbyEndsAt - now + 999) / 1000;
                    std::snprintf(line, sizeof(line), "%llu:%02llu", (unsigned long long)(left / 60), (unsigned long long)(left % 60));
                    row(x, y, w, h, words::word(words::raceStarts), line); y += h + gap;
                }
            } else {
                if (r.position) {
                    std::snprintf(line, sizeof(line), "%d~w~/%d", r.position, r.racers);
                    row(x, y, w, h, words::word(words::racePosition), line); y += h + gap;
                }
                if (r.laps > 1) { std::snprintf(line, sizeof(line), "%d/%d", r.lap, r.laps); row(x, y, w, h, words::word(words::raceLap), line); y += h + gap; }
                if (r.checkpoints) { std::snprintf(line, sizeof(line), "%d/%d", r.checkpoint, r.checkpoints); row(x, y, w, h, words::word(words::raceCheckpoint), line); y += h + gap; }
                // TIME: running from the start, frozen at the racer's own finish.
                if (!nativeRaceHud && (r.raceTimeMs >= 0 || (r.raceStart && now >= r.raceStart))) {
                    formatRaceTime(clock, r.raceTimeMs >= 0 ? std::uint64_t(r.raceTimeMs) : now - r.raceStart);
                    row(x, y, w, h, words::word(words::raceTime), r.raceTimeMs >= 0 ? std::string("~y~") + clock : std::string(clock));
                    y += h + gap;
                }
                if (r.laps > 1 && r.bestLapMs >= 0) {
                    formatRaceTime(clock, std::uint64_t(r.bestLapMs));
                    row(x, y, w, h, words::word(words::raceBest), clock);
                    y += h + gap;
                }
            }
            if (y > top) accent(x, top, y - gap - top);
            drew = true;
        }
        // Countdown 3, 2, 1, GO: big in the centre on a dark band; each number grows and fades within its second.
        if (r.countdown >= 0 && r.countdownAt && now >= r.countdownAt && now - r.countdownAt < 1000) {
            const float t = float(now - r.countdownAt) / 1000.f;
            const float a = 1.f - t * t;
            const float band = hud_.snapY(.245f), bandH = hud_.snapY(.13f), edge = 2 * hud_.thin() * hud_.pixelH();
            fillBox(hud_, 0, band, 1, bandH, 0x00000000u | unsigned(140 * a));
            fillBox(hud_, 0, band, 1, edge, 0xFF3D8B00u | unsigned(255 * a));
            fillBox(hud_, 0, band + bandH - edge, 1, edge, 0xFF3D8B00u | unsigned(255 * a));
            const std::string text = r.countdown ? std::to_string(r.countdown) : std::string(words::word(words::raceGo));
            const float size = .095f + t * .02f;
            outlined(text.c_str(), .5f, hud_.capsIn(band, bandH, size), size, r.countdown ? kWhite : kGreen, a, 1);
            drew = true;
        }
        // Missed checkpoint: a short line under the top of the screen, 3 s.
        if (r.missedAt && now >= r.missedAt && now - r.missedAt < 3000) {
            const float a = now - r.missedAt > 2400 ? 1.f - float(now - r.missedAt - 2400) / 600.f : 1.f;
            readable(words::word(words::raceMissed), .5f, hud_.capsAt(.20f, .026f), .026f, kRed, a, 1);
            spans(words::word(words::raceBack), .5f, hud_.capsAt(.235f, .017f), .017f, a, 1, kWhite, true);
            drew = true;
        }
        // Result card: centre. At the finish for 8 s (WINNER or FINISHED, the player's place, time and reward, the
        // finishers so far), and again for 12 s with the final table when the race ends (DNF when not finished).
        const bool atFinish = r.resultAt && now >= r.resultAt && now - r.resultAt < 8000;
        const bool atEnd = r.resultsAt && now >= r.resultsAt && now - r.resultsAt < 12000;
        if ((atFinish || atEnd) && (r.result[0] || r.resultRowCount)) {
            const auto since = atEnd ? now - r.resultsAt : now - r.resultAt;
            const auto shown = atEnd ? 12000u : 8000u;
            const float a = since > shown - 1000 ? 1.f - float(since - (shown - 1000)) / 1000.f : 1.f;
            const char *heading = r.resultTitle[0] ? r.resultTitle : words::word(words::raceResults);
            const std::uint32_t headingColour = std::string_view(heading) == "WINNER" ? kYellow : std::string_view(heading) == "DNF" ? kRed : kWhite;
            const float titleS = .036f, lineS = .018f, rowS = .0155f, rowH = hud_.snapY(.026f);
            const std::uint32_t rows = std::min<std::uint32_t>(r.resultRowCount, PresentationRecord::maxResultRows);
            float w = std::max(.26f, std::max(hud_.width(heading, titleS), hud_.width(stripMarkup(r.result), lineS)) + .040f);
            for (std::uint32_t i = 0; i < rows; ++i) w = std::max(w, hud_.width(r.resultRows[i].name, rowS) + .16f);
            // The same space over the heading, under the last line and beside the rows.
            const float edge = .0180f, side = hud_.wide(.010f), y = hud_.snapY(.30f);
            w = hud_.snapX(w);
            const float x = hud_.snapX(.5f - w / 2);
            Column col(hud_, y, edge, .0170f);
            const float headingY = col.line(titleS), resultY = r.result[0] ? col.line(lineS) : 0.f;
            float ry = 0;
            if (rows) {
                col.space(-.0030f);
                ry = col.block(float(rows) * rowH - 2 * hud_.pixelH());
            }
            const float h = col.bottom() - y;
            fillBox(hud_, x, y, w, h, 0x11071800u | unsigned(219 * a));
            accent(x, y, h, a);
            outlined(heading, .5f, headingY, titleS, headingColour, a, 1);
            if (r.result[0]) spans(r.result, .5f, resultY, lineS, a, 1);
            char text[48];
            for (std::uint32_t i = 0; i < rows; ++i) {
                const auto &entry = r.resultRows[i];
                const float bandH = rowH - 2 * hud_.pixelH(), rowY = hud_.capsIn(ry, bandH, rowS);
                fillBox(hud_, x + side, ry, w - 2 * side, bandH, 0xFFFFFF00u | unsigned(14 * a));
                std::snprintf(text, sizeof(text), "%d", entry.position);
                outlined(text, x + .030f, rowY, rowS, entry.position == 1 ? kYellow : kWhite, a, 2);
                outlined(entry.name, x + .042f, rowY, rowS, kWhite, a, 0);
                char clock[16];
                if (entry.timeMs >= 0) formatRaceTime(clock, std::uint64_t(entry.timeMs));
                outlined(entry.timeMs >= 0 ? clock : "DNF", x + w - .018f, rowY, rowS, entry.timeMs >= 0 ? kWhite : kGrey, a, 2);
                ry += rowH;
            }
            drew = true;
        }
        // Notification feed: dark boxes above the minimap, newest at the bottom, each 6 s. A long one (a chat line, a
        // reason) wraps to the box's width, up to 3 lines with "..." after the last, continuation lines indented; its box
        // grows upward.
        float y = hud_.snapY(feedBottom);
        feedTop_ = y;
        for (const auto &n : r.notes) {
            if (!n.at || now < n.at || now - n.at > 6000) continue;
            const float a = now - n.at > 5300 ? 1.f - float(now - n.at - 5300) / 700.f : 1.f;
            const float size = .0140f, pad = .007f, maxW = .30f, indent = .008f, lineH = hud_.snapY(size * 1.32f), rowH = hud_.snapY(.026f);
            const auto lines = wrapped(n.text, size, maxW - 2 * pad, indent, 3);
            if (lines.empty()) continue;
            float textW = 0;
            for (std::size_t i = 0; i < lines.size(); ++i)
                textW = std::max(textW, hud_.width(stripMarkup(lines[i]), size) + (i ? indent : 0.f));
            const float w = std::min(maxW, textW + 2 * pad), h = rowH + float(lines.size() - 1) * lineH;
            y -= h;
            fillBox(hud_, .012f, y, w, h, 0x11071800u | unsigned(219 * a));
            accent(.012f, y, h, a);
            for (std::size_t i = 0; i < lines.size(); ++i)
                spans(lines[i], .012f + pad + (i ? indent : 0.f), hud_.capsIn(y + float(i) * lineH, rowH, size), size, a, 0);
            y -= 3 * hud_.thin() * hud_.pixelH();
            feedTop_ = y;
            drew = true;
        }
        return drew;
    }

    /// Where the feed starts: above the F8 menu's own messages while it shows some (SixMMenuNoticeTop; they share the place).
    static constexpr float feedPlace = .705f;
    float feedBottom = feedPlace;
    bool dark_{};
    /// The screen is black or fading out (death, a teleport).
    void dark(bool on) { dark_ = on; }
    bool match_{};
    /// An arena's own goal stands where the objective would (arena_hud.hpp).
    void match(bool on) { match_ = on; }
    void menuNotices(float top) { feedBottom = top > 0 ? std::clamp(top, .40f, feedPlace) : feedPlace; }

    /// The top of the notification feed as draw() last left it: the chat lines stack above it.
    float feedTop_ = feedPlace;

    /// The lobby chat while its box is closed (chat_feed.hpp, 0.2.41.1): the newest lines, each 10 s then fading, above
    /// the notification feed where the box sits, on one dark panel with the pink edge. A sender's name in blue, an
    /// operator's tag in red, server notices in yellow, command replies (only you see them) in grey, your refused
    /// messages in red (chatFeedMarkup). At most 8 drawn
    /// lines; a long message wraps (up to 3 lines). Returns whether it drew.
    bool drawChat(const ChatFeed &f, std::uint64_t now) {
        if (f.open || !f.count) return false;
        const float size = .0140f, pad = hud_.snapY(.006f), maxW = .27f, indent = .008f, lineH = hud_.snapY(size * 1.36f);
        struct Row {
            std::vector<std::string> lines;
            float a;
            bool reply;
        };
        std::vector<Row> rows;  // newest first
        std::size_t total = 0;
        for (std::size_t i = std::min<std::size_t>(f.count, ChatFeed::maxLines); i-- > 0;) {
            const auto &l = f.lines[i];
            const float a = chatFeedAlpha(l, now, f.showMs ? f.showMs : ChatFeed::defaultShowMs);
            if (a <= 0) break;  // oldest first: every line before this one is older still
            auto lines = wrapped(chatFeedMarkup(l), size, maxW - 2 * pad, indent, 3);
            if (lines.empty()) continue;
            if (total + lines.size() > 8) break;
            total += lines.size();
            rows.push_back({std::move(lines), a, l.kind == ChatFeed::reply});
        }
        if (rows.empty()) return false;
        return drawFeedRows(rows, total, size, pad, maxW, indent, lineH, f.place);
    }

    /// What the chat box shows (chat_box.hpp): the input line and caret, the history scroll, and the book's lines.
    struct ChatBoxView {
        const ChatFeed::Line *lines{};  ///< oldest first
        std::size_t count{};
        std::string_view text;          ///< the input line (UTF-8)
        std::size_t caret{};            ///< byte offset into text
        bool selectedAll{};
        int scroll{};                   ///< wrapped lines up from the newest
        bool caretOn{};                 ///< the blinking caret is visible this frame
        std::uint32_t place{};          ///< where the server puts the chat (ChatPlace)
        std::string_view keyName;       ///< the key that opens it ("Y"), for the hint
    };
    /// The lobby chat box (0.2.41.2), drawn like the rest of the SixM HUD: square, near-black violet, one pink edge, above
    /// the notification feed where the closed chat's lines show. A header (CHAT, the keys), up to 9 history lines
    /// (oldest at the top, the newest just above the input, a long message wrapped and indented), and the input line
    /// with a pink caret. `maxScroll` receives how far the history can scroll. Returns whether it drew.
    bool drawChatBox(const ChatBoxView &v, int &maxScroll) {
        const float px = hud_.pixelW(), py = hud_.pixelH();
        const float aspect = py > 0 ? px > 0 ? py / px : 16.f / 9 : 16.f / 9;  // window width / height
        // About 560 pixels at 1080p on any screen shape (a 21:9 screen does not get a wider box).
        const float w = hud_.snapX(std::clamp(.29f * (16.f / 9) / aspect, .16f, .40f));
        const float size = .0150f, lineH = hud_.snapY(size * 1.38f), pad = hud_.snapY(.0060f), padX = hud_.wide(.0036f), indent = .008f;
        const float headS = std::max(.0108f, 10 * py), headH = hud_.snapY(.0255f), inputS = .0158f, inputH = hud_.snapY(.0330f);
        constexpr std::size_t shownLines = 9;
        const float textW = w - 2 * padX - 3 * px;
        // Every line wrapped (up to 4 rows each), newest first, until the scrolled view is filled.
        struct Row {
            std::string markup;
            bool continuation, grey, earlier;
        };
        std::vector<Row> rows;  // newest first
        std::size_t total = 0;
        for (std::size_t i = v.count; i-- > 0;) {
            const auto &l = v.lines[i];
            const auto lines = wrapped(chatFeedMarkup(l), size, textW, indent, 4);
            total += lines.size();
            for (std::size_t j = lines.size(); j-- > 0;) rows.push_back({lines[j], j > 0, l.kind == ChatFeed::reply, l.earlier != 0});
        }
        maxScroll = int(total > shownLines ? total - shownLines : 0);
        const int scroll = std::clamp(v.scroll, 0, maxScroll);

        const float histH = float(shownLines) * lineH + 2 * pad;
        const auto spot = chatSpot(v.place, w, headH + histH + 2 * py + inputH, feedTop_ - 4 * py);
        const float bottom = hud_.snapY(spot.top) + headH + histH + 2 * py + inputH, x = hud_.snapX(spot.x);
        const float inputY = bottom - inputH, histY = inputY - 2 * py - histH, headY = histY - headH;
        // Panel: header, history, input; the pink edge along all of it.
        drawRect(x, headY, w, headH, 0x110718F0u);
        drawRect(x, histY, w, histH + 2 * py, 0x110718D8u);
        drawRect(x, inputY - 2 * py, w, 2 * py, 0xF6E2FF18u);  // a hairline between history and input
        drawRect(x, inputY, w, inputH, 0x0A0410F5u);
        accent(x, headY, bottom - headY);
        // Header: a small pink CHAT mark, the keys on the right.
        const float markW = hud_.width(words::word(words::chatTitle), headS) + 10 * px;
        const float markH = 2 * hud_.snapY(headS * .25f) + float(hud_.capRows(headS)) * py, markY = headY + float(hud_.rows(headH - markH) / 2) * py;
        fillBox(hud_, x + padX + 3 * px, markY, markW, markH, 0xFF3D8BFFu);
        outlined(words::word(words::chatTitle), x + padX + 3 * px + 5 * px, hud_.capsIn(markY, markH, headS), headS, kWhite, 1, 0);
        outlined(words::word(scroll ? words::chatKeysUp : words::chatKeys), x + w - padX, hud_.capsIn(headY, headH, headS),
                 headS, 0xBCABC6, 1, 2);
        // History, bottom up from the scrolled position.
        if (rows.empty()) {
            outlined(words::word(words::chatEmpty), x + padX + 3 * px, hud_.capsIn(histY + histH - pad - lineH, lineH, size), size,
                     kGrey, .9f, 0);
        }
        float ly = histY + histH - pad - lineH;
        for (std::size_t i = std::size_t(scroll); i < rows.size() && i < std::size_t(scroll) + shownLines; ++i, ly -= lineH) {
            const auto &row = rows[i];
            spans(row.markup, x + padX + 3 * px + (row.continuation ? indent : 0.f), hud_.capsIn(ly, lineH, size), size,
                  row.earlier ? .62f : 1.f, 0, row.grey ? kGrey : kWhite);
        }
        if (scroll > 0) {  // newer lines below: a pink tab on the history's bottom right
            const char *more = words::word(words::chatNewer);
            const float mw = hud_.width(more, headS) + 10 * px;
            const float moreH = hud_.snapY(headS * 1.5f), moreY = histY + histH - moreH - 3 * py;
            fillBox(hud_, x + w - mw - padX, moreY, mw, moreH, 0xFF3D8BE6u);
            outlined(more, x + w - padX - 5 * px, hud_.capsIn(moreY, moreH, headS), headS, kWhite, 1, 2);
        }
        // Input: what you type, the part around the caret when it is longer than the box, and the caret.
        const float tx = x + padX + 3 * px, ty = hud_.capsIn(inputY, inputH, inputS), room = textW;
        if (v.text.empty()) {
            outlined(words::word(words::chatPrompt), tx, ty, inputS, 0x8F8299, 1, 0);
            if (v.caretOn) drawRect(tx, inputY + inputH * .22f, 2 * px, inputH * .56f, 0xFF3D8BFFu);
            return true;
        }
        std::size_t from = 0, to = v.text.size();
        const auto starts = [&](std::size_t i) { return i >= v.text.size() || !utf8Continuation(v.text[i]); };
        const auto width = [&](std::size_t a, std::size_t b) { return hud_.width(v.text.substr(a, b - a), inputS); };
        while (from < v.caret && width(from, v.caret) > room)  // the caret stays in view: drop characters on the left
            do ++from; while (!starts(from));
        while (to > v.caret && width(from, to) > room)  // then whatever does not fit on the right
            do --to; while (to > v.caret && !starts(to));
        const std::string shown(v.text.substr(from, to - from));
        if (v.selectedAll)
            drawRect(tx - px, inputY + inputH * .18f, width(from, to) + 2 * px, inputH * .64f, 0xFF3D8B66u);
        outlined(shown.c_str(), tx, ty, inputS, kWhite, 1, 0);
        if (v.caretOn && !v.selectedAll)
            drawRect(tx + width(from, v.caret), inputY + inputH * .22f, 2 * px, inputH * .56f, 0xFF3D8BFFu);
        return true;
    }

  private:
    template <class Rows>
    bool drawFeedRows(const Rows &rows, std::size_t total, float size, float pad, float maxW, float indent, float lineH, std::uint32_t place) {
        float textW = 0, panelA = 0;
        for (const auto &row : rows) {
            panelA = std::max(panelA, row.a);
            for (std::size_t i = 0; i < row.lines.size(); ++i)
                textW = std::max(textW, hud_.width(stripMarkup(row.lines[i]), size) + (i ? indent : 0.f));
        }
        const float w = std::min(maxW, textW + 2 * pad), h = float(total) * lineH + 2 * pad;
        const auto spot = chatSpot(place, w, h, feedTop_ - 4 * hud_.pixelH());
        const float x = hud_.snapX(spot.x), top = hud_.snapY(spot.top);
        fillBox(hud_, x, top, w, h, 0x11071800u | unsigned(219 * panelA));
        accent(x, top, h, panelA);
        float ly = top + pad;
        for (auto it = rows.rbegin(); it != rows.rend(); ++it) {  // oldest at the top, newest at the bottom
            for (std::size_t i = 0; i < it->lines.size(); ++i) {
                spans(it->lines[i], x + pad + (i ? indent : 0.f), hud_.capsIn(ly, lineH, size), size, it->a, 0,
                      it->reply ? kGrey : kWhite);
                ly += lineH;
            }
        }
        return true;
    }
};

/// A microphone glyph `t` pixels thick at (x, y), its top left corner: a square capsule in a square cradle on a stem
/// and a base, 7t wide and 8t tall, six filled rectangles (no texture, no rounding).
inline void drawMicGlyph(float x, float y, float t, float px, float py, std::uint32_t rgba) {
    const float u = t * px, v = t * py;
    drawRect(x + 2 * u, y, 3 * u, 4 * v, rgba);          // capsule
    drawRect(x, y + 2 * v, u, 3 * v, rgba);              // cradle, left
    drawRect(x + 6 * u, y + 2 * v, u, 3 * v, rgba);      // cradle, right
    drawRect(x, y + 5 * v, 7 * u, v, rgba);              // cradle, bottom
    drawRect(x + 3 * u, y + 6 * v, u, v, rgba);          // stem
    drawRect(x + 2 * u, y + 7 * v, 3 * u, v, rgba);      // base
}

/// A player's name over their character, its chip's bottom at screen point (x, y): white on a near-black violet chip
/// with the pink edge, so it reads over sky, walls and night alike; larger up close, never under 10 pixels. While the
/// player is heard talking (hud::speaking) the edge turns green and a green microphone stands before the name.
/// opacity 0..1 (playerTagOpacity).
inline void drawPlayerTag(HudText &hud, const char *name, float x, float y, double distance, float opacity, bool speaking) {
    const float a = std::clamp(opacity, 0.f, 1.f);
    if (a <= 0 || !name || !*name) return;
    const float px = hud.pixelW(), py = hud.pixelH();
    const float size = hud::tagTextSize(distance, py), sizePx = size / py;
    const float hPx = std::round(sizePx * 1.5f);
    const float padX = std::max(4.f, std::round(sizePx * .45f)) * px, h = hPx * py;
    // The microphone: 8t pixels tall, about the capitals' height and a third, whole pixels so its edges stay sharp.
    const float t = std::max(1.f, std::min(std::round(sizePx / 8), std::floor((hPx - 4) / 8)));
    const float voiceW = speaking ? 7 * t * px + padX * .6f : 0;
    const float w = 2 * padX + voiceW + hud.width(name, size);
    // On whole pixels, box and name together: the words are drawn on whole rows anyway, and moved against their box.
    const float left = hud.snapX(x - w / 2), top = hud.snapY(y) - h;
    const std::uint32_t edge = speaking ? PresenterText::kGreen : 0xFF3D8Bu;
    fillBox(hud, left, top, w, h, 0x11071800u | unsigned(0xC0 * a));
    drawRect(left, top, 2 * hud.thin() * px, h, (edge << 8) | unsigned(255 * a));
    if (speaking)
        drawMicGlyph(std::round((left + padX) / px) * px, std::round((top + (h - 8 * t * py) / 2) / py) * py, t, px, py,
                     (PresenterText::kGreen << 8) | unsigned(255 * a));
    const float tx = left + padX + voiceW, ty = hud.capsIn(top, h, size);
    shadowed(hud, name, tx, ty, size, 0xFAFAFA, a, 0);
}

}  // namespace sixm::larp
