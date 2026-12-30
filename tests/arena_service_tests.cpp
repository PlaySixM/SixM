// SixM Arcade: msix.arena.* on the server (server/arena_service.hpp) with a made-up server around it: what a resource may
// say, every way out of an arena, cars, watching, and sixteen players in four arenas at once.
#include "server/arena_service.hpp"
#include <chrono>
#include <iostream>
using namespace sixm::arena;
namespace w = sixm::arena::wire;
using Value = msix::script::Value;
using Why = w::Why;

static int failed = 0;
#define check(ok)                                                                                                  \
    do {                                                                                                           \
        if (!(ok)) ++failed, std::cout << __FILE__ << ":" << __LINE__ << " " << #ok << "\n";                       \
    } while (0)

static Value map(std::initializer_list<std::pair<std::string_view, Value>> l) { return Value::map(l); }
static Value list(std::initializer_list<Value> l) { return Value::array(l); }
static Value at(double x, double y, double z = 0, double heading = 0) { return map({{"x", x}, {"y", y}, {"z", z}, {"heading", heading}}); }

/// A server with players who stand in the world, and their games.
struct Fake {
    struct Person {
        bool here = true, dead{}, inArenas{};
        Seen seen{};
        Service::Stay stay{"world", "", ""};
        int health = 700, armour = 250;
        std::string watching;
        std::vector<w::Message> heard;
        StageModel stage;
        template <class T> const T *last() const {
            for (auto it = heard.rbegin(); it != heard.rend(); ++it)
                if (const auto *m = std::get_if<T>(&*it)) return m;
            return nullptr;
        }
    };
    std::int64_t now = 100000;
    std::map<std::string, std::uint32_t> resources{{"games", 1}, {"other", 1}};
    std::map<std::string, Person> people;
    std::map<std::string, std::string> cars;  ///< id -> whose
    std::vector<std::string> carsAt;  ///< whose places were written down
    std::vector<std::pair<std::string, Value>> events;
    std::function<void(std::string_view, const Value &)> onEvent;
    std::map<std::string, std::string> told_;  ///< lines to read
    int nextCar = 0;
    std::map<std::uint64_t, Service::Host::Puppet> shown;  ///< AI players by their entity, as everybody near sees them
    std::map<std::uint64_t, std::string> shownIn;
    std::map<std::string, std::map<std::uint64_t, bool>> dressed;
    struct Strike { std::string by, whom; std::uint32_t weapon; bool melee; };
    std::vector<Strike> strikes;
    std::uint64_t nextEntity = 50000;
    bool slowCars = false, slowHome = false;  ///< slowHome: the avatars stay on the stage until the game's relocation comes
    Service service;

    explicit Fake(Settings s = {true, 24}) : service(s, host()) {}
    Service::Host host() {
        Service::Host h;
        h.now = [this] { return now; };
        h.running = [this](const std::string &r) { return resources.contains(r) ? resources[r] : 0; };
        h.seen = [this](const std::string &s) { return people.contains(s) && people[s].here ? std::optional(people[s].seen) : std::nullopt; };
        h.notice = [this](const std::string &s, std::string text) {
            auto &p = people[s];
            const auto all = w::fromNotice(text);
            check(all && text.size() <= 4096);
            if (!all) return;
            for (const auto &m : *all) {
                if (std::holds_alternative<w::Stage>(m)) p.stage.clear();
                if (const auto *q = std::get_if<w::Pieces>(&m)) p.stage.add(*q);
                if (const auto *q = std::get_if<w::Built>(&m)) check(p.stage.built(*q));
                if (const auto *q = std::get_if<w::Change>(&m)) p.stage.change(*q);
                if (const auto *q = std::get_if<w::Move>(&m)) p.stage.move(*q);
                p.heard.push_back(m);
            }
        };
        h.emit = [this](std::string_view e, const Value &v) {
            events.emplace_back(std::string(e), v);
            if (onEvent) onEvent(e, v);
        };
        h.tell = [this](const std::string &s, std::string text) { told_[s] = std::move(text); };
        h.stay = [this](const std::string &s) { return people[s].stay; };
        h.move = [this](const std::string &s, const Service::Stay &to) { return people[s].stay = to, people[s].here; };
        h.stand = [this](const std::string &s, const Where &q) { people[s].seen.at = q.at, people[s].seen.heading = q.heading, ++people[s].seen.sample; };
        h.health = [this](const std::string &s, int health, int armour) {
            if (health >= 0) people[s].health = health;
            if (armour >= 0) people[s].armour = armour;
        };
        h.armour = [this](const std::string &s) { return people[s].armour; };
        h.revive = [this](const std::string &s, const Where &) { return std::exchange(people[s].dead, false); };
        h.crossed = [this](const std::string &s, bool in) { people[s].inArenas = in; };
        h.carAt = [this](const Service::CarRef &car, const std::string &, const Where &) { carsAt.push_back(car.id); };
        h.car = [this](const std::string &, const std::string &s, const std::string &model, const std::string &instance, const Where &, std::string &why) -> std::optional<Service::CarRef> {
            check(people[s].stay.instance == instance);
            if (model == "nocar") return why = "no such model", std::nullopt;
            const auto id = "car" + std::to_string(++nextCar);
            cars[id] = s;
            return Service::CarRef{id, std::uint64_t(nextCar)};
        };
        h.uncar = [this](const std::string &id) { cars.erase(id); };
        h.carEntity = [this](const std::string &id) -> std::uint64_t { return !slowCars && cars.contains(id) ? 9000 + std::stoull(id.substr(3)) : 0; };
        h.watch = [this](const std::string &s, const std::string &t) { people[s].watching = t; };
        h.entity = [this] { return ++nextEntity; };
        h.show = [this](const Service::Host::Puppet &q) { shown[q.who->entity] = q, shown[q.who->entity].who = nullptr, shownIn[q.who->entity] = q.who->instance; };
        h.hide = [this](const ai::Member &m) { shown.erase(m.entity), shownIn.erase(m.entity); };
        h.dress = [this](const std::string &s, const std::vector<Service::Host::Dressed> &all) {
            check(!Service::isAi(s));
            for (const auto &d : all) dressed[s][d.session] = d.look != nullptr;
        };
        h.strike = [this](const std::string &by, const std::string &whom, std::uint32_t weapon, bool melee) { strikes.push_back({by, whom, weapon, melee}); };
        h.aiCar = [this](const std::string &, const std::string &model, const std::string &, const Where &, std::string &why) -> std::optional<Service::CarRef> {
            if (model == "nocar") return why = "no such model", std::nullopt;
            const auto id = "car" + std::to_string(++nextCar);
            cars[id] = "ai";
            return Service::CarRef{id, std::uint64_t(nextCar)};
        };
        return h;
    }
    void add(const std::string &s) {
        auto &p = people[s];
        p.seen.entity = std::stoull(s) * 10, p.seen.at = {float(std::stoi(s)), 5, 30}, p.seen.heading = 90;
        service.setClient(s, true);
    }
    msix::script::Result<Value> call(std::string_view f, const Value &a, const std::string &resource = "games") { return service.call(f, resource, a); }
    bool ok(std::string_view f, const Value &a, const std::string &resource = "games") {
        const auto r = call(f, a, resource);
        if (!r) std::cout << r.error().message() << "\n";
        return r && !(r.value().is_bool() && !r.value().as_bool());
    }
    std::string error(std::string_view f, const Value &a, const std::string &resource = "games") {
        const auto r = call(f, a, resource);
        return r ? std::string() : r.error().message();
    }
    std::int64_t open(const std::string &id = "one", const std::string &resource = "games") {
        const auto r = call("open", map({{"id", id}, {"origin", at(-1200, -1600, 420, 30)}, {"time", "19:40"}, {"weather", "clear"}}), resource);
        if (!r) return std::cout << r.error().message() << "\n", 0;
        return r.value().find("arena")->as_int();
    }
    void tiles(std::int64_t arena, int n = 4) {
        Value::Array all;
        for (int i = 0; i < n * n; ++i) all.push_back(map({{"id", i + 1}, {"kind", "tile"}, {"x", (i % n) * 4.}, {"y", (i / n) * 4.}}));
        check(ok("build", map({{"arena", arena}, {"pieces", Value(all)}, {"replace", true}})));
    }
    /// A tick; every game does what it was told.
    void step(std::int64_t ms = 50) {
        now += ms;
        service.step();
        for (auto &[s, p] : people)
            for (auto &m : std::exchange(p.heard, {})) {
                if (const auto *b = std::get_if<w::Built>(&m)) service.ask(s, {w::Ask::What::ready, b->arena, b->build});
                if (const auto *q = std::get_if<w::Place>(&m)) {
                    service.ask(s, {w::Ask::What::at, q->arena, q->serial});
                    ++p.seen.sample;
                }
                if (const auto *q = std::get_if<w::Leave>(&m); q && !slowHome) p.seen.at = q->back, p.seen.at.z += bodyM, p.seen.heading = q->heading;
                kept[s].push_back(m);
            }
    }
    std::map<std::string, std::vector<w::Message>> kept;
    template <class T> std::optional<T> told(const std::string &s) {
        std::optional<T> out;
        for (const auto &m : kept[s])
            if (const auto *q = std::get_if<T>(&m)) out = *q;
        return out;
    }
    int count(std::string_view event, const std::string &s = {}) {
        int n = 0;
        for (const auto &[e, v] : events) n += e == event && (s.empty() || v.find("session")->as_string() == s);
        return n;
    }
    /// Nothing of the arena is left on them.
    void home(const std::string &s, float x) {
        const auto &p = people[s];
        check(!service.inside(s) && p.stay.instance == "world" && !p.dead && !p.inArenas && p.health == 1000 && p.armour == 250 && p.watching.empty());
        const auto l = told<w::Leave>(s);
        check(l && l->back.x == x && l->back.y == 5 && std::abs(l->back.z - 28.97f) < .001f && l->heading == 90);
        for (const auto &[id, who] : cars) check(who != s);
    }
};

