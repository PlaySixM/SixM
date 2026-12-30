// SixM Builder (online.builder): the house document and the pieces a house is made of (shared/house_plan.hpp, shared/house_kit.hpp).
// The fixtures are the page's (tests/data/house_plans, the same files its JavaScript and the server's Lua are held to). The pieces are
// checked as boxes: walls that close, doors one can walk through, floors without gaps, room to stand and to climb. Headless: no game.
#include "shared/house_kit.hpp"
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <set>
#include <stdexcept>
#include <string>

using namespace sixm::house;
namespace json = msix::rt::json;

namespace {
void check(bool pass, const std::string &what) {
    if (!pass) throw std::runtime_error("failed: " + what);
}
bool approx(double a, double b, double eps = 1e-3) { return std::fabs(a - b) <= eps; }

// ---- fixtures ------------------------------------------------------------------------------------------------------------------------
struct Fixture {
    std::string name;
    int w{}, h{};
    json::Value all;
};
std::vector<Fixture> load(const std::string &dir) {
    std::vector<Fixture> out;
    for (const auto &e : std::filesystem::directory_iterator(dir)) {
        if (e.path().extension() != ".json") continue;
        std::ifstream f(e.path(), std::ios::binary);
        const std::string body{std::istreambuf_iterator<char>(f), {}};
        Fixture x;
        json::ParseError err;
        x.name = e.path().filename().string();
        check(json::parse(body, x.all, err, {1 << 20, 32}), x.name + " reads as JSON");
        x.w = int(x.all.find("w")->number()), x.h = int(x.all.find("h")->number());
        out.push_back(std::move(x));
    }
    check(out.size() >= 20, "the fixtures are there");
    return out;
}
std::string say(const std::vector<Issue> &l) {
    std::string s;
    for (const auto &i : l) s += std::string(i.code) + "@" + std::to_string(i.level) + "," + std::to_string(i.x) + "," + std::to_string(i.y) + " ";
    return s;
}
void fixtures(const std::string &dir) {
    int read_ = 0, refused = 0;
    for (const auto &f : load(dir)) {
        const auto p = read(*f.all.find("doc"));
        if (const auto *r = f.all.find("refused"); r && r->boolean()) {
            check(!p, f.name + " is refused");
            ++refused;
            continue;
        }
        check(p.has_value(), f.name + " is read");
        ++read_;
        const auto got = text(*p);
        check(got == f.all.find("text")->string(), f.name + " canonical text\n want " + f.all.find("text")->string() + "\n have " + got);
        const auto again = parse(got);
        check(again && text(*again) == got, f.name + " its text reads back as itself");
        const auto A = analyse(*p);
        const auto &rooms = f.all.find("rooms")->array();
        check(rooms.size() == A.size(), f.name + " levels");
        for (std::size_t n = 0; n < A.size(); ++n) {
            const auto &want = rooms[n].array();
            check(want.size() == A[n].rooms.size(), f.name + " number of rooms");
            for (std::size_t i = 0; i < want.size(); ++i)
                check(want[i].find("x")->number() == A[n].rooms[i].x && want[i].find("y")->number() == A[n].rooms[i].y &&
                          want[i].find("cells")->number() == double(A[n].rooms[i].cells.size()),
                      f.name + " room " + std::to_string(i));
        }
        const int count = pieces(*p, A);
        check(count == f.all.find("pieces")->number(), f.name + " pieces: want " + std::to_string(int(f.all.find("pieces")->number())) + ", have " + std::to_string(count));
        const auto have = issues(*p, f.w, f.h, A, count);
        std::vector<Issue> want;
        for (const auto &i : f.all.find("issues")->array())
            want.push_back({i.find("code")->string().c_str(), int(i.find("level")->number()), int(i.find("x")->number()), int(i.find("y")->number())});
        check(say(want) == say(have), f.name + " issues\n want " + say(want) + "\n have " + say(have));
    }
    check(read_ >= 15 && refused >= 3, "both kinds of fixture ran");
}

// ---- hostile input --------------------------------------------------------------------------------------------------------------------
const std::string kHead = R"({"v":1,"base":"raised","outside":"stucco","roof":"slate","details":{"rail":"turned","steps":true,"door":"solid","window":"frame","pitch":"low","eaves":"narrow"},"levels":[)";
std::string floorOf(const std::string &walls, const std::string &openings = "", const std::string &porch = "", const std::string &stairs = "", const std::string &rooms = "") {
    return R"({"walls":[)" + walls + R"(],"openings":[)" + openings + R"(],"closets":[],"porch":[)" + porch + R"(],"stairs":[)" + stairs + R"(],"rooms":[)" + rooms + "]}";
}
std::string docOf(const std::string &levels, const std::string &items = "") { return kHead + levels + R"(],"outside_items":[)" + items + "]}"; }
std::string with(std::string s, const std::string &from, const std::string &to) {
    const auto at = s.find(from);
    check(at != std::string::npos, "the test's own text has " + from);
    return s.replace(at, from.size(), to);
}
void hostile(const std::string &dir) {
    const std::string box = "[0,0,2,0],[0,2,2,2],[0,0,0,2],[2,0,2,2]", good = docOf(floorOf(box));
    check(parse(good).has_value(), "a plain box");
    for (const char *s : {"", "{", "[]", "null", "\"x\"", "{}", "{\"v\":1}"}) check(!parse(s), std::string("not a document: ") + s);
    check(!parse(std::string(kMaxInput + 1, ' ')), "too long to look at");
    check(!parse(std::string(4000, '[')), "nothing but brackets");
    check(!parse(with(good, "\"v\":1", "\"v\":2")) && !parse(with(good, "\"v\":1", "\"v\":1.5")) && !parse(with(good, "\"v\":1", "\"v\":\"1\"")), "another version");
    check(!parse(with(good, "stucco", "gold")) && !parse(with(good, "\"steps\":true", "\"steps\":1")), "an unknown name, a number for a yes");
    for (const char *w : {"[0,0,41,0]", "[0,0,1e9,0]", "[0,0,1e400,0]", "[0,0,1,1]", "[1,1,1,1]", "[0,0,1]", "[0,0,1,0,0]", "{}", "[0,0,\"1\",0]", "[0,0,0.5,0]"})
        check(!parse(docOf(floorOf(w))), std::string("a wall that is none: ") + w);
    check(!parse(docOf(floorOf(box, R"({"x":0,"y":0,"d":"q","k":"door.single","flip":0})"))) &&
              !parse(docOf(floorOf(box, R"({"x":0,"y":0,"d":"h","k":"door.single","flip":2})"))),
          "an opening on no edge");
    check(!parse(docOf(floorOf(box, "", "[0,0,0,1]"))) && !parse(docOf(floorOf(box, "", "[0,0,41,1]"))), "a porch without a size, a huge one");
    check(!parse(docOf(floorOf(box, "", "", R"({"x":0,"y":0,"dir":4,"len":2})"))) && !parse(docOf(floorOf(box, "", "", R"({"x":0,"y":0,"dir":0,"len":9})"))), "stairs to nowhere");
    std::string many, porches, items;
    for (int i = 0; i < 601; ++i) many += (i ? "," : "") + std::string("[0,0,1,0]");
    check(!parse(docOf(floorOf(many))), "more walls than a list may have");
    check(!parse(docOf(floorOf(box) + "," + floorOf(box) + "," + floorOf(box))) && !parse(docOf("")), "three floors, none");
    // The worst that still has the right shape: every wall and porch there is, both floors, items all over. It must end, and be refused.
    std::string grid;
    for (int i = -40; i <= 40; ++i) {
        const auto n = std::to_string(i);
        grid += (i > -40 ? "," : "") + std::string("[-40,") + n + ",40," + n + "],[" + n + ",-40," + n + ",40]";
    }
    for (int i = 0; i < 600; ++i) {
        porches += (i ? "," : "") + std::string("[40,40,40,40]");
        items += (i ? "," : "") + std::string(R"({"k":"tree.oak","x":)") + std::to_string(i % 40) + R"(.3,"y":)" + std::to_string(i / 40) + R"(,"rz":-3600})";
    }
    const auto worst = parse(docOf(floorOf(grid, "", porches) + "," + floorOf(grid), items));
    check(worst && worst->levels[0].walls.size() == 162 && worst->levels[0].porch.size() == 1 && worst->items.size() == 600, "the worst document is read and tidied");
    const auto A = analyse(*worst);
    check(A[0].rooms.size() == 6400, "6400 rooms of one cell");
    const auto found = issues(*worst, 16, 16, A, pieces(*worst, A));
    const auto has = [&](const char *code) { return std::any_of(found.begin(), found.end(), [&](const Issue &i) { return std::strcmp(i.code, code) == 0; }); };
    check(has("too_many_pieces") && has("too_many_items") && has("outside_lot"), "and may not be built");
    // Every fixture cut short, and with a byte changed: refused or read, never worse.
    for (const auto &f : load(dir)) {
        const auto *t = f.all.find("text");
        if (!t) continue;
        const std::string s = t->string();
        for (std::size_t i = 0; i < s.size(); i += 7) {
            check(!parse(s.substr(0, i)), f.name + " cut short");
            std::string c = s;
            c[i] = char('0' + i % 10);
            if (const auto p = parse(c)) (void)build(*p, analyse(*p), .5f);
        }
    }
}

// ---- pieces as boxes -------------------------------------------------------------------------------------------------------------------
struct Built {
    Plan plan;
    std::vector<Level> levels;
    House house;
    int count{};
};
Built make(const std::string &doc, float drop = .6f) {
    const auto p = parse(doc);
    check(p.has_value(), "the test's own house is read");
    Built b{*p, analyse(*p), {}, 0};
    b.count = pieces(b.plan, b.levels);
    b.house = build(b.plan, b.levels, drop);
    return b;
}
/// Is this point inside the piece? Only a wall's smooth panel counts when `panel` is asked for (its frame is thinner).
bool in(const Piece &q, Vec p, bool open = false, bool panel = false) {
    const Vec far = p - (open ? q.openAt : q.at); // most are nowhere near
    const Vec lo = kKit[q.row].lo, hi = kKit[q.row].hi, most{std::max(-lo.x, hi.x), std::max(-lo.y, hi.y), std::max(-lo.z, hi.z)};
    if (dot(far, far) > dot(most, most)) return false;
    const Axes a = axesOf(q.pitch, q.roll, open ? q.openYaw : q.yaw);
    const Vec d = p - (open ? q.openAt : q.at), l{dot(d, a.x), dot(d, a.y), dot(d, a.z)};
    const Model &m = kKit[q.row];
    const float top = panel && q.row <= wall4d ? 3.17f : m.hi.z;
    return l.x >= m.lo.x && l.y >= m.lo.y && l.z >= m.lo.z && l.x <= m.hi.x && l.y <= m.hi.y && l.z <= top;
}
using Which = std::function<bool(const Piece &)>;
const Piece *hit(const House &h, Vec p, const Which &which, bool panel = false) {
    for (const auto &q : h.pieces)
        if (which(q) && in(q, p, false, panel)) return &q;
    return nullptr;
}
bool massive(const Piece &q) { return q.solid && !kKit[q.row].hollow; }
std::string at(Vec p) { return " at " + std::to_string(p.x) + " " + std::to_string(p.y) + " " + std::to_string(p.z); }

/// The fixtures that are houses, and a few of our own with every opening, finish and detail.
std::vector<std::pair<std::string, Built>> houses(const std::string &dir) {
    std::vector<std::pair<std::string, Built>> out;
    for (const auto &f : load(dir)) {
        const auto *t = f.all.find("text");
        if (!t || f.name == "too_many_pieces.json" || f.name.starts_with("messy")) continue;
        out.emplace_back(f.name, make(t->string()));
    }
    const std::string shell = "[0,0,4,0],[0,3,4,3],[0,0,0,3],[4,0,4,3]";
    for (std::size_t k = 0; k < kOpenings.size(); ++k)
        for (const char *flip : {"0", "1"}) {
            const std::string kind = kOpenings[k];
            const auto one = [&](int x, int y, const char *d) {
                return R"({"x":)" + std::to_string(x) + R"(,"y":)" + std::to_string(y) + R"(,"d":")" + d + R"(","k":")" + kind + R"(","flip":)" + flip + "}";
            };
            auto doc = docOf(floorOf(shell + ",[2,0,2,3]", one(0, 0, "h") + "," + one(3, 3, "h") + "," + one(0, 1, "v") + "," + one(4, 2, "v") + "," + one(2, 1, "v"), "", "",
                                     R"({"x":0,"y":0,"walls":"halftile","floor":"checker"})"));
            if (flip[0] == '1') doc = with(with(doc, "stucco", "siding"), "\"window\":\"frame\"", "\"window\":\"awning\"");
            out.emplace_back(kind + flip, make(doc));
        }
    // The smallest houses share nothing between their walls: the worst case for the count.
    const std::string hut = "[0,0,1,0],[0,1,1,1],[0,0,0,1],[1,0,1,1]", front = R"({"x":0,"y":0,"d":"h","k":"door.front","flip":0})", oak = R"({"x":0,"y":0,"walls":"darkwood","floor":"walnut"})";
    out.emplace_back("hut", make(with(docOf(floorOf(hut, front, "", "", oak)), "stucco", "cedar")));
    out.emplace_back("tower", make(with(docOf(floorOf(hut, front, "", "", oak) + "," + floorOf(hut, "", "", "", oak)), "stucco", "cedar")));
    return out;
}

void angles() {
    // Every way build() turns a piece survives the way through three angles.
    const Vec dirs[] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {-1, 0, 0}, {0, -1, 0}, {0, 0, -1}, {.6f, .8f, 0}, {.6f, 0, .8f}, {0, -.6f, .8f}};
    int n = 0;
    for (const Vec h : dirs)
        for (const Vec t : dirs) {
            if (!approx(dot(h, t), 0)) continue;
            const Axes a{cross(t, h), t, h};
            float p, r, y;
            anglesOf(a, p, r, y);
            const Axes b = axesOf(p, r, y);
            for (const auto &[u, v] : {std::pair{a.x, b.x}, {a.y, b.y}, {a.z, b.z}})
                check(approx(u.x, v.x) && approx(u.y, v.y) && approx(u.z, v.z), "a rotation comes back from its angles");
            ++n;
        }
    check(n >= 20, "enough rotations");
    const Axes z = axesOf(0, 0, .5f), up = axesOf(.5f, 0, 0), side = axesOf(0, .5f, 0);
    check(z.y.x < 0 && up.y.z > 0 && side.x.z < 0, "yaw turns left, pitch looks up, roll lowers the right side (the game's order 2)");
}

