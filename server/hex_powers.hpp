#pragma once
// The hexlord's powers on the server (shared/hex_power.hpp, docs/developers/POWERS.md): a client asks, with the point its
// own screen is on, and this decides whether it happens, whom it hits and who is told. No client decides that it hit,
// held or removed anybody.
//
// Never hit: whom super strength never hits either (server/power_moves.hpp), and a player whose client does not know these
// powers. A cage holds the street's people and cars; players only where the owner says so ([powers.hex] cage_players). A
// request that does not hold costs nothing but itself: no kick, no strike.
//
// What lasts is kept as a list of things; each client is told what is near it and of its instance, the same for one that
// was there, one that comes near and one that joins. A thing ends with its hero.
//
// HexBook has no clock, socket or world of its own (tests/hex_power_tests.cpp).
#include "shared/hex_power.hpp"
#include "shared/power_beam.hpp"
#include "server/power_moves.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace sixm::powers {
using hex::Shown;
using hex::Spell;

struct HexHooks {
    /// Those of super strength: `knows` and `audience` count only clients with hexCapability; `may` is not used.
    MoveHooks street;
    std::function<bool(const std::string &session, std::uint16_t power)> may;  ///< has it, alive, in the world, in no arena
    std::function<std::uint32_t(const std::string &session)> glow;
    std::function<std::vector<std::string>()> viewers;                         ///< every session with hexCapability
    std::function<bool(const std::string &instance, float x, float y, float z)> safe;
    std::function<bool(std::uint64_t entity)> held;                            ///< over somebody's head
    std::function<bool(const std::string &session)> holding;                   ///< has something over its head
    std::function<bool(std::uint64_t entity)> banish;                          ///< takes a person off the street. False: it is not there any more
    std::function<void(const std::string &session, const std::string &instance, power::Vec to, float yaw)> ahead;  ///< a gate opened: fill the street there
    std::function<void(Value)> changed;                                        ///< powers.changed
};

class HexBook {
  public:
    static constexpr std::uint32_t coolSlackMs = 400, syncMs = 100, membersMs = 250, struckMs = 100, stormRestMs = 1200;
    static constexpr unsigned mostAsks = 15;           ///< a second; more are dropped unread
    static constexpr float energySlack = 3.f, trustM = 6.f, latencyM = 2.f, lateM = .35f, leaveM = 3.f;
    static constexpr float zeroBlow = 8.f;             ///< what a blow that hurts nobody costs a ward

    HexBook(Hex settings, HexHooks hooks) : set_(settings), hooks_(std::move(hooks)) {}

    /// The reason it is refused, "" when it happened.
    std::string use(const std::string &session, const hex::Ask &a, std::uint64_t nowMs) {
        Caster &c = casters_[session];
        if (nowMs - c.windowMs >= 1000) c.windowMs = nowMs, c.asks = 0;
        if (++c.asks > mostAsks) return "too-many";
        if (a.spell == Spell::struck) {  // its own street people, in its own game: only its own ward can lose by it
            (void)absorb(session, int(std::lround(a.amount)), "", nowMs);
            return "";
        }
        std::uint32_t left = 0;
        const std::string why = begin(session, c, a, nowMs, left);
        if (!why.empty()) {
            ++refused;
            hooks_.street.notice(session, "sixm.hex.refused",
                                 Value::map({{"serial", Value(std::int64_t(a.serial))}, {"why", Value(why)}, {"left_ms", Value(std::int64_t(left))}}));
        }
        tellOwn(session, nowMs);
        return why;
    }

    /// Every server tick.
    void step(std::uint64_t nowMs) {
        auras(nowMs);
        for (std::size_t i = 0; i < things_.size();) {
            if (const auto how = run(things_[i], nowMs)) end(i, *how, nowMs);
            else ++i;
        }
        std::erase_if(rest_, [&](const auto &r) { return r.second <= nowMs; });
        if (nowMs - syncedMs_ >= syncMs) sync(nowMs);
    }