static std::string addAi(Fake &f, std::int64_t arena, const std::string &name = "Rosa") {
    const auto r = f.call("ai_add", map({{"arena", arena}, {"name", name}}));
    if (!r) return std::cout << r.error().message() << "\n", std::string();
    return r.value().find("session")->as_string();
}
static std::string addAiAt(Fake &f, std::int64_t arena, double x, double y, double heading = 0) {
    const auto s = addAi(f, arena);
    check(f.ok("enter", map({{"arena", arena}, {"session", s}, {"at", at(x, y, 0, heading)}})));
    return s;
}
static Value playerOf(Fake &f, std::int64_t arena, const std::string &s) {
    const auto all = f.call("state", map({{"arena", arena}}));
    for (const auto &p : all.value().find("players")->as_array())
        if (p.find("session")->as_string() == s) return p;
    return Value();
}
static bool order(Fake &f, std::int64_t arena, Value::Array orders) { return f.ok("ai_do", map({{"arena", arena}, {"orders", Value(std::move(orders))}})); }
static void run(Fake &f, int ms) { for (int t = 0; t < ms; t += 50) f.step(); }
static double num(const Value &p, std::string_view key) {
    const auto *v = p.find(key);
    return !v ? -999 : v->is_int() ? double(v->as_int()) : v->as_number();
}

/// In, walking, off the edge, dead, placed again, out: as anybody else, and nothing of it left behind.
static void aiLife() {
    Fake f(Settings{true, 24, 3});
    f.add("1");
    const auto a = f.open();
    f.tiles(a, 6);
    check(f.error("ai_add", map({{"arena", a}, {"name", ""}})).find("name") != std::string::npos);
    check(f.error("ai_add", map({{"arena", a}, {"name", "way too long a name for anybody"}})).find("name") != std::string::npos);
    const auto s = addAi(f, a);
    check(s == "ai:1" && f.service.ai(s)->name == "Rosa (AI)" && addAi(f, a, "Bo (AI)") == "ai:2" && f.service.ai("ai:2")->name == "Bo (AI)");
    check(addAi(f, a) == "ai:3" && f.error("ai_add", map({{"arena", a}, {"name", "Kim"}})).find("max_ai") != std::string::npos);
    check(f.call("ai_remove", map({{"session", "ai:3"}})).value() == Value(true) && f.call("ai_remove", map({{"session", "ai:3"}})).value() == Value(false));
    check(f.call("ai_remove", map({{"session", s}}), "other").value() == Value(false));
    check(f.call("supported", map({{"session", s}})).value() == Value(true));
    check(f.call("here", map({{"session", "1"}})).value() == Value(true) && f.call("here", map({{"session", "2"}})).value() == Value(false) && !f.error("here", map({})).empty());
    f.step();
    check(f.shown.empty());  // not inside: nowhere
    check(f.ok("enter", map({{"arena", a}, {"session", "1"}, {"at", at(0, 8)}})));
    check(f.ok("enter", map({{"arena", a}, {"session", s}, {"at", at(0, 0)}})));
    run(f, 500);
    const auto entity = f.service.ai(s)->entity;
    check(f.count("arena.ready", s) == 1 && f.shown.contains(entity) && f.shownIn[entity] == f.people["1"].stay.instance);
    check(f.dressed["1"][f.service.ai(s)->id]);
    auto p = playerOf(f, a, s);
    check(p.find("ai") && *p.find("ai") == Value(true) && !playerOf(f, a, "1").find("ai"));
    check(order(f, a, {map({{"session", s}, {"go", at(16, 0)}, {"mps", 5.5}})}));
    run(f, 1500);
    p = playerOf(f, a, s);
    check(num(p, "x") > 4 && num(p, "x") < 9 && std::abs(num(p, "y")) < .6);
    run(f, 3500);
    check(std::abs(num(playerOf(f, a, s), "x") - 16) < .8);
    // Nobody walks off by themselves; told to be bold it does, and dies as anybody.
    check(order(f, a, {map({{"session", s}, {"go", at(60, 0)}, {"mps", 5}})}));
    run(f, 2500);
    check(f.count("arena.fell", s) == 0);
    check(order(f, a, {map({{"session", s}, {"go", at(60, 0)}, {"mps", 5}, {"bold", true}})}));
    run(f, 5000);
    check(f.count("arena.fell", s) == 1);
    check(f.ok("place", map({{"arena", a}, {"session", s}, {"at", at(8, 8)}})));
    run(f, 300);
    p = playerOf(f, a, s);
    check(std::abs(num(p, "x") - 8) < .5 && num(p, "z") > -.2);
    check(f.ok("spectate", map({{"arena", a}, {"session", s}, {"on", true}})) && f.ok("spectate", map({{"arena", a}, {"session", s}, {"on", false}})));
    check(f.ok("hud", map({{"arena", a}, {"goal", map({{"title", "Stay up"}})}})));
    f.step();
    check(f.ok("leave", map({{"session", s}})));
    f.step();
    check(!f.shown.contains(entity) && f.count("arena.left", s) == 1 && f.service.ai(s));
    check(f.ok("enter", map({{"arena", a}, {"session", s}, {"at", at(0, 0)}})));
    f.step();
    check(f.shown.contains(entity));
    check(f.ok("close", map({{"arena", a}})));
    f.step(), f.step();
    check(f.shown.empty() && !f.service.ai(s) && !f.service.ai("ai:2") && !f.dressed["1"][ai::firstId + 1]);
    f.home("1", 1);
}

