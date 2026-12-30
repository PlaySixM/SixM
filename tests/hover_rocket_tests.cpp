// Skyhook rockets without a game or a server: the way they fly, the lock, the words, what the server decides
// (server/hover_rockets.hpp), what each screen shows (adapters/larp/hover_records.hpp) over a slow and lossy line, and
// what 32 bikes and 64 players cost.
#include "client/voice/hover_audio.hpp"
#include "shared/hoverbike.hpp"
#include "server/hover_rockets.hpp"
#include "adapters/larp/hover_records.hpp"
#ifdef SIXM_HOVER_CLIENT
#include "client/hover_link.hpp"
#include "client/power_moves_link.hpp"
#endif
#include <chrono>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <sstream>
#include <stdexcept>

using namespace sixm;
using namespace sixm::hover;

static void check(bool ok, const std::string &what) {
    if (!ok) throw std::runtime_error(what);
}
static std::string num(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.2f", v);
    return b;
}
static std::int64_t integer(const Value &v, const char *key) { const auto *f = v.find(key); return f ? f->as_int(-1) : -1; }
static double number(const Value &v, const char *key) { const auto *f = v.find(key); return f && f->is_number() ? f->as_number() : 1e9; }
static std::string word(const Value &v, const char *key) { const auto *f = v.find(key); return f && f->is_string() ? f->as_string() : std::string(); }

static std::string asJson(const Value &v) {
    if (v.is_map()) {
        std::string o = "{";
        for (const auto &e : v.as_map()) o += (o.size() > 1 ? ",\"" : "\"") + e.key + "\":" + asJson(e.value);
        return o + "}";
    }
    if (v.is_array()) {
        std::string o = "[";
        for (const auto &e : v.as_array()) o += (o.size() > 1 ? "," : "") + asJson(e);
        return o + "]";
    }
    if (v.is_string()) return "\"" + v.as_string() + "\"";
    if (v.is_bool()) return v.as_bool() ? "true" : "false";
    if (v.is_int()) return std::to_string(v.as_int());
    char b[40];
    std::snprintf(b, sizeof b, "%.10g", v.is_number() ? v.as_number() : 0.);
    return b;
}

/// A world whose things move along known paths, so "where it was 200 ms ago" is exact.
struct World {
    struct Thing {
        std::uint64_t entity{};
        bool vehicle{true};
        std::function<Vec(double)> path;  ///< seconds
        std::vector<std::string> people;
        double heading{}, radius{2.6};
    };
    /// Of the street: `owner` runs it ("": nobody).
    struct Street {
        std::uint64_t entity{};
        bool car{true};
        std::function<Vec(double)> path;
        std::string owner;
        bool full{};  ///< cannot be handed to anybody
    };
    std::vector<Street> street;
    std::vector<std::pair<std::string, std::uint64_t>> taken;
    std::vector<Vec> crimes;
    std::uint64_t entityOf(const std::string &s) const { return 1000 + std::hash<std::string>{}(s) % 100000; }
    struct P { std::uint64_t bike{}; std::uint32_t rtt{}; bool knows{true}, shielded{}; };
    std::vector<Thing> things;
    std::map<std::string, P> players;
    struct Said { std::uint64_t at; std::string to, name; Value v; };
    std::vector<Said> said;
    struct Hurt { std::string by, who; int damage; };
    std::vector<Hurt> hurt;
    std::vector<std::pair<std::string, Value>> events;
    Settings set{};
    std::unique_ptr<RocketBook> book;
    std::uint64_t now{100000};
    std::uint32_t serial{};
    double noiseM{}, noiseMps{};  ///< how far the vehicles' samples are off, each way
    std::mt19937 noise{3};
    Vec rough(double most) {
        std::uniform_real_distribution<> d(-most, most);
        const double x = d(noise), y = d(noise);
        return {x, y, d(noise)};
    }
    double sec(std::uint64_t ms) const { return double(ms) / 1000; }
    Thing *thing(std::uint64_t e) {
        for (auto &t : things) if (t.entity == e) return &t;
        return nullptr;
    }
    Vec at(const Thing &t, double agoMs = 0) const { return t.path(sec(now) - agoMs / 1000); }
    Vec going(const Thing &t, double agoMs = 0) const { return (at(t, agoMs) - at(t, agoMs + 50)) * 20; }

    void open() {
        set.enabled = true;
        Hooks h;
        h.rider = [this](const std::string &s) -> std::optional<Rider> {
            const auto p = players.find(s);
            if (p == players.end() || !p->second.bike) return std::nullopt;
            const auto *t = thing(p->second.bike);
            return Rider{t->entity, "", at(*t), going(*t), float(t->heading), 0, set.grantFlags(), p->second.rtt};
        };
        h.marks = [this](const std::string &, double ago) {
            std::vector<Mark> out;
            for (const auto &t : things) out.push_back({t.entity, t.vehicle, at(t, t.vehicle ? ago : 0), going(t, ago), t.vehicle ? t.radius : 1.1, t.people});
            if (noiseM > 0)
                for (auto &m : out) m.at = m.at + rough(noiseM), m.going = m.going + rough(noiseMps);
            return out;
        };
        h.strike = [this](const std::string &by, const std::string &who, int damage) {
            if (players[who].shielded) return false;
            hurt.push_back({by, who, damage});
            return true;
        };
        h.audience = [this](const std::string &, const Vec &from, double r) {
            std::vector<std::string> out;
            for (const auto &[s, p] : players)
                for (const auto &t : things)
                    if (p.knows && std::find(t.people.begin(), t.people.end(), s) != t.people.end() && (at(t) - from).length() <= r) { out.push_back(s); break; }
            return out;
        };
        const auto target = [this](const Street &b) {
            const Vec p = b.path(sec(now)), v = (p - b.path(sec(now) - .05)) * 20;
            return powers::Target{b.entity, b.car ? power::BodyKind::car : power::BodyKind::person, float(p.x), float(p.y), float(p.z), float(v.x), float(v.y), float(v.z), b.owner};
        };
        h.street.around = [this, target](const std::string &, float x, float y, float z, float r) {
            std::vector<powers::Target> out;
            for (const auto &b : street)
                if (const auto t = target(b); std::hypot(t.x - x, t.y - y, t.z - z) <= r) out.push_back(t);
            return out;
        };
        h.street.find = [this, target](std::uint64_t e) -> std::optional<powers::Target> {
            for (const auto &b : street) if (b.entity == e) return target(b);
            return std::nullopt;
        };
        h.street.knows = [this](const std::string &s) { return players.contains(s) && players[s].knows; };
        h.street.take = [this](const std::string &s, std::uint64_t e, std::uint32_t) {
            for (auto &b : street) if (b.entity == e && !b.full) return b.owner = s, taken.emplace_back(s, e), true;
            return false;
        };
        h.street.actor = [this](const std::string &s) -> std::optional<powers::Actor> {
            if (!players.contains(s)) return std::nullopt;
            powers::Actor a;
            a.entity = entityOf(s), a.onFoot = false;
            return a;
        };
        h.crime = [this](const std::string &, const std::string &, const Vec &at) { crimes.push_back(at); };
        h.notice = [this](const std::string &s, const char *name, Value v) { said.push_back({now, s, name, std::move(v)}); };
        h.emit = [this](const char *name, Value v) { events.emplace_back(name, std::move(v)); };
        book = std::make_unique<RocketBook>(set, std::move(h));
    }
    void add(const std::string &who, std::uint64_t entity, std::function<Vec(double)> path, double heading, std::uint32_t rtt = 60, bool vehicle = true) {
        things.push_back({entity, vehicle, std::move(path), {who}, heading});
        players[who] = {vehicle ? entity : 0, rtt};
    }
    void run(std::uint64_t ms, std::uint64_t tick = 50) {
        for (const auto end = now + ms; now < end;) now += tick, book->step(now);
    }
    Ask shot(const std::string &who, std::uint64_t target = 0) {
        const auto &t = *thing(players[who].bike);
        Ask a;
        a.kind = Ask::fire, a.serial = ++serial, a.bike = t.entity, a.target = target;
        a.at = at(t) + facing(t.heading, 0) * 2.2;
        a.heading = float(t.heading);
        return a;
    }
    int count(const std::string &name, const std::string &to = "") const {
        return int(std::count_if(said.begin(), said.end(), [&](const Said &s) { return s.name == name && (to.empty() || s.to == to); }));
    }
    const Value &last(const std::string &name) const {
        for (auto i = said.rbegin(); i != said.rend(); ++i) if (i->name == name) return i->v;
        throw std::runtime_error("never said: " + name);
    }
};
static auto still(double x, double y, double z = 10) { return [=](double) { return Vec{x, y, z}; }; }

