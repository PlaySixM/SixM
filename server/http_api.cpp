#include "server/http_api.hpp"
#include "shared/tls.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <utility>

namespace sixm {

namespace scr = msix::script;
namespace srv = msix::server;
namespace fs = std::filesystem;
using scr::ErrorCode;
using scr::Value;
using namespace httpout;

namespace {

using Clock = std::chrono::steady_clock;

constexpr const char *kEvent = "http.response";
constexpr std::size_t kMaxHeaders = 32, kMaxHeaderBytes = 16 * 1024;
constexpr std::size_t kMaxPending = 1024;           ///< all resources together
constexpr std::size_t kMaxFinishedPerResource = 256; ///< responses waiting to be collected
constexpr auto kFinishedLife = std::chrono::seconds(60);
constexpr std::size_t kJsonBodyLimit = 256 * 1024; ///< larger bodies arrive as text only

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

scr::Status invalid(std::string m) { return {ErrorCode::InvalidArgument, std::move(m)}; }
scr::Status denied(std::string m) { return {ErrorCode::PermissionDenied, std::move(m)}; }
scr::Status limited(std::string m) { return {ErrorCode::LimitExceeded, std::move(m)}; }

[[noreturn]] void bad(const std::string &what) { throw std::runtime_error("gameplay.toml [http]: " + what); }

void onlyKeys(const Value &table, std::initializer_list<const char *> keys, const std::string &where) {
    for (const auto &e : table.as_map())
        if (std::none_of(keys.begin(), keys.end(), [&](const char *k) { return e.key == k; }))
            bad(where + ": unknown key '" + e.key + "'");
}

std::vector<AllowEntry> allowList(const Value *list, const std::string &where) {
    std::vector<AllowEntry> out;
    if (!list || list->is_nil())
        return out;
    if (!list->is_array())
        bad(where + " allow must be a list of URLs or {url = ..., private = true} tables");
    for (const auto &x : list->as_array()) {
        std::string url;
        bool priv = false;
        if (x.is_string())
            url = x.as_string();
        else if (x.is_map()) {
            onlyKeys(x, {"url", "private"}, where + " allow entry");
            const Value *u = x.find("url"), *p = x.find("private");
            if (!u || !u->is_string())
                bad(where + " allow entry: url is required");
            if (p && !p->is_bool())
                bad(where + " allow entry: private must be true or false");
            url = u->as_string();
            priv = p && p->as_bool();
        } else
            bad(where + " allow entries are URLs or {url = ..., private = true} tables");
        std::string why;
        auto e = parseAllowEntry(url, priv, &why);
        if (!e)
            bad(where + " allow: '" + url.substr(0, 120) + "': " + why);
        out.push_back(std::move(*e));
    }
    return out;
}

std::string trimmed(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t'))
        s.pop_back();
    s.erase(0, s.find_first_not_of(" \t"));
    return s;
}

std::string environment(const std::string &name) {
#if defined(_WIN32)
    char *v = nullptr;
    std::size_t n = 0;
    if (_dupenv_s(&v, &n, name.c_str()) != 0 || !v)
        return {};
    std::string out(v);
    std::free(v);
    return out;
#else
    const char *v = std::getenv(name.c_str());
    return v ? std::string(v) : std::string();
#endif
}

std::vector<Header> injectedHeaders(const Value *table, const std::string &where, const fs::path &baseDir) {
    std::vector<Header> out;
    if (!table || table->is_nil())
        return out;
    if (!table->is_map())
        bad(where + " headers must be a table of name = value");
    for (const auto &e : table->as_map()) {
        if (!validHeaderName(e.key) || forbiddenHeader(e.key))
            bad(where + " headers: '" + e.key.substr(0, 64) + "' cannot be set");
        std::string value;
        if (e.value.is_string())
            value = e.value.as_string();
        else if (e.value.is_map()) {
            // { env = "NAME" } or { file = "path" }: the secret stays out of gameplay.toml.
            onlyKeys(e.value, {"env", "file"}, where + " headers." + e.key);
            const Value *env = e.value.find("env"), *file = e.value.find("file");
            if ((env != nullptr) == (file != nullptr) || (env && !env->is_string()) || (file && !file->is_string()))
                bad(where + " headers." + e.key + ": give exactly one of env = \"NAME\" or file = \"path\"");
            if (env) {
                value = environment(env->as_string());
                if (value.empty())
                    bad(where + " headers." + e.key + ": the environment variable " + env->as_string() + " is not set");
            } else {
                fs::path p = file->as_string();
                if (p.is_relative())
                    p = baseDir / p;
                std::ifstream in(p, std::ios::binary);
                if (!in)
                    bad(where + " headers." + e.key + ": cannot read " + p.string());
                value = trimmed(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
                if (value.empty())
                    bad(where + " headers." + e.key + ": " + p.string() + " is empty");
            }
        } else
            bad(where + " headers." + e.key + " must be a string, {env = \"NAME\"} or {file = \"path\"}");
        if (!validHeaderValue(value))
            bad(where + " headers." + e.key + ": the value is over 4096 bytes or contains a line break");
        out.push_back({e.key, std::move(value)});
    }
    return out;
}

std::int64_t intKey(const Value &s, const char *key, std::int64_t def, std::int64_t lo, std::int64_t hi) {
    const Value *v = s.find(key);
    if (!v || v->is_nil())
        return def;
    if (!v->is_int() || v->as_int() < lo || v->as_int() > hi)
        bad(std::string(key) + " must be a whole number from " + std::to_string(lo) + " to " + std::to_string(hi));
    return v->as_int();
}
std::string number(double v) {
    std::ostringstream out;
    out << v;
    return out.str();
}
double numKey(const Value &s, const char *key, double def, double lo, double hi) {
    const Value *v = s.find(key);
    if (!v || v->is_nil())
        return def;
    if (!v->is_number() || v->as_number() < lo || v->as_number() > hi)
        bad(std::string(key) + " must be a number from " + number(lo) + " to " + number(hi));
    return v->as_number();
}

} // namespace

// ---- configuration ----------------------------------------------------------------------------------

HttpApi::Config HttpApi::parseConfig(const Value &section, const fs::path &baseDir) {
    Config c;
    if (section.is_nil())
        return c;
    if (!section.is_map())
        bad("must be a table");
    onlyKeys(section, {"allow", "resources", "allow_on_official_realm", "max_in_flight", "requests_per_second", "request_burst", "timeout_ms",
                       "max_timeout_ms", "max_request_bytes", "max_response_bytes", "max_redirects", "workers", "ca_file"},
             "[http]");
    c.allow = allowList(section.find("allow"), "");
    if (const Value *o = section.find("allow_on_official_realm"); o && !o->is_nil()) {
        if (!o->is_bool())
            bad("allow_on_official_realm must be true or false");
        c.allowOnOfficialRealm = o->as_bool();
    }
    c.maxInFlight = static_cast<int>(intKey(section, "max_in_flight", 4, 1, 64));
    c.requestsPerSecond = numKey(section, "requests_per_second", 10, 0.01, 1000);
    c.requestBurst = numKey(section, "request_burst", 20, 1, 10000);
    c.maxTimeoutMs = static_cast<unsigned>(intKey(section, "max_timeout_ms", 30000, 1000, 120000));
    c.timeoutMs = static_cast<unsigned>(intKey(section, "timeout_ms", 10000, 100, 120000));
    if (c.timeoutMs > c.maxTimeoutMs)
        bad("timeout_ms must not be above max_timeout_ms");
    c.maxRequestBytes = static_cast<std::size_t>(intKey(section, "max_request_bytes", 256 * 1024, 0, 768 * 1024));
    c.maxResponseBytes = static_cast<std::size_t>(intKey(section, "max_response_bytes", 512 * 1024, 1024, 768 * 1024));
    c.maxRedirects = static_cast<int>(intKey(section, "max_redirects", 3, 0, 5));
    c.workers = static_cast<unsigned>(intKey(section, "workers", 4, 1, 32));
    if (const Value *ca = section.find("ca_file"); ca && !ca->is_nil()) {
        if (!ca->is_string())
            bad("ca_file must be a path");
        if (!ca->as_string().empty()) {
            fs::path p = ca->as_string();
            c.caFile = (p.is_relative() ? baseDir / p : p).string();
        }
    }
    if (const Value *rs = section.find("resources"); rs && !rs->is_nil()) {
        if (!rs->is_map())
            bad("[http.resources] must be a table of [http.resources.\"<resource id>\"] sections");
        for (const auto &e : rs->as_map()) {
            const std::string where = "[http.resources.\"" + e.key + "\"]";
            if (!scr::valid_resource_id(e.key))
                bad(where + ": '" + e.key + "' is not a resource id");
            if (!e.value.is_map())
                bad(where + " must be a table");
            onlyKeys(e.value, {"allow", "headers"}, where);
            ResourceRules r;
            r.allow = allowList(e.value.find("allow"), where);
            r.headers = injectedHeaders(e.value.find("headers"), where, baseDir);
            c.resources[e.key] = std::move(r);
        }
    }
    return c;
}

// ---- implementation ---------------------------------------------------------------------------------

struct HttpApi::Impl {
    scr::ResourceManager &resources;
    Config cfg;
    Host host;
    std::shared_ptr<tls::Context> trust;

