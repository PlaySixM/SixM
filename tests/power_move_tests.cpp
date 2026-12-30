// Super strength without a game or a server: the command's words, the throws, and what the server decides about a move
// (server/power_moves.hpp): who may, when, whom it hits, whose game pushes, and that nobody is punished for being late.
#include "server/power_moves.hpp"
#include "adapters/larp/power_move_records.hpp"
#ifdef SIXM_POWERS_CLIENT
#include "client/power_moves_link.hpp"
#endif
#include <iostream>
#include <memory>
#include <set>
#include <stdexcept>

using namespace sixm;
using namespace sixm::powers;
using power::MoveUse;

static void check(bool ok, const std::string &what) {
    if (!ok) throw std::runtime_error(what);
}
static std::int64_t integer(const Value &v, const char *key) { const auto *f = v.find(key); return f ? f->as_int(-1) : -1; }
static double number(const Value &v, const char *key) { const auto *f = v.find(key); return f && f->is_number() ? f->as_number() : 1e9; }

struct Street {
    struct P { Actor at; bool may{true}, knows{true}, flying{}, protectedNow{}; };
    std::map<std::string, P> players;
    std::map<std::uint64_t, Target> things;
    std::set<std::uint64_t> up;  // over somebody's head
    std::map<std::uint64_t, std::string> claims;  ///< held by somebody's game: not taken
    struct Said { std::string to, name; Value v; };
    std::vector<Said> said;
    std::vector<std::pair<std::string, int>> hurt;
    Strength settings{};
    std::vector<Zone> zones;
    std::unique_ptr<MoveBook> book;

    void open() {
        MoveHooks h;
        h.may = [this](const std::string &s) { return players.count(s) && players[s].may; };
        h.mayPose = [this](const std::string &s) { return players.count(s) && (players[s].may || s == "eve"); };
        h.actor = [this](const std::string &s) -> std::optional<Actor> { return players.count(s) ? std::optional(players[s].at) : std::nullopt; };
        h.flying = [this](const std::string &s) { return players.count(s) && players[s].flying; };
        h.knows = [this](const std::string &s) { return players.count(s) && players[s].knows; };
        h.around = [this](const std::string &instance, float x, float y, float z, float r) {
            std::vector<Target> out;
            for (const auto &[s, p] : players)
                if (p.at.instance == instance && p.at.onFoot && std::hypot(p.at.x - x, p.at.y - y, p.at.z - z) <= r)
                    out.push_back({p.at.entity, BodyKind::player, p.at.x, p.at.y, p.at.z, 0, 0, 0, s});
            for (const auto &[e, t] : things)
                if (std::hypot(t.x - x, t.y - y, t.z - z) <= r) out.push_back(t);
            return out;
        };
        h.find = [this](std::uint64_t e) -> std::optional<Target> { return things.count(e) ? std::optional(things[e]) : std::nullopt; };
        h.carried = [this](std::uint64_t e, bool held) { if (held) up.insert(e); else up.erase(e); };
        h.take = [this](const std::string &s, std::uint64_t e, std::uint32_t) {
            if (!things.count(e) || (claims.count(e) && claims[e] != s)) return false;
            things[e].owner = s;
            return true;
        };
        h.strike = [this](const std::string &, const std::string &v, int d) {
            if (players[v].protectedNow) return false;
            hurt.emplace_back(v, d);
            return true;
        };
        h.audience = [this](const std::string &instance, float x, float y, float) {
            std::vector<std::string> out;
            for (const auto &[s, p] : players)
                if (p.knows && p.at.instance == instance && std::hypot(p.at.x - x, p.at.y - y) <= power::viewM) out.push_back(s);
            return out;
        };
        h.notice = [this](const std::string &s, const char *name, Value v) { said.push_back({s, name, std::move(v)}); };
        h.landed = [](Value) {};
        book = std::make_unique<MoveBook>(settings, zones, std::move(h));
    }
    void add(const std::string &s, std::uint64_t e, float x, float y) { players[s] = {{e, "", x, y, 0, 0, 0, true, 0}}; }
    void thing(std::uint64_t e, BodyKind k, float x, float y, std::string owner = "") { things[e] = {e, k, x, y, 0, 0, 0, 0, std::move(owner)}; }
    std::vector<Value> heard(const std::string &s, const std::string &name) {
        std::vector<Value> out;
        for (const auto &m : said)
            if (m.to == s && m.name == name) out.push_back(m.v);
        return out;
    }
    Value impact(const std::string &s) { const auto v = heard(s, "sixm.powers.impact"); check(!v.empty(), "no impact was told"); return v.back(); }
};
static MoveUse at(Move m, float yaw = 0, std::uint64_t entity = 0, float x = 0, float y = 0) {
    static std::uint32_t serial = 0;
    return {m, 0, ++serial, x, y, 0, yaw, 0, entity};
}
static std::size_t count(const Value &impact) { return impact.find("hits")->as_array().size(); }
static const Value &first(const Value &impact, std::size_t i = 0) { return impact.find("hits")->as_array().at(i); }