static void flying() {
    Rocket r;
    for (int i = 0; i < 60; ++i) r.step(nullptr);
    check(std::abs(r.at.y - 115) < .01 && std::abs(r.at.x) < 1e-9, "straight on at 115 m/s");
    // From any side, and a target that runs across.
    for (int deg = -100; deg <= 100; deg += 20) {
        Rocket h;
        const Vec start = facing(deg, 5) * 180;
        double nearest = 1e9;
        for (int i = 0; i < 300; ++i) {
            const Vec at = start + Vec{30, 10, 2} * (i / 60.);
            h.step(&at, {30, 10, 2});
            nearest = std::min(nearest, (h.at - at).length());
        }
        check(nearest < 2.6, "homes in on a target " + std::to_string(deg) + " degrees off: " + num(nearest));
    }
    Rocket b;
    const Vec behind{0, -50, 0};
    for (int i = 0; i < 300; ++i) b.step(&behind);
    check(b.at.finite(), "a target straight behind breaks nothing");
    const auto p = passing({0, 0, 0}, {0, 10, 0}, {1, 5, 0}, {1, 5, 0});
    check(std::abs(p.distance - 1) < 1e-6 && std::abs(p.when - .5) < 1e-6, "nearest point of a pass");
}

static void lock() {
    std::vector<Lockable> l{{1, {0, 100, 0}, true}, {2, {20, 90, 0}, true}, {3, {200, 100, 0}, true}, {4, {0, 290, 0}, true}, {5, {0, 400, 0}, true}, {6, {0, -50, 0}, true}};
    check(pickLock({}, {0, 1, 0}, l, 0, 300) == 1, "what is straight ahead");
    check(pickLock({}, {0, 1, 0}, l, 2, 300) == 2, "the one already held stays");
    l.resize(0);
    l.push_back({5, {0, 400, 0}, true});
    l.push_back({6, {0, -50, 0}, true});
    check(!pickLock({}, {0, 1, 0}, l, 0, 300), "nothing too far or behind");
}

/// The sounds: nearer is louder, left is left, the far one later and at last silent; the output stays in range and ends.
static void sounds() {
    using voice::RocketAudio;
    const Pose me{0, 0, 0, 0};
    const auto near = RocketAudio::heard(true, 20, 0, 0, me, 1), far = RocketAudio::heard(true, 200, 0, 0, me, 1);
    check(near.gain > far.gain && far.gain > 0 && far.wait > near.wait && near.pan > .3f, "a blast by distance and side");
    check(RocketAudio::heard(true, -20, 0, 0, me, 1).pan < -.3f, "from the left");
    check(RocketAudio::heard(true, 400, 0, 0, me, 1).gain == 0 && RocketAudio::heard(false, 5, 0, 0, me, 0).gain == 0, "too far, or muted");
    RocketAudio a;
    for (int i = 0; i < 40; ++i) a.play(RocketAudio::heard(i & 1, 3, 1, 0, me, 1));
    std::vector<float> out(480 * 2);
    float most = 0, last = 0;
    for (int block = 0; block < 260; ++block) {
        std::fill(out.begin(), out.end(), 0.f);
        a.render(out.data(), 480);
        last = 0;
        for (const float v : out) last = std::max(last, std::abs(v));
        check(std::isfinite(last) && last <= 1.f, "in range");
        most = std::max(most, last);
    }
    check(most > .05f && last == 0, "heard, and over after two seconds");
    for (const auto kind : {voice::HoverAudio::Kind::bladesOut, voice::HoverAudio::Kind::bladesIn, voice::HoverAudio::Kind::flares}) {
        voice::HoverAudio b;
        b.play(voice::HoverAudio::heard(kind, 2, 2, 0, me, 1));
        most = last = 0;
        for (int block = 0; block < 260; ++block) {
            std::fill(out.begin(), out.end(), 0.f);
            b.render(out.data(), 480);
            last = 0;
            for (const float v : out) check(std::isfinite(v), "the small sounds are numbers"), last = std::max(last, std::abs(v));
            most = std::max(most, last);
        }
        check(most > .04f && most < .8f && last == 0, "blades and flares: heard, not too loud, over (" + std::to_string(most) + ")");
    }
    check(voice::HoverAudio::heard(voice::HoverAudio::Kind::bladesOut, 60, 0, 0, me, 1).gain == 0, "blades only from close by");
}

