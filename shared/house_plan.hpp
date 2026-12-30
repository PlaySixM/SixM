#pragma once
// SixM Builder (online.builder): the house document (v1) as the game reads it: its canonical text, its rooms, what is wrong with it and
// what it costs of the piece limit. Pure C++: no game calls. The page (ui/builder/plan.js) draws the houses and is the reference, the
// server (plan.lua) checks them; tests/data/house_plans/*.json hold the three together. shared/house_kit.hpp turns a document into pieces.
//
// Vertices (x, y) are whole numbers from the lot's front left corner, y grows away from the street. An edge is named by its lower
// vertex and "h" (towards +x) or "v" (towards +y). Side 0 of an edge is the cell before it (y - 1 or x - 1), side 1 the cell (x, y).
//
// Nothing here trusts its input: numbers are bounded before they are used, lists have a longest length, the grid has a fixed size.
#include <msix/runtime/sdk/json.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace sixm::house {

inline constexpr std::size_t kMaxText = 12288, kMaxInput = 49152;
inline constexpr int kMaxPieces = 780, kMaxItems = 120, kMaxList = 600, kFar = 40, kLotMin = 4, kLotMax = 16;

// ---- the names a document may use --------------------------------------------------------------------------------------------------
// A document keeps the place in these lists (they are the page's LISTS, in the same order).
inline constexpr std::array<const char *, 3> kBases{"low", "raised", "high"};
inline constexpr std::array<const char *, 6> kOutsides{"siding", "stucco", "cedar", "brick", "shingles", "battens"};
inline constexpr std::array<const char *, 4> kRoofs{"slate", "clay", "metal", "shingle"};
inline constexpr std::array<const char *, 4> kRails{"none", "turned", "square", "iron"};
inline constexpr std::array<const char *, 3> kDoorStyles{"solid", "glass", "mixed"};
inline constexpr std::array<const char *, 4> kWindowStyles{"plain", "frame", "awning", "shutters"};
inline constexpr std::array<const char *, 3> kPitches{"flat", "low", "steep"};
inline constexpr std::array<const char *, 3> kEaves{"none", "narrow", "wide"};
inline constexpr std::array<const char *, 11> kWallFinishes{"cream",     "sage",  "panelling", "shiplap",    "wallpaper", "darkwood",
                                                            "halftile", "metro", "greentile", "splashback", "concrete"};
inline constexpr std::array<const char *, 8> kFloorFinishes{"oak",     "walnut",    "parquet",  "terracotta",
                                                            "checker", "whitetile", "concrete", "carpet"};
inline constexpr std::array<const char *, 13> kOpenings{"door.single",  "door.double",   "door.french",    "door.front",  "door.sliding",
                                                        "door.way",     "door.garage",   "window.double",  "window.picture", "window.tall",
                                                        "window.small", "window.narrow", "window.sliding"};
inline constexpr std::array<const char *, 11> kItems{"fence.picket", "fence.iron", "gate",       "path",       "hedge",  "tree.palm",
                                                     "tree.oak",     "bush",       "light.post", "light.wall", "mailbox"};
enum Opening : std::uint8_t {
    doorSingle, doorDouble, doorFrench, doorFront, doorSliding, doorWay, doorGarage,
    windowDouble, windowPicture, windowTall, windowSmall, windowNarrow, windowSliding
};
enum Item : std::uint8_t { fencePicket, fenceIron, gate, path, hedge, treePalm, treeOak, bush, lightPost, lightWall, mailbox };
inline constexpr bool isDoor(std::uint8_t opening) { return opening <= doorGarage; }
inline constexpr bool itemOnEdge(std::uint8_t k) { return k == fencePicket || k == fenceIron || k == gate || k == hedge; }

template <std::size_t N> inline int nameIn(const std::array<const char *, N> &list, std::string_view name) {
    for (std::size_t i = 0; i < N; ++i)
        if (name == list[i]) return int(i);
    return -1;
}

