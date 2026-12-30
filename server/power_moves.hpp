#pragma once
// Super strength on the server (shared/power_moves.hpp, docs/developers/POWERS.md): a client asks for a move, and this
// decides whether it happens, whom it hits and how hard, and tells every player near. No client decides that it hit
// somebody.
//
// Never hit: a player who is dead, in a car, in a safe zone, freshly spawned, protected from other players, or thrown a
// moment ago (restMs); a car with a player in it; anything the server does not share (a game's own street, animals).
// A refused move costs nothing but the move: no kick, no strike. Cooldowns are checked cooldownSlackMs short, since two
// requests can arrive closer together than they were made.
//
// MoveBook has no clock, socket or world of its own (tests/power_move_tests.cpp).
#include "shared/power_moves.hpp"
#include "server/powers.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace sixm::powers {
using power::BodyKind;
using power::Move;

struct Actor {
    std::uint64_t entity{};
    std::string instance;
    float x{}, y{}, z{}, heading{}, speedMps{};
    bool onFoot{true};
    std::uint32_t rttMs{};
};
/// Something a move could hit. `owner`: the session whose game runs it ("" nobody's); a player's own is its session.
struct Target {
    std::uint64_t entity{};
    BodyKind kind{};
    float x{}, y{}, z{}, vx{}, vy{}, vz{};
    std::string owner;
};
struct MoveHooks {
    std::function<bool(const std::string &session)> may;     ///< has the power, alive, in the world
    std::function<bool(const std::string &session)> mayPose; ///< has any power, alive, in the world
    std::function<std::optional<Actor>(const std::string &session)> actor;
    std::function<bool(const std::string &session)> flying;  ///< shown flying now
    std::function<bool(const std::string &session)> knows;   ///< its client knows powers, so its game can push a body
    /// Everything that may be hit near a place: players on foot, shared people and shared cars without a player in them.
    std::function<std::vector<Target>(const std::string &instance, float x, float y, float z, float radius)> around;
    std::function<std::optional<Target>(std::uint64_t entity)> find;
    /// Hands a person or a car to this player's game for `holdMs`. False: another player's claim holds.
    std::function<bool(const std::string &session, std::uint64_t entity, std::uint32_t holdMs)> take;
    /// A body is up over a player's head now (true), or was thrown or put down (false).
    std::function<void(std::uint64_t entity, bool held)> carried;
    /// Hurts a player as combat does. False: this player may not be hit by that one now; then it is not pushed either.
    std::function<bool(const std::string &attacker, const std::string &victim, int damage)> strike;
    std::function<std::vector<std::string>(const std::string &instance, float x, float y, float z)> audience;
    std::function<void(const std::string &session, const char *name, Value)> notice;
    std::function<void(Value)> landed;                       ///< powers.hit, for resources
};

/// Whose game pushes a person or a car that was hit: the one that runs it, or `session`'s when nobody's can. The entity of
/// that player; 0: nobody can, so it is left alone. For moves and for a rocket's blast (server/hover_rockets.hpp).
inline std::uint64_t pusherOf(const MoveHooks &hooks, const std::string &session, std::uint64_t actor, const Target &t) {
    std::string by = t.owner;
    if (by.empty() || !hooks.knows(by)) {
        if (!hooks.take(session, t.entity, 3000)) return 0;
        by = session;
    }
    if (by == session) return actor;
    const auto o = hooks.actor(by);
    return o ? o->entity : 0;
}

class MoveBook {
  public:
    static constexpr std::uint32_t cooldownSlackMs = 400, restMs = 4000, pushedMs = 6000, flightMs = 5000, airMs = 1500;
    static constexpr float latencyM = 1.f, trustM = 6.f;

    MoveBook(Strength settings, std::vector<Zone> zones, MoveHooks hooks)
        : set_(settings), zones_(std::move(zones)), hooks_(std::move(hooks)) {}

