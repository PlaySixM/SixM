// Outbound HTTP for resources (server/http_api.hpp, server/http_client.hpp, server/http_policy.hpp).
//   policy: URLs, allow-list entries, address classes, headers, redirects and gameplay.toml [http]
//   client: fetch() against a local HTTPS (and plain HTTP) server: TLS verification, the SSRF check,
//           redirects, size limits, chunked bodies, timeouts and cancellation
//   lua:    msix.http.* from a Lua resource with a real resource manager: the http.response event
//           delivers status, headers and body; refusals come back as clear errors; limits apply
#include "server/http_api.hpp"
#include "server/http_client.hpp"
#include "server/http_policy.hpp"
#include "shared/socket_compat.hpp"
#include "shared/tls.hpp"

#include <openssl/ssl.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <csignal>
#endif

using namespace sixm;
using namespace sixm::httpout;
namespace scr = msix::script;
namespace fs = std::filesystem;
using scr::Value;

namespace {

int checks = 0;
void check(bool ok, const std::string &what) {
    if (!ok)
        throw std::runtime_error("FAILED: " + what);
    ++checks;
}
bool contains(const std::string &s, const std::string &needle) { return s.find(needle) != std::string::npos; }

struct TempDir {
    fs::path path = fs::temp_directory_path() / ("sixm-http-" + std::to_string(std::random_device{}()) + std::to_string(std::random_device{}()));
    TempDir() { fs::create_directories(path); }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

// ---- a local test server -------------------------------------------------------------------------------

/// Answers on 127.0.0.1 with fixed routes, over TLS (a self-signed certificate for "localhost")
/// or plain HTTP. Every connection has its own thread, so a slow route does not hold up the others.
class TestServer {
  public:
    TestServer(const fs::path &certDir, bool tls) {
        if (tls)
            ctx_ = tls::serverContext({"", "", certDir.string(), "localhost"});
        listener_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = 0;
        if (bind(listener_, reinterpret_cast<sockaddr *>(&a), sizeof a) != 0 || listen(listener_, 64) != 0)
            throw std::runtime_error("test server: cannot listen");
        socklen_t len = sizeof a;
        getsockname(listener_, reinterpret_cast<sockaddr *>(&a), &len);
        port_ = ntohs(a.sin_port);
        thread_ = std::thread([this] { acceptLoop(); });
    }
    ~TestServer() {
        stop_ = true;
        thread_.join();
        std::vector<std::thread> conns;
        {
            std::lock_guard lock(m_);
            conns.swap(conns_);
        }
        for (auto &t : conns)
            t.join();
        sock::close(listener_);
    }
    unsigned port() const { return port_; }
    int hits(const std::string &path) {
        std::lock_guard lock(m_);
        int n = 0;
        for (const auto &p : seen_)
            n += p == path;
        return n;
    }

  private:
    void acceptLoop() {
        while (!stop_) {
            fd_set r;
            FD_ZERO(&r);
            FD_SET(listener_, &r);
            timeval tv{0, 50 * 1000};
            if (select(sock::nfds(listener_), &r, nullptr, nullptr, &tv) <= 0)
                continue;
            SOCKET s = accept(listener_, nullptr, nullptr);
            if (s == INVALID_SOCKET)
                continue;
            std::lock_guard lock(m_);
            conns_.emplace_back([this, s] { serve(s); });
        }
    }
    void serve(SOCKET s) {
        sock::setTimeouts(s, 5000);
        SSL *ssl = nullptr;
        if (ctx_) {
            ssl = SSL_new(ctx_->get());
            SSL_set_fd(ssl, static_cast<int>(s));
            if (SSL_accept(ssl) != 1) {
                SSL_free(ssl);
                sock::close(s);
                return;
            }
        }
        auto readSome = [&](char *buf, int n) { return ssl ? SSL_read(ssl, buf, n) : static_cast<int>(recv(s, buf, n, 0)); };
        auto writeAll = [&](const std::string &d) {
            for (std::size_t sent = 0; sent < d.size();) {
                const int n = ssl ? SSL_write(ssl, d.data() + sent, static_cast<int>(d.size() - sent))
                                  : static_cast<int>(send(s, d.data() + sent, static_cast<int>(d.size() - sent), sock::sendFlags));
                if (n <= 0)
                    return;
                sent += static_cast<std::size_t>(n);
            }
        };
        std::string req;
        char buf[4096];
        while (req.find("\r\n\r\n") == std::string::npos && req.size() < 65536) {
            const int n = readSome(buf, sizeof buf);
            if (n <= 0)
                break;
            req.append(buf, static_cast<std::size_t>(n));
        }
        const auto end = req.find("\r\n\r\n");
        if (end != std::string::npos) {
            std::string head = req.substr(0, end), body = req.substr(end + 4);
            auto header = [&](const std::string &name) {
                std::string lowerHead = lower(head);
                auto p = lowerHead.find("\r\n" + name + ":");
                if (p == std::string::npos)
                    return std::string();
                p += name.size() + 3;
                auto e = head.find("\r\n", p);
                std::string v = head.substr(p, e - p);
                v.erase(0, v.find_first_not_of(' '));
                return v;
            };
            const std::size_t length = header("content-length").empty() ? 0 : std::stoul(header("content-length"));
            while (body.size() < length) {
                const int n = readSome(buf, sizeof buf);
                if (n <= 0)
                    break;
                body.append(buf, static_cast<std::size_t>(n));
            }
            const std::string method = head.substr(0, head.find(' '));
            const std::string target = head.substr(method.size() + 1, head.find(' ', method.size() + 1) - method.size() - 1);
            const std::string path = target.substr(0, target.find('?'));
            {
                std::lock_guard lock(m_);
                seen_.push_back(path);
            }
            auto respond = [&](int status, const std::string &extra, const std::string &content) {
                writeAll("HTTP/1.1 " + std::to_string(status) + " X\r\nContent-Length: " + std::to_string(content.size()) + "\r\n" + extra +
                         "Connection: close\r\n\r\n" + content);
            };
            if (path == "/hello")
                respond(200, "Content-Type: application/json; charset=utf-8\r\n", "{\"msg\":\"hi\",\"n\":1,\"list\":[1,2]}");
            else if (path == "/echo")
                respond(200, "Content-Type: text/plain\r\n",
                        "method=" + method + ";auth=" + header("authorization") + ";x=" + header("x-test") + ";ct=" + header("content-type") +
                            ";ua=" + header("user-agent") + ";body=" + body);
            else if (path == "/chunked")
                writeAll("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n6\r\nhello \r\n5;x=y\r\nworld\r\n0\r\nT: 1\r\n\r\n");
            else if (path == "/big")
                respond(200, "", std::string(4096, 'x'));
            else if (path == "/bigchunked")
                writeAll("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n1000\r\n" + std::string(4096, 'y') + "\r\n0\r\n\r\n");
            else if (path == "/close")
                writeAll("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n\r\nuntil the end");
            else if (path == "/headers")
                respond(200, "Set-Cookie: a=1\r\nSet-Cookie: b=2\r\nX-Multi: one\r\nX-Multi: two\r\n", "h");
            else if (path == "/redirect-in")
                respond(302, "Location: /hello\r\n", "");
            else if (path == "/redirect-rel")
                respond(301, "Location: hello\r\n", "");
            else if (path == "/redirect-out")
                respond(302, "Location: https://example.com/\r\n", "");
            else if (path == "/redirect-down")
                respond(302, "Location: http://localhost:" + std::to_string(port_) + "/hello\r\n", "");
            else if (path == "/redirect-loop")
                respond(307, "Location: /redirect-loop\r\n", "");
            else if (path == "/see-other")
                respond(303, "Location: /echo\r\n", "");
            else if (path == "/slow") {
                for (int i = 0; i < 30 && !stop_; ++i)
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                respond(200, "", "slow");
            } else if (path == "/bad")
                writeAll("SSH-2.0-nope\r\n\r\n");
            else
                respond(404, "", "not found");
        }
        if (ssl) {
            SSL_shutdown(ssl);
            SSL_free(ssl);
        }
        sock::close(s);
    }