// ---- the document -------------------------------------------------------------------------------------------------------------------
struct Edge {
    std::int16_t x{}, y{};
    bool v{}; ///< towards +y; else towards +x
    friend bool operator==(const Edge &, const Edge &) = default;
    friend bool operator<(const Edge &a, const Edge &b) { return a.x != b.x ? a.x < b.x : a.y != b.y ? a.y < b.y : a.v < b.v; }
};
struct Cell {
    std::int16_t x{}, y{};
    friend bool operator==(const Cell &, const Cell &) = default;
};
struct Wall { std::int16_t x1{}, y1{}, x2{}, y2{}; };
struct OpeningAt { Edge at; std::uint8_t kind{}, flip{}; };
struct ClosetAt { Edge at; std::uint8_t side{}; };
struct PorchAt { std::int16_t x{}, y{}, w{}, h{}; };
struct StairsAt { std::int16_t x{}, y{}; std::uint8_t dir{}, len{}; };
struct RoomFinish { std::int16_t x{}, y{}; std::uint8_t walls{}, floor{}; };
struct ItemAt { std::uint8_t kind{}; std::int16_t x4{}, y4{}, rz{}; }; ///< x4, y4: quarters of a cell
struct Floor {
    std::vector<Wall> walls;
    std::vector<OpeningAt> openings;
    std::vector<ClosetAt> closets;
    std::vector<PorchAt> porch;
    std::vector<StairsAt> stairs;
    std::vector<RoomFinish> rooms;
};
struct Plan {
    std::uint8_t base{1}, outside{0}, roof{0};
    std::uint8_t rail{1}, door{0}, window{1}, pitch{1}, eaves{1};
    bool steps{true};
    std::vector<Floor> levels{Floor{}};
    std::vector<ItemAt> items;
};

inline constexpr int kDx[4] = {1, 0, -1, 0}, kDy[4] = {0, 1, 0, -1};
/// The cell on one side of an edge.
inline Cell sideCell(const Edge &e, int side) {
    return e.v ? Cell{std::int16_t(side ? e.x : e.x - 1), e.y} : Cell{e.x, std::int16_t(side ? e.y : e.y - 1)};
}
/// The edge between a cell and its neighbour in direction dir.
inline Edge between(int x, int y, int dir) {
    const auto s = [](int v) { return std::int16_t(v); };
    if (dir == 0) return {s(x + 1), s(y), true};
    if (dir == 1) return {s(x), s(y + 1), false};
    return dir == 2 ? Edge{s(x), s(y), true} : Edge{s(x), s(y), false};
}

// ---- the grid ------------------------------------------------------------------------------------------------------------------------
/// One value a cell for every place a document can name (its numbers are at most kFar, a porch reaches to twice that).
template <class T> class Grid {
  public:
    static constexpr int kLow = -kFar - 4, kSize = 3 * kFar + 8;
    explicit Grid(T empty = T{}) : empty_(empty), cells_(std::size_t(kSize) * kSize, empty) {}
    static bool holds(int x, int y) { return x >= kLow && y >= kLow && x < kLow + kSize && y < kLow + kSize; }
    T at(int x, int y) const { return holds(x, y) ? cells_[index(x, y)] : empty_; }
    void set(int x, int y, T value) {
        if (holds(x, y)) cells_[index(x, y)] = value;
    }

  private:
    static std::size_t index(int x, int y) { return std::size_t(y - kLow) * kSize + std::size_t(x - kLow); }
    T empty_;
    std::vector<T> cells_;
};

struct Room { std::int16_t x{}, y{}; std::vector<Cell> cells; };
/// What a level's walls make: its edges, its rooms (cells that walls close off from the outside, in the order of their first cell: y, then
/// x), its openings and its porch.
struct Level {
    Grid<std::uint8_t> wall{0};     ///< bit 1: an "h" edge starts here, bit 2: a "v" edge
    Grid<std::int16_t> room{-1};    ///< the room a cell is in
    Grid<std::uint8_t> porch{0};
    std::vector<Edge> edges;        ///< sorted by x, y, h before v
    std::vector<Room> rooms;
    bool has(const Edge &e) const { return wall.at(e.x, e.y) & (e.v ? 2 : 1); }
    int roomAt(const Cell &c) const { return room.at(c.x, c.y); }
};