    /// The reason a move is refused, "" when it began.
    std::string use(const std::string &session, const power::MoveUse &u, std::uint64_t nowMs) {
        const std::string why = begin(session, u, nowMs);
        if (!why.empty()) {
            ++refused;
            hooks_.notice(session, "sixm.powers.refused", Value::map({{"serial", Value(std::int64_t(u.serial))}, {"why", Value(why)}}));
        }
        return why;
    }
    /// Every server tick: lands what is due, ends what was held too long, follows what was thrown.
    void step(std::uint64_t nowMs) {
        for (std::size_t i = 0; i < pending_.size();) {
            if (pending_[i].due > nowMs) { ++i; continue; }
            const Pending p = pending_[i];
            pending_.erase(pending_.begin() + std::ptrdiff_t(i));
            land(p, nowMs);
        }
        std::vector<std::string> gone;
        for (auto &[session, h] : heroes_)
            if (h.held && (elsewhere(session, h, nowMs) || (nowMs - h.heldMs >= power::holdMs && !busy(session)) || !hooks_.may(session) || !hooks_.find(h.held) || mustLetGo(session, h))) gone.push_back(session);
        for (const auto &s : gone) putDown(s, nowMs, nowMs - heroes_[s].heldMs >= power::holdMs ? power::timeUp : 0);
        for (std::size_t i = 0; i < flights_.size();)
            if (follow(flights_[i], nowMs)) ++i;
            else flights_.erase(flights_.begin() + std::ptrdiff_t(i));
        std::erase_if(rest_, [&](const auto &r) { return r.second <= nowMs; });
        std::erase_if(pushed_, [&](const auto &p) { return p.second.until <= nowMs; });
    }
    /// A move of this player has begun and not landed: a throw in the last moment of a hold still happens.
    bool busy(const std::string &session) const {
        return std::any_of(pending_.begin(), pending_.end(), [&](const Pending &p) { return p.session == session; });
    }
    /// How fast a move may be sending this player off now (0: not at all): its movement limit must allow it.
    double pushSpeed(const std::string &session, std::uint64_t nowMs) const {
        const auto it = pushed_.find(session);
        return it != pushed_.end() && nowMs < it->second.until ? it->second.mps * 1.25 + 8 : 0;  // and the fall after it
    }
    void forget(const std::string &session, std::uint64_t nowMs) {
        putDown(session, nowMs);
        heroes_.erase(session);
        rest_.erase(session);
        pushed_.erase(session);
        std::erase_if(pending_, [&](const Pending &p) { return p.session == session; });
        std::erase_if(flights_, [&](const Flight &f) { return f.session == session; });
    }
    /// The player stopped flying (server/powers.hpp showed()): a slam that ends the dive arrives just after.
    void landedFlight(const std::string &session, std::uint64_t nowMs) { heroes_[session].flewMs = nowMs ? nowMs : 1; }
    void addSafe(Zone z) { zones_.push_back(z); }
    /// Over somebody's head now.
    bool holds(std::uint64_t entity) const { return heldBySomebody(entity); }
    std::uint64_t heldBy(const std::string &session) const {
        const auto it = heroes_.find(session);
        return it == heroes_.end() ? 0 : it->second.held;
    }
    bool safe(const std::string &instance, float x, float y, float z) const {
        if (!instance.empty()) return false;
        return std::any_of(zones_.begin(), zones_.end(), [&](const Zone &s) { return std::hypot(s.x - x, s.y - y) <= s.radius && std::abs(s.z - z) <= std::max(s.radius, 20.f); });
    }
    std::uint64_t moves{}, refused{}, hits{};
    /// The notice sixm.powers.impact.
    static Value wire(const power::MoveImpact &i) {
        Value::Array list;
        for (const auto &h : i.hits)
            list.push_back(Value::map({{"entity", Value(std::int64_t(h.entity))}, {"by", Value(std::int64_t(h.by))}, {"kind", Value(std::int64_t(h.kind))},
                                       {"vx", Value(round2(h.vx))}, {"vy", Value(round2(h.vy))}, {"vz", Value(round2(h.vz))}, {"ms", Value(std::int64_t(h.ms))},
                                       {"damage", Value(std::int64_t(h.damage))}}));
        return Value::map({{"id", Value(std::int64_t(i.id))}, {"move", Value(std::int64_t(i.move))}, {"flags", Value(std::int64_t(i.flags))},
                                    {"entity", Value(std::int64_t(i.actor))}, {"x", Value(round2(i.x))}, {"y", Value(round2(i.y))}, {"z", Value(round2(i.z))},
                                    {"r", Value(round2(i.radius))}, {"hits", Value(std::move(list))}});
    }

