#pragma once
// Skyhook hoverbikes on the server (shared/hoverbike.hpp, shared/hover_rocket.hpp, docs/developers/HOVERBIKE.md): the
// [hoverbike] settings, each rider's rockets and flares, every rocket in the air, and the one decision what it hits.
//
// A rider's game asks to fire; it never says whom it hit. The server flies the rocket itself. The rider's game may only
// say that its rocket met a wall (the server knows no map), which ends the rocket early.
//
// Kind to a slow line: a cooldown is a running budget with fireSlackMs to spare, so requests that arrive bunched
// together all count; an origin or a direction that does not fit the bike is put right, not refused; the target is where
// that rider's screen showed it. A refused request costs nothing: no kick, no strike.
//
// Street cars and people (the server's own, server/population_world.hpp): a blast goes the way a hero's blow goes, with the
// same hooks and the same notice sixm.powers.impact (server/power_moves.hpp, Move::blast). The game that runs a body throws
// it; every game burns it for as long as the server said.
//
// RocketBook has no clock, socket or world of its own (tests/hover_rocket_tests.cpp).
#include "shared/hover_rocket.hpp"
#include "shared/hoverbike.hpp"
#include "server/power_moves.hpp"
#include <msix/scripting/value.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::hover {
using msix::script::Value;

struct Zone { double x{}, y{}, z{}, radius{}; };

/// [hoverbike] in gameplay.toml. Everything is off until enabled = true.
struct Settings {
    bool enabled{};
    double topSpeed{60};          ///< m/s with boost (15-75)
    int maxBikes{16};             ///< on the server at once (1-64)
    bool rockets{true}, homing{true}, flares{true};
    int rocketCount{20};          ///< carried (0-200)
    double cooldownS{1}, reloadS{30};  ///< between two rockets; from empty to full again, 0: only a resource refills
    double lockRangeM{300};
    int flareCount{20};
    double flareCooldownS{5}, flareS{4};  ///< between two drops; how long no rocket can lock the bike
    int damagePlayers{70}, damageVehicles{450};  ///< at the centre; a vehicle's engine has 1000. 0: harmless
    double blastM{6};
    bool streetCars{true}, streetPeople{true};  ///< the street's cars and people: hit, and its cars locked
    int damagePeople{200};        ///< a person on the street has 100-200
    double burnS{8}, throwForce{1};  ///< how long what stood near its middle burns, 0: not; how far bodies fly, 1 as designed
    double safeSpawnM{40};        ///< no rockets this near a spawn point
    std::vector<Zone> safe;

    std::uint8_t grantFlags() const {
        if (!enabled) return 0;
        const bool r = rockets && rocketCount > 0;
        return std::uint8_t(Grant::hover | (r ? Grant::rockets : 0) | (r && homing ? Grant::homing : 0) | (flares && flareCount > 0 ? Grant::flares : 0));
    }
};

