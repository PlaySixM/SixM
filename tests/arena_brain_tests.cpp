// What a test player of SixM Arcade does by itself (client/arena_brain.hpp, --arena-bot).
#include "client/arena_brain.hpp"
#include <cstdio>
using namespace sixm;
using arena::Colour;
using arena::Kind;
using arena::State;
using arena::V3;
using client::ArenaBrain;
static int failed = 0;
static void check(bool ok, const char *what) { if (!ok) ++failed, std::fprintf(stderr, "failed: %s\n", what); }

struct Stage {
    arena::StageModel model;
    arena::wire::Pieces m;
    void add(int id, Kind kind, V3 at, Colour colour = Colour::base) {
        arena::Piece p;
        p.id = std::uint16_t(id), p.kind = kind, p.at = at, p.colour = colour;
        m.pieces.push_back(p);
    }
    void up() {
        m.arena = m.build = 1;
        model.add(m);
        model.built({1, 1, std::uint16_t(m.pieces.size()), true});
    }
    void set(int id, State state, std::int64_t from) {
        arena::wire::Change c{1};
        c.which.ids = {std::uint16_t(id)}, c.state = state, c.from = from;
        model.change(c);
    }
};
static bool on(const V3 &p, V3 plate, float half = 2.f) { return std::abs(p.x - plate.x) <= half + .3f && std::abs(p.y - plate.y) <= half + .3f; }
/// The first place it wants to go to within `ms`.
static std::optional<V3> goes(ArenaBrain &b, const Stage &s, ArenaBrain::View v, std::int64_t ms) {
    for (const auto end = v.ms + ms; v.ms < end; v.ms += 100)
        if (const auto d = b.think(s.model, v); d.go) return d.go;
    return std::nullopt;
}