    /// One request, shared between the tick thread and the worker that runs it.
    struct Job {
        std::int64_t id = 0;
        std::string resource;
        std::uint32_t starts = 0; ///< the resource's start count: a restarted resource gets nothing
        Request request;
        std::vector<AllowEntry> allow; ///< what this resource may reach (the first URL and redirects)
        std::shared_ptr<Cancel> cancel = std::make_shared<Cancel>();
        Response response;
        std::int64_t ms = 0;
    };
    /// Worker state; shared so a worker never outlives what it touches.
    struct Shared {
        std::mutex m;
        std::condition_variable cv;
        std::deque<std::shared_ptr<Job>> queue;
        std::vector<std::shared_ptr<Job>> done;
        bool stop = false;
    };
    std::shared_ptr<Shared> shared = std::make_shared<Shared>();
    std::vector<std::thread> workers;

    struct Finished {
        Value response;
        Clock::time_point at;
    };
    struct PerResource {
        int inFlight = 0;
        double tokens = 0;
        Clock::time_point last{};
        std::map<std::int64_t, Finished> finished;
        double logTokens = 10;
        Clock::time_point logLast{};
        std::uint64_t logsSuppressed = 0;
    };
    std::map<std::string, PerResource> perResource;
    std::map<std::int64_t, std::shared_ptr<Job>> pending; ///< id -> job (tick thread only)
    std::int64_t nextId = 0;
    Stats counters;
    Clock::time_point lastSweep{};
    bool stopping = false;

