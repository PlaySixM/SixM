#pragma once
// SixM Builder (online.builder): what a house is made of. The kit is a table of the game's own models with their boxes; build() turns a
// house document (shared/house_plan.hpp) into the pieces to create. Every game builds the same pieces from the same document, so no
// piece list crosses the network. Pure C++: no game calls.
//
// Why these models, their sizes and what they cannot do was measured. The boxes were read from the game's files;
// how the pieces look together has not been seen yet, so a piece is swapped by changing its row here and nothing else.
//
// The house's own axes: x to the right and y away from the street (metres from the lot's front left corner), z up from the top of the
// ground floor. A rotation is the game's order 2: R = Rz(yaw) * Rx(pitch) * Ry(roll), radians.
//
//   3.55 -- top of the next floor        a wall model: a smooth panel 3.17 high, above it 0.42 of thinner steel frame, which the edge band
//   3.12 -- underside of the ceiling     outside and the ceiling inside hide. Laid flat it is a floor, a ceiling, a roof, a step; upside
//   0.00 -- top of the floor             down it is the foundation, 3.2 m deep, so a lot on a slope shows no gap.
#include "house_plan.hpp"
#include "rage_key.hpp"
#include <numbers>

namespace sixm::house {

inline constexpr float kCell = 3.f;      ///< metres; the wall panels are 1.5, 3.0 and 6.0 long, so no other size fits them
inline constexpr float kStorey = 3.55f;  ///< floor to floor; the stairs rise 3.36 and one more step
inline constexpr float kClear = 3.12f;   ///< floor to ceiling
/// How high the floor's top stands over the highest ground under the house, by the document's base.
inline constexpr std::array<float, 3> kBaseHeight{.20f, .60f, 1.f};

struct Vec {
    float x{}, y{}, z{};
    friend Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
    friend Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
    friend Vec operator*(Vec a, float k) { return {a.x * k, a.y * k, a.z * k}; }
};
inline float dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec cross(Vec a, Vec b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

// ---- the table --------------------------------------------------------------------------------------------------------------------
enum Row : std::uint8_t {
    wall1c, wall2c, wall4c, wall1d, wall2d, wall4d,
    travertine15, travertine10, travertine08, travertine05, travertineWide,
    stone15, stone125, stone08, stoneWide,
    wood125, wood10, wood07, wood05, slats30, slats15,
    glassWall3, glassWall15, glassHalf15, glassSlim, glassRail, window17, window09,
    frame1, frame2, doorPanel, doorGlazed, doorPlainL, doorPlainR, doorGlassL, doorGlassR, garageDoor,
    stairFlight, column, balustrade, picket, wardrobe, awning15, awning30, lamp,
    metalFence, gateL, gateR, pathSlab, hedgeRow, palm, oak, bushPalm, lampPost, wallLamp, mailboxPost,
    kRows
};
struct Model {
    const char *name;
    Vec lo, hi;            ///< its box around its own origin
    std::uint8_t wide{0};  ///< the axis its width lies on (0 x, 1 y); its height is z, its thickness the other one
    bool hollow{false};    ///< a frame or a flight: its box is not solid
};
inline constexpr std::array<Model, kRows> kKit{{
#include "house_kit_models.inc"
}};
/// The game's key of each row's model.
inline const std::array<std::uint64_t, kRows> &kitKeys() {
    static const auto keys = [] {
        std::array<std::uint64_t, kRows> k{};
        for (std::size_t i = 0; i < k.size(); ++i) k[i] = kKit[i].name ? rage::key64(kKit[i].name) : 0;
        return k;
    }();
    return keys;
}
inline float thick(Row r) { return kKit[r].wide ? kKit[r].hi.x - kKit[r].lo.x : kKit[r].hi.y - kKit[r].lo.y; }
inline float wide(Row r) { return kKit[r].wide ? kKit[r].hi.y - kKit[r].lo.y : kKit[r].hi.x - kKit[r].lo.x; }
inline float tall(Row r) { return kKit[r].hi.z - kKit[r].lo.z; }

// ---- pieces -----------------------------------------------------------------------------------------------------------------------
enum class Part : std::uint8_t { wall, finish, floor, ceiling, band, base, opening, door, stairs, porch, lamp, fitting, outside };
struct Piece {
    Row row{};
    Part part{};
    std::uint8_t level{};
    std::int16_t door{-1};     ///< which of House::doors moves it
    bool solid{true};          ///< false: only to look at (thin panels on a wall that is solid itself)
    bool indoor{false};        ///< only seen from inside: left out while nobody is near
    bool ground{false};        ///< stands on the ground: the game puts it on the height it finds there
    Vec at;
    float pitch{}, roll{}, yaw{};
    // Where a door leaf goes when its door opens.
    Vec openAt;
    float openYaw{};
    bool openGone{false};      ///< it has no way to move (the garage door): gone while open
};
struct Door {
    Edge at;
    std::uint8_t level{}, kind{};
    bool outside{};            ///< between a room and the outside
    Vec centre;                ///< the middle of the way through, on the floor
};
struct House {
    std::vector<Piece> pieces;
    std::vector<Door> doors;
    Vec lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f}; ///< around all pieces but the garden's
};

struct Axes { Vec x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1}; };
inline Vec turned(const Axes &a, Vec v) { return a.x * v.x + a.y * v.y + a.z * v.z; }
/// The axes of a rotation in the game's order 2, and back.
inline Axes axesOf(float pitch, float roll, float yaw) {
    const float cp = std::cos(pitch), sp = std::sin(pitch), cr = std::cos(roll), sr = std::sin(roll), cy = std::cos(yaw), sy = std::sin(yaw);
    return {{cy * cr - sy * sp * sr, sy * cr + cy * sp * sr, -cp * sr}, {-sy * cp, cy * cp, sp}, {cy * sr + sy * sp * cr, sy * sr - cy * sp * cr, cp * cr}};
}
inline void anglesOf(const Axes &a, float &pitch, float &roll, float &yaw) {
    pitch = std::asin(std::clamp(a.y.z, -1.f, 1.f));
    if (std::fabs(a.y.z) > .9999f) { // lying flat: roll and yaw turn about the same line
        roll = 0;
        yaw = std::atan2(a.x.y, a.x.x);
    } else {
        roll = std::atan2(-a.x.z, a.z.z);
        yaw = std::atan2(-a.y.x, a.y.y);
    }
}