void kit() {
    std::set<std::string> names;
    for (std::size_t i = 0; i < kKit.size(); ++i) {
        const auto &m = kKit[i];
        check(m.name && *m.name, "every row has a model");
        check(m.lo.x < m.hi.x && m.lo.y < m.hi.y && m.lo.z < m.hi.z, std::string(m.name) + " has a box");
        check(kitKeys()[i] == sixm::rage::key64(m.name) && kitKeys()[i], std::string(m.name) + " has a key");
        names.insert(m.name);
    }
    check(names.size() == kKit.size() - 1, "a model twice only as the path (stoneWide)");
}

void walls(const std::string &dir) {
    const Which wall = [](const Piece &q) { return q.solid && q.part == Part::wall; };
    for (const auto &[name, b] : houses(dir))
        for (std::size_t n = 0; n < b.levels.size(); ++n)
            for (const auto &e : b.levels[n].edges) {
                const auto &open = b.plan.levels[n].openings;
                if (std::any_of(open.begin(), open.end(), [&](const auto &o) { return o.at == e; })) continue;
                const detail::Frame f(e);
                for (float u = -1.49f; u < 1.5f; u += .149f)
                    for (float z = .02f; z < kClear; z += .2f) {
                        const Vec p = f.at(u, 0, kStorey * float(n) + z);
                        check(hit(b.house, p, wall, true), name + ": a hole in a wall" + at(p));
                    }
            }
}

