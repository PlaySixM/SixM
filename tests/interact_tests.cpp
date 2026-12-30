// msix.interact without a game or a server: the server's book (server/interact.hpp), the client's record and command
// (client/interact_link.hpp), which prompt shows (adapters/larp/interact_records.hpp) and key taps between two frames
// (adapters/larp/key_taps.hpp, context_key.hpp).
#include "adapters/larp/context_key.hpp"
#include "adapters/larp/interact_records.hpp"
#include "adapters/larp/key_taps.hpp"
#include "server/interact.hpp"
#ifdef SIXM_INTERACT_CLIENT
#include "client/interact_link.hpp"
#endif
#include <iostream>
#include <stdexcept>
#include <vector>

using namespace sixm;
using interact::Value;

static void check(bool ok, const std::string &what) {
    if (!ok) throw std::runtime_error(what);
}

struct World {
    struct Player { interact::Where at; std::string character; std::uint64_t entity{}; bool alive{true}; };
    std::map<std::string, Player> players;
    std::map<std::uint64_t, interact::Where> npcs;
    std::map<std::string, std::uint32_t> resources{{"shop", 1}, {"other", 1}};
    struct Sent { std::string session, name; Value data; };
    std::vector<Sent> sent;
    std::vector<Value> used;
    interact::Book book{hooks()};

    interact::Hooks hooks() {
        interact::Hooks h;
        h.player = [this](const std::string &s) -> std::optional<interact::Where> {
            const auto it = players.find(s);
            return it == players.end() || it->second.character.empty() ? std::nullopt : std::optional(it->second.at);
        };
        h.able = [this](const std::string &s) { return players.at(s).alive; };
        h.entityOf = [this](const std::string &s) { const auto it = players.find(s); return it == players.end() ? 0 : it->second.entity; };
        h.character = [this](const std::string &s) { const auto it = players.find(s); return it == players.end() ? std::string() : it->second.character; };
        h.npc = [this](std::uint64_t e) -> std::optional<interact::Where> {
            const auto it = npcs.find(e);
            return it == npcs.end() ? std::nullopt : std::optional(it->second);
        };
        h.running = [this](const std::string &r) { const auto it = resources.find(r); return it == resources.end() ? 0u : it->second; };
        h.notice = [this](const std::string &s, const char *n, Value v) { sent.push_back({s, n, std::move(v)}); };
        h.used = [this](Value v) { used.push_back(std::move(v)); };
        return h;
    }
    World() {
        players["1"] = {{0, 0, 0, ""}, "c1", 101};
        players["2"] = {{5, 0, 0, ""}, "c2", 102};
        npcs[900] = {1, 0, 0, ""};
        book.setClient("1", true);
        book.setClient("2", true);
    }
    std::uint32_t lastN() const { return std::uint32_t(sent.back().data.find("n")->as_int()); }
};

static Value options(std::initializer_list<std::pair<const char *, const char *>> list) {
    Value::Array a;
    for (auto [id, label] : list) a.push_back(Value::map({{"id", Value(id)}, {"label", Value(label)}}));
    return Value(std::move(a));
}
static Value base(Value opts = options({{"buy", "Buy"}})) {
    return Value::map({{"session", Value("1")}, {"id", Value("p")}, {"options", std::move(opts)}});
}
static interact::Prompt prompt(Value v) {
    std::string error;
    auto p = interact::parse(v, error);
    check(p.has_value(), "parses: " + error);
    return *p;
}
static Value at(Value v, double x, double radius = 2) {
    v.set("x", Value(x)); v.set("y", Value(0.)); v.set("z", Value(0.)); v.set("radius", Value(radius));
    return v;
}
static Value npcPrompt(std::int64_t e = 900) { Value v = base(); v.set("entity", Value(e)); return v; }