/// A resource that stops, and a server that does, take their AI players along.
static void aiGone() {
    Fake f;
    f.add("1");
    const auto a = f.open();
    f.tiles(a);
    (void)addAiAt(f, a, 0, 0), (void)addAiAt(f, a, 4, 0);
    f.step();
    check(f.shown.size() == 2);
    f.resources["games"] = 0;
    f.step(), f.step();
    check(f.shown.empty() && !f.service.ai("ai:1"));
    f.resources["games"] = 2;
    const auto b = f.open("two");
    f.tiles(b);
    (void)addAiAt(f, b, 0, 0);
    f.step();
    f.service.closeAll();
    check(f.shown.empty());
}

/// What the stage does to one: a plate that slides carries it, a beam that sweeps throws it, a new build stands at once.
static void aiStage() {
    Fake f;
    const auto a = f.open();
    f.tiles(a, 6);
    const auto s = addAiAt(f, a, 8, 8), t = addAiAt(f, a, 12, 4);
    run(f, 300);
    check(f.count("arena.ready", s) == 1);
    check(f.ok("move", map({{"arena", a}, {"ids", list({1 + 2 * 6 + 2})}, {"motion", map({{"type", "slide"}, {"by", at(0, 1.2)}, {"period_ms", 3000}})}})));
    double least = 99, most = -99;
    for (int i = 0; i < 60; ++i) {
        f.step();
        const auto y = num(playerOf(f, a, s), "y");
        least = std::min(least, y), most = std::max(most, y);
    }
    check(most - least > .9);
    // A sweeper round the middle, at the height of the hips.
    check(f.ok("build", map({{"arena", a}, {"pieces", list({map({{"id", 800}, {"kind", "beam"}, {"x", 12}, {"y", 9}, {"z", 1.2}, {"motion", map({{"type", "spin"}, {"rate", 140}})}})})}})));
    double furthest = 0;
    bool lay = false;
    for (int i = 0; i < 80; ++i) {
        f.step();
        const auto p = playerOf(f, a, t);
        furthest = std::max(furthest, std::hypot(num(p, "x") - 12, num(p, "y") - 4));
        lay = lay || f.shown[f.service.ai(t)->entity].down;
    }
    check(furthest > 1 && lay);
    // The whole stage anew: held until told, on its feet, ready again.
    f.tiles(a, 5);
    f.step(), f.step();
    check(f.count("arena.ready", s) >= 2);
    check(f.call("supported", map({{"session", s}})).value() == Value(true));
}

/// Shoves both ways, a person's shots, its own, and its health.
static void aiFight() {
    Fake f;
    f.add("1");
    const auto a = f.open();
    f.tiles(a, 8);
    check(f.ok("rules", map({{"arena", a}, {"damage", "all"}, {"shove", true}})));
    check(f.ok("enter", map({{"arena", a}, {"session", "1"}, {"at", at(8, 9)}})));
    const auto s = addAiAt(f, a, 8, 8);
    const Frame frame{{-1200, -1600, 420}, -30};  // piece yaws turn the other way
    auto &one = f.people["1"].seen;
    one.at = frame.toWorld({8, 9.2f, 0}), one.at.z += bodyM;
    run(f, 3000);  // whoever has just come is safe for a moment
    one.at = frame.toWorld({8, 9.2f, 0}), one.at.z += bodyM, one.heading = w::worldHeading(frame, 180), ++one.sample;
    f.step();
    check(order(f, a, {map({{"session", s}, {"shove", "1"}, {"face", "1"}})}));
    run(f, 600);
    check(f.count("arena.shoved", "1") == 1 && f.told<w::Push>("1"));
    run(f, 1500);
    w::Ask shove{w::Ask::What::shove, std::uint32_t(a)};
    shove.entity = f.service.ai(s)->entity, shove.heading = one.heading;
    f.service.ask("1", shove);
    f.step(), f.step();
    check(f.count("arena.shoved", s) == 1);
    const auto y = num(playerOf(f, a, s), "y");
    run(f, 700);
    check(num(playerOf(f, a, s), "y") < y - .8);
    run(f, 3000);
    // Shots: out of reach of nobody, and not faster than a person's.
    check(f.ok("loadout", map({{"arena", a}, {"weapons", list({map({{"name", "weapon_pistol"}})})}, {"health", 100}, {"armour", 0}})));
    check(order(f, a, {map({{"session", s}, {"shoot", "1"}, {"aim", 1}})}));
    run(f, 10000);
    check(f.strikes.size() >= 6 && f.strikes.size() <= 26 && f.strikes[0].by == s && f.strikes[0].whom == "1" && !f.strikes[0].melee);
    const auto &q = f.shown[f.service.ai(s)->entity];
    check(q.weapon.weapon && (q.weapon.flags & sixm::WeaponState::aiming) && q.weapon.shots);
    const auto n = f.strikes.size();
    check(order(f, a, {map({{"session", s}, {"aim", 1}})}));
    run(f, 2000);
    check(f.strikes.size() == n);
    // Behind a wall it cannot see anybody.
    const auto here = playerOf(f, a, s);
    Value::Array wall;
    for (int i = 0; i < 5; ++i) wall.push_back(map({{"id", 900 + i}, {"kind", "wall"}, {"x", i * 4}, {"y", (num(here, "y") + 9.2) / 2}, {"z", 3.5}}));
    check(f.ok("build", map({{"arena", a}, {"pieces", Value(std::move(wall))}})));
    run(f, 200);
    check(order(f, a, {map({{"session", s}, {"shoot", "1"}, {"aim", 1}})}));
    run(f, 3000);
    check(f.strikes.size() == n);
    // Its health is its own, and the last hit is the arena's.
    const int most = 200;
    check(f.service.ai(s)->health == most && !f.service.wound(s, "1", 50, "firearm") && f.service.ai(s)->health == 150);
    check(f.service.wound(s, "1", 500, "firearm") && !f.service.wound(s, "1", 500, "firearm"));
    f.step();
    check(f.count("arena.died", s) == 1);
    f.step();
    check(f.shown[f.service.ai(s)->entity].dead);
    check(f.ok("place", map({{"arena", a}, {"session", s}, {"at", at(8, 4)}})));
    f.step();
    check(!f.shown[f.service.ai(s)->entity].dead && f.service.ai(s)->health == most);
}

