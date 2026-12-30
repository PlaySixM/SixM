#include "server/resource_commands.hpp"

#include <msix/server/access.hpp>

#include <algorithm>
#include <set>

namespace sixm::resources {
namespace scr = msix::script;
namespace srv = msix::server;

namespace {

std::set<std::string> knownIds(const scr::ResourceManager &resources) {
    std::set<std::string> ids;
    for (const auto &r : resources.resources())
        ids.insert(r.id);
    return ids;
}

// Rescans resources/ and returns the ids added, plus the problems found (invalid manifests,
// duplicate ids, folders not named after their id) as text and JSON.
struct Scan {
    std::vector<std::string> added;
    std::string problems;
    srv::Json problemList = srv::Json::array();
};

Scan rescan(scr::ResourceManager &resources) {
    Scan scan;
    const auto before = knownIds(resources);
    for (const auto &id : resources.discover())
        if (!before.contains(id))
            scan.added.push_back(id);
    std::sort(scan.added.begin(), scan.added.end());
    for (const auto &d : resources.diagnostics()) {
        const std::string where = d.resource.empty() ? d.directory.filename().string() : d.resource;
        scan.problems += "problem in " + where + ": " + d.status.message() + "\n";
        scan.problemList.push(srv::Json::object({{"resource", srv::Json(where)}, {"error", srv::Json(d.status.message())}}));
    }
    return scan;
}

srv::CommandResult officialRefusal() {
    return srv::CommandResult::failure(srv::ErrorCode::InvalidState,
                                       "an official realm adds resources only at start (its isolation check runs then): "
                                       "restart the server to add a resource");
}

} // namespace

srv::CommandResult refresh(scr::ResourceManager &resources, const CommandOptions &options) {
    if (options.officialRealm)
        return officialRefusal();
    Scan scan = rescan(resources);
    srv::Json added = srv::Json::array();
    std::string names;
    for (const auto &id : scan.added) {
        added.push(srv::Json(id));
        names += (names.empty() ? "" : ", ") + id;
    }
    std::string text = scan.added.empty() ? "refresh: no new resources" :
                       "refresh: " + std::to_string(scan.added.size()) + " new resource" + (scan.added.size() == 1 ? "" : "s") +
                           " (stopped): " + names + "\nStart with: resource ensure <id>";
    if (!scan.problems.empty())
        text += "\n" + scan.problems;
    while (!text.empty() && text.back() == '\n')
        text.pop_back();
    return srv::CommandResult::success(
        text, srv::Json::object({{"added", added}, {"problems", scan.problemList},
                                 {"resources", srv::Json(static_cast<std::int64_t>(resources.resources().size()))}}));
}

srv::CommandResult ensure(scr::ResourceManager &resources, const std::string &id, const CommandOptions &options) {
    auto info = resources.resource(id);
    bool discovered = false;
    if (!info) {
        if (options.officialRealm)
            return officialRefusal();
        Scan scan = rescan(resources);
        info = resources.resource(id);
        if (!info) {
            std::string message = "unknown resource " + id + ": no resources/" + id + "/resource.toml";
            for (const auto &p : scan.problemList.as_array())
                if (const auto *r = p.find("resource"); r && r->as_string() == id)
                    message = "resource " + id + " cannot be loaded: " + p.find("error")->as_string();
            return srv::CommandResult::failure(srv::ErrorCode::NotFound, message);
        }
        discovered = true;
    }
    const bool running = info.value().state == scr::ResourceState::Started;
    const std::string action = running ? "restarted" : "started";
    if (auto st = running ? resources.restart(id) : resources.start(id); !st) {
        auto after = resources.resource(id);
        std::string reason = after && !after.value().last_error.empty() ? after.value().last_error : st.message();
        return srv::CommandResult::failure(st.code() == scr::ErrorCode::NotFound ? srv::ErrorCode::NotFound : srv::ErrorCode::InvalidState,
                                           "resource " + id + " could not be " + action + ": " + reason);
    }
    return srv::CommandResult::success("resource " + id + ": " + action + (discovered ? " (found by a rescan)" : ""),
                                       srv::Json::object({{"resource", srv::Json(id)}, {"action", srv::Json(action)},
                                                          {"discovered", srv::Json(discovered)}}));
}

srv::Status registerCommands(srv::ServerManager &server, scr::ResourceManager &resources, CommandOptions options) {
    const std::string permission(srv::perm::kResourcesManage);
    if (auto st = server.register_command(
            {"resource refresh", "Resource: rescan resources/ and add new resource folders (stopped)", permission, {}},
            [&resources, options](const srv::Invoker &, const srv::CommandArgs &) { return refresh(resources, options); });
        !st)
        return st;
    return server.register_command(
        {"resource ensure", "Resource: start it, or restart it when running (rescans for a new id)", permission,
         {srv::ArgSpec{"id", srv::ArgType::Word}}},
        [&resources, options](const srv::Invoker &, const srv::CommandArgs &a) { return ensure(resources, a.text("id"), options); });
}

} // namespace sixm::resources