    /// A blow on this player. True: its ward took it, also the one that breaks the ward.
    bool absorb(const std::string &session, int damage, const std::string &from, std::uint64_t nowMs) {
        const auto i = thingOf(session, Shown::ward);
        if (!i) return false;
        Thing &w = things_[*i];
        w.left -= damage > 0 ? float(damage) : zeroBlow;
        ++struck;
        if (w.left <= 0) return end(*i, hex::Ended::broken, nowMs), true;
        w.t.share = w.left / float(set_.ward);
        if (nowMs - w.struckMs < struckMs) return w.changed = true, true;  // many small blows: its share goes out with the next sync
        w.struckMs = nowMs;
        const auto a = hooks_.street.actor(from.empty() ? session : from);
        const Value v = Value::map({{"id", id(w.t.id)}, {"entity", id(w.t.actor)}, {"x", Value(round2(a ? a->x : 0))}, {"y", Value(round2(a ? a->y : 0))},
                                    {"z", Value(round2(a ? a->z : 0))}, {"share", Value(round2(w.t.share))}});
        for (const auto &[viewer, has] : told_)
            if (has.count(w.t.id)) hooks_.street.notice(viewer, "sixm.hex.struck", v);
        return true;
    }
    bool warded(const std::string &session) const { return thingOf(session, Shown::ward).has_value(); }

    /// The player's game stands at the exit of its gate: true once, and the player is taken there at once.
    bool stepped(const std::string &session, float x, float y, float z, std::uint64_t nowMs) {
        const auto it = casters_.find(session);
        if (it == casters_.end() || !it->second.passUntil) return false;
        Caster &c = it->second;
        if (nowMs > c.passUntil) return c.passUntil = 0, false;
        const float out = std::hypot(x - c.passTo.x, y - c.passTo.y), in = std::hypot(x - c.passFrom.x, y - c.passFrom.y, z - c.passFrom.z);
        // The ground there is the game's own: what the screen showed may have been a little above or below it.
        if (out > hex::gateExitM || std::abs(z - c.passTo.z) > 2 * hex::gateExitM || in <= std::hypot(out, z - c.passTo.z)) return false;
        const auto a = hooks_.street.actor(session);
        c.passUntil = 0;
        return a && a->instance == c.passInstance;
    }
    void forget(const std::string &session, std::uint64_t nowMs) {
        told_.erase(session);
        for (std::size_t i = 0; i < things_.size();)
            if (things_[i].session == session) end(i, hex::Ended::gone, nowMs);
            else ++i;
        casters_.erase(session);
        rest_.erase(session);
    }
    std::uint64_t casts{}, refused{}, hits{}, struck{}, banished{};
    std::size_t things() const { return things_.size(); }

    // ---- the notices ----
    static Value wire(const hex::Bolt &b) {
        Value::Array list;
        for (const auto &h : b.hits)
            list.push_back(Value::map({{"entity", id(h.entity)}, {"by", id(h.by)}, {"kind", Value(std::int64_t(h.kind))}, {"x", Value(round2(h.x))}, {"y", Value(round2(h.y))},
                                       {"z", Value(round2(h.z))}, {"vx", Value(round2(h.vx))}, {"vy", Value(round2(h.vy))}, {"vz", Value(round2(h.vz))},
                                       {"ms", Value(std::int64_t(h.ms))}, {"damage", Value(std::int64_t(h.damage))}}));
        return Value::map({{"id", id(b.id)}, {"entity", id(b.actor)}, {"storm", id(b.storm)}, {"serial", Value(std::int64_t(b.serial))}, {"glow", Value(std::int64_t(b.glow))},
                           {"x", Value(round2(b.x))}, {"y", Value(round2(b.y))}, {"z", Value(round2(b.z))}, {"hits", Value(std::move(list))}});
    }
    static Value wire(const Shown &t) {
        Value::Array members;
        for (const auto m : t.members) members.push_back(id(m));
        return Value::map({{"id", id(t.id)}, {"entity", id(t.actor)}, {"kind", Value(std::int64_t(t.kind))}, {"serial", Value(std::int64_t(t.serial))},
                           {"glow", Value(std::int64_t(t.glow))}, {"since_ms", Value(std::int64_t(t.sinceMs))}, {"left_ms", Value(std::int64_t(t.leftMs))},
                           {"x", Value(round2(t.x))}, {"y", Value(round2(t.y))}, {"z", Value(round2(t.z))}, {"yaw", Value(round2(t.yaw))},
                           {"tx", Value(round2(t.tx))}, {"ty", Value(round2(t.ty))}, {"tz", Value(round2(t.tz))}, {"r", Value(round2(t.radius))},
                           {"share", Value(round2(t.share))}, {"members", Value(std::move(members))}});
    }