  private:
    struct Hero {
        std::map<Move, std::uint64_t> last;
        std::uint64_t held{}, heldMs{}, readyMs{};
        BodyKind heldKind{};
        std::uint64_t flewMs{};
        std::string instance;           ///< where it was seen last, while it holds something
        float x{}, y{}, z{};
        std::uint64_t seenMs{};
    };
    struct Pending {
        std::uint64_t id{}, due{};
        std::string session, instance;
        power::MoveUse use;
        std::uint64_t actor{};
    };
    struct Flight {
        std::string session, instance;
        std::uint64_t actor{}, entity{}, sinceMs{};
        BodyKind kind{};
        power::Vec at{};
        bool moved{};
        std::set<std::uint64_t> hit;
    };
    struct Pushed { std::uint64_t until{}; double mps{}; };
    Strength set_;
    std::vector<Zone> zones_;
    MoveHooks hooks_;
    std::map<std::string, Hero> heroes_;
    std::map<std::string, std::uint64_t> rest_;  ///< player -> not hit again before
    std::map<std::string, Pushed> pushed_;
    std::vector<Pending> pending_;
    std::vector<Flight> flights_;
    std::uint64_t nextId_{};

    static double round2(float v) { return std::round(double(v) * 100) / 100; }
    static std::uint32_t cooldown(Move m) {
        return m == Move::punch ? power::punchCooldownMs : m == Move::slam ? power::slamCooldownMs : m == Move::lift ? power::liftCooldownMs : m == Move::pose ? power::poseCooldownMs : 0;
    }
    bool wants(BodyKind k) const { return k == BodyKind::car ? set_.cars : k == BodyKind::player ? set_.players : set_.people; }
    bool heldBySomebody(std::uint64_t entity) const {
        return std::any_of(heroes_.begin(), heroes_.end(), [&](const auto &h) { return h.second.held == entity; });
    }

