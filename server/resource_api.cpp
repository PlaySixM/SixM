#include "server/resource_api.hpp"
#include "protocol/codec.hpp"
#include "server/ui_pages.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>

// ResourceManager::call_export arrived in MSix scripting 0.2.1. With an older library (the 0.2.0 of
// the c013 SDK) a UI method is served by one of the resource's commands instead (`command = ...`).
#if MSIX_SCRIPTING_VERSION_MAJOR > 0 || MSIX_SCRIPTING_VERSION_MINOR > 2 || (MSIX_SCRIPTING_VERSION_MINOR == 2 && MSIX_SCRIPTING_VERSION_PATCH >= 1)
#define SIXM_SCRIPTING_CALL_EXPORT 1
#endif

namespace sixm {

bool ResourceApi::exportMethods() {
#ifdef SIXM_SCRIPTING_CALL_EXPORT
    return true;
#else
    return false;
#endif
}

namespace scr = msix::script;
namespace srv = msix::server;
namespace db = msix::data;
using scr::ErrorCode;
using scr::Value;

namespace {

// ---- values --------------------------------------------------------------------------------------
// Script values <-> JSON (the same conversion as server/gameplay.cpp, kept local to this module).
Value toValue(const srv::Json &j) {
    switch (j.kind()) {
    case srv::Json::Kind::Bool: return Value(j.as_bool());
    case srv::Json::Kind::Int: return Value(j.as_int());
    case srv::Json::Kind::Number: return Value(j.as_number());
    case srv::Json::Kind::String: return Value(j.as_string());
    case srv::Json::Kind::Array: {
        Value::Array a;
        for (const auto &x : j.as_array())
            a.push_back(toValue(x));
        return Value(std::move(a));
    }
    case srv::Json::Kind::Object: {
        Value::Map m;
        for (const auto &[k, v] : j.as_object())
            m.push_back(scr::MapEntry{k, toValue(v)});
        return Value(std::move(m));
    }
    default: return Value();
    }
}
srv::Json toJson(const Value &v) {
    if (v.is_bool())
        return srv::Json(v.as_bool());
    if (v.is_int())
        return srv::Json(v.as_int());
    if (v.is_number())
        return srv::Json(v.as_number());
    if (v.is_string())
        return srv::Json(v.as_string());
    if (v.is_array()) {
        srv::JsonArray a;
        for (const auto &x : v.as_array())
            a.push_back(toJson(x));
        return srv::Json(std::move(a));
    }
    if (v.is_map()) {
        srv::JsonObject o;
        for (const auto &e : v.as_map())
            o.emplace_back(e.key, toJson(e.value));
        return srv::Json(std::move(o));
    }
    return srv::Json();
}

scr::Status invalid(std::string message) { return {ErrorCode::InvalidArgument, std::move(message)}; }
scr::Status denied(std::string message) { return {ErrorCode::PermissionDenied, std::move(message)}; }

const Value *opt(const Value::Array &args, std::size_t i, std::string_view key) {
    if (i >= args.size() || !args[i].is_map())
        return nullptr;
    const Value *v = args[i].find(key);
    return v && !v->is_nil() ? v : nullptr;
}

// ---- names ---------------------------------------------------------------------------------------
// A method or event name: 2-8 dot-separated segments of [a-z0-9_-], at most 64 bytes.
bool validName(const std::string &n) {
    if (n.empty() || n.size() > 64 || n.front() == '.' || n.back() == '.')
        return false;
    int dots = 0;
    char prev = 0;
    for (char c : n) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
        if (!ok || (c == '.' && prev == '.'))
            return false;
        dots += c == '.';
        prev = c;
    }
    return dots >= 1 && dots <= 7;
}
// A grant: an exact valid name, or "<valid prefix>.*".
bool validPattern(const std::string &p) {
    if (p.size() > 2 && p.ends_with(".*")) {
        const std::string prefix = p.substr(0, p.size() - 2);
        return validName(prefix + ".x");
    }
    return validName(p);
}
bool matches(const std::string &pattern, const std::string &name) {
    if (pattern.ends_with(".*"))
        return name.size() > pattern.size() - 1 && name.compare(0, pattern.size() - 1, pattern, 0, pattern.size() - 1) == 0;
    return pattern == name;
}
// Error codes a handler may return: [a-z0-9_]{1,64}.
bool validCode(const std::string &c) {
    return !c.empty() && c.size() <= 64 &&
           std::all_of(c.begin(), c.end(), [](char x) { return (x >= 'a' && x <= 'z') || (x >= '0' && x <= '9') || x == '_'; });
}
// Store keys: 1-128 bytes, no control characters.
bool validKey(const std::string &k) {
    return !k.empty() && k.size() <= 128 && std::none_of(k.begin(), k.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7F; });
}

constexpr const char *kErrorKey = "msix.ui.error";

// JSON the pages and the store can read back: at most 64 levels deep. (Writing JSON already
// replaces bytes that are not UTF-8 with U+FFFD, so the text itself is always valid.)
bool readable(const std::string &json) { return srv::Json::parse(json, {256 * 1024, 64}).ok(); }

