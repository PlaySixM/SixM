// What the server and a game say about an arena (shared/arena_wire.hpp): every message there and back, what does not hold
// is refused whole, and the stage both sides keep (shared/arena_stage.hpp) is the same on both.
#include "shared/arena_stage.hpp"
#include <cstdio>
#include <random>
using namespace sixm::arena;
namespace w = sixm::arena::wire;
static int failed = 0;
static void check(bool ok, const char *what) { if (!ok) ++failed, std::fprintf(stderr, "failed: %s\n", what); }
static bool near(float a, float b, float e = .01f) { return std::abs(a - b) <= e; }

/// Encoded, decoded and encoded again: the same bytes.
static bool back(const w::Message &m) {
    const auto f = w::frames({m});
    if (f.size() != 1) return false;
    const auto got = w::fromNotice(w::noticeText(f[0]));
    return got && got->size() == 1 && got->front().index() == m.index() && w::frames(*got) == f;
}
static std::vector<w::Message> read(const std::string &f) { return w::decode(f).value_or(std::vector<w::Message>{}); }
static w::Hud fullHud() {
    w::Hud h;
    h.arena = 7;
    const auto s = [](std::size_t n) { return std::string(n, 'W'); };
    h.top.set({4, {s(w::labelBytes), s(w::labelBytes)}});
    h.clock.set({w::maxTime, 10});
    h.board.set({s(w::titleBytes), std::vector<w::Hud::Row>(w::maxRows, {16, s(w::nameBytes), s(w::noteBytes), Colour::cyan, true, true})});
    h.goal.set({s(w::titleBytes), s(w::textBytes), .5f});
    h.banner.set({s(w::titleBytes), s(w::textBytes), Colour::lime, w::Tone::good, 2500});
    h.toast.set({s(w::textBytes), w::Tone::bad});
    h.count.set({5, 3});
    h.keys.set({4, {w::Key::alt, s(w::labelBytes)}});
    return h;
}
static std::vector<w::Message> one() {
    Piece p{.id = 9, .kind = Kind::beam, .at = {1, 2, 3}, .yaw = 90, .colour = Colour::amber, .state = State::crack, .stateFrom = 1234, .before = State::warn};
    p.motion = {.type = Motion::Type::spin, .by = {1, 2, 3}, .pivot = {4, 5, 6}, .rate = -45, .periodMs = 900, .from = 77, .was = {1, 1, 0}};
    w::Hud part;
    part.arena = 1, part.banner.off(), part.toast.set({"Ana \xC3\xA9 fell", w::Tone::info});
    return {w::Stage{3, {{100, -200, 30}, 90}, -5, 720, "CLEAR", {w::Damage::teams, true, false, true}}, w::RulesNow{3, {w::Damage::all, false, true, false}, -9},
            w::Pieces{3, 2, {p, Piece{.id = 1}}}, w::Built{3, 2, 2, true}, w::Change{3, {false, {1, 9, 600}}, State::fall, std::nullopt, 99},
            w::Change{3, {true, {}}, std::nullopt, Colour::cyan, 99}, w::Move{3, {false, {9}}, p.motion}, w::Move{3, {true, {}}, {.from = 5}},
            w::Marks{3, {{.id = 4, .kind = MarkKind::wall, .at = {1, 1, 1}, .to = {2, 2, 2}, .heading = 10, .radius = 3, .colour = Colour::coral}}},
            w::Unmark{3, {true, {}}}, w::Place{3, 8, true, {1, 2, 3}, 180, w::untilTold, 2, Colour::violet}, w::Freeze{3, true}, w::Leave{3, w::Why::closed, {5e5f, -3, 4}, -90},
            w::Loadout{3, {{0x5875B5DC, 120}, {1, 0}}, 500, 1000}, w::Car{3, 1ull << 40, 7, Colour::dark, true, true}, w::Push{3, 1, 22, 23, {0, 9, 4}, 800},
            w::Spectate{3, true}, w::Trail{3, 22, true, Colour::lime, 60, 2}, w::Members{3, {{22, 1, Colour::cyan, w::Member::watching}, {23, 2, Colour::coral, w::Member::gone}}},
            w::Clock{5, 123456789012}, fullHud(), part, w::Follow{3, {{4, 22}, {5, 1ull << 40}}}, w::Pace{3, .92f}};
}

