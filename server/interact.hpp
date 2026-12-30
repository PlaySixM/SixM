#pragma once
// msix.interact: the press-E prompt at an NPC, a player, a place or an object (docs/developers/INTERACT.md).
//
// A resource shows a prompt to one player; that player's game draws the nearest one they face and reports the press
// ("sixm.interact.use"); the server checks it again and emits interact.used. The client only draws and reports: which
// options exist, whose prompt it is and whether the player is there are the server's. Only a client that negotiated
// interactCapability is asked to draw (show() answers false for an older one, so a script keeps its command or page).
//
// Notices: sixm.interact.show {n, title?, options = {{id, label, key?}}, entity? | x, y, z? | models?, radius, height, vehicle}
//          sixm.interact.hide {n}      (n 0: every prompt)
//          sixm.interact.react {entity, kind, to, serial}      to everyone within reactReach; besides reactKinds the
//                              book's own "face" (turn to them now) and "attend" (still theirs: turn when they walked round)
// Book has no clock, socket or script runtime of its own, so tests/interact_tests.cpp runs it as it is.
#include <msix/scripting/value.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::interact {
using msix::script::Value;

inline constexpr std::size_t maxPrompts = 16, maxOptions = 4, maxModels = 8, maxId = 64, maxOptionId = 32, maxText = 40;
inline constexpr double minRadius = 0.5, maxRadius = 60, maxNearRadius = 10, defaultRadius = 2.2, defaultHeight = 2.5;
/// How much further away than the radius the server still takes a press: the player's position here is older than the one
/// on their screen. Never a penalty: a press from further away is only not taken.
inline constexpr double slackFoot = 3, slackVehicle = 12, slackPerSpeed = 0.6;
inline constexpr double reactReach = 40;
inline constexpr std::int64_t pressWindowMs = 1000, checkEveryMs = 1000;
/// Whom a person faces (Book::faces): looked at every faceEveryMs, said again every attendMs; forgotten a while after the
/// last player left, a little longer than resources wait with the next greeting (60 s).
inline constexpr std::int64_t faceEveryMs = 500, attendMs = 4000, forgetMs = 70000;
inline constexpr double faceSlack = 1;
inline constexpr int pressesPerWindow = 5, missesBeforeGone = 3;
inline constexpr std::string_view optionKeys = "EGBM";
inline constexpr std::array<std::string_view, 5> reactKinds{"greet", "nod", "refuse", "handover", "bye"};

struct Where {
    double x{}, y{}, z{};
    std::string instance;
    double speed{};
};

struct Hooks {
    /// The player in the world with a character; nullopt otherwise.
    std::function<std::optional<Where>(const std::string &session)> player;
    std::function<bool(const std::string &session)> able;                   ///< alive and up: may press
    std::function<std::uint64_t(const std::string &session)> entityOf;       ///< the player's wire entity (0: none)
    std::function<std::string(const std::string &session)> character;        ///< the active character's id ("": none)
    std::function<std::optional<Where>(std::uint64_t entity)> npc;           ///< a living shared NPC
    std::function<std::uint32_t(const std::string &resource)> running;       ///< how often it was started; 0: not running
    std::function<void(const std::string &session, const char *name, Value)> notice;
    std::function<void(Value)> used;                                         ///< interact.used
};

struct Option {
    std::string id, label;
    std::string key;              ///< its own key, one of optionKeys; empty: the next free one
    bool operator==(const Option &) const = default;
};
struct Prompt {
    enum class Target : std::uint8_t { npc, player, place, models };
    std::string resource, id, title;
    std::vector<Option> options;
    Target target{Target::place};
    std::uint64_t entity{};       ///< npc: its wire entity; player: theirs when it was shown
    std::string player;           ///< player: their session
    double x{}, y{}, z{};
    std::vector<std::string> models;
    double radius{defaultRadius}, height{defaultHeight};
    int vehicle{};                ///< 0 on foot, 1 both, 2 only in a vehicle
    bool operator==(const Prompt &) const = default;
};

namespace detail {
inline bool name(const std::string &s, std::size_t limit) {
    return !s.empty() && s.size() <= limit && std::all_of(s.begin(), s.end(), [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == ':' || c == '-';
    });
}
inline bool words(const std::string &s, bool empty) {
    return (empty || !s.empty()) && s.size() <= maxText &&
           std::none_of(s.begin(), s.end(), [](unsigned char c) { return c < 0x20 || c == 0x7F; });
}
inline double distance(const Where &a, const Where &b) { return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z); }
}  // namespace detail