static void parse() {
    const auto refused = [](Value v, const char *part) {
        std::string error;
        check(!interact::parse(v, error) && error.find(part) != std::string::npos, std::string("refused for ") + part + ", said: " + error);
    };
    const auto p = prompt(npcPrompt());
    check(p.radius == 2.2 && p.height == 2.5 && p.vehicle == 0 && p.target == interact::Prompt::Target::npc, "defaults");
    refused(base(), "exactly one");
    { Value v = at(npcPrompt(), 1); refused(v, "exactly one"); }
    { Value v = npcPrompt(); v.set("radius", Value(11)); refused(v, "0.5-10"); }
    check(prompt(at(base(), 1, 60)).radius == 60, "a place reaches 60 m");
    { Value v = base(options({})); v.set("entity", Value(1)); refused(v, "1 to 4"); }
    refused(at(base(options({{"a", "A"}, {"a", "B"}})), 1), "two options");
    refused(at(base(options({{"a", ""}})), 1), "label");
    refused(at(base(options({{"a", "12345678901234567890123456789012345678901"}})), 1), "label");
    const auto keyed = [](const char *a, const char *b) {
        Value v = options({{"a", "A"}, {"b", "B"}});
        Value::Array list = v.as_array();
        if (a) list[0].set("key", Value(a));
        if (b) list[1].set("key", Value(b));
        return at(base(Value(std::move(list))), 1);
    };
    refused(keyed("E", "E"), "the key \"E\"");
    refused(keyed("F", nullptr), "\"E\", \"G\", \"B\"");
    refused(keyed("EG", nullptr), "\"E\", \"G\", \"B\"");
    check(prompt(keyed(nullptr, "B")).options[1].key == "B" && prompt(keyed(nullptr, "B")).options[0].key.empty(), "an option's own key");
    { Value v = at(base(), 1); v.set("colour", Value("red")); refused(v, "unknown field"); }
    { Value v = at(base(), 1); v.set("vehicle", Value("only")); check(prompt(v).vehicle == 2, "vehicle only"); }
    { Value v = base(); v.set("models", Value::array({Value("prop_am_atm_fleeca_01a")})); check(prompt(v).models.size() == 1, "models"); }
}

static void book() {
    World w;
    // An older client: false, no error, nothing sent.
    w.book.setClient("2", false);
    { const auto r = w.book.show("shop", "2", prompt(npcPrompt())); check(!r.ok && r.error.empty() && w.sent.empty(), "older client"); }
    check(w.book.show("shop", "1", prompt(npcPrompt())).ok && w.sent.size() == 1, "shown");
    const auto n = w.lastN();
    check(w.book.show("shop", "1", prompt(npcPrompt())).ok && w.sent.size() == 1, "unchanged is not sent again");
    { Value v = base(options({{"buy", "Confirm  $85,000"}})); v.set("entity", Value(900));
      check(w.book.show("shop", "1", prompt(v)).ok && w.lastN() == n && w.sent.size() == 2, "replaced in place"); }
    check(!w.book.use("1", n, "buy", "Buy", 0).ok && w.used.empty(), "a press on the old words confirms nothing");
    check(w.book.use("1", n, "buy", "Confirm  $85,000", 1).ok && w.used.size() == 1, "taken");
    check(w.used[0].find("resource")->as_string() == "shop" && w.used[0].find("option")->as_string() == "buy" &&
              w.used[0].find("entity")->as_int() == 900 && w.used[0].find("session")->as_string() == "1", "what interact.used says");
    // Another resource's prompt with the same id is its own.
    check(w.book.show("other", "1", prompt(at(base(), 1))).ok && w.lastN() != n, "same id, other resource");
    check(w.book.hide("other", "1", "p") && !w.book.hide("other", "1", "p") && w.book.shown("1") == 1, "hide only its own");
    // A dead NPC cannot be shown a prompt; the limit is an error.
    check(!w.book.show("shop", "1", prompt(npcPrompt(901))).ok, "no such NPC");
    for (int i = 0; i < 15; ++i) { Value v = at(base(), 1); v.set("id", Value("p" + std::to_string(i))); check(w.book.show("shop", "1", prompt(v)).ok, "up to 16"); }
    { Value v = at(base(), 1); v.set("id", Value("more")); check(!w.book.show("shop", "1", prompt(v)).error.empty(), "the 17th is an error"); }
    check(w.book.hide("shop", "1", "") && w.book.shown("1") == 0, "hide all");
}

