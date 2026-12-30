// msix.arena.* (docs/developers/ARENA.md): what a resource says is read and bounded here, server/arena.hpp decides what it
// means, and Host does it. Nothing a player's game says gets further than ask().
#include "server/arena_service.hpp"
#include "server/starter_weapons.hpp"
#include "shared/player_tag.hpp"
#include <chrono>
#include <iostream>

namespace sixm::arena {
namespace {

namespace scr = msix::script;
using scr::Value;
using E = scr::ErrorCode;
constexpr std::int64_t maxAheadMs = 3600000;

/// Reads the fields of one table. The first thing that does not fit is kept as the error; what follows reads as absent.
class Reader {
  public:
    Reader(const Value &v, std::string &error, std::string where = {}) : v_(v), error_(error), where_(std::move(where)) {}

    const Value *raw(std::string_view key) const {
        const Value *f = v_.is_map() ? v_.find(key) : nullptr;
        return f && !f->is_nil() ? f : nullptr;
    }
    bool has(std::string_view key) const { return raw(key) != nullptr; }
    void fail(std::string_view key, const std::string &what) const {
        if (error_.empty()) error_ = where_ + std::string(key) + " " + what;
    }
    std::optional<double> number(std::string_view key, double lo, double hi) const {
        const Value *f = raw(key);
        if (!f) return std::nullopt;
        const double d = f->is_number() ? f->as_number() : NAN;
        if (!(d >= lo && d <= hi)) return fail(key, "is a number from " + tidy(lo) + " to " + tidy(hi)), std::nullopt;
        return d;
    }
    float number(std::string_view key, double lo, double hi, double absent) const { return float(number(key, lo, hi).value_or(absent)); }
    std::optional<std::int64_t> whole(std::string_view key, std::int64_t lo, std::int64_t hi) const {
        const auto d = number(key, double(lo), double(hi));
        return d ? std::optional(std::int64_t(std::llround(*d))) : std::nullopt;
    }
    std::optional<bool> flag(std::string_view key) const {
        const Value *f = raw(key);
        if (!f) return std::nullopt;
        if (!f->is_bool()) return fail(key, "is true or false"), std::nullopt;
        return f->as_bool();
    }
    std::string text(std::string_view key, std::size_t most = 128) const {
        const Value *f = raw(key);
        if (!f) return {};
        if (!f->is_string() || f->as_string().size() > most) return fail(key, "is a text of at most " + std::to_string(most) + " bytes"), std::string();
        return f->as_string();
    }
    template <class T, class Names> std::optional<T> oneOf(std::string_view key, const Names &names) const {
        const Value *f = raw(key);
        if (!f) return std::nullopt;
        const auto n = f->is_string() ? number_(names, f->as_string()) : std::nullopt;
        if (n) return T(*n);
        std::string list;
        for (const auto &name : names)
            if (!name.empty()) list += (list.empty() ? "" : ", ") + std::string(name);
        return fail(key, "is one of " + list), std::nullopt;
    }
    /// {x, y, z}: a missing one is 0.
    std::optional<V3> v3(std::string_view key, double most) const {
        const Value *f = raw(key);
        if (!f) return std::nullopt;
        if (!f->is_map()) return fail(key, "is a table {x, y, z}"), std::nullopt;
        const Reader r(*f, error_, where_ + std::string(key) + ".");
        return V3{r.number("x", -most, most, 0), r.number("y", -most, most, 0), r.number("z", -most, most, 0)};
    }
    std::optional<Spot> spot(std::string_view key) const {
        const auto at = v3(key, maxReach);
        if (!at) return std::nullopt;
        const Reader r(*raw(key), error_, where_ + std::string(key) + ".");
        return Spot{*at, turned(r.number("heading", -3600, 3600, 0))};
    }
    /// A list; an empty table is one too.
    const Value::Array *list(std::string_view key, std::size_t most) const {
        static const Value::Array none;
        const Value *f = raw(key);
        if (!f) return nullptr;
        if (f->is_map() && f->as_map().empty()) return &none;
        if (!f->is_array()) return fail(key, "is a list"), nullptr;
        if (f->as_array().size() > most) return fail(key, "has more than " + std::to_string(most) + " entries"), nullptr;
        return &f->as_array();
    }
    void only(std::initializer_list<std::string_view> names) const {
        if (!v_.is_map()) return;
        for (const auto &e : v_.as_map())
            if (std::find(names.begin(), names.end(), e.key) == names.end()) fail(e.key, "is not a field here");
    }