    // -- helpers ------------------------------------------------------------------------------------------

    void log(const std::string &event, srv::Json fields) {
        if (host.log)
            host.log(event, fields);
    }
    /// Failure lines: at most 1 per second and resource (bursts of 10); the rest are counted.
    void logFailure(const std::string &resource, srv::Json fields) {
        PerResource &r = perResource[resource];
        const auto t = Clock::now();
        if (r.logLast != Clock::time_point{})
            r.logTokens = std::min(10.0, r.logTokens + std::chrono::duration<double>(t - r.logLast).count());
        r.logLast = t;
        if (r.logTokens < 1) {
            ++r.logsSuppressed;
            return;
        }
        r.logTokens -= 1;
        if (r.logsSuppressed) {
            fields.set("suppressed", srv::Json(static_cast<std::int64_t>(r.logsSuppressed)));
            r.logsSuppressed = 0;
        }
        log("http_request_failed", std::move(fields));
    }
    std::vector<AllowEntry> allowFor(const std::string &resource) const {
        std::vector<AllowEntry> out = cfg.allow;
        if (auto it = cfg.resources.find(resource); it != cfg.resources.end())
            out.insert(out.end(), it->second.allow.begin(), it->second.allow.end());
        return out;
    }
    std::optional<std::uint32_t> startsOf(const std::string &resource) const {
        auto r = resources.resource(resource);
        if (!r || r.value().state != scr::ResourceState::Started)
            return std::nullopt;
        return r.value().starts;
    }
    bool spend(PerResource &r) {
        const auto t = Clock::now();
        if (r.last == Clock::time_point{})
            r.tokens = cfg.requestBurst;
        else
            r.tokens = std::min(cfg.requestBurst, r.tokens + std::chrono::duration<double>(t - r.last).count() * cfg.requestsPerSecond);
        r.last = t;
        if (r.tokens < 1)
            return false;
        r.tokens -= 1;
        return true;
    }
    void startWorkers() {
        if (!workers.empty())
            return;
        for (unsigned i = 0; i < cfg.workers; ++i)
            workers.emplace_back([sh = shared, tr = trust] {
                for (;;) {
                    std::shared_ptr<Job> job;
                    {
                        std::unique_lock lock(sh->m);
                        sh->cv.wait(lock, [&] { return sh->stop || !sh->queue.empty(); });
                        if (sh->stop)
                            return;
                        job = std::move(sh->queue.front());
                        sh->queue.pop_front();
                    }
                    const auto t0 = Clock::now();
                    const auto allow = job->allow;
                    job->response = fetch(
                        job->request, [&allow](const Url &u) { return findAllowed(allow, u); }, tr ? tr->get() : nullptr, job->cancel.get());
                    job->ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count();
                    std::lock_guard lock(sh->m);
                    sh->done.push_back(std::move(job));
                }
            });
    }