static void use() {
    World w;
    check(w.book.show("shop", "1", prompt(at(base(), 4.9))).ok, "shown");  // radius 2 + 3 m slack
    auto n = w.lastN();
    check(w.book.use("1", n, "buy", "Buy", 0).ok, "within the slack: a late position is no fault");
    w.players["1"].at.x = -0.2;
    check(!w.book.use("1", n, "buy", "Buy", 1).ok, "too far on foot");
    w.players["1"].at.speed = 10;
    check(w.book.use("1", n, "buy", "Buy", 2).ok, "moving fast: more slack");
    w.players["1"].at.speed = 0;
    w.players["1"].at.x = 4;
    w.players["1"].alive = false;
    check(!w.book.use("1", n, "buy", "Buy", 3).ok, "dead");
    w.players["1"].alive = true;
    check(!w.book.use("2", n, "buy", "Buy", 3).ok, "somebody else's prompt");
    check(!w.book.use("1", n, "sell", "Buy", 1003).ok, "an option it never had");
    for (int i = 0; i < 4; ++i) (void)w.book.use("1", n, "buy", "Buy", 1004);
    check(!w.book.use("1", n, "buy", "Buy", 1005).ok, "the sixth press within a second");
    check(w.book.use("1", n, "buy", "Buy", 2100).ok, "and then again");
    w.resources.erase("shop");
    check(!w.book.use("1", n, "buy", "Buy", 4000).ok, "its resource stopped");
    // A shop in a vehicle: 12 m of slack. Another instance: never.
    w.resources["shop"] = 1;
    Value v = at(base(), 20, 6);
    v.set("vehicle", Value(true));
    check(w.book.show("shop", "1", prompt(v)).ok, "vehicle prompt");
    n = w.lastN();
    check(w.book.use("1", n, "buy", "Buy", 6000).ok, "16 m from a 6 m place in a vehicle");
    Value who = base();
    who.set("id", Value("who"));
    who.set("player", Value("2"));
    check(w.book.show("shop", "1", prompt(who)).ok && w.sent.back().data.find("entity")->as_string() == "102", "a player target");
    n = w.lastN();
    w.players["2"].at.instance = "flat";
    check(!w.book.use("1", n, "buy", "Buy", 8000).ok, "the other player went into a flat");
}

static void gone() {
    World w;
    check(w.book.show("shop", "1", prompt(npcPrompt())).ok, "shown");
    w.npcs.erase(900);
    w.book.update(1000);
    check(w.book.shown("1") == 1, "one look without the NPC is not gone");
    w.npcs[900] = {1, 0, 0, ""};
    w.book.update(2000);
    w.npcs.erase(900);
    w.book.update(3000); w.book.update(3100); w.book.update(4000);
    check(w.book.shown("1") == 1, "the count starts again");
    w.book.update(5000);
    check(w.book.shown("1") == 0 && w.sent.back().name == "sixm.interact.hide", "gone after three looks");
    check(w.book.show("shop", "1", prompt(at(base(), 1))).ok, "shown");
    w.resources["shop"] = 2;
    w.book.update(6000);
    check(w.book.shown("1") == 0, "its resource restarted");
    check(w.book.show("shop", "1", prompt(at(base(), 1))).ok, "shown");
    w.players["1"].character = "c9";
    w.book.update(7000);
    check(w.book.shown("1") == 0 && w.sent.back().data.find("n")->as_int() == 0, "another character");
    w.book.keys("1", {{"city", "F4"}});
    check(w.book.pageKey("1", "city") == "F4" && w.book.pageKey("1", "homes").empty() && w.book.pageKey("9", "city").empty(), "page keys");
    w.book.setClient("1", false);
    check(!w.book.show("shop", "1", prompt(at(base(), 1))).ok && w.book.pageKey("1", "city").empty(), "left");
}