void openings(const std::string &dir) {
    int ways = 0;
    for (const auto &[name, b] : houses(dir)) {
        // A person (0.5 wide, 1.9 high) walks straight through every door that stands open.
        for (const auto &d : b.house.doors) {
            const detail::Frame f(d.at);
            for (float n = -.9f; n <= .9f; n += .05f)
                for (float u = -.25f; u <= .25f; u += .125f)
                    for (float z = .08f; z <= 1.95f; z += .17f) {
                        const float mid = dot(d.centre - f.mid, f.u) - (d.kind == doorSliding ? -.75f : 0.f);
                        const Vec p = f.at(mid + u, n, d.centre.z + z);
                        for (const auto &q : b.house.pieces) {
                            if (!massive(q) || q.part == Part::stairs || q.part == Part::porch || q.part == Part::fitting) continue;
                            if (q.door >= 0 && q.openGone) continue;
                            check(!in(q, p, q.door >= 0), name + ": " + kKit[q.row].name + " stands in an open door" + at(p));
                        }
                    }
            ++ways;
        }
        // The wall round an opening is closed: above it, and beside it, up to the ceiling. A closed door and a window fill the rest.
        for (std::size_t n = 0; n < b.levels.size(); ++n)
            for (const auto &o : b.plan.levels[n].openings) {
                if (o.kind == doorGarage) continue; // its own frame goes to the ceiling
                const detail::Frame f(o.at);
                // The panes are 1.45 wide in ways of 1.5: a slit of up to 5 cm at their sides is what this kit has.
                const bool panes = o.kind == doorSliding || o.kind == windowSliding || o.kind == windowTall;
                const float left = o.kind == windowTall ? 0.f : -1.5f;
                for (float u = -1.47f; u < 1.48f; u += .07f)
                    for (float z = .1f; z < 2.93f; z += .11f) {
                        if (o.kind == doorWay && u > .05f && u < 1.45f && z < 2.3f) continue;
                        if (panes && (std::fabs(u - left) < .05f || u > 1.45f)) continue;
                        const float base = kStorey * float(n);
                        bool filled = false;
                        for (float out = -.1f; out <= .101f && !filled; out += .01f)
                            filled = hit(b.house, f.at(u, out, base + z), [](const Piece &q) { return q.solid && q.part != Part::finish; }) != nullptr;
                        check(filled, name + ": a gap beside a " + kOpenings[o.kind] + at({u, 0, z}));
                    }
            }
    }
    check(ways > 60, "enough doors were walked through");
}

