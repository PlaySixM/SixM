// Powers without a game or a server: the wire (tag 23), what the server shows and allows (server/power_track.hpp,
// server/powers.hpp), when a viewer shows it (client/replicas.cpp), the shared flying pose (shared/power_state.hpp), the
// flyer's own movement (adapters/larp/power_flight.hpp) and the records between client and game module.
#include "adapters/larp/body_lean.hpp"
#include "adapters/larp/hero_skeleton.hpp"
#include "adapters/larp/key_taps.hpp"
#include "adapters/larp/power_beam_view.hpp"
#include "adapters/larp/power_flight.hpp"
#include "adapters/larp/power_gate.hpp"
#include "adapters/larp/power_records.hpp"
#include "adapters/mock/marker.hpp"
#include "client/replicas.hpp"
#include "protocol/codec.hpp"
#include "server/powers.hpp"
#include "shared/hero_input.hpp"
#include "server/world.hpp"
#ifdef SIXM_POWERS_CLIENT
#include "client/powers_link.hpp"
#endif
#include <iostream>
#include <stdexcept>

using namespace sixm;
using powers::Value;

static void check(bool ok, const std::string &what) {
    if (!ok) throw std::runtime_error(what);
}
static bool near(float a, float b, float by) { return std::abs(a - b) <= by; }
static PowerState flying(std::uint16_t serial, std::uint32_t age = 0) { return {PowerState::flying, 0, serial, age}; }

// ---- wire -------------------------------------------------------------------------------------------------------------
static Message record(Kind kind) {
    Message m{kind};
    m.session = 7;
    m.entity = 9;
    m.generation = 1;
    m.grant = 1;
    m.sequence = 1;
    m.tick = 5;
    return m;
}
static void wire() {
    for (const Kind kind : {Kind::intent, Kind::enter, Kind::pose}) {
        Message m = record(kind);
        const auto plain = encode(m);
        m.hasPowerState = true;
        m.powerState = {PowerState::flying | PowerState::shield, 2, 65535, 123456};
        const auto bytes = encode(m);
        check(bytes.size() == plain.size() + 3 + powerStateBytes, "tag 23 costs 11 bytes");
        const auto back = decode(bytes);
        check(back.hasPowerState && back.powerState == m.powerState && back.powerState.elapsedMs == 123456, "a power state survives the wire");
        check(!decode(plain).hasPowerState, "no tag, no state");
    }
    const auto refused = [](auto &&f) {
        try { f(); } catch (const ProtocolError &) { return true; }
        return false;
    };
    Message m = record(Kind::intent);
    m.hasPowerState = true;
    m.powerState.active = 64;
    check(refused([&] { (void)encode(m); }), "an unknown power bit is not sent");
    m.powerState = flying(1);
    auto bytes = encode(m);
    const std::size_t at = bytes.size() - 3 - powerStateBytes;
    check(std::uint8_t(bytes[at]) == powerStateTag, "the tag is where the test expects it");
    auto bad = bytes;
    bad[at + 3] = static_cast<Bytes::value_type>(128);
    check(refused([&] { (void)decode(bad); }), "an unknown power bit is refused");
    auto twice = bytes;
    twice.insert(twice.end(), bytes.begin() + std::ptrdiff_t(at), bytes.end());
    check(refused([&] { (void)decode(twice); }), "two power states are refused");
    Message lost = record(Kind::leaveScope);
    lost.hasPowerState = true;
    check(refused([&] { (void)encode(lost); }), "only intent, enter and pose carry it");
}

// ---- the server's shown state -----------------------------------------------------------------------------------------
static void track() {
    using namespace powers;
    Track t;
    check(accept(t, flying(1), 0, 1, 1000) == Verdict::refused && !t.seen && t.refused == 1, "without the grant nothing is shown");
    check(accept(t, flying(1), PowerState::flying, 2, 1100) == Verdict::accepted && t.shown.active == PowerState::flying && t.shown.look == 2,
          "granted: shown, with the server's look");
    PowerState cheat = flying(1);
    cheat.look = 3;
    check(accept(t, cheat, PowerState::flying, 2, 1200) == Verdict::refreshed && t.shown.look == 2 && t.changedMs == 1100, "the client cannot choose the look");
    Sent sent;
    check(due(t, true, sent, 1200), "a late joiner gets it with the enter");
    check(forward(t, 1700).elapsedMs == 500, "its age grows on the server");
    sent = {forward(t, 2200), 2200};
    check(!due(t, false, sent, 2300) && due(t, false, sent, 3200), "after the change window once a second");
    check(enforce(t, 0, 3300) && t.shown.plain() && t.changedMs == 3300 && due(t, false, sent, 3300), "death or a car ends it at once, and viewers hear it");
    check(!enforce(t, 0, 3400), "once");
    check(accept(t, flying(1), 0, 2, 3500) == Verdict::refused && t.shown.plain(), "the client's late claim does not bring it back");
    check(!due(t, true, {}, 9000), "an enter without a power carries nothing");

    Track s;
    accept(s, flying(1), PowerState::flying, 0, 1000);
    check(forward(s, 1000 + staleMs + 1).plain(), "a client that went silent is not left flying");
    const auto before = forward(s, 1000 + staleMs);
    check(!before.plain() && due(s, false, {before, 1000 + staleMs}, 1001 + staleMs), "and viewers are told");

    Track f;
    for (std::uint16_t i = 1; i <= maxChangesPerSecond; ++i) accept(f, flying(i), PowerState::flying, 0, 1000 + i);
    check(accept(f, flying(99), PowerState::flying, 0, 1050) == Verdict::limited && f.shown.serial == maxChangesPerSecond, "ten changes a second");
    check(accept(f, {0, 0, 100, 0}, PowerState::flying, 0, 1060) == Verdict::accepted && f.shown.plain(), "but an end is never held back");

    Marker m;
    const auto still = m.presentationVersion({});
    m.power.changedMs = 5;
    check(m.presentationVersion({}) != still, "a change is sent now, not with the once-a-second refresh of a still player");
}

// ---- grants -----------------------------------------------------------------------------------------------------------
struct World1 {
    std::map<std::string, std::string> characters{{"1", "a"}, {"2", "b"}};
    std::set<std::string> dead;
    std::map<std::string, std::uint32_t> resources{{"hero", 1}, {"other", 1}};
    struct Sent { std::string session, name; Value data; };
    std::vector<Sent> sent;
    std::vector<Value> changed;
    powers::Book book;
    explicit World1(powers::Settings s) : book(std::move(s), hooks()) {}
    powers::Hooks hooks() {
        powers::Hooks h;
        h.character = [this](const std::string &s) { const auto it = characters.find(s); return it == characters.end() ? std::string() : it->second; };
        h.alive = [this](const std::string &s) { return !dead.count(s); };
        h.running = [this](const std::string &r) { const auto it = resources.find(r); return it == resources.end() ? 0u : it->second; };
        h.notice = [this](const std::string &s, const char *n, Value v) { sent.push_back({s, n, std::move(v)}); };
        h.changed = [this](Value v) { changed.push_back(std::move(v)); };
        return h;
    }
};
static powers::Settings on(std::uint8_t everyone = 0) {
    powers::Settings s;
    s.enabled = true;
    s.everyone.powers = everyone;
    return s;
}
static void grants() {
    using namespace powers;
    {
        World1 w(Settings{});
        w.book.setClient("1", true);
        w.book.update(1000);
        check(!w.book.client("1") && !w.book.grant("hero", "1", {flight}, 1000) && w.sent.empty() && !w.book.allowed("1") && w.book.topSpeed("1", 1000) == 0,
              "off (the default): nobody has anything and nothing is sent");
    }
    World1 w(on());
    check(!w.book.grant("hero", "1", {flight}, 1000), "an older client gets no power");
    w.book.setClient("1", true);
    check(w.book.grant("hero", "1", {flight, 1, 40, 15}, 1000) && w.sent.size() == 1 && w.sent[0].name == "sixm.powers.grant" &&
              w.sent[0].data.find("powers")->as_int() == flight && w.sent[0].data.find("rev")->as_int() == 1,
          "granted and told");
    check(w.book.grant("hero", "1", {flight, 1, 40, 15}, 1100) && w.sent.size() == 1, "the same again is not sent");
    check(w.book.allowed("1") == PowerState::flying && near(float(w.book.topSpeed("1", 1100)), 55, .1f), "it may fly, with room above its speed");
    w.dead.insert("1");
    check(!w.book.allowed("1"), "not while dead");
    w.dead.clear();
    check(w.book.grant("other", "1", {jump, 0, 40, 30}, 1200) && w.book.effective("1").powers == (flight | jump), "two resources add up");
    check(w.book.revoke("other", "1", flight, 1300) == false && w.book.effective("1").powers == (flight | jump), "nobody takes what another gave");
    check(w.book.revoke("hero", "1", 0, 2000) && w.book.effective("1").powers == jump, "revoked");
    const double jumpOnly = topMps(w.book.effective("1"));
    check(w.book.topSpeed("1", 2000 + graceMs - 1) >= 55 && w.book.topSpeed("1", 2000 + graceMs) == jumpOnly, "records on the way still fit for 3 s");
    w.resources["other"] = 2;
    w.book.update(9000);
    check(!w.book.effective("1").powers && w.sent.back().data.find("powers")->as_int() == 0, "a restarted resource starts without grants");
    w.book.grant("hero", "1", {flight}, 9100);
    w.characters["1"] = "c";
    w.book.update(9500);
    check(!w.book.effective("1").powers, "another character starts without");
    w.book.grant("hero", "1", {flight}, 9600);
    w.book.setClient("1", false);
    check(!w.book.allowed("1") && !w.book.client("1"), "gone with the connection");

    World1 all(on(flight | jump));
    all.characters.erase("1");
    all.book.setClient("1", true);
    all.book.update(1000);
    check(all.sent.empty() && !all.book.allowed("1"), "everyone: not before the player is in the world");
    all.characters["1"] = "a";
    all.book.update(1250);
    check(all.sent.size() == 1 && all.book.allowed("1") == (PowerState::flying | PowerState::superJump), "then without any script");
    all.book.showed("1", 0, PowerState::flying);
    check(all.changed.size() == 1 && all.changed[0].find("power")->as_string() == "flight" && all.changed[0].find("active")->as_bool(), "powers.changed");

    std::string error;
    const auto list = [](std::initializer_list<const char *> words) { Value::Array a; for (const auto *n : words) a.emplace_back(std::string(n)); return Value(std::move(a)); };
    const auto g = parse(Value::map({{"session", Value("1")}, {"powers", list({"flight", "jump"})}, {"look", Value("storm")}, {"flight_mps", Value(60)}}), on(), error);
    check(g && g->powers == (flight | jump) && g->look == 3 && g->flightMps == 60 && g->jumpM == 15, "a grant's table");
    for (const auto &[bad, why] : std::vector<std::pair<Value, std::string>>{
             {Value::map({{"session", Value("1")}}), "powers is a list"},
             {Value::map({{"powers", list({"fly"})}}), "powers is a list"},
             {Value::map({{"powers", list({"flight"})}, {"flight_mps", Value(500)}}), "flight_mps is 5-80"},
             {Value::map({{"powers", list({"flight"})}, {"look", Value("gold")}}), "look is"},
             {Value::map({{"powers", list({"flight"})}, {"speed", Value(5)}}), "unknown field"}}) {
        error.clear();
        check(!parse(bad, on(), error) && error.rfind(why, 0) == 0, "refused with a reason: " + why + " (" + error + ")");
    }
    error.clear();
    const auto s = parseSettings(Value::map({{"enabled", Value(true)}, {"everyone", list({"jump"})}, {"jump_m", Value(25)}}), error);
    check(s && s->enabled && s->everyone.powers == jump && s->everyone.jumpM == 25, "[powers]");
    check(!parseSettings(Value::map({{"enable", Value(true)}}), error), "a misspelt key stops the server instead of doing nothing");
}