static void react() {
    World w;
    w.players["3"] = {{60, 0, 0, ""}, "c3", 103};
    w.book.setClient("3", true);
    check(w.book.react("1", 900, "greet") && w.sent.size() == 2, "both players near see it, the far one not");
    check(w.sent[0].data.find("to")->as_string() == "101" && w.sent[0].data.find("entity")->as_string() == "900", "to whom");
    check(!w.book.react("1", 901, "greet") && w.sent.size() == 2, "no such NPC");
}

/// Who a person turns to: what the server says (face, attend), and what the game makes of it.
static void face() {
    World w;
    const auto said = [&](std::size_t from, const char *kind) {
        std::string to;
        for (std::size_t i = from; i < w.sent.size(); ++i)
            if (w.sent[i].name == "sixm.interact.react" && w.sent[i].data.find("kind")->as_string() == kind) to += w.sent[i].data.find("to")->as_string() + " ";
        return to;  // twice each: both players are near
    };
    w.players["2"].at.x = 30;
    w.book.setClient("2", true);
    check(w.book.show("shop", "1", prompt(npcPrompt())).ok, "shown");
    const auto n = w.lastN();
    for (int t = 1000; t < 9000; t += 100) w.book.update(t);
    check(said(0, "face").empty() && said(0, "attend").empty(), "a prompt alone turns nobody's head");
    auto from = w.sent.size();
    check(w.book.use("1", n, "buy", "Buy", 9000).ok && said(from, "face") == "101 101 ", "every press turns them");
    from = w.sent.size();
    for (int t = 9000; t < 17500; t += 100) w.book.update(t);
    check(said(from, "attend") == "101 101 101 101 " && said(from, "face").empty(), "and they stay the player's while the prompt is open: " + said(from, "attend"));
    // Away and back: the same prompt opens on the player's screen again.
    w.players["1"].at.x = 8;
    w.book.update(18000);
    w.players["1"].at.x = 0;
    from = w.sent.size();
    w.book.update(18600);
    check(said(from, "face") == "101 101 ", "back at the prompt");
    // Another player comes: no turn before they use it, then theirs; when they go it is the first one's again.
    w.players["2"].at.x = 2;
    check(w.book.show("shop", "2", prompt(npcPrompt())).ok, "shown to the other");
    const auto m = w.lastN();
    from = w.sent.size();
    check(w.book.react("2", 900, "greet"), "greeted");
    w.book.update(19200);
    check(said(from, "face").empty(), "a greeting takes nobody away");
    check(w.book.use("2", m, "buy", "Buy", 19300).ok && said(from, "face") == "102 102 ", "who used it last");
    w.players["2"].at.x = 12;
    from = w.sent.size();
    w.book.update(20000);
    check(said(from, "face") == "101 101 ", "the one still there");
    check(w.book.react("1", 900, "bye"), "bye");
    from = w.sent.size();
    for (int t = 20500; t < 30000; t += 100) w.book.update(t);
    check(w.sent.size() == from, "after a goodbye they go their own way");

    using A = larp::InteractAttention;
    using R = larp::InteractReact;
    check(!A::off(1, 0, 2, 0) && !A::off(1, 0, 1, 1.6f) && A::off(1, 0, 1, 1.9f) && A::off(1, 0, -2, 0) && !A::off(1, 0, 0.1f, 0.1f), "more than 60 degrees off");
    A a;
    std::uint64_t to = 0;
    const auto due = [&](std::uint64_t now, bool turns) { bool any = false; a.each(now, [&](const A::One &o) { any = true; to = o.to; return turns; }); return any; };
    a.hear(R::greet, 900, 101, 1000);
    check(!due(2900, true) && due(3000, true) && to == 101 && !due(4900, true) && due(5000, false) && due(5100, false), "turned at most every two seconds");
    a.hear(R::greet, 900, 102, 6000);
    check(due(8000, false) && to == 101, "a greeting to another is a look aside");
    a.hear(R::face, 900, 102, 8000);
    check(due(10000, false) && to == 102, "the server names the player");
    a.hear(R::attend, 900, 102, 15000);
    check(due(22900, false) && !due(23000, false), "nothing more is said: they go their own way");
    a.hear(R::face, 900, 102, 24000);
    a.hear(R::bye, 900, 102, 24100);
    check(!due(27000, true), "bye");
    for (std::uint64_t e = 1; e <= 20; ++e) a.hear(R::face, e, 101, 30000 + e);
    int count = 0;
    a.each(33000, [&](const A::One &) { ++count; return false; });
    check(count == 8, "eight people at once");
}

