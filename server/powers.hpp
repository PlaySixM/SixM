#pragma once
// Powers on the server (shared/power_state.hpp, docs/developers/POWERS.md): who has which power, and what others are shown.
//
// Off unless [powers] enabled = true: then powersCapability is granted, resources may grant powers (msix.powers, permission
// sixm.powers) and `everyone` lists the ones all players have. A client reports what its player does with a power; it is
// shown to others only while that power is granted to a living player on foot. A claim that does not hold is not shown and
// nothing else happens: no kick, no strike, since a lagging player's report may simply be older than the server's word.
//
// Book has no clock, socket or script runtime of its own (tests/power_tests.cpp). It compares what each client should have
// with what it was last told, and tells it the difference (notice "sixm.powers.grant" {rev, powers, look, flight_mps,
// jump_m, glow}). The shown state itself is on the player's marker (server/power_track.hpp). The hexlord's powers are given
// only to a client with hexCapability, and what is shown of them is told apart (server/hex_powers.hpp).
#include "server/power_track.hpp"
#include "shared/hex_power.hpp"
#include <msix/scripting/value.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::powers {
using msix::script::Value;

using power::flight;
using power::jump;
using power::strength;
using power::heat;
struct Name { std::string_view name; std::uint16_t bit; std::uint8_t active; };
inline constexpr std::array<Name, 10> names{{{"flight", flight, PowerState::flying}, {"jump", jump, PowerState::superJump}, {"strength", strength, PowerState::holding},
                                             {"heat_vision", heat, PowerState::beam},
                                             {"bolt", power::bolt, 0}, {"ward", power::ward, 0}, {"cage", power::cage, 0}, {"gate", power::gate, 0},
                                             {"storm", power::storm, 0}, {"banish", power::banish, 0}}};
/// The trails, by their number on the wire.
inline constexpr std::array<std::string_view, 4> looks{"none", "sky", "ember", "storm"};
inline constexpr double minFlightMps = 5, maxFlightMps = 80, minJumpM = 2, maxJumpM = 60;
inline constexpr std::uint64_t graceMs = 3000, checkEveryMs = 250;

struct Grant {
    std::uint16_t powers{};
    std::uint8_t look{};
    double flightMps{40}, jumpM{15};
    std::uint32_t glow{hex::defaultGlow};  ///< of the hexlord's powers
    bool operator==(const Grant &) const = default;
};
/// [powers.strength]: whom super strength may hit, how hard and how far (server/power_moves.hpp).
struct Strength {
    bool on{true};  ///< false: "strength" is not in [powers] allow
    bool players{true}, people{true}, cars{true};
    bool playersCars{true};  ///< with cars: also the cars players spawned or parked, while nobody sits in them
    int damagePlayers{15}, damagePeople{35};
    double force{1};
};
/// [powers.heat_vision]: whom the beam may hit and what a second of it costs them (server/power_beam.hpp).
struct Heat {
    bool on{true};  ///< false: "heat_vision" is not in [powers] allow
    bool players{true}, people{true}, cars{true};
    int damagePlayers{12}, damagePeople{40};  ///< a second
};
/// [powers.hex]: whom the hexlord's bolt, storm and cage may touch, and the numbers of it (server/hex_powers.hpp).
struct Hex {
    std::uint16_t on{power::hexPowers};  ///< those in [powers] allow
    bool players{true}, people{true}, cars{true};
    bool cagePlayers{};                  ///< a cage holds players too: only where the owner wants it
    int damagePlayers{20}, damagePeople{50}, damageCars{120};
    int ward{150};                       ///< what a ward takes before it breaks
    double gateM{hex::gateRangeM};
};
/// A place in the open world where no move begins and nobody is hit.
struct Zone { float x{}, y{}, z{}, radius{}; };
struct Settings {
    bool enabled{};
    std::uint16_t allow{power::knownPowers};  ///< the server's switch per power: the others can be granted by nobody
    Strength strength{};
    Heat heat{};
    Hex hex{};
    double safeSpawnM{20};    ///< around every spawn and respawn point; 0: none
    std::vector<Zone> safe{};
    Grant everyone{};  ///< powers 0: nobody by default. Its numbers are the defaults of a resource's grant too
};