static std::vector<std::string> split(const std::string &s) {
    std::istringstream in(s);
    std::vector<std::string> out;
    for (std::string w; in >> w;) out.push_back(w);
    return out;
}
static void words() {
    Ask f;
    f.kind = Ask::fire, f.serial = 7, f.bike = 99, f.pod = 1, f.target = 12345678901ull, f.at = {-1234.56, 2.5, 31}, f.heading = 271.3f, f.pitch = -12.5f;
    const auto g = parseAsk(split(askCommand(f)));
    check(g && g->kind == Ask::fire && g->serial == 7 && g->bike == 99 && g->pod == 1 && g->target == f.target && std::abs(g->at.x + 1234.56) < .01 && std::abs(g->heading - 271.3f) < .06f, "fire");
    Ask w;
    w.kind = Ask::wall, w.serial = 7, w.ageMs = 1500, w.at = {1, 2, 3};
    const auto v = parseAsk(split(askCommand(w)));
    check(v && v->kind == Ask::wall && v->ageMs == 1500 && v->at.z == 3, "wall");
    Ask d;
    d.kind = Ask::flares, d.serial = 8, d.bike = 99;
    check(parseAsk(split(askCommand(d)))->bike == 99, "flares");
    Ask l;
    l.kind = Ask::down, l.serial = 9, l.bike = 99, l.at = {-5.25, 6, 30.5}, l.heading = 88.5f;
    const auto lies = parseAsk(split(askCommand(l)));
    check(lies && lies->kind == Ask::down && lies->serial == 9 && lies->bike == 99 && lies->at.x == -5.25 && std::abs(lies->heading - 88.5f) < .06f, "where a bike fell");
    check(!parseAsk(split("hover-use down 9 0 1 2 3 0")) && !parseAsk(split("hover-use down 9 99 1 2 nan 0")), "a bad one is refused");
    for (const char *bad : {"hover-use", "hover-use fire 1", "hover-use fire 0 1 0 0 1 1 1 0 0", "hover-use fire 1 1 2 0 1 1 1 0 0", "hover-use fire 1 1 0 0 nan 1 1 0 0",
                            "hover-use fire 1 1 0 0 1 1 1 0 91", "hover-use fire 1 1 0 0 1e9 1 1 0 0", "hover-use fire 1 1 0 0 1 1 1 0 0 5", "hover-use wall 1 99999 1 1 1",
                            "hover-use flares 1 0", "hover-use boom 1 1", "power-use fire 1 1 0 0 1 1 1 0 0"})
        check(!parseAsk(split(bad)), std::string("refused: ") + bad);
}

static void configured() {
    std::string error;
    const auto none = parseSettings(Value::map({{"rockets", Value(true)}}), error);
    check(none && !none->enabled && none->grantFlags() == 0, "off unless enabled");
    check(parseSettings(Value::map({{"enabled", Value(true)}}), error)->grantFlags() == Grant::known, "enabled: all of it");
    check(parseSettings(Value::map({{"enabled", Value(true)}, {"rockets", Value(false)}}), error)->grantFlags() == (Grant::hover | Grant::flares), "no rockets, no homing");
    check(!parseSettings(Value::map({{"enabled", Value(true)}, {"cooldown_s", Value(0.0)}}), error) && error == "cooldown_s is 0.25-60", error);
    check(!parseSettings(Value::map({{"enable", Value(true)}}), error), "an unknown field is named");
}

static void hitting() {
    World w;
    w.add("ann", 10, still(0, 0), 0);
    w.add("bob", 20, still(3, 150), 0);
    w.add("eve", 30, still(200, 0), 0);
    w.open();
    check(w.book->ask("ann", w.shot("ann", 20), w.now).empty(), "fires");
    check(w.count("sixm.hover.launch") == 3, "all three are told");
    w.run(3000);
    check(w.hurt.size() == 1 && w.hurt[0].who == "bob" && w.hurt[0].damage == int(std::lround(70 * .7)), "bob is hit once");
    check(w.count("sixm.hover.end") == 3, "and all three are told");
    const auto &e = w.last("sixm.hover.end");
    check(integer(e, "entity") == 20 && std::hypot(number(e, "x"), number(e, "y"), number(e, "z")) <= 2.7, "on his bike");
    const auto &hits = e.find("hits")->as_array();
    check(hits.size() == 1 && integer(hits[0], "entity") == 20 && integer(hits[0], "damage") == 450, "which takes damage");
    check(w.book->flying() == 0, "it is over");
    // Straight, past him: nothing, and it ends by itself.
    w.hurt.clear();
    w.run(1000);
    w.things[1].path = still(30, 150);
    check(w.book->ask("ann", w.shot("ann"), w.now).empty(), "a straight one");
    w.run(6000);
    check(w.hurt.empty() && w.book->flying() == 0 && integer(w.last("sixm.hover.end"), "entity") == 0, "misses");
    // Somebody on foot by the blast is hurt less than in the middle of it.
    w.add("joe", 40, still(4, 60, 10), 0, 60, false);
    w.things[1].path = still(0, 60);
    check(w.book->ask("ann", w.shot("ann", 20), w.now).empty(), "again");
    w.run(2000);
    check(w.hurt.size() == 2 && w.hurt[0].who == "bob" && w.hurt[1].who == "joe" && w.hurt[1].damage < 70 && w.hurt[1].damage > 20, "the blast reaches joe");
    for (const auto &h : w.hurt) check(h.who != "ann", "never the rider's own");
    // Protected: neither he nor his bike.
    w.hurt.clear();
    w.players["bob"].shielded = w.players["joe"].shielded = true;
    w.run(1000);
    w.book->ask("ann", w.shot("ann", 20), w.now);
    w.run(2000);
    check(w.hurt.empty() && w.last("sixm.hover.end").find("hits")->as_array().empty(), "a protected player and his bike are left alone");
}