    // -- msix.http.request -------------------------------------------------------------------------------

    scr::Result<Value> request(std::string_view resourceView, const Value::Array &args) {
        const std::string resource(resourceView);
        auto refuse = [&](scr::Status st) -> scr::Result<Value> {
            ++counters.refused;
            return st;
        };
        if (stopping)
            return refuse(scr::Status{ErrorCode::InvalidState, "msix.http.request: the server is stopping"});
        if (host.officialRealm && !cfg.allowOnOfficialRealm)
            return refuse(denied("closed: outbound HTTP is off on an official realm (the operator opens it with gameplay.toml [http] "
                                 "allow_on_official_realm = true)"));
        if (args.empty() || !args[0].is_map())
            return refuse(invalid("msix.http.request{url = \"https://...\", method = \"GET\", headers = {...}, body = \"...\" or json = {...}, "
                                  "timeout_ms = n, max_redirects = n}"));
        const Value &o = args[0];
        for (const auto &e : o.as_map())
            if (e.key != "url" && e.key != "method" && e.key != "headers" && e.key != "body" && e.key != "json" && e.key != "timeout_ms" &&
                e.key != "max_redirects")
                return refuse(invalid("msix.http.request: unknown option '" + e.key.substr(0, 40) + "'"));
        const Value *url = o.find("url");
        if (!url || !url->is_string())
            return refuse(invalid("msix.http.request: url is required"));
        std::string why;
        auto u = parseUrl(url->as_string(), &why);
        if (!u)
            return refuse(invalid("msix.http.request: invalid url: " + why));
        const auto allow = allowFor(resource);
        if (allow.empty())
            return refuse(denied("not_allowed: this server allows no outbound HTTP for " + resource +
                                 " (the operator lists targets in gameplay.toml [http] allow or [http.resources.\"" + resource + "\"] allow)"));
        if (!findAllowed(allow, *u))
            return refuse(denied("not_allowed: " + u->origin() + u->path() + " is not in the operator's allow list for " + resource +
                                 " (gameplay.toml [http] allow)"));
        Request q;
        q.url = *u;
        q.userAgent = "SixM-Server (resource " + resource + ")";
        if (const Value *m = o.find("method"); m && !m->is_nil()) {
            if (!m->is_string())
                return refuse(invalid("msix.http.request: method must be a string"));
            q.method = m->as_string();
            for (char &c : q.method)
                if (c >= 'a' && c <= 'z')
                    c = static_cast<char>(c - 'a' + 'A');
            if (!validMethod(q.method))
                return refuse(invalid("msix.http.request: method is GET, HEAD, POST, PUT, PATCH, DELETE or OPTIONS"));
        }
        std::size_t headerBytes = 0;
        if (const Value *h = o.find("headers"); h && !h->is_nil()) {
            if (!h->is_map())
                return refuse(invalid("msix.http.request: headers must be a table of name = value"));
            if (h->as_map().size() > kMaxHeaders)
                return refuse(invalid("msix.http.request: at most " + std::to_string(kMaxHeaders) + " headers"));
            for (const auto &e : h->as_map()) {
                std::string value;
                if (e.value.is_string())
                    value = e.value.as_string();
                else if (e.value.is_int())
                    value = std::to_string(e.value.as_int());
                else
                    return refuse(invalid("msix.http.request: header '" + e.key.substr(0, 64) + "' must be a string"));
                if (!validHeaderName(e.key))
                    return refuse(invalid("msix.http.request: invalid header name '" + e.key.substr(0, 64) + "'"));
                if (forbiddenHeader(e.key))
                    return refuse(invalid("msix.http.request: the server sets '" + e.key + "' itself"));
                if (!validHeaderValue(value))
                    return refuse(invalid("msix.http.request: header '" + e.key + "' is over 4096 bytes or contains a line break or NUL"));
                headerBytes += e.key.size() + value.size() + 4;
                q.headers.push_back({e.key, std::move(value)});
            }
            if (headerBytes > kMaxHeaderBytes)
                return refuse(invalid("msix.http.request: the headers are over 16 KiB"));
        }
        const Value *body = o.find("body"), *json = o.find("json");
        if (body && json)
            return refuse(invalid("msix.http.request: give body or json, not both"));
        if (body) {
            if (!body->is_string())
                return refuse(invalid("msix.http.request: body must be a string (use json = {...} for a table)"));
            q.body = body->as_string();
            q.hasBody = true;
        } else if (json) {
            if (!json->is_map() && !json->is_array())
                return refuse(invalid("msix.http.request: json must be a table"));
            q.body = toJson(*json).dump();
            q.hasBody = true;
            if (std::none_of(q.headers.begin(), q.headers.end(), [](const Header &h) { return lower(h.name) == "content-type"; }))
                q.headers.push_back({"Content-Type", "application/json"});
        }
        if (q.hasBody && (q.method == "GET" || q.method == "HEAD"))
            return refuse(invalid("msix.http.request: a " + q.method + " request has no body"));
        if (q.body.size() > cfg.maxRequestBytes)
            return refuse(limited("too_large: the request body is " + std::to_string(q.body.size()) + " bytes; at most " +
                                  std::to_string(cfg.maxRequestBytes) + " (gameplay.toml [http] max_request_bytes)"));
        q.timeoutMs = std::min(cfg.timeoutMs, cfg.maxTimeoutMs);
        if (const Value *t = o.find("timeout_ms"); t && !t->is_nil()) {
            if (!t->is_int() || t->as_int() < 100 || t->as_int() > cfg.maxTimeoutMs)
                return refuse(invalid("msix.http.request: timeout_ms is a whole number from 100 to " + std::to_string(cfg.maxTimeoutMs)));
            q.timeoutMs = static_cast<unsigned>(t->as_int());
        }
        q.maxRedirects = cfg.maxRedirects;
        if (const Value *r = o.find("max_redirects"); r && !r->is_nil()) {
            if (!r->is_int() || r->as_int() < 0 || r->as_int() > cfg.maxRedirects)
                return refuse(invalid("msix.http.request: max_redirects is a whole number from 0 to " + std::to_string(cfg.maxRedirects)));
            q.maxRedirects = static_cast<int>(r->as_int());
        }
        q.maxResponseBytes = cfg.maxResponseBytes;
        // The operator's headers for this resource replace the script's of the same name; they are
        // sensitive, so they are dropped if a redirect leaves the origin.
        if (auto it = cfg.resources.find(resource); it != cfg.resources.end())
            for (const auto &h : it->second.headers) {
                const std::string n = lower(h.name);
                std::erase_if(q.headers, [&](const Header &x) { return lower(x.name) == n; });
                q.headers.push_back(h);
                q.sensitive.push_back(n);
            }
        // Limits last: a refused request costs nothing.
        const auto starts = startsOf(resource);
        if (!starts)
            return refuse(scr::Status{ErrorCode::InvalidState, "msix.http.request: the resource is not running"});
        PerResource &pr = perResource[resource];
        if (pr.inFlight >= cfg.maxInFlight)
            return refuse(limited("busy: " + std::to_string(pr.inFlight) + " requests of " + resource +
                                  " are already in flight (gameplay.toml [http] max_in_flight)"));
        if (pending.size() >= kMaxPending)
            return refuse(limited("busy: the server has " + std::to_string(pending.size()) + " outbound requests in flight"));
        if (!spend(pr))
            return refuse(limited("rate_limited: " + resource + " sent too many requests (gameplay.toml [http] requests_per_second)"));
        auto job = std::make_shared<Job>();
        job->id = ++nextId;
        job->resource = resource;
        job->starts = *starts;
        job->request = std::move(q);
        job->allow = allow;
        ++pr.inFlight;
        ++counters.started;
        pending[job->id] = job;
        startWorkers();
        {
            std::lock_guard lock(shared->m);
            shared->queue.push_back(job);
        }
        shared->cv.notify_one();
        return Value(job->id);
    }

