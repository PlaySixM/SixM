// SixM Online race chevrons (adapters/larp/presenter_text.hpp), headless: the start arrows and the checkpoint chevron
// as the game module draws them through ViceHook's overlay, recorded here instead and seen through a pinhole camera.
// 0.2.42 player report: "the arrows move at 5 fps and take up a large portion of the screen".
//   steady   the start arrows draw the same at every clock time (0.2.42 lit them in turn every 250 ms)
//   size     every chevron stays small on 720p to 1440p, near and far: at most 2.2% (checkpoint) or 1.8% (start) of
//            the height plus its stroke (0.2.42: up to 6.25%, 0.2.42.4: 3%)
//   smooth   driving at 40 m/s at 60 fps the checkpoint chevron grows a little every frame, never in jumps, and a
//            character position one observation tick old changes nothing about it
//   overlap  from a car on the grid no start arrow covers another
//   frame    driving and turning at 60 fps the chevron moves on screen on every frame by a steady amount (no 5-20 Hz
//            steps: nothing waits for a tick or a clock), and the same camera draws it the same at any clock time
//   budget   the chevrons cover a sliver of the screen and cost the overlay few rectangles
// race-arrows-tests <suite>
#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace rec {
struct Item {
    bool text;
    float x, y, w, h;
    std::uint32_t rgba;
    std::string str;
};
std::vector<Item> items;
struct Image {
    int texture;
    float x, y, w, h, opacity;
};
std::vector<Image> images;  // drawImage calls (the soft ring)
int ringTexture = -1;       // what the presenter is given as its ring image (-1: none, as before 0.2.43)
bool strictScreen = false;  // the projection fails off screen, as GET_SCREEN_COORD_FROM_WORLD_COORD does
}  // namespace rec

// ViceHook's overlay calls (sdk/inc/main.h), recorded.
void drawRect(float x, float y, float w, float h, std::uint32_t rgba) {
    if (rgba & 0xFF) rec::items.push_back({false, x, y, w, h, rgba, {}});
}
void drawText(const char *utf8, float x, float y, float size, std::uint32_t rgba, int) {
    if (utf8 && *utf8 && (rgba & 0xFF)) rec::items.push_back({true, x, y, 0, size, rgba, utf8});
}
int createTexture(const char *) { return -1; }
void drawImage(int texture, float x, float y, float w, float h, float opacity) { rec::images.push_back({texture, x, y, w, h, opacity}); }

#include "adapters/larp/presenter_text.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <map>
#include <stdexcept>

