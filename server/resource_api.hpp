// Generic developer API for Lua resources (docs/RESOURCE_API.md):
//   msix.ui.register_method / unregister_method / error  - UI methods served by a resource
//   msix.ui.emit                                         - UI events from a resource to players' pages
//   msix.store.get / set / set_many / delete / delete_many / incr / keys - a persistent key-value store per resource
// Nothing here is specific to one kind of resource: phones, businesses, jobs and custom menus all
// use the same calls. Names a resource may use are its own "<resource id>.*" plus what the operator
// grants in gameplay.toml [resource_api]; the names of the server's own methods and events are
// reserved, so no resource can take over or imitate them.
#pragma once

#include <msix/data/persistence.hpp>
#include <msix/scripting/scripting.hpp>
#include <msix/server/json.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace sixm {

class ResourceApi {
public:
    struct Config {
        /// Extra names per resource: exact names ("phone.notify") or prefixes ("taxi.*").
        std::map<std::string, std::vector<std::string>> namespaces;
        /// UI resource ids (page manifest ids) a resource may address with msix.ui.emit{ui = ...}.
        std::map<std::string, std::vector<std::string>> uiTargets;
        double eventsPerSecond = 20, eventBurst = 40; ///< Per resource and player.
        std::int64_t storeMaxKeys = 100000;           ///< Per resource.
        std::size_t storeMaxValueBytes = 64 * 1024;   ///< JSON size of one value.
    };
    /// Reads gameplay.toml [resource_api]; throws std::runtime_error on a malformed section.
    static Config parseConfig(const msix::script::Value &section);

    /// What the server provides.
    struct Host {
        std::function<bool(const std::string &session)> online;                                  ///< An active player.
        std::function<std::optional<std::string>(const std::string &character)> sessionOfCharacter; ///< Its active session.
        std::function<std::vector<std::string>()> activeSessions;
        std::function<void(const std::string &session, std::string text)> deliver; ///< A notice, at most one record.
        std::function<void(const std::string &event, const msix::server::Json &fields)> log;
        std::function<std::int64_t()> now; ///< Unix seconds (tests may inject); default the system clock.
    };

    /// Registers the native functions (before resources start) and migrates the store's table.
    static std::unique_ptr<ResourceApi> install(msix::script::ResourceManager &resources, msix::data::Database &db, Config config,
                                                Host host);

    /// The player behind a UI call; the identity always comes from the connection.
    struct Caller {
        std::string session, accountId, characterId;
        std::string characterName; ///< Empty without an active character.
        std::string displayName;   ///< The account's display name.
    };
    /// A UI call for a method no built-in method serves: the BRIDGE reply text, or nullopt when no
    /// resource serves `method` either. `ui` is the page's UI id as the client reported it (advisory).
    std::optional<std::string> call(const std::string &method, const msix::server::Json &params, std::int64_t id, const Caller &caller,
                                    const std::string &ui);

    /// Whether this build can serve a UI method from an export (MSix scripting 0.2.1 or later). Every
    /// build serves methods from commands (register_method{command = ...} and msix.ui.call()).
    static bool exportMethods();
    /// True for the names of the server's own methods and events (never usable by resources).
    static bool reserved(const std::string &name);
    /// Whether a resource may use `name` for a method or an event.
    bool mayUse(const std::string &resource, const std::string &name) const;

    struct Impl;
    ~ResourceApi();

private:
    explicit ResourceApi(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace sixm
