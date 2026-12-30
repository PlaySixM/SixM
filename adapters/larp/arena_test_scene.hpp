#pragma once
// SixM Arcade: a small arena without a server, to look at the riskiest things first (arena_host.inl: only with the file
// sixm-arena-test.flag next to the module; its first word names the scene). It says what a server would say, through the
// same messages. Pure (tests/arena_game_tests.cpp). Its arena clock stands at 0 until the player stands on the stage.
#include "../../shared/arena_wire.hpp"
#include <algorithm>
#include <string_view>
#include <vector>

namespace sixm::larp {

struct ArenaScene {
    struct Step { std::int64_t at{}; arena::wire::Message say; };
    std::vector<Step> steps;
};
/// `frame`: where it stands. stage: a floor at a height, one plate falls. show: every kind, colour, motion and mark, the
/// HUD, a shove. Both hold the player until the stage stands, as a server does.
inline ArenaScene arenaTestScene(std::string_view word, const arena::Frame &frame) {
    using namespace arena;
    namespace w = arena::wire;
    constexpr std::uint32_t id = 0xFFFFFFF0u;
    ArenaScene s;
    const auto say = [&](std::int64_t at, w::Message m) { s.steps.push_back({at, std::move(m)}); };
    std::vector<Piece> pieces;
    const auto piece = [&](Kind k, V3 at, Colour c = Colour::base) -> Piece & {
        Piece p;
        p.id = std::uint16_t(pieces.size() + 1), p.kind = k, p.at = at, p.colour = c;
        return pieces.emplace_back(p);
    };
    const auto one = [](std::initializer_list<int> list) {
        w::Which which;
        for (const int i : list) which.ids.push_back(std::uint16_t(i));
        return which;
    };
    const bool show = word == "show";
    w::Stage stage;
    stage.arena = id, stage.frame = frame, stage.killZ = -25;
    say(0, stage);
    for (int y = -2; y <= 2; ++y)
        for (int x = -2; x <= 2; ++x) piece(Kind::tile, {4.f * float(x), 4.f * float(y), 0}, show ? Colour((x + 2 + 5 * (y + 2)) % int(Colour::count)) : Colour::base);
    if (show) {
        piece(Kind::slab, {-16, 0, 0});                                 // 26
        piece(Kind::floor, {0, 18, 0});                                 // 27
        piece(Kind::ramp, {12, 0, 0}).pitch = 15;                       // 28
        piece(Kind::wall, {-6, 11, 4});                                 // 29: comes along the floor
        piece(Kind::beam, {1.5f, 19, .9f}, Colour::coral);              // 30: sweeps over it
        piece(Kind::pillar, {7, 25, 6}), piece(Kind::block, {-7, 25, 2}, Colour::cyan);  // 31, 32
        for (int i = 0; i < 4; ++i) piece(Kind::glass, {11.2f + 2.1f * float(i), -8, 0}, i % 2 ? Colour::white : Colour::cyan);  // 33..36
        piece(Kind::tile, {-12, -8, 0}, Colour::lime);                  // 37: a ferry
        piece(Kind::slab, {0, -14.2f, 0});                              // 38: leans
    }
    for (std::size_t i = 0; i < pieces.size(); i += 20)
        say(0, w::Pieces{id, 1, {pieces.begin() + std::ptrdiff_t(i), pieces.begin() + std::ptrdiff_t(std::min(pieces.size(), i + 20))}});
    say(0, w::Built{id, 1, std::uint16_t(pieces.size()), true});
    w::Place place;
    place.arena = id, place.serial = 1, place.enter = true, place.frozenUntil = 0;
    say(0, place);
    // From here on the scene waits for the player to stand there (arena_host.inl counts from that moment).
    w::Hud hud;
    hud.arena = id;
    hud.goal.set({"Test stage", show ? "Every kind, colour and mark" : "The amber plate ahead falls", -1});
    hud.keys.set({{w::Key::action, "Shove"}, {w::Key::alt, "Alt"}});
    say(500, hud);
    // Plate 18 is the one ahead of the middle (row 4, column 3).
    say(4000, w::Change{id, one({18}), State::warn, std::nullopt, 6000});
    say(4000, w::Change{id, one({18}), State::fall, std::nullopt, 9000});
    say(4000, w::Change{id, one({12}), State::crack, std::nullopt, 6000});
    say(16000, w::Change{id, one({12, 18}), State::normal, std::nullopt, 17000});
    if (show) {
        arena::Motion slide{arena::Motion::Type::slide};
        slide.by = {-12, 0, 0}, slide.from = 5000, slide.periodMs = 10000;
        say(1000, w::Move{id, one({37}), slide});
        slide.by = {0, 14, 0}, slide.periodMs = 7000;
        say(1000, w::Move{id, one({29}), slide});
        arena::Motion spin{arena::Motion::Type::spin};
        spin.rate = 60, spin.from = 5000;
        say(1000, w::Move{id, one({30}), spin});
        arena::Motion tilt{arena::Motion::Type::tilt};
        tilt.periodMs = 4000;
        for (int i = 0; i < 12; ++i) {  // to and fro for a minute
            tilt.by = {i % 2 ? -10.f : 10.f, i % 4 < 2 ? 6.f : -6.f, 0}, tilt.from = 5000 + 4000 * i;
            say(1000 + 4000 * i, w::Move{id, one({38}), tilt});
        }
        std::vector<Mark> marks;
        const auto mark = [&](MarkKind k, V3 at, Colour c, float heading, V3 to = {}) {
            Mark m;
            m.id = std::uint16_t(marks.size() + 1), m.kind = k, m.at = at, m.to = to, m.heading = heading, m.colour = c;
            marks.push_back(m);
        };
        mark(MarkKind::gate, {0, 11, 0}, Colour::amber, 0), mark(MarkKind::ring, {-16, 0, 0}, Colour::cyan, 0), mark(MarkKind::beacon, {0, 25, 0}, Colour::violet, 0);
        mark(MarkKind::arrow, {0, 6, 0}, Colour::lime, 0), mark(MarkKind::wall, {-8, 26, 0}, Colour::coral, 0, {8, 26, 0});
        say(1000, w::Marks{id, marks});
        w::Hud more;
        more.arena = id;
        more.top.set({{"Round", "1 / 3"}, {"Still up", "4 / 8"}}), more.clock.set({65000, 10}), more.count.set({5000, 3});
        more.board.set({"Test", {{1, "Marisol", "12 points", Colour::coral, false, false}, {2, "You", "9 points", Colour::cyan, true, false}, {3, "Tommy", "out", Colour::amber, false, true}}});
        say(1500, more);
        w::Hud banner;
        banner.arena = id;
        banner.banner.set({"Cyan", "Stand on the wave", Colour::cyan, w::Tone::info, 3000}), banner.toast.set({"Marisol fell", w::Tone::bad});
        say(9000, banner);
        say(20000, w::Push{id, 1, 0, 0, {0, -4, 3}, 900});  // entity 0: this player
        say(30000, w::Freeze{id, true}), say(33000, w::Freeze{id, false});
    }
    std::stable_sort(s.steps.begin(), s.steps.end(), [](const ArenaScene::Step &a, const ArenaScene::Step &b) { return a.at < b.at; });
    return s;
}

}  // namespace sixm::larp
