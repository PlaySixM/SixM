#pragma once
// Starter weapons (0.2.43): what every player who joins gets, like GTA Online's pistol. Off unless the server's
// gameplay.toml says so (2026-12-18: on by default only in the SixM Online preset, server/presets/online):
//
//   [spawn]
//   starter_weapons = [{weapon = "0x5875B5DC", ammo = 120, components = []}]   # Klose K17
//
// `weapon` is the game's weapon hash ("0x5875B5DC") or its name ("WEAPON_PISTOL", hashed as the game does: joaat of the
// lower-case name); `ammo` 0..9999 is the ammo of its type the player has at least once it is given (0: as it comes,
// for melee weapons). At most 8 weapons. No [spawn] or an empty list: nobody is given anything.
//
// `components` (optional, at most 4: suppressor candidates, hashes or names) are EXPERIMENTAL (0.2.43 final review #7):
// the native that fits them (_ADD_WEAPON_OBJECT_COMPONENTS) takes a game script array whose layout is not confirmed in
// game. A list that is not empty is refused unless [spawn] also says starter_weapons_components_experimental = true;
// then the game tries them in order on the drawn weapon (only ones the game lists as mods of that weapon) and keeps
// the first that silences it (adapters/menu/starter_weapons_menu.inl).
//
// The server tells only the session's own client that negotiated starterWeaponsCapability (protocol/codec.hpp), with the
// notice player.starter_weapons {serial, reason, weapons: [{hash, ammo, weapon, components}]}: on every character activation
// ("join", a resumed one too) and after every respawn ("respawn"). The serial grows per session, so each notice is a new
// occasion for the game. What is given and when is the game's (adapters/larp/starter_weapons.hpp): only weapons the
// player does not own, and never ammo on top of a weapon they still have; the server holds no inventory of them.
// Pure: no MSix server types, tested in tests/starter_weapons_tests.cpp.
#include <msix/scripting/value.hpp>

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::starter {

inline constexpr std::size_t maxWeapons = 8;
inline constexpr std::int64_t maxAmmo = 9999;
inline constexpr std::size_t maxComponents = 4;

struct Weapon {
    std::uint32_t hash{};
    std::int64_t ammo{};
    std::string name;  ///< as configured (for the log and the notice)
    std::vector<std::uint32_t> components;  ///< weapon component hashes (a suppressor), fitted when it is drawn
};
struct Config {
    std::vector<Weapon> weapons;
    bool componentsExperimental = false;  ///< [spawn] starter_weapons_components_experimental (components allowed)
};

/// The game's hash of a name: joaat of the lower-case name.
constexpr std::uint32_t joaat(std::string_view s) {
    std::uint32_t h = 0;
    for (char ch : s) {
        const char c = (ch >= 'A' && ch <= 'Z') ? char(ch - 'A' + 'a') : ch;
        h += std::uint8_t(c);
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    h += h << 15;
    return h;
}

/// "0x5875B5DC" (1 to 8 hex digits) or a name of [A-Za-z0-9_] (1..64): its hash; nullopt for anything else, for zero and
/// for the unarmed "weapon".
inline std::optional<std::uint32_t> weaponHash(std::string_view text) {
    std::uint32_t h = 0;
    if (text.size() >= 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        if (text.size() == 2 || text.size() > 10) return std::nullopt;
        for (char c : text.substr(2)) {
            const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0) return std::nullopt;
            h = (h << 4) | std::uint32_t(d);
        }
    } else {
        if (text.empty() || text.size() > 64) return std::nullopt;
        for (char c : text)
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) return std::nullopt;
        h = joaat(text);
    }
    if (!h || h == joaat("weapon_unarmed") || h == 0x5595784Fu) return std::nullopt;  // unarmed (GTA VI's is 0x5595784F)
    return h;
}

