// The Online tab of the game's own map list (adapters/larp/map_tab.hpp), without the game.
#include "adapters/larp/map_tab.hpp"

#include <cstdio>
#include <cstring>
#include <map>
#include <string>

using namespace sixm::larp::map_tab;
namespace legend = sixm::map_legend;

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAILED %s:%d %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

struct Host {
    std::vector<Listed> in;
    int adds{}, removes{};
    bool refuse{};
    bool add(const Listed &l) { ++adds; if (refuse) return false; in.push_back(l); return true; }
    void remove(const Listed &l) { ++removes; std::erase_if(in, [&](const Listed &o) { return o.same(l); }); }
};
struct Memory {
    std::map<std::uint64_t, std::uint8_t> bytes;
    template <class T> void put(std::uint64_t at, T v) { std::uint8_t b[sizeof v]; std::memcpy(b, &v, sizeof v); for (std::size_t i = 0; i < sizeof v; ++i) bytes[at + i] = b[i]; }
    bool read(std::uint64_t at, void *out, std::size_t n) const {
        for (std::size_t i = 0; i < n; ++i) {
            const auto it = bytes.find(at + i);
            if (it == bytes.end()) return false;
            static_cast<std::uint8_t *>(out)[i] = it->second;
        }
        return true;
    }
    bool write(std::uint64_t at, const void *in, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) bytes[at + i] = static_cast<const std::uint8_t *>(in)[i];
        return true;
    }
};