    // -- results ------------------------------------------------------------------------------------------

    static Value responseValue(const Job &j) {
        const Response &r = j.response;
        const bool ok = r.code.empty() && r.status >= 200 && r.status <= 299;
        Value::Map headers;
        std::string contentType;
        for (const auto &h : r.headers) {
            if (h.name == "content-type")
                contentType = lower(h.value);
            auto it = std::find_if(headers.begin(), headers.end(), [&](const scr::MapEntry &e) { return e.key == h.name; });
            if (it == headers.end())
                headers.push_back({h.name, Value(h.value)});
            else
                it->value = Value(it->value.as_string() + (h.name == "set-cookie" ? "\n" : ", ") + h.value);
        }
        Value::Map m{{"id", Value(j.id)},
                     {"ok", Value(ok)},
                     {"status", Value(static_cast<std::int64_t>(r.status))},
                     {"headers", Value(std::move(headers))},
                     {"body", Value(r.body)},
                     {"url", Value(r.url)},
                     {"redirects", Value(static_cast<std::int64_t>(r.redirects))},
                     {"duration_ms", Value(j.ms)}};
        if (!r.code.empty()) {
            m.push_back({"code", Value(r.code)});
            m.push_back({"error", Value(r.error)});
        }
        if (r.code.empty() && contentType.find("json") != std::string::npos && !r.body.empty() && r.body.size() <= kJsonBodyLimit) {
            auto parsed = srv::Json::parse(r.body, {kJsonBodyLimit, 32});
            if (parsed && !parsed.value().is_null())
                m.push_back({"json", toValue(parsed.value())});
        }
        return Value(std::move(m));
    }