static void messages() {
    std::vector<bool> seen(std::variant_size_v<w::Message>);
    for (const auto &m : one()) {
        check(back(m), ("there and back: " + std::to_string(m.index())).c_str());
        seen[m.index()] = true;
    }
    check(std::find(seen.begin(), seen.end(), false) == seen.end(), "every message has its test");
    check(!w::encode(fullHud()).empty() && w::noticeText(w::frames({fullHud()})[0]).size() <= 4096, "the fullest HUD fits one notice");
    check(w::noticeText(std::string(w::maxFrame, 'x')).size() <= 4096, "the largest frame fits one notice");
    const auto all = w::frames(one());
    std::size_t n = 0;
    for (const auto &f : all) n += read(f).size();
    check(n == one().size() && all.size() < one().size(), "several messages share a frame, in order");
    const auto got = w::fromNotice(w::noticeText(w::frames({one()[0]})[0]));
    const auto &s = std::get<w::Stage>(got->front());
    check(s.arena == 3 && near(s.frame.origin.y, -200) && s.minute == 720 && s.weather == "CLEAR" && s.rules.damage == w::Damage::teams && s.rules.carsBurn, "what was said is what is heard");
}

static void malformed() {
    std::mt19937 rng(4);
    std::size_t refused = 0, tried = 0;
    for (const auto &m : one()) {
        const auto f = w::frames({m})[0];
        for (std::size_t n = 0; n < f.size(); ++n) {  // cut anywhere: never read past the end
            const auto got = w::decode(std::string_view(f).substr(0, n));
            check(!got || (n == 1 && got->empty()), "a cut frame is refused");
        }
        for (int k = 0; k < 400; ++k) {  // any byte wrong: refused, or a message within every bound
            auto g = f;
            g[rng() % g.size()] = char(rng());
            ++tried;
            const auto got = w::decode(g);
            if (!got) {
                ++refused;
                continue;
            }
            for (const auto &q : *got) check(!w::encode(q).empty() && w::decode(w::frames({q})[0]).has_value(), "what was let in is within bounds");
        }
    }
    check(refused > tried / 20, "wrong bytes are noticed");
    for (int k = 0; k < 20000; ++k) {
        std::string g(1 + rng() % 200, '\0');
        for (auto &c : g) c = char(rng());
        g[0] = char(w::version);
        (void)w::decode(g);
    }
    const auto f = w::frames({w::Freeze{3, true}})[0];
    auto later = f;
    ++later[0];
    check(!w::decode(later), "another version is refused");
    // A later version of the same number: an unknown type and more at the end of a body.
    std::string more = f;
    more += std::string("\x7F\x02\0ab", 5);
    check(w::decode(more) && w::decode(more)->size() == 1, "an unknown message is skipped");
    std::string longer = f;
    ++longer[2], longer += 'x';
    check(w::decode(longer) && w::decode(longer)->size() == 1, "a longer body is read as far as it is known");
    w::Place bad{3, 1, false, {std::nanf(""), 0, 0}, 0, 0};
    check(!w::decode(w::frames({bad})[0]), "not a number is refused");
    bad.at = {maxReach + 1, 0, 0};
    check(!w::decode(w::frames({bad})[0]), "out of reach is refused");
    w::Hud h;
    h.toast.set({"a\nb", {}});
    check(!w::decode(w::frames({h})[0]), "control characters are refused");
    h.toast.set({"\xC3", {}});
    check(!w::decode(w::frames({h})[0]) && !w::plain("\xED\xA0\x80", 9) && !w::plain("\xC0\xAF", 9) && w::plain("\xF0\x9F\x8F\x81", 4) && !w::plain("abc", 2), "broken UTF-8 is refused");
    const std::string text = w::noticeText(f);
    check(w::fromNotice(text).has_value() && !w::fromNotice(text.substr(1)) && !w::fromNotice(text.substr(0, text.size() - 4) + "\"}}") && !w::fromNotice("{\"t\":\"event\",\"name\":\"other\"}"), "only whole notices");
    auto odd = text;
    odd[w::noticeHead.size() + 1] = '!';
    check(!w::fromNotice(odd), "only base64");
    for (std::size_t n = 0; n < 7; ++n) {
        const std::string raw = std::string("\x00\xFF\x10\x80\x7F\x01", 6).substr(0, n > 6 ? 6 : n);
        check(w::detail::unbase64(w::detail::base64(raw)) == raw, "base64 there and back");
    }
}