inline Level levelOf(const std::vector<Wall> &walls) {
    Level l;
    int x0 = 32767, y0 = 32767, x1 = -32768, y1 = -32768;
    for (const auto &w : walls) {
        const bool v = w.x1 == w.x2;
        const int from = v ? std::min(w.y1, w.y2) : std::min(w.x1, w.x2), to = v ? std::max(w.y1, w.y2) : std::max(w.x1, w.x2);
        for (int i = from; i < to; ++i) {
            const Edge e{std::int16_t(v ? w.x1 : i), std::int16_t(v ? i : w.y1), v};
            if (!Grid<int>::holds(e.x, e.y) || l.has(e)) continue;
            l.wall.set(e.x, e.y, std::uint8_t(l.wall.at(e.x, e.y) | (v ? 2 : 1)));
            l.edges.push_back(e);
            x0 = std::min(x0, int(e.x)); y0 = std::min(y0, int(e.y));
            x1 = std::max(x1, e.x + !v); y1 = std::max(y1, e.y + v);
        }
    }
    std::sort(l.edges.begin(), l.edges.end());
    if (l.edges.empty()) return l;
    const auto flood = [&](int sx, int sy, std::int16_t id) {
        std::vector<Cell> cells{{std::int16_t(sx), std::int16_t(sy)}};
        l.room.set(sx, sy, id);
        for (std::size_t n = 0; n < cells.size(); ++n) {
            const Cell c = cells[n];
            for (int dir = 0; dir < 4; ++dir) {
                const int nx = c.x + kDx[dir], ny = c.y + kDy[dir];
                if (nx < x0 - 1 || ny < y0 - 1 || nx > x1 || ny > y1 || l.room.at(nx, ny) != -1 || l.has(between(c.x, c.y, dir))) continue;
                l.room.set(nx, ny, id);
                cells.push_back({std::int16_t(nx), std::int16_t(ny)});
            }
        }
        return cells;
    };
    const auto outside = flood(x0 - 1, y0 - 1, -2);
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
            if (l.room.at(x, y) == -1)
                l.rooms.push_back({std::int16_t(x), std::int16_t(y), flood(x, y, std::int16_t(l.rooms.size()))});
    for (const auto &c : outside) l.room.set(c.x, c.y, -1);
    return l;
}
inline std::vector<Level> analyse(const Plan &p) {
    std::vector<Level> out;
    for (const auto &f : p.levels) {
        out.push_back(levelOf(f.walls));
        for (const auto &r : f.porch)
            for (int j = 0; j < r.h; ++j)
                for (int i = 0; i < r.w; ++i) out.back().porch.set(r.x + i, r.y + j, 1);
    }
    return out;
}
/// The finish of each room of a level; a room without an entry has the first of each list (cream, oak).
inline std::vector<RoomFinish> finishes(const Floor &f, const Level &l) {
    std::vector<RoomFinish> out;
    for (const auto &r : l.rooms) out.push_back({r.x, r.y, 0, 0});
    std::vector<bool> done(l.rooms.size());
    for (const auto &r : f.rooms) {
        const int id = l.room.at(r.x, r.y);
        if (id < 0 || done[std::size_t(id)]) continue;
        done[std::size_t(id)] = true;
        out[std::size_t(id)].walls = r.walls;
        out[std::size_t(id)].floor = r.floor;
    }
    return out;
}