/// [spawn] of gameplay.toml (nil: none). Throws std::runtime_error on a bad configuration, naming what is wrong.
inline Config parse(const msix::script::Value &spawn) {
    using msix::script::Value;
    auto fail = [](const std::string &why) { throw std::runtime_error("gameplay.toml: [spawn] " + why); };
    Config c;
    if (spawn.is_nil()) return c;
    if (!spawn.is_map()) fail("must be a table");
    for (const auto &e : spawn.as_map())
        if (e.key != "starter_weapons" && e.key != "starter_weapons_components_experimental")
            fail("has an unknown key \"" + e.key.substr(0, 40) + "\" (starter_weapons, starter_weapons_components_experimental)");
    if (const Value *x = spawn.find("starter_weapons_components_experimental")) {
        if (!x->is_bool()) fail("starter_weapons_components_experimental is true or false");
        c.componentsExperimental = x->as_bool();
    }
    const Value *list = spawn.find("starter_weapons");
    if (!list) return c;
    if (!list->is_array()) fail("starter_weapons must be a list, e.g. [{weapon = \"0x5875B5DC\", ammo = 120}]");
    if (list->as_array().size() > maxWeapons) fail("starter_weapons has more than " + std::to_string(maxWeapons) + " weapons");
    std::set<std::uint32_t> seen;
    for (std::size_t i = 0; i < list->as_array().size(); ++i) {
        const Value &w = list->as_array()[i];
        const std::string where = "starter_weapons[" + std::to_string(i + 1) + "]";
        if (!w.is_map()) fail(where + " must be a table {weapon = \"...\", ammo = 120}");
        for (const auto &e : w.as_map())
            if (e.key != "weapon" && e.key != "ammo" && e.key != "components")
                fail(where + " has an unknown key \"" + e.key.substr(0, 40) + "\" (weapon, ammo, components)");
        const Value *name = w.find("weapon");
        if (!name || !name->is_string()) fail(where + ": weapon is a hash (\"0x5875B5DC\") or a name (\"WEAPON_PISTOL\")");
        const auto hash = weaponHash(name->as_string());
        if (!hash) fail(where + ": weapon \"" + name->as_string().substr(0, 64) + "\" is not a weapon hash (\"0x5875B5DC\") or name");
        if (!seen.insert(*hash).second) fail(where + ": weapon \"" + name->as_string().substr(0, 64) + "\" is listed twice");
        std::int64_t ammo = 0;
        if (const Value *a = w.find("ammo")) {
            if (!a->is_int()) fail(where + ": ammo is a whole number from 0 to " + std::to_string(maxAmmo));
            ammo = a->as_int();
            if (ammo < 0 || ammo > maxAmmo) fail(where + ": ammo is a whole number from 0 to " + std::to_string(maxAmmo));
        }
        std::vector<std::uint32_t> components;
        if (const Value *parts = w.find("components")) {
            const std::string bad = where + ": components is a list of up to " + std::to_string(maxComponents) +
                                    " component hashes (\"0x15DDE7F6\") or names";
            if (!parts->is_array() || parts->as_array().size() > maxComponents) fail(bad);
            for (const Value &k : parts->as_array()) {
                const auto h = k.is_string() ? weaponHash(k.as_string()) : std::nullopt;
                if (!h) fail(bad);
                if (std::find(components.begin(), components.end(), *h) == components.end()) components.push_back(*h);
            }
            if (!components.empty() && !c.componentsExperimental)
                fail(where + ": components are experimental (an unconfirmed game native): add starter_weapons_components_experimental = true to [spawn], or use components = []");
        }
        c.weapons.push_back({*hash, ammo, name->as_string(), std::move(components)});
    }
    return c;
}

/// The notice's data.
inline msix::script::Value eventData(const Config &c, std::uint32_t serial, std::string_view reason) {
    using msix::script::Value;
    Value::Array list;
    for (const auto &w : c.weapons) {
        Value::Array components;
        for (const auto k : w.components) components.emplace_back(std::int64_t(k));
        list.push_back(Value::map({{"hash", Value(std::int64_t(w.hash))}, {"ammo", Value(w.ammo)}, {"weapon", Value(w.name)},
                                   {"components", Value(std::move(components))}}));
    }
    return Value::map({{"serial", Value(std::int64_t(serial))}, {"reason", Value(reason)}, {"weapons", Value(std::move(list))}});
}

/// Which sessions hear it, and each one's serial.
class Book {
  public:
    void configure(Config c) { config_ = std::move(c); }
    const Config &config() const { return config_; }
    /// The session's connection negotiated starterWeaponsCapability (on), or ended (off).
    void setClient(const std::string &session, bool on) {
        if (on) clients_.insert(session);
        else {
            clients_.erase(session);
            serials_.erase(session);
        }
    }
    bool client(const std::string &session) const { return clients_.count(session) != 0; }
    /// The notice's data for `session` on an occasion ("join", "respawn"), or nullopt: the session's client did not ask
    /// for it. Sent with an empty list too when nothing is configured, so a game always knows where it stands.
    /// `give` = false: an empty list, so weapons still waiting in the game are not given (server/player_loadout.hpp).
    std::optional<msix::script::Value> occasion(const std::string &session, std::string_view reason, bool give = true) {
        if (session.empty() || !client(session)) return std::nullopt;
        return eventData(give ? config_ : Config{}, ++serials_[session], reason);
    }

  private:
    Config config_;
    std::set<std::string> clients_;
    std::map<std::string, std::uint32_t> serials_;
};

}  // namespace sixm::starter