// Lua strings may hold any bytes. The store refuses strings that are not UTF-8 rather than store
// them changed: what msix.store.get returns is exactly what was set.
bool utf8(const std::string &s) {
    for (std::size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        std::size_t n = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 0;
        if (n == 0 || i + n > s.size() || (n == 2 && c < 0xC2))
            return false;
        for (std::size_t k = 1; k < n; ++k)
            if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80)
                return false;
        if (n == 3) {
            const auto c1 = static_cast<unsigned char>(s[i + 1]);
            if ((c == 0xE0 && c1 < 0xA0) || (c == 0xED && c1 >= 0xA0)) // overlong, surrogates
                return false;
        }
        if (n == 4) {
            const auto c1 = static_cast<unsigned char>(s[i + 1]);
            if (c > 0xF4 || (c == 0xF0 && c1 < 0x90) || (c == 0xF4 && c1 >= 0x90)) // overlong, past U+10FFFF
                return false;
        }
        i += n;
    }
    return true;
}
bool utf8(const Value &v) {
    if (v.is_string())
        return utf8(v.as_string());
    if (v.is_array())
        return std::all_of(v.as_array().begin(), v.as_array().end(), [](const Value &x) { return utf8(x); });
    if (v.is_map())
        return std::all_of(v.as_map().begin(), v.as_map().end(), [](const scr::MapEntry &e) { return utf8(e.key) && utf8(e.value); });
    return true;
}

std::string errorText(std::int64_t id, const std::string &code, const std::string &message) {
    return srv::Json::object({{"t", srv::Json("reply")},
                              {"id", srv::Json(id)},
                              {"ok", srv::Json(false)},
                              {"code", srv::Json(code)},
                              {"message", srv::Json(ui::clip(message, 200))}})
        .dump();
}

} // namespace

// ---- configuration -----------------------------------------------------------------------------------

ResourceApi::Config ResourceApi::parseConfig(const Value &section) {
    Config c;
    if (section.is_nil())
        return c;
    if (!section.is_map())
        throw std::runtime_error("[resource_api] must be a table");
    auto lists = [](const Value &table, const char *what, bool patterns) {
        std::map<std::string, std::vector<std::string>> out;
        if (table.is_nil())
            return out;
        if (!table.is_map())
            throw std::runtime_error(std::string("[resource_api.") + what + "] must be a table of string lists");
        for (const auto &e : table.as_map()) {
            if (!e.value.is_array())
                throw std::runtime_error(std::string("[resource_api.") + what + "] " + e.key + " must be a list of strings");
            for (const auto &x : e.value.as_array()) {
                const std::string s = x.is_string() ? x.as_string() : std::string{};
                const bool ok = patterns ? validPattern(s) : (!s.empty() && s.size() <= 64 && validName(s + ".x"));
                if (!ok)
                    throw std::runtime_error(std::string("[resource_api.") + what + "] " + e.key + ": invalid entry '" + s + "'");
                if (patterns && reserved(s.ends_with(".*") ? s.substr(0, s.size() - 1) + "x" : s))
                    throw std::runtime_error(std::string("[resource_api.") + what + "] " + e.key + ": '" + s +
                                             "' is reserved for the server's own methods and events");
                out[e.key].push_back(s);
            }
        }
        return out;
    };
    const Value *ns = section.find("namespaces");
    const Value *uiT = section.find("ui");
    c.namespaces = lists(ns ? *ns : Value(), "namespaces", true);
    c.uiTargets = lists(uiT ? *uiT : Value(), "ui", false);
    if (const Value *v = section.find("events_per_second"); v && !v->is_nil()) {
        if (!v->is_number() || v->as_number() <= 0 || v->as_number() > 1000)
            throw std::runtime_error("[resource_api] events_per_second must be a number above 0, at most 1000");
        c.eventsPerSecond = v->as_number();
    }
    if (const Value *v = section.find("event_burst"); v && !v->is_nil()) {
        if (!v->is_number() || v->as_number() < 1 || v->as_number() > 10000)
            throw std::runtime_error("[resource_api] event_burst must be a number from 1 to 10000");
        c.eventBurst = v->as_number();
    }
    if (const Value *v = section.find("store_max_keys"); v && !v->is_nil()) {
        if (!v->is_int() || v->as_int() < 1 || v->as_int() > 10'000'000)
            throw std::runtime_error("[resource_api] store_max_keys must be a whole number from 1 to 10000000");
        c.storeMaxKeys = v->as_int();
    }
    return c;
}

bool ResourceApi::reserved(const std::string &name) {
    // The server's own UI methods and events (server/gameplay.cpp, server/capabilities.cpp) and
    // names the platform keeps for itself.
    static const char *const prefixes[] = {"characters.", "wallet.", "hud.",   "bank.",     "inventory.", "jobs.",
                                           "gameplay.",   "world.",  "player.", "vehicles.", "session.",   "resource.",
                                           "ui.",         "msix.",   "sixm.",  "server."};
    return std::any_of(std::begin(prefixes), std::end(prefixes), [&](const char *p) { return name.starts_with(p); });
}

// ---- implementation ------------------------------------------------------------------------------------

struct ResourceApi::Impl {
    scr::ResourceManager &resources;
    db::Database &db;
    Config cfg;
    Host host;

    struct Method {
        std::string resource, exportName, commandName; ///< exactly one of exportName and commandName
    };
    std::map<std::string, Method> methods;
    /// The UI calls being served through a command, innermost last (msix.ui.call()).
    std::vector<std::pair<std::string, Value>> serving;

    struct Bucket {
        double tokens = 0;
        std::chrono::steady_clock::time_point last{};
    };
    std::map<std::pair<std::string, std::string>, Bucket> buckets; // (resource, session)
    std::uint64_t writes = 0;