// ---- the viewer's timing -----------------------------------------------------------------------------------------------
struct Recorder final : MarkerAdapter {
    struct Call { PowerState s; bool rebase; };
    std::vector<Call> calls;
    void presentPower(Handle, const PowerState &s, bool rebase) override { calls.push_back({s, rebase}); }
};
static void viewer() {
    Recorder a;
    a.start();
    Replicas r(a, 7);
    Message m = record(Kind::enter);
    m.tick = 100;
    m.hasPowerState = true;
    m.powerState = flying(4, 9000);
    r.apply(m);
    check(a.calls.size() == 1 && a.calls[0].rebase && a.calls[0].s.elapsedMs == 9000, "joining mid-flight: the flyer flies at once");
    m.kind = Kind::pose;
    m.tick = 110;
    m.powerState = {0, 0, 5, 0};
    r.apply(m);
    r.render(105, 1000);
    check(a.calls.size() == 1, "the landing is not shown before the body is drawn there");
    r.render(110, 1050);
    check(a.calls.size() == 2 && a.calls[1].s.plain() && !a.calls[1].rebase, "but at that moment");
    for (Id i = 0; i < 100; ++i) {
        m.tick = 120 + i;
        m.powerState = flying(std::uint16_t(10 + i));
        r.apply(m);
    }
    r.render(300, 2000);
    check(r.visible().at(9).pendingPowers.empty() && a.calls.back().s.serial == 109 && a.calls.size() <= 2 + 16, "a burst after a stall ends on the newest state");
    a.loseWorld();
    a.loadWorld();
    r.render(300, 2050);
    check(a.calls.back().rebase && a.calls.back().s.serial == 109, "a replica made again flies on");
    m.kind = Kind::leaveScope;
    m.hasPowerState = false;
    m.tick = 400;
    r.apply(m);
    check(r.visible().empty(), "gone with the player");
}

// ---- the flying pose --------------------------------------------------------------------------------------------------
static void pose() {
    using power::flightTarget;
    check(near(flightTarget(0, 0, 0, 30, 0).pitch, 0, .1f), "hovering: upright");
    const auto ahead = flightTarget(0, 40, 0, 0, 0);
    check(near(ahead.pitch, -80, 1) && near(ahead.roll, 0, .1f), "cruising: lying forward");
    const auto east = flightTarget(40, 0, 0, 90, 0);
    check(near(east.pitch, ahead.pitch, .5f), "heading 90 is +X: the same pose in every direction");
    check(flightTarget(0, 30, 30, 0, 0).pitch > -40 && flightTarget(0, 30, -30, 0, 0).pitch < -120, "nose up climbing, down diving");
    check(flightTarget(0, 40, 0, 0, 60).roll > 15 && flightTarget(0, 40, 0, 0, -60).roll < -15, "it banks into the turn");
    check(near(flightTarget(0, -20, 0, 0, 0).pitch, 12, .1f), "backing off: upright, leaning back");
    const float slow = flightTarget(0, 12, 0, 0, 0).pitch, middle = flightTarget(0, 25, 0, 0, 0).pitch;
    check(slow < -10 && slow > -25 && middle < -35 && middle > -60 && flightTarget(0, 45, 0, 0, 0).pitch < -80, "it leans further the faster it is, flat from 45 m/s");
    check(flightTarget(0, 40, 0, 0, 0, -40).pitch > ahead.pitch + 20, "braking brings the chest up");
    check(flightTarget(0, 60, 0, 0, 80).roll > flightTarget(0, 20, 0, 0, 80).roll + 15, "the same turn banks more when it is faster");
    check(flightTarget(NAN, 0, 0, 0, 0).pitch == 0, "a bad reading does no harm");
    // The flyer at 120 frames a second and a viewer at 25 end up in the same pose at the same time.
    power::FlightPose a, b;
    float worst = 0;
    a.step(0, 0, 0, 0, 0), b.step(0, 0, 0, 0, 0);
    for (int i = 1; i <= 600; ++i) {
        const float t = float(i) / 120.f, v = std::min(t * 20.f, 40.f), h = t > 2 ? (t - 2) * 40.f : 0.f, r = h * .0174533f;
        a.step(v * std::sin(r), v * std::cos(r), 0, h, 1 / 120.f);
        if (i % 5 == 0) {
            const auto p = b.step(v * std::sin(r), v * std::cos(r), 0, h, 5 / 120.f);
            worst = std::max({worst, std::abs(p.pitch - a.now().pitch), std::abs(p.roll - a.now().roll)});
        }
    }
    check(worst < 8, "flyer and viewer differ by " + std::to_string(worst) + " degrees");
    using power::Arms;
    power::FlightPose arms;
    const auto fly = [&](float v, float seconds) { for (float t = 0; t < seconds; t += .02f) arms.step(0, v, 0, 0, .02f); return arms.arms(); };
    check(fly(0, 1) == Arms::hover && fly(20, 1) == Arms::cruise && fly(26, 1) == Arms::cruise && fly(40, 1) == Arms::fast, "arms: wide, along the body, ahead");
    check(fly(26, 1) == Arms::fast && fly(20, 1) == Arms::cruise && fly(0, 2) == Arms::hover, "and back, without flickering in between");
    check(fly(-20, 2) == Arms::hover, "backing off stays upright");
    power::FlightPose late;
    check(near(late.step(0, 40, 0, 0, .016f).pitch, -80, 1), "a late joiner sees it lying at once");
}