/// show()'s table. The error is a sentence for the script's author.
inline std::optional<Prompt> parse(const Value &a, std::string &error) {
    const auto bad = [&](std::string why) { error = std::move(why); return std::nullopt; };
    if (!a.is_map()) return bad("expects one table");
    static const std::set<std::string_view> known{"session", "id", "title", "options", "entity", "player", "x", "y", "z",
                                                  "models", "radius", "height", "vehicle"};
    for (const auto &e : a.as_map())
        if (!known.count(e.key)) return bad("unknown field \"" + e.key.substr(0, 40) + "\"");
    Prompt p;
    if (const Value *v = a.find("id"); v && v->is_string()) p.id = v->as_string();
    if (!detail::name(p.id, maxId)) return bad("id is 1-64 of a-z A-Z 0-9 _ . : -");
    if (const Value *v = a.find("title"); v && !v->is_nil()) {
        if (!v->is_string() || !detail::words(v->as_string(), true)) return bad("title is a text of at most 40 bytes");
        p.title = v->as_string();
    }
    const Value *options = a.find("options");
    if (!options || !options->is_array() || options->as_array().empty() || options->as_array().size() > maxOptions)
        return bad("options is a list of 1 to 4 {id, label}");
    for (const Value &o : options->as_array()) {
        const Value *id = o.is_map() ? o.find("id") : nullptr, *label = o.is_map() ? o.find("label") : nullptr;
        if (!id || !id->is_string() || !detail::name(id->as_string(), maxOptionId)) return bad("an option's id is 1-32 of a-z A-Z 0-9 _ . : -");
        if (!label || !label->is_string() || !detail::words(label->as_string(), false)) return bad("an option's label is a text of 1-40 bytes");
        std::string own;
        if (const Value *key = o.find("key"); key && !key->is_nil()) {
            if (!key->is_string() || key->as_string().size() != 1 || optionKeys.find(key->as_string()) == std::string_view::npos)
                return bad("an option's key is \"E\", \"G\", \"B\" or \"M\"");
            own = key->as_string();
        }
        for (const auto &e : p.options)
            if (e.id == id->as_string()) return bad("two options have the id \"" + e.id + "\"");
            else if (!own.empty() && e.key == own) return bad("two options have the key \"" + own + "\"");
        p.options.push_back({id->as_string(), label->as_string(), std::move(own)});
    }
    const auto number = [&](const char *k, double lo, double hi, double &out) {
        const Value *v = a.find(k);
        if (!v || !v->is_number() || !std::isfinite(v->as_number()) || v->as_number() < lo || v->as_number() > hi) return false;
        out = v->as_number();
        return true;
    };
    int targets = 0;
    if (const Value *v = a.find("entity"); v && !v->is_nil()) {
        if (!v->is_int() || v->as_int() <= 0) return bad("entity is an NPC's entity id (npcs.near, npcs.list)");
        p.entity = std::uint64_t(v->as_int());
        p.target = Prompt::Target::npc;
        ++targets;
    }
    if (const Value *v = a.find("player"); v && !v->is_nil()) {
        if (!v->is_string() || v->as_string().empty()) return bad("player is another player's session");
        p.player = v->as_string();
        p.target = Prompt::Target::player;
        ++targets;
    }
    if (a.find("x") || a.find("y") || a.find("z")) {
        if (!number("x", -1e5, 1e5, p.x) || !number("y", -1e5, 1e5, p.y) || !number("z", -1e4, 1e4, p.z)) return bad("a place needs finite x, y and z");
        p.target = Prompt::Target::place;
        ++targets;
    }
    if (const Value *v = a.find("models"); v && !v->is_nil()) {
        if (!v->is_array() || v->as_array().empty() || v->as_array().size() > maxModels) return bad("models is a list of 1 to 8 object model names");
        for (const Value &m : v->as_array()) {
            if (!m.is_string() || m.as_string().find(':') != std::string::npos || !detail::name(m.as_string(), maxId))
                return bad("a model is a name such as \"prop_am_atm_fleeca_01a\"");
            p.models.push_back(m.as_string());
        }
        p.target = Prompt::Target::models;
        ++targets;
    }
    if (targets != 1) return bad("exactly one of entity, player, x y z, or models is needed");
    const double most = p.target == Prompt::Target::place ? maxRadius : maxNearRadius;
    if (const Value *v = a.find("radius"); v && !v->is_nil() && !number("radius", minRadius, most, p.radius))
        return bad(p.target == Prompt::Target::place ? "radius is 0.5-60 m" : "radius is 0.5-10 m for an entity, a player and models");
    if (const Value *v = a.find("height"); v && !v->is_nil() && !number("height", 0.5, 20, p.height)) return bad("height is 0.5-20 m");
    if (const Value *v = a.find("vehicle"); v && !v->is_nil()) {
        if (v->is_bool()) p.vehicle = v->as_bool() ? 1 : 0;
        else if (v->is_string() && v->as_string() == "only") p.vehicle = 2;
        else return bad("vehicle is false, true or \"only\"");
    }
    return p;
}