inline std::optional<Settings> parseSettings(const Value &a, std::string &error) {
    Settings s;
    static const std::set<std::string_view> keys{"enabled", "top_speed_mps", "max_bikes", "rockets", "homing", "flares", "rocket_count", "cooldown_s", "reload_s",
                                                 "lock_range_m", "flare_count", "flare_cooldown_s", "flare_s", "damage_players", "damage_vehicles", "blast_m",
                                                 "safe_spawn_m", "safe", "street_cars", "street_people", "damage_people", "burn_s", "throw_force"};
    const auto known = [&](const Value &t, const std::set<std::string_view> &names) {
        if (!t.is_map()) return error = "expects a table", false;
        for (const auto &e : t.as_map())
            if (!names.count(e.key)) return error = "unknown field \"" + e.key.substr(0, 40) + "\"", false;
        return true;
    };
    const auto number = [&](const Value &t, const char *key, double lo, double hi, auto &out) {
        const Value *v = t.find(key);
        if (!v || v->is_nil()) return true;
        if (!v->is_number() || !std::isfinite(v->as_number()) || v->as_number() < lo || v->as_number() > hi) {
            char b[96];
            std::snprintf(b, sizeof b, "%s is %g-%g", key, lo, hi);
            return error = b, false;
        }
        out = static_cast<std::remove_reference_t<decltype(out)>>(v->as_number());
        return true;
    };
    const auto flag = [&](const char *key, bool &out) {
        const Value *v = a.find(key);
        if (!v || v->is_nil()) return true;
        if (!v->is_bool()) return error = std::string(key) + " is true or false", false;
        out = v->as_bool();
        return true;
    };
    if (!known(a, keys) || !flag("enabled", s.enabled) || !flag("rockets", s.rockets) || !flag("homing", s.homing) || !flag("flares", s.flares) ||
        !flag("street_cars", s.streetCars) || !flag("street_people", s.streetPeople) || !number(a, "damage_people", 0, 1000, s.damagePeople) ||
        !number(a, "burn_s", 0, 10, s.burnS) || !number(a, "throw_force", 0, 2, s.throwForce) ||
        !number(a, "top_speed_mps", 15, 75, s.topSpeed) || !number(a, "max_bikes", 1, 64, s.maxBikes) || !number(a, "rocket_count", 0, 200, s.rocketCount) ||
        !number(a, "cooldown_s", .25, 60, s.cooldownS) || !number(a, "reload_s", 0, 3600, s.reloadS) || !number(a, "lock_range_m", 0, 400, s.lockRangeM) ||
        !number(a, "flare_count", 0, 200, s.flareCount) || !number(a, "flare_cooldown_s", .5, 120, s.flareCooldownS) || !number(a, "flare_s", 0, 30, s.flareS) ||
        !number(a, "damage_players", 0, 1000, s.damagePlayers) || !number(a, "damage_vehicles", 0, 1000, s.damageVehicles) ||
        !number(a, "blast_m", 1, 15, s.blastM) || !number(a, "safe_spawn_m", 0, 500, s.safeSpawnM))
        return std::nullopt;
    if (const Value *v = a.find("safe"); v && !v->is_nil()) {
        if (!v->is_array() || v->as_array().size() > 64) return error = "[[hoverbike.safe]] is a list of up to 64 {x, y, z, radius}", std::nullopt;
        for (const Value &p : v->as_array()) {
            Zone z{1e9, 1e9, 1e9, 0};
            if (!known(p, {"x", "y", "z", "radius"}) || !number(p, "x", -1e5, 1e5, z.x) || !number(p, "y", -1e5, 1e5, z.y) || !number(p, "z", -1e4, 1e4, z.z) ||
                !number(p, "radius", 1, 2000, z.radius) || z.x > 1e8 || z.y > 1e8 || z.z > 1e8 || z.radius < 1)
                return error = "[[hoverbike.safe]] is {x, y, z, radius = 1-2000}", std::nullopt;
            s.safe.push_back(z);
        }
    }
    return s;
}

/// The hoverbike a session drives now.
struct Rider {
    std::uint64_t bike{};
    std::string instance;
    Vec at{}, going{};
    float heading{}, pitch{};  ///< degrees, server frame
    std::uint8_t may{};        ///< Grant flags
    std::uint32_t rttMs{};
};
/// Something a rocket could hit.
struct Mark {
    std::uint64_t entity{};
    bool vehicle{};
    Vec at{}, going{};
    double radius{1};
    std::vector<std::string> people;  ///< the player itself, or everyone in the vehicle
    bool street{};                    ///< a street car, or a person on the street
};
struct Hooks {
    std::function<std::optional<Rider>(const std::string &session)> rider;
    /// Every player on foot and every vehicle of an instance, vehicles where they were `agoMs` ago.
    std::function<std::vector<Mark>(const std::string &instance, double agoMs)> marks;
    /// Hurts a player as combat does. False: this one may not be hit by that one now.
    std::function<bool(const std::string &attacker, const std::string &victim, int damage)> strike;
    /// Sessions of an instance within `radius` whose client knows hoverbikes.
    std::function<std::vector<std::string>(const std::string &instance, const Vec &at, double radius)> audience;
    std::function<void(const std::string &session, const char *name, Value)> notice;
    std::function<void(const char *event, Value)> emit;  ///< hoverbike.fired, hoverbike.hit
    /// The street, as super strength has it: around, find, take, knows, actor and audience are used. Without them there is none.
    powers::MoveHooks street;
    /// Something exploded: the police's business, if this server has that on and somebody saw it (server/combat.cpp).
    std::function<void(const std::string &session, const std::string &instance, const Vec &at)> crime;
};