  private:
    struct Caster {
        hex::Energy energy;
        std::array<std::uint64_t, hex::spells> readyMs{};
        std::uint64_t windowMs{};
        unsigned asks{};
        std::uint64_t passUntil{};  ///< a gate it has not stepped through yet
        power::Vec passFrom{}, passTo{};
        std::string passInstance;
    };
    struct Thing {
        Shown t;                        ///< its since and left are worked out when it is told
        std::string session, instance;
        std::uint64_t fromMs{}, untilMs{};  ///< untilMs 0: until it is ended
        std::uint32_t rev{1};
        bool changed{};
        float left{};                   ///< a ward: points
        std::uint64_t struckMs{}, nextMs{};
        std::uint32_t strokes{};
        bool done{};                    ///< a banishing: the person is gone
        std::map<std::uint64_t, std::uint64_t> resting;  ///< a storm: who was struck, until when
    };
    Hex set_;
    HexHooks hooks_;
    std::vector<Thing> things_;
    std::map<std::string, Caster> casters_;
    std::map<std::string, std::map<std::uint64_t, std::uint32_t>> told_;  ///< viewer -> thing -> the revision it has
    std::map<std::string, std::uint64_t> rest_;                          ///< player -> not thrown down again before
    std::uint64_t nextId_{std::uint64_t(1) << 42}, syncedMs_{};          ///< apart from the moves', the beams' and the blasts' numbers

    static double round2(float v) { return std::round(double(v) * 100) / 100; }
    static Value id(std::uint64_t v) { return Value(std::int64_t(v)); }
    static const char *nameOf(Shown::Kind k) {
        return k == Shown::ward ? "ward" : k == Shown::cage ? "cage" : k == Shown::gate ? "gate" : k == Shown::storm ? "storm" : k == Shown::banish ? "banish" : "";
    }
    static std::uint16_t powerOf(Shown::Kind k) {
        return k == Shown::ward ? power::ward : k == Shown::cage ? power::cage : k == Shown::gate ? power::gate : k == Shown::storm ? power::storm : k == Shown::banish ? power::banish : power::hexPowers;
    }
    bool wants(BodyKind k) const { return k == BodyKind::car ? set_.cars : k == BodyKind::player ? set_.players : set_.people; }
    std::optional<std::size_t> thingOf(const std::string &session, Shown::Kind k) const {
        for (std::size_t i = 0; i < things_.size(); ++i)
            if (things_[i].session == session && things_[i].t.kind == k) return i;
        return std::nullopt;
    }