namespace {
using namespace sixm;
using namespace sixm::larp;

void check(bool pass, const std::string &what) {
    if (!pass) throw std::runtime_error("failed: " + what);
}

constexpr std::uint64_t kNow = 10'000'000;

/// A camera looking along `heading` (clockwise degrees from +y, the server frame), as tools/hud-preview's.
struct Camera {
    float x, y, z, heading = 0, fov = 1.1f;
};

struct Box {
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;  // pixels
    int rects = 0;
    void add(const rec::Item &it, int w, int h) {
        x0 = std::min(x0, it.x * float(w));
        y0 = std::min(y0, it.y * float(h));
        x1 = std::max(x1, (it.x + it.w) * float(w));
        y1 = std::max(y1, (it.y + it.h) * float(h));
        ++rects;
    }
    float height() const { return rects ? y1 - y0 : 0; }
    float width() const { return rects ? x1 - x0 : 0; }
    bool meets(const Box &o) const { return rects && o.rects && x0 < o.x1 && o.x0 < x1 && y0 < o.y1 && o.y0 < y1; }
};

/// Draws `r` at `now` seen from `cam` on a w x h window, the character at `me`; returns the recorded items.
std::vector<PresenterText::Glow> glows;  // the lights the last draw() left for the game
std::vector<rec::Item> draw(PresentationRecord r, const Camera &cam, PresenterText::Where me, int w, int h, std::uint64_t now = kNow) {
    rec::items.clear();
    rec::images.clear();
    HudText hud;
    hud.setWindow(float(w), float(h));
    PresenterText text{hud};
    text.ringTexture = rec::ringTexture;
    r.flags = PresentationRecord::gameText;
    const float yaw = cam.heading * 3.14159265f / 180.f, f = 1.f / std::tan(cam.fov / 2), aspect = float(w) / float(h);
    const float fx = std::sin(yaw), fy = std::cos(yaw), rx = std::cos(yaw), ry = -std::sin(yaw);
    text.draw(r, now, me, [&](float wx, float wy, float wz, float &x, float &y) {
        const float vx = wx - cam.x, vy = wy - cam.y, vz = wz - cam.z;
        const float depth = vx * fx + vy * fy;
        if (depth < .5f) return false;
        x = .5f + .5f * f * (vx * rx + vy * ry) / depth / aspect;
        y = .5f - .5f * f * vz / depth;
        return !rec::strictScreen || (x >= 0 && x <= 1 && y >= 0 && y <= 1);
    });
    glows.assign(text.glows.begin(), text.glows.begin() + std::ptrdiff_t(text.glowCount));
    return rec::items;
}

/// The rects of one colour (0xRRGGBB), grouped by their alpha (each start arrow has its own).
std::map<unsigned, Box> boxes(const std::vector<rec::Item> &items, std::uint32_t rgb, int w, int h) {
    std::map<unsigned, Box> out;
    for (const auto &it : items)
        if (!it.text && (it.rgba >> 8) == rgb) out[it.rgba & 0xFF].add(it, w, h);
    return out;
}
Box box(const std::vector<rec::Item> &items, std::uint32_t rgb, int w, int h) {
    Box b;
    for (const auto &it : items)
        if (!it.text && (it.rgba >> 8) == rgb) b.add(it, w, h);
    return b;
}

/// The lobby at a start line on a road heading north (+y), checkpoint 1 far up the road; nothing else that ticks.
PresentationRecord lobby() {
    PresentationRecord r{};
    r.raceActive = 1;
    r.racers = 4;
    r.maxRacers = 8;
    r.raceStartAt = {1, 0, 0, 2, 30};
    r.raceStartAim = {1, 0, 10, 2, 0};
    r.raceFirstAt = {1, 3, 420, 2, 16};
    return r;
}
/// Racing to checkpoint `next` at (0, 400) with the one after it to the right (a right turn).
PresentationRecord racing() {
    PresentationRecord r{};
    r.raceActive = 1;
    r.position = 1;
    r.racers = 3;
    r.checkpoint = 1;
    r.checkpoints = 4;
    r.raceTimeMs = -1;
    r.next = {1, 0, 400, 2, 16};
    r.after = {1, 180, 440, 2, 16};
    r.raceNextFrom = {1, 0, 0, 2, 0};
    return r;
}

// Seats on the grid: a car two rows back (the camera behind and above it), and on foot at the line.
const Camera kGridCar{1.9f, -19.f, 3.0f}, kGridHigh{1.9f, -16.f, 5.5f}, kOnFoot{1.0f, -3.f, 3.6f};

void steady() {
    for (const auto &cam : {kGridCar, kGridHigh, kOnFoot}) {
        const auto first = draw(lobby(), cam, {cam.x, cam.y + 2, 2}, 1920, 1080, kNow);
        check(boxes(first, PresenterText::kGreen, 1920, 1080).size() >= 1, "the start arrows are drawn");
        for (std::uint64_t later : {16u, 125u, 250u, 375u, 500u, 750u}) {
            const auto again = draw(lobby(), cam, {cam.x, cam.y + 2, 2}, 1920, 1080, kNow + later);
            bool same = again.size() == first.size();
            for (std::size_t i = 0; same && i < first.size(); ++i)
                same = again[i].x == first[i].x && again[i].y == first[i].y && again[i].w == first[i].w && again[i].rgba == first[i].rgba;
            check(same, "the start arrows draw the same " + std::to_string(later) + " ms later: no stepped animation");
        }
    }
}

/// The start gate: its black and white cells touch, never a row of loose squares, and none hangs in front of the camera
/// (game test 12-24: "bits" in the air at the start line). It is gone once the race is under way.
void gate() {
    constexpr int w = 1920, h = 1080;
    const auto cell = [](const rec::Item &it) { return !it.text && ((it.rgba >> 8) == 0xF2F2F2 || (it.rgba >> 8) == 0x141414); };
    for (const auto &cam : {kGridCar, kGridHigh, kOnFoot, Camera{0, -1.f, 3.4f}, Camera{-3, .5f, 3.4f, 80.f}, Camera{0, -60.f, 4.f}}) {
        std::vector<rec::Item> cells;
        for (const auto &it : draw(lobby(), cam, {cam.x, cam.y + 2, 2}, w, h)) if (cell(it)) cells.push_back(it);
        for (const auto &c : cells) check(c.h <= .0901f, "no cell covers the view (" + std::to_string(c.h * h) + " px)");
        for (const auto &c : cells) {
            const bool touches = std::any_of(cells.begin(), cells.end(), [&](const rec::Item &o) {
                return &o != &c && o.x <= c.x + c.w + .001f && c.x <= o.x + o.w + .001f && o.y <= c.y + c.h + .001f && c.y <= o.y + o.h + .001f;
            });
            check(touches || cells.size() == 1, "every cell touches another");
        }
    }
    const auto drawn = [&](const PresentationRecord &r, std::uint64_t now) {
        const auto items = draw(r, kGridCar, {kGridCar.x, kGridCar.y + 2, 2}, w, h, now);
        return std::count_if(items.begin(), items.end(), cell);
    };
    auto r = lobby();
    check(drawn(r, kNow) >= 40, "the gate stands in the lobby");
    r.raceStart = kNow;
    r.raceTimeMs = -1;
    check(drawn(r, kNow + 1000) >= 40, "and for the first seconds of the race");
    check(drawn(r, kNow + 9000) == 0, "then it is gone");
}

void size() {
    for (const auto &[w, h] : {std::pair{1280, 720}, {1920, 1080}, {2560, 1440}}) {
        // The checkpoint chevron from 2 m to 900 m away, the camera 3 m up behind the car.
        for (float away : {2.f, 6.f, 15.f, 40.f, 100.f, 250.f, 500.f, 900.f}) {
            const Camera cam{0, 400 - away, 3.2f};
            const auto items = draw(racing(), cam, {0, 400 - away + 4, 2}, w, h);
            const auto b = box(items, PresenterText::kYellow, w, h);
            check(b.rects > 0, "the checkpoint chevron is drawn " + std::to_string(int(away)) + " m away");
            // Its size (2.2% of the height at most) plus the stroke and shadow: never more than 2.8% across or down.
            check(b.height() <= .028f * float(h) && b.width() <= .028f * float(h),
                  "the checkpoint chevron is modest " + std::to_string(int(away)) + " m away at " + std::to_string(h) + "p (" +
                      std::to_string(b.width()) + " x " + std::to_string(b.height()) + " px)");
            check(b.height() >= .009f * float(h), "and still visible " + std::to_string(int(away)) + " m away");
        }
        for (const auto &cam : {kGridCar, kGridHigh, kOnFoot}) {
            for (const auto &[alpha, b] : boxes(draw(lobby(), cam, {cam.x, cam.y + 2, 2}, w, h), PresenterText::kGreen, w, h))
                check(b.height() <= .024f * float(h) && b.width() <= .024f * float(h),
                      "a start arrow is modest at " + std::to_string(h) + "p (" + std::to_string(b.width()) + " x " +
                          std::to_string(b.height()) + " px)");
        }
    }
}

void smooth() {
    // 400 m to 20 m at 40 m/s, 60 frames a second. The character's position as the module had it in 0.2.42: the
    // observation tick's sample, up to 50 ms (2 m) old.
    constexpr int w = 1920, h = 1080;
    float last = -1;
    int frames = 0, grew = 0;
    for (float away = 400; away >= 20; away -= 40.f / 60.f, ++frames) {
        const Camera cam{0, 400 - away, 3.2f};
        const PresenterText::Where now{0, 400 - away + 4, 2}, tick{0, 400 - away + 4 - 2, 2};
        const auto items = draw(racing(), cam, now, w, h);
        const auto stale = draw(racing(), cam, tick, w, h);
        const auto b = box(items, PresenterText::kYellow, w, h), s = box(stale, PresenterText::kYellow, w, h);
        check(b.rects == s.rects && b.x0 == s.x0 && b.y0 == s.y0 && b.x1 == s.x1 && b.y1 == s.y1,
              "the chevron's size and place come from the projection, not the character's sampled position");
        if (last >= 0) {
            check(b.height() >= last - .01f, "it never shrinks while the car closes in");
            check(b.height() - last <= 1.5f, "it grows by at most 1.5 px a frame (" + std::to_string(b.height() - last) + ")");
            if (b.height() > last + .01f) ++grew;
        }
        last = b.height();
    }
    // Between its far size (1%, from about 170 m) and its near size (2.2%, from about 75 m) it grows on every frame.
    check(grew >= 100, "it grows over many frames, not in a few steps (" + std::to_string(grew) + " of " + std::to_string(frames) + ")");
}

void overlap() {
    for (const auto &[w, h] : {std::pair{1280, 720}, {1920, 1080}, {2560, 1440}})
        for (const auto &cam : {kGridCar, kGridHigh, kOnFoot}) {
            const auto arrows = boxes(draw(lobby(), cam, {cam.x, cam.y + 2, 2}, w, h), PresenterText::kGreen, w, h);
            check(!arrows.empty(), "a start arrow is drawn from every seat");
            for (auto a = arrows.begin(); a != arrows.end(); ++a)
                for (auto b = std::next(a); b != arrows.end(); ++b)
                    check(!a->second.meets(b->second), "no start arrow covers another at " + std::to_string(h) + "p");
        }
}
}  // namespace