    /// Teleported, or in another instance: what it held stays behind. A flyer's late samples (100 m/s at most) are no teleport.
    bool elsewhere(const std::string &session, Hero &h, std::uint64_t nowMs) const {
        const auto a = hooks_.actor(session);
        if (!a) return false;  // mustLetGo
        const float moved = std::hypot(a->x - h.x, a->y - h.y, a->z - h.z);
        const bool gone = h.seenMs && (a->instance != h.instance || moved > 150.f + 120.f * float(nowMs - h.seenMs) / 1000.f);
        if (!h.seenMs || moved > .01f) h.seenMs = nowMs, h.x = a->x, h.y = a->y, h.z = a->z, h.instance = a->instance;
        return gone;
    }
    /// In a car now, or up in the air with a person in its hands: nobody's samples may say a person moves that fast.
    bool mustLetGo(const std::string &session, const Hero &h) const {
        const auto a = hooks_.actor(session);
        return !a || !a->onFoot || (h.heldKind == BodyKind::person && hooks_.flying(session));
    }
    std::string begin(const std::string &session, power::MoveUse u, std::uint64_t nowMs) {
        const bool pose = u.move == Move::pose;
        if (!set_.on && !pose) return "off";
        if (pose ? !hooks_.mayPose || !hooks_.mayPose(session) : !hooks_.may(session)) return "no-power";
        const auto a = hooks_.actor(session);
        if (!a) return "not-ready";
        if (!a->onFoot) return "in-a-car";
        Hero &h = heroes_[session];
        const bool ends = u.move == Move::hurl || u.move == Move::drop;
        if (ends != (h.held != 0)) return ends ? "nothing-held" : "hands-full";
        if (u.move == Move::drop) return putDown(session, nowMs), "";
        if (busy(session)) return "busy";
        // Its own word on where it stands, when that fits what the server saw a moment ago.
        if (std::hypot(u.x - a->x, u.y - a->y, u.z - a->z) > trustM + a->speedMps * .6f) u.x = a->x, u.y = a->y, u.z = a->z;
        if (!pose && safe(a->instance, u.x, u.y, u.z)) return "safe-zone";
        if (const auto it = h.last.find(u.move); it != h.last.end() && nowMs - it->second + cooldownSlackMs < cooldown(u.move)) return "too-soon";

        const std::uint32_t late = std::min<std::uint32_t>(a->rttMs, 1000);
        const auto wait = [&](std::uint32_t ms) { return ms > late ? ms - late : 0u; };  // the actor began when it asked
        std::uint32_t in = 0;
        power::MoveStart start;
        if (u.move == Move::punch) {
            in = wait(power::punchContactMs);
        } else if (u.move == Move::slam) {
            if ((u.flags & power::fromAir) && !hooks_.flying(session) && !(h.flewMs && nowMs - h.flewMs <= airMs)) u.flags = 0;
            in = u.flags & power::fromAir ? 0 : wait(power::slamWindupMs);
        } else if (u.move == Move::lift) {
            const auto t = hooks_.find(u.entity);
            if (!t || t->kind == BodyKind::player || !wants(t->kind)) return "nothing-there";
            if (safe(a->instance, t->x, t->y, t->z)) return "safe-zone";
            if (std::hypot(t->x - u.x, t->y - u.y) > power::liftReachM + 2 * latencyM + std::hypot(t->vx, t->vy) * .3f || std::abs(t->z - u.z) > 4.f) return "too-far";
            if (heldBySomebody(u.entity) || !hooks_.take(session, u.entity, power::holdMs + 3000)) return "taken";
            if (hooks_.carried) hooks_.carried(u.entity, true);
            in = wait(power::liftMs);
            h.held = start.target = u.entity;
            h.heldKind = t->kind;
            h.heldMs = nowMs;
            h.seenMs = 0;
            h.readyMs = nowMs + in;
        } else if (u.move == Move::hurl) {
            const bool up = h.readyMs <= nowMs;  // thrown when it is overhead, not before
            in = up ? wait(power::hurlWindupMs(h.heldKind)) : std::uint32_t(h.readyMs - nowMs) + power::hurlWindupMs(h.heldKind);
            start.target = h.held;
        }
        h.last[u.move] = nowMs;
        ++moves;
        start.id = ++nextId_;
        start.actor = a->entity;
        start.move = u.move;
        start.flags = u.flags;
        start.x = u.x, start.y = u.y, start.z = u.z, start.yaw = u.yaw;
        start.inMs = in;
        start.serial = u.serial;
        tell(a->instance, start);
        if (u.move != Move::lift && !pose) {
            pending_.push_back({start.id, nowMs + in, session, a->instance, u, a->entity});
            if (!in) step(nowMs);
        }
        return "";
    }
    /// Where it goes is worked out by the game that holds it (power_moves_host.inl), which sees the ground and the walls.
    void putDown(const std::string &session, std::uint64_t, std::uint8_t flags = 0) {
        const auto it = heroes_.find(session);
        if (it == heroes_.end() || !it->second.held) return;
        power::MoveStart s;
        s.id = ++nextId_;
        s.move = Move::drop;
        s.flags = flags;
        s.target = it->second.held;
        std::string instance;
        if (const auto a = hooks_.actor(session)) s.actor = a->entity, s.x = a->x, s.y = a->y, s.z = a->z, s.yaw = a->heading, instance = a->instance;
        else if (const auto t = hooks_.find(s.target)) s.x = t->x, s.y = t->y, s.z = t->z;
        it->second.held = 0;
        if (hooks_.carried) hooks_.carried(s.target, false);
        tell(instance, s);
    }