inline std::uint16_t bitOf(std::string_view name) {
    for (const auto &n : names)
        if (n.name == name) return n.bit;
    return 0;
}
inline std::uint8_t activeOf(std::uint16_t powers) {
    std::uint8_t a = 0;
    for (const auto &n : names)
        if (powers & n.bit) a |= n.active;
    return a;
}
/// The fastest a player with this grant can move by its powers (0: none), with room for the end of a dive or a fall.
inline double topMps(const Grant &g) {
    double v = 0;
    if (g.powers & flight) v = g.flightMps * 1.25 + 5;
    if (g.powers & jump) v = std::max(v, std::sqrt(2 * 30 * g.jumpM) * 1.25 + 5);  // comes down at about three times gravity
    return v;
}

namespace detail {
inline std::string list() {
    std::string s;
    for (const auto &n : names) s += (s.empty() ? "\"" : ", \"") + std::string(n.name) + "\"";
    return s;
}
inline bool powersList(const Value &v, std::uint16_t &out, std::string &error) {
    if (!v.is_array()) return error = "powers is a list of " + list(), false;
    for (const Value &p : v.as_array()) {
        const std::uint16_t bit = p.is_string() ? bitOf(p.as_string()) : 0;
        if (!bit) return error = "powers is a list of " + list(), false;
        out |= bit;
    }
    return true;
}
inline bool number(const Value &a, const char *key, double lo, double hi, double &out) {
    const Value *v = a.find(key);
    if (!v || v->is_nil()) return true;
    if (!v->is_number() || !std::isfinite(v->as_number()) || v->as_number() < lo || v->as_number() > hi) return false;
    out = v->as_number();
    return true;
}
inline bool numbers(const Value &a, Grant &g, std::string &error) {
    if (!number(a, "flight_mps", minFlightMps, maxFlightMps, g.flightMps)) return error = "flight_mps is 5-80 (metres a second)", false;
    if (!number(a, "jump_m", minJumpM, maxJumpM, g.jumpM)) return error = "jump_m is 2-60 (metres)", false;
    if (const Value *v = a.find("look"); v && !v->is_nil()) {
        const auto it = v->is_string() ? std::find(looks.begin(), looks.end(), v->as_string()) : looks.end();
        if (it == looks.end()) return error = "look is \"none\", \"sky\", \"ember\" or \"storm\"", false;
        g.look = std::uint8_t(it - looks.begin());
    }
    if (const Value *v = a.find("glow"); v && !v->is_nil()) {
        const auto c = v->is_string() ? hex::glowFrom(v->as_string()) : std::nullopt;
        if (!c) return error = "glow is a colour as six hex digits, \"2BE07A\"", false;
        g.glow = *c;
    }
    return true;
}
inline bool known(const Value &a, const std::set<std::string_view> &keys, std::string &error) {
    if (!a.is_map()) return error = "expects one table", false;
    for (const auto &e : a.as_map())
        if (!keys.count(e.key)) return error = "unknown field \"" + e.key.substr(0, 40) + "\"", false;
    return true;
}
}  // namespace detail

