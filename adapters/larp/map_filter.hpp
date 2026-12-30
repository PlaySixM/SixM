#pragma once
// The big map's Online switch (0.2.47): while the pause map is open, O (or the left stick pressed in) goes through
// All / Online only / Game only, and F8 > Online > Map Shows has the parts too (players, money, homes, activities).
// It works the same with every host, because it changes no game file: it hides blips with the game's own native
// (BLIP_ADD_MODIFIER with the game's BLIP_MODIFIER_HIDDEN, "appears nowhere") and takes exactly those back when the map
// closes, SixM is left or the server changes.
//
// Nothing of it can stay behind: the modifier lives in the running game only. A save keeps blips as position, map and
// one enum (CMiniMapSaveStructure), no style and no modifier, so after a crash the next start has the map as it was.
//
// The game has no native that lists blips, nor one that says the map is open. Both are read from the game's memory, on
// build 1.0.2.1 only (the caller checks the build), read-only, every read guarded:
//   the blip pool   the pointer at poolRva: items, stride, capacity, one flag word per slot (its top byte is the slot's
//                   generation); a handle is slot << 8 | generation, and every item carries its own handle at +0x140.
//                   What the game's own look-up (0xC1A870) asks: the generation, in use, and +0x14A (on its way out) 0.
//                   +0x14B is 1 only while the game works through queued changes of that item (0x2A57230 to 0x2A573BE),
//                   else 0. Read in the running game on 12-24: 647 icons, all with 0 there, all with their own handle.
//   the map app     the pause UI's app table (appsRva: sorted {hash, app} pairs): the map app's state byte is 2 while
//                   it is shown (what the game's own "is the map open" asks)
// The game changes the pool while it is read: one odd slot is left out, an odd look is tried again (Patience), and only
// a pool that stays odd turns the switch off (Reason), never a guess. The log then names the check and its numbers.
// What is hidden and given back in the game was checked blip by blip.
//
// This file is the logic, without natives: tests/map_filter_tests.cpp.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "../../shared/map_legend.hpp"

