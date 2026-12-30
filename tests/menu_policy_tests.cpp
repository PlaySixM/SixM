// The F8 menu's policy on the server (server/menu_policy.hpp, gameplay.toml [menu]): the configuration, each player's
// roles, a resource's runtime word (msix.menu.set_policy), and which server actions and commands each feature refuses.
// No server, no network.
#include "server/menu_policy.hpp"

#include <msix/scripting/scripting.hpp>

#include <iostream>
#include <map>
#include <stdexcept>
#include <string>

namespace {
using namespace sixm::menupolicy;
namespace scr = msix::script;
using scr::Value;

void check(bool ok, const std::string &why) {
    if (!ok) throw std::runtime_error("FAILED: " + why);
    std::cout << "  [ ok ] " << why << '\n';
}
Value toml(const std::string &text) {
    auto parsed = scr::parse_toml(text, "test");
    if (!parsed) throw std::runtime_error("bad test TOML: " + parsed.error().message());
    const Value *menu = parsed.value().find("menu");
    return menu ? *menu : Value();
}
Config config(const std::string &text) { return parse(toml(text)); }
std::string refused(const std::string &text) {
    try {
        (void)config(text);
    } catch (const std::runtime_error &e) {
        return e.what();
    }
    return {};
}
bool has(const std::string &text, const std::string &part) { return text.find(part) != std::string::npos; }
// The MSix roles SixM defines for operators (server/gameplay.cpp), parent by role.
const std::map<std::string, std::string> parents{{"sixm-owner", "sixm-admin"}, {"sixm-admin", "sixm-moderator"},
                                                 {"sixm-moderator", "sixm-viewer"}, {"sixm-developer", "sixm-viewer"},
                                                 {"police", ""}, {"sergeant", "police"}};
std::set<std::string> roles(std::vector<std::string> assigned, std::vector<std::string> extra = {}) {
    return rolesOf(assigned, [](const std::string &r) {
        const auto it = parents.find(r);
        return it == parents.end() ? std::string() : it->second;
    }, extra);
}
}  // namespace

