// sixm-directory: the central server directory (A009), designed to run behind TLS at
// the directory. Plain HTTP/1.1 with JSON; one thread; in-memory (servers re-register
// after a directory restart because heartbeats to unknown ids get 404).
//
//   sixm-directory --port 30200 [--bind 127.0.0.1] [--token-file F] [--dev-token-file F]
//                  [--expire-s 90] [--run-ms N]
//
// GET    /v1/servers[?region=&mode=]   public listing (private entries only with the dev token)
// GET    /v1/servers/{id}
// POST   /v1/servers                   register (Authorization: Bearer <registration token>)
// POST   /v1/servers/{id}/heartbeat    X-Server-Secret: <secret from registration>
// DELETE /v1/servers/{id}              X-Server-Secret
// GET    /health
#include <msix/server/json.hpp>
#include "shared/platform.hpp"
#include "shared/socket_compat.hpp"
#if defined(_WIN32)
#include <bcrypt.h>
#else
#include <sys/random.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#if defined(_WIN32)
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "bcrypt.lib")
#endif

using msix::server::Json;
using msix::server::JsonArray;
namespace sock = sixm::sock;
namespace platform = sixm::platform;

namespace {

std::atomic_bool stopping{};

std::int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}
std::string randomHex(size_t bytes) {
    std::vector<unsigned char> b(bytes);
#if defined(_WIN32)
    if (BCryptGenRandom(nullptr, b.data(), static_cast<ULONG>(b.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
#else
    if (getrandom(b.data(), b.size(), 0) != static_cast<ssize_t>(b.size()))
#endif
        throw std::runtime_error("no random source");
    static const char *hex = "0123456789abcdef";
    std::string out;
    for (auto c : b) {
        out += hex[c >> 4];
        out += hex[c & 15];
    }
    return out;
}
bool sameSecret(const std::string &a, const std::string &b) {
    if (a.size() != b.size())
        return false;
    unsigned char d = 0;
    for (size_t i = 0; i < a.size(); ++i)
        d |= static_cast<unsigned char>(a[i] ^ b[i]);
    return d == 0;
}
std::string readToken(const std::string &file) {
    std::ifstream in(file, std::ios::binary);
    if (!in)
        throw std::runtime_error("cannot read " + file);
    std::string t((std::istreambuf_iterator<char>(in)), {});
    while (!t.empty() && (t.back() == '\n' || t.back() == '\r' || t.back() == ' '))
        t.pop_back();
    if (t.size() < 16)
        throw std::runtime_error(file + ": a token must be at least 16 characters");
    return t;
}

struct Entry {
    std::string id, secret, host, visibility;
    Json listing;  // name, description, port, region, mode, version, protocol, players, capacity, tags, gameplay
    std::int64_t lastSeen = 0, registeredAt = 0;
};

struct Request {
    std::string method, path, query, body, peer;
    std::map<std::string, std::string> headers;  // lower-case names
};
struct Response {
    int status = 200;
    std::string body;
};

class Directory {
  public:
    std::string registrationToken, devToken;
    std::int64_t expireMs = 90'000;
    std::map<std::string, Entry> servers;

    void expire() {
        const auto t = nowMs();
        for (auto it = servers.begin(); it != servers.end();) {
            if (t - it->second.lastSeen > expireMs) {
                std::cout << "{\"event\":\"expired\",\"id\":\"" << it->first << "\"}\n";
                it = servers.erase(it);
            } else
                ++it;
        }
    }
    Response handle(const Request &r) {
        expire();
        if (r.method == "GET" && r.path == "/health")
            return {200, "{\"ok\":true,\"servers\":" + std::to_string(servers.size()) + "}"};
        const std::string base = "/v1/servers";
        if (r.path == base && r.method == "GET")
            return list(r);
        if (r.path == base && r.method == "POST")
            return registerServer(r);
        if (r.path.rfind(base + "/", 0) == 0) {
            std::string rest = r.path.substr(base.size() + 1);
            const bool heartbeat = rest.size() > 10 && rest.ends_with("/heartbeat");
            if (heartbeat)
                rest.resize(rest.size() - 10);
            auto it = servers.find(rest);
            if (it == servers.end())
                return {404, error("not_found", "no such server")};
            if (r.method == "GET" && !heartbeat) {
                if (it->second.visibility != "public" && !devViewer(r))
                    return {404, error("not_found", "no such server")};
                return {200, view(it->second, devViewer(r)).dump()};
            }
            auto secret = r.headers.find("x-server-secret");
            if (secret == r.headers.end() || !sameSecret(secret->second, it->second.secret))
                return {403, error("forbidden", "wrong server secret")};
            if (r.method == "POST" && heartbeat) {
                auto j = Json::parse(r.body);
                if (j && j.value().is_object()) {
                    Json update = j.value();
                    std::string why;
                    if (!validate(update, why))
                        return {400, error("invalid", why)};
                    it->second.listing = clean(update);
                }
                it->second.lastSeen = nowMs();
                return {200, "{\"ok\":true}"};
            }
            if (r.method == "DELETE" && !heartbeat) {
                std::cout << "{\"event\":\"unregistered\",\"id\":\"" << it->first << "\"}\n";
                servers.erase(it);
                return {204, ""};
            }
        }
        return {404, error("not_found", "unknown endpoint")};
    }

  private:
    static std::string error(const std::string &code, const std::string &message) {
        return Json::object({{"error", Json(code)}, {"message", Json(message)}}).dump();
    }
    bool devViewer(const Request &r) const {
        auto a = r.headers.find("authorization");
        return !devToken.empty() && a != r.headers.end() && sameSecret(a->second, "Bearer " + devToken);
    }
    static bool text(const Json &j, const char *key, size_t max, bool required, std::string &why) {
        const Json *v = j.find(key);
        if (!v) {
            if (required)
                why = std::string(key) + " is required";
            return !required;
        }
        if (!v->is_string() || v->as_string().size() > max) {
            why = std::string(key) + " must be text of at most " + std::to_string(max) + " characters";
            return false;
        }
        return true;
    }
    static bool validate(const Json &j, std::string &why) {
        if (!j.is_object()) {
            why = "body must be an object";
            return false;
        }
        if (!text(j, "name", 64, true, why) || !text(j, "description", 512, false, why) || !text(j, "region", 32, false, why) ||
            !text(j, "mode", 32, false, why) || !text(j, "version", 32, false, why) || !text(j, "protocol", 16, false, why) ||
            !text(j, "host", 253, false, why) || !text(j, "server_id", 64, false, why) || !text(j, "auth", 32, false, why) ||
            !text(j, "issuer", 256, false, why) || !text(j, "tls_pin", 64, false, why) ||
            !text(j, "token_audience", 16, false, why))
            return false;
        // A011: the pin a launcher may trust (over an HTTPS directory) has a fixed shape.
        if (const Json *p = j.find("tls_pin"); p && p->is_string() && !p->as_string().empty() &&
                                                 (p->as_string().rfind("sha256/", 0) != 0 || p->as_string().size() != 51)) {
            why = "tls_pin must be sha256/<44 base64 characters>";
            return false;
        }
        const Json *port = j.find("port");
        if (!port || !port->is_int() || port->as_int() < 1 || port->as_int() > 65535) {
            why = "port must be 1-65535";
            return false;
        }
        for (const char *k : {"players", "capacity"})
            if (const Json *v = j.find(k); v && (!v->is_int() || v->as_int() < 0 || v->as_int() > 100000)) {
                why = std::string(k) + " must be 0-100000";
                return false;
            }
        if (const Json *t = j.find("tags"); t && (!t->is_array() || t->as_array().size() > 8)) {
            why = "tags must be at most 8 strings";
            return false;
        }
        return true;
    }
    /// Only the documented fields are kept.
    static Json clean(const Json &j) {
        Json out = Json::object();
        for (const char *k : {"name", "description", "port", "region", "mode", "version", "protocol", "players", "capacity", "gameplay",
                              "server_id", "auth", "issuer", "tls_pin", "token_audience"})
            if (const Json *v = j.find(k))
                out.set(k, *v);
        JsonArray tags;
        if (const Json *t = j.find("tags"); t && t->is_array())
            for (const auto &x : t->as_array())
                if (x.is_string() && x.as_string().size() <= 32)
                    tags.push_back(x);
        out.set("tags", Json(std::move(tags)));
        return out;
    }
    static Json view(const Entry &e, bool dev) {
        Json out = e.listing;
        out.set("id", Json(e.id));
        out.set("host", Json(e.host));
        out.set("last_seen", Json(e.lastSeen));
        if (dev)
            out.set("visibility", Json(e.visibility));
        return out;
    }
    Response list(const Request &r) {
        const bool dev = devViewer(r);
        auto param = [&](const std::string &k) {
            auto p = r.query.find(k + "=");
            if (p == std::string::npos)
                return std::string();
            auto e = r.query.find('&', p);
            return r.query.substr(p + k.size() + 1, e == std::string::npos ? std::string::npos : e - p - k.size() - 1);
        };
        const std::string region = param("region"), mode = param("mode");
        JsonArray out;
        for (const auto &[id, e] : servers) {
            if (e.visibility != "public" && !dev)
                continue;  // development and synthetic-auth servers stay private
            const Json *rg = e.listing.find("region"), *md = e.listing.find("mode");
            if (!region.empty() && (!rg || rg->as_string() != region))
                continue;
            if (!mode.empty() && (!md || md->as_string() != mode))
                continue;
            out.push_back(view(e, dev));
        }
        return {200, Json::object({{"generated_at", Json(nowMs())}, {"servers", Json(std::move(out))}}).dump()};
    }
    Response registerServer(const Request &r) {
        auto a = r.headers.find("authorization");
        if (registrationToken.empty() || a == r.headers.end() || !sameSecret(a->second, "Bearer " + registrationToken))
            return {401, error("unauthorized", "a registration token is required")};
        if (servers.size() >= 1000)
            return {503, error("full", "the directory is full")};
        auto j = Json::parse(r.body);
        if (!j)
            return {400, error("invalid", "body must be JSON")};
        std::string why;
        if (!validate(j.value(), why))
            return {400, error("invalid", why)};
        Entry e;
        e.id = randomHex(8);
        e.secret = randomHex(24);
        const Json *host = j.value().find("host");
        e.host = host && !host->as_string().empty() ? host->as_string() : r.peer;
        const Json *vis = j.value().find("visibility");
        e.visibility = vis && vis->is_string() && vis->as_string() == "public" ? "public" : "private";
        e.listing = clean(j.value());
        e.lastSeen = e.registeredAt = nowMs();
        std::cout << "{\"event\":\"registered\",\"id\":\"" << e.id << "\",\"host\":\"" << e.host << "\",\"visibility\":\"" << e.visibility
                  << "\"}\n";
        const std::string id = e.id, secret = e.secret;
        servers.emplace(id, std::move(e));
        return {201, Json::object({{"id", Json(id)}, {"secret", Json(secret)}, {"heartbeat_s", Json(30)},
                                   {"expires_s", Json(expireMs / 1000)}}).dump()};
    }
};

const char *reasonPhrase(int s) {
    switch (s) {
    case 200: return "OK";
    case 201: return "Created";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 413: return "Payload Too Large";
    default: return "Service Unavailable";
    }
}

/// Reads one request (headers plus Content-Length body, at most 16 KiB) from a socket.
bool readRequest(SOCKET s, Request &r, int &status) {
    std::string raw;
    char buf[4096];
    size_t headerEnd = std::string::npos, need = 0;
    while (true) {
        int n = static_cast<int>(recv(s, buf, sizeof buf, 0));
        if (n <= 0)
            return false;
        raw.append(buf, static_cast<size_t>(n));
        if (raw.size() > 16384) {
            status = 413;
            return false;
        }
        if (headerEnd == std::string::npos && (headerEnd = raw.find("\r\n\r\n")) != std::string::npos) {
            std::istringstream lines(raw.substr(0, headerEnd));
            std::string line;
            std::getline(lines, line);
            std::istringstream first(line);
            std::string target;
            first >> r.method >> target;
            auto q = target.find('?');
            r.path = target.substr(0, q);
            r.query = q == std::string::npos ? "" : target.substr(q + 1);
            while (std::getline(lines, line)) {
                if (!line.empty() && line.back() == '\r')
                    line.pop_back();
                auto c = line.find(':');
                if (c == std::string::npos)
                    continue;
                std::string k = line.substr(0, c), v = line.substr(c + 1);
                std::transform(k.begin(), k.end(), k.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
                while (!v.empty() && v.front() == ' ')
                    v.erase(v.begin());
                r.headers[k] = v;
            }
            auto cl = r.headers.find("content-length");
            need = cl == r.headers.end() ? 0 : static_cast<size_t>(std::atoll(cl->second.c_str()));
            if (need > 8192) {
                status = 413;
                return false;
            }
        }
        if (headerEnd != std::string::npos && raw.size() >= headerEnd + 4 + need) {
            r.body = raw.substr(headerEnd + 4, need);
            return true;
        }
    }
}

} // namespace

int main(int argc, char **argv) try {
    unsigned port = 30200, runMs = 0;
    std::string bind = "127.0.0.1";
    Directory dir;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string k = argv[i], v = argv[i + 1];
        if (k == "--port")
            port = static_cast<unsigned>(std::stoul(v));
        else if (k == "--bind")
            bind = v;
        else if (k == "--token-file")
            dir.registrationToken = readToken(v);
        else if (k == "--dev-token-file")
            dir.devToken = readToken(v);
        else if (k == "--expire-s")
            dir.expireMs = std::clamp<std::int64_t>(std::stoll(v), 10, 3600) * 1000;
        else if (k == "--run-ms")
            runMs = static_cast<unsigned>(std::stoul(v));
        else
            throw std::runtime_error("unknown option " + k);
    }
    if (dir.registrationToken.empty())
        throw std::runtime_error("--token-file is required (servers register with it)");
    std::cout << std::unitbuf;
    sock::Init init;
    if (!init.ok)
        throw std::runtime_error("sockets unavailable");
    SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sock::prepareListener(listener);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<u_short>(port));
    if (inet_pton(AF_INET, bind.c_str(), &a.sin_addr) != 1)
        throw std::runtime_error("--bind must be an IPv4 address");
    if (::bind(listener, reinterpret_cast<sockaddr *>(&a), sizeof a) != 0 || listen(listener, 64) != 0)
        throw std::runtime_error("cannot listen on " + bind + ":" + std::to_string(port));
    socklen_t len = sizeof a;
    getsockname(listener, reinterpret_cast<sockaddr *>(&a), &len);
    platform::onStop(stopping);
    std::cout << "{\"event\":\"listen\",\"address\":\"" << bind << "\",\"port\":" << ntohs(a.sin_port) << "}\n";
    const auto start = std::chrono::steady_clock::now();
    while (!stopping) {
        if (runMs && std::chrono::steady_clock::now() - start > std::chrono::milliseconds(runMs))
            break;
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(listener, &readable);
        timeval tv{0, 200'000};
        if (select(sock::nfds(listener), &readable, nullptr, nullptr, &tv) <= 0) {
            dir.expire();
            continue;
        }
        sockaddr_in peer{};
        socklen_t plen = sizeof peer;
        SOCKET s = accept(listener, reinterpret_cast<sockaddr *>(&peer), &plen);
        if (s == INVALID_SOCKET)
            continue;
        sock::setTimeouts(s, 2000);
        Request r;
        char ip[64] = {};
        inet_ntop(AF_INET, &peer.sin_addr, ip, sizeof ip);
        r.peer = ip;
        int status = 400;
        Response resp;
        if (readRequest(s, r, status))
            resp = dir.handle(r);
        else
            resp = {status, "{\"error\":\"invalid\",\"message\":\"bad request\"}"};
        std::string out = "HTTP/1.1 " + std::to_string(resp.status) + " " + reasonPhrase(resp.status) +
                          "\r\nContent-Type: application/json\r\nCache-Control: no-store\r\nConnection: close\r\nContent-Length: " +
                          std::to_string(resp.body.size()) + "\r\n\r\n" + resp.body;
        send(s, out.data(), static_cast<int>(out.size()), sock::sendFlags);
#if defined(_WIN32)
        shutdown(s, SD_SEND);
#else
        shutdown(s, SHUT_WR);
#endif
        sock::close(s);
    }
    sock::close(listener);
    std::cout << "{\"event\":\"stopped\"}\n";
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