namespace sixm::larp::map_filter {

enum class Mode : std::uint8_t { all, online, game, players, money, homes, activities };
inline constexpr std::size_t modeCount = 7;
struct ModeName {
    std::string_view key;  ///< in map-filter.cfg
    const char *label;     ///< on the map and in F8
};
inline constexpr std::array<ModeName, modeCount> modes{{
    {"all", "All"}, {"online", "Online only"}, {"game", "Game only"}, {"players", "Players"},
    {"money", "Money"}, {"homes", "Homes"}, {"activities", "Activities"},
}};
constexpr Mode modeOf(std::uint32_t n) { return n < modeCount ? Mode(n) : Mode::all; }
constexpr const char *label(Mode m) { return modes[std::size_t(m) < modeCount ? std::size_t(m) : 0].label; }
/// The key on the map: All, Online only, Game only, and from a part of F8's back to All.
constexpr Mode next(Mode m) { return m == Mode::all ? Mode::online : m == Mode::online ? Mode::game : Mode::all; }
/// F8's row: every value, either way.
constexpr Mode step(Mode m, int by) { return Mode((std::size_t(m) + (by < 0 ? modeCount - 1 : 1)) % modeCount); }

// ---- the setting's file (%LOCALAPPDATA%\SixM\map-filter.cfg): one line, "show=online" -------------------------------
inline std::string settingText(Mode m) { return "show=" + std::string(modes[std::size_t(m) < modeCount ? std::size_t(m) : 0].key) + "\n"; }
/// The mode a file's text names; all for anything else (no file, another version's value).
inline Mode settingFrom(std::string_view text) {
    const auto at = text.find("show=");
    if (at == std::string_view::npos) return Mode::all;
    auto value = text.substr(at + 5);
    value = value.substr(0, value.find_first_of(" \t\r\n"));
    for (std::size_t i = 0; i < modeCount; ++i)
        if (modes[i].key == value) return Mode(i);
    return Mode::all;
}

// ---- what is shown ---------------------------------------------------------------------------------------------------
/// Blips that are not places but the map itself: you, a waypoint or marker you set, the route's end, north. Always shown.
inline constexpr std::array<std::uint32_t, 22> mapItself{
    0x310AB280u, 0x3C6D900Fu, 0x3E4A99D5u, 0x3EA0A440u, 0xF5B011D4u,               // the player (BLIP_STYLE_CENTER and its kin)
    0x7E761CD8u, 0xDB48FE1Cu,                                                      // over the player
    0x13DE97ECu, 0x14FA198Bu, 0x15CE2EACu, 0x188B8279u, 0x25ED0947u, 0x3900F5CFu,  // BLIP_STYLE_WAYPOINT's category, markers
    0x5663004Cu, 0x6D0E2DA2u, 0x7D942757u, 0x85C4987Bu, 0x88A9E4D9u, 0xC0453A9Du, 0xC2B5ED29u,
    0xA41C8E01u, 0xD9819535u,                                                      // north
};
constexpr bool isMapItself(std::uint32_t style) {
    for (const auto s : mapItself)
        if (s == style) return true;
    return false;
}
constexpr bool showsGame(Mode m) { return m == Mode::all || m == Mode::game; }
constexpr bool showsOwn(Mode m, std::uint32_t style) {
    using G = map_legend::Group;
    if (m == Mode::all || m == Mode::online) return true;
    if (m == Mode::game) return false;
    const G g = map_legend::group(style);
    return g == G::always || (m == Mode::players && g == G::players) || (m == Mode::money && g == G::money) ||
           (m == Mode::homes && g == G::homes) || (m == Mode::activities && g == G::activities);
}

/// What the switch does while the game's own list stands on the Online tab or one of its rows (map_tab.hpp): the list
/// shows only SixM's places by itself, so Game only and the parts hide nothing there. Online only stays: it hides none
/// of SixM's. The choice itself is kept and counts again on every other tab.
constexpr Mode effective(Mode m, bool onlineTab) { return onlineTab && m != Mode::online ? Mode::all : m; }

struct Blip {
    int handle{};
    std::uint32_t style{};
    bool hidden{};  ///< the game (or SixM) has the hidden modifier on it already
    std::uint32_t modifiers{};                 ///< how many it has
    std::array<std::uint32_t, 8> modifier{};  ///< the first of them
    bool busy{};  ///< caught while it changes: what is known of it may be wrong, so it is left as it is this time
};
/// The modifiers `before` had that `after` does not.
inline std::vector<std::uint32_t> lost(const Blip &before, const Blip &after) {
    std::vector<std::uint32_t> out;
    for (std::uint32_t i = 0; i < before.modifiers && i < before.modifier.size(); ++i)
        if (after.modifiers <= after.modifier.size() && std::find(after.modifier.begin(), after.modifier.end(), before.modifier[i]) == after.modifier.end())
            out.push_back(before.modifier[i]);
    return out;
}
/// The handles to hide: `game` is the whole pool (SixM's own blips are in it too), `own` SixM's.
inline std::vector<int> wanted(Mode m, const std::vector<Blip> &game, const std::vector<Blip> &own) {
    std::vector<int> out;
    if (m == Mode::all) return out;
    for (const auto &b : own)
        if (!showsOwn(m, b.style)) out.push_back(b.handle);
    if (!showsGame(m))
        for (const auto &b : game)
            if (!isMapItself(b.style) && std::none_of(own.begin(), own.end(), [&](const Blip &o) { return o.handle == b.handle; }))
                out.push_back(b.handle);
    return out;
}

/// What SixM hid, so exactly that comes back. `Host`: bool hide(int), void show(int).
class Hidden {
  public:
    enum class Step { done, more, refused };
    /// Moves towards `want`, at most `cap` calls (more: call again). `game`: the pool, to leave alone what the game hid
    /// itself. refused: hide() failed, nothing more was tried.
    template <class Host> Step converge(const std::vector<int> &want, const std::vector<Blip> &game, Host &host, std::size_t cap) {
        std::size_t used = 0;
        for (std::size_t i = 0; i < mine_.size() && used < cap;) {
            if (std::find(want.begin(), want.end(), mine_[i]) != want.end()) { ++i; continue; }
            host.show(mine_[i]);
            ++used;
            mine_[i] = mine_.back();
            mine_.pop_back();
        }
        for (const int h : want) {
            if (used >= cap) break;
            if (std::find(mine_.begin(), mine_.end(), h) != mine_.end()) continue;
            const auto b = std::find_if(game.begin(), game.end(), [h](const Blip &g) { return g.handle == h; });
            if (b != game.end() && (b->hidden || b->busy)) continue;  // the game's own doing: not ours to give back; or wait
            mine_.push_back(h);  // before the call: a call that did half its work is taken back too
            ++used;
            if (!host.hide(h)) return Step::refused;
        }
        return used >= cap ? Step::more : Step::done;
    }
    /// Everything back, however many.
    template <class Host> std::size_t restore(Host &host) {
        const auto n = mine_.size();
        for (const int h : mine_) host.show(h);
        mine_.clear();
        return n;
    }
    const std::vector<int> &list() const { return mine_; }