    void expire(PerResource &r, Clock::time_point now) {
        std::erase_if(r.finished, [&](const auto &kv) { return now - kv.second.at > kFinishedLife; });
        while (r.finished.size() > kMaxFinishedPerResource) {
            r.finished.erase(r.finished.begin());
            ++counters.dropped;
        }
    }

    void deliver() {
        std::vector<std::shared_ptr<Job>> done;
        {
            std::lock_guard lock(shared->m);
            done.swap(shared->done);
        }
        const auto now = Clock::now();
        for (auto &job : done) {
            PerResource &pr = perResource[job->resource];
            pr.inFlight = std::max(0, pr.inFlight - 1);
            const bool wasPending = pending.erase(job->id) > 0;
            const Response &r = job->response;
            if (r.code.empty())
                ++counters.succeeded;
            else {
                ++counters.failed;
                if (r.code != "cancelled")
                    logFailure(job->resource, srv::Json::object({{"resource", srv::Json(job->resource)},
                                                                 {"method", srv::Json(job->request.method)},
                                                                 {"target", srv::Json(job->request.url.origin() + job->request.url.path())},
                                                                 {"code", srv::Json(r.code)},
                                                                 {"error", srv::Json(r.error.substr(0, 300))},
                                                                 {"ms", srv::Json(job->ms)}}));
            }
            const auto starts = startsOf(job->resource);
            if (!wasPending || job->cancel->cancelled() || !starts || *starts != job->starts) {
                ++counters.dropped; // cancelled, or the resource stopped or restarted meanwhile
                continue;
            }
            pr.finished[job->id] = {responseValue(*job), now};
            expire(pr, now);
            resources.emit(kEvent, Value::map({{"id", Value(job->id)}, {"resource", Value(job->resource)}}));
        }
        // Responses nobody collected.
        if (now - lastSweep > std::chrono::seconds(5)) {
            lastSweep = now;
            for (auto &[id, pr] : perResource)
                expire(pr, now);
        }
    }

