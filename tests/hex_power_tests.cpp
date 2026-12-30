// The hexlord's powers without a game or a server: the request's words, the notices, the local records, and what the server
// decides (server/hex_powers.hpp): who may, how often, whom a bolt, a cage and a storm touch, who is told, and that nothing
// outlives its hero.
#include "server/hex_powers.hpp"
#include "adapters/larp/hex_records.hpp"
#ifdef SIXM_POWERS_CLIENT
#include "client/hex_link.hpp"
#include "client/powers_link.hpp"
#endif
#include <iostream>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>

using namespace sixm;
using namespace sixm::powers;
using hex::Ask;

static void check(bool ok, const std::string &what) {
    if (!ok) throw std::runtime_error(what);
}
static std::int64_t integer(const Value &v, const char *key) { const auto *f = v.find(key); return f ? f->as_int(-1) : -1; }
static double number(const Value &v, const char *key) { const auto *f = v.find(key); return f && f->is_number() ? f->as_number() : 1e9; }
static std::vector<std::string> words(const std::string &line) {
    std::istringstream in(line);
    std::vector<std::string> out;
    for (std::string w; in >> w;) out.push_back(w);
    return out;
}

struct City {
    struct P { Actor at; std::uint16_t has{power::hexPowers}; bool alive{true}, knows{true}, protectedNow{}, present{true}, lifting{}; std::uint32_t glow{hex::defaultGlow}; };
    std::map<std::string, P> players;
    std::map<std::uint64_t, Target> things;
    std::set<std::uint64_t> up, gone;
    std::map<std::uint64_t, std::string> claims;
    struct Said { std::string to, name; Value v; };
    std::vector<Said> said;
    std::vector<std::pair<std::string, int>> hurt;
    std::vector<Value> landed, changed;
    std::vector<power::Vec> opened;
    std::vector<Zone> zones;
    Hex settings{};
    std::unique_ptr<HexBook> book;
    std::uint64_t now{100000};
    std::uint32_t serial{};

    void open() {
        HexHooks x;
        auto &h = x.street;
        h.actor = [this](const std::string &s) -> std::optional<Actor> { return players.count(s) && players[s].present ? std::optional(players[s].at) : std::nullopt; };
        h.knows = [this](const std::string &s) { return players.count(s) && players[s].knows; };
        h.around = [this](const std::string &instance, float ax, float ay, float az, float r) {
            std::vector<Target> out;
            for (const auto &[s, p] : players)
                if (p.present && p.at.instance == instance && p.at.onFoot && std::hypot(p.at.x - ax, p.at.y - ay, p.at.z - az) <= r)
                    out.push_back({p.at.entity, BodyKind::player, p.at.x, p.at.y, p.at.z, 0, 0, 0, s});
            for (const auto &[e, t] : things)
                if (instance.empty() && std::hypot(t.x - ax, t.y - ay, t.z - az) <= r) out.push_back(t);
            return out;
        };
        h.find = [this](std::uint64_t e) -> std::optional<Target> { return things.count(e) ? std::optional(things[e]) : std::nullopt; };
        h.take = [this](const std::string &s, std::uint64_t e, std::uint32_t) {
            if (!things.count(e) || (claims.count(e) && claims[e] != s)) return false;
            things[e].owner = s;
            return true;
        };
        h.strike = [this](const std::string &a, const std::string &v, int d) {
            if (players[v].protectedNow || book->absorb(v, d, a, now)) return false;
            hurt.emplace_back(v, d);
            return true;
        };
        h.audience = [this](const std::string &instance, float ax, float ay, float) {
            std::vector<std::string> out;
            for (const auto &[s, p] : players)
                if (p.knows && p.at.instance == instance && std::hypot(p.at.x - ax, p.at.y - ay) <= hex::viewM) out.push_back(s);
            return out;
        };
        h.notice = [this](const std::string &s, const char *name, Value v) { said.push_back({s, name, std::move(v)}); };
        h.landed = [this](Value v) { landed.push_back(std::move(v)); };
        x.may = [this](const std::string &s, std::uint16_t which) { return players.count(s) && players[s].alive && players[s].knows && (players[s].has & which); };
        x.glow = [this](const std::string &s) { return players[s].glow; };
        x.viewers = [this] {
            std::vector<std::string> out;
            for (const auto &[s, p] : players) if (p.knows) out.push_back(s);
            return out;
        };
        x.safe = [this](const std::string &instance, float ax, float ay, float) {
            return instance.empty() && std::any_of(zones.begin(), zones.end(), [&](const Zone &z) { return std::hypot(z.x - ax, z.y - ay) <= z.radius; });
        };
        x.held = [this](std::uint64_t e) { return up.count(e) != 0; };
        x.holding = [this](const std::string &s) { return players[s].lifting; };
        x.banish = [this](std::uint64_t e) { gone.insert(e); return things.erase(e) != 0; };
        x.ahead = [this](const std::string &, const std::string &, power::Vec to, float) { opened.push_back(to); };
        x.changed = [this](Value v) { changed.push_back(std::move(v)); };
        book = std::make_unique<HexBook>(settings, std::move(x));
    }
    void add(const std::string &s, std::uint64_t e, float x, float y, std::uint16_t has = power::hexPowers) {
        players[s].at = {e, "", x, y, 0, 0, 0, true, 0};
        players[s].has = has;
    }
    void thing(std::uint64_t e, BodyKind k, float x, float y, std::string owner = "") { things[e] = {e, k, x, y, 0, 0, 0, 0, std::move(owner)}; }
    std::string ask(const std::string &s, Spell spell, float tx = 0, float ty = 0, float amount = 0) {
        const auto &a = players[s].at;
        return book->use(s, {spell, ++serial, a.x, a.y, a.z, 0, 0, tx, ty, 0, amount}, now);
    }
    void pass(std::uint64_t ms) { for (const auto end = now + ms; now < end;) now += 50, book->step(now); }
    std::vector<Value> heard(const std::string &s, const std::string &name, int kind = 0) {
        std::vector<Value> out;
        for (const auto &m : said)
            if (m.to == s && m.name == name && (!kind || integer(m.v, "kind") == kind)) out.push_back(m.v);
        return out;
    }
    std::vector<Value> bolt(const std::string &s) { const auto v = heard(s, "sixm.hex.bolt"); check(!v.empty(), "no bolt was told"); return v.back().find("hits")->as_array(); }
};