/// The street's cars and people: locked (cars only), hit, thrown and set on fire, the same words to everybody.
static void theStreet() {
    const auto hitsOf = [](const Value &v) { return v.find("hits")->as_array(); };
    const auto hitOn = [&](const Value &v, std::uint64_t e) -> const Value * {
        for (const auto &h : v.find("hits")->as_array()) if (integer(h, "entity") == std::int64_t(e)) return &h;
        return nullptr;
    };
    for (const std::uint32_t rtt : {20u, 200u, 400u}) {
        World w;
        w.add("ann", 10, still(0, 0), 0, rtt);
        w.add("bob", 20, still(60, 150), 0);
        w.street.push_back({500, true, [](double t) { return Vec{-20 + 14 * (t - 100), 150, 10}; }, "bob"});  // crosses at 50 km/h, bob's game runs it
        w.street.push_back({501, true, still(400, 0), ""});
        w.open();
        check(w.book->ask("ann", w.shot("ann", 500), w.now).empty() && integer(w.last("sixm.hover.launch"), "target") == 500, "a street car is locked");
        w.run(3000);
        const auto &e = w.last("sixm.hover.end");
        check(integer(e, "entity") == 500 && std::hypot(number(e, "x"), number(e, "y"), number(e, "z")) <= 2.6, "and met, moving, on a line of " + std::to_string(rtt) + " ms");
        check(w.count("sixm.powers.impact") == 2 && w.count("sixm.powers.impact", "ann") == 1, "both are told once, the way of a hero's blow");
        const auto &i = w.last("sixm.powers.impact");
        const auto *h = hitOn(i, 500);
        check(h && hitsOf(i).size() == 1 && integer(i, "move") == int(power::Move::blast), "only that car");
        check(integer(*h, "by") == std::int64_t(w.entityOf("bob")) && integer(*h, "kind") == int(power::BodyKind::car), "pushed by the one game that runs it");
        check(number(*h, "vz") > 3 && number(*h, "vy") > 3 && integer(*h, "ms") == 8000 && integer(*h, "damage") == 450, "thrown up and away, burning, its engine hurt");
        check(w.crimes.size() == 1 && w.hurt.empty(), "one crime, no player hurt");
    }
    // From a bike above the street, at cars close ahead and below: met, not flown over. As near as a rocket can turn (26 m).
    for (const auto &car : {Vec{0, 25, 4}, Vec{6, 30, 2}, Vec{-12, 34, 2}, Vec{0, 44, 0}, Vec{15, 60, 0}}) {
        World w;
        w.add("ann", 10, still(0, 0), 0);
        w.street.push_back({510, true, [car](double) { return car; }, "ann"});
        w.open();
        check(pickLock({0, 0, 10}, {0, 1, 0}, {{510, car, true}}, 0, 300) == 510, "the lock takes a car this near");
        w.book->ask("ann", w.shot("ann", 510), w.now);
        w.run(6000);
        check(integer(w.last("sixm.hover.end"), "entity") == 510, "a car " + std::to_string(int(car.y)) + " m ahead, below the bike, is met");
    }
    {   // People: never locked, but a straight one goes off on them and what is near falls less far.
        World w;
        w.add("ann", 10, still(0, 0), 0);
        w.street.push_back({600, false, still(0, 80), "ann"});
        w.street.push_back({601, false, still(5.2, 80), ""});
        w.street.push_back({602, true, still(0, 84.5), "zed"});   // of a game that knows no hoverbikes
        w.street.push_back({603, false, still(20, 80), "ann"});
        w.open();
        check(w.book->ask("ann", w.shot("ann", 600), w.now).empty() && integer(w.last("sixm.hover.launch"), "target") == 0, "a person is no target: it goes straight");
        w.run(2000);
        const auto &i = w.last("sixm.powers.impact");
        const auto *first = hitOn(i, 600), *second = hitOn(i, 601), *car = hitOn(i, 602);
        check(first && second && car && !hitOn(i, 603), "the three round it");
        check(integer(*first, "damage") == 200 && integer(*first, "ms") >= power::blastBurnMs, "hit: dead and burning");
        check(integer(*second, "damage") < 150 && integer(*second, "damage") > 50 && number(*second, "vx") > 2 && integer(*second, "ms") == power::blastLieMs, "beside it: hurt, thrown outward, no fire");
        check(w.taken.size() == 2 && w.taken[0].first == "ann" && w.taken[1].first == "ann", "what no game can throw is handed to the rider's");
        for (const auto &h : hitsOf(i)) {
            const double v = std::hypot(number(h, "vx"), number(h, "vy"), number(h, "vz"));
            check(v <= (integer(h, "kind") == 1 ? power::maxCarMps : power::maxPersonMps) + .01, "no throw is too fast for the samples");
        }
#ifdef SIXM_HOVER_CLIENT
        const auto read = client::moveNoticeFromEvent("{\"t\":\"event\",\"name\":\"sixm.powers.impact\",\"data\":" + asJson(i) + "}");
        const auto *got = std::get_if<power::MoveImpact>(&read);
        check(got && got->move == power::Move::blast && got->hits.size() == 3 && power::blastBurns(got->hits[0]) >= 5000, "and the client reads it");
#endif
        int told = 0;
        for (const auto &[name, v] : w.events) told += name == "hoverbike.hit" && (word(v, "kind") == "person" || word(v, "kind") == "car");
        check(told == 3, "resources hear of each");
    }
    {   // A crowd: the nearest twelve. A body nobody can be given: left alone. A safe zone: nothing and no crime.
        World w;
        w.set.safe.push_back({500, 80, 10, 30});
        w.add("ann", 10, still(0, 0), 0);
        for (int k = 0; k < 20; ++k) w.street.push_back({std::uint64_t(700 + k), false, still(-3 + .3 * k, 80), "ann"});
        w.open();
        w.book->ask("ann", w.shot("ann"), w.now);
        w.run(2000);
        check(hitsOf(w.last("sixm.powers.impact")).size() == power::maxHits, "twelve at most");
        w.street.clear();
        w.street.push_back({800, true, still(0, 80), "", true});
        const int before = w.count("sixm.powers.impact");
        w.book->ask("ann", w.shot("ann"), w.now);
        w.run(2000);
        check(w.count("sixm.powers.impact") == before && integer(w.last("sixm.hover.end"), "entity") == 800, "a car nobody can run stays as it is");
        const auto crimes = w.crimes.size();
        w.things[0].path = still(500, 20);
        w.street.assign(1, {801, true, still(500, 80), "ann"});
        w.book->ask("ann", w.shot("ann", 801), w.now);
        w.run(2000);
        check(integer(w.last("sixm.hover.end"), "entity") == 801 && w.count("sixm.powers.impact") == before && w.crimes.size() == crimes, "harmless in a safe zone");
    }
    {   // Turned off; and a server without a street.
        World w;
        w.set.streetCars = w.set.streetPeople = false;
        w.add("ann", 10, still(0, 0), 0);
        w.street.push_back({900, true, still(0, 80), "ann"});
        w.open();
        w.book->ask("ann", w.shot("ann", 900), w.now);
        check(integer(w.last("sixm.hover.launch"), "target") == 0, "off: no lock");
        w.run(6000);
        check(w.count("sixm.powers.impact") == 0, "off: no hit");
        std::string error;
        check(!parseSettings(Value::map({{"enabled", Value(true)}, {"burn_s", Value(60.0)}}), error) && error == "burn_s is 0-10", error);
        const auto s = parseSettings(Value::map({{"enabled", Value(true)}, {"street_people", Value(false)}, {"damage_people", Value(std::int64_t(0))}}), error);
        check(s && s->streetCars && !s->streetPeople && s->damagePeople == 0, "the settings are read");
    }
    check(!power::mayAsk(std::uint8_t(power::Move::blast)), "no client may ask for a blast");
    // The lock on the screen: a street car is an ordinary target there.
    check(pickLock({0, 0, 10}, {0, 1, 0}, {{500, {3, 100, 8}, true}}, 0, 300) == 500, "and the screen locks it");
}

