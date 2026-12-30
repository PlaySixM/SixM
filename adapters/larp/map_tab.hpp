#pragma once
// The Online tab of the pause map's own list (0.2.47). Two game files make the tab (tools/freeroam/map-legend.json):
// the list (which tabs and rows there are) and the map controller (which blips each shows). This is the module's half:
//
//   text   "Online" is no text of the game's, and a label is only ever found in the loaded text tables (0x37580D0; its two
//          callers are every way from a label to its words). A literal text of the module's, as built first, is not in
//          them: seen 12-24, the heading and two rows had no name. So the module puts its labels into the game's largest
//          table ("global", always loaded, more than half of its places free), where "Races" is too. It looks again every
//          two seconds: another language is another table.
//   rows   a row is left out while nothing is under it (0x2B19B80). The game's own scripts put what they show under
//          "Personal" with _TRY_ADD_LOCATION_STATUS({hash, coords}, tab or row); SixM puts the nearest place of each
//          kind under its row, so a row is there exactly when the server has such a place, and choosing it leads there.
//          The hash is the kind's name label, which is what the entry is called. Races, homes for sale and businesses
//          have the nearest eight, each with a label of its own and its distance in the words. An entry has no icon: the
//          game's list gives icons to rows only.
//   log    what the game really loaded and asked for, so that one run says where it stops (MapTabHost).
//
// Build 1.0.2.1 only; without the two files the rows go nowhere and nothing changes.
// Seen in the game 12-24: the tab, its rows and their filters. Not yet: the texts by this way, and the eight entries
//.
//
// This file is the logic, without natives: tests/map_tab_tests.cpp.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string_view>
#include <vector>

#include "../../shared/map_legend.hpp"