static std::vector<std::string> words(const std::string &line) {
    std::vector<std::string> out(1);
    for (const char c : line)
        if (c == ' ') out.emplace_back();
        else out.back() += c;
    return out;
}
static void wire() {
    MoveUse u{Move::lift, 0, 4000000000u, -5960.25f, 202.5f, 12.f, 90.f, -30.f, 0xFFFFFFFFFFFFull};
    const auto back = power::moveFromWords(words(power::moveCommand(u)));
    check(back && back->move == u.move && back->serial == u.serial && back->x == u.x && back->entity == u.entity && back->pitch == u.pitch, "a request survives the wire");
    for (const auto &w : words(power::moveCommand(u))) check(w.size() <= 32, "no word is longer than a command may have");
    for (const char *bad : {"power-use", "power-use 0 0 1 0 0 0 0 0 0", "power-use 9 0 1 0 0 0 0 0 0", "power-use 6 0 1 0 0 0 0 0 0", "power-use 8 0 1 0 0 0 0 0 0", "power-use 1 4 1 0 0 0 0 0 0", "power-use 1 0 1 nan 0 0 0 0 0",
                            "power-use 1 0 1 0 0 1e30 0 0 0", "power-use 1 0 1 0 0 0 0 0 -1", "power-use 1 0 1 0 0 0 0 0 0 0", "power-use 1 0 1x 0 0 0 0 0 0"})
        check(!power::moveFromWords(words(bad)), std::string("refused: ") + bad);
}
static void throws() {
    for (const float force : {.25f, 1.f, 1.5f})
        for (float yaw = -180; yaw <= 180; yaw += 30)
            for (const auto k : {BodyKind::person, BodyKind::player, BodyKind::car}) {
                const float most = (k == BodyKind::car ? power::maxCarMps : power::maxPersonMps) + .01f;
                const auto fast = [&](power::Vec v) { return std::hypot(v.x, v.y, v.z) <= most; };
                check(fast(power::punchThrow(yaw, k, force)) && fast(power::slamThrow(1, 2, 8, yaw, k, force)) && fast(power::hurlThrow(yaw, 80, k, force)),
                      "no throw is faster than the world's rules take");
            }
    const auto east = power::slamThrow(4, 0, 8, 0, BodyKind::person, 1);
    check(east.x > 3 && std::abs(east.y) < .01f && east.z > 2, "a slam throws outward and up");
    const auto near = power::slamThrow(1, 0, 8, 0, BodyKind::person, 1);
    check(near.x > east.x, "harder in the middle");
    const auto level = power::hurlThrow(0, 0, BodyKind::car, 1);
    check(level.y > 20 && level.z > 2, "a level throw goes ahead and a little up");
}
static void punching() {
    Street s;
    s.add("hero", 1, 0, 0);
    s.add("bob", 2, 0, 2);
    s.add("far", 3, 500, 0);
    s.thing(50, BodyKind::person, 0, -2, "bob");
    s.players["hero"].at.rttMs = 60;
    s.open();
    check(s.book->use("hero", at(Move::punch), 1000).empty(), "a punch begins");
    check(s.heard("bob", "sixm.powers.move").size() == 1 && s.heard("hero", "sixm.powers.move").size() == 1 && s.heard("far", "sixm.powers.move").empty(), "everyone near is told, nobody far");
    s.book->step(1100);
    check(s.heard("hero", "sixm.powers.impact").empty(), "not before the fist lands");
    s.book->step(1140);  // 200 ms less the round trip
    const auto i = s.impact("bob");
    check(count(i) == 1 && integer(first(i), "entity") == 2 && integer(first(i), "by") == 2 && number(first(i), "vy") > 6, "the player in front flies ahead, pushed by its own game");
    check(s.hurt.size() == 1 && s.hurt[0].first == "bob" && s.hurt[0].second == 15, "and is hurt once");
    check(s.book->pushSpeed("bob", 1200) > 12 && s.book->pushSpeed("bob", 9000) == 0 && s.book->pushSpeed("hero", 1200) == 0, "its movement limit has room for the flight");
    check(s.book->use("hero", at(Move::punch), 1200) == "too-soon", "the next one waits");
    check(s.book->use("hero", at(Move::punch), 1450).empty(), "two that arrive close together after a stall both count");
    s.book->step(1700);
    check(count(s.impact("bob")) == 0 && s.hurt.size() == 1, "a player just thrown is left alone");
    check(s.book->use("hero", at(Move::punch, 180), 3000).empty(), "turned round");
    s.book->step(3300);
    check(integer(first(s.impact("hero")), "entity") == 50 && integer(first(s.impact("hero")), "by") == 2, "a person is pushed by the game that runs it");
    check(number(first(s.impact("hero")), "damage") == 35, "and told what it costs");
}
static void whoMayNot() {
    Street s;
    s.add("hero", 1, 0, 0);
    s.add("bob", 2, 0, 2);
    s.open();
    s.players["hero"].may = false;
    check(s.book->use("hero", at(Move::slam), 1000) == "no-power", "without the power");
    check(s.heard("hero", "sixm.powers.refused").size() == 1 && s.heard("bob", "sixm.powers.move").empty(), "only the asker is told");
    s.players["hero"].may = true;
    s.players["hero"].at.onFoot = false;
    check(s.book->use("hero", at(Move::slam), 1000) == "in-a-car", "in a car");
    s.players["hero"].at.onFoot = true;
    check(s.book->use("hero", at(Move::slam), 1000).empty(), "allowed");
    s.players["hero"].may = false;  // dies in the wind-up
    s.book->step(2000);
    check(s.heard("bob", "sixm.powers.impact").empty() && s.hurt.empty(), "a move ends with its player");

    for (const char *who : {"protected", "old", "seated", "away"}) {
        Street t;
        t.add("hero", 1, 0, 0);
        t.add("bob", 2, 0, 2);
        t.players["bob"].protectedNow = std::string(who) == "protected";
        t.players["bob"].knows = std::string(who) != "old";
        t.players["bob"].at.onFoot = std::string(who) != "seated";
        if (std::string(who) == "away") t.players["bob"].at.instance = "home";
        t.open();
        check(t.book->use("hero", at(Move::slam), 1000).empty(), "a slam");
        t.book->step(1600);
        check(count(t.impact("hero")) == 0 && t.hurt.empty() && t.book->pushSpeed("bob", 1600) == 0, std::string(who) + ": not hit, not pushed");
    }
    Street off;
    off.settings.on = false;
    off.add("hero", 1, 0, 0);
    off.open();
    check(off.book->use("hero", at(Move::punch), 1000) == "off", "the server's switch");
}
static void safeZones() {
    Street s;
    s.zones = {{100, 0, 0, 20}};
    s.add("hero", 1, 100, 10);
    s.add("bob", 2, 100, 18);
    s.thing(50, BodyKind::car, 100, 25);
    s.open();
    check(s.book->use("hero", at(Move::slam, 0, 0, 100, 10), 1000) == "safe-zone", "no move begins inside");
    Street late;  // the world's own spawn is known only after the configuration (Gameplay::addPowerSpawn)
    late.add("hero", 1, 0, 0);
    late.open();
    late.book->addSafe({0, 0, 0, 20});
    check(late.book->use("hero", at(Move::slam, 0, 0), 1000) == "safe-zone", "a zone added while it runs counts as well");
    s.players["hero"].at.y = 22;
    check(s.book->use("hero", at(Move::slam, 0, 0, 100, 22), 1000).empty(), "outside it may");
    s.book->step(1600);
    check(count(s.impact("hero")) == 1 && integer(first(s.impact("hero")), "entity") == 50, "but nobody inside is hit");
    s.players["hero"].at.instance = s.players["bob"].at.instance = "arena";
    s.players["hero"].at.y = 10;
    check(s.book->use("hero", at(Move::slam, 0, 0, 100, 10), 9000).empty(), "zones are places of the open world");
}
static void slams() {
    Street s;
    s.add("hero", 1, 0, 0);
    s.add("bob", 2, 60, 0);
    for (int i = 0; i < 20; ++i) s.thing(100 + i, i % 2 ? BodyKind::car : BodyKind::person, 1.f + .3f * i, 0);
    s.thing(300, BodyKind::person, 0, 30);
    s.open();
    s.players["hero"].at.rttMs = 5000;  // a hopeless line is no advantage and no harm
    check(s.book->use("hero", at(Move::slam), 1000).empty(), "a slam");
    const auto i = s.impact("bob");
    check(count(i) == power::maxHits && integer(first(i), "entity") == 100 && integer(first(i, 11), "entity") == 111, "the nearest twelve, no more");
    check(integer(first(i), "by") == 1 && s.things[100].owner == "hero", "what nobody runs goes to the hero's game first");
    check(s.book->use("hero", at(Move::slam), 6000) == "too-soon" && s.book->use("hero", at(Move::slam), 6700).empty(), "six seconds between two");
    // From a dive: at once, wider, only when it was flying.
    Street d;
    d.add("hero", 1, 0, 0);
    d.thing(50, BodyKind::car, 10, 0);
    d.open();
    auto dive = at(Move::slam);
    dive.flags = power::fromAir;
    d.book->landedFlight("hero", 900);
    check(d.book->use("hero", dive, 1000).empty() && count(d.impact("hero")) == 1, "the end of a dive lands at once and reaches farther");
    Street w;
    w.add("hero", 1, 0, 0);
    w.thing(50, BodyKind::car, 10, 0);
    w.open();
    check(w.book->use("hero", dive, 5000).empty() && w.heard("hero", "sixm.powers.impact").empty(), "who was not flying winds up like everyone");
    w.book->step(5600);
    check(count(w.impact("hero")) == 0, "and reaches as far as everyone");
    // A client that says it stands elsewhere is put where the server has it.
    Street c;
    c.add("hero", 1, 0, 0);
    c.add("bob", 2, 300, 0);
    c.open();
    check(c.book->use("hero", at(Move::slam, 0, 0, 299, 0), 1000).empty(), "a slam from afar");
    c.book->step(1600);
    check(number(c.impact("hero"), "x") == 0 && c.hurt.empty(), "happens where the player is");
}
static void lifting() {
    Street s;
    s.add("hero", 1, 0, 0);
    s.add("bob", 2, 0, 20);
    s.add("eve", 3, 3, 0);
    s.thing(50, BodyKind::car, 0, 4, "bob");
    s.thing(51, BodyKind::car, 0, 40);
    s.thing(52, BodyKind::person, 1, 0);
    s.open();
    check(s.book->use("hero", at(Move::hurl), 1000) == "nothing-held", "nothing to throw");
    check(s.book->use("hero", at(Move::lift, 0, 51), 1000) == "too-far", "out of reach");
    check(s.book->use("hero", at(Move::lift, 0, 2), 1000) == "nothing-there", "never a player");
    s.claims[50] = "bob";
    check(s.book->use("hero", at(Move::lift, 0, 50), 1000) == "taken", "what another player claimed stays");
    s.claims.clear();
    check(s.book->use("hero", at(Move::lift, 0, 50), 1000).empty() && s.things[50].owner == "hero" && s.book->heldBy("hero") == 50, "taken up by the hero's game");
    check(integer(s.heard("bob", "sixm.powers.move").back(), "target") == 50, "everyone knows what");
    check(s.book->use("eve", at(Move::lift, 0, 50), 1100) == "taken", "one pair of hands");
    check(s.book->use("hero", at(Move::slam), 1200) == "hands-full", "hands full");
    check(s.book->use("hero", at(Move::hurl, 0), 1300).empty() && s.heard("bob", "sixm.powers.impact").empty(), "a throw waits until it is overhead");
    const auto swing = s.heard("bob", "sixm.powers.move").back();
    check(integer(swing, "move") == int(Move::hurl) && integer(swing, "target") == 50 && integer(swing, "in_ms") == 400 + 270, "everyone sees the arms go back");
    s.book->step(1900);
    check(s.book->heldBy("hero") == 50 && s.heard("bob", "sixm.powers.impact").empty(), "and until the arms have swung");
    check(s.book->use("hero", at(Move::hurl), 1910) == "busy", "one throw at a time");
    s.book->step(1970);
    const auto i = s.impact("bob");
    check(count(i) == 1 && integer(first(i), "entity") == 50 && integer(first(i), "by") == 1 && number(first(i), "vy") > 20 && !s.book->heldBy("hero"), "then it flies");
    // It reaches bob: the server sees it pass between two samples.
    auto &car = s.things[50];
    car.vy = 24, car.y = 16;
    s.book->step(1980);
    check(s.hurt.empty(), "not yet");
    car.y = 24;
    s.book->step(2000);
    check(s.hurt.size() == 1 && s.hurt[0].first == "bob" && integer(first(s.impact("bob")), "entity") == 2, "who is in the way goes with it");
    car.y = 26;
    s.book->step(2050);
    check(s.hurt.size() == 1, "once");
    // The hero pose: with any power, for show only.
    s.players["eve"].may = false;
    const auto before = s.heard("bob", "sixm.powers.impact").size();
    check(s.book->use("eve", at(Move::pose), 2100).empty() && integer(s.heard("bob", "sixm.powers.move").back(), "move") == int(Move::pose), "everyone near sees the pose");
    check(s.book->use("eve", at(Move::pose), 2300) == "too-soon" && s.book->use("eve", at(Move::punch), 2400) == "no-power", "it is no way to anything else");
    s.book->step(3000);
    check(s.heard("bob", "sixm.powers.impact").size() == before, "and hits nobody");
    s.players["eve"].may = true;
    // Held too long, or its hero dies: put down, once, for everyone.
    check(s.book->use("hero", at(Move::lift, 90, 52), 5000).empty(), "a person");
    check(s.up == std::set<std::uint64_t>{52}, "the world knows what is up in the air");
    s.book->step(34000);
    check(s.book->heldBy("hero") == 52, "still held");
    s.book->step(35100);
    const auto down = s.heard("bob", "sixm.powers.move").back();
    check(!s.book->heldBy("hero") && s.up.empty() && integer(down, "move") == int(Move::drop) && integer(down, "flags") == power::timeUp, "put down after thirty seconds, and it says why");
    check(s.book->use("hero", at(Move::lift, 90, 52), 36000).empty() && s.book->use("hero", at(Move::drop), 37000).empty(), "put down when asked");
    check(!s.book->heldBy("hero") && s.up.empty() && integer(s.heard("bob", "sixm.powers.move").back(), "flags") == 0, "at once");
    check(s.book->use("hero", at(Move::lift, 90, 52), 40000).empty(), "again");
    s.players["hero"].may = false;
    s.book->step(40100);
    check(!s.book->heldBy("hero") && s.up.empty(), "death lets go");
    s.players["hero"].may = true;
    check(s.book->use("hero", at(Move::lift, 90, 52), 43000).empty(), "again");
    const auto home = s.players["hero"].at;
    s.book->step(43100);
    s.players["hero"].at.x += 180;
    s.book->step(45100);
    check(s.book->heldBy("hero") == 52, "two seconds of a flyer's samples at once are no teleport");
    s.players["hero"].at.x += 600;
    s.book->step(45200);
    check(!s.book->heldBy("hero") && s.up.empty(), "a teleport leaves it behind");
    s.players["hero"].at = home;
    s.players["hero"].may = true;
    check(s.book->use("hero", at(Move::lift, 90, 52), 50000).empty(), "again");
    s.things.erase(52);
    s.book->step(50100);
    check(!s.book->heldBy("hero"), "gone from the world");
    s.thing(52, BodyKind::person, 1, 0);
    check(s.book->use("hero", at(Move::lift, 90, 52), 60000).empty(), "again");
    s.book->forget("hero", 60100);
    check(!s.book->heldBy("hero") && s.up.empty(), "a player who leaves holds nothing");
    check(s.book->use("hero", at(Move::lift, 90, 52), 70000).empty(), "again");
    check(s.book->use("hero", at(Move::hurl), 99900).empty(), "thrown in the last moment of the hold");
    s.book->step(100050);
    check(s.book->heldBy("hero") == 52, "the arms are on their way");
    s.book->step(100200);
    check(!s.book->heldBy("hero") && integer(s.heard("bob", "sixm.powers.impact").back(), "move") == int(Move::hurl), "and it flies, it is not put down");
}
static void settings() {
    std::string error;
    const auto parse = [&](Value v) { error.clear(); return parseSettings(v, error); };
    const auto list = [](std::initializer_list<const char *> words) { Value::Array a; for (const char *n : words) a.push_back(Value(std::string(n))); return Value(std::move(a)); };
    const auto s = parse(Value::map({{"enabled", Value(true)}, {"allow", list({"flight", "jump"})}, {"everyone", list({"flight", "strength"})}}));
    check(s && !s->strength.on && s->allow == (power::flight | power::jump), "a power switched off");
    Hooks h;
    h.character = [](const std::string &) { return std::string("c"); };
    h.alive = [](const std::string &) { return true; };
    h.running = [](const std::string &) { return 1u; };
    h.notice = [](const std::string &, const char *, Value) {};
    h.changed = [](Value) {};
    Book book(*s, h);
    book.setClient("a", true);
    Grant g;
    g.powers = power::strength | power::jump;
    book.grant("r", "a", g, 1000);
    check(book.effective("a").powers == (power::flight | power::jump), "nobody can grant what the server switched off");
    const auto t = parse(Value::map({{"enabled", Value(true)}, {"safe_spawn_m", Value(35.0)}, {"strength", Value::map({{"players", Value(false)}, {"damage", Value(5.0)}, {"force", Value(.5)}})},
                                     {"safe", Value(Value::Array{Value::map({{"x", Value(1.0)}, {"y", Value(2.0)}, {"z", Value(3.0)}, {"radius", Value(40.0)}})})}}));
    check(t && t->strength.on && !t->strength.players && t->strength.cars && t->strength.damagePlayers == 5 && t->strength.force == .5 && t->safeSpawnM == 35 && t->safe.size() == 1, "the strength table and the zones");
    check(!parse(Value::map({{"strength", Value::map({{"force", Value(9.0)}})}})) && !parse(Value::map({{"strength", Value::map({{"player", Value(true)}})}})) &&
              !parse(Value::map({{"safe", Value(Value::Array{Value::map({{"x", Value(1.0)}})})}})) && !parse(Value::map({{"allow", list({"teleport"})}})), "mistakes are named");
}