/// How often a homing rocket hits a bike that flies the real flight model (shared/hoverbike.hpp) and does one thing. No
/// clock and no chance but a fixed seed: the same numbers on every run. Rockets are fired one by one, on lines of 40-200 ms.
struct Bob {
    Flight flight{};
    Observed bike{};
    Input keys{};
    std::vector<Vec> was{};  ///< every sixtieth of a second since `began`
    double began{};
    void begin(double sec, const Vec &from, double headingDeg, double speed) {
        const Vec go = facing(headingDeg, 0) * speed;
        bike = {from.x, from.y, from.z, float(-headingDeg * 3.14159265358979 / 180), float(go.x), float(go.y), 0};
        began = sec;
        was.assign(1, from);
    }
    void until(double sec, const std::function<void(double, Input &)> &rides) {
        while (began + double(was.size() - 1) / 60 < sec) {
            Input in;
            rides(began + double(was.size() - 1) / 60, in);
            const auto o = flight.frame(1 / 60., bike, {true, false, bike.x, bike.y, 0}, {}, in, {Grant::known, 60});
            bike.vx = o.vx, bike.vy = o.vy, bike.vz = o.vz, bike.yaw = o.yaw;
            bike.x += o.vx / 60., bike.y += o.vy / 60., bike.z += o.vz / 60.;
            was.push_back({bike.x, bike.y, bike.z});
        }
    }
    Vec at(double sec) const {
        const double k = std::clamp((sec - began) * 60, 0., double(was.size() - 1));
        const auto i = std::min(std::size_t(k), was.size() - 1), j = std::min(i + 1, was.size() - 1);
        return was[i] + (was[j] - was[i]) * (k - double(i));
    }
};
struct Shot { bool hit{}; double metAt{}, nearest{1e9}; };
struct Trial {
    double distance{}, off{}, up{}, heading{}, speed{}, shooter{};  ///< bob from ann: metres, degrees off her nose, metres above; his heading and speed; her speed
    std::uint32_t rtt{};
    bool rough{};  ///< uneven samples of him: up to 0.2 m and 1 m/s off, each way
};
/// Where on his way it met him: the server counts him as ann saw him, a line and a moment ago. `flares` count at once.
static double metHimAt(const Trial &t, const Shot &s, bool flares) {
    return s.metAt - RocketBook::wallGraceMs / 1000. - (flares ? 0 : std::min<std::uint32_t>(t.rtt + RocketBook::viewDelayMs, RocketBook::mostDelayMs) / 50 * 50 / 1000.);
}
/// One rocket at bob, who rides as `rides` says (seconds since the shot). `flaresAt`: seconds after the shot, below 0: none.
static Shot oneRocket(const Trial &t, const std::function<void(double, Input &)> &rides, double flaresAt = -1) {
    World w;
    const double t0 = w.sec(w.now);
    auto bob = std::make_shared<Bob>();
    const double lead = 1.5;  // he rides like that already when she fires
    bob->begin(t0 - lead, {0, 0, 40}, t.heading, t.speed);
    const auto ride = [&](double sec, Input &in) { rides(sec - t0, in); };
    bob->until(t0, ride);
    const Vec shift = facing(t.off, 0) * t.distance + Vec{0, 0, 40 + t.up} - bob->at(t0);  // where he is now is where the trial wants him
    w.add("ann", 10, [t0, v = t.shooter](double s) { return Vec{0, v * (s - t0), 40}; }, 0, t.rtt);
    w.add("bob", 20, [bob, shift](double s) { return bob->at(s) + shift; }, t.heading, t.rtt);
    if (t.rough) w.noiseM = .2, w.noiseMps = 1;
    w.open();
    auto a = w.shot("ann", 20);
    if (!w.book->ask("ann", a, w.now).empty() || integer(w.last("sixm.hover.launch"), "target") != 20) throw std::runtime_error("the trial's shot is no lock");
    for (int k = 0; k < 110 && w.book->flying(); ++k) {
        bob->until(w.sec(w.now + 50), ride);
        if (flaresAt >= 0 && w.sec(w.now) - t0 >= flaresAt) {
            Ask f;
            f.kind = Ask::flares, f.serial = 1, f.bike = 20;
            w.book->ask("bob", f, w.now);
            flaresAt = -1;
        }
        w.run(50);
    }
    return {integer(w.last("sixm.hover.end"), "entity") == 20, w.sec(w.now) - t0};
}
static int percent(int hits, int of) { return int(std::lround(100. * hits / of)); }

static void rates() {
    constexpr int shots = 200;
    std::string wrong;
    using Rides = std::function<void(double, Input &)>;
    const auto steer = [](float s, float gas) { return Rides([=](double, Input &in) { in.steer = s, in.throttle = gas; }); };
    struct Row { const char *name; double nearM, farM, cone; float side, gas; double speed; int least; bool rough{}; };
    // He only flies or turns: homing has to hit.
    for (const Row &r : {Row{"straight flight", 50, 200, 25, 0, 1, 48, 95}, Row{"wide circle", 50, 200, 25, .4f, 1, 45, 95}, Row{"tight circle", 50, 200, 25, 1, .35f, 20, 95},
                         Row{"straight flight, uneven samples", 50, 200, 25, 0, 1, 48, 95, true}, Row{"wide circle, uneven samples", 50, 200, 25, .4f, 1, 45, 95, true},
                         Row{"tight circle, uneven samples", 50, 200, 25, 1, .35f, 20, 95, true},
                         Row{"tight circle, fired from 15-50 m", 15, 50, 25, 1, .35f, 20, 95}, Row{"standing, fired from 15-50 m", 15, 50, 25, 0, 0, 0, 95},
                         Row{"tight circle, from 8-15 m", 8, 15, 25, 1, .35f, 20, 95}, Row{"tight circle, from 8-45 m, up to 60 degrees off", 8, 45, 60, 1, .35f, 20, 95},
                         Row{"standing, from 8-45 m, up to 60 degrees off", 8, 45, 60, 0, 0, 0, 95}}) {
        std::mt19937 dice(11);
        const auto any = [&](double a, double b) { return std::uniform_real_distribution<>(a, b)(dice); };
        int hits = 0;
        for (int k = 0; k < shots; ++k) {
            const float side = any(0, 1) < .5 ? r.side : -r.side;
            const Trial t{any(r.nearM, r.farM), any(-r.cone, r.cone), any(-8, 8), any(-180, 180), r.speed, any(0, 45), std::uint32_t(any(40, 200)), r.rough};
            hits += oneRocket(t, steer(side, r.gas)).hit;
        }
        std::cout << "rate: " << r.name << ": " << percent(hits, shots) << " % of " << shots << " hit\n";
        if (percent(hits, shots) < r.least) wrong += std::string(r.name) + "; ";
    }
    // He does something about it, this long before it would hit him.
    struct Dodge { const char *name; double from, to; int kind, least, most; };
    for (const Dodge &d : {Dodge{"hard brake 0.3-0.8 s before", .3, .8, 0, 0, 20}, Dodge{"hard brake 1.0-1.5 s before", 1, 1.5, 0, 0, 20},
                           Dodge{"brake and sharp turn 0.3-0.8 s before", .3, .8, 2, 0, 20}, Dodge{"sharp turn 0.65-1.0 s before", .65, 1, 1, 0, 50},
                           Dodge{"flares 0.3-1.5 s before", .3, 1.5, 3, 0, 2}, Dodge{"flares 0.1-0.3 s before", .1, .3, 3, 0, 25},
                           // In 0.4 s a sharp turn moves the bike 1.3 m, less than its own size: too late. And one that is over in time is flown after.
                           Dodge{"sharp turn 0.1-0.4 s before", .1, .4, 1, 90, 100}, Dodge{"sharp turn 2.0-2.5 s before", 2, 2.5, 1, 90, 100},
                           Dodge{"brake 2.0-2.5 s before, then flies on", 2, 2.5, 4, 90, 100}}) {
        std::mt19937 dice(12);
        const auto any = [&](double a, double b) { return std::uniform_real_distribution<>(a, b)(dice); };
        int hits = 0, of = 0, sideHits = 0, sideOf = 0, lineHits = 0, lineOf = 0;
        while (of < shots) {
            const Trial t{any(d.from > 1.9 ? 260 : 100, d.from > 1.9 ? 290 : 200), any(-25, 25), any(-8, 8), any(-180, 180), 48, any(0, 45), std::uint32_t(any(40, 200))};
            const auto flies = steer(0, 1);
            const auto calm = oneRocket(t, flies);
            const double when = metHimAt(t, calm, d.kind == 3) - any(d.from, d.to);
            const float turns = any(0, 1) < .5 ? 1.f : -1.f;
            if (!calm.hit || when < .1) continue;
            ++of;
            const bool side = std::abs(std::sin((t.heading - t.off) * 3.14159265358979 / 180)) > .7071;  // it comes at his side
            const int met = oneRocket(t, [&](double at, Input &in) {
                        flies(at, in);
                        if (at < when || d.kind == 3) return;
                        in.airbrake = d.kind != 1 && (d.kind != 4 || at < when + .3);
                        if (d.kind == 1 || d.kind == 2) in.steer = turns;
                    }, d.kind == 3 ? when : -1).hit;
            hits += met, (side ? sideHits : lineHits) += met, (side ? sideOf : lineOf) += 1;
        }
        std::cout << "rate: " << d.name << ": " << percent(hits, of) << " % of " << of << " hit (from the side " << percent(sideHits, sideOf) << " %, from ahead or behind " << percent(lineHits, lineOf) << " %)\n";
        if (const int p = percent(hits, of); p < d.least || p > d.most) wrong += std::string(d.name) + "; ";
    }
    if (!wrong.empty()) throw std::runtime_error("homing rates out of range: " + wrong);
}