static void wire() {
    const Ask a{Spell::gate, 4000000000u, -5960.25f, 202.5f, 12.f, 90.f, -30.f, -5900.5f, 300.25f, 8.5f, 0.f};
    const auto back = hex::askFromWords(words(hex::askCommand(a)));
    check(back && back->spell == a.spell && back->serial == a.serial && back->x == a.x && back->tx == a.tx && back->ty == a.ty && back->tz == a.tz && back->pitch == a.pitch, "a request survives the wire");
    for (const auto &w : words(hex::askCommand({Spell::struck, 4294967295u, -999999, -999999, -99999, 1e4f, -1e4f, -999999, -999999, -99999, 500})))
        check(w.size() <= 32, "no word is longer than a command may have");
    for (const char *bad : {"hex-use", "hex-use 1 1 0 0 0 0 0 0 0 0", "hex-use 1 1 0 0 0 0 0 0 0 0 0 0", "hex-use 0 1 0 0 0 0 0 0 0 0 0", "hex-use 8 1 0 0 0 0 0 0 0 0 0",
                            "hex-use 1 1 nan 0 0 0 0 0 0 0 0", "hex-use 1 1 0 0 0 0 0 inf 0 0 0", "hex-use 1 1 0 0 0 0 0 1e30 0 0 0", "hex-use 1 -1 0 0 0 0 0 0 0 0 0",
                            "hex-use 7 1 0 0 0 0 0 0 0 0 501", "hex-use 7 1 0 0 0 0 0 0 0 0 -1", "hex-use 1 1 0x 0 0 0 0 0 0 0 0"})
        check(!hex::askFromWords(words(bad)), std::string("refused: ") + bad);
    check(hex::glowFrom("2BE07A") == hex::defaultGlow && hex::glowText(0x00ff01) == "00FF01" && !hex::glowFrom("#2BE07") && !hex::glowFrom("2BE07G") && !hex::glowFrom("-2BE07"), "colours");
    for (std::size_t i = 1; i <= hex::spells; ++i) {
        const auto s = Spell(i);
        check(hex::bitOf(s) == powers::bitOf(hex::spellNames[i]) && hex::costOf(s) > 0 && hex::cooldownOf(s) > 0, "every power has its name, its bit, its price");
    }
    check((power::hexPowers & 15) == 0 && (power::knownPowers & 15) == 15, "the older powers keep their bits");
}
static void settings() {
    std::string error;
    const auto d = parseSettings(Value::map({{"enabled", Value(true)}}), error);
    check(d && d->hex.on == power::hexPowers && !d->hex.cagePlayers && d->hex.gateM == 150, "the defaults: no player is ever held");
    const auto s = parseSettings(Value::map({{"enabled", Value(true)}, {"allow", Value::array({Value("flight"), Value("bolt")})}, {"glow", Value("112233")},
                                             {"hex", Value::map({{"cage_players", Value(true)}, {"ward", Value(300)}, {"gate_m", Value(60)}, {"damage", Value(5)}})}}), error);
    check(s && s->hex.on == power::bolt && s->hex.cagePlayers && s->hex.ward == 300 && s->hex.gateM == 60 && s->hex.damagePlayers == 5 && s->everyone.glow == 0x112233, "what the owner sets: " + error);
    for (const auto &bad : {Value::map({{"hex", Value::map({{"ward", Value(1)}})}}), Value::map({{"hex", Value::map({{"gate_m", Value(500)}})}}), Value::map({{"hex", Value::map({{"cage", Value(true)}})}}),
                            Value::map({{"glow", Value("green")}}), Value::map({{"hex", Value(true)}})})
        check(!parseSettings(bad, error), "refused: " + bad.to_string());
}
/// What a client is granted: the older one is told of nothing new.
static void grants() {
    std::vector<std::pair<std::string, Value>> told;
    Hooks h;
    h.character = [](const std::string &) { return std::string("c"); };
    h.alive = [](const std::string &) { return true; };
    h.running = [](const std::string &) { return 1u; };
    h.notice = [&](const std::string &s, const char *, Value v) { told.emplace_back(s, std::move(v)); };
    h.changed = [](Value) {};
    Settings s;
    s.enabled = true;
    Book b(s, h);
    b.setClient("old", true), b.setClient("new", true), b.setHexClient("new");
    std::string error;
    const auto g = parse(Value::map({{"session", Value("x")}, {"powers", Value::array({Value("flight"), Value("bolt"), Value("banish")})}, {"glow", Value("FF0000")}}), s, error);
    check(g && b.grant("r", "old", *g, 1) && b.grant("r", "new", *g, 1), "both get what their game knows: " + error);
    check(told.size() == 2 && integer(told[0].second, "powers") == 1 && !told[0].second.find("glow"), "a 0.2.48 client's grant is the one it always was");
    check(integer(told[1].second, "powers") == (1 | power::bolt | power::banish) && integer(told[1].second, "glow") == 0xFF0000, "and the new one's has the rest");
    check(!b.can("old", power::bolt) && b.can("new", power::bolt) && !b.can("new", power::ward) && b.can("old", power::flight), "who can");
    check(b.allowed("new") == PowerState::flying, "nothing new is in the shown state, which an old client reads");
#ifdef SIXM_POWERS_CLIENT
    const auto read = client::powerGrantFromEvent("{\"t\":\"event\",\"name\":\"sixm.powers.grant\",\"data\":" + told[1].second.to_string() + "}");
    check(read && read->powers == (1 | power::bolt | power::banish) && read->glow == 0xFF0000, "the client reads it");
    const auto before = client::powerGrantFromEvent("{\"t\":\"event\",\"name\":\"sixm.powers.grant\",\"data\":" + told[0].second.to_string() + "}");
    check(before && before->powers == 1 && before->glow == hex::defaultGlow, "and an older server's");
#endif
}
static void bolts() {
    City c;
    c.add("hero", 1, 0, 0), c.add("bob", 2, 0, 20, 0), c.add("old", 3, 0, 24, 0);
    c.players["old"].knows = false;
    c.thing(50, BodyKind::person, 0, 26, "bob"), c.thing(51, BodyKind::car, 0, 32), c.thing(52, BodyKind::person, 0, 60, "bob");
    c.open();
    check(c.ask("hero", Spell::bolt, 0, 19.6f).empty(), "a bolt");
    auto h = c.bolt("bob");
    check(h.size() == 3 && integer(h[0], "entity") == 2 && integer(h[1], "entity") == 50 && integer(h[2], "entity") == 51, "it jumps from body to body, past the client that could not show it");
    check(c.hurt.size() == 1 && c.hurt[0].first == "bob" && c.hurt[0].second == 20 && integer(h[1], "damage") == 35 && integer(h[2], "damage") == 60, "the first gets most");
    check(integer(h[0], "by") == 2 && integer(h[1], "by") == 2 && integer(h[2], "by") == 1 && c.things[51].owner == "hero", "each body is pushed by one game: its own, or the hero's when nobody runs it");
    check(c.heard("old", "sixm.hex.bolt").empty() && c.heard("hero", "sixm.hex.bolt").size() == 1 && c.landed.size() == 3, "who is told");
    check(c.ask("hero", Spell::bolt, 0, 19.6f) == "too-soon" && c.heard("hero", "sixm.hex.refused").size() == 1 && c.hurt.size() == 1, "not twice at once");
    c.pass(1000);
    check(c.ask("hero", Spell::bolt, 0, 19.6f).empty() && c.hurt.size() == 2 && integer(c.bolt("bob")[0], "ms") == 0, "hurt again, but not thrown down again");
    // Straight at the old client: the bolt ends there and hurts nobody.
    c.pass(4000);
    c.players["bob"].at.x = 40;
    const auto before = c.hurt.size();
    check(c.ask("hero", Spell::bolt, 0, 23.6f).empty() && c.bolt("hero").empty() && c.hurt.size() == before, "an older client stops it and is left alone");
    c.pass(1000);
    c.players["bob"].at = c.players["old"].at, c.players["bob"].at.entity = 2, c.players["old"].at.x = 90;
    c.players["bob"].protectedNow = true;
    check(c.ask("hero", Spell::bolt, 0, 23.6f).empty() && c.bolt("hero").empty(), "nor a protected player, and it does not jump on from one");
    c.players["bob"].at.x = 90;
    c.pass(4000);
    check(c.ask("hero", Spell::bolt, 0, 200).empty() && !c.bolt("hero").empty() && number(c.heard("hero", "sixm.hex.bolt").back(), "y") <= 60.1, "never further than 60 m");
    c.pass(20000);
    c.zones.push_back({0, 26, 0, 3});
    check(c.ask("hero", Spell::bolt, 0, 25.6f).empty() && c.bolt("hero").empty(), "nobody is hit in a safe zone");
    c.pass(1000);
    c.zones.push_back({0, 0, 0, 3});
    check(c.ask("hero", Spell::bolt, 0, 25.6f) == "safe-zone", "nor out of one");
}
static void refusals() {
    City c;
    c.add("hero", 1, 0, 0), c.add("bob", 2, 0, 30, 0);
    c.open();
    check(c.ask("bob", Spell::bolt, 0, 0) == "no-power" && c.ask("hero", Spell::gate, 0, 153) == "too-far" && c.ask("hero", Spell::gate, 0, 2) == "too-near" && c.ask("hero", Spell::cage, 0, 60) == "too-far" &&
          c.ask("hero", Spell::storm, 0, 90) == "too-far" && c.ask("hero", Spell::banish, 0, 30) == "nobody-there", "each says why");
    check(c.book->things() == 0 && c.ask("hero", Spell::cage, 0, 10).empty(), "and a refused one costs nothing");
    c.players["hero"].lifting = true;
    check(c.ask("hero", Spell::bolt, 0, 10) == "hands-full" && c.ask("hero", Spell::ward).empty(), "with something overhead only a ward");
    c.players["hero"].lifting = false, c.players["hero"].at.onFoot = false;
    check(c.ask("hero", Spell::bolt, 0, 10) == "in-a-car", "nor out of a car");
    c.players["hero"].at.onFoot = true, c.players["hero"].alive = false;
    check(c.ask("hero", Spell::bolt, 0, 10) == "no-power", "nor dead");
    c.players["hero"].alive = true;
    c.pass(2000);
    const auto said = c.said.size();
    int refused = 0;
    for (int i = 0; i < 500; ++i) refused += !c.ask("hero", Spell::bolt, 0, 10).empty();
    check(refused >= 498 && c.said.size() - said < 60, "a flood is dropped without an answer to each: " + std::to_string(c.said.size() - said));
    c.pass(1100);
    check(c.ask("hero", Spell::bolt, 0, 10).empty(), "and a second later all is well again");
    // Energy: a held key runs dry and comes back.
    City e;
    e.add("hero", 1, 0, 0);
    e.open();
    int went = 0;
    std::string why;
    for (int i = 0; i < 20; ++i, e.pass(1000)) if ((why = e.ask("hero", Spell::bolt, 0, 10)).empty()) ++went; else break;
    check(why == "no-energy" && went >= 7 && went <= 14 && integer(e.heard("hero", "sixm.hex.refused").back(), "left_ms") > 0, "energy: " + std::to_string(went) + " bolts");
    e.pass(3000);
    check(e.ask("hero", Spell::bolt, 0, 10).empty(), "and it comes back");
    // Two requests closer together on the line than they were made: a lagging player loses nothing.
    City l;
    l.add("hero", 1, 0, 0);
    l.open();
    (void)l.ask("hero", Spell::bolt, 0, 10);
    l.pass(550);
    check(l.ask("hero", Spell::bolt, 0, 10).empty(), "a request that came early by its line is let through");
    // Only what is allowed here.
    City o;
    o.settings.on = power::ward;
    o.add("hero", 1, 0, 0);
    o.open();
    check(o.ask("hero", Spell::bolt, 0, 10) == "off" && o.ask("hero", Spell::ward).empty(), "[powers] allow");
}
static void ward() {
    City c;
    c.add("hero", 1, 0, 0), c.add("bob", 2, 0, 20);
    c.open();
    check(!c.book->absorb("hero", 30, "bob", c.now) && c.ask("hero", Spell::ward).empty() && c.book->warded("hero"), "up");
    const auto up = c.heard("bob", "sixm.hex.show", hex::Shown::ward);
    check(up.size() == 1 && integer(up[0], "entity") == 1 && integer(up[0], "left_ms") == hex::wardMs && number(up[0], "share") == 1, "and everybody sees it");
    check(c.book->absorb("hero", 60, "bob", c.now) && std::abs(number(c.heard("bob", "sixm.hex.struck").back(), "share") - .6) < .01 && number(c.heard("bob", "sixm.hex.struck").back(), "y") == 20, "it takes a blow");
    c.pass(200);
    check(c.ask("bob", Spell::bolt, 0, 0).empty() && c.hurt.empty() && c.bolt("bob").empty(), "a bolt too: nobody is thrown");
    c.pass(200);
    const auto share = number(c.heard("bob", "sixm.hex.struck").back(), "share");
    check(c.ask("hero", Spell::struck, 0, 0, 20).empty() && number(c.heard("bob", "sixm.hex.struck").back(), "share") < share, "the hero's own street takes its part of it");
    c.pass(200);
    check(c.book->absorb("hero", 500, "bob", c.now) && !c.book->warded("hero") && integer(c.heard("bob", "sixm.hex.end").back(), "how") == hex::Ended::broken, "the last blow breaks it and goes no further");
    check(!c.book->absorb("hero", 5, "bob", c.now) && c.ask("hero", Spell::ward) == "too-soon", "then it is gone for a while");
    c.pass(8000);
    check(c.ask("hero", Spell::ward).empty(), "and there again");
    c.pass(300);
    check(c.ask("hero", Spell::ward).empty() && integer(c.heard("bob", "sixm.hex.end").back(), "how") == hex::Ended::away, "asked again: put away");
    c.pass(12000);
    (void)c.ask("hero", Spell::ward);
    c.pass(hex::wardMs + 200);
    check(integer(c.heard("bob", "sixm.hex.end").back(), "how") == hex::Ended::over, "its time is up");
    check(c.ask("bob", Spell::struck, 0, 0, 500).empty() && c.changed.size() == 6, "a blow without a ward is nothing; powers.changed on and off");
}
static void cage() {
    City c;
    c.add("hero", 1, 0, 0), c.add("bob", 2, 2, 20, 0), c.add("old", 3, 40, 20, 0);
    c.players["old"].knows = false;
    c.thing(50, BodyKind::person, 0, 22, "bob"), c.thing(51, BodyKind::car, 3, 24), c.thing(52, BodyKind::person, 0, 40, "bob"), c.thing(53, BodyKind::person, 1, 18, "old"), c.thing(54, BodyKind::person, -2, 20, "old");
    c.claims[54] = "old", c.up.insert(51 + 100);
    c.open();
    check(c.ask("hero", Spell::cage, 0, 20).empty(), "a cage");
    const auto in = [&] {
        std::set<std::int64_t> out;
        const auto shown = c.heard("bob", "sixm.hex.show", hex::Shown::cage);
        for (const auto &m : shown.back().find("members")->as_array()) out.insert(m.as_int());
        return out;
    };
    check(in() == std::set<std::int64_t>{50, 51, 53}, "people and cars inside, no player, and nobody a game runs that cannot hold them");
    check(c.things[50].owner == "bob" && c.things[53].owner == "hero" && c.things[51].owner == "hero", "held by the game that runs them");
    c.things.erase(50);  // died
    c.up.insert(51);     // lifted
    c.things[53].y = 45; // got out after all
    c.pass(500);
    check(in().empty(), "whoever is gone is let go, and never pulled back");
    c.pass(hex::cageMs);
    check(integer(c.heard("bob", "sixm.hex.end").back(), "how") == hex::Ended::over && c.book->things() == 1, "it ends (the aura stays)");
    // Only where the owner wants it, and never one who may not be hit.
    City p;
    p.settings.cagePlayers = true;
    p.add("hero", 1, 0, 0), p.add("bob", 2, 2, 20, 0), p.add("eve", 4, 3, 20, 0);
    p.players["eve"].protectedNow = true;
    p.open();
    (void)p.ask("hero", Spell::cage, 0, 20);
    const auto m = p.heard("bob", "sixm.hex.show", hex::Shown::cage).back().find("members")->as_array();
    check(m.size() == 1 && m[0].as_int() == 2, "cage_players");
    p.pass(1000);
    check(p.heard("bob", "sixm.hex.show", hex::Shown::cage).back().find("members")->as_array().size() == 1, "a held player stays a member");
    // A crowd: bounded.
    City crowd;
    crowd.add("hero", 1, 0, 0);
    for (std::uint64_t i = 0; i < 80; ++i) crowd.thing(100 + i, BodyKind::person, float(i % 9) - 4, 20 + float(i / 9) - 4);
    crowd.open();
    (void)crowd.ask("hero", Spell::cage, 0, 20);
    check(crowd.heard("hero", "sixm.hex.show", hex::Shown::cage).back().find("members")->as_array().size() == hex::cageMost, "never more than a record holds");
}
static void gate() {
    City c;
    c.add("hero", 1, 0, 0), c.add("bob", 2, 0, 140, 0);
    c.open();
    check(!c.book->stepped("hero", 0, 100, 0, c.now), "no gate, no step");
    check(c.ask("hero", Spell::gate, 0, 100).empty() && c.opened.size() == 1 && c.opened[0].y == 100, "a gate, and the street at its exit is filled");
    check(!c.book->stepped("hero", 0, 1, 0, c.now) && !c.book->stepped("hero", 0, 80, 0, c.now) && c.book->stepped("hero", 2, 103, 5, c.now + 900), "it is a step only near the exit");
    check(!c.book->stepped("hero", 0, 100, 0, c.now + 950), "and only one");
    const auto g = c.heard("bob", "sixm.hex.show", hex::Shown::gate);
    check(g.size() == 1 && number(g[0], "ty") == 100 && number(g[0], "y") == 0, "both ends are told");
    c.pass(5000);
    (void)c.ask("hero", Spell::gate, 0, 60);
    check(!c.book->stepped("hero", 0, 60, 0, c.now + hex::gatePassMs + 1), "too late is no step");
    // A gate of a few metres: standing at its entrance is not the exit.
    c.pass(8000);
    check(c.ask("hero", Spell::gate, 0, 6).empty() && !c.book->stepped("hero", 0, 1, 0, c.now) && c.book->stepped("hero", 0, 5.5f, 0, c.now), "a short one");
}
static void storm() {
    City c;
    c.add("hero", 1, 0, 30), c.add("bob", 2, 3, 28, 0);
    c.thing(50, BodyKind::person, 2, 32, "bob"), c.thing(51, BodyKind::car, -4, 30), c.thing(52, BodyKind::person, 0, 60, "bob");
    c.open();
    check(c.ask("hero", Spell::storm, 0, 30).empty(), "a storm, also over its own hero");
    c.pass(hex::stormMs + 200);
    const auto strokes = c.heard("bob", "sixm.hex.bolt");
    check(strokes.size() >= 13 && strokes.size() <= 15, "a stroke now and then: " + std::to_string(strokes.size()));
    std::map<std::int64_t, int> struck;
    for (const auto &s : strokes) {
        check(integer(s, "storm") > 0 && std::hypot(number(s, "x"), number(s, "y") - 30) <= hex::stormRadiusM + .1 && s.find("hits")->as_array().size() <= 1, "each inside it, one body at most");
        for (const auto &h : s.find("hits")->as_array()) ++struck[integer(h, "entity")];
    }
    check(!struck.count(1) && !struck.count(52) && struck.count(2) && struck.count(50) && struck.count(51) && struck[2] <= 6, "whoever is inside, never the hero, never without a rest");
    check(integer(c.heard("bob", "sixm.hex.end").back(), "kind") == hex::Shown::storm, "and it ends");
    // A server that stood still does not make up for the strokes.
    c.pass(12000);
    (void)c.ask("hero", Spell::storm, 0, 30);
    const auto before = c.heard("bob", "sixm.hex.bolt").size();
    c.now += 3000, c.book->step(c.now), c.book->step(c.now);
    check(c.heard("bob", "sixm.hex.bolt").size() - before <= 1, "none are made up for");

    // A stroke that breaks a ward takes the ward out of the list the storm is in, and goes on to the next body: still this hero's.
    City w;
    w.settings.ward = 10;
    w.add("bob", 2, 0, 30), w.add("hero", 1, 0, 0), w.add("other", 3, 0, -5);
    for (int i = 0; i < 3; ++i) w.thing(50 + i, BodyKind::person, float(i - 1), 32, "bob");
    w.open();
    w.pass(100);
    check(w.ask("bob", Spell::ward).empty() && w.ask("hero", Spell::storm, 0, 30).empty() && w.ask("other", Spell::storm, 0, -40).empty(), "a ward, then two storms");
    std::size_t onward = 0;  // bodies struck by the stroke that broke it
    for (const auto until = w.now + hex::stormMs + 200; w.now < until;) {
        const bool up = w.book->warded("bob");
        const auto before = w.landed.size();
        w.pass(50);
        if (up && !w.book->warded("bob")) onward = w.landed.size() - before;
    }
    check(onward == 1, "the ward broke (" + std::string(w.book->warded("bob") ? "no" : "yes") + "), and the same stroke went on to " + std::to_string(onward) + " of " + std::to_string(w.landed.size()));
    for (const auto &l : w.landed) check(l.find("session")->as_string() == "hero", "struck in the name of " + std::string(l.find("session")->as_string()));
    check(w.heard("bob", "sixm.hex.end", hex::Shown::storm).size() == 2, "and both storms end");
}
static void banish() {
    City c;
    c.add("hero", 1, 0, 0), c.add("ann", 4, 5, 0), c.add("bob", 2, 0, 20, 0);
    c.thing(50, BodyKind::person, 10, 20, "bob"), c.thing(51, BodyKind::car, -10, 20);
    c.open();
    check(c.ask("hero", Spell::banish, 0, 19.7f) == "nobody-there" && c.ask("hero", Spell::banish, -10, 19) == "nobody-there", "never a player, never a car");
    check(c.ask("hero", Spell::banish, 10, 19.8f).empty() && c.ask("ann", Spell::banish, 10, 19.8f) == "nobody-there", "a person, by one hero");
    c.pass(400);
    check(c.gone.empty(), "the portal opens first");
    c.pass(500);
    check(c.gone == std::set<std::uint64_t>{50} && c.landed.size() == 1, "then the person is gone");
    c.pass(3000);
    check(c.gone.size() == 1 && c.book->banished == 1 && integer(c.heard("bob", "sixm.hex.end").back(), "kind") == hex::Shown::banish, "once");
}
static void viewers() {
    City c;
    c.add("hero", 1, 0, 0), c.add("bob", 2, 0, 20, 0), c.add("far", 3, 0, 400, 0), c.add("old", 5, 0, 10, 0), c.add("inside", 6, 0, 5, 0);
    c.players["old"].knows = false, c.players["inside"].at.instance = "home", c.players["hero"].glow = 0x123456;
    c.open();
    c.pass(200);
    check(c.heard("bob", "sixm.hex.show", hex::Shown::aura).size() == 1 && integer(c.heard("bob", "sixm.hex.show").back(), "glow") == 0x123456, "who is near sees who is one, in his colour");
    (void)c.ask("hero", Spell::ward), (void)c.ask("hero", Spell::cage, 0, 20);
    c.pass(3000);
    check(c.heard("far", "sixm.hex.show").empty() && c.heard("inside", "sixm.hex.show").empty() && c.heard("old", "sixm.hex.show").empty(), "not from afar, not in another instance, never an older client");
    // The late joiner.
    c.add("late", 7, 10, 10, 0);
    c.pass(200);
    const auto w = c.heard("late", "sixm.hex.show", hex::Shown::ward), g = c.heard("late", "sixm.hex.show", hex::Shown::cage);
    check(w.size() == 1 && g.size() == 1 && c.heard("late", "sixm.hex.show", hex::Shown::aura).size() == 1, "who comes later sees what stands");
    check(integer(w[0], "since_ms") >= 3000 && integer(w[0], "left_ms") <= 7000 && integer(w[0], "serial") == 0, "as old as it is");
    // Away and back.
    c.players["bob"].at.y = 300;
    c.pass(200);
    check(c.heard("bob", "sixm.hex.end").size() == 3 && integer(c.heard("bob", "sixm.hex.end").back(), "how") == hex::Ended::gone, "who goes away loses them");
    c.players["bob"].at.y = 20;
    c.pass(200);
    check(c.heard("bob", "sixm.hex.show", hex::Shown::cage).size() == 2, "and gets them back");
    // A body change: what ended meanwhile is told all the same.
    c.players["bob"].present = false;
    c.pass(200);
    const auto ends = c.heard("bob", "sixm.hex.end").size();
    c.players["hero"].alive = false;
    c.pass(200);
    check(c.book->things() == 0 && c.heard("bob", "sixm.hex.end").size() == ends + 3 && integer(c.heard("late", "sixm.hex.end").back(), "how") == hex::Ended::gone, "all of it ends with its hero");
    c.players["hero"].alive = true, c.players["bob"].present = true;
    c.pass(20000);
    for (const char *how : {"instance", "hero", "leaves"}) {
        (void)c.ask("hero", Spell::ward), (void)c.ask("hero", Spell::storm, 0, 20);
        check(c.book->things() == 3, std::string("standing before: ") + how);
        if (how == std::string("instance")) c.players["hero"].at.instance = "home";
        else if (how == std::string("hero")) c.players["hero"].has = 0;
        else c.players.erase("hero"), c.book->forget("hero", c.now);
        c.book->step(c.now += 50);
        check(c.book->things() == 0, std::string("gone after: ") + how);
        if (c.players.count("hero")) c.players["hero"].at.instance.clear(), c.players["hero"].has = power::hexPowers;
        c.pass(25000);
    }
    const auto quiet = c.said.size();
    c.pass(3000);
    check(c.said.size() == quiet, "nothing is said when nothing happens");
}
/// The local records and the client's reading of the notices.
static void records() {
    larp::HexAsksV1 asks;
    asks.epoch = 5;
    larp::HexAskReader r;
    int got = 0;
    r.read(asks, asks.asks, [&](const auto &) { ++got; });
    for (int i = 0; i < 3; ++i) asks.add({0, std::uint8_t(Spell::bolt)});
    r.read(asks, asks.asks, [&](const auto &) { ++got; });
    r.read(asks, asks.asks, [&](const auto &) { ++got; });
    check(got == 3, "each ask once");
    larp::HexShownV1 s;
    s.epoch = 5, s.stamp = 1000;
    check(s.validFor(5, 2000) && !s.validFor(5, 3100) && !s.validFor(6, 2000) && !s.validFor(5, 900), "old state is no state");
    s.count = 65;
    check(!s.validFor(5, 2000), "nor one that does not fit");
#ifdef SIXM_POWERS_CLIENT
    City c;
    c.add("hero", 1, 0, 0), c.add("bob", 2, 0, 20, 0);
    c.thing(50, BodyKind::person, 0, 24, "bob");
    c.open();
    (void)c.ask("hero", Spell::bolt, 0, 19.7f), (void)c.ask("hero", Spell::cage, 0, 22), (void)c.ask("hero", Spell::cage, 0, 22), (void)c.ask("hero", Spell::ward);
    (void)c.book->absorb("hero", 10, "bob", c.now);
    c.pass(12000);
    std::set<std::size_t> kinds;
    const auto event = [](const std::string &name, const std::string &data) { return "{\"t\":\"event\",\"name\":\"" + name + "\",\"data\":" + data + "}"; };
    for (const auto &m : c.said) {
        const auto read = client::hexNoticeFromEvent(event(m.name, m.v.to_string()));
        check(read.index() != 0, "the client reads what the server says: " + m.name + " " + m.v.to_string());
        kinds.insert(read.index());
        if (const auto *b = std::get_if<hex::Bolt>(&read)) check(b->hits.size() == 2 && b->hits[0].entity == 2 && b->hits[0].by == 2 && b->hits[1].damage == 35 && b->glow == hex::defaultGlow, "a bolt");
        if (const auto *g = std::get_if<hex::Shown>(&read); g && g->kind == hex::Shown::cage && g->leftMs == hex::cageMs) check(g->members == std::vector<std::uint64_t>{50} && g->radius == hex::cageRadiusM && g->y == 22, "a cage");
    }
    check(kinds.size() == 6, "all six kinds of notice");
    for (const char *bad : {"{}", "[]", "{\"id\":1}", "{\"id\":1,\"entity\":1,\"storm\":0,\"serial\":1,\"glow\":1,\"x\":1e9,\"y\":0,\"z\":0,\"hits\":[]}",
                            "{\"id\":1,\"entity\":1,\"storm\":0,\"serial\":1,\"glow\":1,\"x\":1,\"y\":0,\"z\":0,\"hits\":[1]}", "{\"id\":1,\"entity\":1,\"storm\":0,\"serial\":1,\"glow\":1,\"x\":1,\"y\":0,\"z\":0,\"hits\":[{},{},{},{}]}"})
        check(!client::hexNoticeFromEvent(event("sixm.hex.bolt", bad)).index(), std::string("dropped whole: ") + bad);
    check(!client::hexNoticeFromEvent(event("sixm.hex.own", "{\"energy\":5,\"cooling_ms\":[1]}")).index() && !client::hexNoticeFromEvent(event("sixm.hex.new", "{}")).index() &&
          !client::hexNoticeFromEvent(event("sixm.hex.show", "{\"id\":1,\"entity\":1,\"kind\":9}")).index(), "and what a later server may say");
#endif
}

int main() {
    const std::pair<const char *, void (*)()> all[] = {{"wire", wire}, {"settings", settings}, {"grants", grants}, {"bolts", bolts}, {"refusals", refusals}, {"ward", ward},
                                                      {"cage", cage}, {"gate", gate}, {"storm", storm}, {"banish", banish}, {"viewers", viewers}, {"records", records}};
    int failed = 0;
    for (const auto &[name, run] : all) try {
            run();
            std::cout << "[ ok ] " << name << "\n";
        } catch (const std::exception &e) {
            std::cout << "[FAIL] " << name << ": " << e.what() << "\n";
            ++failed;
        }
    return failed != 0;
}