/// The [powers] table of the server's configuration.
inline std::optional<Settings> parseSettings(const Value &a, std::string &error) {
    Settings s;
    if (!detail::known(a, {"enabled", "allow", "everyone", "flight_mps", "jump_m", "look", "glow", "safe_spawn_m", "safe", "strength", "heat_vision", "hex"}, error)) return std::nullopt;
    if (const Value *v = a.find("enabled"); v && !v->is_nil()) {
        if (!v->is_bool()) return error = "enabled is true or false", std::nullopt;
        s.enabled = v->as_bool();
    }
    if (const Value *v = a.find("everyone"); v && !v->is_nil() && !detail::powersList(*v, s.everyone.powers, error)) return std::nullopt;
    if (!detail::numbers(a, s.everyone, error)) return std::nullopt;
    if (const Value *v = a.find("allow"); v && !v->is_nil()) {
        s.allow = 0;
        if (!detail::powersList(*v, s.allow, error)) return error = "allow: " + error, std::nullopt;
    }
    if (!detail::number(a, "safe_spawn_m", 0, 500, s.safeSpawnM)) return error = "safe_spawn_m is 0-500 (metres)", std::nullopt;
    if (const Value *v = a.find("safe"); v && !v->is_nil()) {
        if (!v->is_array() || v->as_array().size() > 64) return error = "[[powers.safe]] is a list of up to 64 {x, y, z, radius}", std::nullopt;
        for (const Value &p : v->as_array()) {
            double x = 1e9, y = 1e9, z = 1e9, r = 0;
            if (!detail::known(p, {"x", "y", "z", "radius"}, error) || !detail::number(p, "x", -1e5, 1e5, x) || !detail::number(p, "y", -1e5, 1e5, y) ||
                !detail::number(p, "z", -1e4, 1e4, z) || !detail::number(p, "radius", 1, 2000, r) || x > 1e8 || y > 1e8 || z > 1e8 || r < 1)
                return error = "[[powers.safe]] is {x, y, z, radius = 1-2000}", std::nullopt;
            s.safe.push_back({float(x), float(y), float(z), float(r)});
        }
    }
    if (const Value *v = a.find("strength"); v && !v->is_nil()) {
        auto &t = s.strength;
        if (!detail::known(*v, {"players", "people", "cars", "players_cars", "damage", "damage_people", "force"}, error)) return error = "strength: " + error, std::nullopt;
        for (const auto &[key, out] : {std::pair<const char *, bool *>{"players", &t.players}, {"people", &t.people}, {"cars", &t.cars}, {"players_cars", &t.playersCars}})
            if (const Value *b = v->find(key); b && !b->is_nil()) {
                if (!b->is_bool()) return error = std::string("strength.") + key + " is true or false", std::nullopt;
                *out = b->as_bool();
            }
        double players = t.damagePlayers, people = t.damagePeople;
        if (!detail::number(*v, "damage", 0, 1000, players)) return error = "strength.damage is 0-1000", std::nullopt;
        if (!detail::number(*v, "damage_people", 0, 1000, people)) return error = "strength.damage_people is 0-1000", std::nullopt;
        if (!detail::number(*v, "force", .25, 1.5, t.force)) return error = "strength.force is 0.25-1.5", std::nullopt;
        t.damagePlayers = int(players), t.damagePeople = int(people);
    }
    if (const Value *v = a.find("heat_vision"); v && !v->is_nil()) {
        auto &t = s.heat;
        if (!detail::known(*v, {"players", "people", "cars", "damage", "damage_people"}, error)) return error = "heat_vision: " + error, std::nullopt;
        for (const auto &[key, out] : {std::pair<const char *, bool *>{"players", &t.players}, {"people", &t.people}, {"cars", &t.cars}})
            if (const Value *b = v->find(key); b && !b->is_nil()) {
                if (!b->is_bool()) return error = std::string("heat_vision.") + key + " is true or false", std::nullopt;
                *out = b->as_bool();
            }
        double players = t.damagePlayers, people = t.damagePeople;
        if (!detail::number(*v, "damage", 0, 200, players)) return error = "heat_vision.damage is 0-200 (a second)", std::nullopt;
        if (!detail::number(*v, "damage_people", 0, 1000, people)) return error = "heat_vision.damage_people is 0-1000 (a second)", std::nullopt;
        t.damagePlayers = int(players), t.damagePeople = int(people);
    }
    if (const Value *v = a.find("hex"); v && !v->is_nil()) {
        auto &t = s.hex;
        if (!detail::known(*v, {"players", "people", "cars", "cage_players", "damage", "damage_people", "damage_cars", "ward", "gate_m"}, error)) return error = "hex: " + error, std::nullopt;
        for (const auto &[key, out] : {std::pair<const char *, bool *>{"players", &t.players}, {"people", &t.people}, {"cars", &t.cars}, {"cage_players", &t.cagePlayers}})
            if (const Value *b = v->find(key); b && !b->is_nil()) {
                if (!b->is_bool()) return error = std::string("hex.") + key + " is true or false", std::nullopt;
                *out = b->as_bool();
            }
        double players = t.damagePlayers, people = t.damagePeople, cars = t.damageCars, ward = t.ward;
        if (!detail::number(*v, "damage", 0, 1000, players)) return error = "hex.damage is 0-1000", std::nullopt;
        if (!detail::number(*v, "damage_people", 0, 1000, people)) return error = "hex.damage_people is 0-1000", std::nullopt;
        if (!detail::number(*v, "damage_cars", 0, 1000, cars)) return error = "hex.damage_cars is 0-1000", std::nullopt;
        if (!detail::number(*v, "ward", 10, 2000, ward)) return error = "hex.ward is 10-2000 (points of damage)", std::nullopt;
        if (!detail::number(*v, "gate_m", 20, hex::gateRangeM, t.gateM)) return error = "hex.gate_m is 20-150 (metres)", std::nullopt;
        t.damagePlayers = int(players), t.damagePeople = int(people), t.damageCars = int(cars), t.ward = int(ward);
    }
    s.hex.on = s.allow & power::hexPowers;
    s.strength.on = (s.allow & strength) != 0;
    s.heat.on = (s.allow & heat) != 0;
    return s;
}
/// powers.grant's table.
inline std::optional<Grant> parse(const Value &a, const Settings &defaults, std::string &error) {
    Grant g = defaults.everyone;
    g.powers = 0;
    if (!detail::known(a, {"session", "powers", "look", "flight_mps", "jump_m", "glow"}, error)) return std::nullopt;
    const Value *p = a.find("powers");
    if (!p || !detail::powersList(*p, g.powers, error) || !g.powers) {
        if (error.empty()) error = "powers is a list of " + detail::list();
        return std::nullopt;
    }
    if (!detail::numbers(a, g, error)) return std::nullopt;
    return g;
}