// ---- the canonical form ---------------------------------------------------------------------------------------------------------------
/// The same house always becomes the same document: walls as their longest runs, one opening an edge, everything sorted, nothing that hangs on
/// a wall that is not there.
inline Plan clean(const Plan &in) {
    Plan out = in;
    out.levels.clear();
    for (std::size_t n = 0; n < in.levels.size() && n < 2; ++n) {
        const Floor &f = in.levels[n];
        Level l = levelOf(f.walls);
        if (n == 1 && l.edges.empty()) break;
        Floor c;
        for (const auto &e : l.edges) {
            const int dx = !e.v, dy = e.v;
            if (l.has({std::int16_t(e.x - dx), std::int16_t(e.y - dy), e.v})) continue; // not the first of its run
            int k = 1;
            while (l.has({std::int16_t(e.x + dx * k), std::int16_t(e.y + dy * k), e.v})) ++k;
            c.walls.push_back({e.x, e.y, std::int16_t(e.x + dx * k), std::int16_t(e.y + dy * k)});
        }
        std::sort(c.walls.begin(), c.walls.end(), [](const Wall &a, const Wall &b) {
            return std::array{a.x1, a.y1, a.x2, a.y2} < std::array{b.x1, b.y1, b.x2, b.y2};
        });
        // The last entry of an edge (or a first cell) wins.
        const auto put = [](auto &list, const auto &entry, auto same) {
            const auto it = std::find_if(list.begin(), list.end(), [&](const auto &o) { return same(o, entry); });
            if (it == list.end()) list.push_back(entry);
            else *it = entry;
        };
        const auto sameEdge = [](const auto &a, const auto &b) { return a.at == b.at; };
        const auto byEdge = [](const auto &a, const auto &b) { return a.at < b.at; };
        for (auto o : f.openings) {
            if (!l.has(o.at)) continue;
            if (o.kind != doorSingle && o.kind != doorFront) o.flip = 0;
            put(c.openings, o, sameEdge);
        }
        for (const auto &o : f.closets)
            if (l.has(o.at) && std::none_of(c.openings.begin(), c.openings.end(), [&](const auto &p) { return p.at == o.at; }))
                put(c.closets, o, sameEdge);
        std::sort(c.openings.begin(), c.openings.end(), byEdge);
        std::sort(c.closets.begin(), c.closets.end(), byEdge);
        if (n == 0) {
            Grid<std::uint8_t> left{0};
            for (const auto &r : f.porch)
                for (int j = 0; j < r.h; ++j)
                    for (int i = 0; i < r.w; ++i) left.set(r.x + i, r.y + j, 1);
            constexpr int lo = Grid<int>::kLow, hi = lo + Grid<int>::kSize;
            if (!f.porch.empty())
                for (int y = lo; y < hi; ++y)
                    for (int x = lo; x < hi; ++x) {
                        if (!left.at(x, y)) continue;
                        int w = 1, h = 1;
                        while (left.at(x + w, y)) ++w;
                        const auto row = [&](int j) {
                            for (int i = 0; i < w; ++i)
                                if (!left.at(x + i, j)) return false;
                            return true;
                        };
                        while (row(y + h)) ++h;
                        for (int j = 0; j < h; ++j)
                            for (int i = 0; i < w; ++i) left.set(x + i, y + j, 0);
                        c.porch.push_back({std::int16_t(x), std::int16_t(y), std::int16_t(w), std::int16_t(h)});
                    }
            for (const auto &s : f.stairs) put(c.stairs, s, [](const auto &a, const auto &b) { return a.x == b.x && a.y == b.y; });
            std::sort(c.stairs.begin(), c.stairs.end(), [](const auto &a, const auto &b) { return a.x != b.x ? a.x < b.x : a.y < b.y; });
        }
        for (const auto &r : finishes(f, l))
            if (r.walls || r.floor) c.rooms.push_back(r);
        out.levels.push_back(std::move(c));
    }
    if (out.levels.empty()) out.levels.emplace_back();
    out.items.clear();
    for (auto i : in.items) {
        const int turn = i.kind == path ? 1 : itemOnEdge(i.kind) ? 180 : 360;
        i.rz = std::int16_t(((i.rz % turn) + turn) % turn);
        out.items.push_back(i);
    }
    const auto key = [](const ItemAt &i) { return std::tuple(std::string_view(kItems[i.kind]), i.x4, i.y4, i.rz); };
    std::sort(out.items.begin(), out.items.end(), [&](const auto &a, const auto &b) { return key(a) < key(b); });
    out.items.erase(std::unique(out.items.begin(), out.items.end(), [&](const auto &a, const auto &b) { return key(a) == key(b); }),
                    out.items.end());
    return out;
}

/// A clean document's text: no spaces, every key, always in this order.
inline std::string text(const Plan &p) {
    std::string s;
    s.reserve(2048);
    const auto num = [&](int v) { s += std::to_string(v); };
    const auto quarter = [&](int q) {
        if (q < 0) s += '-';
        const int a = q < 0 ? -q : q;
        s += std::to_string(a / 4);
        s += std::array{"", ".25", ".5", ".75"}[std::size_t(a % 4)];
    };
    const auto name = [&](const char *key, const char *value) { s += '"'; s += key; s += "\":\""; s += value; s += '"'; };
    const auto list = [&](const char *key, const auto &items, auto one) {
        s += '"'; s += key; s += "\":[";
        bool first = true;
        for (const auto &i : items) {
            if (!first) s += ',';
            first = false;
            one(i);
        }
        s += ']';
    };
    const auto edge = [&](const Edge &e) { s += "{\"x\":"; num(e.x); s += ",\"y\":"; num(e.y); s += e.v ? ",\"d\":\"v\"," : ",\"d\":\"h\","; };
    const auto four = [&](int a, int b, int c, int d) { s += '['; num(a); s += ','; num(b); s += ','; num(c); s += ','; num(d); s += ']'; };
    s += "{\"v\":1,"; name("base", kBases[p.base]); s += ','; name("outside", kOutsides[p.outside]); s += ','; name("roof", kRoofs[p.roof]);
    s += ",\"details\":{"; name("rail", kRails[p.rail]); s += p.steps ? ",\"steps\":true," : ",\"steps\":false,";
    name("door", kDoorStyles[p.door]); s += ','; name("window", kWindowStyles[p.window]); s += ','; name("pitch", kPitches[p.pitch]); s += ',';
    name("eaves", kEaves[p.eaves]); s += "},";
    list("levels", p.levels, [&](const Floor &f) {
        s += '{';
        list("walls", f.walls, [&](const Wall &w) { four(w.x1, w.y1, w.x2, w.y2); }); s += ',';
        list("openings", f.openings, [&](const OpeningAt &o) { edge(o.at); name("k", kOpenings[o.kind]); s += ",\"flip\":"; num(o.flip); s += '}'; }); s += ',';
        list("closets", f.closets, [&](const ClosetAt &o) { edge(o.at); s += "\"side\":"; num(o.side); s += '}'; }); s += ',';
        list("porch", f.porch, [&](const PorchAt &r) { four(r.x, r.y, r.w, r.h); }); s += ',';
        list("stairs", f.stairs, [&](const StairsAt &t) {
            s += "{\"x\":"; num(t.x); s += ",\"y\":"; num(t.y); s += ",\"dir\":"; num(t.dir); s += ",\"len\":"; num(t.len); s += '}';
        }); s += ',';
        list("rooms", f.rooms, [&](const RoomFinish &r) {
            s += "{\"x\":"; num(r.x); s += ",\"y\":"; num(r.y); s += ','; name("walls", kWallFinishes[r.walls]); s += ',';
            name("floor", kFloorFinishes[r.floor]); s += '}';
        });
        s += '}';
    });
    s += ',';
    list("outside_items", p.items, [&](const ItemAt &i) {
        s += '{'; name("k", kItems[i.kind]); s += ",\"x\":"; quarter(i.x4); s += ",\"y\":"; quarter(i.y4); s += ",\"rz\":"; num(i.rz); s += '}';
    });
    s += '}';
    return s;
}

