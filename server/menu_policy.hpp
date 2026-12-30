#pragma once
// The F8 menu's policy on this server (gameplay.toml [menu], docs/developers/MENU_POLICY.md): who may open the SixM Menu
// and which of its features work here, per player.
//
//   [menu]
//   mode = "everyone"                 # "everyone" (default, as before 0.2.43), "roles" or "off"
//   roles = ["admin", "moderator"]    # mode = "roles": players holding one of these may open it
//   [menu.features]
//   teleport = true                   # true / "allow" (default), false / "deny", or a list of roles that keep it
//   god_mode = ["admin"]
//
// Roles are the server's own: operator roles (operators.toml, as MSix roles sixm-<role>, with their inheritance: an
// owner is also an admin, a moderator and a viewer), the roles of server.toml [[roles]] and their parents, and roles a
// resource gives a player for the menu (msix.menu.set_policy{roles = ...}). A resource can also switch the menu or a
// feature on or off for one player; its word wins over the configuration until it clears it or the player leaves.
//
// The menu runs on the player's game: it hides what the policy blocks. The server refuses the actions it serves itself
// (featureOfMethod), so a modified game gets no vehicle, heal, teleport or spectate from a blocked feature; what is purely
// the game's own (god mode, noclip, ESP) is up to the menu. Pure: the server and its tests call it.
#include <msix/scripting/value.hpp>

#include <array>
#include <bitset>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::menupolicy {

enum class Feature : unsigned {
    teleport,       ///< Teleport page, waypoint and undo hotkeys, Teleport to Player (online.players.teleport)
    vehicle_spawn,  ///< Vehicle Spawner, Spawn by Model, Saved Vehicles; delete, lock, unlock the spawned car
    vehicle_tools,  ///< Vehicle page: repair, protection, performance, mods, Vehicle Jump, Auto Drive
    god_mode,       ///< Player > Health & Abilities (God Mode, health, armour, regeneration), Heal
    never_wanted,   ///< Wanted Level, Heat, police and peds ignoring you
    weapons,        ///< Weapons page: give weapons, ammo, gun modes, loadouts
    noclip,         ///< Player > Movement (noclip, super jump, run speed) and the noclip hotkey
    freecam,        ///< Creator & Freecam (Ghost Observer, detached freecam)
    sandbox,        ///< Ped Spawner, Bodyguards, Spawn by Hash, Spooner and the Sandbox's toys
    visuals,        ///< Visuals: ESP, radar, info panel, markers
    player_list,    ///< Online > Players and the waypoints to players; the Z player list (online.players.list)
    spectate,       ///< Spectate a player (online.players.spectate)
    appearance,     ///< Online > Character: SixM's character creator (online.creator.set / reset)
    pvp_protection, ///< Online > PvP Protection (0.2.43): no damage to or from other players (online.freeroam.pvp_protection)
    special_vehicles,
    count
};
inline constexpr std::size_t featureCount = static_cast<std::size_t>(Feature::count);
inline constexpr std::array<std::string_view, featureCount> featureNames{
    "teleport", "vehicle_spawn", "vehicle_tools", "god_mode", "never_wanted", "weapons", "noclip",
    "freecam",  "sandbox",       "visuals",       "player_list", "spectate", "appearance", "pvp_protection", "special_vehicles"};
inline std::string_view nameOf(Feature f) { return featureNames[static_cast<std::size_t>(f)]; }
std::optional<Feature> featureOf(std::string_view name);
/// A short English description, for messages and the docs ("Teleport").
const char *labelOf(Feature f);

enum class Mode { everyone, roles, off };
const char *nameOf(Mode m);

struct Rule {
    enum Kind { allow, deny, roles } kind = allow;
    std::vector<std::string> list;  ///< kind == roles
    bool operator==(const Rule &) const = default;
};