static void rings() {
    larp::PowerMovesV1 r{};
    larp::PowerMoveReader reader;
    std::vector<std::uint64_t> got;
    const auto read = [&] { got.clear(); reader.read(r, r.events, [&](const larp::PowerMoveEvent &e) { got.push_back(e.id); }); };
    const auto say = [&](std::uint64_t id) { larp::PowerMoveEvent e{}; e.id = id; r.add(e); };
    read();
    check(got.empty(), "no session, nothing");
    r.epoch = 5;
    say(1);
    read();
    check(got.empty(), "nothing from before the first look");
    say(2);
    say(3);
    read();
    check(got == std::vector<std::uint64_t>({2, 3}), "each once, in order");
    read();
    check(got.empty(), "and not again");
    for (std::uint64_t i = 10; i < 40; ++i) say(i);
    read();
    check(got.size() == 16 && got.front() == 24 && got.back() == 39, "a reader that was away gets the newest");
    r.epoch = 6;
    read();
    say(50);
    read();
    check(got == std::vector<std::uint64_t>({50}), "a new session begins afresh");
}
#ifdef SIXM_POWERS_CLIENT
static std::string json(const Value &v) {
    if (v.is_string()) return "\"" + v.as_string() + "\"";
    if (v.is_bool()) return v.as_bool() ? "true" : "false";
    std::string out;
    if (v.is_array()) {
        for (const auto &x : v.as_array()) out += (out.empty() ? "" : ",") + json(x);
        return "[" + out + "]";
    }
    if (v.is_map()) {
        for (const auto &e : v.as_map()) out += (out.empty() ? "\"" : ",\"") + e.key + "\":" + json(e.value);
        return "{" + out + "}";
    }
    return v.is_number() ? std::to_string(v.as_number()) : "null";
}
static std::string event(const char *name, const std::string &data) { return std::string("{\"t\":\"event\",\"name\":\"") + name + "\",\"data\":" + data + "}"; }
static void notices() {
    // What the server writes is what the client reads.
    Street s;
    s.add("hero", 1, 0, 0);
    s.add("bob", 2, 0, 2);
    s.open();
    check(s.book->use("hero", at(Move::slam), 1000).empty(), "a slam");
    s.book->step(1600);
    const auto begun = client::moveNoticeFromEvent(event("sixm.powers.move", json(s.heard("bob", "sixm.powers.move").back())));
    const auto *start = std::get_if<power::MoveStart>(&begun);
    check(start && start->actor == 1 && start->move == Move::slam && start->inMs == 500, "a begun move is read");
    const auto told = client::moveNoticeFromEvent(event("sixm.powers.impact", json(s.impact("bob"))));
    const auto *hit = std::get_if<power::MoveImpact>(&told);
    check(hit && hit->radius == 8 && hit->hits.size() == 1 && hit->hits[0].by == 2 && hit->hits[0].kind == BodyKind::player && hit->hits[0].vy > 5, "an impact is read");
    check(s.book->use("hero", at(Move::slam), 1700) == "too-soon", "too soon");
    const auto no = client::moveNoticeFromEvent(event("sixm.powers.refused", json(s.heard("hero", "sixm.powers.refused").back())));
    check(std::get_if<power::MoveRefused>(&no) && std::get<power::MoveRefused>(no).why == "too-soon", "a refusal is read");
    for (const char *bad : {"{}", "{\"id\":1,\"move\":2,\"flags\":0,\"entity\":1,\"x\":0,\"y\":0,\"z\":0,\"r\":8,\"hits\":[{\"entity\":2}]}",
                            "{\"id\":1,\"move\":99,\"flags\":0,\"entity\":1,\"x\":0,\"y\":0,\"z\":0,\"r\":8,\"hits\":[]}"})
        check(std::holds_alternative<std::monostate>(client::moveNoticeFromEvent(event("sixm.powers.impact", bad))), std::string("dropped whole: ") + bad);
}
#endif