// ---- reading -------------------------------------------------------------------------------------------------------------------------
namespace detail {
using Json = msix::rt::json::Value;
inline bool whole(const Json *v, int lo, int hi, int &out) {
    if (!v || !v->is_integer() || v->number() < lo || v->number() > hi) return false;
    out = int(v->number());
    return true;
}
template <std::size_t N> inline bool named(const Json &o, const char *key, const std::array<const char *, N> &list, std::uint8_t &out) {
    const Json *v = o.find(key);
    const int i = v && v->is_string() ? nameIn(list, v->string()) : -1;
    if (i < 0) return false;
    out = std::uint8_t(i);
    return true;
}
/// Every entry of a list through `one`; false: not a list, too long, or an entry `one` refuses.
template <class F> inline bool each(const Json &o, const char *key, F one) {
    const Json *v = o.find(key);
    if (!v || !v->is_array() || v->array().size() > std::size_t(kMaxList)) return false;
    for (const auto &e : v->array())
        if (!one(e)) return false;
    return true;
}
inline bool four(const Json &v, int (&n)[4]) {
    if (!v.is_array() || v.array().size() != 4) return false;
    for (int i = 0; i < 4; ++i)
        if (!whole(&v.array()[std::size_t(i)], -kFar, kFar, n[i])) return false;
    return true;
}
inline bool edge(const Json &o, Edge &e) {
    int x{}, y{};
    const Json *d = o.find("d");
    if (!whole(o.find("x"), -kFar, kFar, x) || !whole(o.find("y"), -kFar, kFar, y) || !d || !d->is_string()) return false;
    if (d->string() != "h" && d->string() != "v") return false;
    e = {std::int16_t(x), std::int16_t(y), d->string() == "v"};
    return true;
}
} // namespace detail