  private:
    template <class Names> static std::optional<std::uint8_t> number_(const Names &names, const std::string &s) { return arena::number(names, s); }
    static std::string tidy(double d) {
        char b[32];
        std::snprintf(b, sizeof b, "%g", d);
        return b;
    }
    const Value &v_;
    std::string &error_;
    std::string where_;
};

/// Text for a HUD: no control characters, cut between letters. A player's name never makes a call fail.
std::string shown(const std::string &s, std::size_t most) {
    std::string out;
    for (std::size_t i = 0; i < s.size();) {
        const auto c = std::uint8_t(s[i]);
        const std::size_t n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        const auto letter = std::string_view(s).substr(i, n);
        if (!wire::plain(letter, 4)) {
            ++i;
            continue;
        }
        if (out.size() + n > most) break;
        out += letter, i += n;
    }
    return out;
}
std::string shownField(const Reader &r, std::string_view key, std::size_t most) {
    const Value *f = r.raw(key);
    if (!f) return {};
    if (f->is_string()) return shown(f->as_string(), most);
    if (f->is_number()) return shown(f->to_string(), most);
    return r.fail(key, "is a text"), std::string();
}

wire::Which which(const Reader &r, std::size_t most) {
    wire::Which w;
    w.all = r.flag("all").value_or(false);
    const auto *ids = r.list("ids", most);
    if (!w.all && !ids) r.fail("ids", "or all = true is needed");
    if (w.all || !ids) return w;
    for (const auto &v : *ids) {
        const auto n = v.is_number() ? v.as_int(-1) : -1;
        if (n < 1 || n > 65535) {
            r.fail("ids", "are whole numbers from 1 to 65535");
            break;
        }
        w.ids.push_back(std::uint16_t(n));
    }
    return w;
}
std::int64_t when(const Reader &r, std::int64_t now) {
    const auto in = r.whole("in_ms", 0, maxAheadMs), at = r.whole("at_ms", 0, wire::maxTime);
    if (at && (*at > now + maxAheadMs)) r.fail("at_ms", "is more than an hour ahead");
    return at ? std::max(*at, std::max<std::int64_t>(0, now - 10000)) : now + in.value_or(0);
}
Motion motion(const Reader &r, std::int64_t from) {
    Motion m;
    const auto type = r.oneOf<Motion::Type>("type", motionNames);
    if (!type) return r.fail("type", "is needed"), m;
    m.type = *type, m.from = from;
    if (m.type == Motion::Type::none) return m;
    m.rate = r.number("rate", -3600, 3600, 0);
    m.periodMs = std::uint32_t(r.whole("period_ms", 0, 3600000).value_or(0));
    if (const auto p = r.v3("pivot", maxReach)) {
        m.pivot = *p;
        if (m.pivot == V3{}) m.pivot.z = 1e-4f;  // the stage's middle, written out: none at all is the piece's own
    }
    if (m.type == Motion::Type::tilt) {
        if (const Value *by = r.raw("by"); by && by->is_map()) {
            std::string ignored;
            const Reader b(*by, ignored);
            m.by = {b.number("x", -60, 60, b.number("pitch", -60, 60, 0)), b.number("y", -60, 60, b.number("roll", -60, 60, 0)), 0};
            if (!ignored.empty()) r.fail("by", "is a lean of at most 60 degrees: {x = pitch, y = roll}");
        } else r.fail("by", "is needed: {x = pitch, y = roll}");
    } else if (const auto by = r.v3("by", 2 * maxReach)) m.by = *by;
    else if (m.type != Motion::Type::spin) r.fail("by", "is needed");
    if (m.type == Motion::Type::spin && m.rate == 0) r.fail("rate", "is needed");
    if (m.type == Motion::Type::slide && m.periodMs < 100) r.fail("period_ms", "is needed, at least 100");
    return m;
}
Piece piece(const Value &v, std::string &error, std::size_t n, std::int64_t now) {
    const Reader r(v, error, "pieces[" + std::to_string(n) + "].");
    Piece p;
    const auto id = r.whole("id", 1, 65535);
    const auto kind = kindOf(r.text("kind", 16));
    if (!id) r.fail("id", "is needed");
    if (!kind) r.fail("kind", "is one of tile, slab, floor, wall, beam, pillar, block, ramp, glass");
    p.id = std::uint16_t(id.value_or(0)), p.kind = kind.value_or(Kind::tile);
    p.at = {r.number("x", -maxReach, maxReach, 0), r.number("y", -maxReach, maxReach, 0), r.number("z", -maxReach, maxReach, 0)};
    p.yaw = turned(r.number("yaw", -3600, 3600, 0)), p.pitch = r.number("pitch", -90, 90, 0), p.roll = r.number("roll", -180, 180, 0);
    p.colour = r.oneOf<Colour>("colour", colourNames).value_or(Colour::base);
    // A symbol says the same as its colour: with it alone the piece gets that colour.
    if (const auto s = r.oneOf<Colour>("symbol", symbolNames); s && !r.has("colour")) p.colour = *s;
    p.state = p.before = r.oneOf<State>("state", stateNames).value_or(State::normal);
    if (const Value *m = r.raw("motion")) {
        p.motion = motion(Reader(*m, error, "pieces[" + std::to_string(n) + "].motion."), now);
        if (p.motion.type == Motion::Type::tilt) p.motion.was = {p.pitch, p.roll, 0}, p.pitch = p.roll = 0;
    }
    return p;
}
std::uint8_t rowPlace(const Reader &r, std::string_view key) { return std::uint8_t(r.whole(key, 0, 255).value_or(0)); }

/// One part of the HUD: absent stays, false goes, a table is read.
template <class T, class Fn> void part(const Reader &r, std::string_view key, wire::Part<T> &out, std::string &error, Fn &&read) {
    const Value *f = r.raw(key);
    if (!f) return;
    if (f->is_bool() && !f->as_bool()) return out.off();
    if (!f->is_map() && !f->is_array()) return r.fail(key, "is a table, or false to take it away");
    T v{};
    read(Reader(*f, error, std::string(key) + "."), v);
    out.set(std::move(v));
}
wire::Hud hud(const Reader &r, std::string &error, std::int64_t now) {
    wire::Hud h;
    const auto rows = [&](std::string_view key, std::size_t most, auto &&fn) {
        if (const auto *list = r.list(key, most))
            for (std::size_t i = 0; i < list->size(); ++i) fn(Reader((*list)[i], error, std::string(key) + "[" + std::to_string(i + 1) + "]."));
    };
    part(r, "top", h.top, error, [&](const Reader &, auto &v) {
        rows("top", wire::maxTop, [&](const Reader &t) { v.push_back({shownField(t, "label", wire::labelBytes), shownField(t, "value", wire::labelBytes)}); });
    });
    part(r, "clock", h.clock, error, [&](const Reader &t, auto &v) {
        v.ends = t.whole("ends_ms", 0, wire::maxTime).value_or(now), v.urgentS = std::uint16_t(t.whole("urgent_s", 0, 3600).value_or(10));
    });
    part(r, "board", h.board, error, [&](const Reader &t, auto &v) {
        v.title = shownField(t, "title", wire::titleBytes);
        if (const auto *list = t.list("rows", wire::maxRows))
            for (std::size_t i = 0; i < list->size(); ++i) {
                const Reader e((*list)[i], error, "board.rows[" + std::to_string(i + 1) + "].");
                v.rows.push_back({rowPlace(e, "place"), shownField(e, "name", wire::nameBytes), shownField(e, "note", wire::noteBytes),
                                  e.oneOf<Colour>("colour", colourNames).value_or(Colour::base), e.flag("me").value_or(false), e.flag("out").value_or(false)});
            }
    });
    part(r, "goal", h.goal, error, [&](const Reader &t, auto &v) {
        v.title = shownField(t, "title", wire::titleBytes), v.text = shownField(t, "text", wire::textBytes);
        if (const auto p = t.number("progress", -1e6, 1e6)) v.progress = float(std::clamp(*p, 0., 1.));
    });
    part(r, "banner", h.banner, error, [&](const Reader &t, auto &v) {
        v.title = shownField(t, "title", wire::titleBytes), v.text = shownField(t, "text", wire::textBytes);
        v.colour = t.oneOf<Colour>("colour", colourNames).value_or(Colour::base), v.tone = t.oneOf<wire::Tone>("tone", wire::toneNames).value_or(wire::Tone::info);
        v.ms = std::uint32_t(t.whole("ms", 0, 60000).value_or(2500));
    });
    part(r, "toast", h.toast, error, [&](const Reader &t, auto &v) {
        v.text = shownField(t, "text", wire::textBytes), v.tone = t.oneOf<wire::Tone>("tone", wire::toneNames).value_or(wire::Tone::info);
    });
    part(r, "count", h.count, error, [&](const Reader &t, auto &v) {
        v.from = t.whole("from_ms", 0, wire::maxTime).value_or(now), v.n = std::uint8_t(t.whole("n", 0, 10).value_or(3));
    });
    part(r, "keys", h.keys, error, [&](const Reader &, auto &v) {
        rows("keys", wire::maxKeys, [&](const Reader &k) {
            v.push_back({k.oneOf<wire::Key>("key", wire::keyNames).value_or(wire::Key::action), shownField(k, "label", wire::labelBytes)});
        });
    });
    return h;
}
wire::Rules rulesOf(const Reader &r, wire::Rules now) {
    now.damage = r.oneOf<wire::Damage>("damage", wire::damageNames).value_or(now.damage);
    now.fallDamage = r.flag("fall_damage").value_or(now.fallDamage);
    now.shove = r.flag("shove").value_or(now.shove);
    now.carsBurn = r.flag("cars_burn").value_or(now.carsBurn);
    return now;
}
/// "19:40" or an hour (19.5); -1 absent.
std::int16_t minute(const Reader &r) {
    const Value *f = r.raw("time");
    if (!f) return -1;
    if (f->is_number() && f->as_number() >= 0 && f->as_number() < 24) return std::int16_t(f->as_number() * 60);
    if (f->is_string()) {
        const auto &s = f->as_string();
        const auto digit = [&](std::size_t i) { return s[i] >= '0' && s[i] <= '9'; };
        const auto colon = s.find(':');
        if ((colon == 1 || colon == 2) && s.size() == colon + 3 && digit(0) && digit(colon - 1) && digit(colon + 1) && digit(colon + 2)) {
            const int h = std::stoi(s.substr(0, colon)), m = std::stoi(s.substr(colon + 1));
            if (h < 24 && m < 60) return std::int16_t(h * 60 + m);
        }
    }
    r.fail("time", "is a time of day like \"19:40\", or an hour from 0 to 24");
    return -1;
}
bool idText(const std::string &s) {
    return !s.empty() && s.size() <= 64 && std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
    });
}

ai::Order order(const Reader &r) {
    r.only({"session", "go", "mps", "face", "hop", "shove", "shoot", "aim", "ram", "boost", "key", "bold"});
    ai::Order o;
    if ((o.go = r.v3("go", 2 * maxReach))) o.height = r.raw("go")->find("z") && !r.raw("go")->find("z")->is_nil();
    o.mps = r.number("mps", 0, 60, 5), o.aim = r.number("aim", 0, 1, .5), o.boost = r.number("boost", 0, 1, 0);
    if (const Value *f = r.raw("face"); f && f->is_map()) o.facing = r.v3("face", 2 * maxReach);
    else o.face = r.text("face");
    o.hop = r.flag("hop").value_or(false), o.bold = r.flag("bold").value_or(false);
    o.shove = r.text("shove"), o.shoot = r.text("shoot"), o.ram = r.text("ram");
    o.key = r.oneOf<wire::Key>("key", wire::keyNames);
    return o;
}