inline Value showData(std::uint32_t n, const Prompt &p) {
    Value::Array options;
    for (const auto &o : p.options) {
        Value v = Value::map({{"id", Value(o.id)}, {"label", Value(o.label)}});
        if (!o.key.empty()) v.set("key", Value(o.key));
        options.push_back(std::move(v));
    }
    Value v = Value::map({{"n", Value(std::int64_t(n))}, {"title", Value(p.title)}, {"options", Value(std::move(options))},
                          {"radius", Value(p.radius)}, {"height", Value(p.height)}, {"vehicle", Value(std::int64_t(p.vehicle))}});
    switch (p.target) {
    case Prompt::Target::npc: v.set("entity", Value(std::to_string(p.entity))); break;
    case Prompt::Target::player: v.set("entity", Value(std::to_string(p.entity))); v.set("player", Value(true)); break;
    case Prompt::Target::place: v.set("x", Value(p.x)); v.set("y", Value(p.y)); v.set("z", Value(p.z)); break;
    case Prompt::Target::models: {
        Value::Array models;
        for (const auto &m : p.models) models.emplace_back(m);
        v.set("models", Value(std::move(models)));
        break;
    }
    }
    return v;
}

class Book {
  public:
    explicit Book(Hooks hooks) : hooks_(std::move(hooks)) {}

    struct Shown {
        bool ok{};
        std::string error;  ///< the script's mistake; empty with ok false: this player cannot be shown it
    };
    struct Used {
        bool ok{};
        const char *why{""};  ///< for the server's log
    };

    /// The session's connection negotiated interactCapability (on), or ended (off: everything shown to it is forgotten).
    void setClient(const std::string &session, bool on) {
        if (on) players_[session];
        else players_.erase(session);
    }
    bool client(const std::string &session) const { return players_.count(session) != 0; }
    std::size_t shown(const std::string &session) const {
        const auto it = players_.find(session);
        return it == players_.end() ? 0 : it->second.prompts.size();
    }

    Shown show(const std::string &resource, const std::string &session, Prompt p) {
        const auto it = players_.find(session);
        if (it == players_.end() || !hooks_.player(session)) return {};
        if (p.target == Prompt::Target::npc && !hooks_.npc(p.entity)) return {};
        if (p.target == Prompt::Target::player) {
            if (p.player == session) return {false, "player is the same player"};
            if (!hooks_.player(p.player) || !(p.entity = hooks_.entityOf(p.player))) return {};
        }
        Player &pl = it->second;
        const std::string who = hooks_.character(session);
        if (!pl.prompts.empty() && pl.character != who) clear(session, pl);
        pl.character = who;
        p.resource = resource;
        for (auto &e : pl.prompts)
            if (e.p.resource == resource && e.p.id == p.id) {
                e.starts = hooks_.running(resource);
                e.misses = 0;
                if (e.p == p) return {true, {}};
                e.p = std::move(p);
                hooks_.notice(session, "sixm.interact.show", showData(e.n, e.p));
                return {true, {}};
            }
        if (pl.prompts.size() >= maxPrompts) return {false, "limit: a player has at most 16 prompts"};
        pl.prompts.push_back({++next_, hooks_.running(resource), 0, std::move(p)});
        hooks_.notice(session, "sixm.interact.show", showData(pl.prompts.back().n, pl.prompts.back().p));
        return {true, {}};
    }

    /// `id` empty: every prompt this resource shows the player. True when one was shown.
    bool hide(const std::string &resource, const std::string &session, const std::string &id) {
        const auto it = players_.find(session);
        return it != players_.end() &&
               drop(session, it->second, [&](const Entry &e) { return e.p.resource == resource && (id.empty() || e.p.id == id); });
    }