  private:
    std::vector<int> mine_;
};

// ---- the game's memory (build 1.0.2.1). Memory: bool read(uint64_t address, void *out, size_t n) ----------------------
inline constexpr std::uint64_t poolRva = 0x07BC6828, appsRva = 0x0999ABD8, mapAppStateRva = 0x04DF8430;
inline constexpr std::uint32_t mapApp = 0x8646B488u, hiddenModifier = 0xB946AEF0u;
inline constexpr std::uint32_t maxSlots = 16384, maxApps = 512;
inline constexpr std::uint8_t mapShown = 2;

constexpr bool plausible(std::uint64_t p) { return p >= 0x10000 && p < 0x00007FFFFFFF0000ull; }

/// The map app's state byte, or -1 when the game does not look as expected, -2 when there is no such app now.
template <class Memory> int mapState(Memory &mem, std::uint64_t base) {
    std::uint64_t manager{}, list{};
    std::uint16_t count{};
    if (!mem.read(base + appsRva, &manager, 8) || !plausible(manager) || !mem.read(manager + 0x20, &list, 8) ||
        !mem.read(manager + 0x28, &count, 2) || count > maxApps)
        return -1;
    if (!count) return -2;
    if (!plausible(list)) return -1;
    for (std::uint32_t i = 0; i < count; ++i) {
        struct { std::uint32_t hash, pad; std::uint64_t app; } row{};
        if (!mem.read(list + 16ull * i, &row, sizeof row)) return -1;
        if (row.hash != mapApp) continue;
        std::uint64_t table{}, state{};
        std::uint8_t value{};
        // The app's "my state" function must be the one that returns app + 0x18: the byte is at +0x22 of that.
        if (!plausible(row.app) || !mem.read(row.app, &table, 8) || !plausible(table) || !mem.read(table + 0x28, &state, 8) ||
            state != base + mapAppStateRva || !mem.read(row.app + 0x3A, &value, 1))
            return -1;
        return value;
    }
    return -2;
}

enum class Pool { ok, unreadable, unexpected };
/// What a look at the pool found: for the log, so that a refusal says which check failed and with what.
struct Look {
    const char *failed = "";  ///< the check; empty when the look is good
    std::uint32_t stride{}, capacity{}, mask{};
    std::uint32_t used{}, good{}, leaving{}, changing{}, odd{}, unread{};  ///< slots: in use, and what became of them
    std::size_t own{}, ownFound{};                                          ///< SixM's own (check())
};
/// Every live blip; one caught while it changes is in it as busy. unexpected: the layout is not what this file knows.
template <class Memory> Pool blips(Memory &mem, std::uint64_t base, std::vector<Blip> &out, Look *say = nullptr) {
    Look none;
    Look &l = say ? *say : none;
    l = {};
    out.clear();
    const auto fail = [&](Pool p, const char *check) { l.failed = check; out.clear(); return p; };
    std::uint64_t pool{}, items{}, flags{};
    if (!mem.read(base + poolRva, &pool, 8) || !plausible(pool)) return fail(Pool::unreadable, "no pool");
    if (!mem.read(pool, &items, 8) || !mem.read(pool + 8, &l.stride, 4) || !mem.read(pool + 0xC, &l.capacity, 4) ||
        !mem.read(pool + 0x28, &flags, 8) || !mem.read(pool + 0x30, &l.mask, 4))
        return fail(Pool::unreadable, "the pool's head");
    if (l.stride < 0x14C || l.stride > 0x1000) return fail(Pool::unexpected, "the item size");
    if (!l.capacity || l.capacity > maxSlots) return fail(Pool::unexpected, "the capacity");
    if (!l.mask) return fail(Pool::unexpected, "the in-use mask");
    if (!plausible(items) || !plausible(flags)) return fail(Pool::unexpected, "the pointers");
    std::vector<std::uint32_t> words(l.capacity), after(l.capacity);
    if (!mem.read(flags, words.data(), 4ull * l.capacity)) return fail(Pool::unreadable, "the slots' words");
    const auto busy = [&](std::uint32_t slot, std::uint32_t style = 0) {
        Blip b{int(slot << 8 | words[slot] >> 24), style};
        b.busy = true;
        out.push_back(b);
    };
    for (std::uint32_t i = 0; i < l.capacity; ++i) {
        if ((~words[i] & l.mask) != 0) continue;  // free
        ++l.used;
        const std::uint32_t handle = i << 8 | words[i] >> 24;
        std::uint8_t item[0x14C];
        if (!mem.read(items + std::uint64_t(l.stride) * i, item, sizeof item)) { ++l.unread; busy(i); continue; }
        std::uint32_t own{};
        std::uint64_t list{};
        Blip b{int(handle)};
        std::memcpy(&own, item + 0x140, 4);
        std::memcpy(&b.style, item + 0x88, 4);
        std::memcpy(&b.modifiers, item + 0x44, 4);
        std::memcpy(&list, item + 0x48, 8);
        if (item[0x14A]) { ++l.leaving; continue; }
        if (own != handle) { ++l.odd; busy(i); continue; }
        if (item[0x14B]) { ++l.changing; busy(i, b.style); continue; }
        if (b.modifiers > 64 || (b.modifiers && !plausible(list))) { ++l.odd; busy(i, b.style); continue; }
        bool whole = true;
        for (std::uint32_t n = 0; whole && n < b.modifiers; ++n) {
            std::uint32_t m{};
            whole = mem.read(list + 4ull * n, &m, 4);
            if (n < b.modifier.size()) b.modifier[n] = m;
            b.hidden = b.hidden || m == hiddenModifier;
        }
        if (!whole) { ++l.unread; busy(i, b.style); continue; }
        ++l.good;
        out.push_back(b);
    }
    // A slot given to another blip while this read: as busy.
    if (mem.read(flags, after.data(), 4ull * l.capacity))
        for (auto &b : out)
            if (const auto slot = std::uint32_t(b.handle) >> 8; !b.busy && after[slot] != words[slot]) { b.busy = true; --l.good; ++l.changing; }
    // A few odd ones are the game at work. Mostly odd ones: this is not the layout this file knows.
    if (l.used && l.unread * 2 > l.used) return fail(Pool::unreadable, "the items");
    if (l.used > l.leaving && l.odd * 2 >= l.used - l.leaving) return fail(Pool::unexpected, "the items' own handles");
    return Pool::ok;
}
/// SixM's own blips must be among them, or the handles are not made as this file thinks. One may be gone already.
inline bool agrees(const std::vector<Blip> &game, const std::vector<Blip> &own, Look *say = nullptr) {
    std::size_t found = 0;
    for (const auto &o : own) found += std::any_of(game.begin(), game.end(), [&](const Blip &g) { return g.handle == o.handle && !(g.busy && !g.style); });
    const bool ok = own.empty() || found * 2 > own.size();
    if (say) {
        say->own = own.size();
        say->ownFound = found;
        if (!ok && !*say->failed) say->failed = "SixM's own icons in it";
    }
    return ok;
}
/// The look as a line of the log.
inline std::string explain(const Look &l) {
    char line[300];
    std::snprintf(line, sizeof line, "%s%s: item size %u, capacity %u, mask %X; %u in use: %u good, %u leaving, %u changing, %u odd, %u unread; %zu of SixM's %zu found",
                  *l.failed ? "failed at " : "good", l.failed, l.stride, l.capacity, l.mask, l.used, l.good, l.leaving, l.changing, l.odd, l.unread, l.ownFound, l.own);
    return line;
}
/// How long a pool may stay odd before the switch gives up: 8 looks in a row, 2 seconds.
class Patience {
  public:
    static constexpr int looks = 8;
    /// True: give up. A good look starts it again.
    bool out(bool good) {
        bad_ = good ? 0 : bad_ + 1;
        return bad_ >= looks;
    }
    bool waiting() const { return bad_ > 0; }
    void reset() { bad_ = 0; }