/// Reads a parsed document into its canonical form; nothing when its shape is wrong (a missing key, an unknown name, a number out of
/// range, a wall across the grid). Rules about houses are issues(), not this.
inline std::optional<Plan> read(const msix::rt::json::Value &d) {
    using namespace detail;
    int n{};
    Plan p;
    p.levels.clear();
    const Json *details = d.find("details"), *levels = d.find("levels");
    if (!d.is_object() || !whole(d.find("v"), 1, 1, n) || !named(d, "base", kBases, p.base) || !named(d, "outside", kOutsides, p.outside) ||
        !named(d, "roof", kRoofs, p.roof) || !details || !details->is_object())
        return std::nullopt;
    const Json *steps = details->find("steps");
    if (!steps || !steps->is_bool() || !named(*details, "rail", kRails, p.rail) || !named(*details, "door", kDoorStyles, p.door) ||
        !named(*details, "window", kWindowStyles, p.window) || !named(*details, "pitch", kPitches, p.pitch) ||
        !named(*details, "eaves", kEaves, p.eaves))
        return std::nullopt;
    p.steps = steps->boolean();
    if (!levels || !levels->is_array() || levels->array().empty() || levels->array().size() > 2) return std::nullopt;
    const auto s16 = [](int v) { return std::int16_t(v); };
    for (const auto &l : levels->array()) {
        Floor f;
        const bool ok =
            l.is_object() && each(l, "walls", [&](const Json &e) {
                int w[4];
                if (!four(e, w) || (w[0] == w[2]) == (w[1] == w[3])) return false;
                f.walls.push_back({s16(w[0]), s16(w[1]), s16(w[2]), s16(w[3])});
                return true;
            }) && each(l, "openings", [&](const Json &e) {
                OpeningAt o;
                int flip{};
                if (!edge(e, o.at) || !named(e, "k", kOpenings, o.kind) || !whole(e.find("flip"), 0, 1, flip)) return false;
                o.flip = std::uint8_t(flip);
                f.openings.push_back(o);
                return true;
            }) && each(l, "closets", [&](const Json &e) {
                ClosetAt o;
                int side{};
                if (!edge(e, o.at) || !whole(e.find("side"), 0, 1, side)) return false;
                o.side = std::uint8_t(side);
                f.closets.push_back(o);
                return true;
            }) && each(l, "porch", [&](const Json &e) {
                int r[4];
                if (!four(e, r) || r[2] < 1 || r[3] < 1) return false;
                f.porch.push_back({s16(r[0]), s16(r[1]), s16(r[2]), s16(r[3])});
                return true;
            }) && each(l, "stairs", [&](const Json &e) {
                int x{}, y{}, dir{}, len{};
                if (!whole(e.find("x"), -kFar, kFar, x) || !whole(e.find("y"), -kFar, kFar, y) || !whole(e.find("dir"), 0, 3, dir) ||
                    !whole(e.find("len"), 2, 3, len))
                    return false;
                f.stairs.push_back({s16(x), s16(y), std::uint8_t(dir), std::uint8_t(len)});
                return true;
            }) && each(l, "rooms", [&](const Json &e) {
                RoomFinish r;
                int x{}, y{};
                if (!whole(e.find("x"), -kFar, kFar, x) || !whole(e.find("y"), -kFar, kFar, y) || !named(e, "walls", kWallFinishes, r.walls) ||
                    !named(e, "floor", kFloorFinishes, r.floor))
                    return false;
                r.x = s16(x), r.y = s16(y);
                f.rooms.push_back(r);
                return true;
            });
        if (!ok) return std::nullopt;
        p.levels.push_back(std::move(f));
    }
    const auto quarter = [](const Json *v, std::int16_t &out) {
        if (!v || !v->is_number() || !(std::fabs(v->number()) <= kFar)) return false;
        out = std::int16_t(std::floor(v->number() * 4 + .5));
        return true;
    };
    if (!each(d, "outside_items", [&](const Json &e) {
            ItemAt i;
            int rz{};
            if (!named(e, "k", kItems, i.kind) || !quarter(e.find("x"), i.x4) || !quarter(e.find("y"), i.y4) ||
                !whole(e.find("rz"), -3600, 3600, rz))
                return false;
            i.rz = s16(rz);
            p.items.push_back(i);
            return true;
        }))
        return std::nullopt;
    return clean(p);
}
inline std::optional<Plan> parse(std::string_view json) {
    msix::rt::json::Value v;
    msix::rt::json::ParseError e;
    if (json.size() > kMaxInput || !msix::rt::json::parse(json, v, e, {kMaxInput, 8})) return std::nullopt;
    return read(v);
}

// ---- what it costs --------------------------------------------------------------------------------------------------------------------
/// The piece limit is counted with this table (COST in plan.js and plan.lua), not with the generator, so the page, the server and the
/// game always say the same number. It stands for what house_kit.hpp makes of each part; the generator joins walls and floors where it
/// can, so a real house stays well under its count; only a tower of one cell a floor goes a few over (tests/house_plan_tests.cpp).
struct Cost {
    int wallOut{6}, wallIn{5}, opening{5}, closet{1}, cell{4}, porch{4}, edge{3}, rail{3}, stairs{1}, base{1}, eaves{1}, trim{1}, steps{4},
        item{1}, fence{2};
};

/// Which way a porch cell's step or a doorstep goes: the edge where the way out of an outside door meets the ground.
struct WayOut { Edge at; int dir{}; std::uint8_t kind{}; bool porch{}; };
inline std::vector<WayOut> waysOut(const Plan &p, const std::vector<Level> &A) {
    std::vector<WayOut> out;
    if (A.empty()) return out;
    const Level &l = A[0];
    for (const auto &o : p.levels[0].openings) {
        if (!isDoor(o.kind)) continue;
        const Cell a = sideCell(o.at, 0), b = sideCell(o.at, 1);
        if ((l.roomAt(a) >= 0) == (l.roomAt(b) >= 0)) continue;
        const int side = l.roomAt(a) >= 0 ? 1 : 0, dir = o.at.v ? (side ? 0 : 2) : (side ? 1 : 3);
        Cell c = side ? b : a;
        WayOut w{o.at, dir, o.kind, false};
        while (l.porch.at(c.x, c.y)) { // straight on over the porch, to its edge
            w.at = between(c.x, c.y, dir);
            w.porch = true;
            if (l.has(w.at)) break;
            c = {std::int16_t(c.x + kDx[dir]), std::int16_t(c.y + kDy[dir])};
        }
        if (w.porch && l.has(w.at)) continue; // a wall across the porch: no way down here
        out.push_back(w);
    }
    return out;
}