namespace detail {
inline constexpr Vec kUp{0, 0, 1};
inline constexpr float kHalfWall = .106f, kSink = .05f, kPi = std::numbers::pi_v<float>;

/// The panels one style uses: on the wall, over and under an opening, beside it, along the roof's edge.
struct Family { Row tile, half, head, strip, low, band, bandWide; };
inline constexpr Family kTravertine{travertine15, travertine15, travertine10, travertine05, travertine05, travertine08, travertineWide};
inline constexpr Family kStone{stone15, stone15, stone125, wood05, wood05, stone08, stoneWide};
inline constexpr Family kWood{wood125, wood125, wood10, wood05, wood05, wood07, wood125};
enum class Cover : std::uint8_t { none, tiles, slats, half };
struct Style { Cover cover; const Family *family; bool paintD; };
inline Style outsideStyle(std::uint8_t i) {
    switch (i) {
    case 0: return {Cover::slats, &kTravertine, false};           // siding
    case 2: case 4: return {Cover::tiles, &kWood, false};         // cedar, shingles
    case 3: return {Cover::tiles, &kStone, false};                // brick
    case 5: return {Cover::tiles, &kTravertine, false};           // battens
    default: return {Cover::none, &kTravertine, false};           // stucco
    }
}
inline Style roomStyle(std::uint8_t i) {
    switch (i) {
    case 1: case 8: return {Cover::none, &kTravertine, true};     // sage, greentile
    case 5: return {Cover::tiles, &kWood, false};                 // darkwood
    case 3: return {Cover::slats, &kTravertine, false};           // shiplap
    case 6: return {Cover::half, &kTravertine, false};            // halftile
    case 2: case 7: return {Cover::tiles, &kTravertine, false};   // panelling, metro
    case 9: case 10: return {Cover::tiles, &kStone, false};       // splashback, concrete
    default: return {Cover::none, &kTravertine, false};           // cream, wallpaper
    }
}
inline const Family &roofFamily(std::uint8_t i) { return i == 1 ? kTravertine : i == 3 ? kWood : kStone; }

/// An edge as a frame of its own: u along it, n towards side 1.
struct Frame {
    Vec mid, u, n;
    explicit Frame(const Edge &e)
        : mid{(e.x + (e.v ? 0.f : .5f)) * kCell, (e.y + (e.v ? .5f : 0.f)) * kCell, 0}, u{e.v ? 0.f : 1.f, e.v ? 1.f : 0.f, 0},
          n{e.v ? 1.f : 0.f, e.v ? 0.f : 1.f, 0} {}
    Vec at(float along, float out, float z) const { return mid + u * along + n * out + Vec{0, 0, z}; }
};

class Builder {
  public:
    Builder(const Plan &p, const std::vector<Level> &A, float drop) : p_(p), A_(A), drop_(drop), ways_(waysOut(p, A)) {}
    House run() {
        for (std::size_t i = 0; i < p_.levels.size(); ++i) {
            level_ = std::uint8_t(i);
            floor_ = kStorey * float(i);
            l_ = &A_[i];
            finish_ = finishes(p_.levels[i], *l_);
            hole_ = Grid<std::uint8_t>{0};
            for (const auto &s : p_.levels[0].stairs)
                for (const auto &c : stairCells(s)) hole_.set(c.x, c.y, 1);
            walls();
            for (const auto &o : p_.levels[i].openings) opening(o);
            corners();
            floors();
            if (i == 0) porch();
            for (const auto &c : p_.levels[i].closets) {
                const Frame f(c.at);
                const Vec in = f.n * (c.side ? 1.f : -1.f);
                put(wardrobe, Part::fitting, f.mid + in * (kHalfWall + .32f) + Vec{0, 0, floor_ + 1.f}, kUp, in * -1.f).indoor = true;
            }
            for (const auto &s : p_.levels[i].stairs) stairs(s);
        }
        level_ = 0;
        floor_ = 0;
        if (p_.steps) for (const auto &w : ways_) steps(w);
        for (const auto &i : p_.items) item(i);
        return std::move(out_);
    }