struct Function { std::string_view name, what; };
constexpr Function functions[]{
    {"open", "Opens an arena in its own private instance: {id, origin, kill_z?, time?, weather?, rules?}; returns {arena}"},
    {"close", "Closes an arena: everybody back where they were"},
    {"rules", "Changes an arena's rules: {arena, damage?, fall_damage?, shove?, cars_burn?, kill_z?}"},
    {"build", "Adds solid pieces to the stage: {arena, pieces, replace?}"},
    {"set", "Changes the state or colour of pieces: {arena, ids | all, state?, colour?, in_ms?}"},
    {"move", "Gives pieces a motion: {arena, ids | all, motion, in_ms?}"},
    {"marks", "Draws gates, rings, beacons, arrows, walls: {arena, marks, to?}"},
    {"unmark", "Takes marks away: {arena, ids | all, to?}"},
    {"enter", "A player into the arena: {arena, session, at, team?, colour?, frozen?}"},
    {"place", "Puts a player (with their car) somewhere on the stage: {arena, session, at, frozen_ms?}"},
    {"freeze", "Holds players still, or lets them go: {arena, session?, on}"},
    {"leave", "A player out, back where they were: {session}"},
    {"loadout", "Exactly these weapons: {arena, session?, weapons, armour?, health?}"},
    {"car", "A car with the player in it: {arena, session, model, at, colour?, locked?, strong?}"},
    {"uncar", "Takes the arena's cars away: {arena, session?}"},
    {"push", "Throws a player or their car: {arena, session, by, ragdoll_ms?}"},
    {"pace", "How fast a player walks and runs, 0.8 to 1.2: {arena, session, factor}"},
    {"spectate", "Out of the game but watching: {arena, session, on}"},
    {"trail", "A wall of light behind the player's car: {arena, session, on, colour?, length_m?, height_m?}"},
    {"hud", "The match HUD: {arena, session?, top?, clock?, board?, goal?, banner?, toast?, count?, keys?}"},
    {"state", "Where everybody is: {players, clock}, in the stage's frame"},
    {"ai_add", "A new AI player of an arena, not inside yet: {arena, name, look?}; returns {session}"},
    {"ai_remove", "Takes an AI player away: {session}"},
    {"ai_do", "What AI players are to do until told otherwise: {arena, orders}"},
    {"supported", "Whether that player can be in an arena: [arena] is on and their game knows arenas"},
    {"here", "Whether that player stands in the world: their game has loaded, pages get answers"},
};

}  // namespace

Settings Settings::parse(const Value *table) {
    Settings s;
    if (!table || table->is_nil()) return s;
    std::string error;
    if (!table->is_map()) throw std::runtime_error("gameplay.toml: [arena] must be a table");
    const Reader r(*table, error);
    r.only({"enabled", "max_arenas", "max_ai"});
    s.enabled = r.flag("enabled").value_or(false);
    s.maxArenas = int(r.whole("max_arenas", 1, 64).value_or(s.maxArenas));
    s.maxAi = int(r.whole("max_ai", 0, 128).value_or(s.maxAi));
    if (!error.empty()) throw std::runtime_error("gameplay.toml: [arena] " + error);
    return s;
}

void Service::bind(scr::ResourceManager &resources) {
    for (const auto &f : functions) {
        const std::string name = "arena." + std::string(f.name);
        auto st = resources.register_function(name, "sixm.arena", [this, &f, name](const scr::NativeCall &call, const Value::Array &args) -> scr::Result<Value> {
            if (args.size() != 1 || !args.front().is_map()) return scr::Status{E::InvalidArgument, name + " takes one table: " + std::string(f.what)};
            return this->call(f.name, std::string(call.resource), args.front());
        }, std::string(f.what));
        if (!st) throw std::runtime_error(name + ": " + st.message());
    }
}

Where Service::world(const Arena &a, const Spot &s) const {
    auto at = a.setup().frame.toWorld(s.at);
    at.z += bodyM;
    return {at, wire::worldHeading(a.setup().frame, s.heading)};
}
Arena *Service::arenaOf(const std::string &session) const {
    const auto g = where_.find(session);
    if (g == where_.end()) return nullptr;
    const auto it = arenas_.find(g->second.arena);
    return it == arenas_.end() ? nullptr : it->second.arena.get();
}

