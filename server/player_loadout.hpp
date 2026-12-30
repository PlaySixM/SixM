#pragma once
// Weapons and restraints per player, for scripts (docs/developers/WEAPONS_AND_CONTROL.md). The server decides, the player's
// own game does it; a game before 0.2.49 ignores both notices. Nothing happens to anybody until a script asks.
//
//   msix.weapons.give / remove / set / release   (permission sixm.weapons)
//     notice player.loadout {serial, clear?, take = {hash}, give = {{hash, ammo?}}}: done in the order clear, take, give, once
//     per serial, once the player stands alive and free. ammo: exactly this many rounds of the weapon's ammo afterwards.
//     After a set the script's list is the player's: give and remove change it, it is told again after a respawn and a
//     reconnection (a new body has none of it), and [spawn] starter_weapons are not given meanwhile. It ends when the
//     character stops playing, with release, and with the resource that set it. A give without a set is given once.
//   msix.players.control   (permission sixm.players.control)
//     notice player.control {pose?, freeze?, weapons?, vehicles?}: the whole state, a missing key is normal. Told again after
//     a reconnection and a respawn; it ends when the character stops playing and with the resource that set it.
//     notice player.poses {poses: [{entity, pose}]}: what the others show, the whole list of the OTHER posed players of the
//     receiver's instance (at most 32; empty clears it), when it changed and after a join or a change of instance.
// Pure: no server types, tested in tests/player_loadout_tests.cpp.
#include "server/starter_weapons.hpp"

#include <functional>

namespace sixm::loadout {

using msix::script::Value;
inline constexpr std::size_t maxGive = 16, maxTake = 32;  ///< what one notice may hold (the game's limits)
inline constexpr std::int64_t maxAmmo = starter::maxAmmo;

struct Item {
    std::uint32_t hash{};
    std::optional<std::int64_t> ammo;  ///< none: as the game gives it
    bool operator==(const Item &) const = default;
};

/// {weapon = "WEAPON_PISTOL" or "0x5875B5DC", ammo = 0-9999?}
inline std::optional<Item> item(const Value &t, std::string &error) {
    const Value *w = t.is_map() ? t.find("weapon") : nullptr;
    const auto hash = w && w->is_string() ? starter::weaponHash(w->as_string()) : std::nullopt;
    if (!hash) return error = "weapon is the game's name (\"WEAPON_PISTOL\") or hash (\"0x5875B5DC\") of a weapon", std::nullopt;
    Item out{*hash, std::nullopt};
    if (const Value *a = t.find("ammo"); a && !a->is_nil()) {
        if (!a->is_int() || a->as_int() < 0 || a->as_int() > maxAmmo)
            return error = "ammo is a whole number from 0 to " + std::to_string(maxAmmo), std::nullopt;
        out.ammo = a->as_int();
    }
    return out;
}
/// One weapon (weapon =, ammo =) or several (weapons = {{weapon =, ammo =}, ...} or, for a remove, {"WEAPON_PISTOL", ...}).
inline std::optional<std::vector<Item>> items(const Value &args, std::size_t most, bool names, std::string &error) {
    const Value *list = args.find("weapons");
    if (!list) {
        auto one = item(args, error);
        return one ? std::optional(std::vector<Item>{*one}) : std::nullopt;
    }
    // An empty Lua table has no kind of its own: it arrives as an empty record.
    if (list->is_map() && list->as_map().empty()) return std::vector<Item>{};
    if (!list->is_array()) return error = "weapons is a list: {{weapon = \"WEAPON_PISTOL\", ammo = 60}}", std::nullopt;
    if (list->as_array().size() > most) return error = "at most " + std::to_string(most) + " weapons", std::nullopt;
    std::vector<Item> out;
    for (const auto &v : list->as_array()) {
        auto one = names && v.is_string() ? item(Value::map({{"weapon", v}}), error) : item(v, error);
        if (!one) return std::nullopt;
        if (std::any_of(out.begin(), out.end(), [&](const Item &o) { return o.hash == one->hash; }))
            return error = "a weapon is listed twice", std::nullopt;
        out.push_back(*one);
    }
    return out;
}

/// The lists by session. Each call returns the notice's data; an error text instead when the list would be too long.
class Book {
  public:
    std::optional<Value> give(const std::string &session, const std::vector<Item> &weapons, std::string &error) {
        auto &h = held_[session];
        if (h.exact) {
            auto next = h.list;
            for (const auto &w : weapons) {
                const auto own = std::find_if(next.begin(), next.end(), [&](const Item &o) { return o.hash == w.hash; });
                if (own == next.end()) next.push_back(w);
                else if (w.ammo) own->ammo = w.ammo;
            }
            if (next.size() > maxGive) return error = "the player's list would have more than " + std::to_string(maxGive) + " weapons", std::nullopt;
            h.list = std::move(next);
        }
        return data(h, false, {}, weapons);
    }
    Value remove(const std::string &session, const std::vector<Item> &weapons) {
        auto &h = held_[session];
        for (const auto &w : weapons) std::erase_if(h.list, [&](const Item &o) { return o.hash == w.hash; });
        return data(h, false, weapons, {});
    }
    Value set(const std::string &session, const std::string &resource, std::uint32_t starts, std::vector<Item> list) {
        auto &h = held_[session];
        h.exact = true, h.resource = resource, h.starts = starts, h.list = std::move(list);
        return data(h, true, {}, h.list);
    }
    /// The list again for a new body; nullopt without one.
    std::optional<Value> again(const std::string &session) {
        const auto it = held_.find(session);
        if (it == held_.end() || !it->second.exact) return std::nullopt;
        return data(it->second, true, {}, it->second.list);
    }
    /// The player's weapons are their own again (they keep what they carry). False: they were.
    bool release(const std::string &session) {
        const auto it = held_.find(session);
        if (it == held_.end() || !it->second.exact) return false;
        it->second.exact = false, it->second.list.clear();
        return true;
    }
    bool owns(const std::string &session) const {
        const auto it = held_.find(session);
        return it != held_.end() && it->second.exact;
    }
    const std::vector<Item> *list(const std::string &session) const {
        const auto it = held_.find(session);
        return it != held_.end() && it->second.exact ? &it->second.list : nullptr;
    }
    /// The character stopped playing. The serial stays: a game that is still there takes only a newer one.
    void ended(const std::string &session) { release(session); }
    void forget(const std::string &session) { held_.erase(session); }
    /// The player is back after a lost connection, with a session of a new number. The serial goes on, so a game that never closed takes the next one.
    void resumed(const std::string &before, const std::string &now) {
        if (before == now) return;
        auto old = held_.extract(before);
        if (!old) return;
        old.key() = now;
        held_.erase(now);
        held_.insert(std::move(old));
    }
    /// Lists of resources that no longer run (`running`: how often it has started, 0: not running).
    void sweep(const std::function<std::uint32_t(const std::string &)> &running) {
        for (auto &[session, h] : held_)
            if (h.exact && running(h.resource) != h.starts) h.exact = false, h.list.clear();
    }

