#pragma once
// Winter weathers: the snow the game itself has but shows nowhere. GTA VI 1.0.2.1 has no weather type that snows, so a
// SixM snow weather is three things on top of one of the game's weather types (world_settings.hpp):
//   - the snow level: snow on the ground, trees, roofs and cars, with tracks. The game works it out every frame as
//     `override >= 0 ? override : blend(previous weather, next weather)` (snowReaderRva); the override is one float the
//     game starts at -0.01 and no native writes. It is written only after the image's PE stamp and size and the bytes of
//     the code that reads it are checked: on any other build the rest of the weather still shows, without ground snow;
//   - falling snow: the game's snow machine effect, all around the camera (fall, below). Not its weather particles (hail,
//     rain): they take light from the sun and one lamp only, so in shade, under clouds and at night they are black;
//   - for the blizzard, the wind.
// The looks sit on dry weather types, or it would rain on the snow.
// The snow level alone leaves the ground bare: the sheet of snow on it is a pass of its own (Cover, below).
// Ported from Kerosene's weather.cpp (MIT, third_party/kerosene/LICENSE). This file has no game calls, so the tests can include it.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <string_view>

namespace sixm::larp::snow {
struct Look {
    std::string_view name;  ///< the server's weather name
    std::string_view base;  ///< the weather type under it (a weatherNames entry)
    float level;            ///< the game's snow level, 0 to 1
    float wind;             ///< SET_WIND_SPEED, below 0: the weather's own
    unsigned emitters;      ///< of falling snow by day (fall, below)
    float flake{1.6f};      ///< its size, and how far it drifts
};
// The record carries index + 1 (WorldSettings::snow): add new looks at the end only.
inline constexpr Look looks[] = {
    {"snow_clear", "clear", 1.f, -1.f, 0},
    {"snow_cloudy", "overcast", 1.f, -1.f, 0},
    {"snow_light", "overcast", 0.8f, -1.f, 5, 1.5f},
    {"snow", "overcast", 1.f, -1.f, 12},
    {"snow_heavy", "overcast", 1.f, -1.f, 28},
    {"blizzard", "overcast", 1.f, 12.f, 48, 2.f},
};
inline constexpr unsigned lookCount = unsigned(std::size(looks));
/// index + 1 of a snow weather, 0 for any other name.
constexpr unsigned find(std::string_view name) {
    for (unsigned i = 0; i < lookCount; ++i)
        if (looks[i].name == name) return i + 1;
    return 0;
}
constexpr const Look *look(unsigned id) { return id >= 1 && id <= lookCount ? &looks[id - 1] : nullptr; }

inline constexpr uint32_t gameBuild = 1794606036u;  // Xbox Series 1.0.2.1 (PE timestamp)
inline constexpr uint32_t imageSize = 0x0B06D000u;
inline constexpr uint64_t snowReaderRva = 0x01F6D020;    // sub rsp,28h; vmovss xmm0,[rip+08BD93DCh] (-> overrideRva)
inline constexpr uint64_t snowOverrideRva = 0x0AB46408;  // float
inline constexpr unsigned char snowReader[12] = {0x48, 0x83, 0xEC, 0x28, 0xC5, 0xFA, 0x10, 0x05, 0xDC, 0x93, 0xBD, 0x08};
inline constexpr float gameDecides = -0.01f;             // the value the game starts it at

/// Whether this is the build the addresses are from. Memory M: bool read(uint64_t address, void *out, size_t n).
template <class M> bool knownImage(const M &m, uint64_t base) {
    uint32_t pe = 0, stamp = 0, size = 0;
    return base && m.read(base + 0x3C, &pe, 4) && pe >= 0x40 && pe <= 0x1000 && m.read(base + pe + 8, &stamp, 4) &&
           m.read(base + pe + 0x18 + 0x38, &size, 4) && stamp == gameBuild && size >= imageSize;
}
/// The address of the snow level override, 0 when this is not the build the addresses are from.
template <class M> uint64_t bind(const M &m, uint64_t base) {
    unsigned char head[sizeof snowReader]{};
    float now = 0;
    if (!knownImage(m, base) || !m.read(base + snowReaderRva, head, sizeof head) || std::memcmp(head, snowReader, sizeof head) != 0 ||
        !m.read(base + snowOverrideRva, &now, 4) || !std::isfinite(now) || now < -1.f || now > 1.f)
        return 0;
    return base + snowOverrideRva;
}

/// The sheet of snow on streets, roofs and grass: the game's CFallenSnow object, a full-screen pass over everything
/// that is drawn, with the dictionary snow.ztd. Its mode (+0x220) is set to 0 when the object is made and by nothing
/// else in this build. Mode 0 begins the snow at 512 m from the camera (+0x3E8, worked out again when the camera has
/// moved a metre) while the data (FallenSnow.xml) ends it at 210 m, so the pass never draws and never loads its
/// textures, whatever the weather. Modes 2 and 3 are the whole map under snow, from the camera on. The shader mixes
/// their coverage from two places: near the camera the grid's tiles, of which this build has only a black fallback, and
/// farther than 210 m, or outside the map's rectangle, one map this build does not have, for which the game takes a
/// black texture. Black is no snow. So Cover sets the mode, puts the game's own white texture in the place of that map,
/// and turns the rectangle inside out: every place is outside it and takes the white map, near and far.
/// No game file is changed, nothing is written before the code that uses the fields is checked, and release puts every
/// value back.
namespace cover {
inline constexpr uint64_t objectRva = 0x092E32C8;    // CFallenSnow *
inline constexpr uint64_t handleRva = 0x09165030;    // the coverage map's dictionary, low 28 bits set: none
inline constexpr uint64_t coverageRva = 0x09165038;  // the coverage map, 0: the black texture
inline constexpr uint64_t whiteRva = 0x09F361D0;     // the game's 1x1 white texture
inline constexpr uint64_t constantsRva = 0x091651E8; // the map's corners as the pass last sent them, 0: it never ran
inline constexpr uint64_t rectRva = 0x06176240;      // constant: the map's west, south, east, north; only the pass reads it
inline constexpr float rect[4] = {-3584.f, -4096.f, 4608.f, 4096.f};
inline constexpr float insideOut[4] = {1e5f, 1e5f, -1e5f, -1e5f};  // the map's own coordinates stay between 0 and 1
// How snow lies on each material: two rows of 13 numbers (ground; trees, hedges, props) in a buffer per season. The
// sheet's modes draw with the third one, whose rows leave trees and hedges bare; winter's own covers them.
inline constexpr uint64_t winterRowsAt = 0x2A0, sheetRowsAt = 0x2B0;
inline constexpr uint64_t rowsVtableRva = 0x061E0360;
inline constexpr uint32_t rowsCount = 2;
inline constexpr uint16_t rowsStride = 0x34;
inline constexpr uint64_t modeAt = 0x220, enabledAt = 0x228, nearAt = 0x3E8, lastCameraAt = 0x3F0, texturesAt = 0x840;
struct Code { uint64_t rva; unsigned char bytes[14]; };
inline constexpr Code code[] = {
    {0x04DE61D9, {0x48, 0x8B, 0x05, 0xE8, 0xD0, 0x4F, 0x04, 0x8B, 0x88, 0x20, 0x02, 0x00, 0x00, 0xE8}},  // object, mode
    {0x00F6D5CF, {0x8B, 0x8E, 0x20, 0x02, 0x00, 0x00, 0xC5, 0xF8, 0x28, 0xF0, 0x83, 0xF9, 0x03, 0x74}},  // the update's mode
    {0x00F6D60C, {0xC7, 0x86, 0xE8, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xC5, 0xFA, 0x11, 0x35}},  // begins at 0 m
    {0x03A07D10, {0x48, 0x8B, 0x05, 0x21, 0xD3, 0x75, 0x05, 0x48, 0x85, 0xC0, 0x75, 0x07, 0x48, 0x8B}},  // coverage map
    {0x05781126, {0x48, 0x8B, 0x0D, 0xA3, 0x50, 0x7B, 0x04, 0x48, 0x89, 0x8E, 0xD8, 0x02, 0x00, 0x00}},  // white texture
    {0x03A07B03, {0xC1, 0xE0, 0x04, 0x48, 0x8B, 0x84, 0x06, 0xA0, 0x02, 0x00, 0x00, 0x48, 0x85, 0xC0}},  // the mode's rows
    {0x03A07945, {0xC5, 0xF8, 0x28, 0x05, 0xF3, 0xE8, 0x76, 0x02, 0xC5, 0xF8, 0x11, 0x05, 0x93, 0xD8}},  // rectangle
};
enum class Kind : uint32_t { off = 0, whole = 2, storm = 3 };

/// Drives the object. Memory M: read(address, void *, size), write(address, const void *, size) and
/// writeConstant(...), the same for the game's read-only data; every call checked.
class Cover {
  public:
    enum class State { unchecked, ready, unusable };
    /// Once per frame while snow should lie. False: not (yet) on; `state` says whether to ask again.
    template <class M> bool set(const M &m, uint64_t base, Kind kind) {
        if (kind == Kind::off) return release(m);
        uint64_t object = 0;
        if (!check(m, base) || !find(m, object)) return false;
        const uint32_t want = uint32_t(kind);
        uint32_t mode = 0, handle = 0;
        uint64_t map = 0, white = 0;
        float seen[4]{};
        if (!m.read(object + modeAt, &mode, 4) || !m.read(base_ + handleRva, &handle, 4) || !m.read(base_ + coverageRva, &map, 8) ||
            !m.read(base_ + whiteRva, &white, 8) || !m.read(base_ + rectRva, seen, sizeof seen)) return false;
        if (object_ != object) { object_ = object; before_ = mode; kind_ = Kind::off; winter_ = sheet_ = 0; }
        // What the pass draws with first, the mode that starts it last.
        if (!map && (handle & 0x0FFFFFFFu) == 0x0FFFFFFFu) {
            if (!white || !m.write(base_ + coverageRva, &white, 8)) return false;
            white_ = white;
        }
        if (std::memcmp(seen, insideOut, sizeof seen) != 0 && !m.writeConstant(base_ + rectRva, insideOut, sizeof insideOut)) return false;
        if (!exchangeRows(m)) return false;
        if (mode != want && !m.write(object + modeAt, &want, 4)) return false;
        if (kind_ != kind && !recompute(m)) return false;
        kind_ = kind;
        return true;
    }
    /// The game's own again. True once nothing is held.
    template <class M> bool release(const M &m) {
        if (!object_) return true;
        uint64_t now = 0, map = 0;
        const uint64_t none = 0;
        if (!m.read(base_ + objectRva, &now, 8)) return false;
        if (now == object_ && (!m.write(object_ + modeAt, &before_, 4) || !recompute(m) || !returnRows(m))) return false;
        if (!m.writeConstant(base_ + rectRva, rect, sizeof rect)) return false;
        if (white_ && (!m.read(base_ + coverageRva, &map, 8) ||
                       (map == white_ && !m.write(base_ + coverageRva, &none, 8)))) return false;
        object_ = white_ = winter_ = sheet_ = 0;
        kind_ = Kind::off;
        return true;
    }
    bool holding() const { return object_ != 0; }
    bool rows() const { return winter_ != 0; }  // trees and hedges take snow too
    State state() const { return state_; }
    uint64_t object() const { return object_; }

