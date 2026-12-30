// sixm-auth-dev (A011 tests): a stand-in for the SixM account service's signing side.
//   sixm-auth-dev keygen <dir> [--kid K]              adds an Ed25519 key <dir>/<kid>.pem; rewrites <dir>/jwks.json
//   sixm-auth-dev sign <dir> --iss I --aud A [--kid K] [--sub S] [--name N] [--iat T] [--ttl S] [--jti J]
//                       [--alg X] [--tamper 1] [--perks JSON] [--out F]  prints a join token (or writes "sixm:<token>" to F)
//   sixm-auth-dev serve <dir> [--port P] [--run-ms M]  serves <dir>/jwks.json at /api/auth/jwks (reread per request)
//   sixm-auth-dev verify --jwks F --token F --iss I --aud A --at T   checks a token with the server's verifier
//   sixm-auth-dev fetch <url>                          one GET with the server's HTTP(S) client (certificate check)
// Development and tests only: it holds private keys in plain files.
#include "server/auth.hpp"
#include "shared/http.hpp"
#include "shared/platform.hpp"
#include "shared/socket_compat.hpp"
#include "tools/auth-dev/jwt_dev.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <sstream>

namespace fs = std::filesystem;
using namespace sixm;

namespace {
std::string readAll(const fs::path &p) {
    std::ifstream in(p, std::ios::binary);
    if (!in)
        throw std::runtime_error("cannot read " + p.string());
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}
void writeAll(const fs::path &p, const std::string &s) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out << s;
    if (!out)
        throw std::runtime_error("cannot write " + p.string());
}
std::string randomId(size_t n) {
    static const char *a = "abcdefghijklmnopqrstuvwxyz0123456789";
    std::random_device rd;
    std::string s;
    for (size_t i = 0; i < n; ++i)
        s.push_back(a[rd() % 36]);
    return s;
}
std::int64_t nowS() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}
std::string jsonEsc(const std::string &s) {
    std::string o;
    for (char c : s) {
        if (c == '"' || c == '\\')
            o.push_back('\\');
        o.push_back(c);
    }
    return o;
}
void writeJwks(const fs::path &dir) {
    std::string keys;
    for (const auto &e : fs::directory_iterator(dir))
        if (e.path().extension() == ".pem") {
            auto k = authdev::Key::fromPem(readAll(e.path()), e.path().stem().string());
            keys += (keys.empty() ? "" : ",") + k.jwk();
        }
    writeAll(dir / "jwks.json", "{\"keys\":[" + keys + "]}");
}

int serve(const fs::path &dir, unsigned port, unsigned runMs) {
    sock::Init init;
    SOCKET l = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sock::prepareListener(l);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<u_short>(port));
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    if (bind(l, reinterpret_cast<sockaddr *>(&a), sizeof a) != 0 || listen(l, 16) != 0)
        throw std::runtime_error("cannot listen");
    socklen_t len = sizeof a;
    getsockname(l, reinterpret_cast<sockaddr *>(&a), &len);
    std::atomic_bool stop{};
    platform::onStop(stop);
    std::cout << std::unitbuf << "{\"event\":\"listen\",\"port\":" << ntohs(a.sin_port) << "}\n";
    const auto start = std::chrono::steady_clock::now();
    while (!stop && (!runMs || std::chrono::steady_clock::now() - start < std::chrono::milliseconds(runMs))) {
        fd_set r;
        FD_ZERO(&r);
        FD_SET(l, &r);
        timeval tv{0, 200000};
        if (select(sock::nfds(l), &r, nullptr, nullptr, &tv) <= 0)
            continue;
        SOCKET c = accept(l, nullptr, nullptr);
        if (c == INVALID_SOCKET)
            continue;
        sock::setTimeouts(c, 2000);
        std::string req;
        char buf[2048];
        for (int n; req.find("\r\n\r\n") == std::string::npos && (n = static_cast<int>(recv(c, buf, sizeof buf, 0))) > 0;)
            req.append(buf, static_cast<size_t>(n));
        std::string path = req.substr(0, req.find("\r\n"));
        int status = 404;
        std::string body = "{\"error\":\"not_found\"}";
        if (path.rfind("GET /api/auth/jwks ", 0) == 0) {
            status = 200;
            body = readAll(dir / "jwks.json");
        }
        std::cout << "{\"event\":\"request\",\"line\":\"" << jsonEsc(path) << "\",\"status\":" << status << "}\n";
        const std::string out = "HTTP/1.1 " + std::to_string(status) + (status == 200 ? " OK" : " Not Found") +
                                "\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: " +
                                std::to_string(body.size()) + "\r\n\r\n" + body;
        send(c, out.data(), static_cast<int>(out.size()), sock::sendFlags);
        sock::close(c);
    }
    sock::close(l);
    return 0;
}
} // namespace

