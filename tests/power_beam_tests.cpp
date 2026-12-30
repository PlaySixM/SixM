// Heat vision's rules (shared/power_beam.hpp): the aim on the wire, the energy, what a viewer draws, what the beam meets;
// and the server's (server/power_beam.hpp): whom it hits, how hard, for how long.
#include "protocol/codec.hpp"
#include "server/power_beam.hpp"
#include <cstdio>
#include <memory>
#include <string>

using namespace sixm;
using namespace sixm::power;
static int failures = 0;
static void check(bool ok, const std::string &what) {
    if (!ok) ++failures, std::printf("FAIL %s\n", what.c_str());
}
static bool near(float a, float b, float by) { return std::abs(a - b) <= by; }

static void aim() {
    for (float yaw : {0.f, 90.f, 359.99f, -45.f, 720.5f})
        check(near(std::remainder(PowerAim::of(yaw, 0, 10).yawDeg() - yaw, 360.f), 0, .01f), "a heading of " + std::to_string(yaw) + " survives the wire");
    const auto a = PowerAim::of(10, -95, 400);
    check(a.valid() && near(a.pitchDeg(), -89, .01f) && a.reachM() == 60.f, "pitch and reach are kept within their limits");
    check(PowerAim::of(NAN, 0, 1) == PowerAim{} && PowerAim::of(0, 0, NAN).reachM() == 60.f, "no number is no aim, and no wall is the full range");
    PowerAim bad;
    bad.reachCm = 6001;
    check(!bad.valid(), "a longer beam than the range is not valid");
}
static void energy() {
    BeamEnergy e;
    std::uint64_t t = 1000;
    check(e.step(t, true), "a full one starts at once");
    const auto begin = t;
    while (e.step(t += 16, true)) {}
    check(near(float(t - begin), 3000, 40), "and lasts three seconds: " + std::to_string(t - begin));
    const auto empty = t;
    while (!e.step(t += 16, true)) {}
    check(near(float(t - empty), 1000, 40), "held on, it comes back after a pause, not at once: " + std::to_string(t - empty));
    for (int i = 0; i < 400; ++i) (void)e.step(t += 16, false);
    check(e.share() == 1.f, "and fills up while it is off");
    BeamEnergy gap;
    (void)gap.step(1000, true);
    check(!gap.step(9000, true), "a report that comes late does not stretch it");
}
static void view() {
    BeamView v;
    v.step(PowerAim::of(350, 10, 60), .016f);
    check(near(std::remainder(v.yaw() - 350, 360.f), 0, .1f) && near(v.pitch(), 10, .1f), "the first aim counts at once");
    float furthest = 0;
    for (int i = 0; i < 40; ++i) v.step(PowerAim::of(10, 10, 60), .016f), furthest = std::max(furthest, std::abs(std::remainder(v.yaw(), 360.f)));
    check(furthest < 11 && near(v.yaw(), 10, .5f), "it turns the short way round, through north");
}
static void meets() {
    const Vec eyes{0, 0, 1.7f}, north = along(0, 0);
    const BeamBody man{1, BodyKind::person, 0, 20, 1}, aside{2, BodyKind::person, 1.5f, 20, 1}, behind{3, BodyKind::person, 0, -5, 1}, car{4, BodyKind::car, 1.2f, 30, .8f};
    const auto hit = beamMeets(eyes, north, beamRangeM, man);
    check(hit && near(*hit, 20, .3f), "a person straight ahead is met");
    check(!beamMeets(eyes, north, beamRangeM, aside), "one a step and a half to the side is not");
    check(beamMeets(eyes, north, beamRangeM, aside, 1.2f).has_value(), "unless the shooter saw them there");
    check(!beamMeets(eyes, north, beamRangeM, aside, 50.f) == false && !beamMeets(eyes, north, beamRangeM, {5, BodyKind::person, 4, 20, 1}, 50.f), "that allowance has an end");
    check(!beamMeets(eyes, north, beamRangeM, behind), "nobody behind");
    check(!beamMeets(eyes, north, 15, man), "a wall in between ends it");
    check(beamMeets(eyes, north, beamRangeM, car).has_value(), "a car is wider");
    check(!beamMeets(eyes, along(0, 30), beamRangeM, man), "over somebody's head misses");
}
static void wire() {
    for (const Kind kind : {Kind::intent, Kind::enter, Kind::pose}) {
        Message m{kind};
        m.session = 7, m.entity = 9, m.generation = 1, m.grant = 1, m.sequence = 1, m.tick = 5;
        const auto plain = encode(m);
        m.hasPowerAim = true;
        m.powerAim = PowerAim::of(-90, 12.5f, 33.3f);
        const auto bytes = encode(m);
        check(bytes.size() == plain.size() + 3 + powerAimBytes, "tag 24 costs 9 bytes");
        const auto back = decode(bytes);
        check(back.hasPowerAim && back.powerAim == m.powerAim && !decode(plain).hasPowerAim, "an aim survives the wire");
        const auto refused = [](auto &&f) {
            try { f(); } catch (const ProtocolError &) { return true; }
            return false;
        };
        auto twice = bytes;
        twice.insert(twice.end(), bytes.end() - 9, bytes.end());
        check(refused([&] { (void)decode(twice); }), "two aims are refused");
        auto far = bytes;
        far[far.size() - 1] = far[far.size() - 2] = static_cast<Bytes::value_type>(0xFF);
        check(refused([&] { (void)decode(far); }), "a beam longer than the range is refused");
    }
    Message lost{Kind::leaveScope};
    lost.session = 7, lost.entity = 9, lost.generation = 1, lost.grant = 1, lost.sequence = 1, lost.tick = 5, lost.hasPowerAim = true;
    try { (void)encode(lost); check(false, "only intent, enter and pose carry an aim"); } catch (const ProtocolError &) {}
}