// ---- the flyer's own movement -----------------------------------------------------------------------------------------
using larp::FlightInput;
using larp::PowerPilot;
using larp::ProbeHit;
using larp::Vec3f;
/// Flat ground at z 0 and, when `wallY` > 0, a wall across the way.
struct Place {
    float wallY{};
    bool normals{true};
    std::optional<ProbeHit> operator()(Vec3f a, Vec3f b) const {
        const float d = std::hypot(b.x - a.x, b.y - a.y, b.z - a.z);
        std::optional<ProbeHit> best;
        const auto plane = [&](float from, float to, float at, Vec3f n) {
            if (from == to) return;
            const float t = (at - from) / (to - from);
            if (t < 0 || t > 1 || (from < at) == (n.x + n.y + n.z > 0)) return;
            if (!best || t * d < best->distance) best = ProbeHit{t * d, normals ? n : Vec3f{}};
        };
        plane(a.z, b.z, 0, {0, 0, 1});
        if (wallY > 0) plane(a.y, b.y, wallY, {0, -1, 0});
        return best;
    }
};
static void jumpPose() {
    using larp::JumpPose;
    using Do = JumpPose::Do;
    const auto up = [](int t) { return 25.f * (1.f - float(t) / 1130.f); };  // up 25 m/s, down again after 2260 ms
    {
        JumpPose p;
        check(p.step(0, 25, .016f) == Do::dive, "the body stretches as it leaves the ground");
        int stood = 0;
        float least = 0, before = p.pitch(), jolt = 0;
        for (int t = 16; t < 2260; t += 16) {
            const auto what = p.step(std::uint64_t(t), up(t), .016f);
            if (what == Do::stand) check(!stood, "once"), stood = t;
            else check(what == Do::nothing, "and nothing else happens to it");
            least = std::min(least, p.pitch()), jolt = std::max(jolt, std::abs(p.pitch() - before)), before = p.pitch();
        }
        check(near(least, -JumpPose::leanDeg, .01f) && jolt < 3 && stood > 1900 && stood < 2050 && std::abs(p.pitch()) < .1f, "it leans going up, turns evenly, and is on its feet before the ground");
    }
    {
        JumpPose rising, falling;
        check(rising.step(700, up(700), .016f) == Do::dive && falling.step(1500, up(1500), .016f) == Do::stand, "seen first in mid-air: stretched going up, on its feet coming down");
    }
}
static void bodyCamera() {
    larp::BodyCamera c;
    const larp::Vec3f body{10, 20, 1}, eye{10, 16, 2.2f};  // four metres behind, looking north
    check(c.begin(body, eye, 0, 0), "a camera behind the body is taken over");
    larp::Vec3f at = c.at(body, 0, 0, .016f);
    check(near(at.x, eye.x, .01f) && near(at.y, eye.y, .01f) && near(at.z, eye.z, .01f), "from exactly where it stood");
    float z = 1, worst = 0;
    for (int i = 0; i < 60; ++i) z += 25 * .016f, at = c.at({10, 20, z}, 0, 0, .016f), worst = std::max(worst, z + 1.2f - at.z);
    check(worst < 1.2f, "at 25 m/s upwards it is at most " + std::to_string(worst) + " m behind");
    for (int i = 0; i < 60; ++i) at = c.at({10, 20, z}, 1.5707963f, 0, .016f);  // turned a quarter left: it looks west, so it stands east
    check(near(at.x, 14, .05f) && near(at.y, 20, .05f), "the player goes on turning it round the body");
    larp::BodyCamera first;
    check(!first.begin(body, {10, 20.1f, 1.7f}, 0, 0) && !first.begin(body, {10, 60, 1}, 0, 0), "a first-person or a far view stays the game's");
}
static void run(PowerPilot &p, const FlightInput &in, float seconds, Place place = {}, float top = 40) {
    for (float t = 0; t < seconds && p.mode != PowerPilot::Mode::off; t += .016f) p.step(.016f, in, top, place);
}
static void pilot() {
    for (const float asked : {5.f, 15.f, 40.f}) {
        PowerPilot p;
        p.jump({0, 0, PowerPilot::rootM}, {}, 0, asked);
        float top = 0;
        for (int i = 0; i < 1000 && p.mode != PowerPilot::Mode::off; ++i) p.step(.016f, {}, 0, Place{}), top = std::max(top, p.at.z - PowerPilot::rootM);
        check(near(top, asked, asked * .06f), "a jump of " + std::to_string(asked) + " m went " + std::to_string(top));
        check(p.grounded && near(p.at.z, PowerPilot::rootM, .02f) && p.velocity.z == 0, "and ends standing on the ground");
    }
    // At every frame rate and speed it stands on the ground afterwards: not in it, not above it.
    float off = 0;
    for (const float dt : {.1f, .05f, .033f, .016f, .007f})
        for (float height = 2; height <= 60; height += 1.7f) {
            PowerPilot p;
            p.jump({0, 0, PowerPilot::rootM}, {0, 3, 0}, 0, height);
            for (int i = 0; i < 4000 && p.mode != PowerPilot::Mode::off; ++i) p.step(dt, {}, 0, Place{});
            check(p.grounded, "it lands");
            off = std::max(off, std::abs(p.at.z - PowerPilot::rootM));
        }
    check(off < .02f, "a landing ends " + std::to_string(off) + " m off the ground");
    {
        PowerPilot slow, fast;  // the same jump at 20 and at 120 frames a second
        slow.jump({0, 0, PowerPilot::rootM}, {0, 5, 0}, 0, 15), fast.jump({0, 0, PowerPilot::rootM}, {0, 5, 0}, 0, 15);
        float a = 0, b = 0;
        for (int i = 0; i < 200; ++i) slow.step(.05f, {}, 0, Place{}), a = std::max(a, slow.at.z);
        for (int i = 0; i < 1200; ++i) fast.step(.00833f, {}, 0, Place{}), b = std::max(b, fast.at.z);
        check(near(a, b, 1.f), "the frame rate does not change a jump much: " + std::to_string(a) + " and " + std::to_string(b));
    }
    {
        PowerPilot d;  // a dive for a slam: straight down and fast, to the ground; space calls it off
        d.fly({0, 0, 60}, {}, 0);
        run(d, {}, 1);
        const float from = d.at.z;
        d.diving = true;
        float fastest = 0;
        for (int i = 0; i < 600 && d.mode == PowerPilot::Mode::flight; ++i) d.step(.016f, {}, 45, Place{}), fastest = std::max(fastest, d.impact);
        check(d.grounded && near(d.at.z, PowerPilot::rootM, .05f) && fastest > 30 && std::hypot(d.at.x, d.at.y) < 1, "a dive from " + std::to_string(from) + " m ends on the ground at " + std::to_string(fastest) + " m/s");
        PowerPilot u;
        u.fly({0, 0, 200}, {}, 0);
        u.diving = true;
        run(u, {}, 1);
        FlightInput up;
        up.up = 1;
        run(u, up, 2);
        check(!u.diving && u.mode == PowerPilot::Mode::flight && u.velocity.z > 0, "up ends the dive");
    }
    PowerPilot p;
    p.fly({0, 0, PowerPilot::rootM}, {}, 0);
    run(p, {}, 2);
    check(p.mode == PowerPilot::Mode::flight && p.at.z > 2.5f && std::hypot(p.velocity.x, p.velocity.y, p.velocity.z) < .2f, "take-off, then it hovers");
    FlightInput in;
    in.forward = 1;
    in.boost = true;
    run(p, in, 4);
    check(near(p.velocity.y, 40, 1) && near(p.heading, 0, .05f), "boost: the granted speed, never more");
    in.camYaw = 1.5708f;
    run(p, in, 3);
    check(near(p.velocity.x, -40, 1) && near(p.heading, 1.5708f, .1f), "it follows the camera (yaw to the left)");
    run(p, {}, 2);
    check(std::hypot(p.velocity.x, p.velocity.y, p.velocity.z) < .2f, "letting go stops it");
    in = {};
    in.up = 1;
    const float z = p.at.z;
    run(p, in, 1);
    check(p.at.z > z + 6, "up");
    p.landing = true;
    run(p, {}, 20);
    check(p.mode == PowerPilot::Mode::off && p.grounded && near(p.at.z, PowerPilot::rootM, .02f), "land: down to the ground");

    for (const bool normals : {true, false}) {
        PowerPilot w;
        w.fly({0, 0, 20}, {}, 0);
        FlightInput into;
        into.forward = 1, into.boost = true, into.camYaw = -.3f;
        for (int i = 0; i < 600; ++i) {
            w.step(.05f, into, 80, Place{50, normals});
            check(w.at.y <= 50 - .3f && w.at.z >= PowerPilot::rootM - .02f, "80 m/s at 20 frames a second does not go through a wall or the ground: " + std::to_string(w.at.y) + " " + std::to_string(w.at.z) + (normals ? "" : ", no normals"));
        }
        if (normals) check(w.at.x > 20 && w.at.y <= 50 - .5f, "it slides along the wall, at a distance");
        into.camYaw = 3.1416f;  // and away again
        for (int i = 0; i < 40; ++i) w.step(.05f, into, 80, Place{50, normals});
        check(w.at.y < 0, "the wall does not hold it");
    }
    PowerPilot low;
    low.fly({0, 0, 10}, {}, 0);
    FlightInput dive;
    dive.forward = 1, dive.camPitch = -.6f, dive.boost = true;
    run(low, dive, 3);
    check(low.mode == PowerPilot::Mode::flight && near(low.at.z, PowerPilot::rootM, .7f), "a fast low pass skims the ground, it does not land");
    PowerPilot bad;
    bad.fly({0, 0, 10}, {}, 0);
    bad.step(NAN, {}, 40, Place{});
    check(bad.at.z == 10, "a bad frame time moves nothing");

    larp::DoubleTap tap;
    const auto press = [&](std::uint64_t at, std::uint64_t held) { const bool hit = tap.step(true, at); tap.step(false, at + held); return hit; };
    check(!press(1000, 80) && press(1250, 80), "two taps");
    check(!press(5000, 80) && !press(5600, 80), "too slow");
    check(!press(9000, 600) && !press(9700, 80), "a held key is no tap");
    check(!press(12000, 60) && press(12200, 60) && !press(12400, 60), "three taps are one double tap");
    press(20000, 60);
    tap.clear(true);
    check(!tap.step(true, 20200) && !tap.step(false, 20300) && !tap.step(true, 20400), "keys typed elsewhere do not count");
}