void floors(const std::string &dir) {
    const auto of = [](Part part) -> Which { return [part](const Piece &q) { return q.solid && q.part == part; }; };
    for (const auto &[name, b] : houses(dir))
        for (std::size_t n = 0; n < b.levels.size(); ++n) {
            const float base = kStorey * float(n);
            std::set<std::pair<int, int>> hole;
            if (b.levels.size() > 1)
                for (const auto &s : b.plan.levels[0].stairs)
                    for (const auto &c : stairCells(s)) hole.insert({c.x, c.y});
            for (const auto &r : b.levels[n].rooms)
                for (const auto &c : r.cells) {
                    House close; // only what can reach this cell
                    for (const auto &q : b.house.pieces)
                        if (std::hypot(q.at.x - (c.x + .5f) * kCell, q.at.y - (c.y + .5f) * kCell) < 7.f && std::fabs(q.at.z - base) < 8.f) close.pieces.push_back(q);
                    const bool open = hole.contains({c.x, c.y});
                    for (const float x : {.01f, .8f, 1.49f, 1.51f, 2.2f, 2.99f})
                        for (const float y : {.01f, .8f, 1.49f, 1.51f, 2.2f, 2.99f}) {
                            const Vec p{c.x * kCell + x, c.y * kCell + y, base};
                            if (!(n && open)) check(hit(close, p + Vec{0, 0, -.03f}, of(Part::floor), true), name + ": a hole in a floor" + at(p));
                            if (n || !open) check(hit(close, p + Vec{0, 0, kClear + .06f}, of(Part::ceiling), true), name + ": a hole in a ceiling" + at(p));
                            // Room to stand: nothing solid from the ankle to the ceiling, a hand from the walls.
                            if (x < .5f || y < .5f || x > 2.5f || y > 2.5f || open) continue;
                            for (float z = .03f; z < 3; z += .24f)
                                for (const auto &q : close.pieces) {
                                    if (!massive(q) || q.part == Part::door || q.part == Part::fitting || q.part == Part::porch || q.part == Part::outside) continue;
                                    check(!in(q, p + Vec{0, 0, z}), name + ": " + kKit[q.row].name + " in the middle of a room" + at(p + Vec{0, 0, z}));
                                }
                        }
                }
            // The stairs: a step under every foot, and room over it all the way up.
            if (n == 0 && b.levels.size() > 1)
                for (const auto &q : b.house.pieces) {
                    if (q.part != Part::stairs) continue;
                    const Axes a = axesOf(q.pitch, q.roll, q.yaw);
                    const Vec top = q.at + turned(a, {0, 3.62f, 3.36f});
                    check(approx(top.z, kStorey, .2f), name + ": the last step is one step under the next floor");
                    if (std::string(name).find("bad") != std::string::npos) continue;
                    for (float y = .1f; y < 3.4f; y += .1f)
                        for (float z = .25f; z < 2.f; z += .13f)
                            for (const float x : {-.4f, 0.f, .4f}) {
                                const Vec p = q.at + turned(a, {x - .12f, y, .19f + y * .94f + z});
                                const Piece *h = hit(b.house, p, [](const Piece &o) { return massive(o) && o.part != Part::outside; });
                                check(!h, name + ": " + (h ? kKit[h->row].name : "") + " over the stairs" + at(p));
                            }
                }
        }
}