    std::int64_t now() const {
        return host.now ? host.now()
                        : std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    }
    bool running(const std::string &resource) const {
        auto r = resources.resource(resource);
        return r && r.value().state == scr::ResourceState::Started;
    }
    bool mayUse(const std::string &resource, const std::string &name) const {
        if (!validName(name) || ResourceApi::reserved(name))
            return false;
        if (name.size() > resource.size() + 1 && name.compare(0, resource.size(), resource) == 0 && name[resource.size()] == '.')
            return true;
        auto it = cfg.namespaces.find(resource);
        return it != cfg.namespaces.end() && std::any_of(it->second.begin(), it->second.end(), [&](const std::string &p) { return matches(p, name); });
    }
    void log(const std::string &event, srv::Json fields) {
        if (host.log)
            host.log(event, fields);
    }
    /// Takes one event token for (resource, session); false when the player's budget is used up.
    bool spend(const std::string &resource, const std::string &session) {
        Bucket &b = buckets[{resource, session}];
        const auto t = std::chrono::steady_clock::now();
        if (b.last == std::chrono::steady_clock::time_point{})
            b.tokens = cfg.eventBurst;
        else
            b.tokens = std::min(cfg.eventBurst, b.tokens + std::chrono::duration<double>(t - b.last).count() * cfg.eventsPerSecond);
        b.last = t;
        if (b.tokens < 1)
            return false;
        b.tokens -= 1;
        if (buckets.size() > 50000) // players who left: forget full buckets
            std::erase_if(buckets, [&](const auto &kv) { return t - kv.second.last > std::chrono::minutes(5); });
        return true;
    }

    // -- msix.ui.* ---------------------------------------------------------------------------------------