// ---- how it feels, and what the movements are told ---------------------------------------------------------------------
/// How flying feels, in numbers: at 65 m/s, the default.
static void feel() {
    const auto speed = [](const PowerPilot &p) { return std::hypot(p.velocity.x, p.velocity.y, p.velocity.z); };
    FlightInput w;
    w.forward = 1;
    // From the ground: a crouch, then it shoots up. In the air already: at once.
    PowerPilot p;
    p.fly({0, 0, PowerPilot::rootM}, {0, 5, 0}, 0, true);
    run(p, {}, .1f, {}, 65);
    check(p.mode == PowerPilot::Mode::flight && p.windingUp() && near(p.at.z, PowerPilot::rootM, .01f), "the feet are down during the wind-up");
    run(p, {}, .15f, {}, 65);
    check(!p.windingUp() && p.velocity.z > 10, "then it is thrown up at " + std::to_string(p.velocity.z));
    run(p, {}, 3, {}, 65);
    check(p.at.z > 4 && p.at.z < 14, "and hovers at " + std::to_string(p.at.z));
    {
        PowerPilot air;
        air.fly({0, 0, 30}, {0, 0, -5}, 0);
        air.step(.016f, {}, 65, Place{});
        check(!air.windingUp() && air.at.z > 30, "from a fall there is nothing to crouch on");
    }
    {
        PowerPilot leap;  // a super jump crouches too, and goes as high as without
        leap.jump({0, 0, PowerPilot::rootM}, {0, 5, 0}, 0, 15, true);
        run(leap, {}, .1f, {}, 65);
        check(leap.windingUp() && near(leap.at.z, PowerPilot::rootM, .01f) && leap.at.y > .3f, "a running jump keeps its run while it crouches");
        float top = 0;
        for (int i = 0; i < 1000 && leap.mode != PowerPilot::Mode::off; ++i) leap.step(.016f, {}, 65, Place{}), top = std::max(top, leap.at.z - PowerPilot::rootM);
        check(leap.grounded && near(top, 15, .9f), "then it goes " + std::to_string(top) + " m high");
    }
    // Hovering is never quite still, and never goes anywhere.
    {
        const Vec3f from = p.at;
        float most = 0, moved = 0;
        for (int i = 0; i < 1800; ++i) p.step(.016f, {}, 65, Place{}), most = std::max(most, std::hypot(p.at.x - from.x, p.at.y - from.y, p.at.z - from.z)), moved = std::max(moved, speed(p));
        check(most > .05f && most < .6f && moved > .05f && moved < .3f, "half a minute of hovering stays within " + std::to_string(most) + " m");
    }
    // It gets going with weight, and boost is a different thing altogether.
    const auto after = [&](bool boost, float seconds) {
        PowerPilot q;
        q.fly({0, 0, 60}, {}, 0);
        run(q, {}, 2, {}, 65);
        FlightInput in = w;
        in.boost = boost;
        run(q, in, seconds, {}, 65);
        return q;
    };
    check(speed(after(false, .1f)) < 4 && speed(after(false, .5f)) > 9 && near(speed(after(false, 3)), 26, 1), "cruise: two fifths of the speed, not at once");
    const float early = speed(after(true, .5f)), full = speed(after(true, 3));
    check(early > speed(after(false, .5f)) * 1.6f && near(full, 65, 1), "boost: a kick (" + std::to_string(early) + " m/s after half a second), then " + std::to_string(full));
    // Letting go it runs on; pulling back stops it sooner.
    const auto stop = [&](bool boost, float back) {
        PowerPilot q = after(boost, 4);
        FlightInput in;
        in.forward = back;
        const float y = q.at.y;
        float t = 0;
        while (q.velocity.y > 2 && t < 10) q.step(.016f, in, 65, Place{}), t += .016f;
        return std::pair{t, q.at.y - y};
    };
    const auto glides = stop(true, 0), brakes = stop(true, -1), cruise = stop(false, 0);
    check(glides.first > 1 && glides.first < 2.5f && glides.second > 20 && glides.second < 60, "out of a boost it runs on for " + std::to_string(glides.first) + " s and " + std::to_string(glides.second) + " m");
    check(brakes.first < glides.first * .8f && cruise.first < glides.first, "pulling back stops it in " + std::to_string(brakes.first) + " s");
    // A turn is flown: slower at speed, and it goes on round in an arc.
    const auto quarter = [&](bool boost) {
        PowerPilot q = after(boost, 4);
        FlightInput in = w;
        in.boost = boost, in.camYaw = 1.5708f;
        float t = 0;
        while (std::atan2(-q.velocity.x, q.velocity.y) < 1.4f && t < 10) q.step(.016f, in, 65, Place{}), t += .016f;
        return std::pair{t, speed(q)};
    };
    const auto wide = quarter(true), tight = quarter(false);
    check(wide.first > .6f && wide.first < 2 && tight.first < wide.first, "a quarter turn takes " + std::to_string(tight.first) + " s in cruise and " + std::to_string(wide.first) + " s in a boost");
    check(wide.second > 35, "and keeps its momentum: " + std::to_string(wide.second) + " m/s");
    std::cout << "boost " << early << " m/s after 0.5 s; runs on " << glides.first << " s " << glides.second << " m, braking " << brakes.first << " s, out of cruise " << cruise.first << " s "
              << cruise.second << " m; quarter turn " << tight.first << " s, boosting " << wide.first << " s at " << wide.second << " m/s\n";
    // Down to the ground: fast from up there, slow at the end.
    {
        PowerPilot q;
        q.fly({0, 0, 60}, {}, 0);
        run(q, {}, 2, {}, 65);
        q.landing = true;
        float fastest = 0, t = 0;
        while (q.mode == PowerPilot::Mode::flight && t < 20) q.step(.016f, {}, 65, Place{}), t += .016f, fastest = std::max(fastest, -q.velocity.z);
        check(q.grounded && fastest > 12 && q.impact < 6 && t < 8, "a landing from 60 m takes " + std::to_string(t) + " s and touches down at " + std::to_string(q.impact) + " m/s");
    }
    // The frame rate changes none of it.
    float worst = 0;
    const auto path = [&](float dt) {
        PowerPilot q;
        q.fly({0, 0, 50}, {}, 0);
        FlightInput in = w;
        in.boost = true;
        const auto go = [&](float seconds) { for (int i = 0, n = int(seconds / dt + .5f); i < n; ++i) q.step(dt, in, 65, Place{}); };
        go(2), in.camYaw = 1.f, go(2), in = {}, go(1);
        return q.at;
    };
    const Vec3f a = path(1 / 120.f), b = path(1 / 30.f);
    worst = std::hypot(a.x - b.x, a.y - b.y, a.z - b.z);
    check(worst < 12, "30 and 120 frames a second end " + std::to_string(worst) + " m apart after 5 s and 200 m");
}
static void speedView() {
    larp::SpeedView v;
    const auto run_ = [&](float speed, bool boost, float turn, float seconds, float dt = .016f) { larp::SpeedView::View o; for (float t = 0; t < seconds; t += dt) o = v.step(speed, boost, turn, dt); return o; };
    auto o = run_(0, false, 0, 1);
    check(near(o.back, 0, .01f) && near(o.wide, 0, .01f) && near(o.shakeYaw, 0, .001f), "hovering, the picture is the game's");
    o = run_(32, false, 0, 2);
    const float back = o.back, wide = o.wide;
    check(back > .5f && wide > 2, "faster: further back and wider");
    o = v.step(33, true, 0, .016f);
    check(o.wide - wide < 1, "a boost does not cut");
    float shake = 0;
    for (int i = 0; i < 20; ++i) o = v.step(40, true, 0, .016f), shake = std::max(shake, std::abs(o.shakeYaw));
    check(shake > .1f && shake < 1.2f, "it jolts a little: " + std::to_string(shake) + " degrees");
    o = run_(65, true, .8f, 2);
    check(o.back > back + 1 && o.wide > wide + 8 && o.back < 4 && o.wide < 24 && o.roll > 1 && o.roll <= larp::SpeedView::leanDeg, "and at the top it is widest, leaning into the turn");
    o = run_(0, false, 0, 4);
    check(near(o.back, 0, .05f) && near(o.wide, 0, .1f) && near(o.roll, 0, .05f), "and back");
    v.land(3);
    float soft = 0, hard = 0;
    for (int i = 0; i < 40; ++i) soft = std::max(soft, v.step(0, false, 0, .016f).dip);
    v.land(20);
    for (int i = 0; i < 40; ++i) hard = std::max(hard, v.step(0, false, 0, .016f).dip);
    check(soft > .02f && soft < .15f && hard > soft * 2 && hard < .5f, "a landing sinks " + std::to_string(soft) + " m, a hard one " + std::to_string(hard));
    check(near(run_(0, false, 0, 1).dip, 0, .01f), "and comes up again");
    // The game's camera must turn under ours, or steering would be dead.
    larp::LookCheck ok, stuck, still;
    bool bad = false, found = false;
    for (int i = 0; i < 200; ++i) bad = ok.stuck(.3f, float(i) * .01f, 0, .016f) || bad, bad = still.stuck(0, 1, 0, .016f) || bad, found = stuck.stuck(.3f, 1, 0, .016f) || found;
    check(!bad && found, "a camera that does not follow the hand is noticed, a still hand is not");
}
/// What a body does, from what every game has of it.
// The pose engine and the way without it, in one flight: who leans the body, and that nobody sees the change.
static void bones() {
    using larp::hero_pose::Fade;
    constexpr float dt = 1.f / 60.f, rad = .0174532925f;
    // The lean read out of a pose is the one the ped would be turned by: x and then y, as order 2 has it at heading 0.
    for (const float pitch : {0.f, -19.f, -85.f, -150.f, 25.f})
        for (const float roll : {0.f, 30.f, -55.f}) {
            hero::Pose p;
            p.root = hero::Quat{std::sin(pitch * rad / 2), 0, 0, std::cos(pitch * rad / 2)} * hero::Quat{0, std::sin(roll * rad / 2), 0, std::cos(roll * rad / 2)};
            p.rootWeight = 1;
            const auto a = larp::leanOf(p);
            check(near(a.pitch, pitch, .1f) && near(a.roll, roll, .1f), "the lean of a pose: " + std::to_string(pitch) + " " + std::to_string(roll) + " read as " + std::to_string(a.pitch) + " " + std::to_string(a.roll));
            p.rootWeight = 0;
            check(larp::leanOf(p).pitch == 0, "a pose that does not have the body leans nothing");
        }
    hero::Pose bad;
    bad.root.x = NAN, bad.rootWeight = 1;
    check(larp::leanOf(bad).pitch == 0, "no numbers, no lean");

    struct Run { float extra{}, apart{}, pedMost{}, pedAtFull{}; bool dive{}, diveAtFull{}; };
    // 12 seconds: up, hover, faster and faster, a turn, braking. `has(t)`: the engine poses it then. `cut`: it goes in one frame.
    const auto fly = [&](auto has, bool cut) {
        Run r;
        power::MotionTracker t;
        hero::Animator a;
        larp::BodyLean lean;
        Fade fade;
        power::Attitude was{}, wasPose{}, wasClips{};
        float heading = 0;
        for (int i = 0; i < 720; ++i) {
            const float s = float(i) * dt, v = s < 2 ? 0.f : s < 9 ? std::min(60.f, (s - 2) * 14.f) : std::max(0.f, 60.f - (s - 9) * 45.f);
            heading += s > 6 && s < 7.5f ? 70.f * dt : 0.f;
            power::MotionTracker::In in;
            in.flying = true, in.serial = 1, in.sinceS = s, in.headingDeg = heading;
            in.vx = std::sin(heading * rad) * v, in.vy = std::cos(heading * rad) * v, in.vz = s > .15f && s < .6f ? 12.f : 0.f;
            t.step(in, dt);
            const auto pose = larp::leanOf(a.step(power::heroInput(t.now()), dt));
            // place(), with the share of the frame before; then the engine; then lean() in the same frame.
            auto ped = lean.step(fade.value(), pose, t.pose().now(), dt);
            if (cut && !has(s)) fade.cut();
            else fade.step(has(s), dt * 1000);
            if (fade.value() != lean.taken()) ped = lean.step(fade.value(), pose, t.pose().now(), 0);
            const float seenPitch = ped.pitch + pose.pitch * fade.value(), seenRoll = ped.roll + pose.roll * fade.value();
            check(near(seenPitch, lean.seen().pitch, .01f) && near(seenRoll, lean.seen().roll, .01f), "bones and ped together are what is seen");
            const auto clip = t.pose().now();
            // Beyond what the faster of the two ways moves in this frame by itself.
            const float own = std::max({std::abs(pose.pitch - wasPose.pitch), std::abs(pose.roll - wasPose.roll), std::abs(clip.pitch - wasClips.pitch), std::abs(clip.roll - wasClips.roll)});
            if (i) r.extra = std::max(r.extra, std::max(std::abs(seenPitch - was.pitch), std::abs(seenRoll - was.roll)) - own);
            r.apart = std::max({r.apart, std::abs(pose.pitch - clip.pitch), std::abs(pose.roll - clip.roll)});  // how differently the two ways lean
            was.pitch = seenPitch, was.roll = seenRoll, wasPose = pose, wasClips = clip;
            const bool dive = lean.clips() && t.pose().arms() != power::Arms::hover;
            r.dive = r.dive || dive, r.pedMost = std::max(r.pedMost, std::abs(ped.pitch));
            if (fade.value() >= 1.f && has(s - 1.2f)) r.diveAtFull = r.diveAtFull || dive, r.pedAtFull = std::max({r.pedAtFull, std::abs(ped.pitch), std::abs(ped.roll)});
        }
        return r;
    };
    const auto clips = fly([](float) { return false; }, false), posed = fly([](float) { return true; }, false);
    check(clips.dive && clips.pedMost > 75 && clips.pedAtFull == 0, "without the engine: today's way, lying by the ped's own rotation and the sky dive");
    check(!posed.dive && posed.pedMost < 1 && posed.pedAtFull == 0, "with it the ped stays upright and there is no sky dive: the lean counts once");
    float worst = 0;
    for (const float at : {2.6f, 4.f, 5.5f, 6.8f, 9.4f})
        for (const bool cut : {false, true}) {
            const auto lost = fly([at](float s) { return s < at; }, cut), won = fly([at](float s) { return s >= at; }, cut), both = fly([at](float s) { return s < at || s > at + 1.f; }, cut);
            const std::string where = " at " + std::to_string(at) + (cut ? " at once" : "");
            check(lost.dive && lost.pedMost > 10, "the engine fails in flight and today's way takes over" + where);
            check(!won.diveAtFull && !both.diveAtFull && won.pedAtFull == 0 && both.pedAtFull == 0, "when the bones have the body again the ped is upright" + where);
            for (const auto &r : {lost, won, both}) {
                worst = std::max(worst, r.extra);
                check(r.extra < r.apart * (1.5f * dt / .18f) + .3f, "no jump in between" + where + ": " + std::to_string(r.extra) + " degrees in a frame");
            }
        }
    std::cout << "a change of ways adds at most " << worst << " degrees a frame to the lean\n";
}
static void motion() {
    using power::Phase;
    using In = power::MotionTracker::In;
    // A flight as its owner's game makes it; a viewer sees it 25 times a second and a little late, a late joiner from the middle on.
    PowerPilot p;
    p.fly({0, 0, PowerPilot::rootM}, {}, 0, true);
    power::MotionTracker own, other, late;
    std::vector<std::pair<Phase, float>> mine, theirs;
    std::vector<In> sent;
    const float dt = 1 / 100.f;
    float worstLying = 0, bank = 0;
    FlightInput in;
    for (int i = 0; i < 1600 && p.mode != PowerPilot::Mode::off; ++i) {
        const float t = float(i) * dt;
        in = {};
        if (t > 2 && t < 8) in.forward = 1, in.boost = t > 4, in.camYaw = t > 6 ? 1.2f : 0;
        if (t > 11) p.landing = true;
        p.step(dt, in, 65, Place{});
        In s;
        s.flying = p.mode == PowerPilot::Mode::flight, s.sinceS = t, s.serial = 4, s.vx = p.velocity.x, s.vy = p.velocity.y, s.vz = p.velocity.z, s.headingDeg = -p.heading * 57.29578f;
        sent.push_back(s);
        const auto &m = own.step(s, dt);
        if (mine.empty() || mine.back().first != m.phase) mine.emplace_back(m.phase, t);
        if (t > 6 && t < 8) bank = std::min(bank, m.bank);
        if (i % 4 == 0 && i >= 10) {
            In v = sent[std::size_t(i) - 10];
            v.sinceS = t;  // the state's age runs ahead of the picture
            const auto &o = other.step(v, 4 * dt);
            if (theirs.empty() || theirs.back().first != o.phase) theirs.emplace_back(o.phase, t);
            if (i >= 500) {
                const auto &l = late.step(v, 4 * dt);
                if (i == 500) check(l.phase == Phase::boost || l.phase == Phase::fast, "who comes later sees it fly, not take off");
                if (i > 700) worstLying = std::max(worstLying, std::abs(l.lying - o.lying));
            }
        }
    }
    std::string list;
    for (const auto &[ph, t] : mine) list += std::string(power::nameOf(ph)) + "@" + std::to_string(t).substr(0, 5) + " ";
    std::string seen;
    for (const auto &[ph, t] : theirs) seen += std::string(power::nameOf(ph)) + "@" + std::to_string(t).substr(0, 5) + " ";
    const auto has = [](const auto &l, std::initializer_list<Phase> want) {
        auto it = l.begin();
        for (const Phase w : want) {
            it = std::find_if(it, l.end(), [&](const auto &e) { return e.first == w; });
            if (it == l.end()) return false;
        }
        return true;
    };
    const auto order = {Phase::windUp, Phase::launch, Phase::hover, Phase::glide, Phase::boost, Phase::brake, Phase::hover, Phase::descend};
    std::cout << "flyer:  " << list << "\nviewer: " << seen << "\n";
    check(has(mine, order), "the flyer's phases: " + list);
    check(has(theirs, order), "a viewer's phases: " + seen);
    check(mine.size() <= 16 && theirs.size() <= 16, "without flickering: " + list + "| " + seen);
    check(near(mine[1].second, power::windUpS, .03f), "the launch comes after the wind-up: " + list);
    check(worstLying < .05f, "a late joiner sees the same body");
    check(bank < -.2f, "a left turn banks to the left");
    const auto &end = own.now();
    check(end.phase == Phase::land && end.impact > .5f && end.impact < 6, "it lands with its impact: " + std::to_string(end.impact));
    In stand;
    for (int i = 0; i < 60; ++i) own.step(stand, dt);
    check(own.now().phase == Phase::none && own.idle(), "and the beat is over after half a second");
    // Super jump.
    power::MotionTracker j;
    In up;
    up.jumping = true, up.vz = 15;
    check(j.step(up, dt).phase == Phase::jumpRise, "up");
    up.vz = -15;
    check(j.step(up, dt).phase == Phase::jumpFall, "down");
    check(j.step(stand, dt).phase == Phase::jumpLand && near(j.now().impact, 15, .1f), "and it lands as hard as it fell");
    power::MotionTracker j2;
    up.vz = 0, up.sinceS = .05f;
    check(j2.step(up, dt).phase == Phase::windUp && power::heroInput(j2.now()).act == hero::Act::launch, "a super jump crouches first");
    up.vz = 20, up.sinceS = .2f;
    check(j2.step(up, dt).phase == Phase::jumpRise && power::heroInput(j2.now()).jumping, "then jumps");
    // The strength moves.
    power::MotionTracker s;
    s.step(stand, dt);
    s.act(power::Act::lift, .1f, .7f);
    s.hold(power::Held::car, {1, 2.4f, .8f}, 2.1f);
    for (int i = 0; i < 30; ++i) s.step(stand, dt);
    check(s.now().act == power::Act::lift && near(s.now().actS, .4f, .02f) && s.now().held == power::Held::car, "a lift, from when it began");
    for (int i = 0; i < 100; ++i) s.step(stand, dt);
    check(s.now().act == power::Act::hold && !s.idle() && s.now().heldHalf.y > 2, "then it holds");
    const auto id = s.now().actId;
    s.act(power::Act::hurl, 0, 0);
    check(s.now().actId != id && s.now().actOn == power::Held::car && power::heroInput(s.now()).held == hero::Held::car, "the arms swing with it");
    s.letGo();
    check(s.now().act == power::Act::hurl && s.now().held == power::Held::nothing && power::heroInput(s.now()).held == hero::Held::car, "and follow through when it has gone");
    for (float t = 0; t < .95f; t += dt) s.step(stand, dt);
    check(s.now().act == power::Act::hurl, "to the end of the swing, .95 s after the thing has left");
    for (float t = 0; t < .1f; t += dt) s.step(stand, dt);
    check(s.idle(), "and done");
    s.hold(power::Held::person, {}, 1.5f), s.letGo();
    check(s.idle(), "an end nobody told of leaves nothing behind");
    s.act(power::Act::pose, 0, 0);
    for (int i = 0; i < 1000; ++i) s.step(stand, dt);
    check(s.now().act == power::Act::pose, "the hero pose stays while it stands");
    In walks;
    walks.vy = 2;
    s.step(walks, dt);
    check(s.idle(), "and ends with a step");
    // What the movements make of it: the crouch comes before the flight, and what is held lies on the palms.
    {
        power::MotionTracker t;
        hero::Animator a;
        In up2;
        up2.flying = true, up2.serial = 7;
        bool crouched = false, tookOff = false;
        for (int i = 0; i < 60; ++i) {
            up2.sinceS = float(i) * dt, up2.vz = up2.sinceS < power::windUpS ? 0.f : 19.f;
            const auto in2 = power::heroInput(t.step(up2, dt));
            a.step(in2, dt);
            if (up2.sinceS < power::windUpS - dt) crouched = crouched || (in2.act == hero::Act::launch && in2.onGround && !in2.flying && a.over() == hero::Move::launch);
            else if (up2.sinceS > power::windUpS + 2 * dt) check(in2.flying && in2.act == hero::Act::none, "in the air the crouch is over"), tookOff = tookOff || a.base() == hero::Move::takeoff;
        }
        check(crouched && tookOff, "a crouch, then the take-off");
        power::MotionTracker l;
        hero::Animator b2;
        l.act(power::Act::lift, 0, .7f), l.hold(power::Held::car, {1, 2.4f, .75f}, 2.1f);
        for (int i = 0; i < 200; ++i) b2.step(power::heroInput(l.step(stand, dt)), dt);
        In off = stand;  // a take-off with it: it stays on the palms, no crouch takes them away
        off.flying = true, off.serial = 1;
        for (int i = 0; i < 90; ++i) {
            off.sinceS = float(i) * dt, off.vz = off.sinceS < power::windUpS ? 0.f : 15.f;
            const auto was = b2.hands();
            b2.step(power::heroInput(l.step(off, dt)), dt);
            const auto is = b2.hands();
            check(std::hypot(is.x - was.x, is.y - was.y, is.z - was.z) < .05f && is.z > .8f, "a car held at the take-off does not jump");
        }
        const auto palms = b2.hands();
        const auto middle = power::heldOver(palms, .75f, 2.1f, 1);
        std::cout << "palms under a held car: " << palms.x << " " << palms.y << " " << palms.z << " over the body's origin\n";
        check(palms.z > .8f && palms.z < 1.5f && near(middle.z - .75f, palms.z, .001f) && std::abs(palms.y) < .5f, "the car's underside lies on the palms, over the head");
        check(near(power::heldOver({0, 0, NAN}, .75f, 2.1f, 1).z, 2.1f, .001f) && near(power::heldOver({0, 0, -.5f}, .75f, 2.1f, 1).z, 2.1f, .001f), "hands that are nowhere: over the head as before");
        check(power::liftShare(.15f, .7f) == 0 && power::liftShare(.7f, .7f) == 1 && power::liftShare(.45f, .7f) > .4f, "it leaves the ground when the hands have it");
    }
    // The beam, from the heading.
    In b;
    b.beam = true, b.headingDeg = 350, b.aimYawDeg = 10, b.aimPitchDeg = -10;
    check(near(s.step(b, dt).aimYaw, -.349f, .01f) && near(s.now().aimPitch, -.1745f, .01f), "the beam goes 20 degrees to the right of the nose");
    In nan;
    nan.flying = true, nan.vx = NAN, nan.headingDeg = INFINITY, nan.sinceS = NAN;
    const auto &n = s.step(nan, NAN);
    check(std::isfinite(n.speed + n.pitch + n.bank + n.turnRate + n.phaseS + n.sinceS), "bad readings do no harm");
}
// ---- the keys, between two frames ------------------------------------------------------------------------------------
/// The sampler looks every 4 ms, the game's script every `frameMs`. How many double taps a player's two taps make.
static int doubleTaps(std::uint64_t first, std::uint64_t held, std::uint64_t gap, std::uint64_t frameMs, std::uint64_t *late = nullptr) {
    larp_input::PowerKeys keys;
    larp::DoubleTap tap;
    keys.wanted = true;
    int twice = 0;
    std::uint64_t nextFrame = 1000;
    for (std::uint64_t now = 1000; now < 4000; now += 4) {
        const auto on = [&](std::uint64_t at) { return now >= at && now < at + held; };
        keys.sample([&](int vk) { return vk == 0x20 && (on(first) || on(first + gap)); }, now);
        if (now < nextFrame) continue;
        nextFrame = now + frameMs;
        keys.key[larp_input::PowerKeys::space].read([&](const larp_input::KeyTrace::Event &e) {
            twice += tap.step(e.down, e.at);
            if (e.down && tap.late() && late) *late = tap.late();
        });
    }
    return twice;
}
static void keyPresses() {
    for (const std::uint64_t frame : {16, 33, 50, 200})
        for (std::uint64_t phase = 0; phase < 33; phase += 3)
            for (const std::uint64_t held : {12, 30, 70, 200})
                check(doubleTaps(1500 + phase, held, 260, frame) == 1, "two taps are a double tap at any frame rate, however short");
    std::uint64_t late = 0;
    check(doubleTaps(1500, 70, 460, 33, &late) == 0 && late >= 380 && late <= 400, "too slow, and it says by how much");
    check(doubleTaps(1500, 300, 340, 33) == 0, "a held key is no tap");

    larp_input::PowerKeys keys;
    const auto look = [&](bool x, std::uint64_t now) { keys.sample([&](int vk) { return vk == 'X' && x; }, now); };
    auto &slam = keys.key[larp_input::PowerKeys::slam];
    look(true, 100);
    check(!slam.pressed(101), "not sampled while no power is granted");
    keys.wanted = true;
    look(true, 104);
    check(!slam.pressed(105), "a key held since before is no press");
    look(false, 108), look(true, 112), look(false, 116);
    check(slam.pressed(133) && !slam.pressed(133), "a press between two frames counts, once");
    look(true, 200), look(false, 204);
    check(!slam.pressed(200 + larp_input::KeyTrace::staleMs + 4), "one that nobody read for a second does not");
    for (std::uint64_t t = 2000; t < 2400; t += 4) look((t / 4) % 2, t);
    int n = 0;
    slam.read([&](const auto &) { ++n; });
    check(n == 32, "a full ring keeps the newest");
}