  private:
    struct Held {
        bool exact = false;
        std::string resource;
        std::uint32_t starts{};
        std::vector<Item> list;
        std::uint32_t serial{};
    };
    static Value data(Held &h, bool clear, const std::vector<Item> &take, const std::vector<Item> &give) {
        Value::Array out, in;
        for (const auto &w : take) out.emplace_back(std::int64_t(w.hash));
        for (const auto &w : give) {
            Value::Map one{{"hash", Value(std::int64_t(w.hash))}};
            if (w.ammo) one.push_back({"ammo", Value(*w.ammo)});
            in.emplace_back(std::move(one));
        }
        return Value::map({{"serial", Value(std::int64_t(++h.serial))}, {"clear", Value(clear)}, {"take", Value(std::move(out))}, {"give", Value(std::move(in))}});
    }
    std::map<std::string, Held> held_;
};

/// What a script holds a player to.
struct Control {
    std::string pose = "none";  ///< "none", "hands_up", "cuffed"
    bool freeze = false, weapons = true, vehicles = true;
    bool normal() const { return pose == "none" && !freeze && weapons && vehicles; }
    bool operator==(const Control &) const = default;
};
inline std::optional<Control> control(const Value &args, std::string &error) {
    Control c;
    for (const auto &e : args.as_map()) {
        if (e.key == "session") continue;
        if (e.key == "pose") {
            if (!e.value.is_string() || (e.value.as_string() != "none" && e.value.as_string() != "hands_up" && e.value.as_string() != "cuffed"))
                return error = "pose is \"none\", \"hands_up\" or \"cuffed\"", std::nullopt;
            c.pose = e.value.as_string();
        } else if (e.key == "freeze" || e.key == "weapons" || e.key == "vehicles") {
            if (!e.value.is_bool()) return error = e.key + " is true or false", std::nullopt;
            (e.key == "freeze" ? c.freeze : e.key == "weapons" ? c.weapons : c.vehicles) = e.value.as_bool();
        } else {
            return error = "unknown key \"" + e.key.substr(0, 40) + "\" (pose, freeze, weapons, vehicles)", std::nullopt;
        }
    }
    return c;
}
inline Value controlData(const Control &c) {
    Value::Map out;
    if (c.pose != "none") out.push_back({"pose", Value(c.pose)});
    if (c.freeze) out.push_back({"freeze", Value(true)});
    if (!c.weapons) out.push_back({"weapons", Value(false)});
    if (!c.vehicles) out.push_back({"vehicles", Value(false)});
    return Value(std::move(out));
}

class Controls {
  public:
    /// A hit that was already on its way when the script took the weapons away still counts.
    static constexpr std::uint64_t graceMs = 2000;
    void set(const std::string &session, const std::string &resource, std::uint32_t starts, const Control &c, std::uint64_t now) {
        if (c.normal()) {
            held_.erase(session);
            return;
        }
        const auto it = held_.find(session);
        const std::uint64_t since = it != held_.end() && !it->second.control.weapons && !c.weapons ? it->second.unarmedSince : now;
        held_[session] = {c, resource, starts, since};
    }
    const Control *of(const std::string &session) const {
        const auto it = held_.find(session);
        return it == held_.end() ? nullptr : &it->second.control;
    }
    /// The server takes no hits of this player's.
    bool harmless(const std::string &session, std::uint64_t now) const {
        const auto it = held_.find(session);
        return it != held_.end() && !it->second.control.weapons && now - it->second.unarmedSince >= graceMs;
    }
    bool forget(const std::string &session) { return held_.erase(session) > 0; }
    /// As Book::resumed.
    void resumed(const std::string &before, const std::string &now) {
        if (before == now) return;
        auto old = held_.extract(before);
        if (!old) return;
        old.key() = now;
        held_.erase(now);
        held_.insert(std::move(old));
    }
    /// Players held by a resource that no longer runs: let go, and named so their games hear it.
    std::vector<std::string> sweep(const std::function<std::uint32_t(const std::string &)> &running) {
        std::vector<std::string> out;
        std::erase_if(held_, [&](const auto &kv) {
            if (running(kv.second.resource) == kv.second.starts) return false;
            out.push_back(kv.first);
            return true;
        });
        return out;
    }
    bool empty() const { return held_.empty(); }
    /// (session, pose) of everybody who stands in one.
    std::vector<std::pair<std::string, std::string>> posed() const {
        std::vector<std::pair<std::string, std::string>> out;
        for (const auto &[session, h] : held_)
            if (h.control.pose != "none") out.emplace_back(session, h.control.pose);
        return out;
    }