  private:
    const Plan &p_;
    const std::vector<Level> &A_;
    const float drop_;
    const std::vector<WayOut> ways_;
    House out_;
    std::uint8_t level_{};
    float floor_{};
    const Level *l_{};
    std::vector<RoomFinish> finish_;
    Grid<std::uint8_t> hole_{0};

    /// One piece: its origin at `at`, its height along h, its thickness along t.
    Piece &origin(Row row, Part part, Vec at, Vec h, Vec t) {
        const Axes a = kKit[row].wide ? Axes{t, cross(h, t), h} : Axes{cross(t, h), t, h};
        Piece q;
        q.row = row;
        q.part = part;
        q.level = level_;
        q.at = at;
        anglesOf(a, q.pitch, q.roll, q.yaw);
        if (part != Part::outside) {
            for (int i = 0; i < 8; ++i) {
                const Vec c = at + turned(a, {i & 1 ? kKit[row].hi.x : kKit[row].lo.x, i & 2 ? kKit[row].hi.y : kKit[row].lo.y, i & 4 ? kKit[row].hi.z : kKit[row].lo.z});
                out_.lo = {std::min(out_.lo.x, c.x), std::min(out_.lo.y, c.y), std::min(out_.lo.z, c.z)};
                out_.hi = {std::max(out_.hi.x, c.x), std::max(out_.hi.y, c.y), std::max(out_.hi.z, c.z)};
            }
        }
        out_.pieces.push_back(q);
        return out_.pieces.back();
    }
    /// The same with the middle of its box at `centre`.
    Piece &put(Row row, Part part, Vec centre, Vec h, Vec t) {
        const Axes a = kKit[row].wide ? Axes{t, cross(h, t), h} : Axes{cross(t, h), t, h};
        return origin(row, part, centre - turned(a, (kKit[row].lo + kKit[row].hi) * .5f), h, t);
    }
    void look(Row row, Part part, Vec centre, Vec h, Vec t) { put(row, part, centre, h, t).solid = false; }

    bool room(const Edge &e, int side) const { return l_->roomAt(sideCell(e, side)) >= 0; }
    /// The finish of the face an edge shows to one side.
    Style face(const Edge &e, int side) const {
        const int id = l_->roomAt(sideCell(e, side));
        return id >= 0 ? roomStyle(finish_[std::size_t(id)].walls) : outsideStyle(p_.outside);
    }
    bool paintD(const Edge &e) const { return room(e, 0) && room(e, 1) && (face(e, 0).paintD || face(e, 1).paintD); }
    const OpeningAt *openingAt(const Edge &e) const {
        for (const auto &o : p_.levels[level_].openings)
            if (o.at == e) return &o;
        return nullptr;
    }
    static bool halfBay(std::uint8_t k) {
        return k == doorSingle || k == doorFront || k == doorWay || k == windowDouble || k == windowTall || k == windowSmall || k == windowNarrow;
    }

