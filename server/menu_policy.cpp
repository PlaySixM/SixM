#include "menu_policy.hpp"

#include <algorithm>
#include <stdexcept>

namespace sixm::menupolicy {
namespace {
using Value = msix::script::Value;

[[noreturn]] void fail(const std::string &what) { throw std::runtime_error("gameplay.toml: [menu] " + what); }

std::string list(auto names) {
    std::string out;
    for (const auto &n : names) out += (out.empty() ? "" : ", ") + std::string(n);
    return out;
}

/// A list of role names (`where` for the message).
std::vector<std::string> roleList(const Value &v, const std::string &where) {
    if (!v.is_array()) fail(where + " must be a list of role names, such as [\"admin\", \"moderator\"]");
    std::vector<std::string> out;
    for (const auto &x : v.as_array()) {
        if (!x.is_string() || !validRole(x.as_string()))
            fail(where + ": \"" + (x.is_string() ? x.as_string().substr(0, 40) : x.to_string()) +
                 "\" is not a role name (1-32 of a-z 0-9 _ -)");
        if (std::find(out.begin(), out.end(), x.as_string()) == out.end()) out.push_back(x.as_string());
    }
    if (out.size() > 32) fail(where + ": at most 32 roles");
    return out;
}
}  // namespace

std::optional<Feature> featureOf(std::string_view name) {
    for (std::size_t i = 0; i < featureCount; ++i)
        if (featureNames[i] == name) return static_cast<Feature>(i);
    return std::nullopt;
}

const char *labelOf(Feature f) {
    switch (f) {
    case Feature::teleport: return "Teleport";
    case Feature::vehicle_spawn: return "Vehicle Spawner";
    case Feature::vehicle_tools: return "Vehicle tools";
    case Feature::god_mode: return "God Mode and Health";
    case Feature::never_wanted: return "Wanted Level";
    case Feature::weapons: return "Weapons";
    case Feature::noclip: return "Noclip and Movement";
    case Feature::freecam: return "Freecam";
    case Feature::sandbox: return "Spawners and Sandbox";
    case Feature::visuals: return "Visuals";
    case Feature::player_list: return "Player list";
    case Feature::spectate: return "Spectate";
    case Feature::appearance: return "Character creator";
    case Feature::pvp_protection: return "PvP Protection";
    case Feature::special_vehicles: return "Special Vehicles";
    case Feature::count: break;
    }
    return "?";
}

const char *nameOf(Mode m) { return m == Mode::roles ? "roles" : m == Mode::off ? "off" : "everyone"; }

bool validRole(std::string_view role) {
    return !role.empty() && role.size() <= 32 && std::all_of(role.begin(), role.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    });
}

Config parse(const Value &section) {
    Config c;
    const bool chosen = section.is_map() && section.find("mode");  // the owner decided who has the menu
    for (std::size_t i = 0; i < featureCount; ++i) {
        const auto f = static_cast<Feature>(i);
        if (f == Feature::special_vehicles && chosen) c.features[i].kind = Rule::deny;
        else if (!chosen && !onlineFeature(f)) c.features[i] = {Rule::roles, staffRoles};
    }
    if (const Value *own = section.is_map() ? section.find("own_car") : nullptr) {  // the freeroam and heroes modes set it
        if (!own->is_bool()) fail("own_car is true or false");
        if (!chosen && own->as_bool())
            for (const auto f : {Feature::vehicle_spawn, Feature::vehicle_tools}) c.features[static_cast<std::size_t>(f)] = {};
    }
    if (section.is_nil()) return c;
    if (!section.is_map()) fail("must be a table");
    c.present = true;
    for (const auto &e : section.as_map())
        if (e.key != "mode" && e.key != "roles" && e.key != "features" && e.key != "own_car")
            fail("has an unknown key \"" + e.key.substr(0, 40) + "\" (mode, roles, features, own_car)");
    if (const Value *m = section.find("mode")) {
        const std::string s = m->is_string() ? m->as_string() : std::string();
        if (s == "everyone") c.mode = Mode::everyone;
        else if (s == "roles") c.mode = Mode::roles;
        else if (s == "off") c.mode = Mode::off;
        else fail("mode is \"everyone\", \"roles\" or \"off\"");
    }
    if (const Value *r = section.find("roles")) c.roles = roleList(*r, "roles");
    if (c.mode == Mode::roles && c.roles.empty())
        fail("mode = \"roles\" needs roles = [...], the roles that may open the menu (for example [\"admin\"])");
    if (const Value *f = section.find("features")) {
        if (!f->is_map()) fail("features must be a table ([menu.features])");
        for (const auto &e : f->as_map()) {
            const auto feature = featureOf(e.key);
            if (!feature) fail("features: unknown feature \"" + e.key.substr(0, 40) + "\" (" + list(featureNames) + ")");
            Rule &rule = c.features[static_cast<std::size_t>(*feature)];
            const std::string where = "features." + e.key;
            if (e.value.is_bool()) {
                rule.kind = e.value.as_bool() ? Rule::allow : Rule::deny;
            } else if (e.value.is_string() && (e.value.as_string() == "allow" || e.value.as_string() == "deny")) {
                rule.kind = e.value.as_string() == "allow" ? Rule::allow : Rule::deny;
            } else if (e.value.is_array()) {
                rule.kind = Rule::roles;
                rule.list = roleList(e.value, where);
                if (rule.list.empty()) fail(where + ": an empty list keeps the feature from everyone: write false instead");
            } else {
                fail(where + " is true / \"allow\", false / \"deny\", or a list of roles such as [\"admin\"]");
            }
        }
    }
    return c;
}