  private:
    template <class M> bool check(const M &m, uint64_t base) {
        if (state_ != State::unchecked) return state_ == State::ready;
        state_ = State::unusable;
        if (!knownImage(m, base)) return false;
        for (const auto &c : code) {
            unsigned char seen[sizeof c.bytes]{};
            if (!m.read(base + c.rva, seen, sizeof seen) || std::memcmp(seen, c.bytes, sizeof seen) != 0) return false;
        }
        float seen[4]{};
        if (!m.read(base + rectRva, seen, sizeof seen) || std::memcmp(seen, rect, sizeof seen) != 0) return false;
        base_ = base;
        state_ = State::ready;
        return true;
    }
    /// The object, once the game has made it and its fields look like one.
    template <class M> bool find(const M &m, uint64_t &object) const {
        uint32_t mode = 0;
        unsigned char enabled = 0;
        return m.read(base_ + objectRva, &object, 8) && object && !(object & 7) && m.read(object + modeAt, &mode, 4) &&
               mode <= 3 && m.read(object + enabledAt, &enabled, 1) && enabled <= 1;
    }
    /// One of the season's row buffers.
    template <class M> bool isRows(const M &m, uint64_t at) const {
        struct { uint64_t vtable; uint32_t count; uint16_t stride, flags; } head{};
        return at && !(at & 7) && m.read(at, &head, sizeof head) && head.vtable == base_ + rowsVtableRva &&
               head.count == rowsCount && head.stride == rowsStride;
    }
    /// Winter's rows in the sheet's place and the sheet's in winter's. Exchanged, not copied: the game frees both when it
    /// shuts down, each once, whether or not we got to put them back. Buffers that look different stay: snow, bare trees.
    template <class M> bool exchangeRows(const M &m) {
        uint64_t winter = 0, sheet = 0;
        if (!m.read(object_ + winterRowsAt, &winter, 8) || !m.read(object_ + sheetRowsAt, &sheet, 8)) return false;
        if (winter_ && winter == sheet_ && sheet == winter_) return true;
        winter_ = sheet_ = 0;
        if (winter == sheet || !isRows(m, winter) || !isRows(m, sheet)) return true;
        if (!m.write(object_ + sheetRowsAt, &winter, 8)) return false;
        if (!m.write(object_ + winterRowsAt, &sheet, 8)) { m.write(object_ + sheetRowsAt, &sheet, 8); return false; }
        winter_ = winter;
        sheet_ = sheet;
        return true;
    }
    template <class M> bool returnRows(const M &m) {
        if (!winter_) return true;
        uint64_t winter = 0, sheet = 0;
        if (!m.read(object_ + winterRowsAt, &winter, 8) || !m.read(object_ + sheetRowsAt, &sheet, 8)) return false;
        if (winter == sheet_ && sheet == winter_) {
            if (!m.write(object_ + winterRowsAt, &winter_, 8)) return false;
            if (!m.write(object_ + sheetRowsAt, &sheet_, 8)) { m.write(object_ + winterRowsAt, &sheet_, 8); return false; }
        }
        winter_ = sheet_ = 0;
        return true;
    }
    /// A last camera position far off: the game works the near distance out again on its next frame.
    template <class M> bool recompute(const M &m) const {
        const float away = 1e9f;
        return m.write(object_ + lastCameraAt, &away, 4);
    }
    State state_{State::unchecked};
    uint64_t base_{}, object_{}, white_{};
    uint64_t winter_{}, sheet_{};  // the exchanged row buffers, 0: each in its own place
    uint32_t before_{};  // the mode the game had
    Kind kind_{Kind::off};
};
}  // namespace cover

/// The falling snow: the game's own snow machine effect (ent_amb_snowmachine, asset core), whose flakes are lit by the sky
/// and by lamps and are hidden by what is in front of them. From its data (24 December): an emitter makes about 290
/// flakes of 2 to 2.5 cm a second, they live 3.5 to 5 s and drift down at about 0.35 m/s, so they sink some 1.5 m only
/// and have to be made all through the air around the camera, not above it. Every emitter therefore jumps to another
/// place in a box around the camera each frame. (The game drops the flakes of an emitter that is outside the picture at
/// that moment, so only a part of them shows.) Nothing is made under a roof: Sky knows the highest thing at each spot.
/// The box, the size, and the numbers of snow and snow_heavy by day were chosen in the game on 24 December.
namespace fall {
inline constexpr const char *effect = "ent_amb_snowmachine", *asset = "core";
inline constexpr unsigned most = 64;     // emitters: as many as were tried in the game (no slower at 30 frames a second)
struct Box { float across{12.f}, below{2.f}, above{4.f}, ahead{5.f}; };  // metres, about a point `ahead` of the camera
struct Point { float x, y, z; };
/// 0 by day, 1 at night: white flakes hardly show in the dark, so more of them fall and they are brighter.
constexpr float night(float hour) { return 1.f - std::clamp(std::min(hour - 5.5f, 20.5f - hour), 0.f, 1.f); }
constexpr unsigned emitters(unsigned byDay, float night) { return std::min(most, unsigned(float(byDay) * (1.f + night) + .5f)); }
constexpr float brightness(float night) { return 1.f + .4f * night; }
/// On the move the same flakes are spread over more air. 0: standing or walking, 1: from 10 m/s, smooth in between.
constexpr float pace(float speed) { const float t = std::clamp((speed - 2.f) / 8.f, 0.f, 1.f); return t * t * (3.f - 2.f * t); }
/// How many emitters at that pace: `snow` (12 by day) comes to the most, as seen in the game on 24 December; the others
/// in proportion. Counted from the day's number, so light snow stays the thinner one at night too.
constexpr unsigned moving(unsigned byDay, unsigned still, float pace) {
    const unsigned full = std::max(still, std::min(most, byDay * most / 12u));
    return still + unsigned(float(full - still) * pace + .5f);
}
/// Looks that would need more than the most get larger flakes instead: a quarter at full pace, in steps too small to see.
constexpr float grown(unsigned byDay, float pace) { return byDay > 12 ? 1.f + .05f * float(int(pace * 5.f + .5f)) : 1.f; }

/// How the camera moves, smoothed over about 0.2 s: 60 m/s at most, nothing after a teleport, as before across a cut
/// to another camera near by (the car goes on).
class Motion {
  public:
    void see(Point at, uint64_t us) {
        const float dt = us_ && us > us_ ? float(us - us_) / 1e6f : 0.f;
        const Point d{at.x - at_.x, at.y - at_.y, at.z - at_.z};
        const float gone = std::hypot(d.x, d.y, d.z);
        if (us_ && us == us_) return;
        if (!us_ || dt > .5f || gone > 15.f) speed_ = {};
        else if (gone < 100.f * dt + 1.f) {
            const float k = std::min(1.f, dt * 5.f);
            speed_ = {speed_.x + (d.x / dt - speed_.x) * k, speed_.y + (d.y / dt - speed_.y) * k, speed_.z + (d.z / dt - speed_.z) * k};
            if (const float v = metres(); v > 60.f) speed_ = {speed_.x * 60.f / v, speed_.y * 60.f / v, speed_.z * 60.f / v};
        }
        at_ = at;
        us_ = us;
    }
    Point speed() const { return speed_; }
    float metres() const { return std::hypot(speed_.x, speed_.y, speed_.z); }  // a second