// ---- heat vision's look ----------------------------------------------------------------------------------------------
static void beamView() {
    using larp::Vec3f;
    constexpr float deg = .01745329f;
    const auto near3 = [](Vec3f a, Vec3f b, float by) { return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z) < by; };
    const auto up = larp::axesOf({10, 20, 30}, 0, 0, 0);
    check(near3(up.up, {0, 0, 1}, .001f) && near3(up.forward, {0, 1, 0}, .001f), "upright, looking north");
    check(near3(larp::axesOf({}, 0, 0, 90 * deg).forward, {-1, 0, 0}, .001f), "turned to the west, counter-clockwise");
    const auto flat = larp::axesOf({10, 20, 30}, -90 * deg, 0, 0);
    check(near3(flat.up, {0, 1, 0}, .001f) && near3(flat.forward, {0, 0, -1}, .001f), "flying face down: the head is ahead");
    for (const auto &b : {up, flat, larp::axesOf({10, 20, 30}, 20 * deg, 30 * deg, 200 * deg)}) {
        // What the game gave on 2026-12-24: the body's own place instead of the head's.
        const auto wrong = larp::eyesOf(b, Vec3f{10, 20, 30.06f}), none = larp::eyesOf(b, std::nullopt);
        const Vec3f head{10 + b.up.x * .6f, 20 + b.up.y * .6f, 30 + b.up.z * .6f};
        check(near3(wrong, none, .001f), "the body's own place is not a head");
        check(near3(none, {10 + b.up.x * .65f, 20 + b.up.y * .65f, 30 + b.up.z * .65f}, .15f), "then the body's axes say where the eyes are");
        check(near3(larp::eyesOf(b, head), head, .13f), "a real head is taken");
        // From behind the body hides the eyes, from before it does not; a point far past the head is free.
        const auto eyes = none;
        const Vec3f behind{eyes.x - b.forward.x * 4, eyes.y - b.forward.y * 4, eyes.z - b.forward.z * 4}, before{eyes.x + b.forward.x * 4, eyes.y + b.forward.y * 4, eyes.z + b.forward.z * 4};
        check(larp::bodyHides(b, behind, eyes) && !larp::bodyHides(b, before, eyes), "the back of the head hides the eyes");
        const Vec3f over{behind.x + b.up.x * 1.2f, behind.y + b.up.y * 1.2f, behind.z + b.up.z * 1.2f};
        check(!larp::bodyHides(b, over, {eyes.x + b.forward.x * 20, eyes.y + b.forward.y * 20, eyes.z + b.forward.z * 20}), "over the head the beam is seen");
        check(!larp::bodyHides(b, eyes, before), "first person sees all of it");
        // Seen a little from the side the beam starts beside the head, as close as the head is wide (2026-12-25: a gap of a hand).
        const Vec3f side{b.forward.y * b.up.z - b.forward.z * b.up.y, b.forward.z * b.up.x - b.forward.x * b.up.z, b.forward.x * b.up.y - b.forward.y * b.up.x};
        const auto past = [&](float by, float down) { return Vec3f{b.at.x + b.forward.x * .1f + side.x * by + b.up.x * down, b.at.y + b.forward.y * .1f + side.y * by + b.up.y * down, b.at.z + b.forward.z * .1f + side.z * by + b.up.z * down}; };
        check(!larp::bodyHides(b, behind, past(.15f, .62f)) && larp::bodyHides(b, behind, past(.05f, .62f)), "beside the head is free, behind it is not");
        check(larp::bodyHides(b, behind, past(.15f, .2f)), "the shoulders are wider than the head");
    }
    for (float length = 0; length < 4000; length += 37)
        for (const float thick : {1.f, 3.f, 9.f, 20.f}) {
            const auto s = larp::BeamStroke::of(length, thick);
            check(length / s.coreStep <= s.maxCore + .01f && length / s.glowStep <= s.maxGlow + .01f, "a bounded number of spots");
            check(s.coreWide >= s.coreStep * 1.8f && s.glowWide >= s.glowStep * 1.8f && s.glowWide > s.coreWide, "that touch, a thin core in a wide glow");
        }
}
static void gate() {
    larp::PowerGate g;
    check(!g.inUse(1000), "nobody uses anything");
    g.used(1000);
    check(g.inUse(5900) && !g.inUse(6100) && !g.protects(1100), "a moment after a power the game's idle camera still waits, and it is no shield");
    larp::PowerBlock b;
    check(!b, "the keys work");
    b.dark = true;
    check(bool(b), "never under a curtain");
}