    // -- walls ------------------------------------------------------------------------------------------------------------------------
    void cover(const Edge &e, int side, bool halfOnly) {
        const Style s = face(e, side);
        const Frame f(e);
        const Vec out = f.n * (side ? 1.f : -1.f);
        const auto panel = [&](Row row, float along, float z, Vec h, bool backwards, float lift = 0) {
            look(row, Part::finish, f.mid + f.u * along + out * (kHalfWall + thick(row) / 2 + .002f + lift) + Vec{0, 0, floor_ + z}, h, out * (backwards ? -1.f : 1.f));
            out_.pieces.back().indoor = room(e, side);
        };
        if (s.cover == Cover::slats) {
            if (halfOnly) panel(slats15, -.75f, tall(slats15) / 2 + .01f, kUp, true);
            else panel(slats30, 0, tall(slats30) / 2 + .01f, kUp, true);
        } else if (s.cover == Cover::tiles) {
            panel(s.family->tile, -.75f, tall(s.family->tile) / 2, kUp, false);
            if (!halfOnly) panel(s.family->tile, .75f, tall(s.family->tile) / 2, kUp, false, .001f); // two 1.517 panels overlap by a hair
        } else if (s.cover == Cover::half && !halfOnly)
            panel(travertine10, 0, wide(travertine10) / 2, f.u, false);
    }
    void walls() {
        Grid<std::uint8_t> done{0};
        const auto bit = [](const Edge &e) { return std::uint8_t(e.v ? 2 : 1); };
        for (const auto &e : l_->edges) {
            const Frame f(e);
            const bool in = room(e, 0) && room(e, 1), out = room(e, 0) != room(e, 1);
            const Edge next{std::int16_t(e.x + !e.v), std::int16_t(e.y + e.v), e.v};
            if (!openingAt(e)) {
                cover(e, 0, false);
                cover(e, 1, false);
                if (!(done.at(e.x, e.y) & bit(e))) {
                    const bool d = paintD(e), two = l_->has(next) && !openingAt(next) && paintD(next) == d;
                    if (two) done.set(next.x, next.y, std::uint8_t(done.at(next.x, next.y) | bit(next)));
                    put(two ? (d ? wall4d : wall4c) : (d ? wall2d : wall2c), Part::wall, f.at(two ? 1.5f : 0.f, 0, floor_ - kSink + 1.8f), kUp, f.n);
                }
            }
            if (level_ == 0 && !in) foundation(f);
            if (out) band(f, room(e, 0) ? 1.f : -1.f);
        }
    }
    void foundation(const Frame &f) { put(wall2c, Part::base, f.at(0, 0, -kSink - .005f - 1.8f), kUp * -1.f, f.n); }
    /// The band along the edge of a roof, and between two floors: it hides the frame above a wall's panel.
    void band(const Frame &f, float side) {
        const Family &r = roofFamily(p_.roof);
        const Row row = p_.eaves == 0 ? r.low : p_.eaves == 1 ? r.band : r.bandWide;
        const float w = wide(row), bottom = w < .6f ? kClear - .06f : w < .9f ? 2.96f : 2.76f;
        look(row, Part::band, f.at(0, side * (kHalfWall + .04f + thick(row) / 2), floor_ + bottom + w / 2), f.u, f.n * side);
    }
    /// A narrow panel across each outside corner: two walls that meet leave a notch there.
    void corners() {
        for (const auto &e : l_->edges)
            for (int end = 0; end < 2 && !e.v; ++end) { // every corner has exactly one "h" edge
                const int x = e.x + end, y = e.y;
                int rooms = 0, dx = 0, dy = 0;
                for (int i = 0; i < 4; ++i)
                    if (l_->room.at(x - (i & 1), y - (i >> 1)) >= 0) ++rooms, dx = i & 1 ? 1 : -1, dy = i >> 1 ? 1 : -1;
                if (rooms != 1) continue;
                const float k = std::numbers::sqrt2_v<float> / 2;
                const Vec out{dx * k, dy * k, 0};
                look(outsideStyle(p_.outside).family->strip, Part::finish, Vec{x * kCell, y * kCell, floor_ + 2.95f / 2} + out * .105f, kUp, out);
            }
    }