  private:
    int bad_{};
};

// ---- the menu's side: two small records in the game process (observation_channel.hpp) ---------------------------------
enum class Reason : std::uint8_t { none, build, map, pool, native, offline };
constexpr const char *text(Reason r) {
    return r == Reason::build ? "not on this game version" : r == Reason::map ? "the map could not be read"
         : r == Reason::pool ? "the map's icons could not be read" : r == Reason::native ? "the game refused" : r == Reason::offline ? "join a server first" : "";
}
struct Status {  ///< game module -> menu, twice a second
    static constexpr auto channelName = L"MapFilter";
    static constexpr std::uint32_t currentVersion = 1;
    std::uint32_t version{currentVersion}, pid{};
    std::uint64_t stamp{};
    std::uint8_t mode{}, reason{}, open{}, reserved{};
    std::uint32_t hidden{};
    bool usable(std::uint32_t game, std::uint64_t now) const {
        return version == currentVersion && pid == game && stamp && stamp <= now && now - stamp <= 5000;
    }
};
struct Ask {  ///< menu -> game module: a new serial is a new choice
    static constexpr auto channelName = L"MapFilterAsk";
    static constexpr std::uint32_t currentVersion = 1;
    std::uint32_t version{currentVersion}, pid{};
    std::uint64_t serial{};
    std::uint8_t mode{};
};

/// One press each time the key goes down; held from before the map opened does not count.
class Press {
  public:
    bool step(bool listening, bool down) {
        const bool hit = listening && was_ && down && !down_;
        was_ = listening;
        down_ = down;
        return hit;
    }