/// No prompt and no key on a dark screen, dead, down or before the player is placed.
static void hidden() {
    using larp_input::promptsHidden;
    constexpr auto none = std::nullopt;
    check(!promptsHidden(false, false, false, false, false, false), "in the world");
    check(promptsHidden(true, false, false, false, false, false) && promptsHidden(false, true, false, false, false, false) &&
              promptsHidden(false, false, true, false, false, false), "the teleport's dark screen, a placement, down");
    check(promptsHidden(false, false, false, true, false, false) && promptsHidden(false, false, false, false, true, false) &&
              promptsHidden(false, false, false, false, false, true), "dead, faded out, fading");
    check(!promptsHidden(false, false, false, none, none, none), "a native that does not answer hides nothing");
    check(promptsHidden(false, false, false, false, false, false, true), "the game's pause menu or map");
}

static void pick() {
    using P = larp::InteractPick;
    P p;
    const P::Me me{0, 0, 0, 1, 0, false};
    const auto frame = [&](const P::Me &m, float ax, float ay, float bx, float by, std::uint32_t vehicle = 0) {
        p.begin();
        p.offer(m, 1, ax, ay, 0, 2.2f, 2.5f, vehicle);
        p.offer(m, 2, bx, by, 0, 2.2f, 2.5f, vehicle);
        return p.end();
    };
    check(frame(me, 1.9f, 0, 1.2f, 0) == 2, "the nearest");
    p.clear();
    check(frame(me, 1.5f, 0, 0, 1.3f) == 1, "the one faced, though the other is a little nearer");
    check(frame(me, 1.5f, 0, 1.2f, 0.1f) == 1, "it stays while the other is only a little better");
    check(frame(me, 2.1f, 0, 1.f, 0) == 2, "and changes when the other clearly is");
    p.clear();
    check(frame(me, -1.5f, 0, 9, 9) == 0, "behind the player");
    check(frame(me, -0.5f, 0, 9, 9) == 1, "right beside: facing does not matter");
    p.clear();
    check(frame(me, 2.4f, 0, 9, 9) == 0, "outside the radius");
    check(frame(me, 2.1f, 0, 9, 9) == 1 && frame(me, 2.4f, 0, 9, 9) == 1, "inside, then a step back: it stays");
    check(frame(me, 2.7f, 0, 9, 9) == 0, "and goes");
    P::Me car = me;
    car.vehicle = true;
    check(frame(car, 1, 0, 9, 9) == 0, "on foot only");
    check(frame(car, -1.5f, 0, 9, 9, 1) == 1, "both; in a car facing does not matter");
    check(frame(me, 1, 0, 9, 9, 2) == 0, "only in a vehicle");
    p.begin();
    check(!p.offer(me, 1, 1, 0, 4, 2.2f, 2.5f, 0), "a floor above");
    p.clear();
    p.begin();
    check(p.offer(me, 1, -9, 0, 0, 10.f, 8.f, 0), "in a circle to stand in (a race start) the way they face does not matter");
    check(!p.offer(me, 2, -9, 0, 0, 35.f, 12.f, 0), "but it does at a place that stands for a person");
}