static void puttingDown() {
    // A long car (2.4 m to its bumper), whichever way it points: the player's body (0.45 m) and a gap stay free.
    for (const float way : power::putWays)
        for (float turned = 0; turned < 360; turned += 15) {
            const float d = power::putDistance(1.f, 2.4f, way + turned), a = (way + turned) * .01745329f;
            // The point of the box nearest to the player, who stands d away from its middle.
            const float x = std::max(0.f, std::abs(std::sin(a)) * d - 1.f), y = std::max(0.f, std::abs(std::cos(a)) * d - 2.4f);
            check(std::hypot(x, y) >= power::playerHalfM, "never onto the one who held it");
        }
    check(power::putDistance(1.f, 2.4f, 0) > 3.4f && power::putDistance(1.f, 2.4f, 90) < 2.1f, "no further than needed");
    for (float t = 0; t <= 1.f; t += .05f) {
        const auto p = power::putPath(t);
        check(p.down <= p.flat && (p.down < .3f || p.flat > .85f), "past the head before it comes down");
    }
    check(power::putPath(2).flat == 1 && power::putPath(2).down == 1, "and it arrives");
}
static void sight() {
    const char *why = "";
    const auto rank = [&](float d, float cam, float face, float high = 0) { return power::liftRank({d, cam, face, high}, why); };
    check(rank(2.f, 10, 170) && rank(.2f, 170, 10) && *rank(2.f, 10, 170) < *rank(.2f, 170, 10), "what the camera looks at goes first");
    check(rank(.2f, 95, 12).has_value(), "a tailgate at arm's length, the camera elsewhere");
    check(rank(.3f, 100, 90).has_value() && !rank(1.5f, 100, 90) && std::string(why).find("looks at it") != std::string::npos, "touched from the side, but not from a step away");
    check(!rank(2.6f, 0, 0) && std::string(why) == "too far" && !rank(1, 0, 0, 4), "out of reach");
}

int main() {
    try {
        rings();
#ifdef SIXM_POWERS_CLIENT
        notices();
#endif
        wire();
        throws();
        punching();
        whoMayNot();
        safeZones();
        slams();
        lifting();
        settings();
        sight();
        puttingDown();
    } catch (const std::exception &e) {
        std::cerr << "FAILED: " << e.what() << "\n";
        return 1;
    }
    std::cout << "POWER MOVE TESTS PASSED\n";
}