void porch(const std::string &) {
    // A house 2x2 with a porch in front, the door onto it, all three bases.
    const std::string box = "[1,2,3,2],[1,4,3,4],[1,2,1,4],[3,2,3,4]", door = R"({"x":1,"y":2,"d":"h","k":"door.front","flip":0})";
    for (const float drop : {0.f, .2f, .6f, 1.f, 1.4f, 2.4f}) {
        const auto b = make(docOf(floorOf(box, door, "[1,1,2,1]")), drop);
        const auto count = [&](Row r) { return std::count_if(b.house.pieces.begin(), b.house.pieces.end(), [&](const Piece &q) { return q.row == r; }); };
        check(count(column) == 3, "columns along the free edge, none at the wall");
        check(count(balustrade) == 3 * 3, "rails on the open edges but where the way out is");
        // Down from the porch: never more than 0.21 at a time until the ground, or as far as six steps go.
        const float x = 1.5f * kCell + .75f;
        float z = 0, y = kCell + .5f;
        for (; y > kCell - 2.2f; y -= .05f) {
            float ground = -drop;
            for (const auto &q : b.house.pieces) {
                if (!massive(q) || (q.part != Part::base && q.part != Part::floor)) continue;
                for (float t = .3f; t > -drop; t -= .01f)
                    if (in(q, {x, y, t}, false, true)) {
                        ground = std::max(ground, t);
                        break;
                    }
            }
            if (drop <= 1.4f) check(z - ground < .22f, "a step too high to walk: " + std::to_string(z - ground) + " with a drop of " + std::to_string(drop));
            z = ground;
        }
        check(approx(z, -drop, .02f), "down on the ground");
    }
    auto none = make(with(docOf(floorOf(box, door, "[1,1,2,1]")), "\"steps\":true", "\"steps\":false"));
    check(std::none_of(none.house.pieces.begin(), none.house.pieces.end(), [](const Piece &q) { return q.row == wall1c && q.part == Part::base; }), "no steps when the document has none");
    // The foundation reaches three metres down all round.
    for (const auto &e : none.levels[0].edges) {
        const detail::Frame f(e);
        check(hit(none.house, f.at(.3f, 0, -.1f), [](const Piece &q) { return q.part == Part::base; }) &&
                  hit(none.house, f.at(.3f, 0, -3.f), [](const Piece &q) { return q.part == Part::base; }),
              "a foundation under every outside wall");
    }
}