class RocketBook {
  public:
    static constexpr std::uint32_t fireSlackMs = 600, wallGraceMs = 120, viewDelayMs = 150, mostDelayMs = 450;
    static constexpr double originSlackM = 8, aimSlackDeg = 40;
    static constexpr std::size_t mostRockets = 256, mostPerRider = 8;
    static constexpr double carRadius = 2.4, personRadius = .9, nearM = 45;

    RocketBook(Settings s, Hooks h) : set_(std::move(s)), hooks_(std::move(h)) {}
    const Settings &settings() const { return set_; }
    std::size_t flying() const { return rockets_.size(); }
    std::uint64_t fired{}, refused{}, hits{};

    /// One request of a rider's game. The reason it was refused, "" when it was taken.
    std::string ask(const std::string &session, const Ask &a, std::uint64_t now) {
        const std::string why = a.kind == Ask::fire ? fire(session, a, now) : a.kind == Ask::flares ? drop(session, a, now) : wall(session, a, now);
        if (!why.empty()) {
            ++refused;
            hooks_.notice(session, "sixm.hover.refused", Value::map({{"serial", Value(std::int64_t(a.serial))}, {"why", Value(why)}}));
            if (const auto s = stock_.find(session); s != stock_.end()) tellAmmo(session, s->second, now);  // its count was one ahead
        }
        return why;
    }
    /// The rider sat down on a hoverbike (again): tells its HUD what is left.
    void mounted(const std::string &session, std::uint64_t now) { tellAmmo(session, stock(session, now), now); }
    bool refill(const std::string &session, std::optional<int> rockets, std::optional<int> flares, std::uint64_t now) {
        Stock &s = stock(session, now);
        s.rockets = std::clamp(rockets.value_or(set_.rocketCount), 0, 200);
        s.flares = std::clamp(flares.value_or(set_.flareCount), 0, 200);
        s.fullAt = 0;
        startReload(s, now);
        tellAmmo(session, s, now);
        return true;
    }
    struct Left { int rockets{}, flares{}; };
    Left left(const std::string &session, std::uint64_t now) {
        const Stock &s = stock(session, now);
        return {s.rockets, s.flares};
    }
    /// The player left the server: its rockets end where they are and hurt nobody.
    void forget(const std::string &session) {
        stock_.erase(session);
        std::erase_if(rockets_, [&](const Live &r) {
            if (r.session != session) return false;
            tellEnd(r, {r.id, 0, r.fly.at, {}});
            return true;
        });
    }

    /// Every server tick.
    void step(std::uint64_t now) {
        for (auto &[session, s] : stock_)
            if (s.fullAt && now >= s.fullAt) {
                s.fullAt = 0;
                s.rockets = std::max(s.rockets, set_.rocketCount);
                s.flares = std::max(s.flares, set_.flareCount);
                tellAmmo(session, s, now);
            }
        // Rockets of riders with the same delay in the same instance look at the same world: worked out once a tick.
        std::map<std::pair<std::string, std::uint32_t>, std::vector<Mark>> worlds;
        for (std::size_t i = 0; i < rockets_.size();) {
            auto &r = rockets_[i];
            const auto key = std::pair{r.instance, r.delayMs};
            auto world = worlds.find(key);
            if (world == worlds.end()) world = worlds.emplace(key, hooks_.marks(r.instance, r.delayMs)).first;
            if (fly(r, world->second, now)) ++i;
            else rockets_.erase(rockets_.begin() + std::ptrdiff_t(i));
        }
    }