    std::string begin(const std::string &session, Caster &c, const hex::Ask &q, std::uint64_t nowMs, std::uint32_t &left) {
        const auto bit = hex::bitOf(q.spell);
        if (!(set_.on & bit)) return "off";
        if (!hooks_.may(session, bit)) return "no-power";
        const auto a = hooks_.street.actor(session);
        if (!a) return "not-ready";
        if (!a->onFoot) return "in-a-car";
        if (q.spell == Spell::ward)
            if (const auto up = thingOf(session, Shown::ward)) return end(*up, hex::Ended::away, nowMs), sync(nowMs), "";
        if (q.spell != Spell::ward && hooks_.holding(session)) return "hands-full";
        const auto slot = hex::slotOf(q.spell);
        if (nowMs + coolSlackMs < c.readyMs[slot]) return left = std::uint32_t(c.readyMs[slot] - nowMs), "too-soon";
        if (const float missing = hex::costOf(q.spell) - energySlack - c.energy.at(nowMs); missing > 0)
            return left = std::uint32_t(missing / hex::energyPerS * 1000) + 1, "no-energy";

        // Its own word on where it stands, when that fits what the server saw a moment ago.
        power::Vec at{q.x, q.y, q.z};
        if (std::hypot(q.x - a->x, q.y - a->y, q.z - a->z) > trustM + a->speedMps * .6f) at = {a->x, a->y, a->z};
        const power::Vec to{q.tx, q.ty, q.tz};
        const float flat = std::hypot(to.x - at.x, to.y - at.y), far = std::hypot(flat, to.z - at.z);
        const bool harms = q.spell == Spell::bolt || q.spell == Spell::cage || q.spell == Spell::storm || q.spell == Spell::banish;
        if (harms && hooks_.safe(a->instance, at.x, at.y, at.z)) return "safe-zone";

        Thing n;
        n.session = session, n.instance = a->instance;
        n.fromMs = nowMs;
        n.t.actor = a->entity, n.t.serial = q.serial, n.t.glow = hooks_.glow(session);
        n.t.x = at.x, n.t.y = at.y, n.t.z = at.z, n.t.yaw = q.yaw;
        std::uint32_t lasts = 0;
        switch (q.spell) {
        case Spell::bolt: bolt(session, *a, at, q, n.t.glow, nowMs); break;
        case Spell::ward:
            n.t.kind = Shown::ward, n.t.radius = hex::wardRadiusM, n.left = float(set_.ward), lasts = hex::wardMs;
            break;
        case Spell::cage:
            if (far > hex::cageRangeM + latencyM) return "too-far";
            if (hooks_.safe(a->instance, to.x, to.y, to.z)) return "safe-zone";
            n.t.kind = Shown::cage, n.t.radius = hex::cageRadiusM, lasts = hex::cageMs;
            n.t.x = to.x, n.t.y = to.y, n.t.z = to.z;
            catchThem(n, a->entity);
            break;
        case Spell::gate:
            if (far > float(set_.gateM) + latencyM) return "too-far";
            if (far < hex::gateLeastM) return "too-near";
            n.t.kind = Shown::gate, n.t.tx = to.x, n.t.ty = to.y, n.t.tz = to.z, lasts = hex::gateMs;
            c.passUntil = nowMs + hex::gatePassMs, c.passFrom = at, c.passTo = to, c.passInstance = a->instance;
            if (hooks_.ahead) hooks_.ahead(session, a->instance, to, q.yaw);
            break;
        case Spell::storm:
            if (far > hex::stormRangeM + latencyM) return "too-far";
            if (hooks_.safe(a->instance, to.x, to.y, to.z)) return "safe-zone";
            n.t.kind = Shown::storm, n.t.radius = hex::stormRadiusM, lasts = hex::stormMs, n.nextMs = nowMs + hex::stormEveryMs;
            n.t.x = to.x, n.t.y = to.y, n.t.z = to.z;
            break;
        case Spell::banish: {
            const auto t = lookedAt(*a, at, q, hex::banishRangeM);
            if (!t || t->kind != BodyKind::person || !set_.people || hooks_.held(t->entity)) return "nobody-there";
            if (hooks_.safe(a->instance, t->x, t->y, t->z)) return "safe-zone";
            // Two heroes at one person: the first has it.
            if (std::any_of(things_.begin(), things_.end(), [&](const Thing &o) { return o.t.kind == Shown::banish && !o.t.members.empty() && o.t.members[0] == t->entity; })) return "nobody-there";
            n.t.kind = Shown::banish, n.t.members = {t->entity}, lasts = hex::banishMs, n.nextMs = nowMs + hex::banishGoneMs;
            n.t.x = t->x, n.t.y = t->y, n.t.z = t->z;
            break;
        }
        default: return "off";
        }
        ++casts;
        (void)c.energy.take(hex::costOf(q.spell), nowMs, energySlack);
        c.readyMs[slot] = nowMs + hex::cooldownOf(q.spell) + (q.spell == Spell::ward ? lasts : 0);
        if (!lasts) return "";
        n.untilMs = nowMs + lasts;
        n.t.id = ++nextId_;
        things_.push_back(std::move(n));
        change(things_.back(), true);
        sync(nowMs);
        return "";
    }