void doors(const std::string &) {
    const std::string shell = "[0,0,4,0],[0,3,4,3],[0,0,0,3],[4,0,4,3]";
    for (const int flip : {0, 1})
        for (const char *d : {"h", "v"}) {
            const auto b = make(docOf(floorOf(shell, std::string(R"({"x":)") + (d[0] == 'h' ? "1" : "0") + R"(,"y":)" + (d[0] == 'h' ? "0" : "1") + R"(,"d":")" + d + R"(","k":"door.single","flip":)" + std::to_string(flip) + "}")));
            check(b.house.doors.size() == 1 && b.house.doors[0].outside, "one door to the outside");
            const detail::Frame f(b.house.doors[0].at);
            int leaves = 0;
            for (const auto &q : b.house.pieces) {
                if (q.door != 0) continue;
                ++leaves;
                const Axes shut = axesOf(q.pitch, q.roll, q.yaw), open = axesOf(q.pitch, q.roll, q.openYaw);
                const Vec mid{.5f, 0, 1.f};
                const Vec m0 = q.at + turned(shut, mid), m1 = q.openAt + turned(open, mid);
                check(std::fabs(dot(m0 - f.mid, f.n)) < .01f, "shut: in the wall");
                check(dot(m1 - f.mid, f.n) * (flip ? -1 : 1) > .45f, "open: flip 0 swings into side 1, flip 1 into side 0");
                check(dot(m0 - b.house.doors[0].centre, f.u) < .1f, "shut: over the way through");
            }
            check(leaves == 1, "one leaf");
        }
    // Both leaves of a double door go to the same side.
    const auto b = make(docOf(floorOf(shell, R"({"x":1,"y":3,"d":"h","k":"door.french","flip":0})")));
    int leaves = 0;
    for (const auto &q : b.house.pieces) {
        if (q.door < 0) continue;
        ++leaves;
        const Vec m = q.openAt + turned(axesOf(0, 0, q.openYaw), {q.row == doorGlassL ? .5f : -.5f, 0, 1});
        check(m.y > 3 * kCell + .45f, "both leaves open to side 1");
    }
    check(leaves == 2, "two leaves");
}