  private:
    struct Stock {
        int rockets{}, flares{};
        std::uint64_t dueRocket{}, dueFlare{}, fullAt{};
    };
    struct Live {
        std::uint64_t id{}, bike{}, target{}, startMs{};
        std::uint32_t serial{}, delayMs{};
        std::string session, instance;
        Rocket fly;
        bool decoyed{};
        Vec decoy{};
        std::map<std::uint64_t, Vec> were;  ///< where the marks near it were on the last tick
        std::uint64_t decideAt{};           ///< it met something: said then, unless a wall came first
        std::uint64_t met{};
        double metAge{};
        Vec metAt{}, metOff{};
        std::set<std::string> told;
    };
    Settings set_;
    Hooks hooks_;
    std::map<std::string, Stock> stock_;
    std::vector<Live> rockets_;
    std::map<std::uint64_t, std::uint64_t> quiet_;  ///< bike -> no lock before (its flares burn)
    std::uint64_t nextId_{}, nextBlast_{std::uint64_t(1) << 41};  ///< blasts: apart from the moves' and the beams' numbers

    /// A body of the street where that rider's screen showed it: its own game's without delay, the others' a moment old.
    static Mark markOf(const powers::Target &t, const std::string &session, std::uint32_t delayMs) {
        const bool car = t.kind == power::BodyKind::car;
        const Vec going{t.vx, t.vy, t.vz};
        const double ago = t.owner == session || going.length() > 80 ? 0 : delayMs / 1000.;
        return {t.entity, car, Vec{t.x, t.y, t.z} - going * ago, going, car ? carRadius : personRadius, {}, true};
    }
    bool wants(const powers::Target &t) const {
        return t.kind == power::BodyKind::car ? set_.streetCars : t.kind == power::BodyKind::person && set_.streetPeople;
    }
    std::vector<powers::Target> streetNear(const std::string &instance, const Vec &at, double radius) const {
        if (!hooks_.street.around || (!set_.streetCars && !set_.streetPeople)) return {};
        auto list = hooks_.street.around(instance, float(at.x), float(at.y), float(at.z), float(radius));
        std::erase_if(list, [&](const powers::Target &t) { return !wants(t); });
        return list;
    }
    /// A street car as a target: people are for the straight ones.
    std::optional<Mark> streetCar(std::uint64_t entity, const std::string &session, std::uint32_t delayMs) const {
        const auto t = set_.streetCars && hooks_.street.find ? hooks_.street.find(entity) : std::nullopt;
        if (!t || t->kind != power::BodyKind::car) return std::nullopt;
        return markOf(*t, session, delayMs);
    }

    static double round2(double v) { return std::round(v * 100) / 100; }
    Stock &stock(const std::string &session, std::uint64_t) {
        const auto [it, fresh] = stock_.try_emplace(session);
        if (fresh) it->second.rockets = set_.rocketCount, it->second.flares = set_.flareCount;
        return it->second;
    }
    void startReload(Stock &s, std::uint64_t now) {
        if (!s.fullAt && set_.reloadS > 0 && ((set_.rocketCount > 0 && s.rockets <= 0) || (set_.flareCount > 0 && s.flares <= 0)))
            s.fullAt = now + std::uint64_t(set_.reloadS * 1000);
    }
    void tellAmmo(const std::string &session, const Stock &s, std::uint64_t now) {
        hooks_.notice(session, "sixm.hover.ammo", Value::map({{"rockets", Value(std::int64_t(s.rockets))}, {"flares", Value(std::int64_t(s.flares))},
                                                              {"reload_ms", Value(std::int64_t(s.fullAt > now ? s.fullAt - now : 0))},
                                                              {"cooldown_ms", Value(std::int64_t(set_.cooldownS * 1000))}, {"lock_m", Value(std::int64_t(set_.lockRangeM))}}));
    }
    bool safe(const std::string &instance, const Vec &p) const {
        return instance.empty() && std::any_of(set_.safe.begin(), set_.safe.end(), [&](const Zone &z) {
            return std::hypot(z.x - p.x, z.y - p.y) <= z.radius && std::abs(z.z - p.z) <= std::max(z.radius, 30.);
        });
    }
    static bool inTime(std::uint64_t &due, std::uint64_t now, double seconds) {
        if (now + fireSlackMs < due) return false;
        due = std::max(due, now) + std::uint64_t(seconds * 1000);
        return true;
    }