int main(int argc, char **argv) try {
    if (argc < 2)
        throw std::runtime_error("usage: keygen|sign|serve|verify ...");
    const std::string cmd = argv[1];
    std::map<std::string, std::string> o;
    std::string positional;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a.rfind("--", 0) == 0 && i + 1 < argc)
            o[a.substr(2)] = argv[++i];
        else
            positional = a;
    }
    auto opt = [&](const std::string &k, const std::string &d = {}) { return o.count(k) ? o[k] : d; };
    if (cmd == "keygen") {
        const fs::path dir = positional;
        fs::create_directories(dir);
        const std::string kid = opt("kid", randomId(32));
        writeAll(dir / (kid + ".pem"), authdev::Key::generate(kid).pem());
        writeJwks(dir);
        std::cout << "{\"event\":\"key\",\"kid\":\"" << kid << "\"}\n";
        return 0;
    }
    if (cmd == "sign") {
        const fs::path dir = positional;
        std::string kid = opt("kid");
        if (kid.empty())
            for (const auto &e : fs::directory_iterator(dir))
                if (e.path().extension() == ".pem")
                    kid = e.path().stem().string();
        const auto key = authdev::Key::fromPem(readAll(dir / (kid + ".pem")), opt("header-kid", kid));
        authdev::Claims c;
        c.iss = opt("iss");
        c.aud = opt("aud");
        c.sub = opt("sub", c.sub);
        c.name = opt("name", c.name);
        c.jti = opt("jti", randomId(24));
        c.iat = opt("iat").empty() ? nowS() : std::stoll(opt("iat"));
        c.exp = c.iat + std::stoll(opt("ttl", "300"));
        std::string body = authdev::payload(c);
        if (const std::string perks = opt("perks"); !perks.empty()) body.insert(body.size() - 1, ",\"perks\":" + perks);
        std::string t = authdev::token(key, "{\"alg\":\"" + opt("alg", "EdDSA") + "\",\"kid\":\"" + key.kid + "\"}", body);
        if (opt("tamper") == "1") {
            // Same signature, different claims (another player id).
            const auto d1 = t.find('.'), d2 = t.find('.', d1 + 1);
            authdev::Claims evil = c;
            evil.sub = "sxm_attacker01";
            t = t.substr(0, d1 + 1) + authdev::b64url(authdev::payload(evil)) + t.substr(d2);
        }
        if (const std::string f = opt("out"); !f.empty())
            writeAll(f, "sixm:" + t + "\n");
        else
            std::cout << t << "\n";
        return 0;
    }
    if (cmd == "serve")
        return serve(positional, static_cast<unsigned>(std::stoul(opt("port", "0"))), static_cast<unsigned>(std::stoul(opt("run-ms", "0"))));
    if (cmd == "fetch") {
        const auto url = http::parseUrl(positional);
        const auto r = http::request(url, "GET", "", {}, "", 8000);
        std::cout << "{\"status\":" << r.status << ",\"bytes\":" << r.body.size() << ",\"error\":\"" << jsonEsc(r.error) << "\"}\n";
        return r.status == 200 ? 0 : 2;
    }
    if (cmd == "verify") {
        auth::Config cfg;
        cfg.issuer = opt("iss");
        cfg.audiences = {opt("aud")};
        auth::Verifier v(cfg);
        if (v.loadJwks(readAll(opt("jwks"))) == 0)
            throw std::runtime_error("no usable keys in " + opt("jwks"));
        std::string token = readAll(opt("token"));
        while (!token.empty() && (token.back() == '\n' || token.back() == '\r' || token.back() == ' '))
            token.pop_back();
        if (token.rfind("sixm:", 0) == 0)
            token.erase(0, 5);
        const auto r = v.verify(token, std::stoll(opt("at")));
        std::cout << "{\"ok\":" << (r.ok ? "true" : "false") << ",\"code\":\"" << r.code << "\",\"sub\":\"" << jsonEsc(r.player.sub)
                  << "\",\"name\":\"" << jsonEsc(r.player.name) << "\"}\n";
        return r.ok ? 0 : 2;
    }
    throw std::runtime_error("unknown command " + cmd);
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