static void asks() {
    using What = w::Ask::What;
    const std::vector<w::Ask> list{{What::ready, 3, 2}, {What::at, 3, 9}, {.what = What::key, .arena = 3, .key = w::Key::alt}, {.what = What::shove, .arena = 3, .entity = 1ull << 41, .heading = -12.5f},
                                   {.what = What::hit, .arena = 3, .entity = 5, .speed = 21.5f}, {.what = What::watch, .arena = 3}, {What::clock, 0, 77}, {What::cannot, 3, 9}, {What::lost, 3}};
    check(list.size() == std::size_t(What::count), "every ask has its test");
    for (const auto &a : list) check(w::parseAsk(w::askCommand(a)) == a, w::askCommand(a).c_str());
    for (const char *bad : {"", "arena-use", "arena-use ", "arena-use ready", "arena-use ready 3", "arena-use ready 3 x", "arena-use ready 3 4 5", "arena-use ready 0 1", "arena-use ready -3 1", "arena-use  ready 3 1",
                            "arena-use ready 3 1 ", "arena-use key 3 jump", "arena-use shove 3 5 nan", "arena-use shove 3 5 9000", "arena-use shove 3 5", "arena-use hit 3 0 5", "arena-use hit 3 5 1e9", "arena-use hit 3 5 -1",
                            "arena-use watch 3", "arena-use fly 3 1", "arena-use ready 99999999999 1", "hover-use ready 3 1"})
        check(!w::parseAsk(bad), bad);
}

static void stage() {
    std::vector<Piece> list;
    for (std::uint16_t i = 0; i < maxPieces; ++i) {
        Piece p{.id = std::uint16_t(i + 1), .kind = Kind::tile, .at = {float(i % 25) * 4, float(i / 25) * 4, 0}, .yaw = 15};
        p.state = State::crack, p.motion = {.type = Motion::Type::slide, .by = {1, 0, 0}, .periodMs = 1000, .from = 5};
        list.push_back(p);
    }
    const auto all = w::pieceMessages(3, 1, list, list.size(), true);
    std::size_t lost = 0;
    const auto sent = w::frames(all, &lost);
    check(!lost && sent.size() <= 20, "the largest stage goes in twenty notices");
    StageModel here, there;
    const auto apply = [](StageModel &s, const w::Message &m) {
        if (const auto *p = std::get_if<w::Pieces>(&m)) s.add(*p);
        if (const auto *b = std::get_if<w::Built>(&m)) return s.built(*b);
        if (const auto *c = std::get_if<w::Change>(&m)) s.change(*c);
        if (const auto *v = std::get_if<w::Move>(&m)) s.move(*v);
        return true;
    };
    bool ok = true;
    for (const auto &f : sent)
        for (const auto &m : read(f)) ok = apply(there, m) && ok;
    check(ok && there.pieces().size() == maxPieces && there.build() == 1 && there.find(600) && near(there.find(600)->at.x, 96), "it is built from them");
    // A piece added while the rest stands; a build with a piece missing changes nothing.
    for (const auto &m : w::pieceMessages(3, 2, {Piece{.id = 1, .kind = Kind::slab}}, maxPieces, false)) check(apply(there, m), "a piece built again");
    check(there.find(1)->kind == Kind::slab, "it is the new one");
    check(!apply(there, w::Built{3, 3, 601, false}) && there.build() == 2 && there.pieces().size() == maxPieces, "a build that lacks a piece changes nothing");

    for (auto *s : {&here, &there}) {
        s->clear();
        for (const auto &m : w::pieceMessages(3, 1, {Piece{.id = 1}, Piece{.id = 2, .at = {8, 0, 0}}}, 2, true)) apply(*s, m);
    }
    // warn at 500, falls at 1500, said together; the colour in between.
    const std::vector<w::Message> said{w::Change{3, {false, {1}}, State::warn, std::nullopt, 500}, w::Change{3, {false, {1}}, State::fall, std::nullopt, 1500},
                                       w::Change{3, {true, {}}, std::nullopt, Colour::cyan, 1000}, w::Move{3, {false, {2}}, {.type = Motion::Type::move, .by = {4, 0, 0}, .periodMs = 1000, .from = 1000}},
                                       w::Move{3, {false, {2}}, {.type = Motion::Type::move, .by = {0, 6, 0}, .periodMs = 1000, .from = 3000}}};
    for (const auto &f : w::frames(said))
        for (const auto &m : read(f)) apply(there, m);
    for (const auto &m : said) apply(here, m);
    for (std::int64_t ms = 0; ms <= 5000; ms += 7) here.advance(ms);  // often on one side, rarely on the other
    there.advance(900);
    check(stateAt(*there.find(1), 900) == State::warn && there.find(1)->colour == Colour::base, "each change at its own time");
    there.advance(1000);
    check(there.find(1)->colour == Colour::cyan && stateAt(*there.find(1), 1000) == State::warn, "the colour at its own");
    there.advance(5000);
    check(stateAt(*there.find(1), 5000) == State::fall && there.find(1)->stateFrom == 1500 && there.find(1)->before == State::warn, "it fell when it was told to");
    const Pose a = poseAt(*here.find(2), 5000), b = poseAt(*there.find(2), 5000);
    check(near(b.at.x, 12) && near(b.at.y, 6) && a.at == b.at, "a second move goes on from the first, the same on both sides");
    check(near(poseAt(*there.find(2), 3000).at.x, 12), "nothing jumps when it begins");
    // The last word counts: a fall that waits is called off by a state for before it, not by a colour.
    apply(there, w::Change{3, {false, {2}}, State::fall, std::nullopt, 9000});
    apply(there, w::Change{3, {false, {2}}, std::nullopt, Colour::lime, 6000});
    auto kept = there;
    kept.advance(9000);
    check(kept.find(2)->state == State::fall && kept.find(2)->colour == Colour::lime, "a colour does not call a fall off");
    apply(there, w::Change{3, {false, {2}}, State::normal, std::nullopt, 7000});
    there.advance(9500);
    check(there.find(2)->state == State::normal, "a new state does");
    // Tilts one after the other, each from the lean it finds.
    apply(there, w::Move{3, {false, {2}}, {.type = Motion::Type::tilt, .by = {10, 0, 0}, .periodMs = 1000, .from = 10000}});
    apply(there, w::Move{3, {false, {2}}, {.type = Motion::Type::tilt, .by = {-10, 4, 0}, .periodMs = 1000, .from = 10500}});
    there.advance(10499);
    const float lean = poseAt(*there.find(2), 10499).pitch;
    there.advance(10500);
    check(near(lean, poseAt(*there.find(2), 10500).pitch, .05f) && near(poseAt(*there.find(2), 12000).pitch, -10) && near(poseAt(*there.find(2), 12000).roll, 4), "a tilt takes over from the one before");
    apply(there, w::Move{3, {false, {2}}, {.from = 13000}});
    there.advance(13000);
    check(near(poseAt(*there.find(2), 14000).pitch, -10) && there.find(2)->motion.type == Motion::Type::none, "stopped: it stays as it is");
    for (int k = 0; k < 40; ++k) apply(there, w::Change{3, {true, {}}, State::warn, std::nullopt, 20000 + k * 10});
    bool few = true;
    for (const auto &[id, e] : there.pieces()) few = few && e.later.size() <= w::maxPending;
    check(few, "only so many wait");
}