struct Config {
    bool present = false;  ///< gameplay.toml has a [menu] table
    Mode mode = Mode::everyone;
    std::vector<std::string> roles;
    std::array<Rule, featureCount> features{};  ///< what everyone has, until parse() applies the defaults
};
/// What belongs to playing online rather than to the mod menu: on for everyone unless the server says otherwise.
constexpr bool onlineFeature(Feature f) {
    return f == Feature::player_list || f == Feature::appearance || f == Feature::pvp_protection;
}
/// The roles that keep the mod menu on a server that doesn't say (0.2.48); an owner is an admin too.
inline const std::vector<std::string> staffRoles{"admin", "moderator"};
/// Reads gameplay.toml [menu] (nil: the defaults). 0.2.48: a server that writes no `mode` has no mod menu for its players:
/// each feature it doesn't name is for staffRoles alone, except onlineFeature's. `mode = "everyone"` gives it to all.
/// `own_car = true` (the freeroam and heroes modes): without a `mode`, every player may still spawn, lock and repair a car.
/// Throws std::runtime_error naming the key for a bad value or an unknown key, so a server never starts with a policy it misread.
Config parse(const msix::script::Value &section);

/// A role name: 1-32 of [a-z0-9_-].
bool validRole(std::string_view role);

/// A resource's word for one player (msix.menu.set_policy). Unset fields leave the configuration's.
struct Override {
    std::optional<bool> enabled;
    std::vector<std::string> roles;  ///< roles held for the menu's rules only
    std::array<std::optional<bool>, featureCount> features{};
    [[nodiscard]] bool empty() const;
};
/// Reads set_policy's table {enabled = bool, roles = {...}, features = {name = bool}}. False with `error` for anything
/// else (unknown keys and features included).
bool parseOverride(const msix::script::Value &t, Override &out, std::string &error);

/// What one player gets.
struct Effective {
    bool enabled = true;
    std::bitset<featureCount> features = std::bitset<featureCount>().set();
    [[nodiscard]] bool allowed(Feature f) const { return enabled && features.test(static_cast<std::size_t>(f)); }
    /// With no player.menu event the client assumes legacy features only.
    [[nodiscard]] bool open() const {
        return enabled && !allowed(Feature::special_vehicles) && features.count() == featureCount - 1;
    }
    bool operator==(const Effective &) const = default;
};
/// roles: every role the player holds (expanded: rolesOf). The resource's override, if any, wins.
Effective resolve(const Config &c, const std::set<std::string> &roles, const Override *o = nullptr);

/// The player's roles for the menu's rules: each assigned role and every role it inherits (parentOf: a role's parent,
/// "" for none), "sixm-<role>" also as "<role>", plus `extra`.
template <class ParentOf>
std::set<std::string> rolesOf(const std::vector<std::string> &assigned, ParentOf parentOf, const std::vector<std::string> &extra = {}) {
    std::set<std::string> out;
    auto add = [&](const std::string &r) {
        out.insert(r);
        if (r.starts_with("sixm-") && r.size() > 5) out.insert(r.substr(5));
    };
    for (std::string r : assigned)
        for (int depth = 0; !r.empty() && depth < 16 && !out.contains(r); ++depth) {
            add(r);
            r = parentOf(r);
        }
    for (const auto &r : extra) add(r);
    return out;
}

/// The menu feature a UI method belongs to: the server refuses it for a player without the feature.
std::optional<Feature> featureOfMethod(std::string_view method);
/// The same for the player commands behind those methods (server/gameplay.cpp's commandOf, the online resources):
/// typed by a player ("spawncar adder"), they are refused alike.
std::optional<Feature> featureOfCommand(std::string_view command);

/// The "player.menu" event's data: {enabled, mode, features = {name = bool}, message}.
msix::script::Value eventData(const Config &c, const Effective &e);
/// get_policy's answer: eventData plus {session, roles, overridden}.
msix::script::Value describe(const Config &c, const Effective &e, const std::set<std::string> &roles, bool overridden,
                             const std::string &session);

/// The refusal a player reads: "Disabled on this server: Teleport".
std::string refusal(Feature f);

}  // namespace sixm::menupolicy