static void aiCars() {
    Fake f;
    f.add("1");
    const auto a = f.open();
    Value::Array field;
    for (int i = 0; i < 64; ++i) field.push_back(map({{"id", i + 1}, {"kind", "floor"}, {"x", (i % 8 - 4) * 16}, {"y", (i / 8 - 1) * 16}}));
    check(f.ok("build", map({{"arena", a}, {"pieces", Value(std::move(field))}})));
    check(f.ok("enter", map({{"arena", a}, {"session", "1"}, {"at", at(0, 60)}})));
    const auto s = addAiAt(f, a, 0, 0);
    f.step();
    check(f.error("car", map({{"arena", a}, {"session", s}, {"model", "nocar"}, {"at", at(0, 0)}})).find("no such model") != std::string::npos);
    check(f.ok("car", map({{"arena", a}, {"session", s}, {"model", "akane"}, {"at", at(0, 0)}})) && f.cars.size() == 1);
    run(f, 300);
    const auto *m = f.service.ai(s);
    check(m->car && m->body.car && f.service.aiAt(m->vehicle) == m);
    check(order(f, a, {map({{"session", s}, {"go", at(0, 50)}, {"mps", 15}})}));
    run(f, 5000);
    check(num(playerOf(f, a, s), "y") > 25);
    check(f.ok("uncar", map({{"arena", a}, {"session", s}})) && f.cars.empty() && !f.service.ai(s)->body.car);
    check(f.ok("car", map({{"arena", a}, {"session", s}, {"model", "akane"}, {"at", at(0, 0)}})));
    // Run over: said, thrown, and hurt only where the rules let them.
    const auto t = addAiAt(f, a, 0, 30);
    run(f, 3000);
    check(order(f, a, {map({{"session", s}, {"ram", t}, {"mps", 14}})}));
    bool lay = false;
    for (int i = 0; i < 100; ++i) f.step(), lay = lay || f.shown[f.service.ai(t)->entity].down;
    check(f.count("arena.car_hit") >= 1 && lay && f.service.ai(t)->health == 200);
    check(f.ok("rules", map({{"arena", a}, {"damage", "all"}})));
    check(f.ok("place", map({{"arena", a}, {"session", s}, {"at", at(0, 0)}})) && f.ok("place", map({{"arena", a}, {"session", t}, {"at", at(0, 30)}})));
    run(f, 3000);
    check(order(f, a, {map({{"session", s}, {"ram", t}, {"mps", 14}})}));
    run(f, 5000);
    check(f.count("arena.hit", t) + f.count("arena.died", t) >= 1);
    check(f.ok("ai_remove", map({{"session", t}})));
    check(f.ok("ai_remove", map({{"session", s}})) && f.cars.empty() && f.shown.empty());
    // Six begin at once: their places are written down one a step, and again only for the one that drives far.
    std::vector<std::string> six;
    for (int i = 0; i < 6; ++i) {
        six.push_back(addAiAt(f, a, float(i) * 8 - 20, 0));
        check(f.ok("car", map({{"arena", a}, {"session", six.back()}, {"model", "akane"}, {"at", at(float(i) * 8 - 20, 0)}})));
    }
    check(order(f, a, {map({{"session", six[0]}, {"go", at(-20, 95)}, {"mps", 15}})}));
    std::map<std::string, int> kept;
    for (int i = 0; i < 200; ++i) {
        f.carsAt.clear();
        f.step();
        check(f.carsAt.size() <= 1);
        for (const auto &id : f.carsAt) ++kept[id];
    }
    check(kept.size() == 6);
    for (const auto &[id, times] : kept) check(id == f.service.ai(six[0])->vehicle ? times == 2 || times == 3 : times == 1);
}

/// Forty-eight in six arenas, all of them on their way somewhere on a full stage and half of them shooting.
static void aiLoad() {
    Fake f;
    std::vector<std::pair<std::int64_t, std::vector<std::string>>> all;
    for (int i = 0; i < 6; ++i) {
        const auto a = f.open("ai" + std::to_string(i));
        f.tiles(a, 22);
        std::vector<std::string> who;
        for (int k = 0; k < 8; ++k) who.push_back(addAiAt(f, a, k * 8 + 4, 40));
        check(f.ok("loadout", map({{"arena", a}, {"weapons", list({map({{"name", "weapon_smg"}})})}})));
        all.emplace_back(a, who);
    }
    run(f, 500);
    std::vector<double> cost;
    for (int t = 0; t < 1200; ++t) {
        if (t % 30 == 0)
            for (const auto &[a, who] : all) {
                Value::Array orders;
                for (std::size_t k = 0; k < who.size(); ++k) {
                    Value o = map({{"session", who[k]}, {"go", at(double((k * 37 + t * 13) % 84), double((k * 53 + t * 29) % 84))}, {"mps", 5.5}});
                    if (k % 2) o.set("shoot", Value(who[(k + 1) % who.size()]));
                    orders.push_back(std::move(o));
                }
                check(order(f, a, std::move(orders)));
            }
        f.now += 50;
        const auto t0 = std::chrono::steady_clock::now();
        f.service.step();
        cost.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    }
    std::sort(cost.begin(), cost.end());
    std::cout << "48 AI players in six arenas: " << cost[600] << " ms a tick, 95% " << cost[1140] << " ms, most " << cost.back() << " ms\n";
    check(cost[1140] < 1.5);
}