    // -- openings ----------------------------------------------------------------------------------------------------------------------
    void leaf(Row row, const Frame &f, float hinge, float into, bool right, std::int16_t door) {
        Piece &q = origin(row, Part::door, f.at(hinge, 0, floor_ + .01f), kUp, cross(kUp, f.u));
        // A left leaf reaches along u from its hinge, a right one back along it: opposite turns take both to the same side.
        const float turn = dot(cross(kUp, f.u), f.n) * into * (right ? -1.f : 1.f);
        q.door = door;
        q.openAt = q.at;
        q.openYaw = q.yaw + turn * kPi / 2;
    }
    void opening(const OpeningAt &o) {
        const Frame f(o.at);
        const bool r0 = room(o.at, 0), r1 = room(o.at, 1), half = halfBay(o.kind);
        const float mid = half ? .75f : 0.f;
        const Style in = face(o.at, r1 ? 1 : 0), out = outsideStyle(p_.outside);
        const Family &fam = r0 && r1 ? *in.family : *out.family;
        if (half) {
            put(paintD(o.at) ? wall1d : wall1c, Part::wall, f.at(-.75f, 0, floor_ - kSink + 1.8f), kUp, f.n);
            cover(o.at, 0, true);
            cover(o.at, 1, true);
        }
        // Panels in the middle of the wall: `bottom` or `top` is the edge the opening shows; the rest disappears in the wall, floor or ceiling.
        const auto across = [&](Row row, float z) { put(row, Part::opening, f.at(half ? .02f : 0.f, 0, floor_ + z), f.u, f.n); };
        const auto over = [&](Row row, float bottom) { across(row, bottom + wide(row) / 2); };
        const auto under = [&](Row row, float top) { across(row, top - wide(row) / 2); };
        const auto beside = [&](float gap) { // both sides of something 2 * gap wide
            for (const float s : {-1.f, 1.f})
                put(fam.strip, Part::opening, f.at(mid + s * (gap + wide(fam.strip) / 2 - .02f), 0, floor_ + tall(fam.strip) / 2), kUp, f.n);
        };
        std::int16_t door = -1;
        if (isDoor(o.kind) && o.kind != doorWay) {
            door = std::int16_t(out_.doors.size());
            out_.doors.push_back({o.at, level_, o.kind, r0 != r1, f.at(mid, 0, floor_)});
        }
        const float into = o.flip ? -1.f : 1.f;
        switch (o.kind) {
        case doorSingle: case doorFront: case doorWay: {
            put(frame1, Part::opening, f.at(mid, 0, floor_ + 1.13f), kUp, f.n);
            beside(.61f);
            over(fam.head, 2.25f);
            if (o.kind == doorWay) break;
            const Row row = o.kind == doorFront ? (p_.door == 0 ? doorPanel : p_.door == 1 ? doorGlassL : doorGlazed)
                                                : (p_.door == 0 ? doorPlainL : doorGlassL);
            leaf(row, f, mid - kKit[row].hi.x / 2, into, false, door);
            break;
        }
        case doorDouble: case doorFrench: {
            const bool glass = o.kind == doorFrench || p_.door != 0;
            put(frame2, Part::opening, f.at(0, 0, floor_ + 1.13f), kUp, f.n);
            beside(1.061f);
            over(fam.head, 2.25f);
            leaf(glass ? doorGlassL : doorPlainL, f, -1.005f, into, false, door);
            leaf(glass ? doorGlassR : doorPlainR, f, 1.005f, into, true, door);
            break;
        }
        case doorSliding: {
            put(glassWall15, Part::opening, f.at(-.72f, -.03f, floor_ + 1.48f), kUp, f.n);
            Piece &q = put(glassWall15, Part::door, f.at(.72f, .03f, floor_ + 1.48f), kUp, f.n);
            q.door = door;
            q.openAt = q.at - f.u * 1.4f;
            q.openYaw = q.yaw;
            over(fam.low, 2.95f);
            break;
        }
        case doorGarage: { // its rails run into the room
            Piece &q = origin(garageDoor, Part::door, f.at(0, 0, floor_ + .005f), kUp, f.n * (r1 ? -1.f : 1.f));
            q.door = door;
            q.openAt = q.at;
            q.openYaw = q.yaw;
            q.openGone = true;
            break;
        }
        case windowPicture:
            under(fam.low, .18f);
            put(glassWall3, Part::opening, f.at(0, 0, floor_ + .17f + 1.475f), kUp, f.n);
            break;
        case windowTall:
            under(fam.low, .18f);
            put(glassWall15, Part::opening, f.at(mid, 0, floor_ + .17f + 1.475f), kUp, f.n);
            break;
        case windowNarrow:
            under(fam.low, .18f);
            put(glassSlim, Part::opening, f.at(mid, 0, floor_ + .17f + 1.475f), kUp, f.n);
            beside(.3f);
            break;
        case windowSliding:
            under(fam.head, .88f);
            put(glassHalf15, Part::opening, f.at(-.72f, -.03f, floor_ + .87f + 1.125f), kUp, f.n);
            put(glassHalf15, Part::opening, f.at(.72f, .03f, floor_ + .87f + 1.125f), kUp, f.n);
            break;
        case windowDouble:
            under(fam.head, 1.f);
            put(window17, Part::opening, f.at(mid, 0, floor_ + .99f + .602f), kUp, f.n);
            over(fam.head, 2.18f);
            break;
        case windowSmall:
            under(fam.head, 1.f);
            put(window09, Part::opening, f.at(mid, 0, floor_ + .99f + .618f), kUp, f.n);
            over(fam.head, 2.21f);
            beside(.43f);
            break;
        default: break;
        }
        if (!isDoor(o.kind) && p_.window >= 2 && r0 != r1) {
            const Vec outward = f.n * (r1 ? -1.f : 1.f);
            origin(half ? awning15 : awning30, Part::fitting, f.at(mid, 0, floor_ + (o.kind == windowDouble || o.kind == windowSmall ? 2.5f : 3.f)) + outward * .15f, kUp, outward * -1.f).solid = false;
        }
    }

