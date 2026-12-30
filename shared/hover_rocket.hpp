#pragma once
// Skyhook rockets, the pure part shared by the server, the client and the game module: how a rocket flies, what a
// rider's lock picks, and the messages. Everybody steps the same rocket with the same rule towards the target they
// show, so it looks the same on every screen; what it hits is the server's word alone (server/hover_rockets.hpp).
//
// Tuning values from gta6-oppressor-mk2, MIT, Copyright (c) 2026 kotelkonrad (THIRD_PARTY_NOTICES.md).
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::hover {

struct Vec {
    double x{}, y{}, z{};
    Vec operator+(const Vec &o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec operator-(const Vec &o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec operator*(double k) const { return {x * k, y * k, z * k}; }
    double dot(const Vec &o) const { return x * o.x + y * o.y + z * o.z; }
    double length() const { return std::sqrt(dot(*this)); }
    bool finite() const { return std::isfinite(x) && std::isfinite(y) && std::isfinite(z); }
};
/// Direction of a server-frame heading (degrees clockwise from +Y) and a pitch (degrees, up +).
inline Vec facing(double heading, double pitch) {
    constexpr double rad = 3.14159265358979323846 / 180;
    const double c = std::cos(pitch * rad);
    return {std::sin(heading * rad) * c, std::cos(heading * rad) * c, std::sin(pitch * rad)};
}

struct RocketRule {
    static constexpr double stepS = 1.0 / 60.0;
    static constexpr double speed = 115, bikeShare = 1.0, maxSpeed = 175;  ///< m/s; it leaves with the bike's own speed added
    static constexpr double turn = 4.6, homingAfterS = .15, lifeS = 5;
    static constexpr double homingAtOnceM = 45;   ///< nearer than this it turns from the start: 0.15 s are 20 m, past a car below
    static constexpr double firstTurn = 9, onDeg = 2;             ///< radians a second until its nose is on the target
    static constexpr double outUntil = 1.4;                       ///< turning circles away before it turns back
    static constexpr double flareTurn = 14;                       ///< after a flare: away from the bike at once
    static constexpr double bendS = .2, bendAheadS = .6;          ///< how fast it learns the target's turn, how far it counts on it
    static constexpr double shakeS = 1.2, suddenMps = 3.5;        ///< a manoeuvre that shows this late shakes it off: so much off its flight
    static constexpr double usualS = .4, forgetS = .5;            ///< how long until a manoeuvre is what it always does
    static constexpr double learnS = .3;                          ///< what it did when the rocket left, it does already
    static constexpr double podSide = .128, podAhead = 1.13, podUp = .238;
    static constexpr double lockRangeM = 300, lockHalfAngle = 25, lockS = .65;
    static constexpr double viewM = 450;          ///< who is told of it
    static constexpr double decoyM = 3;           ///< a fooled rocket goes off this near the flares
};

/// How it steers: hard until its nose is on the target, then gently ahead of it, following its turn as well as its speed.
/// So a target that only flies, turns or boosts is hit. A hard brake or a sharp turn begun in the last second shakes it off,
/// and what it has flown past it does not find again.
struct Rocket {
    Vec at{}, way{0, 1, 0};
    double speed{RocketRule::speed}, age{};
    bool on{}, lost{};      ///< its nose was on the target; it has flown past it, or was shaken off
    bool out{};             ///< the target is too near beside it: straight on for now, to turn round further away
    Vec went{}, bend{};     ///< the target's velocity on the last step, and how that changes (m/s2)
    bool seen{};
    struct Felt { double along{}, side{}; } usual{}, off{};  ///< m/s2 it is used to; m/s it is off that by now
    bool busy{}, sudden{};                                    ///< in a manoeuvre; it began on this step
    double watched{};                                         ///< seconds it has known the target

    /// One fixed step (RocketRule::stepS). `aim`: a place to go to (nullptr: straight on).
    void step(const Vec *aim) {
        if (aim && ready(*aim)) steer(*aim - at, RocketRule::flareTurn);
        move();
    }
    /// The same after a target that moves with `going`.
    void step(const Vec *aim, const Vec &going) {
        if (!aim) return step(nullptr);
        watch(going);
        const Vec to = *aim - at;
        if (on && to.dot(way) < 0) lost = true;
        if (!lost && ready(*aim)) {
            double in = 0;
            const Vec p = ahead(to, in);
            const double n = p.length(), off = n > .01 ? std::acos(std::clamp(way.dot(p) / n, -1., 1.)) : 0;
            if (off <= RocketRule::onDeg * 3.14159265358979 / 180) on = true;
            if (on && in < RocketRule::shakeS && sudden) lost = true;  // shaken off
            else steer(p, on ? RocketRule::turn : RocketRule::firstTurn);
        }
        move();
    }

  private:
    void move() { at = at + way * (speed * RocketRule::stepS), age += RocketRule::stepS; }
    bool ready(const Vec &aim) const { return age >= RocketRule::homingAfterS || (aim - at).length() < RocketRule::homingAtOnceM; }
    /// What the target's velocity says: how it bends, and whether it does something sudden just now.
    void watch(const Vec &going) {
        const Vec change = going - went;
        sudden = false;
        went = going;
        if (!seen || change.length() > 30) {  // a leap is no manoeuvre
            seen = true, bend = {}, usual = off = {}, watched = 0;
            return;
        }
        const Vec now = change * (1 / RocketRule::stepS);
        bend = bend + (now - bend) * (RocketRule::stepS / RocketRule::bendS);  // velocities come in ticks: smoothed
        const double v = std::hypot(going.x, going.y);
        if (v < 5) return void((usual = off = {}, watched = 0));
        // As its rider feels it, so a steady circle is steady: faster or slower, and to which side.
        const Felt f{(now.x * going.x + now.y * going.y) / v, (now.x * going.y - now.y * going.x) / v};
        // Metres a second gained on what it did until now. Gathered, so one uneven sample is not a manoeuvre: the next takes it back.
        watched += RocketRule::stepS;
        const bool learning = watched < RocketRule::learnS;  // a circle he flew already when it left is no manoeuvre
        const auto gather = [&](double &so, double &sum, double is) {
            if (learning) return void(so += (is - so) * RocketRule::stepS / watched);  // the mean so far
            sum += (is - so) * RocketRule::stepS - sum * RocketRule::stepS / RocketRule::forgetS;
            so += (is - so) * RocketRule::stepS / RocketRule::usualS;
        };
        gather(usual.along, off.along, f.along), gather(usual.side, off.side, f.side);
        // A hard brake or a sharp turn, on the step it shows. Boosting away is none, and one it goes on with is not a new one.
        const double much = std::max(-off.along, std::abs(off.side));
        sudden = !busy && much > RocketRule::suddenMps;
        busy = much > RocketRule::suddenMps * (busy ? .5 : 1);
    }
    /// Where the target will be when the rocket gets there, from the rocket. `in`: seconds until then.
    Vec ahead(const Vec &to, double &in) const {
        Vec p = to;
        const double v = went.length();
        const Vec dir = v > 1 ? went * (1 / v) : Vec{}, across = bend - dir * bend.dot(dir);
        const double faster = bend.dot(dir), pull = across.length(), rate = v > 1 ? pull / v : 0;  // radians a second it turns
        const auto covers = [&](double t) {  // metres it goes in t: a brake takes a share of what is left, it never ends in going back
            if (faster < -1 && v > 1) return v * (1 - std::exp(faster / v * t)) / (-faster / v);
            const double s = std::min(t, RocketRule::bendAheadS);
            return v * t + std::max(0., faster) * s * (t - s / 2);
        };
        for (int k = 0; k < 3; ++k) {
            in = std::min(1.5, p.length() / std::max(1., speed));
            const double s = std::min(in, RocketRule::bendAheadS), all = covers(in), arc = covers(s), turned = rate * s;
            // Along its circle, then straight on.
            if (turned < .02) p = to + dir * all;
            else {
                const double r = arc / turned, rest = all - arc;
                p = to + dir * (r * std::sin(turned) + rest * std::cos(turned)) + across * ((r * (1 - std::cos(turned)) + rest * std::sin(turned)) / pull);
            }
        }
        return p;
    }
    /// Towards `to`, at most `turn` radians a second. What lies inside its turning circle it would only fly round: straight
    /// on then, until it can reach it.
    void steer(const Vec &to, double turn) {
        const double n = to.length();
        if (n < .01) return;
        const Vec dir = to * (1 / n);
        const double c = std::clamp(way.dot(dir), -1., 1.), angle = std::acos(c), most = turn * RocketRule::stepS;
        if (angle <= most) {
            way = dir;
            return;
        }
        Vec side = dir - way * c;
        if (c < 0) side = flat(side);  // turning back: round on its height, not through the ground
        double s = side.length();
        if (s < 1e-3) side = flat({way.y, -way.x, 0.}), s = std::max(1e-6, side.length());
        side = side * (1 / s);
        const double circle = speed / turn, reach = (to - side * circle).length() / circle;
        out = reach < (out ? RocketRule::outUntil : 1.);
        if (out) return;
        way = way * std::cos(most) + side * std::sin(most);
        way = way * (1 / way.length());
    }
    /// The level part of it, square to the way.
    Vec flat(const Vec &v) const {
        const Vec level{v.x, v.y, 0};
        return level - way * way.dot(level);
    }
};

/// Where a rocket that went `from` -> `to` came nearest to something that moved `a` -> `b` meanwhile (0..1), and how near.
struct Pass { double when{}, distance{}; };
inline Pass passing(const Vec &from, const Vec &to, const Vec &a, const Vec &b) {
    const Vec d0 = from - a, d = (to - from) - (b - a);
    const double dd = d.dot(d), t = dd > 1e-9 ? std::clamp(-d0.dot(d) / dd, 0., 1.) : 0.;
    return {t, (d0 + d * t).length()};
}

/// What the rider's lock may take. Straight ahead counts most, then near; the one already held stays unless another is
/// clearly better.
struct Lockable { std::uint64_t entity{}; Vec at{}; bool vehicle{}; };
inline std::uint64_t pickLock(const Vec &from, const Vec &ahead, const std::vector<Lockable> &list, std::uint64_t held, double range, double halfAngle = RocketRule::lockHalfAngle) {
    std::uint64_t best = 0;
    double least = 1e18;
    const double cone = std::cos(halfAngle * 3.14159265358979323846 / 180);
    for (const auto &t : list) {
        const Vec to = t.at - from;
        const double d = to.length();
        if (!t.entity || !(d > 6) || d > range * (t.entity == held ? 1.1 : 1.)) continue;
        const double c = to.dot(ahead) / d;
        if (c < (t.entity == held ? cone - .06 : cone)) continue;
        const double score = d + (1 - c) * 400 - (t.entity == held ? 28 : 0) - (t.vehicle ? 15 : 0);
        if (score < least) least = score, best = t.entity;
    }
    return best;
}

// ---- messages ----

/// What the rider's game asks. Sent as a gameplay command ("hover-use ...").
struct Ask {
    enum Kind : std::uint8_t { fire = 1, flares = 2, wall = 3, down = 4 };  ///< down: the bike its rider left in the air came to rest
    std::uint8_t kind{};
    std::uint32_t serial{};   ///< the game's own number for this rocket or drop; a wall report names its rocket's
    std::uint64_t bike{};
    std::uint8_t pod{};       ///< 0 left, 1 right
    std::uint64_t target{};   ///< 0: straight
    Vec at{};
    float heading{}, pitch{}; ///< degrees, server frame
    std::uint32_t ageMs{};    ///< wall: how long it had flown
};
inline std::string askCommand(const Ask &a) {
    char b[256];
    if (a.kind == Ask::fire)
        std::snprintf(b, sizeof b, "hover-use fire %u %llu %u %llu %.2f %.2f %.2f %.1f %.1f", a.serial, static_cast<unsigned long long>(a.bike), unsigned(a.pod),
                      static_cast<unsigned long long>(a.target), a.at.x, a.at.y, a.at.z, double(a.heading), double(a.pitch));
    else if (a.kind == Ask::wall)
        std::snprintf(b, sizeof b, "hover-use wall %u %u %.2f %.2f %.2f", a.serial, a.ageMs, a.at.x, a.at.y, a.at.z);
    else if (a.kind == Ask::down)
        std::snprintf(b, sizeof b, "hover-use down %u %llu %.2f %.2f %.2f %.1f", a.serial, static_cast<unsigned long long>(a.bike), a.at.x, a.at.y, a.at.z, double(a.heading));
    else
        std::snprintf(b, sizeof b, "hover-use flares %u %llu", a.serial, static_cast<unsigned long long>(a.bike));
    return b;
}
/// `words`: the command split at spaces, "hover-use" first. nullopt: not one of these, or out of bounds.
inline std::optional<Ask> parseAsk(const std::vector<std::string> &words) {
    const auto num = [&](std::size_t i, auto &out) {
        if (i >= words.size()) return false;
        const auto &w = words[i];
        const auto [end, ec] = std::from_chars(w.data(), w.data() + w.size(), out);
        return ec == std::errc{} && end == w.data() + w.size();
    };
    const auto place = [&](std::size_t i, Vec &v) {
        return num(i, v.x) && num(i + 1, v.y) && num(i + 2, v.z) && v.finite() && std::abs(v.x) < 1e6 && std::abs(v.y) < 1e6 && std::abs(v.z) < 1e4;
    };
    if (words.size() < 3 || words[0] != "hover-use") return std::nullopt;
    Ask a;
    if (!num(2, a.serial) || !a.serial) return std::nullopt;
    if (words[1] == "fire" && words.size() == 11) {
        unsigned pod{};
        if (!num(3, a.bike) || !a.bike || !num(4, pod) || pod > 1 || !num(5, a.target) || !place(6, a.at) || !num(9, a.heading) || !num(10, a.pitch)) return std::nullopt;
        if (!std::isfinite(a.heading) || !std::isfinite(a.pitch) || std::abs(a.heading) > 720 || std::abs(a.pitch) > 90) return std::nullopt;
        a.pod = std::uint8_t(pod);
        a.kind = Ask::fire;
        return a;
    }
    if (words[1] == "wall" && words.size() == 7 && num(3, a.ageMs) && a.ageMs <= 10000 && place(4, a.at)) return a.kind = Ask::wall, a;
    if (words[1] == "down" && words.size() == 8 && num(3, a.bike) && a.bike && place(4, a.at) && num(7, a.heading) && std::isfinite(a.heading) && std::abs(a.heading) <= 720)
        return a.kind = Ask::down, a;
    if (words[1] == "flares" && words.size() == 4 && num(3, a.bike) && a.bike) return a.kind = Ask::flares, a;
    return std::nullopt;
}

/// What the server tells: notices sixm.hover.launch, .flares, .end, .ammo, .refused.
struct Launch {
    std::uint64_t id{}, bike{}, target{};
    std::uint32_t serial{};
    std::uint8_t pod{};
    Vec at{};
    float heading{}, pitch{}, speed{};
};
struct Decoy {                      ///< flares dropped; `fooled` rockets now fly to `at`
    std::uint64_t bike{};
    Vec at{};
    std::vector<std::uint64_t> fooled;
};
struct EndHit { std::uint64_t entity{}; std::uint32_t damage{}; };  ///< a vehicle and what its own game takes off its health
struct End {
    std::uint64_t id{}, entity{};   ///< entity: the vehicle it went off on (0: a person, a wall, a decoy, or out of fuel)
    Vec at{};                       ///< the place, or the offset from `entity` when there is one
    std::vector<EndHit> hits;
};
struct Ammo {
    std::uint32_t rockets{}, flares{}, reloadMs{};  ///< reloadMs: 0, or until the next refill
    std::uint32_t cooldownMs{}, lockM{};            ///< between two rockets; how far this server lets them lock
};
struct Refused { std::uint32_t serial{}; std::string why; };
inline constexpr std::size_t maxEndHits = 16, maxFooled = 32;

}  // namespace sixm::hover