    std::string fire(const std::string &session, const Ask &a, std::uint64_t now) {
        const auto r = hooks_.rider(session);
        if (!r || r->bike != a.bike) return "not-riding";
        if (!(r->may & Grant::rockets)) return "off";
        if (safe(r->instance, r->at)) return "safe-zone";
        Stock &s = stock(session, now);
        if (s.rockets <= 0) return "empty";
        const auto own = std::count_if(rockets_.begin(), rockets_.end(), [&](const Live &l) { return l.session == session; });
        if (rockets_.size() >= mostRockets || std::size_t(own) >= mostPerRider) return "busy";
        if (!inTime(s.dueRocket, now, set_.cooldownS)) return "too-soon";
        --s.rockets;
        startReload(s, now);

        Live l;
        l.id = ++nextId_;
        l.serial = a.serial;
        l.session = session;
        l.instance = r->instance;
        l.bike = r->bike;
        l.startMs = now;
        l.delayMs = std::min<std::uint32_t>(r->rttMs + viewDelayMs, mostDelayMs) / 50 * 50;
        // Its own word on where the bike is and points, when that fits what the server knows; else the server's.
        const double speed = r->going.length();
        const Vec ahead = facing(r->heading, r->pitch), said = facing(a.heading, a.pitch);
        l.fly.at = a.at;
        if ((a.at - r->at).length() > originSlackM + speed * (.3 + r->rttMs / 1000.)) {
            const Vec right = facing(r->heading + 90, 0);
            l.fly.at = r->at + ahead * RocketRule::podAhead + right * (a.pod ? RocketRule::podSide : -RocketRule::podSide) + Vec{0, 0, RocketRule::podUp};
        }
        l.fly.way = said.dot(ahead) >= std::cos(aimSlackDeg * 3.14159265358979 / 180) ? said : ahead;
        l.fly.speed = std::min(RocketRule::maxSpeed, RocketRule::speed + std::max(0., r->going.dot(l.fly.way)) * RocketRule::bikeShare);
        if (a.target && a.target != r->bike && (r->may & Grant::homing)) {
            const auto q = quiet_.find(a.target);
            if (q == quiet_.end() || q->second <= now) {
                std::optional<Mark> on;
                for (const auto &m : hooks_.marks(r->instance, l.delayMs))
                    if (m.entity == a.target) { on = m; break; }
                if (!on) on = streetCar(a.target, session, l.delayMs);
                if (on) {
                    const Vec to = on->at - l.fly.at;
                    const double d = to.length();
                    if (d <= set_.lockRangeM * 1.15 + 30 && (d < 15 || to.dot(l.fly.way) >= d * std::cos(70 * 3.14159265358979 / 180))) l.target = a.target;
                }
            }
        }
        ++fired;
        tellLaunch(l, a.pod);
        tellAmmo(session, s, now);
        hooks_.emit("hoverbike.fired", Value::map({{"session", Value(session)}, {"entity", Value(std::int64_t(l.bike))}, {"target", Value(std::int64_t(l.target))},
                                                   {"rockets", Value(std::int64_t(s.rockets))}}));
        rockets_.push_back(std::move(l));
        return "";
    }

    std::string drop(const std::string &session, const Ask &a, std::uint64_t now) {
        const auto r = hooks_.rider(session);
        if (!r || r->bike != a.bike) return "not-riding";
        if (!(r->may & Grant::flares)) return "off";
        Stock &s = stock(session, now);
        if (s.flares <= 0) return "empty";
        if (!inTime(s.dueFlare, now, set_.flareCooldownS)) return "too-soon";
        --s.flares;
        startReload(s, now);
        std::erase_if(quiet_, [&](const auto &q) { return q.second <= now; });
        quiet_[r->bike] = now + std::uint64_t(set_.flareS * 1000);
        Decoy d{r->bike, r->at + facing(r->heading, 0) * -8 + Vec{0, 0, -4}, {}};
        std::set<std::string> who;
        for (const auto &v : hooks_.audience(r->instance, r->at, RocketRule::viewM)) who.insert(v);
        for (auto &l : rockets_) {
            if (l.target != r->bike || l.decoyed || d.fooled.size() >= maxFooled) continue;
            // One that has already reached the bike here is not called back: on its rider's screen it hit.
            if (l.decideAt) continue;
            l.decoyed = true;
            l.decoy = d.at;
            d.fooled.push_back(l.id);
            who.insert(l.told.begin(), l.told.end());
        }
        Value::Array ids;
        for (const auto id : d.fooled) ids.emplace_back(std::int64_t(id));
        const Value v = Value::map({{"bike", Value(std::int64_t(d.bike))}, {"x", Value(round2(d.at.x))}, {"y", Value(round2(d.at.y))}, {"z", Value(round2(d.at.z))},
                                    {"fooled", Value(std::move(ids))}, {"serial", Value(std::int64_t(a.serial))}});
        for (const auto &w : who) hooks_.notice(w, "sixm.hover.flares", v);
        tellAmmo(session, s, now);
        return "";
    }

