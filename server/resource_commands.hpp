// FiveM-style resource console commands that the MSix server manager does not provide:
//
//   resource refresh        rescans resources/ and adds every new resource folder (stopped)
//   resource ensure <id>    starts a stopped resource or restarts a running one; an id that is
//                           not known yet is looked up by a rescan first
//   resource info <id>      state, version, dependencies, permissions (requested, granted, missing
//                           with the [grants] line that fixes it), counts and the last error
//   resource watch on|off   hot reload: a running resource whose files change is restarted (ensure)
//                           once its files stop changing; "status" lists what is watched
//
// Both need the resources.manage permission (the console has it; management API keys need it
// granted). With MSix's own resource list/start/stop/restart they give operators the usual
// develop loop without restarting the server: add a folder, refresh, ensure, edit, ensure.
//
// An official realm refuses to add resources while it runs: its isolation check (declared by
// online.progression) runs at start, so new resources there need a restart.
#pragma once

#include <msix/scripting/resource_manager.hpp>
#include <msix/server/server.hpp>

#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace sixm::resources {

struct CommandOptions {
    bool officialRealm = false;
};

[[nodiscard]] msix::server::Status registerCommands(msix::server::ServerManager &server, msix::script::ResourceManager &resources,
                                                    CommandOptions options = {});

/// Permissions a resource requests that the server did not grant (requested minus effective).
[[nodiscard]] std::vector<std::string> missingPermissions(const msix::script::ResourceInfo &info);
/// One readable line: "<id> requests 'a', 'b' but gameplay.toml [grants] does not grant them: ..."
[[nodiscard]] std::string missingPermissionsText(const msix::script::ResourceInfo &info);

/// Hot reload (resource watch on). Polls the files of every running resource, at most twice a
/// second, and restarts a resource whose files changed once they have been stable for `settle`.
/// A restart that fails (a syntax error, say) is logged with the error, which names file and line,
/// and retried after the next change.
class Watcher {
public:
    using Log = std::function<void(const std::string &resource, bool ok, const std::string &message)>;
    Watcher(msix::script::ResourceManager &resources, CommandOptions options, Log log);
    [[nodiscard]] bool enabled() const { return enabled_; }
    /// Refused (false, with the reason in `why`) on an official realm.
    bool enable(bool on, std::string *why = nullptr);
    /// Call every tick; cheap when nothing is due.
    void poll();
    /// Ids being watched (running, or waiting to be retried).
    [[nodiscard]] std::vector<std::string> watched() const;
    std::chrono::milliseconds interval{500}, settle{300};

private:
    struct Stamp {
        std::uintmax_t bytes = 0;
        // min(), not {}: libstdc++'s file clock counts from 2174, so real times are negative and
        // max({}, t) would stay {} and never see a save (Linux hot reload never fired).
        std::filesystem::file_time_type newest = std::filesystem::file_time_type::min();
        std::size_t files = 0;
        bool operator==(const Stamp &) const = default;
    };
    static Stamp stampOf(const std::filesystem::path &dir);
    void snapshot();
    msix::script::ResourceManager &resources_;
    CommandOptions options_;
    Log log_;
    bool enabled_ = false;
    std::chrono::steady_clock::time_point next_{};
    std::map<std::string, Stamp> stamps_;
    std::map<std::string, std::chrono::steady_clock::time_point> changed_;
    std::set<std::string> retry_;
};

/// resource info and resource watch (the watcher must outlive the server manager's commands).
[[nodiscard]] msix::server::Status registerDevCommands(msix::server::ServerManager &server, msix::script::ResourceManager &resources,
                                                       Watcher &watcher);
[[nodiscard]] msix::server::CommandResult info(msix::script::ResourceManager &resources, const std::string &id);
[[nodiscard]] msix::server::CommandResult watch(Watcher &watcher, const std::string &mode);

// The command bodies, for tests without a server manager.
[[nodiscard]] msix::server::CommandResult refresh(msix::script::ResourceManager &resources, const CommandOptions &options);
[[nodiscard]] msix::server::CommandResult ensure(msix::script::ResourceManager &resources, const std::string &id,
                                                 const CommandOptions &options);

} // namespace sixm::resources