/// 12-24: "Buy" stayed on screen while the supplier fought and lay on the ground.
static void calm() {
    using C = larp::InteractCalm;
    using W = C::Why;
    const auto after = [](C::Mood m, std::uint64_t from, std::uint64_t to, std::uint64_t ask) {  // that mood, then calm; what at `ask`?
        C c;
        for (std::uint64_t t = 1000; t <= ask; t += 20) {
            C::Mood calmNow{false, false, m.hurtAt, m.beatenAt};
            if (m.hurtAt > t) calmNow.hurtAt = calmNow.beatenAt = 0;
            c.see(7, t, t >= from && t < to ? m : calmNow);
        }
        return c.why(7, ask);
    };
    C fresh;
    check(fresh.why(7, 1000) == W::open && fresh.settled(7, 1000), "nobody fought: open");
    const C::Mood upset{true, false, 0, 0}, falling{false, true, 0, 0}, shot{false, false, 2000, 0}, beaten{false, false, 2000, 2000};
    check(after(upset, 2000, 9000, 2000) == W::person && after(upset, 2000, 9000, 8000) == W::person, "none from the first frame of a fight to its last");
    check(after(upset, 2000, 9000, 9000 + C::calmMs - 100) == W::person && after(upset, 2000, 9000, 9000 + C::calmMs) == W::open,
          "back after three calm seconds");
    check(after(falling, 2000, 2200, 2200) == W::open && after(falling, 2000, 5000, 3000) == W::person, "a step down is no fall, a fall is");
    check(after(shot, 2000, 2020, 4000) == W::person && after(shot, 2000, 2020, 5000) == W::open, "hurt by somebody else: three seconds");
    check(after(beaten, 2000, 2020, 6000) == W::beaten && after(beaten, 2000, 2020, 61900) == W::beaten && after(beaten, 2000, 2020, 62000) == W::open,
          "hurt by this player: a minute");
    C c;
    c.player(5000, false);
    check(c.why(7, 5000) == W::open, "the player stands there");
    c.player(5020, true);
    check(c.why(7, 5020) == W::player && c.why(8, 7000) == W::player && c.playerFights(7000) && c.settled(7, 5020),
          "the player aims: no prompt at anybody; a person still turns to somebody else");
    check(c.why(7, 5020 + C::calmMs) == W::open && !c.playerFights(5020 + C::calmMs), "lowered for three seconds: back");
    // Walking off and back, past many others: not forgotten.
    c.see(7, 10000, {false, false, 10000, 10000});
    for (std::uint64_t e = 100; e < 200; ++e) c.see(e, 11000 + e, {});
    check(c.why(7, 30000) == W::beaten && c.why(150, 30000) == W::open, "remembered while others are seen");
}

static void taps() {
    larp_input::KeyTaps t;
    const auto s = [&](bool down, bool front = true) { t.sample('E', down, front); };
    s(false); s(true); s(false);
    check(t.take('E') && !t.take('E') && t.count('E') == 1, "pressed and let go between two ticks: once, and the menu sees it too");
    s(true); t.handled('E', true); s(false); t.handled('E', false);
    check(!t.take('E'), "the handler saw it");
    // The keyboard was kept from the game while the key was held; it looks pressed when that ends.
    t.handled('E', true);
    s(false); s(true); s(false);
    check(!t.take('E'), "a held key is no tap");
    t.handled('E', false);
    s(true, false); s(true, true); s(false, true);
    check(!t.take('E'), "pressed in another window");
    larp_input::ContextKey k;
    k.frame(false, false, false);
    k.event(true, false);
    k.frame(false, false, false);
    check(k.pressed && !k.down, "a door hears a short E too");
    k.frame(false, false, false);
    check(!k.pressed, "once");
    k.event(true, false); k.elsewhere(); k.frame(false, false, false);
    check(!k.pressed, "an E typed in the F8 menu opens no door");
    k.event(true, false); k.frame(true, false, false);
    const bool first = k.pressed;
    k.event(true, true); k.frame(true, false, false);
    check(first && !k.pressed, "a held E is one press");
}