    /// Only ends a rocket, and only somewhere that rocket can be. Anything else changes nothing and is no offence.
    std::string wall(const std::string &session, const Ask &a, std::uint64_t now) {
        for (std::size_t i = 0; i < rockets_.size(); ++i) {
            auto &r = rockets_[i];
            if (r.session != session || r.serial != a.serial) continue;
            const double age = a.ageMs / 1000.;
            if ((a.at - r.fly.at).length() > 30 + r.fly.speed * (.35 + std::abs(age - r.fly.age))) return "";
            if (r.decideAt && r.metAge <= age) return "";  // it had met somebody before
            end(r, 0, a.at, now);
            rockets_.erase(rockets_.begin() + std::ptrdiff_t(i));
            return "";
        }
        return "";
    }

    /// False: it is over.
    bool fly(Live &r, const std::vector<Mark> &given, std::uint64_t now) {
        // The street round the rocket (it flies less than nearM in a tick) and the street car it is after.
        std::vector<Mark> street;
        for (const auto &t : streetNear(r.instance, r.fly.at, nearM)) street.push_back(markOf(t, r.session, r.delayMs));
        if (const auto of = r.decideAt ? r.met : r.target; of && std::none_of(given.begin(), given.end(), [&](const Mark &m) { return m.entity == of; }) &&
                                                     std::none_of(street.begin(), street.end(), [&](const Mark &m) { return m.entity == of; }))
            if (const auto c = streetCar(of, r.session, r.delayMs)) street.push_back(*c);
        std::vector<Mark> both;
        if (!street.empty()) both = given, both.insert(both.end(), street.begin(), street.end());
        const std::vector<Mark> &world = street.empty() ? given : both;
        if (r.decideAt) {
            if (now < r.decideAt) return true;
            // It rides along with what it met until this is decided.
            Vec at = r.metAt;
            for (const auto &m : world)
                if (m.entity == r.met) at = m.at + r.metOff;
            end(r, r.met, at, now, &world);
            return false;
        }
        const Mark *aim = nullptr;
        if (r.target && !r.decoyed) {
            for (const auto &m : world)
                if (m.entity == r.target) { aim = &m; break; }
            if (!aim) r.target = 0;  // gone: straight on
        }
        const double until = std::min(double(now - r.startMs) / 1000., RocketRule::lifeS);
        const double from = r.fly.age, span = std::max(RocketRule::stepS, until - from);
        while (r.fly.age + RocketRule::stepS <= until + 1e-9) {
            const Vec was = r.fly.at;
            // The marks moved evenly between the two ticks.
            const double k0 = std::clamp((r.fly.age - from) / span, 0., 1.), k1 = std::clamp((r.fly.age + RocketRule::stepS - from) / span, 0., 1.);
            const auto at = [&](const Mark &m, double k) {
                const auto w = r.were.find(m.entity);
                return w == r.were.end() ? m.at : w->second + (m.at - w->second) * k;
            };
            if (aim) {
                const Vec to = at(*aim, k1);
                r.fly.step(&to, aim->going);
            } else {
                r.fly.step(r.decoyed ? &r.decoy : nullptr);
            }
            const Mark *met = nullptr;
            double first = 2;
            for (const auto &m : world) {
                if (m.entity == r.bike || (m.people.size() == 1 && m.people.front() == r.session)) continue;
                const Vec d = m.at - r.fly.at;
                if (std::abs(d.x) > 60 || std::abs(d.y) > 60) continue;
                const auto p = passing(was, r.fly.at, at(m, k0), at(m, k1));
                if (p.distance <= m.radius && p.when < first) first = p.when, met = &m;
            }
            if (met) {
                r.met = met->entity;
                r.metAge = r.fly.age;
                r.metAt = was + (r.fly.at - was) * first;
                r.metOff = r.metAt - (at(*met, k0) + (at(*met, k1) - at(*met, k0)) * first);
                r.decideAt = now + wallGraceMs;
                return true;
            }
            if (r.decoyed && (r.fly.at - r.decoy).length() <= RocketRule::decoyM) {
                end(r, 0, r.fly.at, now, &world);
                return false;
            }
        }
        r.were.clear();
        for (const auto &m : world)
            if (std::abs(m.at.x - r.fly.at.x) < 90 && std::abs(m.at.y - r.fly.at.y) < 90) r.were[m.entity] = m.at;
        if (aim) r.were[aim->entity] = aim->at;
        if (r.fly.age + RocketRule::stepS > RocketRule::lifeS) {
            end(r, 0, r.fly.at, now, &world);
            return false;
        }
        return true;
    }