static void rules() {
    World w;
    w.set.rocketCount = 4, w.set.reloadS = 10;
    w.set.safe.push_back({1000, 0, 10, 50});
    w.add("ann", 10, still(0, 0), 0);
    w.add("bob", 20, still(500, 0), 0);
    w.open();
    auto a = w.shot("ann");
    a.bike = 20;
    check(w.book->ask("ann", a, w.now) == "not-riding", "not from another's bike");
    check(w.book->ask("zed", a, w.now) == "not-riding", "nor on foot");
    // Held down with a perfect line: one a second. The same requests in clumps (a line that stalls): the same number.
    int steady = 0, clumped = 0;
    for (int i = 0; i < 40; ++i) steady += w.book->ask("ann", w.shot("ann"), w.now).empty(), w.run(100);
    check(steady == 4 && w.book->left("ann", w.now).rockets == 0, "one a second: " + std::to_string(steady));
    check(w.book->ask("ann", w.shot("ann"), w.now) == "empty", "then empty");
    w.run(10100);
    check(w.book->left("ann", w.now).rockets == 4, "full again after the reload");
    // Made 1 s apart, arriving 500 ms early and late by turns.
    for (int i = 0; i < 4; ++i) clumped += w.book->ask("ann", w.shot("ann"), w.now).empty(), w.run(i % 2 ? 1500 : 500);
    check(clumped == 4, "a slow line loses none: " + std::to_string(clumped));
    w.book->refill("ann", 200, 3, w.now);
    w.run(8000);
    int spam = 0;
    for (int i = 0; i < 200; ++i) spam += w.book->ask("ann", w.shot("ann"), w.now).empty(), w.run(50);
    check(spam <= 11, "a changed client fires no faster: " + std::to_string(spam) + " in 10 s");
    // An origin across the map is put right, and so is a direction.
    w.run(6000);
    a = w.shot("ann");
    a.at = {500, -20, 10}, a.heading = 180;
    check(w.book->ask("ann", a, w.now).empty(), "a wrong origin is no offence");
    const auto &l = w.last("sixm.hover.launch");
    check(std::hypot(number(l, "x"), number(l, "y")) < 4 && std::abs(number(l, "yaw")) < 1, "but it leaves from the bike, forwards");
    w.run(6000);
    a = w.shot("ann", 20);  // 500 m away and to the side
    check(w.book->ask("ann", a, w.now).empty() && integer(w.last("sixm.hover.launch"), "target") == 0, "out of reach: it goes straight");
    w.run(6000);
    w.things[0].path = still(1010, 0);
    check(w.book->ask("ann", w.shot("ann"), w.now) == "safe-zone", "not at a spawn");
    check(word(w.last("sixm.hover.refused"), "why") == "safe-zone", "and the game is told why");
    // Settings off.
    World off;
    off.set.rockets = false;
    off.add("ann", 10, still(0, 0), 0);
    off.open();
    check(off.book->ask("ann", off.shot("ann"), off.now) == "off", "rockets off");
}

static void wallsAndFlares() {
    World w;
    w.add("ann", 10, still(0, 0), 0);
    w.add("bob", 20, still(0, 200), 0);
    w.open();
    auto a = w.shot("ann", 20);
    w.book->ask("ann", a, w.now);
    w.run(800);
    Ask wall;
    wall.kind = Ask::wall, wall.serial = a.serial, wall.ageMs = 850, wall.at = {0, 100, 10};
    w.book->ask("ann", wall, w.now);
    w.run(3000);
    check(w.hurt.empty() && w.count("sixm.hover.end", "bob") == 1 && std::abs(number(w.last("sixm.hover.end"), "y") - 100) < .1, "a wall in between saves bob");
    // A wall behind the target, or somewhere the rocket is not, changes nothing.
    a = w.shot("ann", 20);
    w.book->ask("ann", a, w.now);
    wall.serial = a.serial, wall.ageMs = 300, wall.at = {900, 900, 10};
    w.book->ask("ann", wall, w.now);
    check(w.book->flying() == 1, "a wall elsewhere is ignored");
    w.run(1700);
    wall.ageMs = 1900, wall.at = {0, 215, 10};
    w.book->ask("ann", wall, w.now);
    w.run(1000);
    check(w.hurt.size() == 1, "a wall behind him does not save him");
    // Flares: the rocket goes for them, and no lock for a while.
    w.hurt.clear();
    w.things[1].path = [t0 = w.sec(w.now)](double t) { return Vec{0, 200 + 40 * std::max(0., t - t0), 10}; };
    a = w.shot("ann", 20);
    w.book->ask("ann", a, w.now);
    w.run(1000);
    Ask f;
    f.kind = Ask::flares, f.serial = 1, f.bike = 20;
    check(w.book->ask("bob", f, w.now).empty(), "flares");
    check(w.last("sixm.hover.flares").find("fooled")->as_array().size() == 1, "one rocket fooled");
    check(w.book->ask("bob", f, w.now) == "too-soon", "not twice at once");
    w.run(300);
    w.things[0].heading = 40;
    a = w.shot("ann", 20);
    w.book->ask("ann", a, w.now);
    check(integer(w.last("sixm.hover.launch"), "target") == 0, "no lock while they burn");
    w.run(6000);
    check(w.hurt.empty(), "bob gets away");
    // The shooter leaves.
    a = w.shot("ann", 20);
    w.book->ask("ann", a, w.now);
    w.run(200);
    w.book->forget("ann");
    check(w.book->flying() == 0 && w.hurt.empty(), "a rider who left has no rockets");
}

