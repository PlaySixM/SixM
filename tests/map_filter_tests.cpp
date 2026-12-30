// The big map's Online switch (adapters/larp/map_filter.hpp): which icons each choice hides, that exactly those come
// back, and the game's blip pool and map state read from a made-up memory. Pure, no game: map_filter_host.inl calls the
// same functions with the game's natives and memory.
#include "adapters/larp/map_filter.hpp"
#include <cmath>
#include <cstring>
#include <iostream>
#include <map>
#include <set>

using namespace sixm::larp::map_filter;
namespace ml = sixm::map_legend;

namespace {
int failures = 0;
void check(bool ok, const std::string &what) {
    if (!ok) {
        ++failures;
        std::cerr << "failed: " << what << "\n";
    }
}

/// The game: which blips carry the hidden modifier.
struct Host {
    std::multiset<int> on;
    int calls = 0, refuseAt = 0;
    bool hide(int h) {
        if (refuseAt && ++calls >= refuseAt) return false;
        on.insert(h);
        return true;
    }
    void show(int h) { on.erase(h); }
};
struct Memory {
    std::map<std::uint64_t, std::uint8_t> bytes;
    template <class T> void put(std::uint64_t at, T value) {
        std::uint8_t raw[sizeof(T)];
        std::memcpy(raw, &value, sizeof value);
        for (std::size_t i = 0; i < sizeof value; ++i) bytes[at + i] = raw[i];
    }
    void zero(std::uint64_t at, std::size_t n) { for (std::size_t i = 0; i < n; ++i) bytes[at + i] = 0; }
    bool read(std::uint64_t at, void *out, std::size_t n) const {
        for (std::size_t i = 0; i < n; ++i) {
            const auto b = bytes.find(at + i);
            if (b == bytes.end()) return false;  // as an access violation
            static_cast<std::uint8_t *>(out)[i] = b->second;
        }
        return true;
    }
};
constexpr std::uint64_t base = 0x140000000ull;
constexpr std::uint32_t store = 0x3DDBBB72u;  // some style of the game's own

void modesSuite() {
    check(next(Mode::all) == Mode::online && next(Mode::online) == Mode::game && next(Mode::game) == Mode::all, "the key: All, Online only, Game only");
    for (const auto part : {Mode::players, Mode::money, Mode::homes, Mode::activities}) check(next(part) == Mode::all, "from a part back to All");
    Mode m = Mode::all;
    std::set<Mode> seen;
    for (std::size_t i = 0; i < modeCount; ++i) { seen.insert(m); m = step(m, 1); }
    check(m == Mode::all && seen.size() == modeCount && step(Mode::all, -1) == Mode::activities, "F8 goes through every choice, both ways");
    check(modeOf(99) == Mode::all, "a value of another version is All");
    check(showsOwn(Mode::players, ml::style("player")) && !showsOwn(Mode::players, ml::style("dealer")), "Players: players");
    for (const auto *k : {"dealer", "supplier", "pawn", "yard", "robbery", "business", "business_sale", "mission", "mission_start"})
        check(showsOwn(Mode::money, ml::style(k)) && !showsOwn(Mode::homes, ml::style(k)) && !showsOwn(Mode::activities, ml::style(k)), std::string("Money: ") + k);
    for (const auto *k : {"home", "home_sale", "vehicle"}) check(showsOwn(Mode::homes, ml::style(k)) && !showsOwn(Mode::money, ml::style(k)), std::string("Homes: ") + k);
    for (const auto *k : {"race", "pool", "golf", "car_meet"}) check(showsOwn(Mode::activities, ml::style(k)) && !showsOwn(Mode::players, ml::style(k)), std::string("Activities: ") + k);
    for (const auto part : {Mode::online, Mode::players, Mode::money, Mode::homes, Mode::activities})
        for (const auto *k : {"objective", "race_finish", "courier", "taxi"}) check(showsOwn(part, ml::style(k)), std::string("where to go now is always shown: ") + k);
    for (const auto &k : ml::kinds) check(!showsOwn(Mode::game, k.style), "Game only: nothing of SixM's");
}
void setting() {
    for (std::size_t i = 0; i < modeCount; ++i) check(settingFrom(settingText(Mode(i))) == Mode(i), "saved and read back");
    check(settingFrom("") == Mode::all && settingFrom("show=pigeons\n") == Mode::all && settingFrom("\x00\xff nonsense") == Mode::all, "anything else is All");
    check(settingFrom("# mine\r\nshow=money\r\n") == Mode::money, "Windows line ends");
}
void wantedSuite() {
    const std::vector<Blip> own{{10, ml::style("dealer")}, {11, ml::style("player")}, {12, ml::style("objective")}};
    std::vector<Blip> game{{1, store}, {2, 0x3EA0A440u}, {3, 0x85C4987Bu}, {4, store}};
    game.insert(game.end(), own.begin(), own.end());
    check(wanted(Mode::all, game, own).empty(), "All hides nothing");
    check(wanted(Mode::online, game, own) == std::vector<int>({1, 4}), "Online only: the game's places go; you, your waypoint and SixM's stay");
    check(wanted(Mode::game, game, own) == std::vector<int>({10, 11, 12}), "Game only: exactly SixM's go");
    check(wanted(Mode::game, {}, own).size() == 3, "Game only needs nothing read from the game");
    check(wanted(Mode::players, game, own) == std::vector<int>({10, 1, 4}), "Players: the other parts and the game's go");
}
/// With the game's own Online tab chosen: whatever the switch stands on, none of SixM's icons is hidden, what was hidden
/// before comes back, and the map closes with nothing left hidden.
void tabSuite() {
    std::vector<Blip> own, game;
    int h = 0x100;
    for (const auto &k : ml::kinds) own.push_back({h += 0x100, k.style});
    game = own;
    for (int i = 0; i < 40; ++i) game.push_back({h += 0x100, store});
    game.back().hidden = true;  // the game's own doing
    for (std::size_t i = 0; i < modeCount; ++i) {
        const Mode m = Mode(i);
        Host host;
        Hidden hidden;
        const std::string name = modes[i].label;
        auto settle = [&](bool tab) {
            const auto want = wanted(effective(m, tab), game, own);
            while (hidden.converge(want, game, host, 7) == Hidden::Step::more) {}
        };
        auto ownHidden = [&] { return std::count_if(own.begin(), own.end(), [&](const Blip &b) { return host.on.count(b.handle) != 0; }); };
        settle(false);
        const auto elsewhere = host.on;
        settle(true);
        check(ownHidden() == 0, "Online tab, switch on " + name + ": every icon of SixM's shows");
        check(m == Mode::online ? host.on == elsewhere : host.on.empty(), "Online tab, switch on " + name + ": only Online only still hides the game's");
        settle(false);
        check(host.on == elsewhere, "another tab: " + name + " counts again");
        settle(true);
        hidden.restore(host);
        check(host.on.empty() && hidden.list().empty(), "map closed on the Online tab, switch on " + name + ": nothing stays hidden");
    }
    check(hint(Mode::game, false, true) == "~y~Online tab~s~     O  All" && hint(Mode::game, false) == "~y~Game only~s~     O  All", "the line on the map says so");
}
void restore() {
    const std::vector<Blip> own{{10, ml::style("dealer")}};
    const std::vector<Blip> game{{1, store}, {2, store, true}, {3, store}, own[0]};  // 2: hidden by the game itself
    Host host;
    host.on = {2};
    Hidden hidden;
    using S = Hidden::Step;
    check(hidden.converge(wanted(Mode::online, game, own), game, host, 200) == S::done && host.on == std::multiset<int>({1, 2, 3}), "the game's are hidden");
    auto again = game;
    again[0].hidden = again[2].hidden = true;  // as the next look reads them
    check(hidden.converge(wanted(Mode::online, again, own), again, host, 200) == S::done && host.on.size() == 3, "never twice");
    check(hidden.converge(wanted(Mode::game, again, own), again, host, 200) == S::done && host.on == std::multiset<int>({2, 10}), "another choice gives them back and hides SixM's");
    check(hidden.restore(host) == 1 && host.on == std::multiset<int>({2}) && hidden.list().empty(), "the map closes: only what the game hid stays hidden");
    check(hidden.restore(host) == 0, "nothing twice");
    // Many at once, over several frames; closing half way gives back what was done.
    std::vector<Blip> many;
    for (int i = 100; i < 600; ++i) many.push_back({i, store});
    const auto want = wanted(Mode::online, many, {});
    check(hidden.converge(want, many, host, 200) == S::more && hidden.list().size() == 200, "200 a frame");
    check(hidden.restore(host) == 200 && host.on == std::multiset<int>({2}), "closed half way");
    int frames = 1;
    while (hidden.converge(want, many, host, 200) == S::more && frames < 10) ++frames;
    check(frames <= 4 && hidden.list().size() == 500, "done after a few frames");
    hidden.restore(host);
    // A refusal half way: what was hidden, the refused one too, comes back.
    host.calls = 0;
    host.refuseAt = 5;
    check(hidden.converge(want, many, host, 200) == S::refused && hidden.list().size() == 5, "stops at the first refusal");
    hidden.restore(host);
    check(host.on == std::multiset<int>({2}), "and all of it is given back");
    // The modifier check the game side makes once.
    Blip before{1, store, false, 2, {7, 8}}, after{1, store, true, 2, {8, hiddenModifier}};
    check(lost(before, after) == std::vector<std::uint32_t>({7}), "a modifier the hidden one replaced is found");
    after = {1, store, true, 3, {7, 8, hiddenModifier}};
    check(lost(before, after).empty(), "none lost");
}
constexpr std::uint64_t manager = 0x200000, rows = 0x210000, app = 0x220000, table = 0x230000;
Memory withApp(std::uint8_t state) {
    Memory m;
    m.put<std::uint64_t>(base + appsRva, manager);
    m.zero(manager, 0x40);
    m.put<std::uint64_t>(manager + 0x20, rows);
    m.put<std::uint16_t>(manager + 0x28, 2);
    m.zero(rows, 32);
    m.put<std::uint32_t>(rows, 0x11111111u);
    m.put<std::uint32_t>(rows + 16, mapApp);
    m.put<std::uint64_t>(rows + 24, app);
    m.zero(app, 0x40);
    m.put<std::uint64_t>(app, table);
    m.put<std::uint64_t>(table + 0x28, base + mapAppStateRva);
    m.put<std::uint8_t>(app + 0x3A, state);
    return m;
}
void state() {
    auto m = withApp(2);
    check(mapState(m, base) == mapShown, "the map is shown");
    m = withApp(0);
    check(mapState(m, base) == 0, "the map is closed");
    m.put<std::uint32_t>(rows + 16, 0x22222222u);
    check(mapState(m, base) == -2, "no map app now: closed, not an error");
    m = withApp(2);
    m.put<std::uint64_t>(table + 0x28, base + 0x1234);
    check(mapState(m, base) == -1, "another class than expected: refused, never guessed");
    m = withApp(2);
    m.put<std::uint16_t>(manager + 0x28, 60000);
    check(mapState(m, base) == -1, "an impossible count is refused");
    Memory none;
    check(mapState(none, base) == -1, "unreadable is refused");
    none.put<std::uint64_t>(base + appsRva, 0);
    check(mapState(none, base) == -1, "not made yet is refused");
}
constexpr std::uint64_t poolAt = 0x300000, items = 0x310000, flags = 0x3F0000, lists = 0x400000;
constexpr std::uint32_t stride = 0x160;
struct Slot { bool used; std::uint8_t generation; std::uint32_t style; std::vector<std::uint32_t> modifiers; bool leaving = false; std::uint32_t wrong = 0; bool changing = false; };
Memory withPool(const std::vector<Slot> &slots) {
    Memory m;
    m.put<std::uint64_t>(base + poolRva, poolAt);
    m.zero(poolAt, 0x40);
    m.put<std::uint64_t>(poolAt, items);
    m.put<std::uint32_t>(poolAt + 8, stride);
    m.put<std::uint32_t>(poolAt + 0xC, std::uint32_t(slots.size()));
    m.put<std::uint64_t>(poolAt + 0x28, flags);
    m.put<std::uint32_t>(poolAt + 0x30, 0x00800000u);
    for (std::uint32_t i = 0; i < slots.size(); ++i) {
        const auto &s = slots[i];
        m.put<std::uint32_t>(flags + 4ull * i, std::uint32_t(s.generation) << 24 | (s.used ? 0x00800000u : 0));
        const auto at = items + std::uint64_t(stride) * i;
        m.zero(at, stride);
        m.put<std::uint32_t>(at + 0x88, s.style);
        m.put<std::uint32_t>(at + 0x140, (i << 8 | s.generation) + s.wrong);
        m.put<std::uint8_t>(at + 0x14A, s.leaving);
        m.put<std::uint8_t>(at + 0x14B, s.changing);  // 0 at rest, as read in the running game
        m.put<std::uint32_t>(at + 0x44, std::uint32_t(s.modifiers.size()));
        m.put<std::uint64_t>(at + 0x48, s.modifiers.empty() ? 0 : lists + 0x100ull * i);
        for (std::size_t n = 0; n < s.modifiers.size(); ++n) m.put<std::uint32_t>(lists + 0x100ull * i + 4 * n, s.modifiers[n]);
    }
    return m;
}
void pool() {
    std::vector<Slot> slots{{true, 3, store, {}}, {false, 9, store, {}}, {true, 255, store, {5, hiddenModifier}}, {true, 1, store, {}, true}};
    auto m = withPool(slots);
    std::vector<Blip> out;
    check(blips(m, base, out) == Pool::ok && out.size() == 2, "live blips only: a free slot and one on its way out are left out");
    check(out.size() == 2 && out[0].handle == 3 && !out[0].hidden && out[1].handle == (2 << 8 | 255) && out[1].hidden && out[1].modifiers == 2,
          "handles as the game makes them, and what it hid itself");
    check(agrees(out, {{3, store}}) && agrees(out, {}) && !agrees(out, {{77, store}}), "SixM's own blips must be among them");
    slots[0].wrong = 1;
    m = withPool(slots);
    check(blips(m, base, out) == Pool::unexpected && out.empty(), "items that do not carry their handle: refused");
    slots[0].wrong = 0;
    for (int i = 0; i < 40; ++i) slots.push_back({true, 1, store, {}});
    slots[10].wrong = 1;
    m = withPool(slots);
    check(blips(m, base, out) == Pool::ok && out.size() == 42 && std::count_if(out.begin(), out.end(), [](const Blip &b) { return b.busy; }) == 1,
          "one caught half made is only left as it is");
    m.put<std::uint32_t>(poolAt + 8, 0x20);
    check(blips(m, base, out) == Pool::unexpected, "another item size is refused");
    m = withPool(slots);
    m.put<std::uint32_t>(poolAt + 0xC, 1u << 30);
    check(blips(m, base, out) == Pool::unexpected, "an impossible capacity is refused");
    Memory none;
    check(blips(none, base, out) == Pool::unreadable, "unreadable is refused");
}
/// The game of 12-24: 3300 slots of 0x150 bytes, about 647 icons, 101 of them SixM's, every one at rest (+0x14B is
/// 0). The switch asked for 1 there, found no icon at all and turned itself off.
void livePool() {
    std::vector<Slot> slots;
    std::vector<Blip> own, out;
    const std::uint32_t dealer = ml::style("dealer");
    for (int i = 0; i < 700; ++i) {
        const bool used = i % 14 != 0, mine = used && i % 7 == 3;
        slots.push_back({used, std::uint8_t(1 + i % 120), mine ? dealer : store, {mine ? dealer : store}});
        if (mine) own.push_back({i << 8 | (1 + i % 120), dealer});
    }
    auto m = withPool(slots);
    Look l;
    check(blips(m, base, out, &l) == Pool::ok && out.size() == 650 && l.used == 650 && l.good == 650 && !l.changing, "icons at rest are read, all of them");
    check(agrees(out, own, &l) && l.ownFound == own.size() && own.size() == 100, "SixM's are among them");
    check(wanted(Mode::online, out, own).size() == 550, "Online only hides exactly the game's");
    // One bad slot of each sort does not end it, and nothing hidden comes back because of one.
    Host host;
    Hidden hidden;
    const auto all = wanted(Mode::online, out, own);
    while (hidden.converge(all, out, host, 200) == Hidden::Step::more) {}
    check(host.on.size() == 550, "hidden");
    auto odd = slots;
    odd[1].changing = true;                 // the game works on it
    odd[2].wrong = 5;                       // given out, not made yet
    odd[4].modifiers.assign(65, store);     // an impossible list
    m = withPool(odd);
    for (std::uint32_t i = 0; i < 0x14C; ++i) m.bytes.erase(items + std::uint64_t(stride) * 5 + i);  // the item cannot be read
    m.bytes.erase(lists + 0x100ull * 6);                                                               // nor this one's list
    check(blips(m, base, out, &l) == Pool::ok && l.good == 645 && l.changing == 1 && l.odd == 2 && l.unread == 2, "five odd slots: the rest is read");
    check(agrees(out, own, &l), "and SixM's are found");
    check(hidden.converge(wanted(Mode::online, out, own), out, host, 200) == Hidden::Step::done && host.on.size() == 550, "what is hidden stays hidden meanwhile");
    Host fresh;
    Hidden none;
    while (none.converge(wanted(Mode::online, out, own), out, fresh, 200) == Hidden::Step::more) {}
    check(fresh.on.size() == 545, "and an odd one is not touched before it is whole");
    // A slot given to another blip between the two readings of the words.
    struct Moving {
        Memory m;
        int reads = 0;
        bool read(std::uint64_t at, void *to, std::size_t n) {
            if (at == flags && ++reads == 2) m.put<std::uint32_t>(flags + 4ull * 8, 0x55800000u);
            return m.read(at, to, n);
        }
    } moving{withPool(slots)};
    check(blips(moving, base, out, &l) == Pool::ok && l.good == 649 && l.changing == 1, "a list that changes while it is read: that one waits");
    // A pool of another make: the log names the check and the numbers.
    for (auto &s : odd) s.wrong = 9;
    m = withPool(odd);
    check(blips(m, base, out, &l) == Pool::unexpected && out.empty() && explain(l).find("failed at the items' own handles: item size 352, capacity 700") == 0, "another layout is refused by name: " + explain(l));
    m = withPool(slots);
    check(blips(m, base, out, &l) == Pool::ok && !agrees(out, {{0x7FFF01, dealer}, {0x7FFE01, dealer}}, &l) &&
          explain(l).find("failed at SixM's own icons in it") == 0 && explain(l).find("0 of SixM's 2 found") != std::string::npos, "so are handles that are not SixM's");
    m.put<std::uint32_t>(poolAt + 0xC, 1u << 30);
    check(blips(m, base, out, &l) == Pool::unexpected && explain(l).find("failed at the capacity") == 0 && explain(l).find("1073741824") != std::string::npos, "and the capacity");
    // Only a pool that stays odd ends the switch, and the player is told.
    Patience p;
    for (int i = 1; i < Patience::looks; ++i) check(!p.out(false) && p.waiting(), "try again");
    check(!p.out(true) && !p.waiting(), "one good look starts it again");
    for (int i = 1; i < Patience::looks; ++i) check(!p.out(false), "again from the start");
    check(p.out(false), "two seconds in a row: given up");
    check(notice(Reason::pool, false) == "Map: the Online switch is off, the map's icons could not be read     O  Try again" &&
          notice(Reason::native, false).find("O  ") == std::string::npos, "the player is told, and what the key does");
}
void layout() {
    for (float w = .05f; w < 1.6f; w += .01f) {  // short lines, the long refusals, and narrow screens where everything is wider
        const auto b = hintBox(w);
        const std::string at = " (text " + std::to_string(w) + ")";
        check(b.y > headerEnds && b.y + b.h < moneyTop, "under the game's header, above the money" + at);
        check(b.x > listEnds && b.x + b.w < 1.f, "beside the open list, on the screen" + at);
        check(w * b.size / hintSize < b.w, "the words are inside" + at);
        check(b.size == hintSize || b.w > .68f, "smaller letters only when it takes all the place" + at);
    }
    const auto b = hintBox(.15f);
    check(std::abs(b.x + b.w / 2 - .5f) < 1e-5f && b.size == hintSize, "the usual line is in the middle");
}
void press() {
    Press p;
    check(!p.step(false, false) && !p.step(true, true) && !p.step(true, true), "held while the map opens: not a press");
    check(!p.step(true, false) && p.step(true, true) && !p.step(true, true), "one press, once");
    check(!p.step(false, false) && !p.step(false, true) && !p.step(true, true), "nothing while a menu or the chat has the keys");
    check(hint(Mode::online, false).find("     O  Game only") != std::string::npos && hint(Mode::online, true).find("     Left stick press  Game only") != std::string::npos, "the hint names the key in use");
    Status s;
    s.pid = 7;
    s.stamp = 1000;
    check(s.usable(7, 2000) && !s.usable(8, 2000) && !s.usable(7, 7000) && !s.usable(7, 500), "a status is this game's and fresh");
}
}  // namespace

int main(int argc, char **argv) {
    const std::string which = argc > 1 ? argv[1] : "";
    if (which.empty() || which == "modes") modesSuite();
    if (which.empty() || which == "setting") setting();
    if (which.empty() || which == "wanted") wantedSuite();
    if (which.empty() || which == "tab") tabSuite();
    if (which.empty() || which == "restore") restore();
    if (which.empty() || which == "state") state();
    if (which.empty() || which == "pool") pool();
    if (which.empty() || which == "live") livePool();
    if (which.empty() || which == "layout") layout();
    if (which.empty() || which == "press") press();
    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "map filter ok\n";
    return 0;
}