    /// The one decision: what the blast at `at` does. `on`: what it went off on (0: nothing).
    void end(const Live &r, std::uint64_t on, const Vec &at, std::uint64_t, const std::vector<Mark> *given = nullptr) {
        std::vector<Mark> own;
        if (!given) own = hooks_.marks(r.instance, r.delayMs), given = &own;
        End e{r.id, 0, at, {}};
        const bool harmless = safe(r.instance, at);
        for (const auto &m : *given) {
            if (m.entity == on && m.vehicle) e.entity = on, e.at = at - m.at;  // shown on it, wherever each screen has it
            if (harmless || m.street || m.entity == r.bike) continue;
            const double d = std::max(0., (m.at - at).length() - m.radius);
            if (m.entity != on && d >= set_.blastM) continue;
            const double part = m.entity == on ? 1. : 1. - .65 * d / set_.blastM;
            bool any = m.people.empty();
            for (const auto &who : m.people) {
                if (who == r.session) continue;
                const int damage = int(std::lround(set_.damagePlayers * part * (m.vehicle ? .7 : 1.)));
                if (!hooks_.strike(r.session, who, damage)) continue;  // may not be hit: neither is what it rides in
                any = true;
                ++hits;
                hooks_.emit("hoverbike.hit", Value::map({{"session", Value(r.session)}, {"victim", Value(who)}, {"entity", Value(std::int64_t(m.entity))},
                                                         {"in_vehicle", Value(m.vehicle)}, {"damage", Value(std::int64_t(damage))}, {"direct", Value(m.entity == on)}}));
            }
            if (m.vehicle && any && set_.damageVehicles > 0 && e.hits.size() < maxEndHits)
                e.hits.push_back({m.entity, std::uint32_t(std::lround(set_.damageVehicles * part))});
        }
        tellEnd(r, e);
        if (harmless) return;
        blast(r, on, at);
        if (hooks_.crime) hooks_.crime(r.session, r.instance, at);
    }
    /// What the same blast does to the street: decided here once, said once to everybody near.
    void blast(const Live &r, std::uint64_t on, const Vec &at) {
        const auto rider = hooks_.street.actor ? hooks_.street.actor(r.session) : std::nullopt;
        if (!rider) return;
        struct Close { double d; Vec at; powers::Target t; };
        std::vector<Close> close;
        for (auto &t : streetNear(r.instance, at, set_.blastM + 40)) {  // a fast car may be 40 m past where the rider saw it
            const Mark m = markOf(t, r.session, r.delayMs);
            const double d = m.entity == on ? 0. : std::max(0., (m.at - at).length() - m.radius);
            if ((m.entity != on && d >= set_.blastM) || safe(r.instance, m.at)) continue;
            close.push_back({d, m.at, std::move(t)});
        }
        std::sort(close.begin(), close.end(), [](const Close &a, const Close &b) { return a.d != b.d ? a.d < b.d : a.t.entity < b.t.entity; });
        power::MoveImpact out{0, rider->entity, power::Move::blast, 0, float(at.x), float(at.y), float(at.z), float(set_.blastM), {}};
        const float yaw = float(std::atan2(r.fly.way.x, r.fly.way.y) * 180 / 3.14159265358979);
        std::set<std::string> who = r.told;
        for (const auto &n : close) {
            if (out.hits.size() >= power::maxHits) break;
            const bool car = n.t.kind == power::BodyKind::car, direct = n.t.entity == on;
            const double part = direct ? 1. : 1. - .65 * n.d / set_.blastM;
            power::MoveHit h{n.t.entity, powers::pusherOf(hooks_.street, r.session, rider->entity, n.t), n.t.kind};
            if (!h.by) continue;
            const auto v = power::slamThrow(float(n.at.x - at.x), float(n.at.y - at.y), float(set_.blastM), yaw, n.t.kind, float(set_.throwForce));
            h.vx = v.x, h.vy = v.y, h.vz = v.z;
            const auto burn = part > .6 ? std::uint32_t(std::lround(set_.burnS * 1000)) : 0u;
            h.ms = car ? burn : burn ? std::max(burn, power::blastBurnMs) : power::blastLieMs;
            h.damage = std::uint32_t(std::lround((car ? set_.damageVehicles : set_.damagePeople) * part));
            out.hits.push_back(h);
            if (!n.t.owner.empty()) who.insert(n.t.owner);
            ++hits;
            hooks_.emit("hoverbike.hit", Value::map({{"session", Value(r.session)}, {"victim", Value()}, {"entity", Value(std::int64_t(h.entity))},
                                                     {"kind", Value(std::string(car ? "car" : "person"))}, {"in_vehicle", Value(false)},
                                                     {"damage", Value(std::int64_t(h.damage))}, {"direct", Value(direct)}}));
        }
        if (out.hits.empty()) return;
        out.id = ++nextBlast_;
        for (const auto &w : hooks_.audience(r.instance, at, RocketRule::viewM)) who.insert(w);
        if (hooks_.street.audience)
            for (const auto &w : hooks_.street.audience(r.instance, out.x, out.y, out.z)) who.insert(w);
        const Value v = powers::MoveBook::wire(out);
        for (const auto &w : who) hooks_.notice(w, "sixm.powers.impact", v);
    }