    scr::Result<Value> result(std::string_view resource, const Value::Array &args) {
        if (args.empty() || !args[0].is_int())
            return invalid("msix.http.result(id): the id msix.http.request returned");
        auto it = perResource.find(std::string(resource));
        if (it == perResource.end())
            return Value();
        auto f = it->second.finished.find(args[0].as_int());
        if (f == it->second.finished.end())
            return Value();
        Value v = std::move(f->second.response);
        it->second.finished.erase(f);
        return v;
    }
    scr::Result<Value> poll(std::string_view resource) {
        Value::Array out;
        auto it = perResource.find(std::string(resource));
        if (it != perResource.end()) {
            for (auto &[id, f] : it->second.finished)
                out.push_back(std::move(f.response));
            it->second.finished.clear();
        }
        return Value(std::move(out));
    }
    scr::Result<Value> cancel(std::string_view resource, const Value::Array &args) {
        if (args.empty() || !args[0].is_int())
            return invalid("msix.http.cancel(id): the id msix.http.request returned");
        const std::int64_t id = args[0].as_int();
        if (auto it = pending.find(id); it != pending.end() && it->second->resource == resource && !it->second->cancel->cancelled()) {
            it->second->cancel->cancel();
            return Value(true);
        }
        if (auto it = perResource.find(std::string(resource)); it != perResource.end() && it->second.finished.erase(id) > 0)
            return Value(true);
        return Value(false);
    }
    scr::Result<Value> allowed(std::string_view resource, const Value::Array &args) {
        if (args.empty() || !args[0].is_string())
            return invalid("msix.http.allowed(url)");
        if (host.officialRealm && !cfg.allowOnOfficialRealm)
            return Value(false);
        auto u = parseUrl(args[0].as_string());
        return Value(u && findAllowed(allowFor(std::string(resource)), *u) != nullptr);
    }