// ---- records between client and game module ---------------------------------------------------------------------------
static void records() {
    larp::PowerReports r;
    check(!r.next(1000), "no reading, nothing sent");
    larp::PowerObservation o;
    o.version = larp::PowerObservation::currentVersion, o.pid = 5, o.interval = 2, o.epoch = 3, o.stamp = 1000, o.since = 900, o.active = PowerState::flying, o.serial = 6;
    r.take(o, 5, 3, 1, 1000);
    check(!r.next(1000), "another interval's record is not this player's");
    r.take(o, 5, 3, 2, 1000);
    const auto first = r.next(1010);
    check(first && first->active == PowerState::flying && first->serial == 6 && first->elapsedMs == 110, "a take-off is sent at once");
    check(!r.next(1500) && !r.next(1900), "then nothing until the refresh");
    o.stamp = 2000;
    r.take(o, 5, 3, 2, 2000);
    check(r.next(2020).has_value(), "once a second while flying");
    check(!r.aiming(2020), "no heat vision, no aim");
    o.active |= PowerState::beam, o.stamp = 2100, o.aimPitch = .5f;
    r.take(o, 5, 3, 2, 2100);
    check(r.aiming(2300) && r.aiming(2300)->aimPitch == .5f && !r.aiming(2500), "an aim only while the game goes on reporting it");
    o.active = PowerState::flying, o.stamp = 2000;
    r.take(o, 5, 3, 2, 2000);
    const auto gone = r.next(3200);
    check(gone && gone->plain() && !r.next(3300), "a game that stopped reporting: the plain state, once");

    larp::RemotePowersV1 v;
    v.epoch = 4, v.interval = 2, v.stamp = 1000, v.count = 1;
    v.slots[0].entity = 9;
    check(v.validFor(4, 2, 2900) && !v.validFor(4, 2, 3100) && !v.validFor(4, 3, 1100) && v.find(9) && !v.find(8), "old after two seconds");
    v.count = 33;
    check(!v.validFor(4, 2, 1100), "a bad count is refused");
}
#ifdef SIXM_POWERS_CLIENT
static void notice() {
    const auto g = client::powerGrantFromEvent(R"({"t":"event","name":"sixm.powers.grant","data":{"rev":2,"powers":1027,"look":1,"flight_mps":40.5,"jump_m":15}})");
    check(g && g->rev == 2 && g->powers == 3 && g->look == 1 && g->flightMps == 40.5f && g->jumpM == 15, "the notice; powers of a later server are left out");
    for (const char *bad : {R"({"t":"event","name":"sixm.powers.grant","data":{"rev":2,"powers":1,"look":1,"flight_mps":4000,"jump_m":15}})",
                            R"({"t":"event","name":"sixm.powers.grant","data":{"powers":1}})", R"({"t":"event","name":"x","data":{"a":"\"sixm.powers.grant\""}})",
                            R"({"name":"sixm.powers.grant")"})
        check(!client::powerGrantFromEvent(bad), std::string("dropped: ") + bad);
}
#endif