bool Override::empty() const {
    return !enabled && roles.empty() && std::none_of(features.begin(), features.end(), [](const auto &f) { return f.has_value(); });
}

bool parseOverride(const Value &t, Override &out, std::string &error) {
    out = {};
    if (!t.is_map()) return error = "the policy is a table {enabled = bool, roles = {...}, features = {name = bool}}", false;
    for (const auto &e : t.as_map()) {
        if (e.key == "enabled") {
            if (!e.value.is_bool()) return error = "enabled must be true or false", false;
            out.enabled = e.value.as_bool();
        } else if (e.key == "roles") {
            if (!e.value.is_array() && !e.value.is_map()) return error = "roles must be a list of role names", false;
            if (e.value.is_map() && !e.value.as_map().empty()) return error = "roles must be a list of role names", false;
            if (e.value.is_array())
                for (const auto &r : e.value.as_array()) {
                    if (!r.is_string() || !validRole(r.as_string()))
                        return error = "roles: each is a role name (1-32 of a-z 0-9 _ -)", false;
                    if (std::find(out.roles.begin(), out.roles.end(), r.as_string()) == out.roles.end()) out.roles.push_back(r.as_string());
                }
            if (out.roles.size() > 32) return error = "roles: at most 32", false;
        } else if (e.key == "features") {
            if (!e.value.is_map()) return error = "features must be a table {name = true | false}", false;
            for (const auto &f : e.value.as_map()) {
                const auto feature = featureOf(f.key);
                if (!feature) return error = "features: unknown feature '" + f.key.substr(0, 40) + "' (" + list(featureNames) + ")", false;
                if (!f.value.is_bool()) return error = "features." + f.key + " must be true or false", false;
                out.features[static_cast<std::size_t>(*feature)] = f.value.as_bool();
            }
        } else {
            return error = "unknown key '" + e.key.substr(0, 40) + "' (enabled, roles, features)", false;
        }
    }
    return true;
}

Effective resolve(const Config &c, const std::set<std::string> &roles, const Override *o) {
    std::set<std::string> held = roles;
    if (o) held.insert(o->roles.begin(), o->roles.end());
    auto holds = [&](const std::vector<std::string> &any) {
        return std::any_of(any.begin(), any.end(), [&](const std::string &r) { return held.contains(r); });
    };
    Effective e;
    e.enabled = c.mode == Mode::everyone || (c.mode == Mode::roles && holds(c.roles));
    for (std::size_t i = 0; i < featureCount; ++i) {
        const Rule &r = c.features[i];
        e.features[i] = r.kind == Rule::allow || (r.kind == Rule::roles && holds(r.list));
    }
    if (o) {
        if (o->enabled) e.enabled = *o->enabled;
        for (std::size_t i = 0; i < featureCount; ++i)
            if (o->features[i]) e.features[i] = *o->features[i];
    }
    if (!e.features[static_cast<unsigned>(Feature::vehicle_spawn)])
        e.features[static_cast<unsigned>(Feature::special_vehicles)] = false;
    return e;
}

std::optional<Feature> featureOfMethod(std::string_view m) {
    if (m == "online.freeroam.flight") return Feature::special_vehicles;
    if (m == "online.freeroam.spawn" || m == "online.freeroam.delete" || m == "online.freeroam.lock" || m == "online.freeroam.unlock")
        return Feature::vehicle_spawn;
    if (m == "online.freeroam.repair") return Feature::vehicle_tools;
    if (m == "online.freeroam.heal") return Feature::god_mode;
    if (m == "online.players.teleport") return Feature::teleport;
    if (m == "online.players.spectate") return Feature::spectate;
    if (m == "online.players.list" || m == "online.players.waypoint") return Feature::player_list;
    if (m == "online.creator.set" || m == "online.creator.reset") return Feature::appearance;
    if (m == "online.freeroam.pvp_protection") return Feature::pvp_protection;
    return std::nullopt;
}

std::optional<Feature> featureOfCommand(std::string_view c) {
    if (c == "spawnflight") return Feature::special_vehicles;
    if (c == "spawncar" || c == "dv" || c == "lock-car" || c == "unlock-car") return Feature::vehicle_spawn;
    if (c == "repair-car") return Feature::vehicle_tools;
    if (c == "heal-self") return Feature::god_mode;
    if (c == "player-teleport") return Feature::teleport;
    if (c == "player-spectate") return Feature::spectate;
    if (c == "player-list" || c == "player-waypoint") return Feature::player_list;
    if (c == "creator-set" || c == "creator-reset") return Feature::appearance;
    return std::nullopt;
}

Value eventData(const Config &c, const Effective &e) {
    Value::Map features;
    for (std::size_t i = 0; i < featureCount; ++i)
        features.push_back({std::string(featureNames[i]), Value(e.enabled && e.features.test(i))});
    return Value::map({{"enabled", Value(e.enabled)}, {"mode", Value(nameOf(c.mode))}, {"features", Value(std::move(features))}});
}

Value describe(const Config &c, const Effective &e, const std::set<std::string> &roles, bool overridden, const std::string &session) {
    Value v = eventData(c, e);
    Value::Map m = v.as_map();
    Value::Array held;
    for (const auto &r : roles) held.emplace_back(r);
    m.push_back({"session", Value(session)});
    m.push_back({"roles", Value(std::move(held))});
    m.push_back({"overridden", Value(overridden)});
    return Value(std::move(m));
}

std::string refusal(Feature f) { return std::string("Disabled on this server: ") + labelOf(f); }

}  // namespace sixm::menupolicy