void count(const std::string &dir, bool print = false) {
    for (const auto &[name, b] : houses(dir)) {
        const int have = int(b.house.pieces.size());
        if (print) std::cout << name << ": counted " << b.count << ", made " << have << '\n';
        check(have <= b.count + 4, name + ": " + std::to_string(have) + " pieces for a count of " + std::to_string(b.count));
        for (const auto &q : b.house.pieces)
            check(std::isfinite(q.at.x + q.at.y + q.at.z + q.pitch + q.roll + q.yaw + q.openAt.x + q.openYaw), name + ": every pose is a number");
        const auto twice = build(b.plan, b.levels, .6f);
        check(twice.pieces.size() == b.house.pieces.size() &&
                  std::equal(twice.pieces.begin(), twice.pieces.end(), b.house.pieces.begin(), [](const Piece &p, const Piece &q) { return p.row == q.row && p.at.x == q.at.x && p.yaw == q.yaw; }),
              name + ": the same every time");
    }
}

void dump(const std::string &dir, const std::string &which) {
    for (const auto &[name, b] : houses(dir)) {
        if (name != which) continue;
        for (const auto &q : b.house.pieces)
            std::cout << kKit[q.row].name << ' ' << int(q.part) << ' ' << int(q.level) << ' ' << q.at.x << ' ' << q.at.y << ' ' << q.at.z << ' ' << q.pitch << ' ' << q.roll << ' ' << q.yaw << ' ' << q.door << '\n';
    }
}
} // namespace

int main(int argc, char **argv) try {
    if (argc < 3) return 2;
    const std::string suite = argv[1], dir = argv[2];
    if (suite == "fixtures") fixtures(dir);
    else if (suite == "hostile") hostile(dir);
    else if (suite == "angles") angles();
    else if (suite == "kit") kit();
    else if (suite == "walls") walls(dir);
    else if (suite == "openings") openings(dir);
    else if (suite == "floors") floors(dir);
    else if (suite == "porch") porch(dir);
    else if (suite == "doors") doors(dir);
    else if (suite == "count") count(dir);
    else if (suite == "print") count(dir, true); // by hand: what each house is made of
    else if (suite == "dump") dump(dir, argc > 3 ? argv[3] : ""); // by hand: one house's pieces, to draw them outside the game
    else return 2;
    std::cout << "passed house-plan-" << suite << '\n';
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