  private:
    bool was_{}, down_{true};
};

/// "Online only     O  Game only": what the switch stands on and what the key does. On SixM's own tab, which the switch does
/// not empty, the tab's name.
inline std::string hint(Mode m, bool controller, bool onlineTab = false) {
    return std::string("~y~") + (onlineTab ? "Online tab" : label(m)) + "~s~     " + (controller ? "Left stick press" : "O") + "  " + label(next(m));
}
/// Where the line stands on the big map, in parts of the screen. The game has its header above (to 0.085), the open list on
/// the left (to 0.28) and the money on the right (from 0.90, below 0.13). In the middle; beside the list if it is too wide
/// for that; smaller letters if it is too wide for the place beside the list.
inline constexpr float hintSize = .018f, headerEnds = .085f, listEnds = .28f, moneyTop = .13f;
struct HintBox { float x, y, w, h, size; };
inline HintBox hintBox(float textWidth) {  // the width at hintSize
    constexpr float left = listEnds + .01f, right = .98f, pad = .030f;
    HintBox b{0, .092f, textWidth + pad, .036f, hintSize};
    if (b.w > right - left) {
        b.size *= (right - left - pad) / textWidth;
        b.w = right - left;
    }
    b.x = std::max(left, .5f - b.w / 2);
    return b;
}
/// The switch gave up: said in the hint's place for noticeMs, then nothing.
inline constexpr std::uint64_t noticeMs = 6000;
inline std::string notice(Reason r, bool controller) {
    return std::string("Map: the Online switch is off, ") + text(r) + (r == Reason::pool ? std::string("     ") + (controller ? "Left stick press" : "O") + "  Try again" : std::string());
}

}  // namespace sixm::larp::map_filter