#ifdef SIXM_INTERACT_CLIENT
static void clientSuite() {
    using namespace sixm::client;
    InteractState s;
    const auto event = [](const char *name, const std::string &data) {
        return std::string(R"({"t":"event","name":")") + name + R"(","script":true,"data":)" + data + "}";
    };
    const std::string shown = R"({"n":7,"title":"Supplier","options":[{"id":"buy","label":"Buy \"it\""},{"id":"talk","label":"Talk"}],"radius":2.2,"height":2.5,"vehicle":0,"entity":"900"})";
    check(s.apply(event("sixm.interact.show", shown), 10) && s.record().count == 1, "shown");
    const auto &p = s.record().prompts[0];
    check(p.n == 7 && p.entity == 900 && p.target == larp::InteractPrompt::npc && p.options == 2 && std::string(p.option[1].id) == "talk", "its fields");
    check(s.apply(event("sixm.interact.show", shown), 11) && s.record().count == 1, "the same number replaces");
    check(!s.apply(event("sixm.interact.show", R"({"n":8,"options":[],"radius":2,"height":2,"vehicle":0,"x":1,"y":2,"z":3})"), 11), "no options: dropped");
    check(s.apply(event("sixm.interact.show", R"({"n":8,"options":[{"id":"a","label":"A"}],"radius":2,"height":2,"vehicle":1,"models":["prop_am_atm_fleeca_01a"]})"), 11) &&
              s.record().prompts[1].model[0] == murmur64("prop_am_atm_fleeca_01a"), "models as the game's keys");
    larp::InteractPress press{};
    press.stamp = 1000; press.serial = 5; press.n = 7;
    std::strcpy(press.option, "buy"); std::strcpy(press.label, "Buy \"it\"");
    check(s.command(press, 4000).empty(), "an old press");
    const auto command = s.command(press, 1010);
    check(command == R"(ui {"id":4,"method":"sixm.interact.use","params":{"n":7,"option":"buy","label":"Buy \"it\""}})", "the command: " + command);
    check(s.command(press, 1020).empty(), "once per press");
    press.serial = 6; std::strcpy(press.option, "sell");
    check(s.command(press, 1020).empty(), "not an option");
    check(s.apply(event("sixm.interact.react", R"({"entity":"900","kind":"bye","to":"101","serial":3})"), 50) &&
              s.record().reacts[0].kind == larp::InteractReact::bye && s.record().reacts[0].at == 50, "a reaction");
    check(s.apply(event("sixm.interact.hide", R"({"n":7})"), 60) && s.record().count == 1 && s.record().prompts[0].n == 8, "hidden");
    check(s.apply(event("sixm.interact.hide", R"({"n":0})"), 60) && s.record().count == 0, "all hidden");
    check(InteractState::keysCommand({{"city", "F4"}, {"homes", ""}, {"street", "F3"}}) ==
              R"(ui {"id":5,"method":"sixm.interact.keys","params":{"pages":{"city":"F4","street":"F3"}}})", "page keys as a command");
    check(InteractState::keysCommand({}) == R"(ui {"id":5,"method":"sixm.interact.keys","params":{"pages":{}}})", "no pages any more");
    // Keys: an option's own first, the others the free ones in order; a press names the option, not the key.
    const auto keys = [&](const char *list) {
        check(s.apply(event("sixm.interact.show", std::string(R"({"n":9,"options":[)") + list + R"(],"radius":2,"height":2,"vehicle":0,"x":1,"y":2,"z":3})"), 70), "shown");
        std::string out;
        const auto &q = s.record().prompts[0];
        for (std::uint32_t i = 0; i < q.options; ++i) {
            out += char(larp::interactKeys[q.option[i].slot]);
            check(larp::interactAt(q, q.option[i].slot) == int(i), "found by its key");
        }
        return out;
    };
    check(keys(R"({"id":"a","label":"A"},{"id":"b","label":"B"},{"id":"c","label":"C"})") == "EGB", "in order");
    check(keys(R"({"id":"a","label":"A","key":"E"},{"id":"c","label":"C","key":"B"})") == "EB", "each its own, with a gap");
    check(keys(R"({"id":"a","label":"A"},{"id":"b","label":"B"},{"id":"c","label":"C","key":"E"})") == "GBE", "an own key wins");
    check(keys(R"({"id":"a","label":"A","key":"M"},{"id":"b","label":"B","key":"M"},{"id":"c","label":"C","key":"Q"},{"id":"d","label":"D"})") == "MEGB", "nonsense: still four different keys");
    check(larp::interactSlot("") == -1 && larp::interactSlot("E") == 0 && larp::interactSlot("M") == 3, "slots");
    check(s.apply(event("sixm.interact.react", R"({"entity":"900","kind":"face","to":"101","serial":4})"), 80) &&
              s.record().reacts[1].kind == larp::InteractReact::face, "whom to face");
    // What the book sends is what the client reads.
    World w;
    { Value::Array list = options({{"a", "A"}, {"b", "B"}}).as_array();
      list[1].set("key", Value("B"));
      check(w.book.show("shop", "1", prompt(at(base(Value(std::move(list))), 1))).ok, "shown by the book");
      const auto &sent = w.sent.back().data.find("options")->as_array();
      check(!sent[0].find("key") && sent[1].find("key")->as_string() == "B", "the key goes along");
      check(w.book.use("1", w.lastN(), "b", "B", 1).ok, "pressed"); }
    check(w.book.show("shop", "1", prompt(npcPrompt())).ok, "shown by the book");
    check(w.sent.back().data.find("entity")->as_string() == "900" && w.sent.back().data.find("vehicle")->is_int(), "in the client's shape");
}
#endif