inline int pieces(const Plan &p, const std::vector<Level> &A, const Cost &c = {}) {
    int n = 0;
    for (std::size_t i = 0; i < p.levels.size(); ++i) {
        const Floor &f = p.levels[i];
        const Level &l = A[i];
        const auto roomAt = [&](const Edge &e, int side) { return l.roomAt(sideCell(e, side)) >= 0; };
        for (const auto &e : l.edges) {
            const bool a = roomAt(e, 0), b = roomAt(e, 1);
            if (a && b) {
                n += c.wallIn;
                continue;
            }
            n += c.wallOut + (i == 0 ? c.base : 0);
            if (a != b && !(i + 1 < A.size() && A[i + 1].roomAt(sideCell(e, a ? 0 : 1)) >= 0)) n += c.eaves;
        }
        for (const auto &o : f.openings) {
            n += c.opening + (!isDoor(o.kind) && p.window >= 2 ? c.trim : 0);
            if (p.steps && i == 0 && isDoor(o.kind) && roomAt(o.at, 0) != roomAt(o.at, 1)) n += c.steps;
        }
        n += int(f.closets.size()) * c.closet + int(f.stairs.size()) * c.stairs;
        for (const auto &r : l.rooms) n += int(r.cells.size()) * c.cell;
        for (const auto &r : f.porch)
            for (int y = r.y; y < r.y + r.h; ++y)
                for (int x = r.x; x < r.x + r.w; ++x) {
                    n += c.porch;
                    for (int dir = 0; dir < 4; ++dir)
                        if (!l.porch.at(x + kDx[dir], y + kDy[dir]) && !l.has(between(x, y, dir))) n += c.edge + (p.rail ? c.rail : 0);
                }
    }
    for (const auto &i : p.items) n += i.kind == fencePicket || i.kind == gate ? c.fence : c.item;
    return n;
}

// ---- what is wrong with a house --------------------------------------------------------------------------------------------------------
struct Issue {
    const char *code{""};
    int level{}, x{}, y{};
};
/// The cells a flight of stairs stands on; the floor above has its hole there.
inline std::vector<Cell> stairCells(const StairsAt &s) {
    std::vector<Cell> out;
    for (int i = 0; i < s.len; ++i) out.push_back({std::int16_t(s.x + kDx[s.dir] * i), std::int16_t(s.y + kDy[s.dir] * i)});
    return out;
}