scr::Result<Value> Service::call(std::string_view name, const std::string &resource, const Value &args) {
    std::string error;
    const std::string say = "arena." + std::string(name) + ": ";
    const auto wrong = [&](const std::string &why) { return scr::Status{E::InvalidArgument, say + why}; };
    const auto refused = [&](const std::string &why) { return scr::Status{E::InvalidState, say + why}; };
    const Reader r(args, error);
    const std::string session = r.text("session");
    const auto now = host_.now();
    if (name == "supported") {
        if (session.empty()) return wrong("session is needed");
        return Value(settings_.enabled && clients_.contains(session));
    }
    if (name == "here") {
        if (session.empty()) return wrong("session is needed");
        return Value(host_.seen(session).has_value());
    }
    if (!settings_.enabled) return refused("off: [arena] enabled is not true in gameplay.toml");

    if (name == "open") {
        r.only({"id", "origin", "kill_z", "time", "weather", "rules"});
        const auto id = r.text("id");
        const auto origin = r.v3("origin", 20000);
        Setup s;
        if (!idText(id)) r.fail("id", "is 1 to 64 of A-Z, a-z, 0-9, '.', '_', '-'");
        if (!origin) r.fail("origin", "is needed: {x, y, z, heading}");
        else {
            const Reader o(*r.raw("origin"), error, "origin.");
            s.frame = {*origin, turned(-o.number("heading", -3600, 3600, 0))};  // clockwise here, the shared frame turns the other way
        }
        s.killZ = r.number("kill_z", -maxReach, maxReach, -50);
        s.minute = minute(r);
        s.weather = r.text("weather", wire::labelBytes);
        if (!wire::plain(s.weather, wire::labelBytes)) r.fail("weather", "is a plain text");
        if (const Value *q = r.raw("rules")) {
            const Reader t(*q, error, "rules.");
            t.only({"damage", "fall_damage", "shove", "cars_burn"});
            s.rules = rulesOf(t, {});
        }
        if (!error.empty()) return wrong(error);
        const auto starts = host_.running(resource);
        for (auto it = arenas_.begin(); it != arenas_.end();) {
            const auto was = it++;
            if (was->second.resource == resource && was->second.starts != starts) close(was->first, wire::Why::closed);  // of its life before
            else if (was->second.resource == resource && was->second.name == id) return refused("\"" + id + "\" is open already");
        }
        if (arenas_.size() >= std::size_t(settings_.maxArenas)) return refused("limit: " + std::to_string(settings_.maxArenas) + " arenas are open ([arena] max_arenas)");
        const auto n = ++lastId_;
        arenas_[n] = {std::make_unique<Arena>(n, std::move(s)), resource, id, "arena:" + std::to_string(n), starts};
        std::cout << "{\"event\":\"arena_opened\",\"arena\":" << n << ",\"id\":\"" << id << "\",\"resource\":\"" << resource << "\"}\n";
        return Value::map({{"arena", Value(std::int64_t(n))}});
    }
    if (name == "leave") {
        r.only({"session", "arena"});
        if (session.empty()) r.fail("session", "is needed");
        if (!error.empty()) return wrong(error);
        const auto g = where_.find(session);
        if (g == where_.end() || !room(g->second.arena) || room(g->second.arena)->resource != resource) return Value(false);
        leave(session, wire::Why::left);
        return Value(true);
    }
    if (name == "ai_remove") {
        r.only({"session"});
        if (session.empty()) r.fail("session", "is needed");
        if (!error.empty()) return wrong(error);
        const auto *m = crew_.find(session);
        const Room *of = m ? room(m->arena) : nullptr;
        if (!of || of->resource != resource) return Value(false);
        dismiss(session, wire::Why::left);
        return Value(true);
    }

    const auto id = r.whole("arena", 1, 0xFFFFFFFFLL);
    if (!id) return wrong(error.empty() ? "arena is needed" : error);
    Room *const at = room(std::uint32_t(*id));
    if (!at || at->resource != resource) return refused("closed: no arena " + std::to_string(*id) + " of this resource");
    Arena &a = *at->arena;
    const bool one = r.has("session");
    /// Everybody it is meant for: the one named, or all inside.
    const auto whom = [&] {
        std::vector<std::string> out;
        for (const auto &[who, p] : a.players())
            if (!one || who == session) out.push_back(who);
        return out;
    };

    if (name == "close") {
        r.only({"arena"});
        if (!error.empty()) return wrong(error);
        close(a.id(), wire::Why::closed);
        return Value(true);
    }
    if (name == "ai_add") {
        r.only({"arena", "name", "look"});
        const auto who = r.text("name", ai::nameBytes + ai::suffix.size());
        const auto look = r.whole("look", 1, 1000);
        if (who.empty() || who.size() > ai::nameBytes + (who.ends_with(ai::suffix) ? ai::suffix.size() : 0) || !usablePlayerName(who))
            r.fail("name", "is a plain text of 1 to " + std::to_string(ai::nameBytes) + " letters");
        if (!error.empty()) return wrong(error);
        if (!host_.entity || !host_.show) return refused("unsupported: this server has no AI players");
        if (crew_.size() >= std::size_t(settings_.maxAi)) return refused("limit: " + std::to_string(settings_.maxAi) + " AI players are there ([arena] max_ai)");
        auto &m = crew_.add(a.id(), who, look ? std::optional(int(*look) - 1) : std::nullopt, host_.entity());
        m.health = host_.mostHealth;
        clients_.insert(m.session);
        return Value::map({{"session", Value(m.session)}});
    }
    if (name == "ai_do") {
        r.only({"arena", "orders"});
        const auto *list = r.list("orders", 256);
        if (!list) r.fail("orders", "is needed: a list");
        for (std::size_t i = 0; list && i < list->size() && error.empty(); ++i) {
            const Reader e((*list)[i], error, "orders[" + std::to_string(i + 1) + "].");
            const auto who = e.text("session");
            if (who.empty()) e.fail("session", "is needed");
            auto o = order(e);
            // One that has just left is no mistake of the resource.
            if (auto *m = crew_.find(who); m && error.empty())
                if (const auto *p = a.find(who)) crew_.order(*m, std::move(o), p->serial);
        }
        if (!error.empty()) return wrong(error);
        return Value(true);
    }
    if (name == "rules") {
        r.only({"arena", "damage", "fall_damage", "shove", "cars_burn", "kill_z"});
        const auto next = rulesOf(r, a.setup().rules);
        const auto kill = r.number("kill_z", -maxReach, maxReach);
        if (!error.empty()) return wrong(error);
        a.rules(next, kill ? std::optional(float(*kill)) : std::nullopt);
        return Value(true);
    }
    if (name == "build") {
        r.only({"arena", "pieces", "replace"});
        std::vector<Piece> pieces;
        if (const auto *list = r.list("pieces", maxPieces))
            for (std::size_t i = 0; i < list->size() && error.empty(); ++i) pieces.push_back(piece((*list)[i], error, i + 1, now));
        else r.fail("pieces", "is needed: a list");
        const bool replace = r.flag("replace").value_or(false);
        if (!error.empty()) return wrong(error);
        if (auto why = a.build(pieces, replace, now); !why.empty()) return wrong(why);
        return Value(true);
    }
    if (name == "set" || name == "move") {
        const bool set = name == "set";
        if (set) r.only({"arena", "ids", "all", "state", "colour", "in_ms", "at_ms"});
        else r.only({"arena", "ids", "all", "motion", "in_ms", "at_ms"});
        const auto ids = which(r, maxPieces);
        const auto from = when(r, now);
        std::string why;
        if (set) {
            const auto state = r.oneOf<State>("state", stateNames);
            const auto colour = r.oneOf<Colour>("colour", colourNames);
            if (!state && !colour) r.fail("state", "or colour is needed");
            if (!error.empty()) return wrong(error);
            why = a.set(ids, state, colour, from);
        } else {
            const Value *m = r.raw("motion");
            if (!m) r.fail("motion", "is needed");
            const auto motion_ = m ? motion(Reader(*m, error, "motion."), from) : Motion{};
            if (!error.empty()) return wrong(error);
            why = a.move(ids, motion_);
        }
        return why.empty() ? scr::Result<Value>(Value(true)) : wrong(why);
    }
    if (name == "marks" || name == "unmark") {
        const auto to = r.text("to");
        if (name == "marks") {
            r.only({"arena", "marks", "to"});
            std::vector<Mark> marks;
            std::map<std::uint16_t, std::string> with;
            const auto *list = r.list("marks", maxMarks);
            if (!list) r.fail("marks", "is needed: a list");
            for (std::size_t i = 0; list && i < list->size() && error.empty(); ++i) {
                const Reader e((*list)[i], error, "marks[" + std::to_string(i + 1) + "].");
                Mark m;
                const auto n = e.whole("id", 1, 65535);
                const auto kind = e.oneOf<MarkKind>("kind", markNames);
                if (!n || !kind) e.fail(n ? "kind" : "id", "is needed");
                m.id = std::uint16_t(n.value_or(0)), m.kind = kind.value_or(MarkKind::gate);
                m.at = {e.number("x", -maxReach, maxReach, 0), e.number("y", -maxReach, maxReach, 0), e.number("z", -maxReach, maxReach, 0)};
                m.to = e.v3("to", maxReach).value_or(m.at);
                m.heading = turned(e.number("heading", -3600, 3600, 0)), m.radius = e.number("radius", 0, maxReach, 4);
                m.colour = e.oneOf<Colour>("colour", colourNames).value_or(Colour::base);
                marks.push_back(m);
                // Of a player who has just left: there is nobody to go with, which is no mistake of the resource.
                if (const auto who = e.text("session"); !who.empty()) {
                    if (a.find(who)) with[m.id] = who;
                    else marks.pop_back();
                }
            }
            if (!error.empty()) return wrong(error);
            if (!to.empty() && !a.find(to)) return Value(false);
            if (auto why = a.marks(marks, to, with); !why.empty()) return wrong(why);
            return Value(true);
        }
        r.only({"arena", "ids", "all", "to"});
        const auto ids = which(r, maxMarks);
        if (!error.empty()) return wrong(error);
        if (!to.empty() && !a.find(to)) return Value(false);
        a.unmark(ids, to);
        return Value(true);
    }
    if (name == "hud") {
        r.only({"arena", "session", "top", "clock", "board", "goal", "banner", "toast", "count", "keys"});
        auto h = hud(r, error, now);
        if (!error.empty()) return wrong(error);
        if (one && !a.find(session)) return Value(false);
        a.hud(session, std::move(h));
        return Value(true);
    }
    if (name == "state") {
        Value::Array players;
        for (const auto &[who, p] : a.players()) {
            Value v = Value::map({{"session", Value(who)}, {"alive", Value(!p.dead)}, {"watching", Value(p.watching)}, {"there", Value(p.there)}, {"in_car", Value(p.seen && p.seen->car != 0)}});
            const V3 q = p.seen ? a.feet(*p.seen) : p.spot.at;
            v.set("x", Value(double(q.x))), v.set("y", Value(double(q.y))), v.set("z", Value(double(q.z)));
            const V3 way = p.seen ? p.seen->velocity : V3{};
            v.set("speed", Value(double(std::hypot(way.x, way.y, way.z))));
            v.set("heading", Value(double(p.seen ? wire::stageHeading(a.setup().frame, p.seen->heading) : p.spot.heading)));
            v.set("team", Value(std::int64_t(p.team)));
            if (p.piece >= 0) v.set("piece", Value(std::int64_t(p.piece)));
            if (isAi(who)) v.set("ai", Value(true));
            players.push_back(std::move(v));
        }
        return Value::map({{"players", Value(std::move(players))}, {"clock", Value(now)}});
    }
    if (name == "freeze") {
        r.only({"arena", "session", "on"});
        const auto on = r.flag("on");
        if (!on) r.fail("on", "is needed");
        if (!error.empty()) return wrong(error);
        if (one && !a.find(session)) return Value(false);
        a.freeze(session, *on);
        return Value(true);
    }
    if (name == "loadout") {
        r.only({"arena", "session", "weapons", "armour", "health"});
        wire::Loadout l{a.id(), {}, -1, -1};
        std::vector<ai::Arm> arms;
        const auto *list = r.list("weapons", wire::maxWeapons);
        if (!list) r.fail("weapons", "is needed: a list, {} for none");
        for (std::size_t i = 0; list && i < list->size(); ++i) {
            const Reader e((*list)[i], error, "weapons[" + std::to_string(i + 1) + "].");
            const auto weapon = e.text("name", 64);
            const auto hash = starter::weaponHash(weapon);
            arms.push_back(ai::armOf(hash.value_or(0), weapon));
            if (!hash) e.fail("name", "is the game's name of a weapon or its hash \"0x5875B5DC\"");
            l.weapons.push_back({hash.value_or(0), std::uint16_t(e.whole("ammo", 0, 9999).value_or(250))});
        }
        // 0 to 100, as the game counts both.
        if (const auto v = r.number("armour", 0, 100)) l.armour = std::int16_t(std::lround(*v * 10));
        if (const auto v = r.number("health", 1, 100)) l.health = std::int16_t(std::lround(*v * 10));
        if (!error.empty()) return wrong(error);
        const auto all = whom();
        for (const auto &who : all) {
            where_[who].loadout = l;
            direct_.push_back({who, l});
            if (auto *m = crew_.find(who)) m->arms = arms;
            if (l.armour >= 0 || l.health >= 0) host_.health(who, l.health, l.armour);
        }
        return Value(!one || !all.empty());
    }
    if (name == "uncar") {
        r.only({"arena", "session"});
        if (!error.empty()) return wrong(error);
        bool any = false;
        for (const auto &who : whom()) any = any || where_[who].car, dropCar(who, true);
        return Value(any);
    }

    // What is left is about one player.
    if (session.empty()) return wrong(error.empty() ? "session is needed" : error);
    if (name == "enter") {
        r.only({"arena", "session", "at", "team", "colour", "frozen"});
        const auto spot = r.spot("at");
        const auto team = r.whole("team", 0, 255);
        const auto colour = r.oneOf<Colour>("colour", colourNames);
        const bool frozen = r.flag("frozen").value_or(false);
        if (!error.empty()) return wrong(error);
        auto g = where_.find(session);
        if (g != where_.end() && g->second.arena == a.id()) {
            a.dress(session, team ? std::optional(std::uint8_t(*team)) : std::nullopt, colour);
            if (spot) {
                if (r.has("frozen")) a.freeze(session, frozen);
                const auto back = *a.find(session);
                if (!back.playing()) host_.health(session, 1000, -1), host_.revive(session, world(a, *spot));
                focus(session, g->second, {});
                a.place(session, *spot, std::nullopt, now);
            }
            return Value(true);
        }
        if (!spot) return wrong("at is needed: {x, y, z, heading}");
        if (!clients_.contains(session)) return refused("unsupported: their game does not know arenas");
        const auto seen = host_.seen(session);
        if (!seen) return refused("away: they are not in the world now");
        if (a.full()) return refused("full: " + std::to_string(maxPlayers) + " players");
        if (g != where_.end()) {
            Room *old = room(g->second.arena);
            if (old && old->resource != resource) return refused("busy: they are in an arena of " + old->resource);
            dropCar(session, false);
            if (old) old->arena->leave(session, wire::Why::left, true);
            g->second.arena = a.id(), g->second.loadout.reset();
        } else {
            g = where_.emplace(session, Guest{}).first;
            g->second.arena = a.id(), g->second.stay = host_.stay(session);
            g->second.back = {seen->at, seen->heading};
            if (seen->car) g->second.back.at.z += bodyM;  // a car's origin is low: rather a step down than into the ground
            if (homeward(session, *seen)) g->second.back = homeward_[session].back;
            homeward_.erase(session);
            g->second.armour = host_.armour(session);
        }
        if (!host_.move(session, {at->instance, {}, {}})) {
            where_.erase(session);
            return refused("away: they are not playing");
        }
        host_.crossed(session, true);
        host_.health(session, 1000, 0);
        host_.revive(session, world(a, *spot));
        focus(session, g->second, {});
        if (auto *m = crew_.find(session)) m->arena = a.id();
        room(a.id())->dressAt = now;
        a.enter(session, seen->entity, *spot, std::uint8_t(team.value_or(0)), colour.value_or(Colour::base), frozen, now);
        return Value(true);
    }
    const Player *const p = a.find(session);
    /// Somebody dead or watching is about to play again.
    const auto wake = [&](const Spot &spot) {
        if (!p->playing()) {
            host_.health(session, 1000, -1);
            if (host_.revive(session, world(a, spot)) && where_[session].loadout) direct_.push_back({session, *where_[session].loadout});
        }
        focus(session, where_[session], {});
    };
    if (name == "place") {
        r.only({"arena", "session", "at", "frozen_ms"});
        const auto spot = r.spot("at");
        const auto frozen = r.whole("frozen_ms", 0, maxAheadMs);
        if (!spot) r.fail("at", "is needed: {x, y, z, heading}");
        if (!error.empty()) return wrong(error);
        if (!p) return Value(false);
        wake(*spot);
        a.place(session, *spot, frozen, now);
        return Value(true);
    }
    if (name == "car") {
        r.only({"arena", "session", "model", "at", "colour", "locked", "strong"});
        const auto spot = r.spot("at");
        const auto model = r.text("model", 64);
        const auto colour = r.oneOf<Colour>("colour", colourNames);
        Car car;
        car.colour = colour.value_or(Colour::base), car.locked = r.flag("locked").value_or(true), car.strong = r.flag("strong").value_or(false);
        if (!spot) r.fail("at", "is needed: {x, y, z, heading}");
        if (model.empty()) r.fail("model", "is needed");
        if (!error.empty()) return wrong(error);
        if (!p) return refused("away: they are not in this arena");
        dropCar(session, false);
        std::string why;
        const auto made = host_.car(resource, session, model, at->instance, world(a, *spot), why);
        if (!made) return refused(why.empty() ? "the car could not be made" : why);
        car.ref = *made;
        if (auto *m = crew_.find(session)) m->vehicle = made->id, m->carAt = now, m->carWas = {};
        where_[session].car = car;
        wake(*spot);
        a.place(session, *spot, std::nullopt, now);  // there by the time their car is
        return Value(true);
    }
    if (name == "push") {
        r.only({"arena", "session", "by", "ragdoll_ms"});
        const auto by = r.v3("by", wire::maxSpeed);
        const auto ragdoll = r.whole("ragdoll_ms", 0, 10000);
        if (!by) r.fail("by", "is needed: {x, y, z} in metres a second");
        if (!error.empty()) return wrong(error);
        if (!p) return Value(false);
        a.push(session, *by, std::uint16_t(ragdoll.value_or(0)));
        return Value(true);
    }
    if (name == "pace") {
        r.only({"arena", "session", "factor"});
        const auto factor = r.number("factor", wire::minPace, wire::maxPace);
        if (!factor) r.fail("factor", "is needed: 0.8 to 1.2, 1 as always");
        if (!error.empty()) return wrong(error);
        if (!p) return Value(false);
        a.pace(session, std::clamp(float(*factor), wire::minPace, wire::maxPace));
        return Value(true);
    }
    if (name == "spectate") {
        r.only({"arena", "session", "on"});
        const auto on = r.flag("on");
        if (!on) r.fail("on", "is needed");
        if (!error.empty()) return wrong(error);
        if (!p) return Value(false);
        if (*on) dropCar(session, true);
        if (!p->playing()) host_.health(session, 1000, 0), host_.revive(session, world(a, p->spot));
        if (!*on) focus(session, where_[session], {});
        a.spectate(session, *on, now);
        return Value(true);
    }
    if (name == "trail") {
        r.only({"arena", "session", "on", "colour", "length_m", "height_m"});
        const auto on = r.flag("on");
        const auto colour = r.oneOf<Colour>("colour", colourNames);
        const auto length = r.number("length_m", 4, maxReach, 60), height = r.number("height_m", .2, 20, 1.2);
        if (!on) r.fail("on", "is needed");
        if (!error.empty()) return wrong(error);
        if (!p) return Value(false);
        a.trail(session, *on, colour.value_or(p->colour), length, height);
        return Value(true);
    }
    return wrong("there is no such function");
}

