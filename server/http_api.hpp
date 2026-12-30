// Outbound HTTP for Lua resources (docs/HTTP_API.md, docs/http-api.json):
//   msix.http.request{url, method, headers, body | json, timeout_ms, max_redirects} -> request id
//   msix.http.result(id) -> the response once it has arrived (nil before), collected once
//   msix.http.poll()     -> every response of this resource that has arrived, collected
//   msix.http.cancel(id) -> true when the request was still pending
//   msix.http.allowed(url) -> whether the operator's allow-list covers the URL
// The host event "http.response" {id, resource} says a response has arrived; only the resource that
// made the request can collect it. Requests run on worker threads; responses are handed to Lua on
// the server tick (deliver()), so a slow backend never holds the tick up.
//
// Permission http.request (resource.toml, granted in gameplay.toml [grants]). Nothing is reachable
// until the operator lists it in gameplay.toml [http] allow (all resources) or
// [http.resources."<id>"] allow (one resource). An official realm refuses every request unless
// [http] allow_on_official_realm = true.
#pragma once

#include "server/http_client.hpp"
#include "server/http_policy.hpp"

#include <msix/scripting/scripting.hpp>
#include <msix/server/json.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace sixm {

class HttpApi {
  public:
    /// Per resource: extra allow entries and headers the server adds to every request (secrets the
    /// script never sees; a resource cannot override them).
    struct ResourceRules {
        std::vector<httpout::AllowEntry> allow;
        std::vector<httpout::Header> headers;
    };
    struct Config {
        std::vector<httpout::AllowEntry> allow; ///< every resource with http.request
        std::map<std::string, ResourceRules> resources;
        bool allowOnOfficialRealm = false;
        int maxInFlight = 4;                       ///< per resource
        double requestsPerSecond = 10, requestBurst = 20; ///< per resource
        unsigned timeoutMs = 10000, maxTimeoutMs = 30000;
        std::size_t maxRequestBytes = 256 * 1024;
        std::size_t maxResponseBytes = 512 * 1024;
        int maxRedirects = 3;
        unsigned workers = 4;
        std::string caFile; ///< extra trusted CA certificates (PEM), absolute
    };
    /// Reads gameplay.toml [http]; relative paths are taken from `baseDir`. Throws
    /// std::runtime_error with the key at fault.
    static Config parseConfig(const msix::script::Value &section, const std::filesystem::path &baseDir);

    struct Host {
        std::function<void(const std::string &event, const msix::server::Json &fields)> log;
        bool officialRealm = false; ///< gameplay.toml [online] realm = "official"
    };

    /// Registers msix.http.* (before resources start). Throws std::runtime_error.
    static std::unique_ptr<HttpApi> install(msix::script::ResourceManager &resources, Config config, Host host);

    /// On the tick thread: hands finished requests to their resources ("http.response" events).
    void deliver();
    /// Cancels every pending request and stops the worker threads (also done by the destructor).
    void shutdown();

    struct Stats {
        std::uint64_t started = 0, succeeded = 0, failed = 0, refused = 0, dropped = 0;
        std::size_t pending = 0;
    };
    Stats stats() const;

    struct Impl;
    ~HttpApi();

  private:
    explicit HttpApi(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace sixm