/// The centre of the yellow chevron's rects (pixels).
std::pair<float, float> centre(const Box &b) { return {(b.x0 + b.x1) / 2, (b.y0 + b.y1) / 2}; }

void frame() {
    constexpr int w = 1920, h = 1080;
    // 250 m to 90 m from the checkpoint at 30 m/s, the camera swinging 0.04 degrees a frame (a long bend): 60 fps.
    std::vector<std::pair<float, float>> at;
    for (int f = 0; f < 300; ++f) {
        const float away = 250 - f * 30.f / 60.f, heading = -6.f + f * .04f;
        const Camera cam{-4.f + f * .02f, 400 - away, 3.2f, heading};
        const auto items = draw(racing(), cam, {cam.x, cam.y + 4, 2}, w, h);
        const auto b = box(items, PresenterText::kYellow, w, h);
        check(b.rects > 0, "the chevron is drawn on frame " + std::to_string(f));
        at.push_back(centre(b));
        // Same camera, any clock time (a 50 ms observation tick, a 200 ms timer): the same chevron.
        for (std::uint64_t later : {16u, 50u, 200u}) {
            const auto again = box(draw(racing(), cam, {cam.x, cam.y + 4, 2}, w, h, kNow + later), PresenterText::kYellow, w, h);
            check(again.rects == b.rects && again.x0 == b.x0 && again.y0 == b.y0 && again.x1 == b.x1 && again.y1 == b.y1,
                  "the chevron depends on the camera alone, not on the clock (" + std::to_string(later) + " ms)");
        }
    }
    std::vector<float> moves;
    for (std::size_t i = 1; i < at.size(); ++i)
        moves.push_back(std::hypot(at[i].first - at[i - 1].first, at[i].second - at[i - 1].second));
    auto sorted = moves;
    std::sort(sorted.begin(), sorted.end());
    const float median = sorted[sorted.size() / 2], most = sorted.back();
    int still = 0;
    for (float m : moves) still += m < .01f;
    check(still == 0, "the chevron moves on every frame while the camera does (" + std::to_string(still) + " still frames)");
    // A 5 Hz update at 60 fps holds 11 frames in 12 and moves 12 frames' worth on the 12th.
    check(most <= median * 2.5f + .5f, "it moves by a steady amount each frame, never in steps (median " + std::to_string(median) +
                                           " px, largest " + std::to_string(most) + " px)");
}