struct Hooks {
    std::function<std::string(const std::string &session)> character;   ///< the active character's id ("": not in the world)
    std::function<bool(const std::string &session)> alive;
    std::function<std::uint32_t(const std::string &resource)> running;  ///< how often it was started; 0: not running
    std::function<void(const std::string &session, const char *name, Value)> notice;
    std::function<void(Value)> changed;                                 ///< powers.changed
};

class Book {
  public:
    Book(Settings settings, Hooks hooks) : settings_(std::move(settings)), hooks_(std::move(hooks)) {}
    const Settings &settings() const { return settings_; }

    /// The session's connection negotiated powersCapability (on), or ended (off: everything it had is forgotten).
    void setClient(const std::string &session, bool on) {
        if (on && settings_.enabled) players_[session];
        else players_.erase(session);
    }
    bool client(const std::string &session) const { return players_.count(session) != 0; }
    /// Its client knows the hexlord's powers too (hexCapability). Without this it is never given one.
    void setHexClient(const std::string &session) {
        if (const auto it = players_.find(session); it != players_.end()) it->second.hex = true;
    }
    bool hexClient(const std::string &session) const {
        const auto it = players_.find(session);
        return it != players_.end() && it->second.hex;
    }
    /// Every session whose client knows powers.
    template <class F> void forEachClient(F &&f) const {
        for (const auto &[session, p] : players_) f(session);
    }
    /// Has the power and may use it now: a living character in the world.
    bool can(const std::string &session, std::uint16_t power) const {
        const auto it = players_.find(session);
        return it != players_.end() && !hooks_.character(session).empty() && hooks_.alive(session) && (effective(it->second).powers & power);
    }