    void shutdown() {
        stopping = true;
        {
            std::lock_guard lock(shared->m);
            shared->stop = true;
            for (auto &j : shared->queue)
                j->cancel->cancel();
            shared->queue.clear();
        }
        for (auto &[id, job] : pending)
            job->cancel->cancel();
        shared->cv.notify_all();
        for (auto &t : workers)
            if (t.joinable())
                t.join();
        workers.clear();
    }
};

HttpApi::HttpApi(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
HttpApi::~HttpApi() {
    if (impl_)
        impl_->shutdown();
}
void HttpApi::deliver() { impl_->deliver(); }
void HttpApi::shutdown() { impl_->shutdown(); }
HttpApi::Stats HttpApi::stats() const {
    Stats s = impl_->counters;
    s.pending = impl_->pending.size();
    return s;
}

std::unique_ptr<HttpApi> HttpApi::install(scr::ResourceManager &resources, Config config, Host host) {
    auto impl = std::make_unique<Impl>(Impl{resources, std::move(config), std::move(host), {}});
    Impl *self = impl.get();
    bool anyHttps = std::any_of(self->cfg.allow.begin(), self->cfg.allow.end(), [](const AllowEntry &e) { return e.url.https(); });
    std::size_t targets = self->cfg.allow.size();
    for (const auto &[id, r] : self->cfg.resources) {
        targets += r.allow.size();
        anyHttps = anyHttps || std::any_of(r.allow.begin(), r.allow.end(), [](const AllowEntry &e) { return e.url.https(); });
    }
    if (anyHttps || !self->cfg.caFile.empty()) {
        try {
            self->trust = makeTrust(self->cfg.caFile);
        } catch (const std::exception &e) {
            throw std::runtime_error(std::string("gameplay.toml [http]: ") + e.what());
        }
    }
    auto reg = [&](const char *name, auto fn, const char *description) {
        auto st = resources.register_function(
            name, "http.request", [self, fn](const scr::NativeCall &call, const Value::Array &args) -> scr::Result<Value> { return fn(*self, call.resource, args); },
            description);
        if (!st)
            throw std::runtime_error(std::string(name) + ": " + st.message());
    };
    reg("http.request", [](Impl &i, std::string_view r, const Value::Array &a) { return i.request(r, a); },
        "Starts an outbound HTTP request to an allowed URL and returns its id; the response arrives as the http.response event: "
        "{url, method, headers, body | json, timeout_ms, max_redirects}");
    reg("http.result", [](Impl &i, std::string_view r, const Value::Array &a) { return i.result(r, a); },
        "Collects the response of a request (nil until it has arrived): {id, ok, status, headers, body, json?, code?, error?, url, redirects, duration_ms}");
    reg("http.poll", [](Impl &i, std::string_view r, const Value::Array &) { return i.poll(r); },
        "Collects every response of this resource that has arrived");
    reg("http.cancel", [](Impl &i, std::string_view r, const Value::Array &a) { return i.cancel(r, a); },
        "Cancels a pending request (its response is never delivered)");
    reg("http.allowed", [](Impl &i, std::string_view r, const Value::Array &a) { return i.allowed(r, a); },
        "Whether the operator's allow list lets this resource reach a URL");
    if (targets > 0 || !self->cfg.resources.empty())
        self->log("http_ready", srv::Json::object({{"targets", srv::Json(static_cast<std::int64_t>(targets))},
                                                   {"resources", srv::Json(static_cast<std::int64_t>(self->cfg.resources.size()))},
                                                   {"closed_official_realm", srv::Json(self->host.officialRealm && !self->cfg.allowOnOfficialRealm)}}));
    return std::unique_ptr<HttpApi>(new HttpApi(std::move(impl)));
}

} // namespace sixm