// ---- walls, floors and the way back from under the map ----------------------------------------------------------------
/// Solid boxes on flat ground. As in the game a surface is met from outside only: from within a box, or from under the
/// ground, a line finds nothing. `noMap`: from this y on there is neither ground nor box (not loaded).
struct Town {
    struct Box { Vec3f lo, hi; };
    std::vector<Box> boxes;
    bool ground{true}, normals{true};
    float noMap{1e9f};
    std::optional<ProbeHit> operator()(Vec3f a, Vec3f b) const {
        const float from[3]{a.x, a.y, a.z}, way[3]{b.x - a.x, b.y - a.y, b.z - a.z};
        const float d = std::hypot(way[0], way[1], way[2]);
        float best = 2;
        Vec3f normal{};
        const auto take = [&](float t, Vec3f n) { if (t < best && a.y + way[1] * t < noMap) best = t, normal = n; };
        if (ground && a.z >= 0 && b.z < 0) take(a.z / (a.z - b.z), {0, 0, 1});
        for (const auto &box : boxes) {
            const float lo[3]{box.lo.x, box.lo.y, box.lo.z}, hi[3]{box.hi.x, box.hi.y, box.hi.z};
            float in = -1, out = 1;
            int axis = -1;
            for (int i = 0; i < 3; ++i) {
                if (std::abs(way[i]) < 1e-9f) { if (from[i] <= lo[i] || from[i] >= hi[i]) out = -2; continue; }
                const float p = (lo[i] - from[i]) / way[i], q = (hi[i] - from[i]) / way[i];
                if (std::min(p, q) > in) in = std::min(p, q), axis = i;
                out = std::min(out, std::max(p, q));
            }
            if (axis < 0 || in < 0 || in > out) continue;
            const float s = way[axis] > 0 ? -1.f : 1.f;
            take(in, {axis == 0 ? s : 0, axis == 1 ? s : 0, axis == 2 ? s : 0});
        }
        if (best > 1) return std::nullopt;
        return ProbeHit{best * d, normals ? normal : Vec3f{}};
    }
};
static bool inside(const Vec3f &p, const Town::Box &b) { return p.x > b.lo.x && p.x < b.hi.x && p.y > b.lo.y && p.y < b.hi.y && p.z > b.lo.z && p.z < b.hi.z; }
static std::string where(const Vec3f &p) { return std::to_string(p.x) + " " + std::to_string(p.y) + " " + std::to_string(p.z); }
static void walls() {  // the sweep alone
    const larp::BodySize body{.6f, .75f, .5f, .35f};
    Town thin{{{{-50, 10, 0}, {50, 10.05f, 40}}}};
    int met = 0;
    const auto count = [&](const Vec3f *) { ++met; };
    Vec3f at = larp::sweep({0, 0, 5}, {0, 200, 0}, body, thin, count);
    check(near(at.y, 9.4f, .01f) && near(at.x, 0, .01f) && met, "200 m in one step stop before a wall 5 cm thick: " + where(at));
    at = larp::sweep({0, 0, 5}, {30, 30, 0}, body, thin, count);
    check(at.y < 9.6f && at.x > 25, "at a slant it slides along: " + where(at));
    at = larp::sweep({0, 0, 5}, {0, 4, 0}, body, thin, count);
    check(near(at.y, 4, 1e-4f), "a free step is the whole step");
    Town edge{{{{-5, 10, 5.4f}, {5, 12, 9}}}};  // only the head meets it
    met = 0;
    at = larp::sweep({0, 0, 5}, {0, 20, 0}, body, edge, count);
    check(at.y < 9.5f && met, "an edge at the height of the head stops it: " + where(at));
    Town post{{{{.2f, 10, 0}, {.4f, 10.2f, 9}}}};
    at = larp::sweep({0, 0, 5}, {0, 20, 0}, body, post, count);
    check(at.y < 9.5f, "so does a post beside the middle: " + where(at));
    Town low{{{{-50, -50, 5.6f}, {50, 50, 6}}}};  // a ceiling just over it
    at = larp::sweep({0, 0, 5}, {0, 20, 0}, body, low, count);
    check(near(at.y, 20, .01f), "under a low ceiling it goes on: " + where(at));
    thin.normals = false;
    at = larp::sweep({0, 0, 5}, {30, 30, 0}, body, thin, count);
    check(at.y < 9.6f, "without a normal it stops there");
    Town corner{{{{-50, 10, 0}, {50, 10.05f, 40}}, {{10, -50, 0}, {10.05f, 50, 40}}}};
    at = {0, 0, 5};
    for (int i = 0; i < 50; ++i) at = larp::sweep(at, {4, 5, 0}, body, corner, count);
    check(at.x < 10 && at.y < 10, "a corner holds it: " + where(at));
    // A hoverbike placed every frame (HoverHost::place): 75 m/s at 20 frames a second.
    const larp::BodySize bike{1.3f, .9f, .25f, .35f};
    thin.normals = true;
    at = {0, 0, 1};
    for (int i = 0; i < 40; ++i) at = larp::sweep(at, {.5f, 3.7f, -.4f}, bike, thin, count), check(at.y < 10 && at.z > 0, "a bike stays before the wall and above the ground: " + where(at));
}
static void flyingIntoThings() {
    for (const float dt : {.1f, .05f, .0333f, .0167f, .007f})
        for (const float yaw : {0.f, .4f, 1.2f})
            for (const float pitch : {0.f, -.5f, .5f}) {
                Town t{{{{-4000, 60, 0}, {4000, 60.05f, 900}}}};
                PowerPilot p;
                p.fly({0, 0, 12}, {}, 0);
                FlightInput in;
                in.forward = 1, in.boost = true, in.camYaw = yaw, in.camPitch = pitch;
                for (float s = 0; s < 6 && p.mode != PowerPilot::Mode::off; s += dt) {
                    p.step(dt, in, 80, t);
                    check(p.at.y < 60 && p.at.z > .9f && !p.rescued, "80 m/s, a thin wall and the ground, " + std::to_string(dt) + " s a frame: " + where(p.at));
                }
                check(p.at.y < 59.5f, "and at a distance from the wall");
            }
    Town canopy{{{{-10, -10, 3.f}, {10, 10, 3.1f}}}};  // a take-off under a roof
    PowerPilot p;
    p.fly({0, 0, PowerPilot::rootM}, {}, 0, true);
    FlightInput up;
    up.up = 1, up.boost = true;
    for (int i = 0; i < 100; ++i) p.step(.05f, up, 80, canopy), check(p.at.z < 2.5f, "a take-off stays under the roof: " + where(p.at));
    PowerPilot j;
    j.jump({0, 0, PowerPilot::rootM}, {}, 0, 40, true);
    for (int i = 0; i < 100 && j.mode != PowerPilot::Mode::off; ++i) j.step(.05f, {}, 80, canopy), check(j.at.z < 2.5f, "and so does a super jump: " + where(j.at));
    check(j.grounded, "which lands again");
    for (const float dt : {.1f, .05f, .0167f}) {  // a dive onto a thin roof
        Town roof{{{{-10, -10, 20.f}, {10, 10, 20.05f}}}};
        PowerPilot d;
        d.fly({0, 0, 90}, {}, 0);
        d.step(dt, {}, 65, roof);
        check(d.canDive(), "ground below: it may dive");
        d.diving = true;
        for (int i = 0; i < 400 && d.mode != PowerPilot::Mode::off; ++i) d.step(dt, {}, 65, roof);
        check(d.grounded && near(d.at.z, 20.05f + PowerPilot::rootM, .05f), "a dive ends on the roof: " + where(d.at));
    }
}
static void throughNothing() {  // whatever the player does: in a closed room it stays in, outside a house it stays out
    std::uint32_t seed = 1;
    const auto random = [&] { seed = seed * 1664525u + 1013904223u; return float(seed >> 8) / 16777216.f; };
    const Town room{{{{-4, -4, 0}, {4, -3.95f, 4}}, {{-4, 3.95f, 0}, {4, 4, 4}}, {{-4, -4, 0}, {-3.95f, 4, 4}}, {{3.95f, -4, 0}, {4, 4, 4}}, {{-4, -4, 3.95f}, {4, 4, 4}}}};
    const Town house{{{{-6, -6, 0}, {6, 6, 12}}, {{8, -6, 0}, {9, 6, 5}}, {{-6, 9, 3}, {6, 14, 3.2f}}}};
    for (int run = 0; run < 240; ++run) {
        const bool in = run % 2 == 0;
        const Town &town = in ? room : house;
        PowerPilot p;
        p.fly(in ? Vec3f{0, 0, 1.6f} : Vec3f{-20, 0, 6}, {}, 0);
        FlightInput k;
        const float dt = std::array{.1f, .05f, .0333f, .0167f, .007f}[std::size_t(run / 2 % 5)];
        for (int i = 0; i < 500; ++i) {
            if (i % 8 == 0) {
                k.forward = random() < .8f ? 1.f : -1.f, k.right = random() * 2 - 1, k.up = random() < .3f ? random() * 2 - 1 : 0, k.boost = random() < .7f;
                k.camYaw = in ? random() * 6.28f : std::atan2(p.at.x, -p.at.y) + random() - .5f, k.camPitch = random() * 2 - 1;
                if (random() < .1f && p.canDive()) p.diving = true;
            }
            if (p.mode == PowerPilot::Mode::off) p.fly(p.at, {}, p.heading, random() < .5f);
            p.step(dt, k, 80, town);
            check(p.at.z > .9f && !p.rescued, "never into the ground: " + where(p.at));
            if (in) check(std::abs(p.at.x) < 3.95f && std::abs(p.at.y) < 3.95f && p.at.z < 3.95f, "never out of a closed room: " + where(p.at));
            else for (const auto &b : town.boxes) check(!inside(p.at, b), "never into a house: " + where(p.at));
        }
    }
}
static void underTheMap() {
    using larp::SafePlace;
    const auto yes = [] { return true; };
    const auto no = [] { return false; };
    SafePlace s;
    check(!s.lost(1, {0, 0, -300}, std::nullopt, yes) && !s.known(), "without a safe place there is nothing to go back to");
    check(!s.lost(.05f, {5, 6, 9}, 2.f, no) && s.known() && s.floor() == 2 && s.at().x == 5, "ground below: a safe place");
    float t = 0;
    while (t < 3 && !s.lost(.05f, {8, 6, -1}, std::nullopt, yes)) t += .05f;
    check(t > .4f && t < .6f && s.at().x == 5, "no ground below and ground above: lost after half a second, " + std::to_string(t));
    check(!s.lost(.05f, {5, 6, 9}, 2.f, no) && !s.lost(.4f, {8, 6, -1}, std::nullopt, yes) && !s.lost(.05f, {5, 6, 9}, 2.f, no) && !s.lost(.4f, {8, 6, -1}, std::nullopt, yes), "a shorter while does not count");
    for (int i = 0; i < 40; ++i) check(!s.lost(.05f, {8, 6, 60}, std::nullopt, no), "high up with no ground found is not lost");
    for (int i = 0; i < 40; ++i) check(!s.lost(.05f, {8, 6, -20}, -25.f, yes), "a tunnel has a floor");
    check(!s.lost(.3f, {8, 6, -90}, std::nullopt, no) && s.lost(.3f, {8, 6, -90}, std::nullopt, no), "far below everything is lost, whatever is above");

    // The fault of 2026-12-25: under the ground, X pressed. The body is put there by hand; no step goes there.
    PowerPilot p;
    p.fly({0, 0, 6}, {}, 0);
    FlightInput in;
    in.forward = 1;
    const Town town;
    for (int i = 0; i < 60; ++i) p.step(.033f, in, 45, town);
    const float y = p.at.y;
    p.at.z = -2.5f;
    p.step(.033f, in, 45, town);
    check(!p.canDive(), "no dive where no ground was found");
    p.diving = true;
    bool back = false;
    for (int i = 0; i < 30 && !back; ++i) p.step(.033f, in, 45, town), back = p.rescued, check(p.at.z > -5, "it does not fall meanwhile: " + where(p.at));
    check(back && p.mode == PowerPilot::Mode::flight && !p.diving && near(p.at.y, y, 2) && p.at.z > 2 && std::hypot(p.velocity.x, p.velocity.y, p.velocity.z) == 0, "back at the last safe place, at rest: " + where(p.at));
    for (int i = 0; i < 60; ++i) p.step(.033f, {}, 45, town);
    check(p.mode == PowerPilot::Mode::flight && p.at.z > 2, "and it hovers there");
}
static void mapNotLoaded() {
    Town t;
    t.noMap = 300;
    const auto loaded = [&](const Vec3f &p) { return p.y < t.noMap; };
    for (const float dt : {.05f, .0167f}) {
        PowerPilot p;
        p.fly({0, 0, 8}, {}, 0);
        FlightInput in;
        in.forward = 1, in.boost = true, in.camPitch = -.02f;
        bool slowed = false;
        t.noMap = 300;
        for (float s = 0; s < 12; s += dt) p.step(dt, in, 65, t, loaded), slowed = slowed || p.slowed;
        check(slowed && p.at.y > 280 && p.at.y < 345 && p.at.z > PowerPilot::rootM - .1f, "it goes slowly where the map is not loaded, and not down: " + where(p.at));
        t.noMap = 1e9f;
        const float y = p.at.y;
        for (float s = 0; s < 3; s += dt) p.step(dt, in, 65, t, loaded);
        check(p.at.y > y + 90, "loaded: at full speed again");
        t.noMap = 300;
        PowerPilot q;  // the game says "loaded", or nothing: as before
        q.fly({0, 0, 8}, {}, 0);
        for (float s = 0; s < 12; s += dt) q.step(dt, in, 65, t);
        check(q.at.y > 500 && q.at.z > .9f, "over a place without ground it goes on, but not down: " + where(q.at));
    }
    Town sea;  // a jump off the edge of everything
    sea.noMap = 5;
    PowerPilot j;
    j.jump({0, 0, PowerPilot::rootM}, {0, 12, 0}, 0, 10);
    float low = 9;
    for (int i = 0; i < 400 && j.mode != PowerPilot::Mode::off; ++i) j.step(.0167f, {}, 0, sea), low = std::min(low, j.at.z);
    check(j.grounded && j.rescued && low > 0 && j.at.y < 5, "a jump to where no ground is ends where it was safe: " + where(j.at));
}

int main(int argc, char **argv) try {
    const std::string suite = argc > 1 ? argv[1] : "";
    if (suite == "wire") wire();
    else if (suite == "track") track();
    else if (suite == "grants") grants();
    else if (suite == "viewer") viewer();
    else if (suite == "pose") pose();
    else if (suite == "pilot") pilot(), jumpPose(), bodyCamera(), gate();
    else if (suite == "feel") feel(), speedView();
    else if (suite == "motion") motion();
    else if (suite == "bones") bones();
    else if (suite == "keys") keyPresses();
    else if (suite == "walls") walls(), flyingIntoThings(), throughNothing(), underTheMap(), mapNotLoaded();
    else if (suite == "beamview") beamView();
    else if (suite == "records") records();
#ifdef SIXM_POWERS_CLIENT
    else if (suite == "client") notice();
#endif
    else throw std::runtime_error("unknown suite \"" + suite + "\"");
    std::cout << "ok " << suite << "\n";
    return 0;
} catch (const std::exception &e) {
    std::cerr << "FAILED: " << e.what() << "\n";
    return 1;
}