    scr::Result<Value> registerMethod(std::string_view resource, const Value::Array &args) {
        const Value *m = opt(args, 0, "method"), *e = opt(args, 0, "export"), *c = opt(args, 0, "command");
        const bool byExport = e && e->is_string(), byCommand = c && c->is_string();
        if (!m || !m->is_string() || byExport == byCommand)
            return invalid("msix.ui.register_method{method = \"<name>\", command = \"<command name>\"} (or export = \"<export name>\")");
        const std::string name = m->as_string(), ex = byExport ? e->as_string() : std::string{}, cmd = byCommand ? c->as_string() : std::string{},
                          owner(resource);
        if (!validName(name))
            return invalid("invalid method name '" + name + "' (dot-separated [a-z0-9_-] segments, at most 64 bytes)");
        if (byExport && (ex.empty() || ex.size() > 64))
            return invalid("invalid export name '" + ex + "'");
        if (ResourceApi::reserved(name))
            return denied("'" + name + "' is reserved for the server's own methods");
        if (!mayUse(owner, name))
            return denied("'" + name + "' is outside this resource's names (" + owner + ".* or [resource_api.namespaces] in gameplay.toml)");
        if (auto it = methods.find(name); it != methods.end() && it->second.resource != owner && running(it->second.resource))
            return scr::Status{ErrorCode::AlreadyExists, "'" + name + "' is already served by " + it->second.resource};
        if (byExport && !ResourceApi::exportMethods())
            return scr::Status{ErrorCode::InvalidState, "export handlers need MSix scripting 0.2.1 or later; this server has " +
                                                           std::to_string(MSIX_SCRIPTING_VERSION_MAJOR) + "." + std::to_string(MSIX_SCRIPTING_VERSION_MINOR) + "." +
                                                           std::to_string(MSIX_SCRIPTING_VERSION_PATCH) + ": register the method with command = \"<command name>\""};
        if (byCommand && !commandOf(owner, cmd))
            return invalid("'" + cmd + "' is not a command of " + owner + ": call msix.commands.register(\"" + cmd + "\", ...) before msix.ui.register_method");
        methods[name] = {owner, ex, cmd};
        return Value(true);
    }
    scr::Result<Value> unregisterMethod(std::string_view resource, const Value::Array &args) {
        if (args.empty() || !args[0].is_string())
            return invalid("msix.ui.unregister_method(\"<name>\")");
        auto it = methods.find(args[0].as_string());
        if (it == methods.end() || it->second.resource != resource)
            return Value(false);
        methods.erase(it);
        return Value(true);
    }
    /// True when `command` is a command registered by `resource`.
    bool commandOf(const std::string &resource, const std::string &command) const {
        if (command.empty() || command.size() > 32)
            return false;
        const auto all = resources.commands();
        return std::any_of(all.begin(), all.end(), [&](const scr::CommandInfo &i) { return i.name == command && i.resource == resource; });
    }
    /// msix.ui.call(): the UI call this resource is serving through a command right now.
    scr::Result<Value> currentCall(std::string_view resource) const {
        for (auto it = serving.rbegin(); it != serving.rend(); ++it)
            if (it->first == resource)
                return it->second;
        return scr::Status{ErrorCode::InvalidState, "msix.ui.call() works only while a command registered with msix.ui.register_method serves a page"};
    }
    static scr::Result<Value> uiError(const Value::Array &args) {
        if (args.empty() || !args[0].is_string() || !validCode(args[0].as_string()))
            return invalid("msix.ui.error(code, message): code is 1-64 of [a-z0-9_]");
        const std::string message = args.size() > 1 && args[1].is_string() ? ui::clip(args[1].as_string(), 200) : std::string{};
        return Value::map({{kErrorKey, Value::map({{"code", args[0].as_string()}, {"message", message}})}});
    }
    scr::Result<Value> emit(std::string_view resource, const Value::Array &args) {
        if (args.empty() || !args[0].is_map())
            return invalid("msix.ui.emit{name = ..., data = ..., to = <session> | {sessions} | \"all\" or character_id = ..., ui = ...}");
        const std::string owner(resource);
        const Value *n = opt(args, 0, "name"), *data = opt(args, 0, "data"), *to = opt(args, 0, "to"), *character = opt(args, 0, "character_id"),
                    *uiId = opt(args, 0, "ui");
        if (!n || !n->is_string())
            return invalid("msix.ui.emit: name is required");
        const std::string name = n->as_string();
        if (!validName(name))
            return invalid("invalid event name '" + name + "'");
        if (ResourceApi::reserved(name))
            return denied("'" + name + "' is reserved for the server's own events");
        if (!mayUse(owner, name))
            return denied("'" + name + "' is outside this resource's names (" + owner + ".* or [resource_api.namespaces] in gameplay.toml)");
        if (data && !data->is_map() && !data->is_array())
            return invalid("msix.ui.emit: data must be a table");
        std::string stamp;
        if (uiId) {
            if (!uiId->is_string())
                return invalid("msix.ui.emit: ui must be a UI resource id");
            stamp = uiId->as_string();
            auto it = cfg.uiTargets.find(owner);
            const bool granted = stamp == owner || (it != cfg.uiTargets.end() && std::find(it->second.begin(), it->second.end(), stamp) != it->second.end());
            if (!granted)
                return denied("this resource may not address UI '" + stamp + "' ([resource_api.ui] in gameplay.toml)");
        }
        // Recipients.
        std::vector<std::string> targets;
        bool single = false;
        if ((to != nullptr) == (character != nullptr))
            return invalid("msix.ui.emit: give exactly one of to and character_id");
        if (character) {
            if (!character->is_string())
                return invalid("msix.ui.emit: character_id must be a string");
            auto s = host.sessionOfCharacter(character->as_string());
            if (!s || !host.online(*s))
                return scr::Status{ErrorCode::NotFound, "not_online: that character is not playing"};
            targets.push_back(*s);
            single = true;
        } else if (to->is_string() && to->as_string() == "all") {
            targets = host.activeSessions();
        } else if (to->is_string() || to->is_int()) {
            const std::string s = to->is_string() ? to->as_string() : std::to_string(to->as_int());
            if (!host.online(s))
                return scr::Status{ErrorCode::NotFound, "not_online: no active player with session " + s};
            targets.push_back(s);
            single = true;
        } else if (to->is_array()) {
            if (to->as_array().size() > 1000)
                return invalid("msix.ui.emit: at most 1000 sessions per call (use to = \"all\")");
            std::set<std::string> seen;
            for (const auto &x : to->as_array()) {
                const std::string s = x.is_string() ? x.as_string() : x.is_int() ? std::to_string(x.as_int()) : std::string{};
                if (!s.empty() && seen.insert(s).second && host.online(s))
                    targets.push_back(s);
            }
        } else
            return invalid("msix.ui.emit: to is a session, a list of sessions or \"all\"");
        // One record, sent whole.
        srv::Json event = srv::Json::object({{"t", srv::Json("event")},
                                             {"name", srv::Json(name)},
                                             {"data", data ? toJson(*data) : srv::Json::object()},
                                             {"script", srv::Json(false)}});
        if (!stamp.empty())
            event.set("resource", srv::Json(stamp));
        const std::string text = event.dump();
        if (text.size() > maxText)
            return scr::Status{ErrorCode::LimitExceeded, "too_large: the event is " + std::to_string(text.size()) + " bytes; one event is at most " +
                                                             std::to_string(maxText) + " bytes of JSON"};
        if (!readable(text))
            return invalid("msix.ui.emit: data is nested too deeply");
        std::int64_t delivered = 0;
        for (const auto &s : targets) {
            if (!spend(owner, s)) {
                if (single)
                    return scr::Status{ErrorCode::LimitExceeded, "rate_limited: this resource sent this player too many events"};
                continue;
            }
            host.deliver(s, text);
            ++delivered;
        }
        return Value(delivered);
    }

    // -- msix.store.* ------------------------------------------------------------------------------------

