// The game's minimap and compass while its pause menu is open (adapters/larp/menu_hud.hpp), without the game.
#include "adapters/larp/menu_hud.hpp"

#include <cstdio>
#include <cstring>
#include <map>
#include <utility>
#include <vector>

using namespace sixm::larp::menu_hud;

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAILED %s:%d %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

static constexpr std::uint64_t base = 0x7FF000000000, object = 0x900000000, table = 0x910000000;

/// The game: its memory, and its two functions as they are (a holder counts once; alone, a second one is not let in).
struct Game {
    std::map<std::uint64_t, std::uint8_t> bytes;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> held;  // holder, context
    std::uint32_t numbers{100};
    int takes{}, gives{};
    bool fault{};

    template <class T> void put(std::uint64_t at, const T &v) {
        std::uint8_t b[sizeof v];
        std::memcpy(b, &v, sizeof v);
        for (std::size_t i = 0; i < sizeof v; ++i) bytes[at + i] = b[i];
    }
    bool read(std::uint64_t at, void *out, std::size_t n) const {
        for (std::size_t i = 0; i < n; ++i) {
            const auto it = bytes.find(at + i);
            if (it == bytes.end()) return false;
            static_cast<std::uint8_t *>(out)[i] = it->second;
        }
        return true;
    }
    void count() {
        std::uint32_t n = 0;
        for (const auto &h : held) n += h.second == context;
        put(table + 8 + 4, n);
    }
    std::uint32_t holders() const { std::uint32_t n{}; read(table + 8 + 4, &n, 4); return n; }
    bool take(std::uint64_t f, std::uint32_t *holder, std::uint32_t c) {
        ++takes;
        CHECK(f == base + takeRva && c == context);
        if (fault) return false;
        if (*holder == newHolder) *holder = ++numbers;
        for (const auto &h : held) if (h.second == c) return true;
        held.push_back({*holder, c});
        count();
        return true;
    }
    bool give(std::uint64_t f, std::uint32_t *holder) {
        ++gives;
        CHECK(f == base + giveRva);
        if (fault) return false;
        std::erase_if(held, [&](const auto &h) { return h.first == *holder; });
        *holder = 0xFFFFFFFE;
        count();
        return true;
    }
    Game() {
        put(base + takeRva, takeCode);
        put(base + giveRva, giveCode);
        put(base + contextsRva, object);
        put(object + 8, table);
        put(object + 0x10, std::uint16_t(3));
        const std::uint32_t entries[6]{0x05DB1DD0, 1, context, 0, 0xFFFF0000, 2};
        put(table, entries);
    }
};

int main() {
    {   // The menu opens and closes: one call each, however many frames, and nothing stays.
        Game g; Hold h;
        CHECK(h.step(g, g, base, false) == Change::none && g.takes + g.gives == 0);
        CHECK(h.step(g, g, base, true) == Change::hidden && h.held() && g.holders() == 1);
        for (int i = 0; i < 600; ++i) CHECK(h.step(g, g, base, true) == Change::none);
        CHECK(g.takes == 1 && g.gives == 0);
        CHECK(h.step(g, g, base, false) == Change::back && !h.held() && g.holders() == 0 && g.held.empty());
        for (int i = 0; i < 600; ++i) CHECK(h.step(g, g, base, false) == Change::none);
        CHECK(g.takes == 1 && g.gives == 1);
        CHECK(h.step(g, g, base, true) == Change::hidden && h.step(g, g, base, false) == Change::back && g.held.empty());  // and again
    }
    {   // The module goes while the menu is open; registered again, it works again.
        Game g; Hold h;
        h.step(g, g, base, true);
        CHECK(h.release(g, base) == Change::back && g.holders() == 0 && g.held.empty());
        CHECK(h.release(g, base) == Change::none && g.gives == 1);
        CHECK(h.step(g, g, base, true) == Change::hidden && g.holders() == 1);
    }
    {   // Somebody else holds it: theirs is never touched, and once they are gone SixM's own counts.
        Game g; Hold h;
        g.held.push_back({7, context}); g.count();
        CHECK(h.step(g, g, base, true) == Change::hidden && g.holders() == 1 && g.held[0].first == 7);
        g.held.clear(); g.count();
        CHECK(h.step(g, g, base, true) == Change::none && g.holders() == 1 && g.held[0].first != 7);
        g.held.push_back({7, context}); g.count();
        CHECK(h.step(g, g, base, false) == Change::back && g.holders() == 1 && g.held[0].first == 7);
    }
    {   // Not the known game: said once, nothing called.
        for (int what = 0; what < 5; ++what) {
            Game g; Hold h;
            if (what == 0) g.put(base + takeRva + 40, std::uint8_t(0xCC));
            if (what == 1) g.put(base + giveRva + 5, std::uint8_t(0xCC));
            if (what == 2) g.put(table + 8, std::uint32_t(1));               // the context is not in the table
            if (what == 3) g.put(object + 0x10, std::uint16_t(40000));       // no such table
            if (what == 4) g.put(object + 8, std::uint64_t(0x1234));         // not readable
            CHECK(h.step(g, g, base, true) == Change::unknown && h.off());
            CHECK(h.step(g, g, base, true) == Change::none && h.step(g, g, base, false) == Change::none);
            CHECK(g.takes + g.gives == 0);
        }
    }
    {   // The table is not made yet: waits. No image: nothing.
        Game g; Hold h;
        g.put(base + contextsRva, std::uint64_t(0));
        CHECK(h.step(g, g, base, true) == Change::none && !h.off());
        CHECK(h.step(g, g, 0, true) == Change::none);
        g.put(base + contextsRva, object);
        CHECK(h.step(g, g, base, true) == Change::hidden);
    }
    {   // A call that does not return ends it.
        Game g; Hold h;
        g.fault = true;
        CHECK(h.step(g, g, base, true) == Change::failed && h.off() && !h.held());
        CHECK(h.step(g, g, base, true) == Change::none && g.takes == 1);
        Game k; Hold b;
        b.step(k, k, base, true);
        k.fault = true;
        CHECK(b.step(k, k, base, false) == Change::failed && b.step(k, k, base, true) == Change::none && k.takes == 1);
    }
    std::printf("menu-hud %s\n", failures ? "FAILED" : "passed");
    return failures ? 1 : 0;
}
