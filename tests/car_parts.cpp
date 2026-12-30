// The crash guard for car parts changed while nobody sees the car (adapters/larp/car_parts.hpp) against a small copy of
// the game's own rules, as read in build 1.0.2.1: a removed part's record is freed a few updates later whether the car was
// drawn or not; the drawn parts are only brought up to date at the next draw, by slot and item. No game is involved.
#include "adapters/larp/car_parts.hpp"
#include <array>
#include <functional>
#include <map>
#include <random>
#include <set>
#include <stdexcept>
#include <vector>

namespace {
namespace cp = sixm::larp::car_parts;
void check(bool condition, const char *description) {
    if (!condition) throw std::runtime_error(description);
}
constexpr uint64_t image = 0x140000000ull;

struct Ram {
    std::map<uint64_t, std::array<uint8_t, 4096>> pages;
    std::map<uint64_t, uint64_t> handles;  // reference -> entity
    bool readOnly{};
    int writes{};
    bool copy(uint64_t from, void *to, size_t n) const {
        for (size_t i = 0; i < n; ++i) {
            const auto p = pages.find((from + i) >> 12);
            if (p == pages.end()) return false;
            static_cast<uint8_t *>(to)[i] = p->second[(from + i) & 4095];
        }
        return true;
    }
    template <class T> void put(uint64_t at, T value) {
        const auto *b = reinterpret_cast<const uint8_t *>(&value);
        for (size_t i = 0; i < sizeof value; ++i) pages[(at + i) >> 12][(at + i) & 4095] = b[i];
    }
    template <class T> T get(uint64_t at) const {
        T v{};
        check(copy(at, &v, sizeof v), "the stand-in reads its own memory");
        return v;
    }
};
struct Memory {
    Ram *ram{};
    bool read(uint64_t from, void *to, size_t n) const { return ram->copy(from, to, n); }
    bool resolve(uint64_t a, uint64_t, uint64_t &entity) const {
        const auto it = ram->handles.find(a);
        entity = it == ram->handles.end() ? 0 : it->second;
        return true;
    }
    bool swap16(uint64_t at, uint16_t was, uint16_t to) const {
        if (ram->readOnly) return false;
        if (ram->get<uint16_t>(at) == was) ram->put(at, to), ++ram->writes;
        return true;
    }
};

struct Game {
    Ram ram;
    uint64_t next = 0x900000000ull;
    uint32_t frame = 100;
    std::set<uint64_t> live;  // records not freed
    struct Removed { uint64_t car, entry; int left; };
    std::vector<Removed> removed;
    bool crashed{};
    int rebuilds{};
    uint64_t make(size_t n) {
        const auto at = next;
        next += (n + 63) & ~63ull;
        for (uint64_t p = at >> 12; p <= (at + n) >> 12; ++p) ram.pages[p];
        return at;
    }
    Game() {
        ram.put<uint32_t>(image + 0x3C, 0x100);
        ram.put<uint32_t>(image + 0x108, cp::gameBuild);
        ram.put<uint32_t>(image + 0x100 + 0x18 + 0x38, cp::imageSize);
        for (const auto &r : cp::routines)
            for (size_t i = 0; i < r.size; ++i) ram.put<uint8_t>(image + r.rva + i, r.is[i]);
        ram.put<uint32_t>(image + cp::drawFrameRva, frame);
    }
    struct Car { uint64_t ref, entity, draw, table; };
    Car car(std::vector<uint32_t> items) {
        Car c{make(8), make(0x400), make(0xC00), make(0x100)};
        ram.handles[c.ref] = c.entity;
        ram.put<uint64_t>(c.entity, image + cp::vehicleVt);
        ram.put<uint8_t>(c.entity + cp::kindOffset, cp::vehicleKind);
        ram.put<uint64_t>(c.entity + cp::drawOffset, c.draw);
        ram.put<uint64_t>(c.draw, image + cp::drawVt);
        ram.put<uint64_t>(c.draw + cp::ownerOffset, c.entity);
        ram.put<uint64_t>(c.draw + cp::tableOffset, c.table);
        ram.put<uint64_t>(c.draw + cp::groupsOffset + 4, make(8 * 64));
        ram.put<uint64_t>(c.table + 0x10, make(8 * 256));
        ram.put<uint16_t>(c.draw + cp::stateOffset, 8);
        for (uint32_t i = 0; i < items.size(); ++i) fit(c, i + 1, items[i]);
        draw(c);
        return c;
    }
    uint32_t count(const Car &c) const { return ram.get<uint32_t>(c.table + 0x0C); }
    uint64_t entry(const Car &c, uint32_t i) const { return ram.get<uint64_t>(ram.get<uint64_t>(c.table + 0x10) + 8ull * i); }
    void notice(const Car &c, uint16_t bit, uint8_t pending) {
        const auto state = ram.get<uint16_t>(c.draw + cp::stateOffset);
        if (state & cp::built) ram.put<uint16_t>(c.draw + cp::stateOffset, state | bit);
        else ram.put<uint8_t>(c.draw + cp::pendingOffset, ram.get<uint8_t>(c.draw + cp::pendingOffset) | pending);
    }
    void fit(const Car &c, uint32_t slot, uint32_t item) {
        const auto e = make(0xA0), record = make(0x40);
        live.insert(record);
        ram.put<uint64_t>(e, record);
        ram.put<uint32_t>(e + 0x80, slot);
        ram.put<uint32_t>(e + 0x84, item);
        const auto n = count(c);
        check(n < 256, "the stand-in's table is big enough");
        ram.put<uint64_t>(ram.get<uint64_t>(c.table + 0x10) + 8ull * n, e);
        ram.put<uint32_t>(c.table + 0x0C, n + 1);
        notice(c, 0x40, 1);
    }
    void remove(const Car &c, uint32_t item) {
        for (uint32_t i = 0; i < count(c); ++i) {
            const auto e = entry(c, i);
            if (ram.get<uint32_t>(e + 0x84) != item || (ram.get<uint8_t>(e + 0x98) & 4)) continue;
            ram.put<uint8_t>(e + 0x98, 4);
            removed.push_back({c.table, e, 7});
            notice(c, cp::dropAsked, cp::dropPending);
        }
    }
    /// The parts' clean-up, once a frame: it never asks whether the car was drawn.
    void cleanUp() {
        for (size_t k = 0; k < removed.size();) {
            auto &r = removed[k];
            if (--r.left) { ++k; continue; }
            const auto entries = ram.get<uint64_t>(r.car + 0x10);
            const auto n = ram.get<uint32_t>(r.car + 0x0C);
            uint32_t to = 0;
            for (uint32_t i = 0; i < n; ++i) {
                const auto e = ram.get<uint64_t>(entries + 8ull * i);
                if (e != r.entry) ram.put<uint64_t>(entries + 8ull * to++, e);
            }
            ram.put<uint32_t>(r.car + 0x0C, to);
            live.erase(ram.get<uint64_t>(r.entry));
            removed.erase(removed.begin() + k);
        }
    }
    void addGroup(const Car &c, uint64_t e) {
        const auto g = make(0x40), item = make(0x80);
        ram.put<uint32_t>(g + 0x14, 1);
        ram.put<uint64_t>(g + 0x18, item);
        ram.put<uint32_t>(item + 0x48, ram.get<uint32_t>(e + 0x80));
        ram.put<uint32_t>(item + 0x4C, ram.get<uint32_t>(e + 0x84));
        ram.put<uint64_t>(item + 0x70, ram.get<uint64_t>(e) + 8);
        const auto n = ram.get<uint32_t>(c.draw + cp::groupsOffset);
        check(n < 64, "the stand-in's draw data is big enough");
        ram.put<uint64_t>(ram.get<uint64_t>(c.draw + cp::groupsOffset + 4) + 8ull * n, g);
        ram.put<uint32_t>(c.draw + cp::groupsOffset, n + 1);
    }
    std::vector<uint64_t> groups(const Car &c) const {
        std::vector<uint64_t> out;
        for (uint32_t i = 0; i < ram.get<uint32_t>(c.draw + cp::groupsOffset); ++i)
            out.push_back(ram.get<uint64_t>(ram.get<uint64_t>(c.draw + cp::groupsOffset + 4) + 8ull * i));
        return out;
    }
    /// The first live part with these ids, as 0x38A4150 looks for it (a removed one found first counts as gone).
    bool wears(const Car &c, uint32_t slot, uint32_t item) const {
        for (uint32_t i = 0; i < count(c); ++i) {
            const auto e = entry(c, i);
            if (ram.get<uint32_t>(e + 0x80) == slot && ram.get<uint32_t>(e + 0x84) == item) return !(ram.get<uint8_t>(e + 0x98) & 4);
        }
        return false;
    }
    void draw(const Car &c) {
        auto state = ram.get<uint16_t>(c.draw + cp::stateOffset);
        if (state & 8) {
            ++rebuilds;
            ram.put<uint32_t>(c.draw + cp::groupsOffset, 0);
            for (uint32_t i = 0; i < count(c); ++i)
                if (!(ram.get<uint8_t>(entry(c, i) + 0x98) & 4)) addGroup(c, entry(c, i));
            state = uint16_t((state & ~cp::built) ^ 0x18);
        }
        if (state & cp::dropAsked) {
            const auto old = groups(c);
            ram.put<uint32_t>(c.draw + cp::groupsOffset, 0);
            for (const auto g : old) {
                const auto item = ram.get<uint64_t>(g + 0x18);
                if (!wears(c, ram.get<uint32_t>(item + 0x48), ram.get<uint32_t>(item + 0x4C))) continue;
                const auto n = ram.get<uint32_t>(c.draw + cp::groupsOffset);
                ram.put<uint64_t>(ram.get<uint64_t>(c.draw + cp::groupsOffset + 4) + 8ull * n, g);
                ram.put<uint32_t>(c.draw + cp::groupsOffset, n + 1);
            }
            state = uint16_t(state & ~cp::dropAsked);
        }
        if (state & 0x40) {
            for (uint32_t i = 0; i < count(c); ++i) {
                const auto e = entry(c, i);
                if (ram.get<uint8_t>(e + 0x98) & 4) continue;
                bool there = false;
                for (const auto g : groups(c)) {
                    const auto item = ram.get<uint64_t>(g + 0x18);
                    there = there || (ram.get<uint32_t>(item + 0x48) == ram.get<uint32_t>(e + 0x80) && ram.get<uint32_t>(item + 0x4C) == ram.get<uint32_t>(e + 0x84));
                }
                if (!there) addGroup(c, e);
            }
            state = uint16_t(state & ~0x40);
        }
        ram.put<uint16_t>(c.draw + cp::stateOffset, state);
        for (const auto g : groups(c))  // 0x11622F: every drawn part's record is read
            if (!live.count(ram.get<uint64_t>(ram.get<uint64_t>(g + 0x18) + 0x70) - 8)) crashed = true;
        ram.put<uint32_t>(c.draw + cp::drawnOffset, frame);
    }
    void step(const std::vector<Car> &seen) {
        cleanUp();
        for (const auto &c : seen) draw(c);
        ram.put<uint32_t>(image + cp::drawFrameRva, ++frame);
    }
};
struct Told { int rebuilt{}, saved{}; };
using Guard = cp::Guard<Memory>;
void look(Guard &g, const std::vector<Game::Car> &cars, Told &told) {
    g.frame(image);
    for (const auto &c : cars)
        g.car(c.ref, 0, [&](cp::Case what, const cp::Found &f) {
            if (what == cp::Case::rebuilt) ++told.rebuilt;
            else ++told.saved, check(f.stale > 0 && f.stale <= f.of, "a saved car names its freed parts");
        });
}

/// The crash of 12-20 and 12-25: a preset takes item 11 off a car out of view, the look puts it back a second later.
bool presetWhileHidden(bool guarded, Told &told, Game &game) {
    const auto car = game.car({11, 12, 13});
    Guard guard(Memory{&game.ram});
    auto tick = [&](bool seen) {
        if (guarded) look(guard, {car}, told);
        game.step(seen ? std::vector{car} : std::vector<Game::Car>{});
    };
    for (int i = 0; i < 5; ++i) tick(true);
    for (int i = 0; i < 20; ++i) tick(false);
    game.remove(car, 11), game.fit(car, 1, 99);
    for (int i = 0; i < 60; ++i) tick(false);
    game.remove(car, 99), game.fit(car, 1, 11);
    for (int i = 0; i < 160; ++i) tick(false);
    tick(true);
    for (int i = 0; i < 5; ++i) tick(true);
    if (!game.crashed) check(game.groups(car).size() == 3, "the car is drawn with all its parts");
    return !game.crashed;
}

void crash() {
    Told none, told;
    Game old, fixed;
    check(!presetWhileHidden(false, none, old), "without the guard the stand-in crashes as the game did");
    check(presetWhileHidden(true, told, fixed), "with the guard it does not");
    check(told.rebuilt == 1 && told.saved == 1, "one rebuild, and one line that it would have crashed");
    check(fixed.ram.writes == 1, "one write in all");
}
void drawnCarsAreLeftAlone() {
    Game game;
    Told told;
    const auto car = game.car({11, 12, 13});
    Guard guard(Memory{&game.ram});
    const int before = game.rebuilds;
    for (int i = 0; i < 200; ++i) {
        if (i % 9 == 0) game.remove(car, 11), game.fit(car, 1, 11);  // the same item off and on in one tick
        look(guard, {car}, told);
        game.step({car});
    }
    check(!game.crashed && !told.rebuilt && !game.ram.writes && game.rebuilds == before, "a car that is drawn is never written to");
    // Out of view without a change of parts: nothing to do either.
    for (int i = 0; i < 200; ++i) look(guard, {car}, told), game.step({});
    check(!game.ram.writes, "a car out of view keeps its draw data when no part came off");
}
void drawingStops() {
    // No draw at all: the frame number stands still, so the last drawn car looks drawn for ever.
    Game game;
    Told told;
    const auto car = game.car({11, 12});
    Guard guard(Memory{&game.ram});
    for (int i = 0; i < 3; ++i) look(guard, {car}, told), game.step({car});
    game.remove(car, 11), game.fit(car, 1, 11);
    for (int i = 0; i < 30; ++i) look(guard, {car}, told), game.cleanUp();
    look(guard, {car}, told);
    game.step({car});
    check(!game.crashed && told.rebuilt == 1, "a stopped picture counts as not drawn");
}
void onlyRealCars() {
    auto untouched = [](const char *why, const std::function<void(Game &, const Game::Car &)> &spoil) {
        Game game;
        Told told;
        const auto car = game.car({11, 12});
        game.remove(car, 11);
        for (int i = 0; i < 5; ++i) game.step({});
        spoil(game, car);
        Guard guard(Memory{&game.ram});
        for (int i = 0; i < 5; ++i) look(guard, {car}, told), game.step({});
        check(!game.ram.writes && !told.rebuilt, why);
    };
    untouched("a reference of nothing", [](Game &g, const Game::Car &c) { g.ram.handles.clear(); (void)c; });
    untouched("another class", [](Game &g, const Game::Car &c) { g.ram.put<uint64_t>(c.entity, image + 0x6510000); });
    untouched("another kind", [](Game &g, const Game::Car &c) { g.ram.put<uint8_t>(c.entity + cp::kindOffset, 4); });
    untouched("no draw data", [](Game &g, const Game::Car &c) { g.ram.put<uint64_t>(c.entity + cp::drawOffset, 0); });
    untouched("draw data that can't be read", [](Game &g, const Game::Car &c) { g.ram.put<uint64_t>(c.entity + cp::drawOffset, 0x50); });
    untouched("another draw class", [](Game &g, const Game::Car &c) { g.ram.put<uint64_t>(c.draw, image + 0x646D530); });
    untouched("another car's draw data", [](Game &g, const Game::Car &c) { g.ram.put<uint64_t>(c.draw + cp::ownerOffset, c.entity + 0x3A0); });
    untouched("not built yet", [](Game &g, const Game::Car &c) { g.ram.put<uint16_t>(c.draw + cp::stateOffset, 1); });
    untouched("a rebuild already asked for", [](Game &g, const Game::Car &c) { g.ram.put<uint16_t>(c.draw + cp::stateOffset, 8 | 0x20); });
    Game game;
    Told told;
    const auto car = game.car({11});
    game.remove(car, 11);
    game.step({}), game.step({}), game.step({});
    game.ram.readOnly = true;
    Guard guard(Memory{&game.ram});
    look(guard, {car}, told);
    check(guard.off() && !told.rebuilt, "a write that faults turns the guard off");
}
void gate() {
    Game game;
    const Memory m{&game.ram};
    check(!cp::gate(m, image), "the right build opens the gate");
    check(cp::gate(m, 0) && cp::gate(m, image + 0x100000), "no image");
    for (const auto &r : cp::routines) {
        const auto was = game.ram.get<uint8_t>(image + r.rva + r.size - 1);
        game.ram.put<uint8_t>(image + r.rva + r.size - 1, uint8_t(was ^ 1));
        check(cp::gate(m, image) != nullptr, "one changed byte keeps the guard off");
        game.ram.put<uint8_t>(image + r.rva + r.size - 1, was);
    }
    game.ram.put<uint32_t>(image + 0x108, cp::gameBuild + 1);
    check(cp::gate(m, image) != nullptr, "another build keeps the guard off");
}
/// Dense traffic: cars come in and out of view, their looks change at any moment, and the picture stops now and then.
bool traffic(unsigned seed, bool guarded) {
    Game game;
    Told told;
    std::mt19937 random(seed);
    auto roll = [&](unsigned n) { return unsigned(random() % n); };
    std::vector<Game::Car> cars;
    std::vector<std::array<uint32_t, 4>> on;
    std::vector<bool> seen;
    for (int i = 0; i < 12; ++i) cars.push_back(game.car({10, 20, 30, 40})), on.push_back({10, 20, 30, 40}), seen.push_back(true);
    Guard guard(Memory{&game.ram});
    int unfocused = 0;
    for (int t = 0; t < 700 && !game.crashed; ++t) {
        for (size_t i = 0; i < cars.size(); ++i) {
            if (!roll(40)) seen[i] = !seen[i];
            if (roll(25)) continue;
            const auto slot = roll(4);
            const auto item = (slot + 1) * 10 + roll(2);  // two items a slot: the same one comes back often
            game.remove(cars[i], on[i][slot]), game.fit(cars[i], slot + 1, item);
            on[i][slot] = item;
        }
        if (!unfocused && !roll(150)) unfocused = 30;
        if (guarded) look(guard, cars, told);
        std::vector<Game::Car> drawn;
        for (size_t i = 0; i < cars.size(); ++i)
            if (seen[i] && !unfocused) drawn.push_back(cars[i]);
        if (unfocused) --unfocused;
        game.step(drawn);
    }
    return !game.crashed;
}
void manyCars() {
    unsigned crashed = 0;
    for (unsigned seed = 1; seed <= 6; ++seed) {
        crashed += !traffic(seed, false);
        check(traffic(seed, true), "dense traffic with the guard never crashes");
    }
    check(crashed == 6, "and always does without it");
}
}  // namespace

void carPartsTest() {
    gate();
    crash();
    drawnCarsAreLeftAlone();
    drawingStops();
    onlyRealCars();
    manyCars();
}