int main() {
    for (std::uint32_t seed = 1; seed <= 40; ++seed) {
        {   // a plate that warns is left for one that does not, soon but not at once
            Stage s;
            for (int i = 0; i < 9; ++i) s.add(i + 1, Kind::tile, {float(i % 3) * 4, float(i / 3) * 4, 0});
            s.up(), s.set(5, State::warn, 1000), s.set(4, State::warn, 1000);
            s.model.advance(1000);
            ArenaBrain b(seed);
            const auto to = goes(b, s, {.ms = 1000, .feet = {4, 4, 0}}, 2500);
            check(to && !on(*to, {4, 4, 0}, 1.5f) && !on(*to, {0, 4, 0}, 1.5f), "off a plate that warns, onto a sound one");
        }
        {   // the colour called
            Stage s;
            const Colour c[]{Colour::cyan, Colour::lime, Colour::coral, Colour::cyan};
            for (int i = 0; i < 4; ++i) s.add(i + 1, Kind::tile, {float(i) * 4, 0, 0}, c[i]);
            s.up();
            ArenaBrain b(seed);
            b.called(Colour::coral, 1000);
            std::optional<V3> to;
            for (std::int64_t ms = 1000; ms < 4500; ms += 100)
                if (const auto d = b.think(s.model, {.ms = ms, .feet = {0, 0, 0}}); d.go) to = d.go;
            check(to && on(*to, {8, 0, 0}), "onto the colour that was called");
        }
        {   // a question: some answer, and there until the time is up
            Stage s;
            const Colour c[]{Colour::coral, Colour::amber, Colour::lime, Colour::cyan};
            for (int i = 0; i < 4; ++i) s.add(i + 1, Kind::tile, {i % 2 ? 2.75f : -2.75f, i < 2 ? 2.75f : -2.75f, 0}, c[i]);
            s.up();
            ArenaBrain b(seed);
            ArenaBrain::View v{.ms = 0, .feet = {-2.75f, 2.75f, 0}};
            b.asked({Colour::lime, Colour::cyan}, 0);
            for (; v.ms < 11000; v.ms += 100)
                if (const auto d = b.think(s.model, v); d.go) v.feet = {d.go->x, d.go->y, 0};
            check(v.feet.y < 0, "stands on one of the answers");
        }
        {   // a gap: over a small one with a jump, never into a wide one
            Stage s;
            s.add(1, Kind::tile, {0, 0, 0}), s.add(2, Kind::tile, {0, 5.5f, 0}), s.up();
            ArenaBrain b(seed);
            b.called(Colour::base, 0);
            for (ArenaBrain::View v{.ms = 0, .feet = {0, 1.8f, 0}}; v.ms < 9000; v.ms += 100)
                if (const auto d = b.think(s.model, v); d.go && d.go->y > 2.4f) check(d.leap, "a small gap is jumped");
            Stage w;
            w.add(1, Kind::tile, {0, 0, 0}), w.add(2, Kind::tile, {0, 12, 0}), w.up();
            for (ArenaBrain::View v{.ms = 0, .feet = {0, 1.8f, 0}}; v.ms < 9000; v.ms += 100)
                if (const auto d = b.think(w.model, v); d.go) check(d.go->y < 2.4f, "a wide gap is left alone");
        }
        {   // glass: always the next row, and the pane that held before
            Stage s;
            s.add(1, Kind::tile, {0, 0, 0});
            for (int k = 0; k < 3; ++k) s.add(10 + k * 2, Kind::glass, {-1.6f, 3.3f + float(k) * 3, 0}, k == 0 ? Colour::lime : Colour::base), s.add(11 + k * 2, Kind::glass, {1.6f, 3.3f + float(k) * 3, 0});
            s.up();
            ArenaBrain b(seed);
            const auto to = goes(b, s, {.ms = 1000, .feet = {0, 1.8f, 0}}, 3000);
            check(to && on(*to, {-1.6f, 3.3f, 0}, 1.f), "the pane that held for somebody else");
        }
        {   // weapons: at a foe in sight, not through a wall, not at one's own, and not every shot meets
            Stage s;
            s.add(1, Kind::slab, {0, 0, 0}), s.up();
            const auto shots = [&](Stage &at, bool foe) {
                ArenaBrain b(seed);
                int n = 0;
                for (ArenaBrain::View v{.ms = 0, .feet = {-3, 0, 0}, .armed = true, .others = {{7, {3, 0, 0}, foe}}}; v.ms < 30000; v.ms += 100) n += b.think(at.model, v).shoot == 7;
                return n;
            };
            ArenaBrain eyes(seed);
            bool looked = false, early = false;
            for (ArenaBrain::View v{.ms = 0, .feet = {-3, 0, 0}, .armed = true, .others = {{7, {3, 0, 0}, true}}}; v.ms < 5000; v.ms += 100) {
                const auto d = eyes.think(s.model, v);
                looked |= d.face == 7, early |= d.shoot && v.ms < 400;
            }
            check(looked && !early, "looks at a foe first, then shoots");
            const int n = shots(s, true);
            check(n >= 5 && n <= 28, "shoots now and then");
            check(shots(s, false) == 0, "never at one's own side");
            Stage w;
            w.add(1, Kind::slab, {0, 0, 0}), w.add(2, Kind::wall, {0, 0, arena::shapes[std::size_t(Kind::wall)].size.z}), w.up();
            auto &wall = w;
            const bool blocks = client::arenaWall(wall.model, {0, 0, 0}, 0);
            check(blocks && shots(wall, true) == 0, "not through a wall");
        }
        {   // shoves who is close, rams from a car
            Stage s;
            s.add(1, Kind::slab, {0, 0, 0}), s.up();
            ArenaBrain b(seed);
            ArenaBrain driver(seed);
            int shoves = 0, rams = 0;
            for (ArenaBrain::View v{.ms = 0, .feet = {0, 0, 0}, .shove = true, .others = {{7, {1, 0, 0}, true}}}; v.ms < 20000; v.ms += 100) shoves += b.think(s.model, v).shove == 7;
            for (ArenaBrain::View v{.ms = 0, .feet = {0, 0, 0}, .car = true, .others = {{7, {3, 0, 0}, true}}}; v.ms < 20000; v.ms += 100) rams += driver.think(s.model, v).ram == 7;
            check(shoves >= 4 && shoves <= 17, "shoves now and then");
            check(rams >= 2 && rams <= 9, "rams, then takes another run");
        }
    }
    std::puts(failed ? "arena brain: FAILED" : "arena brain: passed all");
    return failed != 0;
}