    std::shared_ptr<tls::Context> ctx_;
    SOCKET listener_ = INVALID_SOCKET;
    unsigned port_ = 0;
    std::atomic<bool> stop_{false};
    std::thread thread_;
    std::mutex m_;
    std::vector<std::thread> conns_;
    std::vector<std::string> seen_;
};

// ---- policy ------------------------------------------------------------------------------------------------

void policy() {
    std::string why;
    auto u = parseUrl("HTTPS://API.Example.com/v1/items?id=7&x=%20", &why);
    check(u && u->scheme == "https" && u->host == "api.example.com" && u->port == 443 && u->target == "/v1/items?id=7&x=%20", "a plain URL: " + why);
    check(u->origin() == "https://api.example.com" && u->path() == "/v1/items", "origin and path");
    u = parseUrl("https://backend.internal:8443", &why);
    check(u && u->port == 8443 && u->target == "/" && u->hostHeader() == "backend.internal:8443", "a port and no path");
    u = parseUrl("http://[::1]:8080/x", &why);
    check(u && u->ipLiteral && u->host == "::1" && u->hostHeader() == "[::1]:8080", "an IPv6 literal");
    u = parseUrl("http://[0:0:0:0:0:0:0:1]/", &why);
    check(u && u->host == "::1", "IPv6 literals have one spelling");
    u = parseUrl("https://10.0.0.5/", &why);
    check(u && u->ipLiteral, "a dotted quad");
    for (const char *bad : {"ftp://x.com/", "https://user:pw@x.com/", "https://x.com/a#frag", "https://x.com/a b", "https://x.com\\@evil.com/",
                            "https://127.1/", "https://0x7f.0.0.1/", "https://2130706433/", "https://017700000001/", "https://127.0.0.01/",
                            "https://1.2.3/", "https://x.com:0/", "https://x.com:65536/", "https://x.com:/", "https://-x.com/", "https://x..com/",
                            "https://x.com/a/../admin", "https://x.com/a/%2e%2E/admin", "https://x.com/a/%2fadmin", "https://x.com/%5c", "https://x.com/%00",
                            "https://x.com/%zz", "https:///path", "https://x.com/caf\xc3\xa9", "https://[::1%25eth0]/", "https://[fe80::1/", "x.com/a",
                            "https://x_y.com/"})
        check(!parseUrl(bad, &why), std::string("refused: ") + bad);
    check(!parseUrl(std::string("https://x.com/") + std::string(2100, 'a')), "a URL over 2048 bytes is refused");
    parseUrl("https://127.1/", &why);
    check(contains(why, "ambiguous numeric host"), "numeric hosts say why: " + why);

    // Address classes.
    auto v4 = [](const char *s) {
        in_addr a{};
        inet_pton(AF_INET, s, &a);
        return classifyV4(ntohl(a.s_addr));
    };
    auto v6 = [](const char *s) {
        in6_addr a{};
        inet_pton(AF_INET6, s, &a);
        std::uint8_t b[16];
        std::memcpy(b, &a, 16);
        return classifyV6(b);
    };
    check(v4("8.8.8.8") == AddressClass::Public && v4("1.1.1.1") == AddressClass::Public, "public IPv4");
    check(v4("127.0.0.1") == AddressClass::Loopback && v4("127.255.0.9") == AddressClass::Loopback, "loopback IPv4");
    for (const char *p : {"10.1.2.3", "172.16.0.1", "172.31.255.255", "192.168.1.1", "100.64.0.1", "100.127.255.255"})
        check(v4(p) == AddressClass::Private, std::string("private: ") + p);
    check(v4("172.32.0.1") == AddressClass::Public && v4("100.128.0.1") == AddressClass::Public && v4("11.0.0.1") == AddressClass::Public,
          "just outside the private ranges is public");
    check(v4("169.254.1.1") == AddressClass::LinkLocal, "link-local IPv4");
    check(v4("169.254.169.254") == AddressClass::Metadata && v4("100.100.100.200") == AddressClass::Metadata, "cloud metadata IPv4");
    check(v4("0.0.0.0") == AddressClass::Unspecified && v4("0.1.2.3") == AddressClass::Unspecified, "0/8");
    check(v4("224.0.0.1") == AddressClass::Multicast && v4("239.1.1.1") == AddressClass::Multicast, "multicast IPv4");
    for (const char *r : {"255.255.255.255", "240.0.0.1", "192.0.2.1", "198.51.100.1", "203.0.113.9", "198.18.0.1", "198.19.255.1", "192.0.0.8"})
        check(v4(r) == AddressClass::Reserved, std::string("reserved: ") + r);
    check(v6("2606:4700:4700::1111") == AddressClass::Public, "public IPv6");
    check(v6("::1") == AddressClass::Loopback && v6("::") == AddressClass::Unspecified, "::1 and ::");
    check(v6("::ffff:127.0.0.1") == AddressClass::Loopback && v6("::ffff:10.0.0.1") == AddressClass::Private &&
              v6("::ffff:169.254.169.254") == AddressClass::Metadata && v6("::ffff:8.8.8.8") == AddressClass::Public,
          "IPv4-mapped IPv6 is classified by its IPv4 address");
    check(v6("64:ff9b::7f00:1") == AddressClass::Loopback && v6("64:ff9b::808:808") == AddressClass::Public, "NAT64 by the embedded address");
    check(v6("2002:7f00:1::") == AddressClass::Loopback && v6("2002:0a00:0001::1") == AddressClass::Private, "6to4 by the embedded address");
    check(v6("fd12:3456::1") == AddressClass::Private && v6("fc00::1") == AddressClass::Private, "unique local IPv6");
    check(v6("fd00:ec2::254") == AddressClass::Metadata, "AWS metadata IPv6");
    check(v6("fe80::1") == AddressClass::LinkLocal && v6("febf::1") == AddressClass::LinkLocal, "link-local IPv6");
    check(v6("ff02::1") == AddressClass::Multicast, "multicast IPv6");
    for (const char *r : {"2001:db8::1", "2001::1", "::127.0.0.1", "fec0::1", "100::1", "4000::1"})
        check(v6(r) == AddressClass::Reserved, std::string("reserved: ") + r);

    // Allow-list entries.
    auto e = parseAllowEntry("https://api.example.com", false, &why);
    check(e && e->anyPath && !e->privateOk, "an origin entry");
    auto url = [](const char *s) { return *parseUrl(s); };
    check(allows(*e, url("https://api.example.com/anything?q=1")) && allows(*e, url("https://API.example.com:443/")), "an origin covers every path");
    check(!allows(*e, url("http://api.example.com/")) && !allows(*e, url("https://api.example.com:8443/")) &&
              !allows(*e, url("https://api.example.com.evil.com/")) && !allows(*e, url("https://evil.com/api.example.com")) &&
              !allows(*e, url("https://sub.api.example.com/")),
          "scheme, port and host must match exactly");
    e = parseAllowEntry("https://api.example.com/v1", false, &why);
    check(e && !e->anyPath, "a path entry");
    check(allows(*e, url("https://api.example.com/v1")) && allows(*e, url("https://api.example.com/v1/x")) &&
              allows(*e, url("https://api.example.com/v1?x=1")),
          "a path entry covers itself and below");
    check(!allows(*e, url("https://api.example.com/v10")) && !allows(*e, url("https://api.example.com/v2/x")) && !allows(*e, url("https://api.example.com/")),
          "and nothing beside it");
    e = parseAllowEntry("https://api.example.com/v1/", false, &why);
    check(allows(*e, url("https://api.example.com/v1/x")) && !allows(*e, url("https://api.example.com/v1")), "an entry ending in / covers below it");
    check(!parseAllowEntry("http://api.example.com", false, &why) && contains(why, "private"), "plain http to a public name is refused: " + why);
    check(!parseAllowEntry("http://8.8.8.8", false, &why), "plain http to a public address is refused");
    check(parseAllowEntry("http://api.internal:8080", true, &why).has_value(), "plain http with private = true is accepted");
    e = parseAllowEntry("http://localhost:3000", false, &why);
    check(e && e->privateOk, "http://localhost is private by naming it");
    e = parseAllowEntry("http://10.0.0.5:3000", false, &why);
    check(e && e->privateOk, "a private IP literal is private by naming it");
    check(!parseAllowEntry("https://0.0.0.0", true, &why) && !parseAllowEntry("https://224.0.0.1", true, &why) &&
              !parseAllowEntry("https://[ff02::1]", true, &why),
          "unspecified and multicast entries are refused");
    check(!parseAllowEntry("https://x.com/a?b=1", false, &why), "an entry with a query is refused");

    // Address checks per entry.
    auto pub = *parseAllowEntry("https://api.example.com", false);
    auto pubUrl = url("https://api.example.com/");
    check(addressAllowed(pub, pubUrl, AddressClass::Public, false, &why), "public address, public name");
    check(!addressAllowed(pub, pubUrl, AddressClass::Loopback, false, &why) && contains(why, "private = true"), "loopback needs private = true: " + why);
    check(!addressAllowed(pub, pubUrl, AddressClass::Private, false, &why), "private needs private = true");
    check(!addressAllowed(pub, pubUrl, AddressClass::Metadata, false, &why) && !addressAllowed(pub, pubUrl, AddressClass::LinkLocal, false, &why),
          "metadata and link-local are refused for names");
    auto priv = *parseAllowEntry("https://api.internal", true);
    auto privUrl = url("https://api.internal/");
    check(addressAllowed(priv, privUrl, AddressClass::Private, false, &why) && addressAllowed(priv, privUrl, AddressClass::Loopback, false, &why),
          "private = true reaches private and loopback");
    check(!addressAllowed(priv, privUrl, AddressClass::Metadata, false, &why), "private = true still never reaches metadata through a name");
    check(!addressAllowed(priv, privUrl, AddressClass::Reserved, false, &why) && !addressAllowed(priv, privUrl, AddressClass::Unspecified, false, &why) &&
              !addressAllowed(priv, privUrl, AddressClass::Multicast, false, &why),
          "reserved, unspecified and multicast are never reachable");
    auto meta = *parseAllowEntry("http://169.254.169.254/latest/", false);
    check(addressAllowed(meta, url("http://169.254.169.254/latest/x"), AddressClass::Metadata, true, &why), "an exact metadata literal is the operator's choice");
    auto plain = *parseAllowEntry("http://api.internal", true);
    check(!addressAllowed(plain, url("http://api.internal/"), AddressClass::Public, false, &why) && contains(why, "https"),
          "plain http never goes to a public address: " + why);

    // Headers and methods.
    check(validHeaderName("X-Api-Key") && validHeaderName("authorization") && !validHeaderName("Bad Header") && !validHeaderName("a:b") &&
              !validHeaderName(""),
          "header names");
    check(validHeaderValue("Bearer abc") && !validHeaderValue("a\r\nX-Evil: 1") && !validHeaderValue(std::string("a\0b", 3)) &&
              !validHeaderValue(std::string(5000, 'a')),
          "header values");
    for (const char *f : {"Host", "content-length", "Transfer-Encoding", "Connection", "Upgrade", "TE", "Expect", "Proxy-Authorization", "Keep-Alive"})
        check(forbiddenHeader(f), std::string("forbidden header: ") + f);
    check(!forbiddenHeader("Authorization") && !forbiddenHeader("Content-Type"), "ordinary headers are allowed");
    check(validMethod("GET") && validMethod("PATCH") && !validMethod("get") && !validMethod("CONNECT") && !validMethod("TRACE"), "methods");

    // Redirect locations.
    const Url base = url("https://api.example.com/v1/items?x=1");
    check(resolveLocation(base, "/v2")->text() == "https://api.example.com/v2", "absolute path");
    check(resolveLocation(base, "other")->text() == "https://api.example.com/v1/other", "relative path");
    check(resolveLocation(base, "?page=2")->text() == "https://api.example.com/v1/items?page=2", "query only");
    check(resolveLocation(base, "//cdn.example.com/a")->text() == "https://cdn.example.com/a", "scheme-relative");
    check(resolveLocation(base, "http://x.com/a#f")->text() == "http://x.com/a", "absolute, fragment dropped");
    check(!resolveLocation(base, "../admin") && !resolveLocation(base, "javascript:alert(1)") && !resolveLocation(base, ""), "bad locations");

    // gameplay.toml [http].
    auto section = [](const std::string &text) {
        auto v = scr::parse_toml(text, "gameplay.toml");
        if (!v)
            throw std::runtime_error("test TOML: " + v.error().message());
        const Value *s = v.value().find("http");
        return s ? *s : Value();
    };
    auto refused = [&](const std::string &text, const std::string &needle) {
        try {
            (void)HttpApi::parseConfig(section(text), fs::current_path());
        } catch (const std::runtime_error &x) {
            if (contains(x.what(), needle))
                return true;
            std::cout << "  (refusal said: " << x.what() << ")\n";
        }
        return false;
    };
#if defined(_WIN32)
    _putenv_s("SIXM_HTTP_POLICY_TOKEN", "Bearer t0k");
#else
    setenv("SIXM_HTTP_POLICY_TOKEN", "Bearer t0k", 1);
#endif
    auto c = HttpApi::parseConfig(section("[http]\nallow = [\"https://api.example.com\", {url = \"https://db.internal:8443/api/\", private = true}]\n"
                                          "max_in_flight = 2\nrequests_per_second = 0.5\nrequest_burst = 3\ntimeout_ms = 2000\nmax_redirects = 0\n"
                                          "[http.resources.\"acme.backend\"]\nallow = [\"http://localhost:3000\"]\n"
                                          "headers = {Authorization = {env = \"SIXM_HTTP_POLICY_TOKEN\"}, \"X-Api-Version\" = \"2\"}\n"),
                                  fs::current_path());
    check(c.allow.size() == 2 && c.allow[1].privateOk && !c.allow[0].privateOk, "allow entries are read");
    check(c.maxInFlight == 2 && c.requestsPerSecond == 0.5 && c.requestBurst == 3 && c.timeoutMs == 2000 && c.maxRedirects == 0, "limits are read");
    check(c.resources["acme.backend"].allow.size() == 1 && c.resources["acme.backend"].headers.size() == 2 &&
              c.resources["acme.backend"].headers[0].value == "Bearer t0k",
          "per-resource entries and headers (from the environment) are read");
    check(HttpApi::parseConfig(Value(), fs::current_path()).allow.empty(), "no [http]: nothing is allowed");
    check(refused("[http]\nallow = [\"http://api.example.com\"]\n", "plain http"), "plain http to a public name is refused at start");
    check(refused("[http]\nallow = \"https://x.com\"\n", "must be a list"), "a string instead of a list");
    check(refused("[http]\nallow = [\"https://x.com/a?b\"]\n", "query"), "an entry with a query");
    check(refused("[http]\nalow = [\"https://x.com\"]\n", "unknown key 'alow'"), "a misspelt key is refused");
    check(refused("[http]\nallow = [{url = \"https://x.com\", privat = true}]\n", "unknown key 'privat'"), "a misspelt entry key is refused");
    check(refused("[http]\nmax_in_flight = 0\n", "max_in_flight"), "max_in_flight 0");
    check(refused("[http]\ntimeout_ms = 50\n", "timeout_ms"), "timeout_ms below 100");
    check(refused("[http]\ntimeout_ms = 40000\n", "max_timeout_ms"), "timeout_ms above max_timeout_ms");
    check(refused("[http]\nmax_response_bytes = 10000000\n", "max_response_bytes"), "max_response_bytes over 768 KiB");
    check(refused("[http.resources.\"Bad Id\"]\nallow = []\n", "not a resource id"), "a per-resource section needs a resource id");
    check(refused("[http.resources.\"a.b\"]\nheaders = {Host = \"x\"}\n", "cannot be set"), "an injected Host header is refused");
    check(refused("[http.resources.\"a.b\"]\nheaders = {Authorization = {env = \"SIXM_HTTP_UNSET_VARIABLE_XYZ\"}}\n", "is not set"),
          "an unset environment variable is refused at start");
    check(refused("[http.resources.\"a.b\"]\nheaders = {Authorization = {file = \"no-such-token-file.txt\"}}\n", "cannot read"),
          "a missing secret file is refused at start");
    check(refused("[http]\nca_file = 3\n", "ca_file"), "ca_file must be a path");
}

// ---- client --------------------------------------------------------------------------------------------------

struct Fixture {
    TempDir dir;
    std::unique_ptr<TestServer> https, http;
    std::shared_ptr<tls::Context> trust; ///< system roots + the test certificate
    Fixture() {
        https = std::make_unique<TestServer>(dir.path / "cert", true);
        http = std::make_unique<TestServer>(dir.path / "cert", false);
        trust = makeTrust((dir.path / "cert" / "server.crt").string());
    }
    std::string base() const { return "https://localhost:" + std::to_string(https->port()); }
    std::string plainBase() const { return "http://127.0.0.1:" + std::to_string(http->port()); }
    std::string certFile() const { return (dir.path / "cert" / "server.crt").generic_string(); }
};

void client() {
    Fixture f;
    const std::string base = f.base();
    std::vector<AllowEntry> allow{*parseAllowEntry(base, false)};
    auto authorize = [&](const Url &u) { return findAllowed(allow, u); };
    auto get = [&](const std::string &path, std::function<void(Request &)> tweak = nullptr) {
        Request q;
        q.url = *parseUrl(base + path);
        q.timeoutMs = 5000;
        q.maxResponseBytes = 2048;
        if (tweak)
            tweak(q);
        return fetch(q, authorize, f.trust->get());
    };

    auto r = get("/hello");
    check(r.code.empty() && r.status == 200 && r.body == "{\"msg\":\"hi\",\"n\":1,\"list\":[1,2]}", "GET over verified TLS: " + r.code + " " + r.error);
    check(std::any_of(r.headers.begin(), r.headers.end(), [](const Header &h) { return h.name == "content-type" && contains(h.value, "json"); }),
          "response headers arrive with lower-case names");
    r = get("/echo", [](Request &q) {
        q.method = "POST";
        q.body = "{\"a\":1}";
        q.hasBody = true;
        q.headers = {{"X-Test", "yes"}, {"Content-Type", "application/json"}};
    });
    check(r.status == 200 && contains(r.body, "method=POST") && contains(r.body, "x=yes") && contains(r.body, "ct=application/json") &&
              contains(r.body, "body={\"a\":1}") && contains(r.body, "ua=SixM-Server"),
          "POST with headers and a body: " + r.body);
    r = get("/chunked");
    check(r.code.empty() && r.body == "hello world", "a chunked body with an extension and a trailer: " + r.error);
    r = get("/close");
    check(r.code.empty() && r.body == "until the end", "a body that ends with the connection: " + r.error);
    r = get("/big");
    check(r.code == "too_large" && r.status == 0 && r.body.empty(), "a Content-Length over the limit: " + r.code);
    r = get("/bigchunked");
    check(r.code == "too_large", "a chunked body over the limit: " + r.code);
    r = get("/headers");
    check(std::count_if(r.headers.begin(), r.headers.end(), [](const Header &h) { return h.name == "set-cookie"; }) == 2, "repeated headers are kept");
    r = get("/bad");
    check(r.code == "protocol", "a non-HTTP answer is a protocol error: " + r.code);

    // Redirects: inside the allow list they are followed; anything else stops with a clear error.
    r = get("/redirect-in");
    check(r.code.empty() && r.status == 200 && r.redirects == 1 && contains(r.url, "/hello"), "a redirect inside the allow list: " + r.error);
    r = get("/redirect-rel");
    check(r.code.empty() && r.status == 200 && contains(r.url, "/hello"), "a relative redirect: " + r.error);
    r = get("/redirect-out");
    check(r.code == "redirect_blocked" && contains(r.error, "example.com") && f.https->hits("/redirect-out") >= 1, "a redirect off the list: " + r.error);
    r = get("/redirect-down");
    check(r.code == "redirect_blocked" && contains(r.error, "https:// to http://"), "a redirect from https to http: " + r.error);
    r = get("/redirect-loop");
    check(r.code.empty() && r.status == 307 && r.redirects == 3, "a redirect loop stops after max_redirects with the 3xx response: " + r.code + " " + r.error + " " + std::to_string(r.status) + " " + std::to_string(r.redirects));
    r = get("/redirect-in", [](Request &q) { q.maxRedirects = 0; });
    check(r.status == 302 && r.redirects == 0, "max_redirects = 0 returns the redirect itself");
    r = get("/see-other", [](Request &q) {
        q.method = "POST";
        q.body = "x";
        q.hasBody = true;
        q.headers = {{"Authorization", "Bearer keep"}};
    });
    check(r.status == 200 && contains(r.body, "method=GET") && contains(r.body, "body=") && !contains(r.body, "body=x") &&
              contains(r.body, "auth=Bearer keep"),
          "303 continues as GET without the body; same origin keeps Authorization: " + r.body);

    // TLS verification is always on.
    {
        auto systemOnly = makeTrust("");
        Request q;
        q.url = *parseUrl(base + "/hello");
        q.timeoutMs = 5000;
        r = fetch(q, authorize, systemOnly->get());
        check(r.code == "tls" && r.status == 0, "a certificate no trusted root signed is refused: " + r.error);
        const std::string ipBase = "https://127.0.0.1:" + std::to_string(f.https->port());
        std::vector<AllowEntry> ip{*parseAllowEntry(ipBase, false)};
        q.url = *parseUrl(ipBase + "/hello");
        r = fetch(q, [&](const Url &u) { return findAllowed(ip, u); }, f.trust->get());
        check(r.code == "tls" && contains(r.error, "mismatch"), "a certificate for another name is refused: " + r.error);
    }

    // The SSRF check: a name that resolves to loopback needs private = true (constructed here
    // without the "localhost" shortcut the parser applies).
    {
        AllowEntry strict = *parseAllowEntry(base, false);
        strict.privateOk = false;
        std::vector<AllowEntry> list{strict};
        Request q;
        q.url = *parseUrl(base + "/hello");
        q.timeoutMs = 5000;
        const int before = f.https->hits("/hello");
        r = fetch(q, [&](const Url &u) { return findAllowed(list, u); }, f.trust->get());
        check(r.code == "blocked" && contains(r.error, "loopback") && contains(r.error, "private = true"), "resolve-then-check refuses loopback: " + r.error);
        check(f.https->hits("/hello") == before, "a blocked request never reaches the server");
        r = fetch(q, [](const Url &) -> const AllowEntry * { return nullptr; }, f.trust->get());
        check(r.code == "blocked" && contains(r.error, "allow list"), "a URL without an entry is refused before any lookup");
    }

    // Plain HTTP to a private target the operator named.
    {
        std::vector<AllowEntry> plain{*parseAllowEntry(f.plainBase(), false)};
        Request q;
        q.url = *parseUrl(f.plainBase() + "/hello");
        q.timeoutMs = 5000;
        r = fetch(q, [&](const Url &u) { return findAllowed(plain, u); }, nullptr);
        check(r.code.empty() && r.status == 200 && contains(r.body, "hi"), "plain http to 127.0.0.1: " + r.error);
    }

    // Time limits and cancellation.
    {
        const auto t0 = std::chrono::steady_clock::now();
        r = get("/slow", [](Request &q) { q.timeoutMs = 300; });
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        check(r.code == "timeout" && ms < 1200, "a slow server hits the time limit (" + std::to_string(ms) + " ms): " + r.code);
        Cancel cancel;
        Request q;
        q.url = *parseUrl(base + "/slow");
        q.timeoutMs = 10000;
        std::thread stopper([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            cancel.cancel();
        });
        const auto t1 = std::chrono::steady_clock::now();
        r = fetch(q, authorize, f.trust->get(), &cancel);
        stopper.join();
        const auto cms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t1).count();
        check(r.code == "cancelled" && cms < 1200, "cancel wakes a blocked read (" + std::to_string(cms) + " ms): " + r.code);
    }
}

// ---- Lua -------------------------------------------------------------------------------------------------------

constexpr const char *kBackendLua = R"lua(
local done = {}
msix.on("http.response", function(e, info)
  if info.source ~= "host" or e.resource ~= msix.resource.id then return end
  local r = msix.http.result(e.id)
  if r then done[tostring(e.id)] = r end
end)
local function req(opts)
  local ok, id = pcall(msix.http.request, opts)
  if not ok then return "ERR " .. tostring(id) end
  return id
end
msix.commands.register("h-get", "", function(a)
  return req({url = a[1], timeout_ms = a[2] and tonumber(a[2]) or nil})
end)
msix.commands.register("h-post", "", function(a)
  return req({url = a[1], method = "post", json = {name = "Ada", n = 2}, headers = {["X-Test"] = "yes", Authorization = "Bearer mine"}})
end)
msix.commands.register("h-bad", "", function(a)
  if a[1] == "method" then return req({url = a[2], method = "TRACE"}) end
  if a[1] == "header" then return req({url = a[2], headers = {Host = "evil.com"}}) end
  if a[1] == "crlf" then return req({url = a[2], headers = {["X-A"] = "a\r\nX-B: b"}}) end
  if a[1] == "both" then return req({url = a[2], method = "POST", body = "x", json = {}}) end
  if a[1] == "getbody" then return req({url = a[2], body = "x"}) end
  if a[1] == "big" then return req({url = a[2], method = "POST", body = string.rep("z", 5000)}) end
  if a[1] == "option" then return req({url = a[2], retries = 3}) end
  if a[1] == "timeout" then return req({url = a[2], timeout_ms = 999999}) end
  return req({url = a[2]})
end)
msix.commands.register("h-done", "", function(a)
  local r = done[a[1]]
  done[a[1]] = nil
  return r
end)
msix.commands.register("h-cancel", "", function(a) return msix.http.cancel(tonumber(a[1])) end)
msix.commands.register("h-allowed", "", function(a) return msix.http.allowed(a[1]) end)
msix.commands.register("h-steal", "", function(a) return msix.http.result(tonumber(a[1])) end)
)lua";