void Service::focus(const std::string &session, Guest &g, const std::string &target) {
    if (g.watching == target) return;
    g.watching = target;
    host_.watch(session, target);
}
void Service::dropCar(const std::string &session, bool tell) {
    const auto g = where_.find(session);
    if (g == where_.end() || !g->second.car) return;
    const auto id = g->second.car->ref.id;
    g->second.car.reset();
    if (auto *m = crew_.find(session)) m->vehicle.clear(), m->car = 0, m->body.car = false;
    if (auto *a = arenaOf(session)) {
        a->car(session, 0, host_.now());
        if (tell) direct_.push_back({session, wire::Car{a->id()}});
    }
    host_.uncar(id);
}
/// Where the feet go: the pose they came with is their body's.
wire::Leave Service::wayBack(const Guest &g, wire::Why why) {
    return {g.arena, why, {g.back.at.x, g.back.at.y, g.back.at.z - bodyM}, turned(g.back.heading)};
}
/// Whether their avatar still stands where an arena left it. It jumps when it is taken along, and walks at 10 m/s at most.
bool Service::homeward(const std::string &session, const Seen &seen) {
    const auto it = homeward_.find(session);
    if (it == homeward_.end()) return false;
    auto &h = it->second;
    const auto apart = [](V3 a, V3 b) { return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z); };
    const float home = apart(seen.at, h.back.at), stage = apart(seen.at, h.from);
    const bool jumped = apart(seen.at, std::exchange(h.last, seen.at)) > 15.f;
    const bool late = host_.now() - h.at > 20000 && (stage > 30.f || apart(h.from, h.back.at) < 30.f);
    if (home >= 3.f && !(jumped && (home < 30.f || stage > 60.f)) && !late) return true;
    homeward_.erase(it);
    return false;
}
void Service::leave(const std::string &session, wire::Why why, bool connected) {
    const auto it = where_.find(session);
    if (it == where_.end()) return;
    dropCar(session, false);
    const Guest g = it->second;
    if (connected) focus(session, it->second, {});
    std::optional<V3> from;
    if (const auto seen = host_.seen(session)) from = seen->at;
    if (auto *r = room(g.arena)) {
        if (const auto *p = r->arena->find(session); !from && p && p->seen) from = p->seen->at;  // their body is being made anew
        r->arena->leave(session, why);
    }
    where_.erase(session);  // from here on nothing asks the arena about them
    std::erase_if(direct_, [&](const auto &d) { return d.first == session; });
    host_.health(session, 1000, g.armour);  // also of somebody who is gone: it is saved with their character
    host_.revive(session, g.back);
    host_.crossed(session, false);
    if (isAi(session)) return void(host_.move(session, g.stay));
    if (!connected) return void(homeward_.erase(session));
    if (const auto *r = room(g.arena); r && host_.dress) {
        std::vector<Host::Dressed> all;
        for (const auto &[who, p] : r->arena->players())
            if (const auto *m = crew_.find(who)) all.push_back({m->id, m->entity, nullptr});
        if (!all.empty()) host_.dress(session, all);
    }
    if (from) homeward_[session] = {g.back, *from, *from, host_.now()};
    host_.move(session, g.stay);
    direct_.push_back({session, wayBack(g, why)});
}
void Service::close(std::uint32_t id, wire::Why why) {
    Room *r = room(id);
    if (!r) return;
    std::vector<std::string> crew, all;
    for (const auto &[who, m] : crew_.all())
        if (m.arena == id) crew.push_back(who);
    for (const auto &who : crew) dismiss(who, why);
    for (const auto &[who, p] : r->arena->players()) all.push_back(who);
    for (const auto &who : all) leave(who, why);
    crew_.forget(id);
    for (auto &h : r->arena->takeHappened()) pending_.push_back({id, std::move(h)});
    std::cout << "{\"event\":\"arena_closed\",\"arena\":" << id << ",\"resource\":\"" << r->resource << "\",\"players\":" << all.size() << "}\n";
    arenas_.erase(id);
}