    /// The player's game reports a press. The option must be offered now with the words the player saw: a press on "Buy"
    /// that arrives after the prompt turned into "Confirm  $85,000" confirms nothing.
    Used use(const std::string &session, std::uint32_t n, const std::string &option, const std::string &label, std::int64_t nowMs) {
        const auto it = players_.find(session);
        if (it == players_.end()) return {false, "not a prompt client"};
        Player &pl = it->second;
        if (nowMs - pl.windowMs >= pressWindowMs || nowMs < pl.windowMs) pl.windowMs = nowMs, pl.presses = 0;
        if (++pl.presses > pressesPerWindow) return {false, "too fast"};
        const auto e = std::find_if(pl.prompts.begin(), pl.prompts.end(), [&](const Entry &x) { return x.n == n; });
        if (e == pl.prompts.end()) return {false, "not shown"};
        const Prompt &p = e->p;
        if (std::none_of(p.options.begin(), p.options.end(), [&](const Option &o) { return o.id == option && o.label == label; })) return {false, "option changed"};
        if (!hooks_.running(p.resource)) return {false, "resource stopped"};
        const auto me = hooks_.player(session);
        if (!me || !hooks_.able(session) || hooks_.character(session) != pl.character) return {false, "player not able"};
        std::optional<Where> at;
        switch (p.target) {
        case Prompt::Target::npc: at = hooks_.npc(p.entity); break;
        case Prompt::Target::player: at = hooks_.player(p.player); break;
        case Prompt::Target::place: at = Where{p.x, p.y, p.z, me->instance}; break;
        case Prompt::Target::models: at = me; break;  // the server has no such objects: `unchecked`
        }
        if (!at || at->instance != me->instance) return {false, "target gone"};
        const double slack = p.vehicle ? slackVehicle : std::min(slackVehicle, slackFoot + std::max(0., me->speed) * slackPerSpeed);
        if (!(detail::distance(*me, *at) <= p.radius + slack)) return {false, "too far"};
        Value v = Value::map({{"session", Value(session)}, {"id", Value(p.id)}, {"option", Value(option)}, {"resource", Value(p.resource)}});
        if (p.target == Prompt::Target::npc) {
            v.set("entity", Value(std::int64_t(p.entity)));
            facing_[p.entity] = {session, true, nowMs, nowMs};
            tell(session, p.entity, "face");
        }
        if (p.target == Prompt::Target::player) v.set("player", Value(p.player));
        if (p.target == Prompt::Target::models) v.set("unchecked", Value(true));
        hooks_.used(std::move(v));  // last: a handler may show or hide
        return {true, ""};
    }

    /// The keys that open the server's pages on this player's PC ("F3"; the client's own choice, so a text can name it).
    void keys(const std::string &session, std::map<std::string, std::string> pages) {
        if (const auto it = players_.find(session); it != players_.end()) it->second.keys = std::move(pages);
    }
    /// Empty: not known (an older client) or the page has no key there.
    std::string pageKey(const std::string &session, const std::string &page) const {
        const auto it = players_.find(session);
        if (it == players_.end()) return {};
        const auto k = it->second.keys.find(page);
        return k == it->second.keys.end() ? std::string{} : k->second;
    }

    /// An NPC reacts to a player, on the game of everyone near it. False: no such NPC, or nobody's game can show it.
    bool react(const std::string &session, std::uint64_t entity, std::string_view kind) {
        if (!tell(session, entity, kind)) return false;
        if (kind == "bye") facing_.erase(entity);
        else if (auto &f = facing_[entity]; !reaches(f.session, entity)) f = {session, false, facedMs_, facedMs_};
        return true;
    }

    /// Once a tick; looks once a second: prompts of a stopped (or restarted) resource, of another character and at an NPC
    /// or a player who is gone go away. A target unseen for a moment (a hand-over between games) is not gone.
    void update(std::int64_t nowMs) {
        if (nowMs < facedMs_ || nowMs - facedMs_ >= faceEveryMs) facedMs_ = nowMs, faces(nowMs);
        if (nowMs >= checkedMs_ && nowMs - checkedMs_ < checkEveryMs) return;
        checkedMs_ = nowMs;
        for (auto &[session, pl] : players_) {
            if (pl.prompts.empty()) continue;
            if (hooks_.character(session) != pl.character) {
                clear(session, pl);
                continue;
            }
            drop(session, pl, [&](Entry &e) {
                if (hooks_.running(e.p.resource) != e.starts) return true;
                const bool here = e.p.target == Prompt::Target::npc      ? hooks_.npc(e.p.entity).has_value()
                                  : e.p.target == Prompt::Target::player ? hooks_.entityOf(e.p.player) == e.p.entity
                                                                         : true;
                e.misses = here ? 0 : e.misses + 1;
                return e.misses >= missesBeforeGone;
            });
        }
    }