static void arguments() {
    Fake f;
    f.add("1");
    const auto a = f.open();
    check(a > 0);
    check(f.error("open", map({{"id", "one"}, {"origin", at(0, 0)}})).find("open already") != std::string::npos);
    check(f.error("open", map({{"id", "a b"}, {"origin", at(0, 0)}})).find("id is 1 to 64") != std::string::npos);
    check(f.error("open", map({{"id", "x"}})).find("origin is needed") != std::string::npos);
    check(f.error("open", map({{"id", "x"}, {"origin", at(0, 0)}, {"time", "25:00"}})).find("time is a time of day") != std::string::npos);
    check(f.error("open", map({{"id", "x"}, {"origin", at(0, 0)}, {"rules", map({{"damage", "none"}, {"fly", true}})}})).find("rules.fly is not a field") != std::string::npos);
    check(f.error("build", map({{"arena", a}})).find("pieces is needed") != std::string::npos);
    check(f.error("build", map({{"arena", a}, {"pieces", list({map({{"id", 1}, {"kind", "tile"}}), map({{"id", 2}, {"kind", "sofa"}})})}})).find("pieces[2].kind is one of tile") != std::string::npos);
    check(f.error("build", map({{"arena", a}, {"pieces", list({map({{"id", 1}, {"kind", "tile"}, {"x", 1e9}})})}})).find("pieces[1].x is a number") != std::string::npos);
    f.tiles(a);
    check(f.error("set", map({{"arena", a}, {"state", "gone"}})).find("ids or all = true") != std::string::npos);
    check(f.error("set", map({{"arena", a}, {"ids", list({1})}})).find("state or colour") != std::string::npos);
    check(f.error("set", map({{"arena", a}, {"ids", list({1})}, {"state", "melted"}})).find("state is one of normal") != std::string::npos);
    check(f.error("set", map({{"arena", a}, {"all", true}, {"state", "gone"}, {"in_ms", -5}})).find("in_ms is a number from 0") != std::string::npos);
    check(f.ok("set", map({{"arena", a}, {"ids", list({1, 2})}, {"state", "warn"}, {"in_ms", 500}})));
    check(f.ok("move", map({{"arena", a}, {"all", true}, {"motion", map({{"type", "spin"}, {"rate", 35}, {"pivot", at(0, 0, 0)}})}})));
    check(f.ok("move", map({{"arena", a}, {"all", true}, {"motion", map({{"type", "tilt"}, {"by", map({{"x", 4}, {"y", -6}})}, {"period_ms", 400}})}})));
    check(f.error("move", map({{"arena", a}, {"all", true}, {"motion", map({{"type", "slide"}, {"by", at(0, 5)}})}})).find("motion.period_ms") != std::string::npos);
    check(f.ok("marks", map({{"arena", a}, {"marks", list({map({{"id", 1}, {"kind", "gate"}, {"radius", 4}, {"colour", "cyan"}})})}})));
    check(f.ok("unmark", map({{"arena", a}, {"all", true}})));
    check(f.error("enter", map({{"arena", a}, {"at", at(0, 0)}})).find("session is needed") != std::string::npos);
    check(f.error("enter", map({{"arena", a}, {"session", "77"}, {"at", at(0, 0)}})).find("unsupported") != std::string::npos);
    check(f.error("enter", map({{"arena", a + 9}, {"session", "1"}, {"at", at(0, 0)}})).find("no arena") != std::string::npos);
    check(f.error("close", map({{"arena", a}}), "other").find("no arena") != std::string::npos);  // somebody else's
    check(f.error("loadout", map({{"arena", a}, {"weapons", list({map({{"name", "banana split!"}})})}})).find("weapons[1].name") != std::string::npos);
    check(f.call("place", map({{"arena", a}, {"session", "1"}, {"at", at(0, 0)}})).value() == Value(false));  // not inside: said, not an error
    check(f.call("supported", map({{"session", "1"}})).value() == Value(true) && f.call("supported", map({{"session", "2"}})).value() == Value(false));

    Fake off{Settings{}};
    off.add("1");
    check(off.call("supported", map({{"session", "1"}})).value() == Value(false));
    check(off.error("open", map({{"id", "x"}, {"origin", at(0, 0)}})).find("[arena] enabled") != std::string::npos);
    const auto parsed = [](const Value &v) { return Settings::parse(&v); };
    check(!Settings::parse(nullptr).enabled && parsed(map({{"enabled", true}, {"max_arenas", 8}})).maxArenas == 8);
    for (const auto &bad : {map({{"enabled", 1}}), map({{"enable", true}}), map({{"max_arenas", 0}})}) {
        bool threw = false;
        try { parsed(bad); } catch (const std::exception &) { threw = true; }
        check(threw);
    }
}

static void hudText() {
    Fake f;
    f.add("1");
    const auto a = f.open();
    f.tiles(a);
    check(f.ok("enter", map({{"arena", a}, {"session", "1"}, {"at", at(0, 0)}})));
    f.step();
    const std::string longName(90, 'x'), odd = "Zo\xC3\xAB\n\x01 \xF0\x9F\x90\xB8 \xFF";
    check(f.ok("hud", map({{"arena", a}, {"session", "1"}, {"board", map({{"title", "Places"}, {"rows", list({map({{"place", 1}, {"name", longName}, {"note", 12}}), map({{"place", 2}, {"name", odd}, {"me", true}})})}})},
                           {"goal", map({{"title", "Stay up"}, {"progress", 3}})}, {"banner", false}})));
    f.step();
    const auto h = f.told<w::Hud>("1");
    check(h && h->board && h->board.value.rows.size() == 2 && h->board.value.rows[0].name.size() <= w::nameBytes && h->board.value.rows[0].note == "12");
    check(h && h->board.value.rows[1].name.starts_with("Zo\xC3\xAB") && h->board.value.rows[1].name.find('\n') == std::string::npos);
    check(h && h->goal.value.progress == 1);
    check(f.error("hud", map({{"arena", a}, {"boards", 1}})).find("boards is not a field") != std::string::npos);
}