    // -- floors, ceilings, stairs ----------------------------------------------------------------------------------------------------------
    /// Covers cells with wall panels lying flat, their middle at height z. A panel is a cell deep and its frame reaches 0.6 m on, so it is
    /// laid towards a cell of the same surface, where the next panel hides the frame.
    void slabs(const std::vector<Cell> &cells, float z, Part part) {
        Grid<std::uint8_t> todo{0}, all{0};
        for (const auto &c : cells) todo.set(c.x, c.y, 1), all.set(c.x, c.y, 1);
        for (const auto &c : cells) {
            if (!todo.at(c.x, c.y)) continue;
            // Best first: two cells wide with the frame hidden, one cell wide with it hidden, then as it comes.
            int bestDir = 0, bestScore = -1;
            bool bestTwo = false;
            for (int dir = 0; dir < 4; ++dir)
                for (const bool two : {true, false}) {
                    const int ax = kDx[dir] ? 0 : 1, ay = kDx[dir] ? 1 : 0; // along its width
                    if (two && !todo.at(c.x + ax, c.y + ay)) continue;
                    const bool hidden = all.at(c.x + kDx[dir], c.y + kDy[dir]) && (!two || all.at(c.x + ax + kDx[dir], c.y + ay + kDy[dir]));
                    const int score = hidden * 2 + two;
                    if (score > bestScore) bestScore = score, bestDir = dir, bestTwo = two;
                }
            const int ax = kDx[bestDir] ? 0 : 1, ay = kDx[bestDir] ? 1 : 0;
            todo.set(c.x, c.y, 0);
            if (bestTwo) todo.set(c.x + ax, c.y + ay, 0);
            const Vec d{float(kDx[bestDir]), float(kDy[bestDir]), 0}, a{float(ax), float(ay), 0};
            // Neighbours overlap by 0.17 m: three heights two millimetres apart keep them from flickering.
            const float layer = float((c.x + 2 * c.y + 4 * kFar * 3) % 3) * -.002f;
            put(bestTwo ? wall4c : wall2c, part, Vec{(c.x + .5f) * kCell, (c.y + .5f) * kCell, z + layer} + d * .3f + a * (bestTwo ? 1.5f : 0.f), d, kUp);
        }
    }
    void floorFinish(const Cell &c, std::uint8_t finish) {
        const Vec mid{(c.x + .5f) * kCell, (c.y + .5f) * kCell, floor_};
        const Vec x{1, 0, 0}, y{0, 1, 0};
        const auto lay = [&](Row row, float off, float lift) { look(row, Part::finish, mid + y * off + Vec{0, 0, .006f + lift - thick(row) / 2}, x, kUp), out_.pieces.back().indoor = l_->roomAt(c) >= 0; };
        if (finish <= 2) { // oak, walnut, parquet: planks
            for (const float off : {-1.f, 0.f, 1.f}) lay(wood10, off, 0);
        } else if (finish != 7) { // everything but carpet: two slabs, concrete the grey ones
            const Row row = finish == 6 ? stone15 : travertine15;
            lay(row, -.75f, 0);
            lay(row, .75f, .001f);
        }
    }
    void floors() {
        std::vector<Cell> floor, ceiling;
        for (std::size_t i = 0; i < l_->rooms.size(); ++i) {
            const auto &r = l_->rooms[i];
            for (const auto &c : r.cells) {
                const bool open = hole_.at(c.x, c.y) && A_.size() > 1;
                if (!(level_ && open)) {
                    floor.push_back(c);
                    floorFinish(c, finish_[i].floor);
                }
                if (level_ || !open) ceiling.push_back(c);
            }
            const std::size_t lamps = 1 + r.cells.size() / 6;
            for (std::size_t k = 0; k < lamps; ++k) {
                const Cell c = r.cells[k * r.cells.size() / lamps];
                if (!level_ && A_.size() > 1 && hole_.at(c.x, c.y)) continue;
                origin(lamp, Part::lamp, {(c.x + .5f) * kCell, (c.y + .5f) * kCell, floor_ + kClear - .01f}, kUp, {0, 1, 0}).solid = false;
                out_.pieces.back().indoor = true;
            }
        }
        const auto byRow = [](const Cell &a, const Cell &b) { return a.y != b.y ? a.y < b.y : a.x < b.x; };
        if (level_ == 0)
            for (const auto &r : p_.levels[0].porch)
                for (int y = r.y; y < r.y + r.h; ++y)
                    for (int x = r.x; x < r.x + r.w; ++x) {
                        const Cell c{std::int16_t(x), std::int16_t(y)};
                        if (l_->roomAt(c) >= 0) continue;
                        floor.push_back(c);
                        ceiling.push_back(c);
                        floorFinish(c, 5);
                    }
        std::sort(floor.begin(), floor.end(), byRow);
        std::sort(ceiling.begin(), ceiling.end(), byRow);
        slabs(floor, floor_ - kHalfWall, Part::floor);
        slabs(ceiling, floor_ + kClear + kHalfWall + .004f, Part::ceiling);
    }
    void stairs(const StairsAt &s) { // the top step ends at the edge to the arrival cell
        const Vec d{float(kDx[s.dir]), float(kDy[s.dir]), 0};
        const Vec end = Vec{(s.x + .5f) * kCell, (s.y + .5f) * kCell, 0} + d * ((float(s.len) - .5f) * kCell);
        const Vec side = cross(d, kUp); // local x; the flight's middle is 0.12 off its origin
        origin(stairFlight, Part::stairs, end - d * (3.65f - .1f) + side * .12f + Vec{0, 0, .005f}, kUp, d).indoor = true;
    }