    // ---- who is hit ----
    struct Line { power::Vec from, dir; float reach{}; };
    /// From the hand to the point on that player's screen. Its wall may be the body itself, so the line goes a metre on.
    static Line lineOf(power::Vec at, const hex::Ask &q, float most) {
        const power::Vec from{at.x, at.y, at.z + hex::handM};
        const power::Vec d{q.tx - from.x, q.ty - from.y, q.tz - from.z};
        const float far = std::hypot(d.x, d.y, d.z);
        if (far < .5f) return {from, power::along(q.yaw, q.pitch), most};
        return {from, {d.x / far, d.y / far, d.z / far}, std::min(far + 1.f, most)};
    }
    std::optional<Target> lookedAt(const Actor &a, power::Vec at, const hex::Ask &q, float most) const {
        const Line l = lineOf(at, q, most);
        const float late = lateM + a.speedMps * .1f + float(std::min<std::uint32_t>(a.rttMs, 500)) * .0005f, half = l.reach / 2;
        std::optional<Target> best;
        float bestAt = 1e9f;
        for (const auto &t : hooks_.street.around(a.instance, l.from.x + l.dir.x * half, l.from.y + l.dir.y * half, l.from.z + l.dir.z * half, half + 4)) {
            if (t.entity == a.entity) continue;
            const auto d = power::beamMeets(l.from, l.dir, l.reach, {t.entity, t.kind, t.x, t.y, t.z}, late + std::hypot(t.vx, t.vy) * .2f);
            if (d && *d < bestAt) bestAt = *d, best = t;
        }
        return best;
    }
    void bolt(const std::string &session, const Actor &a, power::Vec at, const hex::Ask &q, std::uint32_t glow, std::uint64_t nowMs) {
        hex::Bolt b;
        b.id = ++nextId_;
        b.actor = a.entity, b.serial = q.serial, b.glow = glow;
        const Line l = lineOf(at, q, hex::boltRangeM);
        const float go = std::min(l.reach, std::hypot(q.tx - l.from.x, q.ty - l.from.y, q.tz - l.from.z));  // the point itself, not the metre behind it
        const float reach = go < .5f ? l.reach : go;
        b.x = l.from.x + l.dir.x * reach, b.y = l.from.y + l.dir.y * reach, b.z = l.from.z + l.dir.z * reach;
        if (const auto first = lookedAt(a, at, q, hex::boltRangeM)) {
            b.x = first->x, b.y = first->y, b.z = first->z;  // the first body stops it, also one it may not harm
            if (hit(session, a, *first, l.dir, hex::boltShare[0], "bolt", nowMs, b)) jumpOn(session, a, *first, nowMs, b);
        }
        tell(a.instance, b);
    }
    /// From a body that was hit to the nearest one it has not hit yet, and on from there.
    void jumpOn(const std::string &session, const Actor &a, Target from, std::uint64_t nowMs, hex::Bolt &b) {
        std::vector<std::uint64_t> tried{from.entity, a.entity};
        while (b.hits.size() < hex::boltHits) {
            struct Near { float d; Target t; };
            std::vector<Near> near;
            for (auto &t : hooks_.street.around(a.instance, from.x, from.y, from.z, hex::boltJumpM))
                if (std::find(tried.begin(), tried.end(), t.entity) == tried.end())
                    near.push_back({std::hypot(t.x - from.x, t.y - from.y, t.z - from.z), std::move(t)});
            std::sort(near.begin(), near.end(), [](const Near &l, const Near &r) { return l.d != r.d ? l.d < r.d : l.t.entity < r.t.entity; });
            bool went = false;
            for (const auto &n : near) {
                tried.push_back(n.t.entity);
                const float d = std::max(n.d, .1f);
                if (!hit(session, a, n.t, {(n.t.x - from.x) / d, (n.t.y - from.y) / d, 0}, hex::boltShare[b.hits.size()], "bolt", nowMs, b)) continue;
                from = n.t;
                went = true;
                break;
            }
            if (!went) return;
        }
    }
    /// One body: whether it may be hit at all, whose game shows it, and what it costs.
    bool hit(const std::string &session, const Actor &a, const Target &t, power::Vec way, float part, const char *power, std::uint64_t nowMs, hex::Bolt &b) {
        if (!wants(t.kind) || hooks_.held(t.entity) || hooks_.safe(a.instance, t.x, t.y, t.z)) return false;
        const bool car = t.kind == BodyKind::car, player = t.kind == BodyKind::player;
        const float push = car ? 3.f : 4.5f, up = car ? 1.5f : 2.5f;
        hex::BoltHit h{t.entity, 0, t.kind, t.x, t.y, t.z, way.x * push * part, way.y * push * part, up * part, car ? 0u : hex::boltLieMs, 0};
        if (player) {
            if (!hooks_.street.knows(t.owner) || !hooks_.street.strike(session, t.owner, int(std::lround(set_.damagePlayers * part)))) return false;
            h.by = t.entity;
            if (rest_.count(t.owner)) h.vx = h.vy = h.vz = 0, h.ms = 0;  // hurt, but it keeps its feet: nobody is held down by bolt after bolt
            else rest_[t.owner] = nowMs + hex::boltRestMs;
        } else {
            h.by = pusherOf(hooks_.street, session, a.entity, t);
            if (!h.by) return false;
            h.damage = std::uint32_t(std::lround((car ? set_.damageCars : set_.damagePeople) * part));
        }
        ++hits;
        b.hits.push_back(h);
        landed(session, t, power);
        return true;
    }
    void landed(const std::string &session, const Target &t, const char *power) {
        hooks_.street.landed(Value::map({{"session", Value(session)}, {"power", Value(std::string(power))}, {"entity", id(t.entity)},
                                         {"kind", Value(std::string(t.kind == BodyKind::car ? "car" : t.kind == BodyKind::player ? "player" : "person"))},
                                         {"victim", t.kind == BodyKind::player ? Value(t.owner) : Value()}}));
    }