    /// What `resource` gives the player from now on; it replaces what that resource gave before. False: the player's client
    /// has no powers, powers are off here, or the player is not in the world.
    bool grant(const std::string &resource, const std::string &session, const Grant &g, std::uint64_t nowMs) {
        const auto it = players_.find(session);
        if (it == players_.end()) return false;
        const std::string who = hooks_.character(session);
        if (who.empty()) return false;
        Player &p = it->second;
        if (p.character != who) p.grants.clear(), p.character = who;
        std::erase_if(p.grants, [&](const Entry &e) { return e.resource == resource; });
        p.grants.push_back({resource, hooks_.running(resource), g});
        tell(session, p, nowMs);
        return true;
    }
    /// Takes `powers` (0: all) of what this resource gave. True when it had given any of them.
    bool revoke(const std::string &resource, const std::string &session, std::uint16_t powers, std::uint64_t nowMs) {
        const auto it = players_.find(session);
        if (it == players_.end()) return false;
        bool any = false;
        for (auto &e : it->second.grants)
            if (e.resource == resource && (!powers || (e.g.powers & powers))) {
                e.g.powers &= powers ? std::uint16_t(~powers) : std::uint16_t(0);
                any = true;
            }
        std::erase_if(it->second.grants, [](const Entry &e) { return !e.g.powers; });
        if (any) tell(session, it->second, nowMs);
        return any;
    }
    /// Everything the player has now, from every resource and `everyone`: the higher number, the newest look.
    Grant effective(const std::string &session) const {
        const auto it = players_.find(session);
        return it == players_.end() ? Grant{} : effective(it->second);
    }
    /// The PowerState bits the player may show others now, and the trail.
    std::uint8_t allowed(const std::string &session) const {
        const auto it = players_.find(session);
        if (it == players_.end() || hooks_.character(session).empty() || !hooks_.alive(session)) return 0;
        return activeOf(effective(it->second).powers);
    }
    std::uint8_t look(const std::string &session) const { return effective(session).look; }
    /// How fast the player's powers can move it (m/s), also for graceMs after they were taken: records on the way were
    /// made with them. 0: no such power.
    double topSpeed(const std::string &session, std::uint64_t nowMs) const {
        const auto it = players_.find(session);
        if (it == players_.end()) return 0;
        const double now = topMps(effective(it->second));
        return nowMs < it->second.graceUntil ? std::max(now, it->second.graceMps) : now;
    }
    /// The shown state changed: one powers.changed per power that began or ended.
    void showed(const std::string &session, std::uint8_t before, std::uint8_t after) {
        for (const auto &n : names)
            if ((before ^ after) & n.active)
                hooks_.changed(Value::map({{"session", Value(session)}, {"power", Value(std::string(n.name))}, {"active", Value((after & n.active) != 0)}}));
    }
    /// Four times a second: grants of another character or of a stopped (or restarted) resource end; clients are told.
    void update(std::uint64_t nowMs) {
        if (nowMs >= checkedMs_ && nowMs - checkedMs_ < checkEveryMs) return;
        checkedMs_ = nowMs;
        for (auto &[session, p] : players_) {
            const std::string who = hooks_.character(session);
            if (who.empty()) continue;  // loading or between characters: nothing to tell yet
            if (p.character != who) {
                p.character = who;
                p.grants.clear();
            }
            std::erase_if(p.grants, [&](const Entry &e) { return hooks_.running(e.resource) != e.starts; });
            tell(session, p, nowMs);
        }
    }

  private:
    struct Entry {
        std::string resource;
        std::uint32_t starts{};
        Grant g;
    };
    struct Player {
        std::string character;
        std::vector<Entry> grants;
        Grant told{};
        std::uint32_t rev{};
        double graceMps{};
        std::uint64_t graceUntil{};
        bool hex{};
    };
    Settings settings_;
    Hooks hooks_;
    std::map<std::string, Player> players_;
    std::uint64_t checkedMs_{};

    Grant effective(const Player &p) const {
        Grant out = settings_.everyone;
        for (const auto &e : p.grants) {
            if (e.g.powers & flight) out.flightMps = out.powers & flight ? std::max(out.flightMps, e.g.flightMps) : e.g.flightMps;
            if (e.g.powers & jump) out.jumpM = out.powers & jump ? std::max(out.jumpM, e.g.jumpM) : e.g.jumpM;
            if (e.g.powers & power::hexPowers) out.glow = e.g.glow;
            out.powers |= e.g.powers;
            out.look = e.g.look;
        }
        out.powers &= settings_.allow;
        if (!p.hex) out.powers &= std::uint16_t(~power::hexPowers), out.glow = hex::defaultGlow;  // an older client's grant is as it was
        return out.powers ? out : Grant{};
    }
    void tell(const std::string &session, Player &p, std::uint64_t nowMs) {
        const Grant g = effective(p);
        if (g == p.told) return;
        if (const double was = topMps(p.told); was > topMps(g)) {
            p.graceMps = nowMs < p.graceUntil ? std::max(p.graceMps, was) : was;
            p.graceUntil = nowMs + graceMs;
        }
        p.told = g;
        Value v = Value::map({{"rev", Value(std::int64_t(++p.rev))}, {"powers", Value(std::int64_t(g.powers))}, {"look", Value(std::int64_t(g.look))},
                              {"flight_mps", Value(g.flightMps)}, {"jump_m", Value(g.jumpM)}});
        if (p.hex) v.set("glow", Value(std::int64_t(g.glow)));
        hooks_.notice(session, "sixm.powers.grant", std::move(v));
    }
};

}  // namespace sixm::powers