constexpr const char *kOtherLua = R"lua(
msix.commands.register("o-get", "", function(a)
  local ok, id = pcall(msix.http.request, {url = a[1]})
  if not ok then return "ERR " .. tostring(id) end
  return id
end)
msix.commands.register("o-poll", "", function() return msix.http.poll() end)
msix.commands.register("o-steal", "", function(a) return msix.http.result(tonumber(a[1])) end)
)lua";

constexpr const char *kNoPermLua = R"lua(
msix.commands.register("n-get", "", function(a)
  local ok, err = pcall(msix.http.request, {url = a[1]})
  return ok and "ok" or tostring(err)
end)
)lua";

void writeResource(const fs::path &root, const std::string &id, const std::string &perms, const char *lua) {
    fs::create_directories(root / id);
    std::ofstream(root / id / "resource.toml") << "[resource]\nid = \"" << id << "\"\nname = \"t\"\nversion = \"1.0.0\"\nscripts = [\"main.lua\"]\n"
                                               << "permissions = [" << perms << "]\n";
    std::ofstream(root / id / "main.lua") << lua;
}

void lua() {
    Fixture f;
    const std::string base = f.base();
    const fs::path root = f.dir.path / "resources";
    writeResource(root, "acme.backend", "\"http.request\", \"commands.register\"", kBackendLua);
    writeResource(root, "acme.other", "\"http.request\", \"commands.register\"", kOtherLua);
    writeResource(root, "acme.noperm", "\"commands.register\"", kNoPermLua);
#if defined(_WIN32)
    _putenv_s("SIXM_HTTP_TEST_TOKEN", "Bearer s3cret");
#else
    setenv("SIXM_HTTP_TEST_TOKEN", "Bearer s3cret", 1);
#endif
    const std::string toml = "[http]\nallow = [\"" + base + "/hello\", \"" + base + "/echo\", \"" + base + "/redirect-out\", \"" + base +
                             "/see-other\"]\nmax_in_flight = 3\nrequests_per_second = 1000\nrequest_burst = 1000\nmax_request_bytes = 4096\nca_file = '" +
                             f.certFile() + "'\n[http.resources.\"acme.backend\"]\nallow = [\"" + base + "/slow\", \"" + base +
                             "/chunked\"]\nheaders = {Authorization = {env = \"SIXM_HTTP_TEST_TOKEN\"}}\n";
    auto parsed = scr::parse_toml(toml, "gameplay.toml");
    check(parsed.ok(), "test configuration parses");
    auto config = HttpApi::parseConfig(*parsed.value().find("http"), f.dir.path);

    scr::ManagerConfig mc;
    mc.resources_directory = root;
    mc.grants["acme.backend"] = {"http.request", "commands.register"};
    mc.grants["acme.other"] = {"http.request", "commands.register"};
    mc.grants["acme.noperm"] = {"commands.register"};
    auto rm = scr::ResourceManager::create(std::move(mc));
    check(rm.ok(), "resource manager");
    auto &manager = *rm.value();
    std::vector<std::string> logs;
    HttpApi::Host host;
    host.log = [&](const std::string &event, const msix::server::Json &fields) { logs.push_back(event + " " + fields.dump()); };
    auto api = HttpApi::install(manager, config, host);
    manager.discover();
    for (const char *id : {"acme.backend", "acme.other", "acme.noperm"}) {
        auto st = manager.start(id);
        check(st.ok(), std::string(id) + " starts: " + st.message());
    }
    auto cmd = [&](const char *name, std::vector<std::string> args) {
        auto r = manager.execute_command(name, args);
        if (!r)
            throw std::runtime_error(std::string("command ") + name + " failed: " + r.error().message());
        return r.value();
    };
    auto idOf = [&](const Value &v, const std::string &what) {
        check(v.is_int(), what + " returns an id: " + v.to_string());
        return std::to_string(v.as_int());
    };
    auto wait = [&](const std::function<bool()> &done, int ms) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (std::chrono::steady_clock::now() < end) {
            api->deliver();
            manager.update();
            if (done())
                return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return false;
    };
    auto response = [&](const std::string &id) {
        Value out;
        wait([&] {
            out = cmd("h-done", {id});
            return !out.is_nil();
        },
             8000);
        check(out.is_map(), "the response for request " + id + " arrives");
        return out;
    };
    auto str = [](const Value &v, const char *k) {
        const Value *x = v.find(k);
        return x && x->is_string() ? x->as_string() : std::string();
    };

    // The callback: status, headers, body and parsed JSON reach the resource's http.response listener.
    std::string id = idOf(cmd("h-get", {base + "/hello"}), "GET");
    Value r = response(id);
    check(r.find("status")->as_int() == 200 && r.find("ok")->as_bool() && str(r, "body") == "{\"msg\":\"hi\",\"n\":1,\"list\":[1,2]}",
          "status and body arrive: " + r.to_string());
    check(r.find("json") && str(*r.find("json"), "msg") == "hi" && r.find("json")->find("list")->as_array().size() == 2, "JSON bodies arrive parsed");
    check(contains(str(*r.find("headers"), "content-type"), "application/json"), "headers arrive by lower-case name");
    check(!r.find("error") && !r.find("code") && r.find("id")->as_int() == std::stoll(id), "a success has no error and names its id");

    // The operator's header replaces the script's; json = {...} is sent as JSON.
    id = idOf(cmd("h-post", {base + "/echo"}), "POST");
    r = response(id);
    const std::string echo = str(r, "body");
    check(contains(echo, "method=POST") && contains(echo, "auth=Bearer s3cret") && !contains(echo, "Bearer mine") && contains(echo, "x=yes") &&
              contains(echo, "ct=application/json") && contains(echo, "\"name\":\"Ada\"") && contains(echo, "\"n\":2") &&
              contains(echo, "ua=SixM-Server (resource acme.backend)"),
          "headers, the injected secret and the JSON body reach the backend: " + echo);
    check(!r.find("json"), "a text/plain body is not parsed");

    // A chunked response through a resource-only entry.
    r = response(idOf(cmd("h-get", {base + "/chunked"}), "chunked"));
    check(str(r, "body") == "hello world", "a chunked body arrives whole");

    // Refusals: clear errors at the call, nothing sent.
    auto err = [&](const Value &v) { return v.is_string() ? v.as_string() : v.to_string(); };
    std::string e = err(cmd("h-get", {base + "/admin"}));
    check(contains(e, "ERR") && contains(e, "not_allowed") && contains(e, "/admin") && contains(e, "[http] allow"), "a path off the list: " + e);
    e = err(cmd("h-get", {"https://example.com/"}));
    check(contains(e, "not_allowed") && contains(e, "https://example.com/"), "a host off the list: " + e);
    e = err(cmd("h-get", {"http://localhost:" + std::to_string(f.https->port()) + "/hello"}));
    check(contains(e, "not_allowed"), "the http:// form of an https entry: " + e);
    e = err(cmd("h-get", {"https://127.1/"}));
    check(contains(e, "invalid url") && contains(e, "ambiguous numeric host"), "an ambiguous numeric host: " + e);
    e = err(cmd("h-get", {"https://user@localhost/"}));
    check(contains(e, "user info"), "user info: " + e);
    e = err(cmd("h-bad", {"method", base + "/hello"}));
    check(contains(e, "method is GET"), "an unsupported method: " + e);
    e = err(cmd("h-bad", {"header", base + "/hello"}));
    check(contains(e, "sets 'Host' itself"), "a forbidden header: " + e);
    e = err(cmd("h-bad", {"crlf", base + "/hello"}));
    check(contains(e, "line break"), "header injection: " + e);
    e = err(cmd("h-bad", {"both", base + "/echo"}));
    check(contains(e, "body or json"), "body and json together: " + e);
    e = err(cmd("h-bad", {"getbody", base + "/echo"}));
    check(contains(e, "has no body"), "a GET with a body: " + e);
    e = err(cmd("h-bad", {"big", base + "/echo"}));
    check(contains(e, "too_large") && contains(e, "max_request_bytes"), "a request body over the limit: " + e);
    e = err(cmd("h-bad", {"option", base + "/hello"}));
    check(contains(e, "unknown option 'retries'"), "an unknown option: " + e);
    e = err(cmd("h-bad", {"timeout", base + "/hello"}));
    check(contains(e, "timeout_ms is a whole number from 100 to 30000"), "a time limit over the operator's maximum: " + e);
    e = err(cmd("n-get", {base + "/hello"}));
    check(contains(e, "requires permission 'http.request'"), "without the permission: " + e);
    check(cmd("h-allowed", {base + "/hello"}).as_bool() && !cmd("h-allowed", {base + "/admin"}).as_bool() &&
              !cmd("h-allowed", {"not a url"}).as_bool(),
          "msix.http.allowed");

    // Per-resource entries belong to that resource only.
    e = err(cmd("o-get", {base + "/slow"}));
    check(contains(e, "not_allowed"), "another resource cannot use acme.backend's entries: " + e);

    // Asynchronous refusals arrive in the response with a code.
    r = response(idOf(cmd("h-get", {base + "/redirect-out"}), "redirect-out"));
    check(str(r, "code") == "redirect_blocked" && !r.find("ok")->as_bool() && r.find("status")->as_int() == 0 && contains(str(r, "error"), "example.com"),
          "a redirect off the list arrives as an error: " + r.to_string());
    check(std::any_of(logs.begin(), logs.end(), [](const std::string &l) { return contains(l, "http_request_failed") && contains(l, "redirect_blocked"); }),
          "the failure is logged for the operator");
    check(std::none_of(logs.begin(), logs.end(), [](const std::string &l) { return contains(l, "s3cret"); }), "the injected secret is never logged");
    r = response(idOf(cmd("h-get", {base + "/slow", "200"}), "slow with a time limit"));
    check(str(r, "code") == "timeout", "a time limit arrives as code timeout: " + r.to_string());

    // Responses belong to the resource that asked: another resource cannot collect them, and the
    // owner can also collect with poll() instead of the event.
    const std::string otherId = idOf(cmd("o-get", {base + "/hello"}), "other GET");
    check(cmd("h-steal", {otherId}).is_nil(), "acme.backend cannot collect acme.other's response");
    Value polled;
    wait([&] {
        check(cmd("h-steal", {otherId}).is_nil(), "still not collectable by another resource");
        polled = cmd("o-poll", {});
        return polled.is_array() && !polled.as_array().empty();
    },
         8000);
    check(polled.is_array() && polled.as_array().size() == 1 && polled.as_array()[0].find("id")->as_int() == std::stoll(otherId) &&
              polled.as_array()[0].find("status")->as_int() == 200,
          "msix.http.poll collects this resource's responses: " + polled.to_string());
    check(cmd("o-steal", {otherId}).is_nil(), "a response is collected once");

    // Limits: max_in_flight = 3, then cancel.
    std::vector<std::string> slow;
    for (int i = 0; i < 3; ++i)
        slow.push_back(idOf(cmd("h-get", {base + "/slow"}), "slow request " + std::to_string(i)));
    e = err(cmd("h-get", {base + "/hello"}));
    check(contains(e, "busy") && contains(e, "max_in_flight"), "a fourth request in flight is refused: " + e);
    check(cmd("h-cancel", {slow[0]}).as_bool() && !cmd("h-cancel", {slow[0]}).as_bool() && !cmd("h-cancel", {"999999"}).as_bool(),
          "cancel: true once for a pending request, false otherwise");
    for (std::size_t i = 1; i < slow.size(); ++i) {
        r = response(slow[i]);
        check(str(r, "body") == "slow", "a slow request finishes: " + r.to_string());
    }
    wait([&] { return api->stats().pending == 0; }, 5000);
    check(cmd("h-done", {slow[0]}).is_nil(), "a cancelled request is never delivered");
    check(api->stats().pending == 0, "nothing is left pending");
    r = response(idOf(cmd("h-get", {base + "/hello"}), "after the limit"));
    check(r.find("status")->as_int() == 200, "slots are free again");

    // A resource that restarts never receives responses to its earlier requests.
    const std::string before = idOf(cmd("h-get", {base + "/slow"}), "before restart");
    check(manager.restart("acme.backend").ok(), "restart");
    wait([&] { return api->stats().pending == 0; }, 8000);
    check(cmd("h-done", {before}).is_nil() && cmd("h-steal", {before}).is_nil(), "a restarted resource gets nothing from before");

    // Rate limit.
    {
        auto c2 = config;
        c2.requestsPerSecond = 0.01;
        c2.requestBurst = 2;
        c2.maxInFlight = 64;
        TempDir d2;
        writeResource(d2.path, "acme.rate", "\"http.request\", \"commands.register\"", kOtherLua);
        scr::ManagerConfig m2;
        m2.resources_directory = d2.path;
        m2.grants["acme.rate"] = {"http.request", "commands.register"};
        auto rm2 = scr::ResourceManager::create(std::move(m2));
        auto api2 = HttpApi::install(*rm2.value(), c2, {});
        rm2.value()->discover();
        check(rm2.value()->start("acme.rate").ok(), "acme.rate starts");
        auto run = [&] { return err(rm2.value()->execute_command("o-get", {base + "/hello"}).value()); };
        check(!contains(run(), "ERR") && !contains(run(), "ERR"), "the burst is allowed");
        e = run();
        check(contains(e, "rate_limited") && contains(e, "requests_per_second"), "beyond the burst: " + e);
        api2->shutdown();
        rm2.value()->stop_all();
    }

    // An official realm refuses unless the operator opens it.
    for (bool open : {false, true}) {
        auto c3 = config;
        c3.allowOnOfficialRealm = open;
        TempDir d3;
        writeResource(d3.path, "acme.realm", "\"http.request\", \"commands.register\"", kOtherLua);
        scr::ManagerConfig m3;
        m3.resources_directory = d3.path;
        m3.grants["acme.realm"] = {"http.request", "commands.register"};
        auto rm3 = scr::ResourceManager::create(std::move(m3));
        HttpApi::Host h3;
        h3.officialRealm = true;
        auto api3 = HttpApi::install(*rm3.value(), c3, h3);
        rm3.value()->discover();
        check(rm3.value()->start("acme.realm").ok(), "acme.realm starts");
        e = err(rm3.value()->execute_command("o-get", {base + "/hello"}).value());
        if (open)
            check(!contains(e, "ERR"), "allow_on_official_realm = true opens it: " + e);
        else
            check(contains(e, "closed") && contains(e, "official realm") && contains(e, "allow_on_official_realm"), "an official realm is closed: " + e);
        api3->shutdown();
        rm3.value()->stop_all();
    }

    // Shutdown with requests in flight returns promptly.
    (void)idOf(cmd("h-get", {base + "/slow"}), "in flight at shutdown");
    const auto t0 = std::chrono::steady_clock::now();
    api->shutdown();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    check(ms < 1000, "shutdown cancels in-flight requests (" + std::to_string(ms) + " ms)");
    e = err(cmd("h-get", {base + "/hello"}));
    check(contains(e, "stopping"), "no requests after shutdown: " + e);
    manager.stop_all();
}

} // namespace

int main(int argc, char **argv) {
#if !defined(_WIN32)
    std::signal(SIGPIPE, SIG_IGN); // the test server writes to clients that gave up
#endif
    sock::Init init;
    const std::string suite = argc > 1 ? argv[1] : "all";
    try {
        if (suite == "policy" || suite == "all")
            policy();
        if (suite == "client" || suite == "all")
            client();
        if (suite == "lua" || suite == "all")
            lua();
        if (suite != "policy" && suite != "client" && suite != "lua" && suite != "all")
            throw std::runtime_error("unknown suite " + suite + " (policy, client, lua)");
    } catch (const std::exception &e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
    std::cout << "http-api " << suite << ": " << checks << " checks passed\n";
    return 0;
}