    // ---- the cage ----
    static bool inside(const Shown &c, float x, float y, float z, float more = 0) {
        return std::hypot(x - c.x, y - c.y) <= c.radius + more && std::abs(z - c.z) <= hex::cageHeightM + more;
    }
    /// A game that knows cages runs this body for as long as one stands: its own, or the hero's.
    bool runs(const std::string &session, const Target &t, std::uint64_t ms) {
        if (!t.owner.empty() && hooks_.street.knows(t.owner)) {
            (void)hooks_.street.take(t.owner, t.entity, std::uint32_t(ms));  // so that it is not handed on; it is held also when somebody's claim is on it
            return true;
        }
        return hooks_.street.take(session, t.entity, std::uint32_t(ms));
    }
    void catchThem(Thing &n, std::uint64_t self) {
        struct Near { float d; Target t; };
        std::vector<Near> near;
        for (auto &t : hooks_.street.around(n.instance, n.t.x, n.t.y, n.t.z, n.t.radius + hex::cageHeightM))
            if (t.entity != self && inside(n.t, t.x, t.y, t.z)) near.push_back({std::hypot(t.x - n.t.x, t.y - n.t.y), std::move(t)});
        std::sort(near.begin(), near.end(), [](const Near &l, const Near &r) { return l.d != r.d ? l.d < r.d : l.t.entity < r.t.entity; });
        for (const auto &[d, t] : near) {
            if (n.t.members.size() >= hex::cageMost) break;
            if (hooks_.held(t.entity) || hooks_.safe(n.instance, t.x, t.y, t.z)) continue;
            if (t.kind == BodyKind::player) {
                if (!set_.cagePlayers || !hooks_.street.knows(t.owner) || !hooks_.street.strike(n.session, t.owner, 0)) continue;
            } else if (!wants(t.kind) || !runs(n.session, t, hex::cageMs + 500)) continue;
            n.t.members.push_back(t.entity);
        }
    }
    /// Whoever died, was lifted, got a player at the wheel or is outside after all is let go: nobody is ever put back in.
    void keep(Thing &n, std::uint64_t nowMs) {
        const auto before = n.t.members.size();
        std::vector<Target> around;
        if (set_.cagePlayers) around = hooks_.street.around(n.instance, n.t.x, n.t.y, n.t.z, n.t.radius + hex::cageHeightM + 2 * leaveM);
        std::erase_if(n.t.members, [&](std::uint64_t e) {
            auto t = hooks_.street.find(e);
            if (!t)
                for (const auto &p : around)
                    if (p.entity == e && p.kind == BodyKind::player) t = p;
            if (!t || hooks_.held(e) || !inside(n.t, t->x, t->y, t->z, leaveM)) return true;
            return t->kind != BodyKind::player && (t->owner.empty() || !hooks_.street.knows(t->owner)) && !runs(n.session, *t, n.untilMs - nowMs + 500);
        });
        if (n.t.members.size() != before) n.changed = true;
    }