namespace sixm::larp::map_tab {

using map_legend::joaat;

inline constexpr std::uint32_t tab = joaat("SixMOnline");
inline constexpr std::uint64_t addNative = 0x3F78690E9BF05522ull;     // _TRY_ADD_LOCATION_STATUS(status*, tab or row)
inline constexpr std::uint64_t removeNative = 0x05A39E4AC2EB3F37ull;  // _TRY_REMOVE_LOCATION_STATUS(hash, tab or row)

/// The rows: the "entry" word of map_legend.hpp and the row's id in map-legend.json ("group").
struct Row { std::string_view entry; std::uint32_t id; };
inline constexpr std::array<Row, 16> rows{{
    {"races", joaat("SixMOnlineRaces")},
    {"pool", joaat("SixMOnlinePool")},
    {"minigolf", joaat("SixMOnlineMinigolf")},
    {"car_meets", joaat("SixMOnlineCarMeets")},
    {"missions", joaat("SixMOnlineMissions")},
    {"work", joaat("SixMOnlineWork")},
    {"businesses", joaat("SixMOnlineBusinesses")},
    {"suppliers", joaat("SixMOnlineSuppliers")},
    {"dealers", joaat("SixMOnlineDealers")},
    {"pawn_shops", joaat("SixMOnlinePawnShops")},
    {"yards", joaat("SixMOnlineYards")},
    {"robberies", joaat("SixMOnlineRobberies")},
    {"players", joaat("SixMOnlinePlayers")},
    {"apartments", joaat("SixMOnlineApartments")},
    {"homes_sale", joaat("SixMOnlineHomesSale")},
    {"vehicle", joaat("SixMOnlineVehicle")},
}};
/// SixM's own texts: the label is the hash of the words.
inline constexpr std::array<const char *, 5> texts{"Online", "Missions", "Jobs", "Businesses", "Homes for sale"};

/// The row a blip of this style belongs to; 0: none (race checkpoints, objectives).
constexpr std::uint32_t rowOf(std::uint32_t style) {
    const auto *k = map_legend::byStyle(style);
    if (!k) return 0;
    const std::string_view entry = k->kind == std::string_view("vehicle") ? std::string_view("vehicle") : k->entry;
    if (entry.empty()) return 0;
    for (const auto &r : rows)
        if (r.entry == entry) return r.id;
    return 0;
}

struct Place { std::uint32_t style; float x, y, z; };
struct Listed {
    std::uint32_t row, name;
    float x, y, z;
    const char *what{};  ///< not null: an entry of its own per place, called "<what> - <distance>"; its name is no game label
    bool same(const Listed &o) const { return row == o.row && name == o.name; }
};

/// What a place is called whose row lists several; null: the row has the nearest one only, by the game's name for it.
constexpr const char *each(std::uint32_t style) {
    const auto *k = map_legend::byStyle(style);
    if (!k) return nullptr;
    if (k->kind == std::string_view("race")) return "Race";
    if (k->kind == std::string_view("business")) return "Your business";
    if (k->kind == std::string_view("home_sale") || k->kind == std::string_view("business_sale")) return "For sale";
    return nullptr;
}
inline constexpr std::size_t eachMost = 8;  ///< entries of one kind under a row
/// The label of one place's entry: the same for as long as the place stays where it is.
inline std::uint32_t placeLabel(const Place &p) {
    char id[64];
    const int n = std::snprintf(id, sizeof id, "sixm_place_%08x_%d_%d", unsigned(p.style), int(p.x), int(p.y));
    return joaat(std::string_view(id, std::size_t(n)));
}
/// "Race - 1.2 mi", as the crow flies; the game's own map marks count in miles too.
inline void entryWords(char *out, std::size_t size, const Listed &l, float px, float py) {
    const float miles = std::sqrt((l.x - px) * (l.x - px) + (l.y - py) * (l.y - py)) / 1609.344f;
    std::snprintf(out, size, "%s - %.1f mi", l.what, std::max(miles, 0.1f));
}

/// One entry per row and name, the nearest place of it; with `several` the nearest eight where each() says so.
inline std::vector<Listed> wanted(std::vector<Place> places, float px, float py, bool several) {
    std::vector<Listed> out;
    const auto away = [&](const Place &p) { return (p.x - px) * (p.x - px) + (p.y - py) * (p.y - py); };
    std::stable_sort(places.begin(), places.end(), [&](const Place &a, const Place &b) { return away(a) < away(b); });
    std::array<std::size_t, map_legend::kinds.size()> taken{};
    for (const auto &p : places) {
        Listed l{rowOf(p.style), map_legend::nameLabel(p.style), p.x, p.y, p.z};
        if (!l.row || !l.name) continue;
        if (const char *what = several ? each(p.style) : nullptr) {
            auto &n = taken[std::size_t(map_legend::byStyle(p.style) - map_legend::kinds.data())];
            if (n == eachMost) continue;
            l.name = placeLabel(p);
            l.what = what;
            if (std::none_of(out.begin(), out.end(), [&](const Listed &o) { return o.same(l); })) { out.push_back(l); ++n; }
        } else if (std::none_of(out.begin(), out.end(), [&](const Listed &o) { return o.same(l); })) out.push_back(l);
    }
    return out;
}

/// What SixM has put under the rows. `Host`: bool add(const Listed &), void remove(const Listed &).
class Listing {
  public:
    static constexpr float moved = 25.f;  ///< a place this far from where it was listed is listed anew (a player, a car)
    /// Towards `want`, at most `cap` calls. False: the game refused an entry (no such row: the list file is not loaded).
    template <class Host> bool converge(const std::vector<Listed> &want, Host &host, std::size_t cap) {
        std::size_t used = 0;
        for (std::size_t i = 0; i < mine_.size() && used < cap;) {
            const auto it = std::find_if(want.begin(), want.end(), [&](const Listed &w) { return w.same(mine_[i]); });
            const bool keep = it != want.end() && (it->x - mine_[i].x) * (it->x - mine_[i].x) + (it->y - mine_[i].y) * (it->y - mine_[i].y) < moved * moved;
            if (keep) { ++i; continue; }
            host.remove(mine_[i]);
            ++used;
            mine_.erase(mine_.begin() + std::ptrdiff_t(i));
        }
        for (const auto &w : want) {
            if (used >= cap) break;
            if (std::any_of(mine_.begin(), mine_.end(), [&](const Listed &m) { return m.same(w); })) continue;
            ++used;
            if (!host.add(w)) return false;
            mine_.push_back(w);
        }
        return true;
    }
    template <class Host> std::size_t clear(Host &host) {
        for (const auto &m : mine_) host.remove(m);
        const auto n = mine_.size();
        mine_.clear();
        return n;
    }
    std::size_t size() const { return mine_.size(); }