static void inAndOut() {
    Fake f;
    f.add("1"), f.add("2"), f.add("3");
    const auto a = f.open();
    f.tiles(a);
    for (const char *s : {"1", "2", "3"}) check(f.ok("enter", map({{"arena", a}, {"session", s}, {"at", at(4, 4, 0, 10)}, {"team", 1}, {"frozen", true}})));
    check(f.people["1"].inArenas && f.people["1"].health == 1000 && f.people["1"].armour == 0 && f.people["1"].stay.instance.starts_with("arena:"));
    f.step(), f.step();
    check(f.count("arena.ready") == 3);
    // Stood on the spot, in the world: the feet at 4,4 turned 30 degrees clockwise about the origin, the body above them.
    const auto &p = f.people["1"].seen;
    check(std::abs(p.at.z - 421.03) < .01 && std::abs(p.heading - 40) < .01);
    check(std::abs(std::hypot(p.at.x + 1200, p.at.y + 1600) - std::hypot(4., 4.)) < .01 && p.at.x > -1200 + 4 && p.at.y < -1600 + 4);
    f.step();
    const auto st = f.call("state", map({{"arena", a}}));
    check(st && st.value().find("players")->as_array().size() == 3);
    const auto &one = st.value().find("players")->as_array()[0];
    check(std::abs(one.find("x")->as_number() - 4) < .01 && std::abs(one.find("z")->as_number()) < .01 && std::abs(one.find("heading")->as_number() - 10) < .01 && one.find("alive")->as_bool());

    // Left by the resource; by a lost connection; by the end of the arena.
    check(f.ok("leave", map({{"session", "1"}})));
    check(f.call("leave", map({{"session", "1"}})).value() == Value(false));
    f.step();
    f.home("1", 1);
    f.people["2"].here = false;
    f.service.setClient("2", false);
    f.step();
    check(!f.service.inside("2") && f.count("arena.left", "2") == 1 && f.people["2"].armour == 250 && !f.people["2"].inArenas);
    check(f.ok("close", map({{"arena", a}})));
    f.step();
    f.home("3", 3);
    check(f.count("arena.left") == 3 && f.service.arenas() == 0);

    // Back again after the crash, into a new one, under the same id.
    f.people["2"].here = true;
    f.service.setClient("2", true);
    const auto b = f.open();
    check(b == a + 1);
    f.tiles(b);
    check(f.ok("enter", map({{"arena", b}, {"session", "2"}, {"at", at(0, 0)}})));
    f.step(), f.step();
    check(f.count("arena.ready", "2") == 2);
}

static void resourceGone() {
    Fake f;
    f.add("1"), f.add("2");
    const auto a = f.open();
    f.tiles(a);
    check(f.ok("enter", map({{"arena", a}, {"session", "1"}, {"at", at(0, 0)}})));
    check(f.ok("car", map({{"arena", a}, {"session", "1"}, {"model", "blista2"}, {"at", at(0, 0)}})));
    f.step(), f.step();
    f.resources["games"] = 0;  // stopped
    f.step();
    f.home("1", 1);
    check(f.service.arenas() == 0 && f.cars.empty());
    // Restarted between two ticks: the arena of its life before is closed when it opens the same one again.
    f.resources["games"] = 2;
    const auto b = f.open();
    f.tiles(b);
    check(f.ok("enter", map({{"arena", b}, {"session", "1"}, {"at", at(0, 0)}})));
    f.step();
    f.resources["games"] = 3;
    const auto c = f.open();
    check(c == b + 1 && f.service.arenas() == 1 && !f.service.inside("1"));
    f.step();
    f.home("1", 1);
    // The server stops: everybody is told at once.
    f.tiles(c);
    check(f.ok("enter", map({{"arena", c}, {"session", "2"}, {"at", at(0, 0)}})));
    f.people["2"].dead = true;
    f.service.closeAll();
    for (auto &m : f.people["2"].heard) f.kept["2"].push_back(m);
    f.home("2", 2);
}

static void moved() {
    Fake f;
    f.add("1"), f.add("2");
    const auto a = f.open("a"), b = f.open("b"), o = f.open("o", "other");
    f.tiles(a), f.tiles(b);
    check(f.ok("enter", map({{"arena", a}, {"session", "1"}, {"at", at(0, 0)}})));
    f.step(), f.step();
    // The same resource may take them along: their place in the world stays the first one, and nobody "left".
    check(f.ok("enter", map({{"arena", b}, {"session", "1"}, {"at", at(4, 0)}})));
    f.step(), f.step();
    check(f.count("arena.left") == 0 && f.count("arena.ready", "1") == 2);
    check(f.error("enter", map({{"arena", o}, {"session", "1"}, {"at", at(0, 0)}}), "other").find("busy") != std::string::npos);
    check(f.call("leave", map({{"session", "1"}}), "other").value() == Value(false));
    check(f.ok("close", map({{"arena", a}})));
    f.step();
    check(f.service.inside("1"));
    check(f.ok("leave", map({{"session", "1"}})));
    f.step();
    f.home("1", 1);
    // Another resource puts them into an instance of its own: out of the arena, and left in that instance.
    check(f.ok("enter", map({{"arena", b}, {"session", "2"}, {"at", at(4, 0)}})));
    f.step();
    f.people["2"].stay = {"home:7", "flat", ""};
    f.step();
    check(!f.service.inside("2") && f.people["2"].stay.instance == "home:7" && f.told<w::Leave>("2") && f.count("arena.left", "2") == 1);
    // Away for a moment (their game loads): enter is refused, not queued.
    f.people["2"].here = false;
    check(f.error("enter", map({{"arena", b}, {"session", "2"}, {"at", at(4, 0)}})).find("away") != std::string::npos);
}

/// The avatar follows a player home only when their game asks for it: until then it stands on the stage, 400 m up.
static void homeAgain() {
    const auto enter = [](Fake &f, std::int64_t a, const char *resource = "games") {
        return f.ok("enter", map({{"arena", a}, {"session", "1"}, {"at", at(4, 4)}}), resource);
    };
    const auto leave = [](Fake &f, const char *resource = "games") { return f.ok("leave", map({{"session", "1"}}), resource); };
    const auto back = [](Fake &f) { return f.told<w::Leave>("1")->back; };
    Fake f;
    f.slowHome = true;
    f.add("1");
    const auto a = f.open("a"), b = f.open("b"), o = f.open("o", "other");
    // Into the next one at once, in the same tick, after a while, and into another resource's.
    check(enter(f, a));
    f.step();
    f.step();
    check(f.people["1"].seen.at.z > 400 && leave(f) && enter(f, b));
    f.step();
    f.step();
    check(leave(f));
    f.step();
    f.home("1", 1);
    f.step(400);
    check(f.people["1"].seen.at.z > 400 && enter(f, o, "other"));
    f.step();
    f.step();
    check(leave(f, "other"));
    f.step();
    f.home("1", 1);
    // Their game hangs for a minute.
    for (int i = 0; i < 1200; ++i) f.step();
    check(enter(f, a));
    f.step(), f.step();
    f.step();
    check(leave(f));
    f.step();
    f.home("1", 1);
    // Relocated, and on by foot: from now on their place is where they are.
    f.people["1"].seen.at = {1, 5, 30}, f.people["1"].seen.heading = 90, f.step();
    f.people["1"].seen.at = {9, 5, 30}, f.step();
    check(enter(f, a));
    f.step();
    f.step();
    check(leave(f));
    f.step();
    f.home("1", 9);
    // Somebody took them elsewhere before they were home.
    f.people["1"].seen.at = {700, 80, 12}, f.step();
    check(enter(f, a));
    f.step();
    f.step();
    check(leave(f));
    f.step();
    check(back(f).x == 700 && back(f).y == 80);
    // The same between two ticks.
    f.people["1"].seen.at = {-300, 80, 12};
    check(enter(f, a));
    f.step();
    f.step();
    check(leave(f));
    f.step();
    check(back(f).x == -300);
    // Never asked for (a stage close to home, or refused all the time): bounded movement brings the avatar along.
    for (int i = 0; i < 600; ++i) f.people["1"].seen.at.x += .4f, f.step();
    const float x = f.people["1"].seen.at.x;
    check(enter(f, a));
    f.step();
    f.step();
    check(leave(f));
    f.step();
    check(back(f).x == x);
    // Another connection has nothing of it.
    f.service.setClient("1", false);
    f.service.setClient("1", true);
    f.people["1"].seen.at = {-1190, -1590, 421};
    check(enter(f, a));
    f.step();
    f.step();
    check(leave(f));
    f.step();
    check(back(f).x == -1190);
    // Never got there: they are at home, and walk on.
    Fake g;
    g.add("1");
    const auto c = g.open();
    check(enter(g, c) && leave(g));
    g.step();
    g.people["1"].seen.at.x = 6, g.step();
    check(enter(g, c) && leave(g));
    g.step();
    g.home("1", 6);
}