void Service::setClient(const std::string &session, bool on) {
    if (on) return void(clients_.insert(session));
    gone(session, false);
    clients_.erase(session), meters_.erase(session);
}
void Service::gone(const std::string &session, bool connected) {
    homeward_.erase(session);
    const auto g = where_.find(session);
    if (g == where_.end()) return;
    const auto back = wayBack(g->second, wire::Why::quit);
    leave(session, wire::Why::quit, false);
    if (connected) direct_.push_back({session, back});
}

std::string Service::ask(const std::string &session, const wire::Ask &q) {
    const auto now = host_.now();
    auto &m = meters_.try_emplace(session, Meter{60, now}).first->second;
    m.left = std::min(60., m.left + double(now - m.at) * .03), m.at = now;
    if (m.left < 1) return ++counters_.refused, "too frequent";
    m.left -= 1, ++counters_.asks;
    if (q.what == wire::Ask::What::clock) {
        if (!clients_.contains(session)) return "unsupported";
        direct_.push_back({session, wire::Clock{q.serial, now}});
        return {};
    }
    const auto g = where_.find(session);
    Arena *a = arenaOf(session);
    if (!a || a->id() != q.arena) return "not in that arena";
    switch (q.what) {
    case wire::Ask::What::ready: a->built(session, q.serial); break;
    case wire::Ask::What::at:
        if (const auto spot = a->arrived(session, q.serial)) host_.stand(session, world(*a, *spot));
        break;
    case wire::Ask::What::cannot:
        if (q.serial != a->stage().build()) break;  // a newer stage is on its way there
        std::cout << "{\"event\":\"arena_cannot\",\"arena\":" << q.arena << ",\"session\":\"" << session << "\",\"build\":" << q.serial << "}\n";
        leave(session, wire::Why::cannot);
        host_.tell(session, "Your game could not build this arena, so you are back where you were. Restarting the game usually helps.");
        break;
    case wire::Ask::What::lost:
        std::cout << "{\"event\":\"arena_lost\",\"arena\":" << q.arena << ",\"session\":\"" << session << "\"}\n";
        leave(session, wire::Why::left);
        host_.tell(session, "Your game did not answer for too long, so you left the arena.");
        break;
    case wire::Ask::What::key: a->key(session, q.key, now); break;
    case wire::Ask::What::shove: a->shove(session, q.entity, q.heading, now); break;
    case wire::Ask::What::hit: a->ran(session, q.entity, q.speed, now); break;
    case wire::Ask::What::watch:
        if (const auto *p = a->find(session); p && p->watching)
            for (const auto &[who, o] : a->players())
                if (o.entity == q.entity && who != session) focus(session, g->second, who);
        break;
    default: break;
    }
    return {};
}