  private:
    Point at_{}, speed_{};
    uint64_t us_{};
};

/// The air the emitters fill: a box about `centre`, drawn out by `stretch` metres along `along`.
struct Air { Point centre, along; float stretch; };
/// For a camera that stands, the box `ahead` of it. Moving into the picture, the box goes on by `lead` seconds and gets
/// longer. Any other movement leads by 3 m at most: a camera that looks back from a car would have the whole box behind
/// it, and the game drops the flakes of emitters outside the picture (driving clip of 24 December, 05:50).
/// yaw and pitch: the camera's, in radians.
inline Air air(Point camera, float yaw, float pitch, Point speed, const Box &box, float lead) {
    const Point f{-std::sin(yaw) * std::cos(pitch), std::cos(yaw) * std::cos(pitch), std::sin(pitch)};
    const float into = speed.x * f.x + speed.y * f.y + speed.z * f.z, on = std::max(0.f, into) * lead;
    const Point side{(speed.x - f.x * into) * lead, (speed.y - f.y * into) * lead, (speed.z - f.z * into) * lead};
    const float off = std::hypot(side.x, side.y, side.z), part = off > 3.f ? 3.f / off : 1.f;
    return {{camera.x - std::sin(yaw) * box.ahead + f.x * on + side.x * part, camera.y + std::cos(yaw) * box.ahead + f.y * on + side.y * part,
             camera.z + f.z * on + side.z * part}, f, std::max(0.f, into) * .5f};
}

class Sky {
  public:
    static constexpr float cellM = 2.f;
    static constexpr int side = 32;                 // cells kept, across: they wrap, the world is not stored
    static constexpr uint64_t freshMs = 20000, againMs = 5000;
    /// Looks at up to `probes` of the cells the air can touch, those never seen first and then the oldest. Probe:
    /// bool(float x, float y, float &top): the height of the highest thing there; false: no answer.
    template <class P> unsigned look(const Air &air, float across, uint64_t now, unsigned probes, P &&probe) {
        unsigned asked = 0;
        const int reach = std::min(side / 2 - 1, int((across + air.stretch) / 2 / cellM) + 1), cx = cell(air.centre.x), cy = cell(air.centre.y);
        const float half = air.stretch / 2, wide = across / 2 + cellM * 1.25f;  // a cell may stick in by its half
        const float flat = std::max(air.along.x * air.along.x + air.along.y * air.along.y, 1e-4f);  // looking down: shorter on the ground
        for (; asked < probes; ++asked) {
            int bx = 0, by = 0;
            uint64_t oldest = now;
            for (int dy = -reach; dy <= reach; ++dy)
                for (int dx = -reach; dx <= reach; ++dx) {
                    const float x = (float(cx + dx) + .5f) * cellM - air.centre.x, y = (float(cy + dy) + .5f) * cellM - air.centre.y;
                    const float t = std::clamp((x * air.along.x + y * air.along.y) / flat, -half, half);
                    if (std::fabs(x - t * air.along.x) > wide || std::fabs(y - t * air.along.y) > wide) continue;  // no emitter comes there
                    const Cell &c = at(cx + dx, cy + dy);
                    const uint64_t seen = c.x == cx + dx && c.y == cy + dy ? c.seen : 0;
                    if (seen < oldest) { oldest = seen; bx = cx + dx; by = cy + dy; }
                }
            if (oldest == now || (oldest && now - oldest < againMs)) break;
            float top = 0;
            const bool known = probe((float(bx) + .5f) * cellM, (float(by) + .5f) * cellM, top);
            at(bx, by) = {bx, by, now ? now : 1, top, known};
        }
        return asked;
    }
    /// Whether snow can be at a place: only where the sky was seen above it.
    bool open(Point p, uint64_t now) const {
        const int x = cell(p.x), y = cell(p.y);
        const Cell &c = cells_[index(x, y)];
        return c.seen && c.known && c.x == x && c.y == y && now - c.seen < freshMs && p.z > c.top;
    }