static void rowsSuite() {
    CHECK(tab == 0xDA35725Fu);
    CHECK(joaat("Online") == 0x380C8537u);
    // Every kind the map index names has a row; race checkpoints, objectives and coloured areas have none.
    for (const auto &k : legend::kinds) {
        const bool none = k.kind == "objective" || k.kind == "objective_minor" || k.kind == "race_finish" || k.kind.starts_with("area_");
        if ((rowOf(k.style) == 0) != none) { std::printf("kind %s\n", std::string(k.kind).c_str()); ++failures; }
    }
    for (std::size_t a = 0; a < rows.size(); ++a)
        for (std::size_t b = a + 1; b < rows.size(); ++b) CHECK(rows[a].id != rows[b].id);
    CHECK(rowOf(legend::style("taxi")) == rowOf(legend::style("courier")));
    CHECK(rowOf(legend::style("mission_start")) == rowOf(legend::style("mission")));
    CHECK(rowOf(0x12345678u) == 0);
}
static void wantedSuite() {
    const auto race = legend::style("race"), sale = legend::style("business_sale"), own = legend::style("business");
    const auto w = wanted({{race, 100, 0, 5}, {race, 10, 0, 6}, {race, -50, 0, 7}, {sale, 1, 1, 1}, {own, 2, 2, 2}, {legend::style("objective"), 0, 0, 0}, {0x1u, 0, 0, 0}}, 0, 0, false);
    CHECK(w.size() == 3);                                  // the nearest race, a business for sale and one of your own
    const auto nearest = std::find_if(w.begin(), w.end(), [&](const Listed &l) { return l.row == rowOf(race); });
    CHECK(nearest != w.end() && nearest->x == 10 && nearest->z == 6 && nearest->name == 0xB12B5F7Au && !nearest->what);
    CHECK(w[0].row == w[1].row && w[0].name != w[1].name);
    CHECK(wanted({}, 0, 0, true).empty());

    // With SixM's own labels: the nearest eight races, homes and businesses, nearest first; the pool row keeps one.
    std::vector<Place> many;
    for (int i = 12; i > 0; --i) many.push_back({race, float(i * 100), 0, 0});
    many.push_back({race, 100.2f, 0.4f, 0});               // the same spot twice: one entry
    many.push_back({own, 5000, 0, 0});
    for (int i = 1; i < 11; ++i) { many.push_back({sale, float(i), 50, 0}); many.push_back({legend::style("pool"), float(i), 60, 0}); }
    const auto s = wanted(many, 0, 0, true);
    std::vector<Listed> r;
    int sales = 0, owns = 0, pools = 0;
    for (const auto &l : s) {
        if (l.row == rowOf(race)) r.push_back(l);
        sales += l.what && l.what == std::string_view("For sale");
        owns += l.what && l.what == std::string_view("Your business");  // far away, and still not crowded out
        pools += l.row == rowOf(legend::style("pool")) && !l.what;
    }
    CHECK(r.size() == eachMost && sales == int(eachMost) && owns == 1 && pools == 1);
    for (std::size_t i = 0; i < r.size(); ++i) CHECK(int(r[i].x) == int(i + 1) * 100);
    for (std::size_t a = 0; a < s.size(); ++a)
        for (std::size_t b = a + 1; b < s.size(); ++b) CHECK(!s[a].same(s[b]));
    CHECK(placeLabel(many[0]) != placeLabel(many[1]));
    char words[40];
    entryWords(words, sizeof words, r[0], 0, 0);
    CHECK(std::string(words) == "Race - 0.1 mi");
    entryWords(words, sizeof words, r[7], 800 - 3218.688f, 0);
    CHECK(std::string(words) == "Race - 2.0 mi");
}
static void listingSuite() {
    const auto race = legend::style("race"), pool = legend::style("pool");
    Host h;
    Listing l;
    auto w = wanted({{race, 0, 0, 0}, {pool, 5, 5, 0}}, 0, 0, false);
    CHECK(l.converge(w, h, 1) && h.in.size() == 1);        // capped
    CHECK(l.converge(w, h, 4) && h.in.size() == 2);
    CHECK(l.converge(w, h, 4) && h.adds == 2 && h.removes == 0);
    w[0].x = 10;                                           // hardly moved: left alone
    CHECK(l.converge(w, h, 4) && h.adds == 2);
    w[0].x = 100;                                          // moved: listed anew
    CHECK(l.converge(w, h, 4) && h.removes == 1 && h.adds == 3 && h.in.size() == 2);
    w.pop_back();
    CHECK(l.converge(w, h, 4) && h.in.size() == 1);
    CHECK(l.clear(h) == 1 && h.in.empty() && l.size() == 0);
    h.refuse = true;                                       // no such row in the game's list
    CHECK(!l.converge(w, h, 4) && l.size() == 0);
}
static void memorySuite() {
    const std::uint64_t base = 0x140000000ull, list = 0x20000, items = 0x30000;
    Memory m;
    std::vector<std::uint32_t> t;
    CHECK(!tabs(m, base, t));
    m.put(base + listRva, list);
    m.put(list + 0x14, 2u);
    m.put(list + 0x18, items);
    m.put(items, std::uint64_t(0x40000)); m.put(items + 8, std::uint64_t(0x40100));
    m.put(0x40000, 0x1458B7E2u); m.put(0x40100, tab);
    CHECK(tabs(m, base, t) && t.size() == 2 && t[1] == tab);
    m.put(list + 0x14, 5000u);
    CHECK(!tabs(m, base, t));                              // not believed

    Node n;
    CHECK(!node(m, base, false, n));
    CHECK(!chosen(m, base));
    m.put(base + managerRva, std::uint64_t(0x50000));
    m.put(0x50000 + 0x4A8, std::uint64_t(0)); m.put(0x50000 + 0x4B0, std::uint64_t(0x60000));
    CHECK(node(m, base, false, n) && n == Node{});
    m.put(0x60000, tab); m.put(0x60004, 7u); m.put(0x60010, std::uint16_t(2)); m.put(0x60020, std::uint16_t(16));
    CHECK(node(m, base, true, n) && n.name == tab && n.filter == 7 && n.icons == 2 && n.children == 16);
    CHECK(chosen(m, base) && ours(tab) && ours(rows[0].id) && ours(rows[15].id) && !ours(0) && !ours(0x1458B7E2));

    CHECK(condition(m, base, treeCondition) == -1);
    m.put(base + flagsRva, 0u); m.put(base + flagsRva + 8, std::uint64_t(0x70000));
    CHECK(condition(m, base, treeCondition) == 0);
    m.put(base + flagsRva, 1u);
    for (int i = 0; i < 16; ++i) m.put(0x70000 + i, std::uint8_t(0x80));
    CHECK(condition(m, base, treeCondition) == 0);
    m.put(0x70003, std::uint8_t(treeCondition & 0x7F)); m.put(0x70010 + 3 * 0x20, treeCondition);
    CHECK(condition(m, base, treeCondition) == 1);
    m.put(base + flagsRva, 3u);
    CHECK(condition(m, base, treeCondition) == -1);        // not a power of two: not the table

    // The loaded list file: two groups, the row in the second one after the first is full.
    const auto row = rows[0].id;
    CHECK(rowKnown(m, base, row) == -1);
    m.put(base + configRva, std::uint64_t(0x80000)); m.put(0x80000 + 0x88, 2u); m.put(0x80000 + 0x90, std::uint64_t(0x90000));
    const std::uint64_t home = 0x90000 + ((row >> 7) & 1) * 0x390ull, next = 0x90000 + (((row >> 7) + 1) & 1) * 0x390ull;
    for (int i = 0; i < 16; ++i) { m.put(home + i, std::uint8_t(row & 0x7F)); m.put(home + 16 + i * 0x38, 1u); m.put(next + i, std::uint8_t(0x80)); }
    CHECK(rowKnown(m, base, row) == 0);
    m.put(next + 5, std::uint8_t(row & 0x7F)); m.put(next + 16 + 5 * 0x38, row);
    CHECK(rowKnown(m, base, row) == 1);
}