void budget() {
    // Every seat: on the grid (start arrows and checkpoint 1) and racing toward checkpoints near and far.
    struct Scene { PresentationRecord r; Camera cam; };
    std::vector<Scene> scenes;
    for (const auto &cam : {kGridCar, kGridHigh, kOnFoot}) scenes.push_back({lobby(), cam});
    for (float away : {6.f, 20.f, 60.f, 200.f}) scenes.push_back({racing(), Camera{0, 400 - away, 3.2f}});
    for (const auto &[w, h] : {std::pair{1280, 720}, {1920, 1080}, {2560, 1440}})
        for (const auto &s : scenes) {
            const auto items = draw(s.r, s.cam, {s.cam.x, s.cam.y + 2, 2}, w, h);
            float area = 0;
            int rects = 0, count = 0;
            for (std::uint32_t rgb : {PresenterText::kGreen, PresenterText::kYellow}) {
                const auto group = boxes(items, rgb, w, h);
                for (const auto &[alpha, b] : group) area += b.width() * b.height(), ++count;
            }
            for (const auto &it : items)  // the chevrons' rects with their shadows (black at the chevron's own alpha * 3/5)
                rects += !it.text && it.w * float(w) < 8 && ((it.rgba >> 8) == PresenterText::kGreen || (it.rgba >> 8) == PresenterText::kYellow);
            check(count > 0, "a chevron is drawn");
            check(area <= .0012f * float(w) * float(h),
                  "the chevrons cover at most 0.12% of the screen at " + std::to_string(h) + "p (" + std::to_string(area) + " px)");
            check(rects <= count * 22, "at most 22 coloured squares a chevron, 11 an arm (" + std::to_string(rects) + " for " + std::to_string(count) + ")");
        }
    // 0.2.42.4 drew 13 squares an arm at 3% (1080p); now 9 at 2.2%.
    check(PresenterText::chevronSteps(23.8f, 3.4f) + 1 <= 10, "a full-size arm is at most 10 squares");
    check(PresenterText::chevronSteps(8.f, 2.f) >= 3, "a small arm still has its squares");
}