  private:
    struct Cell { int x{}, y{}; uint64_t seen{}; float top{}; bool known{}; };
    static int cell(float v) { return int(std::floor(v / cellM)); }
    static unsigned index(int x, int y) { return unsigned(y & (side - 1)) * side + unsigned(x & (side - 1)); }
    Cell &at(int x, int y) { return cells_[index(x, y)]; }
    Cell cells_[side * side]{};
};

/// The next place of an emitter; false when none under the open sky was found.
inline bool place(const Sky &sky, const Air &air, const Box &box, uint64_t now, uint32_t &seed, Point &out, bool roofs = true) {
    const auto part = [&seed] { seed = seed * 1664525u + 1013904223u; return float(seed >> 8) / float(1u << 24); };
    for (int i = 0; i < 8; ++i) {
        const float a = part(), b = part(), c = part(), d = (part() - .5f) * air.stretch;
        const Point p{air.centre.x + (a - .5f) * box.across + d * air.along.x, air.centre.y + (b - .5f) * box.across + d * air.along.y,
                      air.centre.z - box.below + c * (box.above + box.below) + d * air.along.z};
        if (!roofs || sky.open(p, now)) { out = p; return true; }
    }
    return false;
}
}  // namespace fall

/// What the game should show, driven once per frame. The ground follows the weather's own blend; a joiner gets it at
/// once. Game G:
///   bool level(float)                 the snow level override (gameDecides: handed back)
///   bool cover(bool)                  the sheet of snow (Cover), asked every frame while a look is on
///   bool wind(float)                  below 0: the weather's own
/// Whatever the game does not take is asked again every retryMs.
class Presentation {
    static constexpr uint64_t retryMs = 2000;
    static constexpr float coveredFrom = 0.5f;  // the level the sheet of snow comes and goes at
    unsigned shown_{};        // the look applied, 0: none
    bool ground_{}, covered_{};
    float wind_{-1.f};        // the wind the game took from us, below 0: its own
    float level_{}, from_{}, to_{};
    uint64_t start_{}, length_{}, windAt_{};