namespace sixm::resources {
namespace scr = msix::script;
namespace srv = msix::server;
namespace fs = std::filesystem;

std::vector<std::string> missingPermissions(const scr::ResourceInfo &info) {
    std::vector<std::string> missing;
    for (const auto &p : info.permissions_requested)
        if (std::find(info.permissions_effective.begin(), info.permissions_effective.end(), p) == info.permissions_effective.end())
            missing.push_back(p);
    return missing;
}

std::string missingPermissionsText(const scr::ResourceInfo &info) {
    const auto missing = missingPermissions(info);
    if (missing.empty())
        return {};
    std::string names, all;
    for (const auto &m : missing)
        names += (names.empty() ? "'" : ", '") + m + "'";
    for (const auto &p : info.permissions_requested)
        all += (all.empty() ? "\"" : ", \"") + p + "\"";
    const char *them = missing.size() == 1 ? "it" : "them";
    return info.id + " requests " + names + " but gameplay.toml [grants] does not grant " + them + "; calls that need " + them +
           " fail with \"<function> requires permission '<name>'\". To grant: [grants] \"" + info.id + "\" = [" + all +
           "], then restart the server";
}

srv::CommandResult info(scr::ResourceManager &resources, const std::string &id) {
    auto r = resources.resource(id);
    if (!r)
        return srv::CommandResult::failure(srv::ErrorCode::NotFound, "unknown resource " + id + " (resource refresh finds new folders)");
    const auto &i = r.value();
    auto list = [](const std::vector<std::string> &v) {
        srv::Json a = srv::Json::array();
        for (const auto &x : v)
            a.push(srv::Json(x));
        return a;
    };
    auto joined = [](const std::vector<std::string> &v) {
        std::string s;
        for (const auto &x : v)
            s += (s.empty() ? "" : ", ") + x;
        return s.empty() ? std::string("none") : s;
    };
    std::vector<std::string> deps;
    srv::Json depJson = srv::Json::array();
    for (const auto &d : i.dependencies) {
        auto dep = resources.resource(d.id);
        const std::string state = dep ? scr::to_string(dep.value().state) : "missing";
        deps.push_back(d.id + " (" + state + ")");
        depJson.push(srv::Json::object({{"id", srv::Json(d.id)}, {"state", srv::Json(state)}}));
    }
    std::vector<std::string> dependents;
    for (const auto &other : resources.resources())
        for (const auto &d : other.dependencies)
            if (d.id == id)
                dependents.push_back(other.id);
    const auto missing = missingPermissions(i);
    std::string text = i.id + " " + i.version.to_string() + ": " + scr::to_string(i.state) + "\n  folder: " + i.directory.string() +
                       "\n  depends on: " + joined(deps) + "\n  used by: " + joined(dependents) +
                       "\n  permissions requested: " + joined(i.permissions_requested) + "\n  permissions granted: " + joined(i.permissions_effective) +
                       "\n  listeners " + std::to_string(i.listeners) + ", timers " + std::to_string(i.timers) + ", commands " +
                       std::to_string(i.commands) + ", exports " + std::to_string(i.exports) + ", memory " +
                       std::to_string(i.memory_bytes / 1024) + " KiB, starts " + std::to_string(i.starts) + ", errors " +
                       std::to_string(i.errors_total);
    if (!missing.empty())
        text += "\n  not granted: " + missingPermissionsText(i);
    if (!i.last_error.empty())
        text += "\n  last error: " + i.last_error;
    return srv::CommandResult::success(
        text, srv::Json::object({{"id", srv::Json(i.id)},
                                 {"version", srv::Json(i.version.to_string())},
                                 {"state", srv::Json(scr::to_string(i.state))},
                                 {"folder", srv::Json(i.directory.string())},
                                 {"dependencies", depJson},
                                 {"dependents", list(dependents)},
                                 {"permissions_requested", list(i.permissions_requested)},
                                 {"permissions_granted", list(i.permissions_effective)},
                                 {"permissions_missing", list(missing)},
                                 {"errors", srv::Json(static_cast<std::int64_t>(i.errors_total))},
                                 {"last_error", srv::Json(i.last_error)}}));
}

Watcher::Watcher(scr::ResourceManager &resources, CommandOptions options, Log log)
    : resources_(resources), options_(options), log_(std::move(log)) {}

Watcher::Stamp Watcher::stampOf(const fs::path &dir) {
    Stamp s;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(dir, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const auto name = it->path().filename().string();
        if (it->is_directory(ec) && (name == ".git" || name == "node_modules")) {
            it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(ec))
            continue;
        s.bytes += it->file_size(ec);
        s.newest = std::max(s.newest, it->last_write_time(ec));
        if (++s.files >= 2000)
            break;
    }
    return s;
}

void Watcher::snapshot() {
    stamps_.clear();
    changed_.clear();
    retry_.clear();
    for (const auto &r : resources_.resources())
        if (r.state == scr::ResourceState::Started)
            stamps_[r.id] = stampOf(r.directory);
}

bool Watcher::enable(bool on, std::string *why) {
    if (on && options_.officialRealm) {
        if (why)
            *why = "an official realm does not reload resources while it runs (its isolation check runs at start)";
        return false;
    }
    enabled_ = on;
    if (on)
        snapshot();
    return true;
}

std::vector<std::string> Watcher::watched() const {
    std::vector<std::string> ids;
    for (const auto &[id, _] : stamps_)
        ids.push_back(id);
    return ids;
}

void Watcher::poll() {
    if (!enabled_)
        return;
    const auto now = std::chrono::steady_clock::now();
    if (now < next_)
        return;
    next_ = now + interval;
    for (const auto &r : resources_.resources()) {
        const bool running = r.state == scr::ResourceState::Started;
        if (!running && !retry_.contains(r.id)) {
            stamps_.erase(r.id);  // stopped by hand: not watched until it runs again
            continue;
        }
        const Stamp s = stampOf(r.directory);
        auto it = stamps_.find(r.id);
        if (it == stamps_.end()) {
            stamps_[r.id] = s;  // started since the last poll
            continue;
        }
        if (!(it->second == s)) {
            it->second = s;
            changed_[r.id] = now;  // still changing: wait until it settles
            continue;
        }
        auto c = changed_.find(r.id);
        if (c == changed_.end() || now - c->second < settle)
            continue;
        changed_.erase(c);
        auto result = ensure(resources_, r.id, options_);
        if (result.ok()) {
            retry_.erase(r.id);
            log_(r.id, true, "reloaded " + r.id + " after a file change");
        } else {
            retry_.insert(r.id);  // fixed on the next save
            log_(r.id, false, result.message);
        }
        if (auto after = resources_.resource(r.id))
            stamps_[r.id] = stampOf(after.value().directory);
    }
}

srv::CommandResult watch(Watcher &watcher, const std::string &mode) {
    if (mode == "on" || mode == "off") {
        std::string why;
        if (!watcher.enable(mode == "on", &why))
            return srv::CommandResult::failure(srv::ErrorCode::InvalidState, why);
    } else if (mode != "status")
        return srv::CommandResult::failure(srv::ErrorCode::InvalidArgument, "resource watch on | off | status");
    srv::Json ids = srv::Json::array();
    std::string names;
    for (const auto &id : watcher.watched()) {
        ids.push(srv::Json(id));
        names += (names.empty() ? "" : ", ") + id;
    }
    const std::string text = watcher.enabled() ? "resource watch: on, " + std::to_string(watcher.watched().size()) +
                                                     " running resources watched" + (names.empty() ? "" : ": " + names) +
                                                     "\nA saved file restarts its resource (dependents restart too)."
                                               : "resource watch: off";
    return srv::CommandResult::success(text, srv::Json::object({{"enabled", srv::Json(watcher.enabled())}, {"watched", ids}}));
}

srv::Status registerDevCommands(srv::ServerManager &server, scr::ResourceManager &resources, Watcher &watcher) {
    if (auto st = server.register_command({"resource info", "Resource: state, dependencies, permissions and last error",
                                           std::string(srv::perm::kResourcesList), {srv::ArgSpec{"id", srv::ArgType::Word}}},
                                          [&resources](const srv::Invoker &, const srv::CommandArgs &a) { return info(resources, a.text("id")); });
        !st)
        return st;
    return server.register_command(
        {"resource watch", "Resource: hot reload on file changes (on, off, status)", std::string(srv::perm::kResourcesManage),
         {srv::ArgSpec{"mode", srv::ArgType::Word, false}}},
        [&watcher](const srv::Invoker &, const srv::CommandArgs &a) {
            const std::string mode = a.text("mode");
            return watch(watcher, mode.empty() ? "status" : mode);
        });
}

} // namespace sixm::resources