std::optional<wire::Rules> Service::rules(const std::string &session) const {
    const auto *a = arenaOf(session);
    return a ? std::optional(a->setup().rules) : std::nullopt;
}
bool Service::mayHurt(const std::string &by, const std::string &whom) const {
    const auto *a = arenaOf(by);
    return a && a->mayHurt(by, whom, host_.now());
}
void Service::hurt(const std::string &by, const std::string &whom, int damage) {
    if (auto *a = arenaOf(whom)) a->hurt(by, whom, damage);
}
bool Service::died(const std::string &session, const std::string &by, const std::string &cause, std::uint32_t weapon) {
    auto *a = arenaOf(session);
    return a && a->died(session, by, cause, weapon);
}
std::optional<Where> Service::home(const std::string &session) const {
    const auto *a = arenaOf(session);
    const auto *p = a ? a->find(session) : nullptr;
    return p ? std::optional(world(*a, p->spot)) : std::nullopt;
}

void Service::raise(std::uint32_t arena, Happened h) {
    Value v = Value::map({{"arena", Value(std::int64_t(arena))}, {"session", Value(h.session)}});
    using W = Happened::What;
    if (!h.by.empty()) v.set(h.what == W::died ? "killer" : "by", Value(h.by));
    switch (h.what) {
    case W::ready:
        if (h.slow) v.set("slow", Value(true));
        break;
    case W::step:
        v.set("piece", Value(std::int64_t(h.piece)));
        if (h.was >= 0) v.set("was", Value(std::int64_t(h.was)));
        break;
    case W::died:
        v.set("cause", Value(h.text));
        if (h.weapon) {
            char b[16];
            std::snprintf(b, sizeof b, "0x%08X", unsigned(h.weapon));
            v.set("weapon", Value(std::string(b)));
        }
        break;
    case W::hit: v.set("damage", Value(std::int64_t(std::lround(h.amount)))); break;
    case W::carHit: v.set("speed", Value(double(h.amount))); break;
    case W::key: v.set("key", Value(h.text)); break;
    case W::left: v.set("reason", Value(h.text)); break;
    default: break;
    }
    host_.emit(happenedNames[std::size_t(h.what)], v);
}
void Service::events() {
    for (auto &[id, r] : arenas_)
        for (auto &h : r.arena->takeHappened()) {
            ranOver(*r.arena, h);
            pending_.push_back({id, std::move(h)});
        }
    // A resource that hears one calls back in here: what follows from that waits for the next tick.
    for (auto &[id, h] : std::exchange(pending_, {})) raise(id, std::move(h));
}

void Service::step() {
    if (arenas_.empty() && direct_.empty() && pending_.empty() && homeward_.empty()) return;
    const auto now = host_.now();
    for (auto it = homeward_.begin(); it != homeward_.end();) {
        const auto &session = (it++)->first;  // homeward() may take it away
        if (const auto seen = host_.seen(session)) homeward(session, *seen);
    }
    std::vector<std::uint32_t> orphans;
    for (const auto &[id, r] : arenas_)
        if (host_.running(r.resource) != r.starts) orphans.push_back(id);
    for (const auto id : orphans) close(id, wire::Why::closed);

    std::vector<std::string> strayed, dead;
    for (auto &[session, g] : where_) {
        Room *r = room(g.arena);
        if (!r || host_.stay(session).instance != r->instance) {  // another resource took them elsewhere
            strayed.push_back(session);
            continue;
        }
        const auto *p = r->arena->find(session);
        if (g.car && !g.car->told)
            if (const auto entity = host_.carEntity(g.car->ref.id)) {
                g.car->told = true;
                if (auto *m = crew_.find(session)) m->car = entity;
                r->arena->car(session, entity, now);
                direct_.push_back({session, wire::Car{r->arena->id(), entity, g.car->ref.spawn, g.car->colour, g.car->locked, g.car->strong}});
            }
        if (g.car && g.car->told && p && !p->car) {  // lost: arena.car_lost has been said
            host_.uncar(g.car->ref.id);
            g.car.reset();
        }
        if (p && p->watching) {
            const auto *o = r->arena->find(g.watching);
            if (!o || !o->playing()) {
                std::string next;
                for (const auto &[who, q] : r->arena->players())
                    if (q.playing()) {
                        next = who;
                        break;
                    }
                focus(session, g, next);
            }
        }
    }
    for (const auto &session : strayed) {
        // In whose instance they are now is that resource's business. Where they stand is safe: the ground they came from.
        where_[session].stay = host_.stay(session);
        leave(session, wire::Why::left);
    }
    crewStep(now);
    for (auto &[id, r] : arenas_) r.arena->step(now, host_.seen);
    events();
    flush();
}

void Service::flush() {
    std::erase_if(direct_, [](const auto &d) { return isAi(d.first); });
    std::map<std::string, std::vector<std::string>> mail;
    for (auto &[session, m] : std::exchange(direct_, {}))
        if (std::holds_alternative<wire::Leave>(m) || std::holds_alternative<wire::Clock>(m)) wire::append(mail[session], wire::encode(m));
        else direct_.push_back({session, std::move(m)});
    for (auto &[id, r] : arenas_)
        for (const auto &o : r.arena->takeOut()) {
            if (isAi(o.to)) continue;
            if (const auto *push = std::get_if<wire::Push>(&o.message))
                for (const auto &[who, p] : r.arena->players())
                    if (auto *m = p.entity == push->entity ? crew_.find(who) : nullptr) ai::push(m->body, push->speed, push->ragdollMs, host_.now());
            const auto text = wire::encode(o.message);
            if (!o.to.empty()) {
                if (r.arena->find(o.to)) wire::append(mail[o.to], text);
            } else
                for (const auto &[who, p] : r.arena->players())
                    if (!isAi(who)) wire::append(mail[who], text);
        }
    // Weapons and cars after the Stage and the Place they belong to.
    for (auto &[session, m] : std::exchange(direct_, {})) wire::append(mail[session], wire::encode(m));
    for (const auto &[session, frames] : mail)
        for (const auto &f : frames) {
            auto text = wire::noticeText(f);
            ++counters_.notices, counters_.bytes += text.size(), counters_.largest = std::max<std::uint64_t>(counters_.largest, text.size());
            host_.notice(session, std::move(text));
        }
}

// ---- AI players ----------------------------------------------------------------------------------------------------------

/// Whatever the service asks its host about somebody: of an AI player it knows it itself.
void Service::crewSeam() {
    const auto of = [this](const std::string &s) { return isAi(s) ? crew_.find(s) : nullptr; };
    host_.seen = [this, of, ask = std::move(host_.seen)](const std::string &s) -> std::optional<Seen> {
        if (!isAi(s)) return ask(s);
        const auto *m = of(s);
        const auto *a = arenaOf(s);
        if (!m) return std::nullopt;
        const auto seen = a ? crew_.seen(*m, a->setup().frame) : std::nullopt;
        return seen ? seen : Seen{m->entity};
    };
    host_.stay = [of, ask = std::move(host_.stay)](const std::string &s) {
        if (!isAi(s)) return ask(s);
        const auto *m = of(s);
        return Stay{m ? m->instance : std::string(), {}, {}};
    };
    host_.move = [this, of, ask = std::move(host_.move)](const std::string &s, const Stay &to) {
        if (!isAi(s)) return ask(s, to);
        auto *m = of(s);
        if (!m) return false;
        if (to.instance != m->instance && !m->instance.empty()) host_.hide(*m);
        m->instance = to.instance, m->placed = false;
        return true;
    };
    host_.stand = [ask = std::move(host_.stand)](const std::string &s, const Where &at) { if (!isAi(s)) ask(s, at); };
    host_.health = [this, of, ask = std::move(host_.health)](const std::string &s, int health, int armour) {
        if (!isAi(s)) return ask(s, health, armour);
        if (auto *m = of(s)) {
            if (health >= 0) m->health = std::max(1, host_.mostHealth * std::min(health, 1000) / 1000);
            if (armour >= 0) m->armour = host_.mostArmour * std::min(armour, 1000) / 1000;
        }
    };
    host_.armour = [ask = std::move(host_.armour)](const std::string &s) { return isAi(s) ? 0 : ask(s); };
    host_.revive = [ask = std::move(host_.revive)](const std::string &s, const Where &at) { return !isAi(s) && ask(s, at); };
    host_.crossed = [ask = std::move(host_.crossed)](const std::string &s, bool in) { if (!isAi(s)) ask(s, in); };
    host_.watch = [ask = std::move(host_.watch)](const std::string &s, const std::string &target) { if (!isAi(s)) ask(s, target); };
    host_.car = [this, ask = std::move(host_.car)](const std::string &resource, const std::string &s, const std::string &model, const std::string &instance,
                                                   const Where &at, std::string &why) -> std::optional<CarRef> {
        if (!isAi(s)) return ask(resource, s, model, instance, at, why);
        if (!host_.aiCar) return why = "unsupported: no cars for AI players", std::nullopt;
        return host_.aiCar(resource, model, instance, at, why);
    };
}