static void places() {
    const Frame f{{100, 200, 0}, 90};  // its +y points west, world heading 270 clockwise
    check(near(std::abs(w::worldHeading(f, 0)), 90) && near(w::worldHeading(f, 0), -90) && near(w::stageHeading(f, w::worldHeading(f, 33)), 33), "headings to the world and back");
    const V3 ahead = w::worldWay(f, {0, 1, 0});
    const float h = w::worldHeading(f, 0) * float(std::numbers::pi) / 180;
    check(near(ahead.x, std::sin(h)) && near(ahead.y, std::cos(h)) && near(w::stageWay(f, ahead).y, 1), "a heading and a direction agree");
}

static void clocks() {
    // The server is 5 s ahead and both ways take their time; the best answer is near the truth, late ones do not spoil it.
    w::ClockSync c;
    check(!c.known(), "not known before it asked");
    const int up[]{180, 90, 40, 300, 100}, down[]{20, 110, 40, 60, 900};
    std::int64_t t = 1000;
    for (int k = 0; k < 5; ++k, t += 2000) {
        const auto token = c.ask(t);
        c.heard({token, t + up[k] + 5000}, t + up[k] + down[k]);
    }
    check(c.known() && std::abs(c.now(t) - (t + 5000)) <= 2, "the quickest answer counts");
    const auto token = c.ask(t);
    c.heard({token + 5, 1}, t + 1);
    c.heard({token, t + 5010}, t + 20), c.heard({token, 1}, t + 30);
    check(std::abs(c.now(t) - (t + 5000)) <= 2, "only its own answer, once");
}

int main() {
    messages(), malformed(), asks(), stage(), places(), clocks();
    if (!failed) std::puts("passed all");
    return failed != 0;
}