    // ---- the storm ----
    /// Numbers that need not be good, only different on every stroke and the same in a test.
    static std::uint64_t mix(std::uint64_t v) {
        v += 0x9E3779B97F4A7C15ull;
        v = (v ^ (v >> 30)) * 0xBF58476D1CE4E5B9ull;
        v = (v ^ (v >> 27)) * 0x94D049BB133111EBull;
        return v ^ (v >> 31);
    }
    void stroke(Thing &n, const Actor &a, std::uint64_t nowMs) {
        const std::uint64_t r = mix(n.t.id * 1000 + ++n.strokes);
        const float turn = float(r % 3600) * .001745329f, out = n.t.radius * std::sqrt(float((r >> 16) % 1000) / 1000.f);
        hex::Bolt b;
        b.id = ++nextId_;
        b.actor = n.t.actor, b.storm = n.t.id, b.glow = n.t.glow;
        b.x = n.t.x + std::sin(turn) * out, b.y = n.t.y + std::cos(turn) * out, b.z = n.t.z;
        std::erase_if(n.resting, [&](const auto &e) { return e.second <= nowMs; });
        if (n.strokes % 3) {  // two of three look for somebody
            std::vector<Target> in;
            for (auto &t : hooks_.street.around(n.instance, n.t.x, n.t.y, n.t.z, n.t.radius + hex::cageHeightM))
                if (t.entity != n.t.actor && !n.resting.count(t.entity) && std::hypot(t.x - n.t.x, t.y - n.t.y) <= n.t.radius) in.push_back(std::move(t));
            std::sort(in.begin(), in.end(), [](const Target &l, const Target &r2) { return l.entity < r2.entity; });
            for (std::size_t k = 0; k < in.size(); ++k) {
                const auto &t = in[(std::size_t(r >> 32) + k) % in.size()];
                const float dx = t.x - n.t.x, dy = t.y - n.t.y, d = std::max(std::hypot(dx, dy), .1f);
                if (!hit(n.session, a, t, {dx / d, dy / d, 0}, hex::boltShare[1], "storm", nowMs, b)) continue;
                n.resting[t.entity] = nowMs + stormRestMs;
                b.x = t.x, b.y = t.y, b.z = t.z;
                break;
            }
        }
        tell(n.instance, b);
    }

    // ---- what lasts ----
    void auras(std::uint64_t nowMs) {
        for (const auto &s : hooks_.viewers()) {
            if (!hooks_.may(s, power::hexPowers)) continue;
            const auto up = thingOf(s, Shown::aura);
            const std::uint32_t glow = hooks_.glow(s);
            if (up) {
                if (things_[*up].t.glow != glow) things_[*up].t.glow = glow, things_[*up].changed = true;
                continue;
            }
            const auto a = hooks_.street.actor(s);
            if (!a) continue;
            Thing n;
            n.session = s, n.instance = a->instance, n.fromMs = nowMs;
            n.t.id = ++nextId_, n.t.actor = a->entity, n.t.kind = Shown::aura, n.t.glow = glow;
            things_.push_back(std::move(n));
        }
    }
    std::optional<hex::Ended::How> run(Thing &n, std::uint64_t nowMs) {
        const auto a = hooks_.street.actor(n.session);
        if (!a || a->entity != n.t.actor || a->instance != n.instance || !hooks_.may(n.session, powerOf(n.t.kind))) return hex::Ended::gone;
        if (n.t.kind == Shown::aura || n.t.kind == Shown::ward) {
            n.t.x = a->x, n.t.y = a->y, n.t.z = a->z;
            if (n.t.kind == Shown::ward && !a->onFoot) return hex::Ended::away;
        }
        if (n.untilMs && nowMs >= n.untilMs) return hex::Ended::over;
        if (n.t.kind == Shown::cage && nowMs >= n.nextMs) n.nextMs = nowMs + membersMs, keep(n, nowMs);
        if (n.t.kind == Shown::storm && nowMs >= n.nextMs) {
            n.nextMs = std::max(n.nextMs + hex::stormEveryMs, nowMs + hex::stormEveryMs / 2);  // none made up for a tick the server missed
            // A stroke may break a ward, which takes that out of things_ and moves what is behind it: work on a copy.
            const auto me = n.t.id;
            Thing storm = n;
            stroke(storm, *a, nowMs);
            for (auto &o : things_)
                if (o.t.id == me) o = std::move(storm);
            return std::nullopt;
        }
        if (n.t.kind == Shown::banish && !n.done && nowMs >= n.nextMs) {
            n.done = true;
            const auto t = hooks_.street.find(n.t.members[0]);
            if (t && !hooks_.held(t->entity) && hooks_.banish(t->entity)) ++banished, landed(n.session, *t, "banish");
        }
        return std::nullopt;
    }
    void change(const Thing &n, bool on) {
        if (n.t.kind != Shown::aura)
            hooks_.changed(Value::map({{"session", Value(n.session)}, {"power", Value(std::string(nameOf(n.t.kind)))}, {"active", Value(on)}}));
    }
    void end(std::size_t i, hex::Ended::How how, std::uint64_t nowMs) {
        const Thing n = std::move(things_[i]);
        things_.erase(things_.begin() + std::ptrdiff_t(i));
        for (auto &[viewer, has] : told_)
            if (has.erase(n.t.id)) tellEnd(viewer, n.t.id, n.t.actor, n.t.kind, how);
        if (n.t.kind == Shown::ward) {
            if (const auto c = casters_.find(n.session); c != casters_.end()) {
                c->second.readyMs[hex::slotOf(Spell::ward)] = nowMs + hex::cooldownOf(Spell::ward);
                tellOwn(n.session, nowMs);
            }
        }
        change(n, false);
    }