  private:
    struct Held {
        Control control;
        std::string resource;
        std::uint32_t starts{};
        std::uint64_t unarmedSince{};
    };
    std::map<std::string, Held> held_;
};

/// Who has been told which poses. Costs nothing until a script poses somebody.
class Poses {
  public:
    static constexpr std::size_t most = 32;
    struct Posed {
        std::string session, instance, entity, pose;
    };
    struct Viewer {
        std::string session, instance;
    };
    bool used() const { return used_; }
    /// A new connection or character: its game knows nothing yet.
    void joined(const std::string &session) { told_.erase(session); }
    /// `posed`: those in the world and alive. `send(session, data)` for every viewer whose list is not what they were told.
    template <class Send> void update(const std::vector<Posed> &posed, const std::vector<Viewer> &viewers, Send &&send) {
        used_ = used_ || !posed.empty();
        if (!used_) return;
        std::map<std::string, std::string> now;
        for (const auto &v : viewers) {
            Value::Array list;
            std::string key = v.instance;
            for (const auto &p : posed) {
                if (p.instance != v.instance || p.session == v.session || list.size() >= most) continue;
                list.push_back(Value::map({{"entity", Value(p.entity)}, {"pose", Value(p.pose)}}));
                key += '\n' + p.entity + ' ' + p.pose;
            }
            const auto it = told_.find(v.session);
            if (it == told_.end() || it->second != key) send(v.session, Value::map({{"poses", Value(std::move(list))}}));
            now[v.session] = std::move(key);
        }
        told_ = std::move(now);
    }

  private:
    bool used_ = false;
    std::map<std::string, std::string> told_;
};

}  // namespace sixm::loadout