    void land(const Pending &p, std::uint64_t nowMs) {
        Hero &h = heroes_[p.session];
        const std::uint64_t held = h.held;
        const auto a = hooks_.actor(p.session);
        if (!hooks_.may(p.session) || !a || !a->onFoot || a->instance != p.instance) {
            if (p.use.move == Move::hurl) putDown(p.session, nowMs);
            return;
        }
        const auto &u = p.use;
        power::MoveImpact out{p.id, p.actor, u.move, u.flags, u.x, u.y, u.z, 0, {}};
        if (u.move == Move::hurl) {
            const auto t = held ? hooks_.find(held) : std::nullopt;
            h.held = 0;
            if (held && hooks_.carried) hooks_.carried(held, false);
            if (!t) return;
            const auto v = power::hurlThrow(u.yaw, u.pitch, t->kind, float(set_.force));
            out.x = t->x, out.y = t->y, out.z = t->z;
            out.hits.push_back({t->entity, p.actor, t->kind, v.x, v.y, v.z, 2500, 0});
            flights_.push_back({p.session, p.instance, p.actor, t->entity, nowMs, t->kind, {t->x, t->y, t->z}, false, {t->entity}});
            ++hits;
        } else {
            const bool slam = u.move == Move::slam;
            const float r = !slam ? power::punchReachCarM : u.flags & power::fromAir ? power::slamAirRadiusM : power::slamRadiusM;
            out.radius = slam ? r : 0;
            struct Near { float d; Target t; };
            std::vector<Near> near;
            for (auto &t : hooks_.around(p.instance, u.x, u.y, u.z, r + latencyM + 2.f)) {
                if (t.entity == p.actor || !wants(t.kind) || heldBySomebody(t.entity)) continue;
                const float dx = t.x - u.x, dy = t.y - u.y, flat = std::hypot(dx, dy);
                if (std::abs(t.z - u.z) > (slam ? 4.f : 2.5f)) continue;
                const float moving = std::min(std::hypot(t.vx, t.vy) * .2f, 2.f);
                if (flat > (slam || t.kind == BodyKind::car ? r : power::punchReachM) + latencyM + moving) continue;
                if (!slam && flat > 1.f) {
                    const auto to = power::along(u.yaw, 0);
                    if (dx * to.x + dy * to.y < flat * .64f) continue;  // 50 degrees either side
                }
                near.push_back({flat, std::move(t)});
            }
            std::sort(near.begin(), near.end(), [](const Near &l, const Near &r2) { return l.d != r2.d ? l.d < r2.d : l.t.entity < r2.t.entity; });
            const std::size_t most = slam ? power::maxHits : 1;
            for (const auto &n : near) {
                if (out.hits.size() >= most) break;
                const auto v = slam ? power::slamThrow(n.t.x - u.x, n.t.y - u.y, r, u.yaw, n.t.kind, float(set_.force)) : power::punchThrow(u.yaw, n.t.kind, float(set_.force));
                hit(p.session, p.instance, p.actor, n.t, v, slam ? 1.f - .5f * std::min(n.d / r, 1.f) : 1.f, nowMs, out);
            }
        }
        tell(p.instance, out);
    }
    /// One body: whose game pushes it, whether it may be hit at all, and what it costs.
    void hit(const std::string &session, const std::string &instance, std::uint64_t actor, const Target &t, power::Vec v, float part, std::uint64_t nowMs, power::MoveImpact &out) {
        if (safe(instance, t.x, t.y, t.z)) return;
        power::MoveHit h{t.entity, 0, t.kind, v.x, v.y, v.z, 1800, 0};
        if (t.kind == BodyKind::player) {
            if (!hooks_.knows(t.owner)) return;  // an older client cannot be thrown, so it is left alone altogether
            if (const auto r = rest_.find(t.owner); r != rest_.end() && nowMs < r->second) return;
            if (!hooks_.strike(session, t.owner, int(std::lround(set_.damagePlayers * part)))) return;
            rest_[t.owner] = nowMs + restMs;
            pushed_[t.owner] = {nowMs + pushedMs, std::hypot(v.x, v.y, v.z)};
            h.by = t.entity;
        } else {
            h.by = pusherOf(hooks_, session, actor, t);
            if (!h.by) return;
            if (t.kind == BodyKind::person) h.damage = std::uint32_t(std::lround(set_.damagePeople * part));
        }
        ++hits;
        out.hits.push_back(h);
        hooks_.landed(Value::map({{"session", Value(session)}, {"power", Value(std::string("strength"))}, {"entity", Value(std::int64_t(t.entity))},
                                  {"kind", Value(std::string(t.kind == BodyKind::car ? "car" : t.kind == BodyKind::player ? "player" : "person"))},
                                  {"victim", t.kind == BodyKind::player ? Value(t.owner) : Value()}}));
    }
    /// A thrown car or person sends off what it runs into on its way. False: it has come to rest.
    bool follow(Flight &f, std::uint64_t nowMs) {
        const auto t = hooks_.find(f.entity);
        const std::uint64_t age = nowMs - f.sinceMs;
        if (!t || age > flightMs) return false;
        const float speed = std::hypot(t->vx, t->vy, t->vz);
        if (speed >= 5.f) f.moved = true;
        else if (f.moved || age > 1500) return false;
        const power::Vec from = f.at, to{t->x, t->y, t->z};
        f.at = to;
        if (!f.moved || f.hit.size() > 8) return true;
        const float reach = f.kind == BodyKind::car ? 2.8f : 1.4f;
        const float path = std::hypot(to.x - from.x, to.y - from.y, to.z - from.z);
        if (path > 60.f) return true;  // it was put somewhere else, not thrown there
        power::MoveImpact out{0, f.actor, Move::hurl, 0, to.x, to.y, to.z, 0, {}};
        for (const auto &b : hooks_.around(f.instance, (from.x + to.x) / 2, (from.y + to.y) / 2, (from.z + to.z) / 2, path / 2 + reach + 1)) {
            if (f.hit.count(b.entity) || !wants(b.kind) || heldBySomebody(b.entity) || (b.entity == f.actor && age < 1500)) continue;
            float s = 0;
            if (path > .01f) s = std::clamp(((b.x - from.x) * (to.x - from.x) + (b.y - from.y) * (to.y - from.y) + (b.z - from.z) * (to.z - from.z)) / (path * path), 0.f, 1.f);
            const float d = std::hypot(from.x + (to.x - from.x) * s - b.x, from.y + (to.y - from.y) * s - b.y, from.z + (to.z - from.z) * s - b.z);
            if (d > reach + (b.kind == BodyKind::car ? 1.5f : 0.f)) continue;
            f.hit.insert(b.entity);
            if (b.entity == f.actor) continue;  // nobody is hurt by what it threw itself
            const auto v = power::capped({t->vx * .6f, t->vy * .6f, std::max(t->vz * .3f, 0.f) + 3.f}, b.kind == BodyKind::car ? power::maxCarMps : power::maxPersonMps);
            hit(f.session, f.instance, f.actor, b, v, f.kind == BodyKind::car ? 1.f : .5f, nowMs, out);
        }
        if (!out.hits.empty()) {
            out.id = ++nextId_;
            tell(f.instance, out);
        }
        return true;
    }

    void tell(const std::string &instance, const power::MoveStart &s) {
        const Value v = Value::map({{"id", Value(std::int64_t(s.id))}, {"move", Value(std::int64_t(s.move))}, {"flags", Value(std::int64_t(s.flags))},
                                    {"entity", Value(std::int64_t(s.actor))}, {"target", Value(std::int64_t(s.target))}, {"x", Value(round2(s.x))},
                                    {"y", Value(round2(s.y))}, {"z", Value(round2(s.z))}, {"yaw", Value(round2(s.yaw))}, {"in_ms", Value(std::int64_t(s.inMs))},
                                    {"serial", Value(std::int64_t(s.serial))}});
        for (const auto &who : hooks_.audience(instance, s.x, s.y, s.z)) hooks_.notice(who, "sixm.powers.move", v);
    }
    void tell(const std::string &instance, const power::MoveImpact &i) {
        const Value v = wire(i);
        for (const auto &who : hooks_.audience(instance, i.x, i.y, i.z)) hooks_.notice(who, "sixm.powers.impact", v);
    }
};
}  // namespace sixm::powers