int main() try {
    // 0.2.48: a server that says nothing has no mod menu for its players; staff keep it. F8 still opens the Online page.
    {
        const Config c = config("");
        check(!c.present && c.mode == Mode::everyone, "no [menu]: mode everyone");
        const Effective e = resolve(c, {});
        bool only = e.enabled && !e.open();
        for (std::size_t i = 0; i < featureCount; ++i) only = only && e.features.test(i) == onlineFeature(static_cast<Feature>(i));
        check(only, "no [menu]: a player has the player list, the character and PvP protection, no mod menu; the game is told");
        for (const char *staff : {"sixm-owner", "sixm-admin", "sixm-moderator"})
            check(resolve(c, roles({staff})).features.count() == featureCount, std::string("no [menu]: the whole menu for ") + staff);
        const auto all = config("[menu]\nmode = \"everyone\"\n");
        check(resolve(all, {}).open() && resolve(all, {}).allowed(Feature::teleport) && !resolve(all, {}).allowed(Feature::special_vehicles),
              "mode everyone: the mod menu for all, special vehicles by name");
        const auto one = config("[menu.features]\nvehicle_spawn = true\n");
        check(resolve(one, {}).allowed(Feature::vehicle_spawn) && !resolve(one, {}).allowed(Feature::god_mode),
              "a feature by name without a mode: that one only");
        const auto flight = config("[menu]\nmode = \"everyone\"\n[menu.features]\nspecial_vehicles = [\"pilot\"]\n");
        check(!resolve(flight, {}).allowed(Feature::special_vehicles) &&
              resolve(flight, {"pilot"}).allowed(Feature::special_vehicles) && !resolve(flight, {"pilot"}).open(),
              "flight needs a positive policy and an event");
        check(!resolve(config("[menu]\nmode = \"everyone\"\n[menu.features]\nspecial_vehicles = true\nvehicle_spawn = false"), {}).allowed(Feature::special_vehicles),
              "flight respects spawner lock");
        check(featureOfMethod("online.freeroam.flight") == Feature::special_vehicles &&
              featureOfCommand("spawnflight") == Feature::special_vehicles, "typed and UI spawn share policy");
    }
    // mode = "everyone" with per-feature locks.
    {
        const Config c = config(R"([menu]
mode = "everyone"
[menu.features]
teleport = false
never_wanted = "deny"
weapons = "allow"
god_mode = ["admin"]
noclip = ["admin", "moderator"]
spectate = true
)");
        const Effective player = resolve(c, roles({}));
        check(player.enabled, "everyone: a player opens the menu");
        check(!player.allowed(Feature::teleport) && !player.allowed(Feature::never_wanted), "false and \"deny\" block for everyone");
        check(player.allowed(Feature::weapons) && player.allowed(Feature::spectate) && player.allowed(Feature::visuals),
              "true, \"allow\" and unlisted features stay");
        check(!player.allowed(Feature::god_mode) && !player.allowed(Feature::noclip), "a role-locked feature: not for a player without the role");
        const Effective mod = resolve(c, roles({"sixm-moderator"}));
        check(mod.allowed(Feature::noclip) && !mod.allowed(Feature::god_mode), "a moderator: noclip (listed), not god mode (admin only)");
        const Effective owner = resolve(c, roles({"sixm-owner"}));
        check(owner.allowed(Feature::god_mode) && owner.allowed(Feature::noclip), "an owner is an admin and a moderator too (inheritance)");
        check(!owner.allowed(Feature::teleport), "a denied feature is denied to owners as well");
        const Effective dev = resolve(c, roles({"sixm-developer"}));
        check(!dev.allowed(Feature::god_mode) && !dev.allowed(Feature::noclip), "a developer is no admin or moderator");
    }
    // mode = "roles": with and without the role.
    {
        const Config c = config(R"([menu]
mode = "roles"
roles = ["admin", "police"]
)");
        check(c.mode == Mode::roles && c.roles.size() == 2, "roles mode read");
        check(!resolve(c, roles({})).enabled, "roles: a player without a listed role gets no menu");
        check(!resolve(c, roles({})).allowed(Feature::weapons), "roles: no menu, no feature");
        check(resolve(c, roles({"sixm-admin"})).enabled, "roles: an admin opens it");
        check(resolve(c, roles({"sixm-owner"})).enabled, "roles: an owner (who is an admin) opens it");
        check(resolve(c, roles({"sergeant"})).enabled, "roles: a server.toml role inheriting a listed one opens it");
        check(!resolve(c, roles({"sixm-viewer"})).enabled, "roles: a viewer does not");
    }
    // mode = "off".
    {
        const Config c = config("[menu]\nmode = \"off\"\n");
        const Effective e = resolve(c, roles({"sixm-owner"}));
        check(!e.enabled && !e.allowed(Feature::teleport), "off: nobody opens it, owners included");
        check(!eventData(c, e).find("enabled")->as_bool(), "off: the game is told enabled = false");
    }
    // A resource's word (msix.menu.set_policy), at runtime.
    {
        const Config c = config(R"([menu]
mode = "roles"
roles = ["admin"]
[menu.features]
god_mode = ["admin"]
)");
        Override o;
        std::string error;
        check(parseOverride(scr::parse_toml("roles = [\"admin\"]", "t").value(), o, error), "set_policy{roles = {\"admin\"}} read");
        const Effective made = resolve(c, roles({}), &o);
        check(made.enabled && made.allowed(Feature::god_mode), "a framework makes a player admin: menu and admin features");
        check(parseOverride(scr::parse_toml("enabled = true\n[features]\nnoclip = false\nteleport = false", "t").value(), o, error),
              "set_policy{enabled, features} read");
        const Effective e = resolve(c, roles({}), &o);
        check(e.enabled && !e.allowed(Feature::noclip) && !e.allowed(Feature::teleport) && !e.allowed(Feature::god_mode),
              "an override opens the menu for one player and switches single features off");
        check(parseOverride(scr::parse_toml("enabled = false", "t").value(), o, error) &&
                  !resolve(c, roles({"sixm-owner"}), &o).enabled, "an override closes it even for an owner");
        check(!parseOverride(scr::parse_toml("[features]\nflying = true", "t").value(), o, error) && has(error, "unknown feature"),
              "set_policy refuses an unknown feature");
        check(!parseOverride(scr::parse_toml("[features]\nnoclip = \"yes\"", "t").value(), o, error) && has(error, "true or false"),
              "set_policy refuses a feature that is not true or false");
        check(!parseOverride(scr::parse_toml("colour = 1", "t").value(), o, error) && has(error, "unknown key"), "set_policy refuses unknown keys");
        check(!parseOverride(scr::parse_toml("roles = [\"Admin!\"]", "t").value(), o, error), "set_policy refuses bad role names");
        Override none;
        check(none.empty() && resolve(c, roles({}), &none) == resolve(c, roles({})), "an empty override changes nothing");
    }
    // Which server actions and typed commands each feature refuses (a modified game cannot get round the menu).
    {
        check(featureOfMethod("online.freeroam.spawn") == Feature::vehicle_spawn && featureOfMethod("online.freeroam.delete") == Feature::vehicle_spawn,
              "spawn and delete a vehicle: vehicle_spawn");
        check(featureOfMethod("online.freeroam.repair") == Feature::vehicle_tools, "repair: vehicle_tools");
        check(featureOfMethod("online.freeroam.heal") == Feature::god_mode, "heal: god_mode");
        check(featureOfMethod("online.freeroam.pvp_protection") == Feature::pvp_protection && featureOf("pvp_protection") == Feature::pvp_protection &&
                  std::string(labelOf(Feature::pvp_protection)) == "PvP Protection",
              "PvP protection (0.2.43): its own feature, so [menu] can block it");
        check(featureOfMethod("online.players.teleport") == Feature::teleport, "teleport to a player: teleport");
        check(featureOfMethod("online.players.spectate") == Feature::spectate && !featureOfMethod("online.players.spectate_stop"),
              "spectate is refused, stopping never is");
        check(featureOfMethod("online.creator.set") == Feature::appearance && !featureOfMethod("online.creator.get"),
              "saving a look is refused, reading it never is");
        check(!featureOfMethod("online.chat.send") && !featureOfMethod("online.freeroam.getout") && !featureOfMethod("characters.list"),
              "chat, getting out and the character pages are never menu features");
        check(featureOfCommand("spawncar") == Feature::vehicle_spawn && featureOfCommand("heal-self") == Feature::god_mode &&
                  featureOfCommand("player-teleport") == Feature::teleport && featureOfCommand("creator-set") == Feature::appearance,
              "the typed commands behind them are refused alike");
        const Config c = config("[menu.features]\nvehicle_spawn = false\n");
        check(c.present && c.mode == Mode::everyone, "[menu.features] alone (no [menu] keys) is a policy");
        const auto f = featureOfMethod("online.freeroam.spawn");
        check(f && !resolve(c, roles({})).allowed(*f), "the server refuses a blocked MenuAction (spawn) for that player");
        check(refusal(Feature::teleport) == "Disabled on this server: Teleport", "the refusal the player reads");
    }
    // own_car (the freeroam and heroes modes): a car for everyone, the rest stays with the staff; a chosen mode decides alone.
    {
        const auto player = resolve(config("[menu]\nown_car = true\n"), {});
        for (std::size_t i = 0; i < featureCount; ++i) {
            const auto f = static_cast<Feature>(i);
            check(player.allowed(f) == (onlineFeature(f) || f == Feature::vehicle_spawn || f == Feature::vehicle_tools), "own_car gives a car and nothing else");
        }
        check(!resolve(config("[menu]\nown_car = false\n"), {}).allowed(Feature::vehicle_spawn), "own_car = false: staff only");
        check(!resolve(config("[menu]\nown_car = true\n[menu.features]\nvehicle_spawn = false\n"), {}).allowed(Feature::vehicle_spawn), "the owner's own word wins");
        check(resolve(config("[menu]\nown_car = false\nmode = \"everyone\"\n"), {}).allowed(Feature::vehicle_spawn), "everyone means everyone");
        check(has(refused("[menu]\nown_car = 1\n"), "own_car is"), "own_car is a switch");
    }
    // The data the game is sent.
    {
        const Config c = config("[menu]\nmode = \"everyone\"\n[menu.features]\nweapons = false\n");
        const Value d = eventData(c, resolve(c, {}));
        const Value *features = d.find("features");
        check(features && features->is_map() && features->as_map().size() == featureCount, "player.menu lists every feature");
        check(!features->find("weapons")->as_bool() && features->find("teleport")->as_bool() && d.find("mode")->as_string() == "everyone",
              "player.menu: weapons off, the rest on");
    }
    // Configurations a server refuses to start with.
    check(has(refused("[menu]\nmode = \"admins\"\n"), "mode is"), "an unknown mode");
    check(has(refused("[menu]\nmode = \"roles\"\n"), "needs roles"), "roles mode without roles");
    check(has(refused("[menu]\nroles = \"admin\"\n"), "list of role names"), "roles that are not a list");
    check(has(refused("[menu]\nroles = [\"Admin\"]\n"), "not a role name"), "a role name with capitals");
    check(has(refused("[menu.features]\nflying = true\n"), "unknown feature"), "an unknown feature");
    check(has(refused("[menu.features]\nteleport = 1\n"), "teleport is"), "a feature that is not a rule");
    check(has(refused("[menu.features]\nteleport = []\n"), "write false"), "an empty role list");
    check(has(refused("[menu]\nsections = []\n"), "unknown key"), "an unknown key");
    std::cout << "menu policy: all checks passed\n";
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