    scr::Result<std::string> key(const Value::Array &args) const {
        if (args.empty() || !args[0].is_string() || !validKey(args[0].as_string()))
            return invalid("a store key is a string of 1-128 bytes without control characters");
        return args[0].as_string();
    }
    void purgeSometimes(db::Transaction &tx, std::int64_t t) {
        if (++writes % 256 == 0)
            (void)tx.execute("DELETE FROM sixm_resource_store WHERE expires IS NOT NULL AND expires <= ?", {t});
    }
    scr::Result<Value> get(std::string_view resource, const Value::Array &args) {
        auto k = key(args);
        if (!k)
            return k.error();
        const std::int64_t t = now();
        const std::string r(resource);
        auto row = db.read<std::optional<std::string>>([&](db::Transaction &tx) -> scr::Result<std::optional<std::string>> {
            auto q = tx.query_one("SELECT value FROM sixm_resource_store WHERE resource = ? AND key = ? AND (expires IS NULL OR expires > ?)",
                                  {r, k.value(), t});
            if (!q)
                return q.error();
            if (!q.value())
                return std::optional<std::string>{};
            return std::optional<std::string>{q.value()->text(0)};
        });
        if (!row)
            return row.error();
        if (!row.value())
            return Value();
        auto j = srv::Json::parse(*row.value(), {256 * 1024, 64});
        if (!j)
            return scr::Status{ErrorCode::InvalidState, "stored value is not valid JSON"};
        return toValue(j.value());
    }
    // Options table at args[2] (set) or args[2] (incr): {ttl_s = n, if_absent = bool}.
    scr::Result<std::optional<std::int64_t>> ttl(const Value::Array &args, std::size_t i) const {
        const Value *t = opt(args, i, "ttl_s");
        if (!t)
            return std::optional<std::int64_t>{};
        if (!t->is_int() || t->as_int() < 1 || t->as_int() > 10LL * 365 * 86400)
            return invalid("ttl_s must be a whole number of seconds from 1 to 315360000");
        return std::optional<std::int64_t>{t->as_int()};
    }
    scr::Status room(db::Transaction &tx, const std::string &r, const std::string &k, std::int64_t t) {
        // A new live key must fit the resource's key limit (an existing or expired key is replaced).
        auto live = tx.query_one("SELECT 1 FROM sixm_resource_store WHERE resource = ? AND key = ? AND (expires IS NULL OR expires > ?)", {r, k, t});
        if (!live)
            return live.error();
        if (live.value())
            return {};
        auto n = tx.query_one("SELECT COUNT(*) FROM sixm_resource_store WHERE resource = ? AND (expires IS NULL OR expires > ?)", {r, t});
        if (!n)
            return n.error();
        if (n.value() && n.value()->integer(0) >= cfg.storeMaxKeys)
            return {ErrorCode::LimitExceeded, "store_full: this resource already stores " + std::to_string(cfg.storeMaxKeys) + " keys"};
        return {};
    }
    scr::Result<Value> set(std::string_view resource, const Value::Array &args) {
        auto k = key(args);
        if (!k)
            return k.error();
        if (args.size() < 2 || args[1].is_nil())
            return invalid("msix.store.set(key, value[, {ttl_s = n, if_absent = true}]): value is required (use msix.store.delete to remove)");
        const std::string json = toJson(args[1]).dump();
        if (json.size() > cfg.storeMaxValueBytes)
            return scr::Status{ErrorCode::LimitExceeded, "too_large: the value is " + std::to_string(json.size()) + " bytes of JSON; at most " +
                                                             std::to_string(cfg.storeMaxValueBytes)};
        if (!utf8(args[1]) || !readable(json))
            return invalid("msix.store.set: the value must be valid UTF-8 text and not nested too deeply");
        auto life = ttl(args, 2);
        if (!life)
            return life.error();
        const Value *ia = opt(args, 2, "if_absent");
        const bool ifAbsent = ia && ia->as_bool();
        const std::int64_t t = now();
        const std::string r(resource);
        const db::SqlValue expires = life.value() ? db::SqlValue(t + *life.value()) : db::SqlValue();
        auto done = db.write<bool>([&](db::Transaction &tx) -> scr::Result<bool> {
            purgeSometimes(tx, t);
            if (ifAbsent) {
                auto live = tx.query_one("SELECT 1 FROM sixm_resource_store WHERE resource = ? AND key = ? AND (expires IS NULL OR expires > ?)",
                                         {r, k.value(), t});
                if (!live)
                    return live.error();
                if (live.value())
                    return false;
            }
            if (auto st = room(tx, r, k.value(), t); !st)
                return st;
            auto x = tx.execute("INSERT INTO sixm_resource_store (resource, key, value, expires) VALUES (?, ?, ?, ?) "
                                "ON CONFLICT (resource, key) DO UPDATE SET value = excluded.value, expires = excluded.expires",
                                {r, k.value(), json, expires});
            if (!x)
                return x.error();
            return true;
        });
        if (!done)
            return done.error();
        return Value(done.value());
    }
    // set_many({[key] = value, ...}[, {ttl_s = n}]): up to 100 keys in one transaction, all or none.
    scr::Result<Value> setMany(std::string_view resource, const Value::Array &args) {
        if (args.empty() || !args[0].is_map() || args[0].as_map().empty())
            return invalid("msix.store.set_many({[key] = value, ...}[, {ttl_s = n}]): a table of 1-100 keys");
        const auto &entries = args[0].as_map();
        if (entries.size() > 100)
            return invalid("msix.store.set_many: at most 100 keys per call");
        std::vector<std::pair<std::string, std::string>> rows;
        for (const auto &e : entries) {
            if (!validKey(e.key))
                return invalid("msix.store.set_many: invalid key '" + ui::clip(e.key, 40) + "'");
            if (e.value.is_nil())
                return invalid("msix.store.set_many: '" + e.key + "' has no value");
            std::string json = toJson(e.value).dump();
            if (json.size() > cfg.storeMaxValueBytes)
                return scr::Status{ErrorCode::LimitExceeded, "too_large: the value of '" + e.key + "' is " + std::to_string(json.size()) + " bytes of JSON"};
            if (!utf8(e.value) || !readable(json))
                return invalid("msix.store.set_many: the value of '" + e.key + "' must be valid UTF-8 text and not nested too deeply");
            rows.emplace_back(e.key, std::move(json));
        }
        auto life = ttl(args, 1);
        if (!life)
            return life.error();
        const std::int64_t t = now();
        const std::string r(resource);
        const db::SqlValue expires = life.value() ? db::SqlValue(t + *life.value()) : db::SqlValue();
        auto n = db.write<std::int64_t>([&](db::Transaction &tx) -> scr::Result<std::int64_t> {
            purgeSometimes(tx, t);
            std::int64_t fresh = 0; // keys that are not live yet
            for (const auto &[k, v] : rows) {
                auto live = tx.query_one("SELECT 1 FROM sixm_resource_store WHERE resource = ? AND key = ? AND (expires IS NULL OR expires > ?)", {r, k, t});
                if (!live)
                    return live.error();
                fresh += live.value() ? 0 : 1;
            }
            if (fresh > 0) {
                auto count = tx.query_one("SELECT COUNT(*) FROM sixm_resource_store WHERE resource = ? AND (expires IS NULL OR expires > ?)", {r, t});
                if (!count)
                    return count.error();
                if (count.value() && count.value()->integer(0) + fresh > cfg.storeMaxKeys)
                    return scr::Status{ErrorCode::LimitExceeded, "store_full: these keys would exceed " + std::to_string(cfg.storeMaxKeys) + " keys"};
            }
            for (const auto &[k, v] : rows) {
                auto x = tx.execute("INSERT INTO sixm_resource_store (resource, key, value, expires) VALUES (?, ?, ?, ?) "
                                    "ON CONFLICT (resource, key) DO UPDATE SET value = excluded.value, expires = excluded.expires",
                                    {r, k, v, expires});
                if (!x)
                    return x.error();
            }
            return static_cast<std::int64_t>(rows.size());
        });
        if (!n)
            return n.error();
        return Value(n.value());
    }
    // delete_many({key, ...}): up to 100 keys in one transaction; returns how many live keys went.
    scr::Result<Value> deleteMany(std::string_view resource, const Value::Array &args) {
        if (args.empty() || !args[0].is_array() || args[0].as_array().size() > 100)
            return invalid("msix.store.delete_many({key, ...}): a list of up to 100 keys");
        std::vector<std::string> keys;
        for (const auto &k : args[0].as_array()) {
            if (!k.is_string() || !validKey(k.as_string()))
                return invalid("msix.store.delete_many: every key is a string of 1-128 bytes without control characters");
            keys.push_back(k.as_string());
        }
        const std::int64_t t = now();
        const std::string r(resource);
        auto n = db.write<std::int64_t>([&](db::Transaction &tx) -> scr::Result<std::int64_t> {
            std::int64_t gone = 0;
            for (const auto &k : keys) {
                auto live = tx.query_one("SELECT 1 FROM sixm_resource_store WHERE resource = ? AND key = ? AND (expires IS NULL OR expires > ?)", {r, k, t});
                if (!live)
                    return live.error();
                auto x = tx.execute("DELETE FROM sixm_resource_store WHERE resource = ? AND key = ?", {r, k});
                if (!x)
                    return x.error();
                gone += live.value() ? 1 : 0;
            }
            return gone;
        });
        if (!n)
            return n.error();
        return Value(n.value());
    }
    scr::Result<Value> remove(std::string_view resource, const Value::Array &args) {
        auto k = key(args);
        if (!k)
            return k.error();
        const std::int64_t t = now();
        const std::string r(resource);
        auto n = db.write<std::int64_t>([&](db::Transaction &tx) -> scr::Result<std::int64_t> {
            auto live = tx.query_one("SELECT 1 FROM sixm_resource_store WHERE resource = ? AND key = ? AND (expires IS NULL OR expires > ?)",
                                     {r, k.value(), t});
            if (!live)
                return live.error();
            auto x = tx.execute("DELETE FROM sixm_resource_store WHERE resource = ? AND key = ?", {r, k.value()});
            if (!x)
                return x.error();
            return live.value() ? 1 : 0;
        });
        if (!n)
            return n.error();
        return Value(n.value() == 1);
    }
    scr::Result<Value> incr(std::string_view resource, const Value::Array &args) {
        auto k = key(args);
        if (!k)
            return k.error();
        std::int64_t by = 1;
        if (args.size() > 1 && !args[1].is_nil()) {
            if (!args[1].is_int())
                return invalid("msix.store.incr(key[, by[, {ttl_s = n}]]): by must be a whole number");
            by = args[1].as_int();
        }
        auto life = ttl(args, 2);
        if (!life)
            return life.error();
        const std::int64_t t = now();
        const std::string r(resource);
        auto n = db.write<std::int64_t>([&](db::Transaction &tx) -> scr::Result<std::int64_t> {
            purgeSometimes(tx, t);
            auto q = tx.query_one("SELECT value, expires FROM sixm_resource_store WHERE resource = ? AND key = ? AND (expires IS NULL OR expires > ?)",
                                  {r, k.value(), t});
            if (!q)
                return q.error();
            std::int64_t value = 0;
            db::SqlValue expires = life.value() ? db::SqlValue(t + *life.value()) : db::SqlValue();
            if (q.value()) {
                auto j = srv::Json::parse(q.value()->text(0));
                if (!j || !j.value().is_int())
                    return scr::Status{ErrorCode::InvalidArgument, "msix.store.incr: '" + k.value() + "' does not hold a whole number"};
                value = j.value().as_int();
                expires = (*q.value())[1]; // the key keeps the expiry it was created with
            } else if (auto st = room(tx, r, k.value(), t); !st)
                return st;
            if ((by > 0 && value > INT64_MAX - by) || (by < 0 && value < INT64_MIN - by))
                return scr::Status{ErrorCode::InvalidArgument, "msix.store.incr: the result would overflow"};
            value += by;
            auto x = tx.execute("INSERT INTO sixm_resource_store (resource, key, value, expires) VALUES (?, ?, ?, ?) "
                                "ON CONFLICT (resource, key) DO UPDATE SET value = excluded.value, expires = excluded.expires",
                                {r, k.value(), srv::Json(value).dump(), expires});
            if (!x)
                return x.error();
            return value;
        });
        if (!n)
            return n.error();
        return Value(n.value());
    }
    scr::Result<Value> keys(std::string_view resource, const Value::Array &args) {
        std::string prefix, after;
        std::int64_t limit = 100;
        if (const Value *p = opt(args, 0, "prefix")) {
            if (!p->is_string() || p->as_string().size() > 128)
                return invalid("msix.store.keys: prefix must be a string of at most 128 bytes");
            prefix = p->as_string();
        }
        if (const Value *c = opt(args, 0, "cursor")) {
            if (!c->is_string() || !validKey(c->as_string()))
                return invalid("msix.store.keys: cursor must be a next_cursor value");
            after = c->as_string();
        }
        if (const Value *l = opt(args, 0, "limit")) {
            if (!l->is_int() || l->as_int() < 1 || l->as_int() > 1000)
                return invalid("msix.store.keys: limit must be a whole number from 1 to 1000");
            limit = l->as_int();
        }
        if (!args.empty() && !args[0].is_map() && !args[0].is_nil())
            return invalid("msix.store.keys([{prefix = ..., cursor = ..., limit = ...}])");
        const std::int64_t t = now();
        const std::string r(resource);
        // Keys after `after` in byte order (SQLite's BINARY collation) that start with `prefix`: the
        // range [prefix, upper) where upper is the prefix with its last byte below 0xFF increased
        // (no upper bound when there is none: every key from an all-0xFF prefix on starts with it).
        // A byte range needs no escaping, unlike LIKE, and works for any UTF-8.
        std::string upper = prefix;
        while (!upper.empty() && static_cast<unsigned char>(upper.back()) == 0xFF)
            upper.pop_back();
        if (!upper.empty())
            upper.back() = static_cast<char>(static_cast<unsigned char>(upper.back()) + 1);
        auto rows = db.read<std::vector<std::string>>([&](db::Transaction &tx) -> scr::Result<std::vector<std::string>> {
            const bool fromPrefix = after.empty() || after < prefix;
            std::string sql = "SELECT key FROM sixm_resource_store WHERE resource = ? AND key " + std::string(fromPrefix ? ">=" : ">") + " ?";
            db::Params p{r, fromPrefix ? prefix : after};
            if (!upper.empty()) {
                sql += " AND key < ?";
                p.emplace_back(upper);
            }
            sql += " AND (expires IS NULL OR expires > ?) ORDER BY key LIMIT ?";
            p.insert(p.end(), {db::SqlValue(t), db::SqlValue(limit + 1)});
            auto q = tx.query(sql, p);
            if (!q)
                return q.error();
            std::vector<std::string> out;
            for (const auto &row : q.value())
                out.push_back(row.text(0));
            return out;
        });
        if (!rows)
            return rows.error();
        auto &list = rows.value();
        const bool more = static_cast<std::int64_t>(list.size()) > limit;
        if (more)
            list.resize(static_cast<std::size_t>(limit));
        Value next = more ? Value(list.back()) : Value(); // the last key returned: the next page starts after it
        Value::Array out;
        for (auto &k : list)
            out.emplace_back(std::move(k));
        return Value::map({{"keys", Value(std::move(out))}, {"next_cursor", next}});
    }
};