  private:
    struct Entry {
        std::uint32_t n{}, starts{};
        int misses{};
        Prompt p;
    };
    struct Facing {
        std::string session;  ///< who used a prompt at this person last, or was spoken to first
        bool open{};          ///< they stand at a prompt of this person's now
        std::int64_t seenMs{}, saidMs{};
    };
    /// `kind` to everyone near the person. False: no such NPC, or nobody's game can show it.
    bool tell(const std::string &session, std::uint64_t entity, std::string_view kind) {
        const auto at = hooks_.npc(entity);
        const std::uint64_t to = hooks_.entityOf(session);
        if (!at || !to) return false;
        const Value v = Value::map({{"entity", Value(std::to_string(entity))}, {"kind", Value(kind)}, {"to", Value(std::to_string(to))},
                                    {"serial", Value(std::int64_t(++serial_))}});
        bool any = false;
        for (const auto &[viewer, pl] : players_) {
            const auto me = hooks_.player(viewer);
            if (!me || me->instance != at->instance || detail::distance(*me, *at) > reactReach) continue;
            hooks_.notice(viewer, "sixm.interact.react", v);
            any = true;
        }
        return any;
    }

    /// This player has a prompt at this person and stands at it (a page over it hides it on their screen only).
    bool reaches(const std::string &session, std::uint64_t entity) const {
        const auto it = players_.find(session);
        if (it == players_.end()) return false;
        for (const auto &e : it->second.prompts) {
            if (e.p.target != Prompt::Target::npc || e.p.entity != entity) continue;
            const auto me = hooks_.player(session), at = hooks_.npc(entity);
            if (me && at && me->instance == at->instance && detail::distance(*me, *at) <= e.p.radius + faceSlack) return true;
        }
        return false;
    }
    /// Who used a person's prompt last keeps their face while they stand there; then whoever else does. Only people somebody
    /// has dealt with: a prompt alone turns no passer-by's head.
    void faces(std::int64_t nowMs) {
        for (auto it = facing_.begin(); it != facing_.end();) {
            auto &[entity, f] = *it;
            const std::string *who = reaches(f.session, entity) ? &f.session : nullptr;
            for (auto p = players_.begin(); !who && p != players_.end(); ++p)
                if (reaches(p->first, entity)) who = &p->first;
            if (!who) {
                f.open = false;
                it = nowMs - f.seenMs > forgetMs ? facing_.erase(it) : std::next(it);
                continue;
            }
            const bool turn = !f.open || *who != f.session;
            f.session = *who;
            f.open = true;
            f.seenMs = nowMs;
            if (turn || nowMs - f.saidMs >= attendMs) f.saidMs = nowMs, tell(f.session, entity, turn ? "face" : "attend");
            ++it;
        }
    }
    struct Player {
        std::string character;
        std::vector<Entry> prompts;
        std::map<std::string, std::string> keys;
        std::int64_t windowMs{};
        int presses{};
    };
    Hooks hooks_;
    std::map<std::string, Player> players_;
    std::map<std::uint64_t, Facing> facing_;
    std::uint32_t next_{};
    std::uint64_t serial_{};
    std::int64_t checkedMs_{}, facedMs_{};

    template <class Test> bool drop(const std::string &session, Player &pl, Test test) {
        bool any = false;
        for (std::size_t i = 0; i < pl.prompts.size();) {
            if (!test(pl.prompts[i])) { ++i; continue; }
            const auto n = pl.prompts[i].n;
            pl.prompts.erase(pl.prompts.begin() + std::ptrdiff_t(i));
            hooks_.notice(session, "sixm.interact.hide", Value::map({{"n", Value(std::int64_t(n))}}));
            any = true;
        }
        return any;
    }
    void clear(const std::string &session, Player &pl) {
        pl.prompts.clear();
        hooks_.notice(session, "sixm.interact.hide", Value::map({{"n", Value(std::int64_t(0))}}));
    }
};

}  // namespace sixm::interact
