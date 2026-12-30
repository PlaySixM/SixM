#include "shared/http.hpp"
#include "shared/socket_compat.hpp"
#ifdef SIXM_WITH_TLS
#include "shared/tls.hpp"
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#endif
#include <cstdlib>
#include <stdexcept>

namespace sixm::http {

Url parseUrl(const std::string &url) {
    Url u;
    std::string rest;
    if (url.rfind("http://", 0) == 0)
        rest = url.substr(7);
    else if (url.rfind("https://", 0) == 0) {
#ifndef SIXM_WITH_TLS
        throw std::runtime_error("https:// needs a build with SIXM_WITH_TLS");
#endif
        rest = url.substr(8);
        u.https = true;
        u.port = 443;
    } else
        throw std::runtime_error("url must start with http:// or https://");
    auto slash = rest.find('/');
    std::string hostport = rest.substr(0, slash);
    u.path = slash == std::string::npos ? "/" : rest.substr(slash);
    auto colon = hostport.rfind(':');
    if (colon != std::string::npos) {
        u.host = hostport.substr(0, colon);
        u.port = static_cast<unsigned>(std::stoul(hostport.substr(colon + 1)));
    } else
        u.host = hostport;
    if (u.host.empty() || u.port == 0 || u.port > 65535)
        throw std::runtime_error("invalid directory url");
    return u;
}

Response request(const Url &base, const std::string &method, const std::string &path,
                 const std::vector<std::string> &headers, const std::string &body, unsigned timeoutMs, bool http10) {
    Response r;
    sock::Init init;
    if (!init.ok) {
        r.error = "sockets unavailable";
        return r;
    }
    struct Cleanup {
        SOCKET s = INVALID_SOCKET;
        ~Cleanup() {
            if (s != INVALID_SOCKET)
                sock::close(s);
        }
    } c;
    addrinfo hints{}, *found = nullptr;
    hints.ai_family = base.ipv4Only ? AF_INET : AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(base.host.c_str(), std::to_string(base.port).c_str(), &hints, &found) != 0 || !found) {
        r.error = "cannot resolve " + base.host;
        return r;
    }
    for (auto *a = found; a; a = a->ai_next) {
        c.s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (c.s == INVALID_SOCKET)
            continue;
        sock::setTimeouts(c.s, timeoutMs);
        // Bounded connect.
        sock::setNonBlocking(c.s, true);
        bool ok = ::connect(c.s, a->ai_addr, static_cast<socklen_t>(a->ai_addrlen)) == 0;
        if (!ok && sock::connectPending(sock::lastError())) {
            fd_set w, e;
            FD_ZERO(&w);
            FD_ZERO(&e);
            FD_SET(c.s, &w);
            FD_SET(c.s, &e);
            timeval tv{static_cast<long>(timeoutMs / 1000), static_cast<long>(timeoutMs % 1000) * 1000};
            ok = select(sock::nfds(c.s), nullptr, &w, &e, &tv) > 0 && FD_ISSET(c.s, &w) && !FD_ISSET(c.s, &e);
            int error = 0;
            socklen_t len = sizeof error;
            getsockopt(c.s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&error), &len);
            ok = ok && error == 0;
        }
        sock::setNonBlocking(c.s, false);
        if (ok)
            break;
        sock::close(c.s);
        c.s = INVALID_SOCKET;
    }
    freeaddrinfo(found);
    if (c.s == INVALID_SOCKET) {
        r.error = "cannot connect to " + base.host + ":" + std::to_string(base.port);
        return r;
    }
    std::string prefix = base.path == "/" ? "" : base.path;
    if (!prefix.empty() && prefix.back() == '/')
        prefix.pop_back();
#ifdef SIXM_WITH_TLS
    // https: TLS over the connected (blocking) socket, verified against the system roots.
    std::shared_ptr<tls::Context> ctx;
    struct SslFree {
        SSL *s = nullptr;
        ~SslFree() {
            if (s)
                SSL_free(s);
        }
    } ssl;
    if (base.https) {
        try {
            ctx = tls::clientContext({"", "system", ""});
        } catch (const std::exception &e) {
            r.error = e.what();
            return r;
        }
        SSL_CTX_set_min_proto_version(ctx->get(), TLS1_2_VERSION); // public web servers
        ssl.s = SSL_new(ctx->get());
        SSL_set_fd(ssl.s, static_cast<int>(c.s));
        SSL_set_tlsext_host_name(ssl.s, base.host.c_str());
        in_addr a4{};
        if (inet_pton(AF_INET, base.host.c_str(), &a4) == 1)
            X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(ssl.s), base.host.c_str());
        else
            SSL_set1_host(ssl.s, base.host.c_str());
        if (SSL_connect(ssl.s) != 1 || SSL_get_verify_result(ssl.s) != X509_V_OK) {
            r.error = "TLS to " + base.host + " failed: " + tls::lastError();
            return r;
        }
    }
    auto sendSome = [&](const char *p, int n) { return ssl.s ? SSL_write(ssl.s, p, n) : static_cast<int>(send(c.s, p, n, sock::sendFlags)); };
    auto recvSome = [&](char *p, int n) { return ssl.s ? SSL_read(ssl.s, p, n) : static_cast<int>(recv(c.s, p, n, 0)); };
#else
    auto sendSome = [&](const char *p, int n) { return static_cast<int>(send(c.s, p, n, sock::sendFlags)); };
    auto recvSome = [&](char *p, int n) { return static_cast<int>(recv(c.s, p, n, 0)); };
#endif
    std::string target = prefix + path;
    if (target.empty())
        target = "/"; // a URL without a path ("https://host") still asks for the root
    std::string req = method + " " + target + (http10 ? " HTTP/1.0" : " HTTP/1.1") + "\r\nHost: " + base.host +
                      (base.port == (base.https ? 443u : 80u) ? std::string() : ":" + std::to_string(base.port)) + "\r\nConnection: close\r\n";
    for (const auto &h : headers)
        req += h + "\r\n";
    if (!body.empty() || method == "POST")
        req += "Content-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
    req += "\r\n" + body;
    for (size_t sent = 0; sent < req.size();) {
        int n = sendSome(req.data() + sent, static_cast<int>(req.size() - sent));
        if (n <= 0) {
            r.error = "send failed";
            return r;
        }
        sent += static_cast<size_t>(n);
    }
    std::string raw;
    char buf[4096];
    for (int n; (n = recvSome(buf, sizeof buf)) > 0 && raw.size() < (1u << 20);)
        raw.append(buf, static_cast<size_t>(n));
    if (raw.size() < 12 || raw.rfind("HTTP/1.", 0) != 0) {
        r.error = "no valid HTTP response";
        return r;
    }
    r.status = std::atoi(raw.substr(9, 3).c_str());
    auto p = raw.find("\r\n\r\n");
    r.body = p == std::string::npos ? std::string() : raw.substr(p + 4);
    return r;
}

} // namespace sixm::http
