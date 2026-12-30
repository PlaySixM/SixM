#pragma once
// C016: the in-game interface a server enables (gameplay.toml [ui]).
//
// The first-party HUD always carries the core multiplayer interface (connection status, server,
// latency, critical errors). Everything else is optional and chosen by the server operator:
//   resources    which installed UI resources the client may open (and whose hotkeys it owns)
//   hud_modules  which optional HUD blocks the first-party HUD draws
// The default is the freeroam profile: no economy, no bank page, no inventory hotkey. A roleplay
// server opts in, for example resources = ["hud", "notifications", "character", "bank", "inventory"]
// and hud_modules = ["vitals", "economy", "needs"]. The economy services, balances and Lua APIs
// are unaffected by this choice; only what the client shows changes.
#include "shared/json.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::uiprofile {

/// Optional HUD blocks. "vitals": health and armour; "location": street and heading; "needs":
/// hunger, thirst, stamina; "voice"; "vehicle": speed, fuel, gear; "economy": cash, bank, job.
/// SixM Online: "cash": cash alone, briefly after it changes; "combat": kill feed and weapon box;
/// "rank": rank and RP bar; "objective": the next-objective line; "race": checkpoint,
/// position and time.
inline const std::vector<std::string> &hudModules() {
    static const std::vector<std::string> modules{"vitals", "location", "needs", "voice", "vehicle", "economy", "rank", "objective", "race", "cash", "combat"};
    return modules;
}

/// A resource or profile name: 1-64 of [a-z0-9._-].
inline bool validId(std::string_view s) {
    if (s.empty() || s.size() > 64) return false;
    for (char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return false;
    return true;
}

/// gameplay.toml [presence]: whether players' Discord shows this server (client/discord_presence.hpp). On by default.
/// The wording is SixM's own ("Playing on <server>", the player count): a server can turn it off, not write its own
/// text on players' profiles.
struct Presence {
    bool enabled = true;
    [[nodiscard]] bool isDefault() const { return enabled; }
};

struct Profile {
    std::string name = "freeroam";
    std::vector<std::string> resources{"hud", "notifications", "character"};
    std::vector<std::string> modules{"vitals", "vehicle"};
    /// The server mode (server/modes.hpp), empty without one, and the [client] options as JSON
    /// (name tags, keybinds, F8 menu sections, native HUD parts, world features). Sent only when set.
    std::string mode;
    std::string options = "{}";
    Presence presence;
};

/// Builds a validated profile. Empty optional lists keep the freeroam defaults. Throws
/// std::invalid_argument naming the bad entry; the server refuses to start with it.
inline Profile make(std::string name, const std::vector<std::string> *resources, const std::vector<std::string> *modules) {
    Profile p;
    if (!name.empty()) {
        if (!validId(name)) throw std::invalid_argument("[ui] profile must be 1-64 of a-z 0-9 . _ -");
        p.name = std::move(name);
    }
    if (resources) {
        if (resources->size() > 32) throw std::invalid_argument("[ui] resources lists at most 32 resources");
        p.resources.clear();
        for (const auto &r : *resources) {
            if (!validId(r)) throw std::invalid_argument("[ui] resources: \"" + r.substr(0, 64) + "\" is not a resource id");
            if (std::find(p.resources.begin(), p.resources.end(), r) == p.resources.end()) p.resources.push_back(r);
        }
        // The core multiplayer interface lives in the first-party HUD: it cannot be switched off.
        if (std::find(p.resources.begin(), p.resources.end(), "hud") == p.resources.end())
            p.resources.insert(p.resources.begin(), "hud");
    }
    if (modules) {
        p.modules.clear();
        for (const auto &m : *modules) {
            if (std::find(hudModules().begin(), hudModules().end(), m) == hudModules().end())
                throw std::invalid_argument("[ui] hud_modules: unknown module \"" + m.substr(0, 64) + "\"");
            if (std::find(p.modules.begin(), p.modules.end(), m) == p.modules.end()) p.modules.push_back(m);
        }
    }
    return p;
}

inline std::string list(const std::vector<std::string> &items) {
    std::string out = "[";
    for (std::size_t i = 0; i < items.size(); ++i) out += (i ? ",\"" : "\"") + jsonEscape(items[i]) + "\"";
    return out + "]";
}

/// The ui.profile event a server sends a session after a successful login.
inline std::string eventText(const Profile &p, std::string_view server) {
    const std::string name(server.substr(0, 128));
    return "{\"t\":\"event\",\"name\":\"ui.profile\",\"script\":false,\"data\":{\"profile\":\"" + jsonEscape(p.name) +
           "\",\"server\":\"" + jsonEscape(name) + "\",\"resources\":" + list(p.resources) +
           ",\"hud_modules\":" + list(p.modules) + (p.mode.empty() ? "" : ",\"mode\":\"" + jsonEscape(p.mode) + "\"") +
           (p.options.empty() || p.options == "{}" ? "" : ",\"options\":" + p.options) +
           // Sent only when the server changed it, so older clients and default servers see the same event as before.
           (p.presence.isDefault() ? std::string() : std::string(",\"presence\":{\"enabled\":false}")) +
           "}}";
}

} // namespace sixm::uiprofile