#ifdef SIXM_INTERACT_CLIENT
/// Stands in for the game module (tests/interact-e2e.ps1): waits for a prompt with `option` in the client's record, writes
/// the press as interact_host.inl does and prints what it saw. `label` replaces the words on screen (a late press).
static int game(DWORD pid, const std::string &option, const char *label) {
    larp::HeldChannel<larp::InteractRecord> in;
    larp::RecordChannel<larp::InteractPress> out;
    if (!out.open(pid, true)) { std::cout << "press record not opened\n"; return 1; }
    const auto until = GetTickCount64() + 25000;
    while (GetTickCount64() < until) {
        larp::InteractRecord r{};
        if (in.read(pid, r) && r.pid == pid && larp::interactFresh(r.stamp, GetTickCount64(), larp::interactLeaseMs))
            for (std::uint32_t i = 0; i < r.count; ++i)
                for (std::uint32_t k = 0; k < r.prompts[i].options; ++k)
                    if (option == r.prompts[i].option[k].id) {
                        larp::InteractPress p{};
                        p.pid = pid;
                        p.stamp = p.serial = GetTickCount64();
                        p.n = r.prompts[i].n;
                        std::memcpy(p.option, r.prompts[i].option[k].id, sizeof p.option);
                        std::memcpy(p.label, r.prompts[i].option[k].label, sizeof p.label);
                        if (label) { std::memset(p.label, 0, sizeof p.label); std::strncpy(p.label, label, sizeof p.label - 1); }
                        if (!out.transfer(p, true)) break;
                        std::cout << "pressed " << option << " title=" << r.prompts[i].title << " label=" << r.prompts[i].option[k].label << "\n";
                        Sleep(1000);  // the client reads it every 30 ms
                        return 0;
                    }
        Sleep(20);
    }
    std::cout << "no prompt with " << option << "\n";
    return 1;
}
#endif

int main(int argc, char **argv) {
#ifdef SIXM_INTERACT_CLIENT
    if (argc >= 4 && std::string(argv[1]) == "game") return game(DWORD(std::strtoul(argv[2], nullptr, 10)), argv[3], argc > 4 ? argv[4] : nullptr);
#endif
    const std::string suite = argc > 1 ? argv[1] : "";
    try {
        if (suite == "parse") parse();
        else if (suite == "book") book();
        else if (suite == "use") use();
        else if (suite == "gone") gone();
        else if (suite == "react") react();
        else if (suite == "face") face();
        else if (suite == "hidden") hidden();
        else if (suite == "pick") pick();
        else if (suite == "calm") calm();
        else if (suite == "taps") taps();
#ifdef SIXM_INTERACT_CLIENT
        else if (suite == "client") clientSuite();
#endif
        else throw std::runtime_error("unknown suite");
        std::cout << suite << " ok\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << suite << ": " << e.what() << "\n";
        return 1;
    }
}