/// Everything that stops a house from being saved, sorted by level, y, x and code. `count` is what pieces() said.
inline std::vector<Issue> issues(const Plan &p, int w, int h, const std::vector<Level> &A, int count) {
    std::vector<Issue> out;
    const auto add = [&](const char *code, std::size_t level, int x, int y) { out.push_back({code, int(level), x, y}); };
    const auto inside = [&](const Cell &c) { return c.x >= 0 && c.y >= 0 && c.x < w && c.y < h; };
    const Level &ground = A[0];
    const Level *top = A.size() > 1 ? &A[1] : nullptr;
    Grid<std::uint8_t> used{0};
    // The one room a line of cells lies in, with no wall across it; -1 when there is none.
    const auto joined = [](const Level *l, const std::vector<Cell> &cells, int dir) {
        if (!l) return -1;
        const int id = l->roomAt(cells[0]);
        for (std::size_t i = 0; id >= 0 && i < cells.size(); ++i)
            if (l->roomAt(cells[i]) != id || (i && l->has(between(cells[i - 1].x, cells[i - 1].y, dir)))) return -1;
        return id;
    };
    for (std::size_t n = 0; n < p.levels.size(); ++n) {
        const Floor &f = p.levels[n];
        const Level &l = A[n];
        for (const auto &r : f.walls)
            if (r.x1 < 0 || r.y1 < 0 || r.x2 > w || r.y2 > h) add("outside_lot", n, r.x1, r.y1);
        std::vector<bool> doored(l.rooms.size());
        bool way = false;
        for (const auto &o : f.openings) {
            if (!isDoor(o.kind)) continue;
            const int a = l.roomAt(sideCell(o.at, 0)), b = l.roomAt(sideCell(o.at, 1));
            if (a >= 0) doored[std::size_t(a)] = true;
            if (b >= 0) doored[std::size_t(b)] = true;
            if ((a >= 0) != (b >= 0)) {
                way = true;
                if (n == 1) add("door_drop", 1, o.at.x, o.at.y);
            }
        }
        for (const auto &c : f.closets)
            if (l.roomAt(sideCell(c.at, c.side)) < 0) add("closet_no_room", n, c.at.x, c.at.y);
        if (n == 0) {
            if (!l.rooms.empty() && !way) add("no_way_in", 0, l.rooms[0].x, l.rooms[0].y);
            for (const auto &r : f.porch)
                for (int y = r.y; y < r.y + r.h; ++y)
                    for (int x = r.x; x < r.x + r.w; ++x) {
                        const Cell c{std::int16_t(x), std::int16_t(y)};
                        if (!inside(c)) add("outside_lot", 0, x, y);
                        if (l.roomAt(c) >= 0) add("porch_inside", 0, x, y);
                    }
        } else {
            for (const auto &e : l.edges)
                if (ground.roomAt(sideCell(e, 0)) < 0 && ground.roomAt(sideCell(e, 1)) < 0) add("no_support", 1, e.x, e.y);
            for (const auto &r : l.rooms)
                for (const auto &c : r.cells)
                    if (ground.roomAt(c) < 0) add("no_support", 1, c.x, c.y);
        }
        int good = 0;
        used = Grid<std::uint8_t>{0};
        for (const auto &s : p.levels[0].stairs) {
            auto cells = stairCells(s);
            const bool out_ = std::any_of(cells.begin(), cells.end(), [&](const Cell &c) { return !inside(c); });
            const bool again = std::any_of(cells.begin(), cells.end(), [&](const Cell &c) { return used.at(c.x, c.y); });
            const int below = joined(&ground, cells, s.dir);
            for (const auto &c : cells) used.set(c.x, c.y, 1);
            cells.push_back({std::int16_t(s.x + kDx[s.dir] * s.len), std::int16_t(s.y + kDy[s.dir] * s.len)});
            const int above = joined(top, cells, s.dir);
            if (n == 0) {
                if (out_) add("outside_lot", 0, s.x, s.y);
                if (below < 0) add("stairs_wall", 0, s.x, s.y);
                if (above < 0) add("stairs_no_floor", 0, s.x, s.y);
                if (again) add("stairs_overlap", 0, s.x, s.y);
            } else if (below >= 0 && above >= 0) {
                ++good;
                doored[std::size_t(above)] = true;
            }
        }
        const auto blocked = [&](const Edge &e, int side) {
            const Cell c = sideCell(e, side);
            return used.at(c.x, c.y) != 0;
        };
        for (const auto &o : f.openings)
            if (isDoor(o.kind) && (blocked(o.at, 0) || blocked(o.at, 1))) add("door_stairs", n, o.at.x, o.at.y);
        for (const auto &c : f.closets)
            if (blocked(c.at, c.side)) add("door_stairs", n, c.at.x, c.at.y);
        if (n == 1 && !l.rooms.empty() && !good) add("no_stairs", 1, l.rooms[0].x, l.rooms[0].y);
        for (std::size_t i = 0; i < l.rooms.size(); ++i)
            if (!doored[i]) add("room_no_door", n, l.rooms[i].x, l.rooms[i].y);
    }
    for (const auto &i : p.items) {
        const double x = i.x4 / 4., y = i.y4 / 4.;
        const int fx = int(std::floor(x)), fy = int(std::floor(y));
        if (x < 0 || y < 0 || x > w || y > h) add("outside_lot", 0, fx, fy);
        bool indoors = true;
        for (const double a : {-.01, .01})
            for (const double b : {-.01, .01}) indoors = indoors && ground.room.at(int(std::floor(x + a)), int(std::floor(y + b))) >= 0;
        if (indoors) add("item_inside", 0, fx, fy);
    }
    if (p.items.size() > std::size_t(kMaxItems)) add("too_many_items", 0, 0, 0);
    if (count > kMaxPieces) add("too_many_pieces", 0, 0, 0);
    if (text(p).size() > kMaxText) add("too_big", 0, 0, 0);
    std::stable_sort(out.begin(), out.end(), [](const Issue &a, const Issue &b) {
        return std::tuple(a.level, a.y, a.x, std::string_view(a.code)) < std::tuple(b.level, b.y, b.x, std::string_view(b.code));
    });
    return out;
}

} // namespace sixm::house