  public:
    template <class G> void update(unsigned target, uint64_t now, float seconds, G &&game) {
        const Look *want = look(target);
        if (!want) target = 0;
        if (target != shown_) {
            from_ = ground_ ? level_ : 0.f;
            to_ = want ? want->level : 0.f;
            start_ = now;
            length_ = uint64_t(std::max(0.f, seconds) * 1000.f);
            windAt_ = 0;
            shown_ = target;
            if (want) ground_ = true;
        }
        const float breeze = want && want->wind >= 0 ? want->wind : -1.f;
        if (breeze != wind_ && now >= windAt_) {
            if (game.wind(breeze)) wind_ = breeze;
            windAt_ = now + retryMs;
        }
        if (ground_) {
            const float t = length_ && now < start_ + length_ ? float(now - start_) / float(length_) : 1.f;
            const float next = from_ + (to_ - from_) * t;
            const bool melted = !shown_ && t >= 1.f;
            if (!melted && next >= coveredFrom) { game.cover(true); covered_ = true; }
            else if (covered_) covered_ = !game.cover(false);
            if (melted) ground_ = !game.level(gameDecides) || covered_;  // the game's own again
            else game.level(next);
            level_ = next;
        }
    }
    /// Everything handed back at once (leaving). True once nothing is held.
    template <class G> bool release(G &&game) {
        if (wind_ >= 0 && game.wind(-1.f)) wind_ = -1.f;
        if (covered_) covered_ = !game.cover(false);
        if (ground_) ground_ = !game.level(gameDecides);
        shown_ = 0;
        level_ = from_ = to_ = 0;
        length_ = 0;
        return !holding();
    }
    bool holding() const { return ground_ || covered_ || wind_ >= 0; }
    unsigned shown() const { return shown_; }
    float level() const { return level_; }
};
}  // namespace sixm::larp::snow