// ---- race start circles, grid slots and checkpoints in the game's light (0.2.43 test) ---------------------------
// "Dockside Run / Stop here to race" stood over a dotted line of yellow squares across the road, seen far down the street,
// flickering. Now: the game's light (glows) and, near, one soft ring image; never a square.
namespace {
/// One start circle of 10 m radius at (0, 100) on a road heading north, not in a race.
PresentationRecord freeRoam() {
    PresentationRecord r{};
    r.raceAreaCount = 1;
    r.raceAreas[0].at = {1, 0, 100, 2, 10};
    std::snprintf(r.raceAreas[0].name, sizeof r.raceAreas[0].name, "Dockside Run");
    return r;
}
/// The camera `away` metres south of the circle, 3.2 m up behind a car, looking north at it.
Camera toward(float away) { return Camera{0, 100 - away, 3.2f}; }
PresenterText::Where at(const Camera &cam) { return {cam.x, cam.y + 4, 2}; }
int squares(const std::vector<rec::Item> &items) {
    int n = 0;
    for (const auto &it : items) n += !it.text;
    return n;
}
bool hasText(const std::vector<rec::Item> &items, const std::string &s) {
    for (const auto &it : items)
        if (it.text && it.str == s) return true;
    return false;
}
struct Ring {
    void set() { rec::ringTexture = 7; rec::strictScreen = true; }
    ~Ring() { rec::ringTexture = -1; rec::strictScreen = false; }
};
}  // namespace