// The game's text tables as read from the running game on 12-24 (block, handle, slot, header, table), made small.
static void textSuite() {
    const std::uint64_t base = 0x140000000ull, table = 0x90000;
    Memory m;
    TextTable t;
    CHECK(!textTable(m, base, t));
    m.put(base + textOrderRva, 2u); m.put(base + textOrderRva + 4, std::uint64_t(0x20000));
    m.put(0x20000, 0x11111111u); m.put(0x20004, 0u); m.put(0x20008, textGlobal); m.put(0x2000C, 3u);
    m.put(base + textBlocksRva, std::uint64_t(0x30000)); m.put(0x30000 + 3 * 8, std::uint64_t(0x40000));
    m.put(0x40004, 3u); m.put(0x40008, std::uint64_t(0x50000)); m.put(0x50004, 0x5005u);
    m.put(base + textBiasRva, 0x5000u);
    m.put(base + textSlotsRva, std::uint64_t(0x60000)); m.put(base + textSlotsRva + 8, 16u); m.put(base + textSlotsRva + 0xC, 8u);
    m.put(base + textSlotsRva + 0x28, std::uint64_t(0x70000)); m.put(0x70000, std::uint8_t(0));
    m.put(0x60000 + 5 * 16, std::uint64_t(0x80000)); m.put(0x80000, std::uint64_t(0x88000)); m.put(0x88000, 2u); m.put(0x88008, table);
    CHECK(!textTable(m, base, t));                         // the slot is not in use
    m.put(0x70000, std::uint8_t(1 << 5));
    CHECK(textTable(m, base, t) && t.groups == 2 && t.at == table);
    m.put(0x88000, 3u);
    CHECK(!textTable(m, base, t));                         // not such a table
    m.put(0x88000, 2u);
    CHECK(textTable(m, base, t));

    for (int g = 0; g < 2; ++g)
        for (int i = 0; i < 16; ++i) { m.put(table + g * 0x110 + i, std::uint8_t(0x80)); m.put(table + g * 0x110 + 16 + i * 16, 0u); }
    TextPlace p;
    const auto online = joaat("Online");
    CHECK(textPlace(m, t, online, p) && !p.text && p.entry);
    CHECK(!putText(m, t, online, 0));
    CHECK(putText(m, t, online, 0xABC0) && textPlace(m, t, online, p) && p.text == 0xABC0);
    CHECK(putText(m, t, online, 0xABC0));                  // there already
    CHECK(!putText(m, t, online, 0xDEF0) && textPlace(m, t, online, p) && p.text == 0xABC0);  // a label in use is never taken over
    // Its group is full: it goes where a look-up goes on to, and what was there is still found.
    const std::uint32_t jobs = joaat("Jobs");
    const std::uint64_t home = table + ((jobs >> 7) & 1) * 0x110ull;
    for (int i = 0; i < 16; ++i)
        if (m.bytes[home + i] == 0x80) { m.put(home + i, std::uint8_t(~jobs & 0x7F)); m.put(home + 16 + i * 16, 1u); }
    CHECK(putText(m, t, jobs, 0x1230) && textPlace(m, t, jobs, p) && p.text == 0x1230);
    CHECK(textPlace(m, t, online, p) && p.text == 0xABC0);
    for (int g = 0; g < 2; ++g)
        for (int i = 0; i < 16; ++i)
            if (m.bytes[table + g * 0x110 + i] == 0x80) m.put(table + g * 0x110 + i, std::uint8_t(0x7F));
    CHECK(!putText(m, t, joaat("Missions"), 0x4560));      // no place at all
}

int main(int argc, char **argv) {
    const std::string suite = argc > 1 ? argv[1] : "";
    if (suite == "rows") rowsSuite();
    else if (suite == "wanted") wantedSuite();
    else if (suite == "listing") listingSuite();
    else if (suite == "memory") memorySuite();
    else if (suite == "text") textSuite();
    else { std::printf("unknown suite\n"); return 2; }
    std::printf("%s %s\n", suite.c_str(), failures ? "FAILED" : "passed");
    return failures ? 1 : 0;
}