ResourceApi::ResourceApi(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
ResourceApi::~ResourceApi() = default;

bool ResourceApi::mayUse(const std::string &resource, const std::string &name) const { return impl_->mayUse(resource, name); }

std::unique_ptr<ResourceApi> ResourceApi::install(scr::ResourceManager &resources, db::Database &database, Config config, Host host) {
    if (auto st = database.migrate("sixm.resource_store",
                                   {{1,
                                     "per-resource key-value store",
                                     {"CREATE TABLE sixm_resource_store (resource TEXT NOT NULL, key TEXT NOT NULL, value TEXT NOT NULL, "
                                      "expires INTEGER, PRIMARY KEY (resource, key))",
                                      "CREATE INDEX sixm_resource_store_expires ON sixm_resource_store (expires) WHERE expires IS NOT NULL"}}});
        !st)
        throw std::runtime_error("resource store: " + st.message());
    auto impl = std::make_unique<Impl>(Impl{resources, database, std::move(config), std::move(host), {}, {}, {}, 0});
    Impl *self = impl.get();
    auto reg = [&](const char *name, const char *permission, auto fn, const char *description) {
        auto st = resources.register_function(
            name, permission,
            [self, fn](const scr::NativeCall &call, const Value::Array &args) -> scr::Result<Value> { return fn(*self, call.resource, args); },
            description);
        if (!st)
            throw std::runtime_error(std::string(name) + ": " + st.message());
    };
    reg("ui.register_method", "ui.methods", [](Impl &i, std::string_view r, const Value::Array &a) { return i.registerMethod(r, a); },
        "Serves a UI method from one of this resource's exports: {method = name, export = export name}");
    reg("ui.call", "ui.methods", [](Impl &i, std::string_view r, const Value::Array &) { return i.currentCall(r); },
        "The page call a method command is serving: {method, params, session, account_id, character_id?, name, display_name, ui?}");
    reg("ui.unregister_method", "ui.methods", [](Impl &i, std::string_view r, const Value::Array &a) { return i.unregisterMethod(r, a); },
        "Stops serving a UI method this resource registered");
    reg("ui.error", "", [](Impl &, std::string_view, const Value::Array &a) { return Impl::uiError(a); },
        "The value a UI method handler returns to refuse a call: msix.ui.error(code, message)");
    reg("ui.emit", "ui.events", [](Impl &i, std::string_view r, const Value::Array &a) { return i.emit(r, a); },
        "Sends a UI event to players' pages: {name, data, to = session | {sessions} | \"all\" | character_id = id, ui = UI id}");
    reg("store.get", "store", [](Impl &i, std::string_view r, const Value::Array &a) { return i.get(r, a); }, "Reads a key of this resource's store");
    reg("store.set", "store", [](Impl &i, std::string_view r, const Value::Array &a) { return i.set(r, a); },
        "Writes a key: set(key, value[, {ttl_s = n, if_absent = true}])");
    reg("store.delete", "store", [](Impl &i, std::string_view r, const Value::Array &a) { return i.remove(r, a); }, "Deletes a key");
    reg("store.set_many", "store", [](Impl &i, std::string_view r, const Value::Array &a) { return i.setMany(r, a); },
        "Writes up to 100 keys in one transaction: set_many({[key] = value, ...}[, {ttl_s = n}])");
    reg("store.delete_many", "store", [](Impl &i, std::string_view r, const Value::Array &a) { return i.deleteMany(r, a); },
        "Deletes up to 100 keys in one transaction: delete_many({key, ...})");
    reg("store.incr", "store", [](Impl &i, std::string_view r, const Value::Array &a) { return i.incr(r, a); },
        "Adds to a whole number atomically: incr(key[, by[, {ttl_s = n}]])");
    reg("store.keys", "store", [](Impl &i, std::string_view r, const Value::Array &a) { return i.keys(r, a); },
        "Lists keys in order: keys{prefix = ..., cursor = ..., limit = 1-1000}");
    return std::unique_ptr<ResourceApi>(new ResourceApi(std::move(impl)));
}

std::optional<std::string> ResourceApi::call(const std::string &method, const srv::Json &params, std::int64_t id, const Caller &caller,
                                             const std::string &uiId) {
    Impl &m = *impl_;
    auto it = m.methods.find(method);
    if (it == m.methods.end())
        return std::nullopt;
    const Impl::Method target = it->second;
    if (!m.running(target.resource))
        return errorText(id, "unavailable", "this feature is not available right now");
    Value::Map call{{"method", Value(method)},
                    {"params", toValue(params)},
                    {"session", Value(caller.session)},
                    {"account_id", Value(caller.accountId)},
                    {"name", Value(caller.characterName.empty() ? caller.displayName : caller.characterName)},
                    {"display_name", Value(caller.displayName)}};
    if (!caller.characterId.empty())
        call.push_back({"character_id", Value(caller.characterId)});
    if (!uiId.empty())
        call.push_back({"ui", Value(uiId)});
    scr::Result<Value> r = scr::Status{ErrorCode::NotFound, "no handler"};
    if (!target.commandName.empty()) {
        // The command route: the handler reads the call with msix.ui.call(); its first argument is the session.
        m.serving.emplace_back(target.resource, Value(std::move(call)));
        r = m.resources.execute_command(target.commandName, {caller.session}, scr::CommandInvoker{caller.displayName.empty() ? caller.session : caller.displayName, false});
        m.serving.pop_back();
    } else {
#ifdef SIXM_SCRIPTING_CALL_EXPORT
        r = m.resources.call_export(target.resource, target.exportName, {Value(std::move(call))});
#endif
    }
    if (!r) {
        // The page gets a short, fixed message; the details (script errors, tracebacks) only go to the server log.
        m.log("resource_ui_failed", srv::Json::object({{"method", srv::Json(method)},
                                                        {"resource", srv::Json(target.resource)},
                                                        {"error", srv::Json(ui::clip(r.error().message(), 400))}}));
        if (r.error().code() == ErrorCode::NotFound)
            return errorText(id, "unavailable", "this feature is not available right now");
        return errorText(id, "handler_failed", "the server could not handle this request");
    }
    const Value &v = r.value();
    if (v.is_map())
        if (const Value *e = v.find(kErrorKey); e && e->is_map() && v.as_map().size() == 1) {
            const Value *code = e->find("code"), *message = e->find("message");
            return errorText(id, code && code->is_string() ? code->as_string() : "failed", message && message->is_string() ? message->as_string() : "");
        }
    std::string text = ui::replyText(id, toJson(v));
    if (text.size() > maxText) {
        m.log("resource_ui_too_large", srv::Json::object({{"method", srv::Json(method)}, {"bytes", srv::Json(static_cast<std::int64_t>(text.size()))}}));
        return errorText(id, "too_large", "the reply does not fit one UI message");
    }
    if (!readable(text)) {
        m.log("resource_ui_failed", srv::Json::object({{"method", srv::Json(method)},
                                                        {"resource", srv::Json(target.resource)},
                                                        {"error", srv::Json("the handler returned tables nested too deeply")}}));
        return errorText(id, "handler_failed", "the server could not handle this request");
    }
    return text;
}

} // namespace sixm