void circle() {
    Ring ring;
    ring.set();
    constexpr int w = 1920, h = 1080;
    for (float away : {200.f, 156.f}) {  // the character beyond 150 m (4 m ahead of the camera): nothing at all
        const auto cam = toward(away);
        const auto items = draw(freeRoam(), cam, at(cam), w, h);
        check(items.empty() && rec::images.empty() && glows.empty(), "nothing of the circle " + std::to_string(int(away)) + " m away");
    }
    for (float away : {140.f, 100.f, 70.f}) {  // the light alone: no squares, no ring, no label
        const auto cam = toward(away);
        const auto items = draw(freeRoam(), cam, at(cam), w, h);
        check(items.empty(), "no square and no text " + std::to_string(int(away)) + " m away (" + std::to_string(items.size()) + " items)");
        check(rec::images.empty(), "no ring image beyond 60 m");
        check(glows.size() == 1 && glows[0].rgb == PresenterText::kYellow, "one yellow light over the circle");
        const auto &g = glows[0];
        check(g.x == 0 && g.y == 100 && g.z > 2 && g.z < 6 && g.range >= 10 && g.range <= 16, "over its centre, covering its 10 m");
        check(g.intensity > 0 && g.intensity <= PresenterText::kAreaIntensity, "never brighter than the start light");
    }
    {  // fading in: dimmer at 140 m than at 100 m, the same clock
        const auto distant = toward(140), mid = toward(100);
        draw(freeRoam(), distant, at(distant), w, h);
        const float dim = glows.at(0).intensity;
        draw(freeRoam(), mid, at(mid), w, h);
        check(dim < glows.at(0).intensity * .5f, "the light fades in over the last 30 m of its reach");
    }
    for (float away : {50.f, 30.f, 16.f}) {  // near: the soft ring on the road, faint
        const auto cam = toward(away);
        const auto items = draw(freeRoam(), cam, at(cam), w, h);
        check(squares(items) == 0, "never a square near the circle " + std::to_string(int(away)) + " m away");
        check(rec::images.size() == 1 && rec::images[0].texture == 7, "one soft ring image " + std::to_string(int(away)) + " m away");
        const auto &im = rec::images[0];
        check(im.opacity > 0 && im.opacity <= PresenterText::kAreaRingAlpha, "faint (at most 30%)");
        check(im.w > im.h && im.x + im.w / 2 > .45f && im.x + im.w / 2 < .55f, "a flat ellipse on the road ahead");
        check(hasText(items, "Stop here to race") == (away < PresenterText::kAreaLabelReach), "the name only within 40 m");
    }
    {  // the label is small
        const auto cam = toward(12);
        for (const auto &it : draw(freeRoam(), cam, at(cam), w, h))
            check(!it.text || it.h <= .0221f, "the circle's text is at most 2.2% of the height");
    }
    {  // standing in the circle: the light, no ring stretched across the screen
        const Camera cam{0, 98, 3.2f};
        draw(freeRoam(), cam, at(cam), w, h);
        check(glows.size() == 1 && rec::images.empty(), "inside the circle: the light alone");
    }
    {  // without the ring image (it could not be made): the light alone, still no squares
        rec::ringTexture = -1;
        const auto cam = toward(30);
        const auto items = draw(freeRoam(), cam, at(cam), w, h);
        check(squares(items) == 0 && rec::images.empty() && glows.size() == 1, "no ring image: the light and the name");
        rec::ringTexture = 7;
    }
    {  // in a race (or its lobby): no start circles at all
        auto r = freeRoam();
        r.raceActive = 1;
        const auto cam = toward(30);
        const auto items = draw(r, cam, at(cam), w, h);
        check(rec::images.empty() && glows.empty() && !hasText(items, "Stop here to race"), "no circles while in a race");
    }
}

void flicker() {
    // Driving in from 160 m to 5 m at 40 m/s, 60 frames a second: the light is there on every frame within 150 m, and
    // changes by a small step each frame (the fade and the slow pulse), never blinks; the ring comes and goes softly.
    Ring ring;
    ring.set();
    constexpr int w = 1920, h = 1080;
    float last = -1, lastRing = 0;
    std::uint64_t now = kNow;
    int frames = 0;
    for (float away = 160; away >= 5; away -= 40.f / 60.f, now += 16, ++frames) {
        const auto cam = toward(away);
        const auto items = draw(freeRoam(), cam, at(cam), w, h, now);
        check(squares(items) == 0, "no square on frame " + std::to_string(frames));
        const bool inReach = std::hypot(0.f, 4.f - away) <= PresenterText::kAreaReach - 1;
        if (!inReach) continue;
        check(glows.size() == 1, "the light on every frame within reach (frame " + std::to_string(frames) + ")");
        const float i = glows[0].intensity;
        if (last >= 0) check(std::fabs(i - last) <= 3.f, "the light changes smoothly (" + std::to_string(i - last) + " on frame " + std::to_string(frames) + ")");
        last = i;
        const float ringNow = rec::images.empty() ? 0.f : rec::images[0].opacity;
        if (ringNow > 0 && lastRing > 0) check(std::fabs(ringNow - lastRing) <= .02f, "the ring fades smoothly");
        lastRing = ringNow;
    }
    // The pulse: slow (2.4 s), gentle (the light between 75% and 100% of its brightness).
    float lo = 1e9f, hi = 0;
    for (std::uint64_t t = 0; t < 2400; t += 16) {
        const auto cam = toward(80);
        draw(freeRoam(), cam, at(cam), w, h, kNow + t);
        lo = std::min(lo, glows.at(0).intensity);
        hi = std::max(hi, glows.at(0).intensity);
    }
    check(hi <= PresenterText::kAreaIntensity + .01f && lo >= PresenterText::kAreaIntensity * .74f && hi - lo > 5, "a gentle pulse");
}