    // -- the porch and the way down -----------------------------------------------------------------------------------------------------------
    void porch() {
        Grid<std::uint8_t> post{0};
        for (const auto &r : p_.levels[0].porch)
            for (int y = r.y; y < r.y + r.h; ++y)
                for (int x = r.x; x < r.x + r.w; ++x)
                    for (int dir = 0; dir < 4; ++dir) {
                        const Edge e = between(x, y, dir);
                        if (l_->porch.at(x + kDx[dir], y + kDy[dir]) || l_->has(e)) continue;
                        const Frame f(e);
                        const float side = dir < 2 ? 1.f : -1.f;
                        foundation(f);
                        band(f, side);
                        for (int end = 0; end < 2; ++end) {
                            const int vx = e.x + (end && !e.v), vy = e.y + (end && e.v);
                            const bool wall = (l_->wall.at(vx, vy) != 0) || (l_->wall.at(vx - 1, vy) & 1) || (l_->wall.at(vx, vy - 1) & 2);
                            if (wall || post.at(vx, vy)) continue;
                            post.set(vx, vy, 1);
                            put(column, Part::porch, {vx * kCell, vy * kCell, tall(column) / 2 + .03f}, kUp, {0, 1, 0});
                        }
                        const bool way = std::any_of(ways_.begin(), ways_.end(), [&](const WayOut &w) { return w.porch && w.at == e; });
                        if (way || !p_.rail) continue;
                        if (p_.rail == 1)
                            for (const float u : {-1.f, 0.f, 1.f}) put(balustrade, Part::porch, f.at(u, 0, .522f), kUp, f.n);
                        else
                            for (const float u : {-.75f, .75f}) {
                                const Row row = p_.rail == 2 ? picket : glassRail;
                                put(row, Part::porch, f.at(u, 0, tall(row) / 2), kUp, f.n * side);
                            }
                    }
    }
    void steps(const WayOut &w) {
        if (drop_ < .05f) return;
        const Frame f(w.at);
        const Vec out{float(kDx[w.dir]), float(kDy[w.dir]), 0};
        const bool half = halfBay(w.kind);
        const Vec from = f.at(half ? .75f : 0.f, 0, 0);
        if (w.kind == doorGarage) { // a ramp
            const float s = std::min(drop_ / 3.1f, .5f), c = std::sqrt(1 - s * s);
            const Vec h = out * c + kUp * -s, t = out * s + kUp * c;
            put(wall2c, Part::base, from + out * .1f + h * 1.8f + t * (-kHalfWall - .005f), h, t);
            return;
        }
        const int n = std::clamp(int(std::ceil(drop_ / .2f)) - 1, 0, 6);
        const float rise = drop_ / float(n + 1);
        for (int i = 1; i <= n; ++i) // each a panel that runs in under the floor
            put(half ? wall1c : wall2c, Part::base, from + out * (kHalfWall + .02f + .3f * float(i) - 1.8f) + kUp * (-rise * float(i) - kHalfWall), out * -1.f, kUp);
    }