// ---- the server --------------------------------------------------------------------------------------------------------
struct Place {
    struct P { powers::Actor at; bool knows{true}, shielded{}; };
    std::map<std::string, P> players;
    std::map<std::uint64_t, powers::Target> things;
    struct Said { std::string to; powers::Value v; };
    std::vector<Said> said;
    std::vector<powers::Value> events;
    std::map<std::string, int> hurt;
    powers::Heat settings{};
    float safeWithin{};
    std::unique_ptr<powers::BeamBook> book;
    std::uint64_t now{100000};

    void open() {
        powers::MoveHooks h;
        h.actor = [this](const std::string &s) -> std::optional<powers::Actor> { return players.count(s) ? std::optional(players[s].at) : std::nullopt; };
        h.knows = [this](const std::string &s) { return players.count(s) && players[s].knows; };
        h.around = [this](const std::string &instance, float x, float y, float z, float r) {
            std::vector<powers::Target> out;
            for (const auto &[s, p] : players)
                if (p.at.instance == instance && p.at.onFoot && std::hypot(p.at.x - x, p.at.y - y, p.at.z - z) <= r)
                    out.push_back({p.at.entity, BodyKind::player, p.at.x, p.at.y, p.at.z, 0, 0, 0, s});
            for (const auto &[e, t] : things)
                if (std::hypot(t.x - x, t.y - y, t.z - z) <= r) out.push_back(t);
            return out;
        };
        h.take = [this](const std::string &s, std::uint64_t e, std::uint32_t) { return things[e].owner = s, true; };
        h.strike = [this](const std::string &, const std::string &v, int d) { return !players[v].shielded && (hurt[v] += d, true); };
        h.audience = [this](const std::string &, float, float, float) {
            std::vector<std::string> out;
            for (const auto &[s, p] : players) if (p.knows) out.push_back(s);
            return out;
        };
        h.notice = [this](const std::string &s, const char *, powers::Value v) { said.push_back({s, std::move(v)}); };
        h.landed = [this](powers::Value v) { events.push_back(std::move(v)); };
        book = std::make_unique<powers::BeamBook>(settings, std::move(h), [this](const std::string &, float x, float y, float) { return std::hypot(x, y) < safeWithin; });
    }
    void add(const std::string &s, std::uint64_t e, float x, float y) { players[s] = {{e, "", x, y, 0, 0, 0, true, 0}}; }
    /// The beam of "ann" for this long, 60 ticks a second; how long it was allowed to be on.
    std::uint64_t shine(std::uint32_t ms, PowerAim aim = PowerAim::of(0, -2, 60), std::uint64_t aimMs = 30) {
        std::uint64_t on = 0;
        for (const auto end = now + ms; now < end; now += 16) {
            const bool lit = book->lit("ann");
            on += lit ? 16 : 0;
            (void)book->step("ann", lit, aim, aimMs, now);
        }
        return on;
    }
    void rest(std::uint32_t ms) { for (const auto end = now + ms; now < end; now += 16) (void)book->step("ann", false, {}, 0, now); }
};
static void serverHits() {
    Place p;
    p.open();
    p.add("ann", 1, 0, 0), p.add("bob", 2, 0, 20), p.add("carl", 3, 0, 30);
    p.shine(200);
    check(p.hurt.empty(), "while the eyes glow nothing is hit");
    p.shine(1050);
    check(p.hurt["bob"] >= 9 && p.hurt["bob"] <= 14, "a second costs about twelve: " + std::to_string(p.hurt["bob"]));
    check(!p.hurt.count("carl"), "the first one stops the beam");
    check(p.said.empty(), "a player's health is the server's: no game is told to do anything");
    check(p.events.size() <= 2 && !p.events.empty() && p.events[0].find("victim")->as_string() == "bob", "a resource hears of it once a second, not of every blow");

    p.rest(8000), p.hurt.clear();
    p.players["bob"].shielded = true;
    p.shine(1000);
    check(p.hurt.empty(), "one who may not be hit shields the one behind too");
    p.players["bob"].shielded = false;
    p.rest(8000);
    p.shine(1000, PowerAim::of(0, -2, 10));
    check(p.hurt.empty(), "a wall in between ends it");
    p.rest(8000);
    p.shine(1000, PowerAim::of(0, -2, 60), 900);
    check(p.hurt.empty(), "an aim from long ago hits nothing");
    p.rest(8000);
    p.players["ann"].at.onFoot = false;
    p.shine(1000);
    check(p.hurt.empty(), "nothing from inside a car");
    p.players["ann"].at.onFoot = true;
    p.rest(8000);
    p.safeWithin = 10;
    p.shine(1000);
    check(p.hurt.empty(), "nothing out of a safe zone");
}
static void serverTime() {
    Place p;
    p.open();
    p.add("ann", 1, 0, 0);
    const auto on = p.shine(3400);
    check(on >= 3390, "a slow line does not cut the beam short: " + std::to_string(on));
    const auto more = p.shine(20000);
    check(more < 20000 * .5, "but nobody shines without end: " + std::to_string(more) + " ms of 20000");
    p.rest(8000);
    check(!p.book->step("ann", false, {}, 0, p.now), "and full again it is forgotten");
    powers::Heat off;
    off.on = false;
    p.settings = off;
    p.open();
    check(!p.book->lit("ann"), "off is off");
}
static void serverThings() {
    Place p;
    p.open();
    p.add("ann", 1, 0, 0), p.add("bob", 2, 50, 0);
    p.things[70] = {70, BodyKind::person, 0, 15, 0, 0, 0, 0, "bob"};
    p.shine(1250);
    int damage = 0;
    for (const auto &s : p.said) {
        check(s.to == "bob", "only the game that runs the person is told");
        const auto &h = s.v.find("hits")->as_array().at(0);
        check(h.find("by")->as_number() == 2 && s.v.find("move")->as_number() == int(Move::beam) && h.find("ms")->as_number() == 0, "it hurts, it does not throw");
        damage += int(h.find("damage")->as_number());
    }
    check(damage >= 32 && damage <= 48, "a second costs a person about forty: " + std::to_string(damage));
    p.things[70].owner = "old", p.said.clear(), p.rest(8000), p.shine(600);
    check(!p.said.empty() && p.said[0].to == "ann", "a person whose game knows no powers is taken over");

    p.things.clear(), p.said.clear(), p.rest(8000);
    p.things[80] = {80, BodyKind::car, 0, 20, 0, 0, 0, 0, "bob"};
    p.shine(1400);
    check(p.said.empty(), "a car takes a second and a half");
    p.shine(1500);
    check(p.said.size() == 2, "then it burns, for everybody, once: " + std::to_string(p.said.size()));
    p.rest(8000), p.shine(3000);
    check(p.said.size() == 2, "and not again at once");
    p.settings.cars = false, p.said.clear(), p.open(), p.shine(3000);
    check(p.said.empty(), "[powers.heat_vision] cars = false");
}
int main() {
    aim(), energy(), view(), meets(), wire(), serverHits(), serverTime(), serverThings();
    std::printf(failures ? "%d FAILED\n" : "POWER BEAM TESTS PASSED\n", failures);
    return failures ? 1 : 0;
}