  private:
    std::vector<Listed> mine_;
};

// ---- the game's memory, read only (RVAs of build 1.0.2.1) ------------------------------------------------------------
inline constexpr std::uint64_t configRva = 0x98F80A8;   // the list file as loaded: +0x88 the rows {u32 groups, u64 table}
inline constexpr std::uint64_t listRva = 0x98F80B8;     // the list the game shows now: +0x14 count, +0x18 pointers to tabs {id}
inline constexpr std::uint64_t managerRva = 0x74FC260;  // the minimap manager: +0x4A8 / +0x4B0 the nodes chosen in the map controller
inline constexpr std::uint64_t flagsRva = 0x7BC5D50;    // the game's named conditions: {u32 groups, u64 table}
inline constexpr std::uint32_t treeCondition = 0xB7BFECB7u;  // holds: tree 7A6EB480, else Story000
// The text tables (read by 0x37580D0 -> 0x3758400 -> 0x4FFE10, all under textLockRva).
inline constexpr std::uint64_t textBlocksRva = 0xAB44480;  // pointers to blocks {u32, u32 count, {u32, u32 handle} *}
inline constexpr std::uint64_t textOrderRva = 0xAB4449C;   // u32 count, +4 pointer to {u32 block name, u32 index}
inline constexpr std::uint64_t textBiasRva = 0xAB44388;    // u32: a handle less this is a slot of the store below
inline constexpr std::uint64_t textSlotsRva = 0xAB443B8;   // +0 slots, +8 u32 their size, +0xC u32 count, +0x28 which are in use
inline constexpr std::uint64_t textLockRva = 0xAB444B8;
inline constexpr std::uint64_t lockRva = 0x4B40, unlockRva = 0x4D9DAB0;  // the game's lock functions, with their first bytes
inline constexpr std::array<std::uint8_t, 12> lockBytes{0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x28};
inline constexpr std::array<std::uint8_t, 12> unlockBytes{0x48, 0x8B, 0x01, 0xFF, 0x49, 0x10, 0x75, 0x2A, 0x49, 0xB8, 0x00, 0x00};
inline constexpr std::uint64_t textFunctionsRva = 0x6501A20;  // the functions of a table's text {functions, words}: 7 of them
inline constexpr std::uint32_t textGlobal = 0xDB982272u;      // the block with the game's common texts, "Races" among them

template <class T, class M> bool get(const M &m, std::uint64_t at, T &out) { return at >= 0x10000 && m.read(at, &out, sizeof out); }

/// The tabs of the list the game shows now, top to bottom. False: no list is loaded.
template <class M> bool tabs(const M &m, std::uint64_t base, std::vector<std::uint32_t> &out) {
    out.clear();
    std::uint64_t list{}, items{};
    std::uint32_t n{};
    if (!get(m, base + listRva, list) || !get(m, list + 0x14, n) || !n || n > 64 || !get(m, list + 0x18, items)) return false;
    for (std::uint32_t i = 0; i < n; ++i) {
        std::uint64_t item{};
        std::uint32_t id{};
        if (!get(m, items + i * 8, item) || !get(m, item, id)) return false;
        out.push_back(id);
    }
    return true;
}

/// A node of the map controller: whose blips are shown. All zero: none chosen, every blip shows.
struct Node {
    std::uint32_t name{}, filter{};
    std::uint16_t icons{}, children{};
    bool operator==(const Node &) const = default;
};
template <class M> bool node(const M &m, std::uint64_t base, bool second, Node &out) {
    out = {};
    std::uint64_t manager{}, at{};
    if (!get(m, base + managerRva, manager) || !get(m, manager + (second ? 0x4B0 : 0x4A8), at)) return false;
    if (!at) return true;
    return get(m, at, out.name) && get(m, at + 4, out.filter) && get(m, at + 0x10, out.icons) && get(m, at + 0x20, out.children);
}

/// The Online tab or one of its rows.
constexpr bool ours(std::uint32_t page) {
    if (page == tab) return true;
    for (const auto &r : rows)
        if (r.id == page) return true;
    return false;
}
/// The game's list stands on it: either of its two pages. False also when it cannot be read.
template <class M> bool chosen(const M &m, std::uint64_t base) {
    Node n;
    return (node(m, base, false, n) && ours(n.name)) || (node(m, base, true, n) && ours(n.name));
}

/// The game's hash table look-up (0x2B13E9A): groups of 16 control bytes and 16 entries of `size` bytes, the key first.
/// 1: there. 0: not. -1: unreadable, or not such a table.
template <class M> int find(const M &m, std::uint64_t at, std::uint32_t size, std::uint32_t name) {
    std::uint32_t groups{};
    std::uint64_t table{};
    if (!get(m, at, groups)) return -1;
    if (!groups) return 0;
    if (groups > 4096 || (groups & (groups - 1)) || !get(m, at + 8, table)) return -1;
    const std::uint64_t stride = 16 + 16ull * size;
    for (std::uint32_t g = (name >> 7) & (groups - 1), seen = 0; seen < groups; ++seen, g = (g + 1) & (groups - 1)) {
        std::array<std::uint8_t, 16> control{};
        if (!get(m, table + g * stride, control)) return -1;
        bool space = false;
        for (std::uint32_t s = 0; s < 16; ++s) {
            space = space || control[s] == 0x80;
            std::uint32_t key{};
            if (control[s] != (name & 0x7F)) continue;
            if (!get(m, table + g * stride + 16 + std::uint64_t(s) * size, key)) return -1;
            if (key == name) return 1;
        }
        if (space) return 0;
    }
    return 0;
}
/// Whether one of the game's named conditions holds (0xA31520).
template <class M> int condition(const M &m, std::uint64_t base, std::uint32_t name) { return find(m, base + flagsRva, 0x20, name); }
/// Whether the list file the game has loaded is SixM's: its rows are in it (what _TRY_ADD_LOCATION_STATUS asks, 0x2B13E8A).
template <class M> int rowKnown(const M &m, std::uint64_t base, std::uint32_t row) {
    std::uint64_t config{};
    if (!get(m, base + configRva, config) || !config) return -1;
    return find(m, config + 0x88, 0x38, row);
}

// ---- a label in the game's text table --------------------------------------------------------------------------------
struct TextTable { std::uint64_t at{}; std::uint32_t groups{}; };
/// The first (largest) table of the game's common texts. False: not loaded, or not as this build has it.
template <class M> bool textTable(const M &m, std::uint64_t base, TextTable &out) {
    std::uint32_t blocks{}, name{}, index{}, count{}, handle{}, bias{}, size{}, slots{};
    std::uint64_t order{}, list{}, block{}, tables{}, store{}, used{}, header{}, table{};
    if (!get(m, base + textOrderRva, blocks) || blocks > 4096 || !get(m, base + textOrderRva + 4, order) || !get(m, base + textBlocksRva, list)) return false;
    std::uint32_t i = 0;
    for (; i < blocks; ++i) {
        if (!get(m, order + i * 8, name)) return false;
        if (name == textGlobal) break;
    }
    if (i == blocks || !get(m, order + i * 8 + 4, index) || !get(m, list + index * 8ull, block) || !get(m, block + 4, count) || !count ||
        !get(m, block + 8, tables) || !get(m, tables + 4, handle) || (handle & 0x0FFFFFFF) == 0x0FFFFFFF || !get(m, base + textBiasRva, bias) ||
        !get(m, base + textSlotsRva, store) || !get(m, base + textSlotsRva + 8, size) || !get(m, base + textSlotsRva + 0xC, slots) ||
        !get(m, base + textSlotsRva + 0x28, used)) return false;
    const std::uint32_t slot = (handle - bias) & 0x3FFFFF;
    std::uint8_t bits{};
    if (slot >= slots || !get(m, used + slot / 8, bits) || !(bits >> (slot & 7) & 1) || !get(m, store + std::uint64_t(slot) * size, header) ||
        !get(m, header, table) || !get(m, table, out.groups) || !get(m, table + 8, out.at)) return false;
    return out.at && out.groups && out.groups <= 65536 && !(out.groups & (out.groups - 1));
}
/// Where a label is (`text`: its text {functions, words}), or the free place where a look-up for it ends.
struct TextPlace { std::uint64_t text{}, control{}, entry{}; };
template <class M> bool textPlace(const M &m, const TextTable &t, std::uint32_t label, TextPlace &out) {
    out = {};
    for (std::uint32_t g = (label >> 7) & (t.groups - 1), seen = 0; seen < t.groups; ++seen, g = (g + 1) & (t.groups - 1)) {
        const std::uint64_t group = t.at + g * 0x110ull;
        std::array<std::uint8_t, 16> control{};
        if (!get(m, group, control)) return false;
        for (std::uint32_t s = 0; s < 16; ++s) {
            std::uint32_t key{};
            const std::uint64_t entry = group + 16 + s * 16ull;
            if (control[s] == 0x80 && !out.entry) out = {0, group + s, entry};
            if (control[s] != (label & 0x7F)) continue;
            if (!get(m, entry, key)) return false;
            if (key == label) { out = {}; return get(m, entry + 8, out.text) && out.text; }
        }
        if (out.entry) return true;
    }
    return false;
}
/// Puts a label into the table: `text` is the module's {functions, words}, kept for good. The control byte goes last: until
/// then the place is free to a reader. The table's own count is left alone; it only says when to grow, and this one never does.
/// True: the label finds `text`. False: another text has it, or the table cannot be read.
template <class M> bool putText(M &m, const TextTable &t, std::uint32_t label, std::uint64_t text) {
    TextPlace p;
    if (!text || !textPlace(m, t, label, p)) return false;
    if (p.text) return p.text == text;
    struct { std::uint32_t label, none; std::uint64_t text; } entry{label, 0, text};
    const auto control = std::uint8_t(label & 0x7F);
    return m.write(p.entry, &entry, sizeof entry) && m.write(p.control, &control, 1);
}

}  // namespace sixm::larp::map_tab