/// What the arcade asks for (arcade.core): one arena for all matches of a room, marks on players, their pace.
static void roomOfMatches() {
    Fake f;
    f.add("1"), f.add("2");
    const auto a = f.open();
    f.tiles(a);
    for (const char *s : {"1", "2"}) check(f.ok("enter", map({{"arena", a}, {"session", s}, {"at", at(0, 0)}, {"team", 1}})));
    f.step(), f.step();
    check(f.count("arena.ready") == 2);
    // The next game's stage in place of this one: held, and ready said again.
    check(f.ok("build", map({{"arena", a}, {"replace", true}, {"pieces", list({map({{"id", 1}, {"kind", "slab"}})})}})));
    f.step(), f.step();
    check(f.told<w::Freeze>("1") && f.told<w::Freeze>("1")->on);
    check(f.count("arena.ready", "1") == 2 && f.count("arena.ready", "2") == 2);
    // Already inside: another team and colour, and out of watching with a place.
    check(f.ok("spectate", map({{"arena", a}, {"session", "1"}, {"on", true}})));
    f.step(), f.step();
    check(f.people["1"].watching == "2");
    check(f.ok("enter", map({{"arena", a}, {"session", "1"}, {"at", at(0, 0)}, {"team", 2}, {"colour", "lime"}})));
    f.step();
    check(f.people["1"].watching.empty() && f.count("arena.left") == 0);
    const auto st = f.call("state", map({{"arena", a}}));
    for (const auto &p : st.value().find("players")->as_array())
        if (p.find("session")->as_string() == "1") check(p.find("team")->as_int() == 2 && p.find("alive")->as_bool());

    f.kept["1"].clear();
    const auto crown = [&](const char *who) { return map({{"arena", a}, {"marks", list({map({{"id", 7}, {"kind", "beacon"}, {"session", who}, {"z", 2.2}})})}}); };
    check(f.ok("marks", crown("2")));
    f.step();
    check(f.told<w::Follow>("1") && f.told<w::Follow>("1")->marks.at(0).mark == 7);
    f.kept["1"].clear();
    check(f.ok("marks", crown("9")));  // has just left: no mistake, and no mark
    f.step();
    check(!f.told<w::Marks>("1") && !f.told<w::Follow>("1"));

    check(f.ok("pace", map({{"arena", a}, {"session", "1"}, {"factor", .92}})));
    f.step();
    check(f.told<w::Pace>("1") && std::abs(f.told<w::Pace>("1")->factor - .92f) < .001f && !f.told<w::Pace>("2"));
    check(f.error("pace", map({{"arena", a}, {"session", "1"}, {"factor", 2}})).find("factor") != std::string::npos);
    check(f.call("pace", map({{"arena", a}, {"session", "9"}, {"factor", 1}})).value() == Value(false));
}

/// A game that cannot build the stage is let out at once, and told; an answer about an older stage says nothing any more.
static void cannot() {
    Fake f;
    f.add("1"), f.add("2");
    const auto a = f.open();
    f.tiles(a);
    for (const char *s : {"1", "2"}) check(f.ok("enter", map({{"arena", a}, {"session", s}, {"at", at(0, 0)}})));
    check(f.ok("build", map({{"arena", a}, {"replace", true}, {"pieces", list({map({{"id", 1}, {"kind", "slab"}})})}})));
    f.service.ask("1", {w::Ask::What::cannot, std::uint32_t(a), 1});
    check(f.service.inside("1") && f.told_.empty());
    f.service.ask("1", {w::Ask::What::cannot, std::uint32_t(a), 2});
    f.step();
    check(!f.service.inside("1") && f.service.inside("2") && f.told_.contains("1"));
    f.home("1", 1);
    check(f.told<w::Leave>("1")->why == w::Why::cannot && f.count("arena.left", "1") == 1);
    for (const auto &[e, v] : f.events)
        if (e == "arena.left") check(v.find("reason")->as_string() == "cannot");
    // One that hung for so long that it lost count of the arena; not when it is in another by now.
    f.service.ask("2", {w::Ask::What::lost, std::uint32_t(a) + 1});
    check(f.service.inside("2"));
    f.service.ask("2", {w::Ask::What::lost, std::uint32_t(a)});
    f.step();
    f.home("2", 2);
    check(f.told<w::Leave>("2")->why == w::Why::left && f.count("arena.left", "2") == 1 && f.told_.contains("2"));
}