    void tellLaunch(Live &l, std::uint8_t pod) {
        const double flat = std::hypot(l.fly.way.x, l.fly.way.y);
        constexpr double deg = 180 / 3.14159265358979;
        const Value v = Value::map({{"id", Value(std::int64_t(l.id))}, {"serial", Value(std::int64_t(l.serial))}, {"bike", Value(std::int64_t(l.bike))},
                                    {"pod", Value(std::int64_t(pod))}, {"target", Value(std::int64_t(l.target))}, {"x", Value(round2(l.fly.at.x))},
                                    {"y", Value(round2(l.fly.at.y))}, {"z", Value(round2(l.fly.at.z))}, {"yaw", Value(round2(std::atan2(l.fly.way.x, l.fly.way.y) * deg))},
                                    {"pitch", Value(round2(std::atan2(l.fly.way.z, flat) * deg))}, {"speed", Value(round2(l.fly.speed))}});
        l.told.insert(l.session);
        for (const auto &who : hooks_.audience(l.instance, l.fly.at, RocketRule::viewM)) l.told.insert(who);
        for (const auto &who : l.told) hooks_.notice(who, "sixm.hover.launch", v);
    }
    void tellEnd(const Live &r, const End &e) {
        Value::Array list;
        for (const auto &h : e.hits) list.push_back(Value::map({{"entity", Value(std::int64_t(h.entity))}, {"damage", Value(std::int64_t(h.damage))}}));
        const Value v = Value::map({{"id", Value(std::int64_t(e.id))}, {"entity", Value(std::int64_t(e.entity))}, {"x", Value(round2(e.at.x))}, {"y", Value(round2(e.at.y))},
                                    {"z", Value(round2(e.at.z))}, {"hits", Value(std::move(list))}});
        std::set<std::string> who = r.told;
        for (const auto &w : hooks_.audience(r.instance, r.fly.at, RocketRule::viewM)) who.insert(w);
        for (const auto &w : who) hooks_.notice(w, "sixm.hover.end", v);
    }
};

}  // namespace sixm::hover