/// A target flying past at 50 m/s, shot at by riders with every kind of line. The server looks at the world that rider saw.
static void slowLines() {
    for (const std::uint32_t rtt : {20u, 100u, 200u, 400u}) {
        World w;
        w.add("ann", 10, still(0, 0), 0, rtt);
        const double t0 = w.sec(w.now);
        w.add("bob", 20, [t0](double t) { return Vec{-60 + 50 * (t - t0), 150, 10}; }, 90);
        w.open();
        // Straight shot, aimed on her screen: there bob is where he was rtt + 150 ms ago (as the server counts).
        const double see = std::min(rtt + 150, 450u) / 50 * 50 / 1000.;
        double lead = 150 / 115.;
        for (int i = 0; i < 8; ++i) lead = std::hypot(-60 + 50 * (lead - see), 150.) / 115;
        auto a = w.shot("ann");
        a.at = {0, 0, 10};
        a.heading = float(std::atan2(-60 + 50 * (lead - see), 150.) * 180 / 3.14159265);
        w.book->ask("ann", a, w.now);
        w.run(3000);
        check(w.hurt.size() == 1, "aimed true on a " + std::to_string(rtt) + " ms line: it hits");
    }
}

#ifdef SIXM_HOVER_CLIENT
/// Four screens on four lines (one of 200 ms, one losing 5% of what it is sent, resent a round trip later): one blast per
/// rocket on each, on the bike where that screen has it.
static void everyScreen() {
    World w;
    const double t0 = w.sec(w.now);
    w.set.cooldownS = .5, w.set.rocketCount = 100;
    w.add("ann", 10, [t0](double t) { return Vec{0, 25 * (t - t0), 40}; }, 0, 60);
    w.add("bob", 20, [t0](double t) { return Vec{20 * std::sin((t - t0) * .8), 120 + 30 * (t - t0), 45 + 5 * std::sin(t - t0)}; }, 0, 200);
    w.add("eve", 30, [t0](double t) { return Vec{60, 25 * (t - t0), 10}; }, 0, 200);
    w.add("joe", 40, [t0](double t) { return Vec{-60, 25 * (t - t0), 10}; }, 0, 100);
    w.open();
    struct Screen {
        std::uint32_t rtt; double loss;
        larp::RocketView view{};
        std::uint64_t free{};
        std::size_t read{};
        std::vector<std::pair<std::uint64_t, std::string>> line{};
        int booms{};
        double worst{};
    };
    std::map<std::string, Screen> screens{{"ann", {60, 0}}, {"bob", {200, 0}}, {"eve", {200, .05}}, {"joe", {100, .05}}};
    std::mt19937 rng(5);
    std::uniform_real_distribution<double> chance(0, 1);
    std::vector<std::pair<std::uint64_t, Ask>> up;  // from ann, 30 ms
    int shots = 0;
    const std::uint64_t start = w.now;
    for (int f = 0; f < 60 * 32; ++f) {
        const std::uint64_t t = start + std::uint64_t(f * 1000 / 60);
        if (t - start < 26000 && f % 60 == 0) {
            auto a = w.shot("ann", 20);
            a.pod = std::uint8_t(shots++ % 2);
            screens["ann"].view.fired(a.serial, 10, a.at, facing(0, 0), RocketRule::speed + 25, 20);
            up.emplace_back(t + 30, a);
        }
        if (t - start == 9000) {
            Ask fl;
            fl.kind = Ask::flares, fl.serial = 1, fl.bike = 20;
            w.book->ask("bob", fl, t);
        }
        while (w.now + 50 <= t) {
            w.now += 50;
            for (auto i = up.begin(); i != up.end();) if (i->first <= w.now) w.book->ask("ann", i->second, w.now), i = up.erase(i); else ++i;
            w.book->step(w.now);
        }
        for (auto &[who, s] : screens) {
            for (; s.read < w.said.size(); ++s.read) {
                const auto &m = w.said[s.read];
                if (m.to != who) continue;
                std::uint64_t arrives = m.at + s.rtt / 2;
                while (chance(rng) < s.loss) arrives += s.rtt;
                arrives = std::max(arrives, s.free);  // in order: what follows a lost one waits for it
                s.free = arrives;
                s.line.emplace_back(arrives, asJson(Value::map({{"t", Value(std::string("event"))}, {"name", Value(m.name)}, {"data", m.v}})));
            }
            const auto see = [&](std::uint64_t e) -> std::optional<larp::RocketView::Target> {  // that screen's bikes: its own now, others late
                const auto *th = w.thing(e);
                if (!th) return std::nullopt;
                const double ago = w.players[who].bike == e ? 0 : s.rtt / 2. + 150;
                const double sec = double(t) / 1000 - ago / 1000;
                return larp::RocketView::Target{th->path(sec), (th->path(sec) - th->path(sec - .05)) * 20};
            };
            while (!s.line.empty() && s.line.front().first <= t) {
                const auto n = client::hoverNoticeFromEvent(s.line.front().second);
                s.line.erase(s.line.begin());
                if (const auto *l = std::get_if<Launch>(&n)) {
                    const auto bike = see(l->bike);
                    const Vec pod = bike->at + Vec{0, RocketRule::podAhead, RocketRule::podUp};
                    s.view.launched(l->id, l->serial, who == "ann", l->bike, l->target, l->at, facing(l->heading, l->pitch), l->speed, &pod);
                } else if (const auto *d = std::get_if<Decoy>(&n)) {
                    for (const auto id : d->fooled) s.view.fooled(id, d->at);
                } else if (const auto *e = std::get_if<End>(&n)) s.view.ended(e->id, e->entity, e->at);
                else if (const auto *r = std::get_if<Refused>(&n)) s.view.refused(r->serial);
                else check(std::holds_alternative<Ammo>(n), "every notice is understood");
            }
            std::vector<larp::RocketView::Boom> booms;
            std::vector<larp::RocketView::Met> met;
            s.view.frame(1 / 60., see, [](const auto &, const Vec &, const Vec &) { return std::optional<Vec>{}; }, booms, met);
            s.booms += int(booms.size());
            for (const auto &b : booms)  // but for the ones the flares sent astray
                if (!(t - start > 8000 && t - start < 18200)) s.worst = std::max(s.worst, (b.at - see(20)->at).length());
        }
    }
    check(shots == 26 && int(w.book->fired) == 26, "26 shots, none refused");
    for (auto &[who, s] : screens) {
        check(s.booms == 26, who + " sees 26 blasts: " + std::to_string(s.booms));
        check(s.worst < 4.5, who + " sees them on the bike: " + num(s.worst) + " m off");
        check(s.view.list().empty(), who + " has no rocket left over");
    }
    check(int(w.hurt.size()) >= 18 && int(w.hurt.size()) < 26, "flares saved bob from some: " + std::to_string(w.hurt.size()) + " of 26 hit");
    std::cout << "screens: 26 rockets, 26 blasts on each of 4 screens; hits " << w.hurt.size() << "; furthest from the bike shown "
              << num(std::max({screens["ann"].worst, screens["bob"].worst, screens["eve"].worst, screens["joe"].worst})) << " m\n";
}
#endif