static void deathAndWatching() {
    Fake f;
    f.add("1"), f.add("2"), f.add("3");
    const auto a = f.open();
    f.tiles(a);
    check(f.ok("rules", map({{"arena", a}, {"damage", "all"}})));
    for (const char *s : {"1", "2", "3"}) check(f.ok("enter", map({{"arena", a}, {"session", s}, {"at", at(4, 4)}})));
    check(f.ok("loadout", map({{"arena", a}, {"weapons", list({map({{"name", "weaponspec_pistol_polymer_default"}, {"ammo", 60}})})}, {"armour", 50}})));
    f.step(), f.step(), f.step();
    check(f.people["1"].armour == 500 && f.told<w::Loadout>("1") && f.told<w::Loadout>("1")->weapons.size() == 1 && f.told<w::Loadout>("1")->armour == 500);
    check(f.service.mayHurt("1", "2") && !f.service.mayHurt("1", "9"));
    f.service.hurt("1", "2", 20);
    f.people["2"].dead = true;
    check(f.service.died("2", "1", "weapon", 0x5875B5DC));
    check(!f.service.died("2", "1", "weapon"));  // once
    f.step();
    check(f.count("arena.hit", "2") == 1 && f.count("arena.died", "2") == 1);
    for (const auto &[e, v] : f.events)
        if (e == "arena.died") check(v.find("killer")->as_string() == "1" && v.find("weapon")->as_string() == "0x5875B5DC" && v.find("cause")->as_string() == "weapon");
    check(!f.service.mayHurt("1", "2") && f.service.home("2"));
    f.kept["2"].clear();
    check(f.ok("place", map({{"arena", a}, {"session", "2"}, {"at", at(8, 8)}, {"frozen_ms", 1000}})));
    f.step();
    check(!f.people["2"].dead && f.people["2"].health == 1000 && f.told<w::Place>("2") && f.told<w::Loadout>("2"));  // alive, armed
    // Watching: the camera goes with somebody who plays, and on when that one stops.
    check(f.ok("spectate", map({{"arena", a}, {"session", "1"}, {"on", true}})));
    f.step(), f.step();
    check(f.people["1"].watching == "2");
    f.service.ask("1", {w::Ask::What::watch, std::uint32_t(a), 0, 30});
    check(f.people["1"].watching == "3");
    check(f.ok("spectate", map({{"arena", a}, {"session", "3"}, {"on", true}})));
    f.step(), f.step();
    check(f.people["1"].watching == "2");
    check(f.ok("place", map({{"arena", a}, {"session", "1"}, {"at", at(0, 0)}})));
    check(f.people["1"].watching.empty());
    check(f.ok("leave", map({{"session", "3"}})));
    f.step();
    f.home("3", 3);
}

static void carsAndCallbacks() {
    Fake f;
    f.add("1"), f.add("2");
    const auto a = f.open();
    f.tiles(a);
    for (const char *s : {"1", "2"}) check(f.ok("enter", map({{"arena", a}, {"session", s}, {"at", at(4, 4)}})));
    f.step(), f.step();
    check(f.error("car", map({{"arena", a}, {"session", "1"}, {"model", "nocar"}, {"at", at(0, 0)}})).find("no such model") != std::string::npos);
    f.slowCars = true;
    check(f.ok("car", map({{"arena", a}, {"session", "1"}, {"model", "blista2"}, {"at", at(0, 0)}, {"colour", "coral"}, {"strong", true}})));
    f.step();
    check(!f.told<w::Car>("1"));
    f.slowCars = false;
    f.step();
    const auto car = f.told<w::Car>("1");
    check(car && car->entity == 9001 && car->locked && car->strong && car->colour == Colour::coral);
    check(f.ok("car", map({{"arena", a}, {"session", "1"}, {"model", "akane"}, {"at", at(0, 0)}})));  // instead of the first
    check(f.cars.size() == 1 && f.cars.contains("car2"));
    f.step();
    check(f.ok("uncar", map({{"arena", a}})) && f.cars.empty());
    f.step();
    check(f.told<w::Car>("1")->entity == 0);
    check(f.ok("car", map({{"arena", a}, {"session", "1"}, {"model", "akane"}, {"at", at(0, 0)}})));
    check(f.ok("spectate", map({{"arena", a}, {"session", "1"}, {"on", true}})) && f.cars.empty());

    // A resource that answers an event by closing the arena, from inside the event.
    f.onEvent = [&](std::string_view e, const Value &) { if (e == "arena.key") f.ok("close", map({{"arena", a}})); };
    f.service.ask("1", {w::Ask::What::key, std::uint32_t(a)});
    f.service.ask("2", {w::Ask::What::key, std::uint32_t(a)});
    f.step(), f.step();
    f.home("1", 1), f.home("2", 2);
    // Nonsense from a game changes nothing, and too much of it is left out.
    int refused = 0;
    for (int i = 0; i < 500; ++i) refused += !f.service.ask("1", {w::Ask::What::key, 99}).empty();
    check(refused == 500 && f.service.counters().refused > 400);
}

/// Four arenas of sixteen on 24 x 24 tiles, everybody moving, plates cracking and turning, a HUD every second.
static void load() {
    Fake f;
    std::vector<std::int64_t> arenas;
    for (int i = 0; i < 4; ++i) {
        arenas.push_back(f.open("load" + std::to_string(i)));
        f.tiles(arenas.back(), 24);
        for (int k = 0; k < 16; ++k) {
            const auto s = std::to_string(i * 16 + k + 1);
            f.add(s);
            check(f.ok("enter", map({{"arena", arenas.back()}, {"session", s}, {"at", at(k * 4, 8)}})));
        }
    }
    for (int i = 0; i < 5; ++i) f.step();
    check(f.count("arena.ready") == 64);
    const auto before = f.service.counters();
    std::vector<double> cost;
    for (int t = 0; t < 400; ++t) {
        for (auto &[s, p] : f.people) p.seen.at.x += .02f, ++p.seen.sample;
        const auto t0 = std::chrono::steady_clock::now();
        if (t % 20 == 0)
            for (const auto a : arenas) {
                check(f.ok("set", map({{"arena", a}, {"ids", list({t % 500 + 1, t % 500 + 2, t % 500 + 3})}, {"state", "crack"}})));
                check(f.ok("move", map({{"arena", a}, {"ids", list({t % 500 + 4})}, {"motion", map({{"type", "spin"}, {"rate", 30}})}})));
                for (const auto &[s, p] : f.people)
                    if (f.service.inside(s) && (std::stoi(s) - 1) / 16 == &a - arenas.data()) {
                        check(f.ok("hud", map({{"arena", a}, {"session", s}, {"top", list({map({{"label", "Left"}, {"value", t}})})}, {"goal", map({{"title", "Stay up"}, {"text", "The floor falls"}})}})));
                    }
                check(f.call("state", map({{"arena", a}})).value().find("players")->as_array().size() == 16);
            }
        f.now += 50;
        f.service.step();
        cost.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        for (auto &[s, p] : f.people) p.heard.clear();
    }
    std::sort(cost.begin(), cost.end());
    const auto &c = f.service.counters();
    const double each = double(c.bytes - before.bytes) / 64 / 20;  // twenty seconds
    std::cout << "four arenas of sixteen: " << cost[200] << " ms a tick, 99% " << cost[396] << " ms, " << each << " bytes a player a second, largest notice " << c.largest << "\n";
    // The tick is 50 ms. Wide, for a busy test PC.
    check(cost[200] < 8 && each < 1500 && c.largest <= 4096);
}

int main() {
    arguments();
    hudText();
    inAndOut();
    resourceGone();
    moved();
    homeAgain();
    roomOfMatches(), cannot();
    deathAndWatching();
    carsAndCallbacks();
    aiLife(), aiGone(), aiStage(), aiFight(), aiCars();
    load();
    aiLoad();
    std::cout << (failed ? "failed\n" : "passed all\n");
    return failed != 0;
}