    // -- the garden ------------------------------------------------------------------------------------------------------------------------------
    void item(const ItemAt &i) {
        const float a = -float(i.rz) * kPi / 180; // the document turns clockwise
        const Vec at{i.x4 / 4.f * kCell, i.y4 / 4.f * kCell, -drop_}, x{std::cos(a), std::sin(a), 0}, y = cross(kUp, x);
        const auto stand = [&](Row row, Vec where) { origin(row, Part::outside, where, kUp, y).ground = true; };
        const auto centred = [&](Row row) { stand(row, at - x * ((kKit[row].lo.x + kKit[row].hi.x) / 2)); };
        switch (i.kind) {
        case fencePicket:
            stand(picket, at - x * 1.5f + kUp * .02f);
            stand(picket, at + kUp * .02f);
            break;
        case fenceIron: centred(metalFence); break;
        case gate: // the leaves hang 0.67 over their origin
            stand(gateL, at - x * 1.44f + kUp * -.5f);
            stand(gateR, at + x * 1.44f + kUp * -.5f);
            break;
        case path: put(pathSlab, Part::outside, at + kUp * .005f, {0, 1, 0}, kUp).ground = true; break;
        case hedge: centred(hedgeRow); break;
        case treePalm: stand(palm, at); break;
        case treeOak: stand(oak, at); break;
        case bush: stand(bushPalm, at); break;
        case lightPost: stand(lampPost, at); break;
        case lightWall: // free standing in the document: at head height over the floor, for a wall or a column
            origin(wallLamp, Part::outside, {at.x, at.y, 2.1f}, kUp, y).solid = false;
            break;
        case mailbox: stand(mailboxPost, at); break;
        default: break;
        }
    }
};
} // namespace detail

/// The pieces of a house. `drop`: how far the ground lies under the floor's top (it only decides the steps and how high the garden stands).
/// The caller has checked pieces() <= kMaxPieces; the house then has about two thirds of that number of pieces.
inline constexpr bool kitFilled = kKit.back().name != nullptr;  ///< house_kit_models.inc has its rows (tools/gamedata/README.md)
inline House build(const Plan &p, const std::vector<Level> &A, float drop) {
    if constexpr (!kitFilled) return {};
    return detail::Builder(p, A, std::isfinite(drop) ? std::clamp(drop, 0.f, 3.f) : 0.f).run();
}

} // namespace sixm::house