    // ---- who is told ----
    void tell(const std::string &instance, const hex::Bolt &b) {
        const Value v = wire(b);
        for (const auto &who : hooks_.street.audience(instance, b.x, b.y, b.z)) hooks_.street.notice(who, "sixm.hex.bolt", v);
    }
    void tellEnd(const std::string &viewer, std::uint64_t thing, std::uint64_t actor, Shown::Kind k, hex::Ended::How how) {
        hooks_.street.notice(viewer, "sixm.hex.end", Value::map({{"id", id(thing)}, {"entity", id(actor)}, {"kind", Value(std::int64_t(k))}, {"how", Value(std::int64_t(how))}}));
    }
    void tellOwn(const std::string &session, std::uint64_t nowMs) {
        const auto it = casters_.find(session);
        if (it == casters_.end()) return;
        Value::Array cooling;
        for (const auto r : it->second.readyMs) cooling.push_back(Value(std::int64_t(r > nowMs ? r - nowMs : 0)));
        hooks_.street.notice(session, "sixm.hex.own", Value::map({{"energy", Value(round2(it->second.energy.at(nowMs)))}, {"cooling_ms", Value(std::move(cooling))}}));
    }
    /// Every viewer gets what is near it and it does not have, and loses what is not near it any more.
    void sync(std::uint64_t nowMs) {
        syncedMs_ = nowMs;
        for (auto &n : things_)
            if (n.changed) ++n.rev, n.changed = false;
        const auto viewers = hooks_.viewers();
        std::erase_if(told_, [&](const auto &t) { return std::find(viewers.begin(), viewers.end(), t.first) == viewers.end(); });
        for (const auto &v : viewers) {
            const auto a = hooks_.street.actor(v);
            auto &has = told_[v];
            if (!a) continue;  // between two bodies: what it has stays, and what ends is told all the same
            for (const auto &n : things_) {
                const auto had = has.find(n.t.id);
                float d = std::hypot(n.t.x - a->x, n.t.y - a->y, n.t.z - a->z);
                if (n.t.kind == Shown::gate) d = std::min(d, std::hypot(n.t.tx - a->x, n.t.ty - a->y, n.t.tz - a->z));
                const bool near = n.session == v || (n.instance == a->instance && d <= hex::viewM + (had != has.end() ? 20.f : 0.f));
                if (!near) {
                    if (had != has.end()) has.erase(had), tellEnd(v, n.t.id, n.t.actor, n.t.kind, hex::Ended::gone);
                    continue;
                }
                if (had != has.end() && had->second == n.rev) continue;
                has[n.t.id] = n.rev;
                Shown t = n.t;
                t.sinceMs = std::uint32_t(std::min<std::uint64_t>(nowMs - n.fromMs, 0xFFFFFFFFull));
                t.leftMs = n.untilMs ? std::uint32_t(std::max<std::uint64_t>(n.untilMs > nowMs ? n.untilMs - nowMs : 0, 1)) : 0;
                if (n.session != v) t.serial = 0;
                hooks_.street.notice(v, "sixm.hex.show", wire(t));
            }
        }
    }
};
}  // namespace sixm::powers