static void rings() {
    larp::HoverAsksV1 ring;
    larp::HoverRingReader<larp::HoverAsksV1> reader;
    ring.epoch = 5;
    ring.add({});
    int got = 0;
    reader.read(ring, [&](const auto &) { ++got; });
    check(!got, "nothing from before");
    for (int i = 0; i < 3; ++i) ring.add({});
    reader.read(ring, [&](const auto &) { ++got; });
    reader.read(ring, [&](const auto &) { ++got; });
    check(got == 3, "each once");
    for (int i = 0; i < 40; ++i) ring.add({});
    reader.read(ring, [&](const auto &) { ++got; });
    check(got == 3 + 16, "the newest when some were lost");
    ring.layout = 1;
    ring.add({});
    reader.read(ring, [&](const auto &) { ++got; });
    check(got == 19, "another build's layout is not read");
}

/// 32 bikes in one fight, 64 players near: every rider holds the trigger.
static void cost() {
    World w;
    const double t0 = w.sec(w.now);
    w.set.rocketCount = 200;
    for (int i = 0; i < 64; ++i) {
        const double a = i * .4, r = 60 + i;
        const auto path = [=](double t) { return Vec{r * std::cos(a + (t - t0) * .4), r * std::sin(a + (t - t0) * .4), i < 32 ? 40. + i : 10.}; };
        w.add("p" + std::to_string(i), 100 + i, path, 0, 80, i < 32);
    }
    w.open();
    using clock = std::chrono::steady_clock;
    double spent = 0, worst = 0;
    std::size_t bytes = 0, most = 0;
    int ticks = 0;
    for (; ticks < 400; ++ticks) {
        w.now += 50;
        for (int i = 0; i < 32; ++i) {
            if ((ticks + i) % 20 == 0) {
                const auto &t = w.things[std::size_t(i)];
                const Vec v = w.going(t);
                w.things[std::size_t(i)].heading = std::atan2(v.x, v.y) * 180 / 3.14159265;
                auto a = w.shot("p" + std::to_string(i), 100 + std::uint64_t((i + 1) % 32));
                const auto s = clock::now();
                w.book->ask("p" + std::to_string(i), a, w.now);
                spent += std::chrono::duration<double, std::milli>(clock::now() - s).count();
            }
        }
        const auto s = clock::now();
        w.book->step(w.now);
        const double ms = std::chrono::duration<double, std::milli>(clock::now() - s).count();
        spent += ms, worst = std::max(worst, ms);
        most = std::max(most, w.book->flying());
        for (const auto &m : w.said) if (m.to == "p40") bytes += asJson(m.v).size() + 60;
        w.said.clear();
        w.events.clear(), w.hurt.clear();
    }
    check(w.book->fired > 550, "they all fire: " + std::to_string(w.book->fired));
    const double seconds = ticks * .05, kbit = double(bytes) * 8 / 1000 / seconds;
    std::cout << "rockets: 32 riders firing every second, 64 players: " << w.book->fired << " rockets in " << seconds << " s, at most " << most
              << " in the air; server " << num(spent / ticks) << " ms a tick on average, " << num(worst) << " ms worst; each player is sent " << num(kbit) << " kbit/s\n";
    check(spent / ticks < 5, "cheap enough for a 50 ms tick: " + num(spent / ticks));
    check(kbit < 200, "small enough: " + num(kbit));
}

/// The Skyhook's sounds as a file to listen to: blades out, blades in, a rocket leaving, its blast, flares (--wav <file>).
static int listen(const char *file) {
    const Pose me{0, 0, 0, 0};
    voice::HoverAudio small;
    voice::RocketAudio rockets;
    std::vector<float> all;
    for (int part = 0; part < 5; ++part) {
        using Kind = voice::HoverAudio::Kind;
        if (part == 2 || part == 3) rockets.play(voice::RocketAudio::heard(part == 3, part == 3 ? 40 : 1, 2, 0, me, 1));
        else small.play(voice::HoverAudio::heard(part == 0 ? Kind::bladesOut : part == 1 ? Kind::bladesIn : Kind::flares, 0, 2, 0, me, 1));
        std::vector<float> out(voice::sampleRate * 2 * (part < 2 ? 1 : 3));
        for (std::size_t at = 0; at + 960 <= out.size(); at += 960) small.render(&out[at], 480), rockets.render(&out[at], 480);
        all.insert(all.end(), out.begin(), out.end());
    }
    std::vector<std::int16_t> pcm;
    for (const float v : all) pcm.push_back(std::int16_t(std::clamp(v * 2.5f, -1.f, 1.f) * 32767));
    std::ofstream f(file, std::ios::binary);
    const auto put = [&](std::uint32_t v, int n) { f.write(reinterpret_cast<const char *>(&v), n); };
    const auto bytes = std::uint32_t(pcm.size() * 2);
    f << "RIFF", put(36 + bytes, 4), f << "WAVEfmt ", put(16, 4), put(1, 2), put(2, 2), put(voice::sampleRate, 4), put(voice::sampleRate * 4, 4), put(4, 2), put(16, 2);
    f << "data", put(bytes, 4), f.write(reinterpret_cast<const char *>(pcm.data()), bytes);
    return f ? 0 : 1;
}

int main(int argc, char **argv) {
    if (argc == 3 && std::string(argv[1]) == "--wav") return listen(argv[2]);
    const std::vector<std::pair<const char *, void (*)()>> tests{{"flying", flying}, {"lock", lock}, {"words", words}, {"sounds", sounds}, {"configured", configured}, {"hitting", hitting}, {"the street", theStreet}, {"how often they hit", rates},
                                                                 {"rules", rules}, {"walls and flares", wallsAndFlares}, {"slow lines", slowLines},
#ifdef SIXM_HOVER_CLIENT
                                                                 {"every screen", everyScreen},
#endif
                                                                 {"rings", rings}, {"cost", cost}};
    int bad = 0;
    for (const auto &[name, test] : tests) try {
            test();
            std::cout << "ok " << name << '\n';
        } catch (const std::exception &e) {
            ++bad;
            std::cout << "FAILED " << name << ": " << e.what() << '\n';
        }
    return bad ? 1 : 0;
}