void grid() {
    constexpr int w = 1920, h = 1080;
    const Camera cam = kGridCar;
    // The lobby (4 racers): four small white lights on the slots behind the start line, two wide; no overlay for them.
    const auto items = draw(lobby(), cam, {cam.x, cam.y + 2, 2}, w, h);
    check(glows.size() == 4, "a light over each of the 4 racers' slots (" + std::to_string(glows.size()) + ")");
    for (const auto &g : glows) {
        check(g.rgb == 0xF2F2F2u && g.intensity <= PresenterText::kGridIntensity, "subtle white");
        check(g.y < 0 && (std::fabs(g.x - (-2.f)) < .01f || std::fabs(g.x - 2.f) < .01f), "behind the line, 4 m apart");
    }
    check(std::fabs(glows[0].y - (-6.f)) < .01f && std::fabs(glows[2].y - (-14.f)) < .01f, "rows from 6 m back, 8 m apart");
    // On foot: closer.
    auto foot = lobby();
    foot.raceFoot = 1;
    draw(foot, kOnFoot, {kOnFoot.x, kOnFoot.y + 2, 2}, w, h);
    check(glows.size() == 4 && std::fabs(glows[0].y - (-2.f)) < .01f && std::fabs(glows[0].x + .9f) < .01f, "on foot from 2 m back, 1.8 m apart");
    // After GO: no grid.
    auto going = lobby();
    going.raceStart = kNow - 1000;
    draw(going, cam, {cam.x, cam.y + 2, 2}, w, h);
    check(glows.empty(), "no grid lights once the race has started");
    // Far from the start (joined from the menu): no grid lights.
    const Camera away{1, -400, 3.2f};
    draw(lobby(), away, {away.x, away.y + 2, 2}, w, h);
    check(glows.empty(), "no grid lights from 400 m away");
}

void checkpoint() {
    Ring ring;
    ring.set();
    constexpr int w = 1920, h = 1080;
    // The next checkpoint 100 m ahead: a yellow light over it and the soft ring on the road; the chevron stays.
    const Camera cam{0, 300, 3.2f};
    auto items = draw(racing(), cam, {0, 304, 2}, w, h);
    check(glows.size() == 1 && glows[0].rgb == PresenterText::kYellow && glows[0].x == 0 && glows[0].y == 400, "a light over the checkpoint");
    check(rec::images.size() == 1 && rec::images[0].opacity <= PresenterText::kAreaRingAlpha, "the soft ring 100 m away");
    check(box(items, PresenterText::kYellow, w, h).rects > 0, "and the chevron");
    // 400 m away: no light, no ring.
    const Camera distant{0, 0, 3.2f};
    draw(racing(), distant, {0, 4, 2}, w, h);
    check(glows.empty() && rec::images.empty(), "nothing over a checkpoint 400 m away");
    // The finish: white.
    auto finish = racing();
    finish.raceNextFinish = 1;
    draw(finish, cam, {0, 304, 2}, w, h);
    check(glows.size() == 1 && glows[0].rgb == PresenterText::kWhite, "a white light over the finish");
}

int main(int argc, char **argv) try {
    if (argc != 2) return 2;
    const std::map<std::string, void (*)()> suites = {{"steady", steady}, {"size", size}, {"smooth", smooth}, {"overlap", overlap},
                                                              {"frame", frame}, {"budget", budget}, {"circle", circle},
                                                              {"flicker", flicker}, {"grid", grid}, {"checkpoint", checkpoint},
                                                              {"gate", gate}};
    suites.at(argv[1])();
    std::cout << "passed " << argv[1] << '\n';
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