const ai::Member *Service::aiAt(const std::string &vehicle) const {
    for (const auto &[who, m] : crew_.all())
        if (!vehicle.empty() && m.vehicle == vehicle) return &m;
    return nullptr;
}

void Service::dismiss(const std::string &session, wire::Why why) {
    const auto *m = crew_.find(session);
    if (!m) return;
    if (host_.dress)
        if (const auto *r = room(m->arena))
            for (const auto &[who, p] : r->arena->players())
                if (!isAi(who)) host_.dress(who, {{m->id, m->entity, nullptr}});
    leave(session, why);
    clients_.erase(session);
    crew_.remove(session);
}

bool Service::wound(const std::string &session, const std::string &by, int damage, const std::string &cause, std::uint32_t weapon) {
    auto *m = crew_.find(session);
    auto *a = arenaOf(session);
    const auto *p = a ? a->find(session) : nullptr;
    if (!m || !p || !p->playing() || damage <= 0) return false;
    if (!by.empty()) a->hurt(by, session, damage);
    const int kept = std::min(m->armour, damage * host_.armourShare / 100);
    m->armour -= kept, m->health -= damage - kept;
    if (m->health > 0 || !a->died(session, by, cause, weapon)) return false;
    m->health = host_.mostHealth, m->armour = 0;
    std::cout << "{\"event\":\"arena_died\",\"session\":\"" << session << "\",\"killer\":\"" << by << "\",\"cause\":\"" << cause << "\"}\n";
    return true;
}

/// A car into one on foot: thrown and hurt as the game does it with a person.
void Service::ranOver(Arena &a, const Happened &h) {
    if (h.what != Happened::What::carHit) return;
    auto *m = crew_.find(h.session);
    const auto *p = m && !m->body.car ? a.find(h.session) : nullptr;
    const auto *by = a.find(h.by);
    if (!p || !p->playing() || !by || !by->seen) return;
    const auto way = wire::stageWay(a.setup().frame, by->seen->velocity);
    const float mps = std::max(ai::flat(way), h.amount * .7f), f = std::max(.1f, ai::flat(way));
    a.push(h.session, {way.x / f * std::min(mps, 14.f), way.y / f * std::min(mps, 14.f), std::min(4.5f, 1.5f + mps * .2f)}, 1200, by->entity);
    if (a.mayHurt(h.by, h.session, host_.now())) wound(h.session, h.by, int(float(host_.mostHealth) * h.amount / 18.f), "vehicle");
}

void Service::crewStep(std::int64_t now) {
    if (crew_.empty() || now - crewAt_ < ai::Crew::everyMs) return;
    const float dt = float(std::min<std::int64_t>(now - std::exchange(crewAt_, now), 100)) / 1000.f;
    const auto from = std::chrono::steady_clock::now();
    std::set<std::uint32_t> with;
    for (const auto &[who, m] : crew_.all())
        if (!m.instance.empty()) with.insert(m.arena);
    std::vector<ai::Shot> shots;
    std::vector<ai::Fall> falls;
    crew_.newStep();
    for (const auto id : with)
        if (auto *r = room(id)) crew_.step(*r->arena, now, dt, shots, falls);
    for (const auto &s : shots)
        if (host_.strike && mayHurt(s.by, s.whom)) host_.strike(s.by, s.whom, s.weapon, s.melee);
    for (const auto &f : falls)
        if (const auto rule = rules(f.who); rule && rule->fallDamage) wound(f.who, {}, int(float(host_.mostHealth) * (f.mps - 9) / 7), "fall");
    crewShow(now);
    if (aiUs_.size() < 200000) aiUs_.push_back(std::uint32_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - from).count()));
}

void Service::crewShow(std::int64_t now) {
    for (auto &[id, r] : arenas_) {
        if (!r.dressAt || now < r.dressAt || !host_.dress) continue;
        // Once more after a while: what a person's own game was told in between may have taken the others' clothes away.
        r.dressAt = now - r.dressAt < 1000 ? r.dressAt + 5000 : 0;
        std::vector<Host::Dressed> all;
        for (const auto &[who, p] : r.arena->players())
            if (const auto *m = crew_.find(who)) all.push_back({m->id, m->entity, &ai::looks[std::size_t(m->look)]});
        if (all.empty()) continue;
        for (const auto &[who, p] : r.arena->players())
            if (!isAi(who)) host_.dress(who, all);
    }
    ai::Member *car{};
    for (const auto &[who, each] : crew_.all()) {
        auto *m = crew_.find(who);
        const auto *a = arenaOf(who);
        const auto *p = a ? a->find(who) : nullptr;
        const auto seen = p ? crew_.seen(*m, a->setup().frame) : std::nullopt;
        if (!seen) continue;
        Host::Puppet q;
        q.who = m, q.at = {seen->at, seen->heading}, q.velocity = seen->velocity;
        if (m->body.car) q.at.at.z += ai::carHighM - (seen->car ? 0 : bodyM);
        m->origin = q.at.at, m->heading = q.at.heading, m->speed = q.velocity;
        q.placed = std::exchange(m->relocated, false), q.jumped = std::exchange(m->jumped, false);
        q.dead = p->dead, q.down = !p->dead && m->body.limp(now), q.rises = q.down && now > m->body.limpTill - 700;
        auto &w = q.weapon;
        w.shots = m->shots;
        if (!m->arms.empty() && !p->dead && !p->watching) {
            const auto &arm = m->arms.front();
            w.weapon = arm.weapon;
            if (!m->body.car) w.flags = WeaponState::drawn;
            if (arm.melee && now - m->aimedAt < 700) w.flags |= WeaponState::melee;
            if (!arm.melee && m->aimEntity && !q.down && !m->body.car) {
                w.flags |= WeaponState::aiming | WeaponState::aimsAtPlayer;
                w.aimYaw = weapon::yawToWire(wire::worldHeading(a->setup().frame, m->aimHeading)), w.aimPitch = weapon::pitchToWire(m->aimPitch);
            }
        }
        host_.show(q);
        if (!m->vehicle.empty() && m->car && now - m->carAt >= 1000 && ai::flat(m->origin - m->carWas) > 40 && (!car || m->carAt < car->carAt)) car = m;
    }
    // Only for who is near enough to be shown the car. It is a write to the database: not each few metres, and one a step.
    if (car && host_.carAt) {
        car->carAt = now, car->carWas = car->origin;
        if (const auto g = where_.find(car->session); g != where_.end() && g->second.car) host_.carAt(g->second.car->ref, car->instance, {car->origin, car->heading});
    }
}

void Service::closeAll() {
    std::vector<std::uint32_t> all;
    for (const auto &[id, r] : arenas_) all.push_back(id);
    for (const auto id : all) close(id, wire::Why::closed);
    pending_.clear();
    flush();
}

}  // namespace sixm::arena
