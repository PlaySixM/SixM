#include "server/http_client.hpp"
#include "shared/socket_compat.hpp"
#include "shared/tls.hpp"

#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>

#if !defined(_WIN32)
#include <csignal>
#include <pthread.h>
#endif

namespace sixm::httpout {

namespace {

using Clock = std::chrono::steady_clock;

constexpr std::size_t kMaxHeaderBytes = 64 * 1024;
constexpr std::size_t kMaxHeaders = 100;

/// SSL_write on a socket whose peer has gone raises SIGPIPE on Linux: block it for the calling
/// thread (the signal is synchronous, so the write just fails with EPIPE).
void blockSigpipe() {
#if !defined(_WIN32)
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &set, nullptr);
#endif
}

struct Failure {
    std::string code, error;
};

/// One connection: a socket, optionally TLS, with the request's deadline.
class Conn {
  public:
    Conn(Clock::time_point deadline, Cancel *cancel) : deadline_(deadline), cancel_(cancel) {}
    ~Conn() { close(); }
    Conn(const Conn &) = delete;
    Conn &operator=(const Conn &) = delete;

    std::optional<Failure> open(const Url &url, const AllowEntry &entry, SSL_CTX *trust) {
        sock::Init init;
        if (!init.ok)
            return Failure{"connect", "sockets are unavailable"};
        addrinfo hints{}, *found = nullptr;
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_protocol = IPPROTO_TCP;
        if (url.ipLiteral)
            hints.ai_flags = AI_NUMERICHOST;
        const int rc = getaddrinfo(url.host.c_str(), std::to_string(url.port).c_str(), &hints, &found);
        if (rc != 0 || !found)
            return Failure{"dns", "cannot resolve " + url.host};
        struct FreeInfo {
            addrinfo *p;
            ~FreeInfo() { freeaddrinfo(p); }
        } freeInfo{found};
        // Every address must pass before any is used: the answer is checked as a whole.
        std::vector<const addrinfo *> addresses;
        for (const addrinfo *a = found; a; a = a->ai_next) {
            if (a->ai_family != AF_INET && a->ai_family != AF_INET6)
                continue;
            std::string why;
            if (!addressAllowed(entry, url, classify(a->ai_addr), url.ipLiteral, &why))
                return Failure{"blocked", why + " (" + addressText(a->ai_addr) + ")"};
            addresses.push_back(a);
        }
        if (addresses.empty())
            return Failure{"dns", "no IPv4 or IPv6 address for " + url.host};
        // Every checked address at once (at most 8): the first connection wins. One unreachable
        // address family (a refused ::1 takes Windows about two seconds) costs nothing.
        if (addresses.size() > 8)
            addresses.resize(8);
        struct Attempt {
            SOCKET s;
            const addrinfo *a;
        };
        std::vector<Attempt> attempts;
        std::string lastError = "cannot connect to " + url.hostHeader();
        const addrinfo *winner = nullptr;
        for (const addrinfo *a : addresses) {
            SOCKET s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
            if (s == INVALID_SOCKET)
                continue;
            sock::setNonBlocking(s, true);
            if (::connect(s, a->ai_addr, static_cast<socklen_t>(a->ai_addrlen)) == 0) {
                s_ = s;
                winner = a;
                break;
            }
            if (sock::connectPending(sock::lastError()))
                attempts.push_back({s, a});
            else {
                lastError = "cannot connect to " + url.hostHeader() + " (" + addressText(a->ai_addr) + ")";
                sock::close(s);
            }
        }
        while (!winner && !attempts.empty() && !expired()) {
            fd_set w, e;
            FD_ZERO(&w);
            FD_ZERO(&e);
            int nfds = 0;
            for (const auto &t : attempts) {
                FD_SET(t.s, &w);
                FD_SET(t.s, &e);
                nfds = std::max(nfds, sock::nfds(t.s));
            }
            const long ms = std::min<long>(remainingMs(), 50); // short slices: a cancel is noticed quickly
            timeval tv{ms / 1000, (ms % 1000) * 1000};
            if (select(nfds, nullptr, &w, &e, &tv) <= 0)
                continue;
            for (auto it = attempts.begin(); it != attempts.end();) {
                if (!FD_ISSET(it->s, &w) && !FD_ISSET(it->s, &e)) {
                    ++it;
                    continue;
                }
                int error = 0;
                socklen_t len = sizeof error;
                getsockopt(it->s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&error), &len);
                if (error == 0 && FD_ISSET(it->s, &w) && !FD_ISSET(it->s, &e) && !winner) {
                    s_ = it->s;
                    winner = it->a;
                } else {
                    lastError = "cannot connect to " + url.hostHeader() + " (" + addressText(it->a->ai_addr) + ")";
                    sock::close(it->s);
                }
                it = attempts.erase(it);
            }
        }
        for (const auto &t : attempts)
            sock::close(t.s);
        if (winner) {
            sock::setNonBlocking(s_, false);
            peer_ = addressText(winner->ai_addr);
            if (cancel_ && !cancel_->attach(static_cast<std::uint64_t>(s_)))
                return Failure{"cancelled", "the request was cancelled"};
            attached_ = cancel_ != nullptr;
        }
        if (s_ == INVALID_SOCKET)
            return expired() || cancelled() ? timeoutOrCancel() : Failure{"connect", lastError};
        int one = 1;
        setsockopt(s_, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&one), sizeof one);
        if (!url.https())
            return std::nullopt;
        if (!trust)
            return Failure{"tls", "https is unavailable on this server"};
        ssl_ = SSL_new(trust);
        if (!ssl_)
            return Failure{"tls", "cannot start TLS: " + tls::lastError()};
        SSL_set_fd(ssl_, static_cast<int>(s_));
#ifdef SSL_OP_IGNORE_UNEXPECTED_EOF
        // A body without a length ends when the connection does; lengths and chunks are checked here.
        SSL_set_options(ssl_, SSL_OP_IGNORE_UNEXPECTED_EOF);
#endif
        if (url.ipLiteral)
            X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(ssl_), url.host.c_str());
        else {
            SSL_set_tlsext_host_name(ssl_, url.host.c_str());
            SSL_set_hostflags(ssl_, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
            SSL_set1_host(ssl_, url.host.c_str());
        }
        for (;;) {
            if (expired())
                return timeoutOrCancel();
            sock::setTimeouts(s_, static_cast<unsigned>(std::max<long>(1, remainingMs())));
            const int r = SSL_connect(ssl_);
            if (r == 1)
                break;
            const int e = SSL_get_error(ssl_, r);
            if ((e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) && !expired())
                continue;
            if (expired() || cancelled())
                return timeoutOrCancel();
            const long verify = SSL_get_verify_result(ssl_);
            std::string why = verify != X509_V_OK ? X509_verify_cert_error_string(verify) : tls::lastError();
            if (why.empty())
                why = "the handshake failed";
            return Failure{"tls", "TLS to " + url.hostHeader() + " failed: " + why};
        }
        if (SSL_get_verify_result(ssl_) != X509_V_OK)
            return Failure{"tls", "TLS to " + url.hostHeader() + " failed: the certificate was not verified"};
        return std::nullopt;
    }

    std::optional<Failure> writeAll(const std::string &data) {
        for (std::size_t sent = 0; sent < data.size();) {
            if (expired())
                return timeoutOrCancel();
            sock::setTimeouts(s_, static_cast<unsigned>(std::max<long>(1, remainingMs())));
            const int chunk = static_cast<int>(std::min<std::size_t>(data.size() - sent, 64 * 1024));
            int n;
            if (ssl_) {
                n = SSL_write(ssl_, data.data() + sent, chunk);
                if (n <= 0) {
                    const int e = SSL_get_error(ssl_, n);
                    if ((e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) && !expired())
                        continue;
                }
            } else
                n = static_cast<int>(send(s_, data.data() + sent, chunk, sock::sendFlags));
            if (n <= 0)
                return expired() || cancelled() ? timeoutOrCancel() : Failure{"connect", "the connection closed while sending the request"};
            sent += static_cast<std::size_t>(n);
        }
        return std::nullopt;
    }

    /// Appends up to 16 KiB to `buf`: >0 bytes read, 0 at the end of the stream, -1 on failure
    /// (`failure` set).
    int readSome(std::string &buf, Failure &failure) {
        const int n = readOnce(buf, failure);
        if (n == 0 && cancelled()) { // a cancel shuts the socket down, which reads as the end of the stream
            failure = timeoutOrCancel();
            return -1;
        }
        return n;
    }
    int readOnce(std::string &buf, Failure &failure) {
        char tmp[16 * 1024];
        for (;;) {
            if (expired()) {
                failure = timeoutOrCancel();
                return -1;
            }
            if (!readable())
                continue; // the deadline or a cancel ends the loop above
            sock::setTimeouts(s_, static_cast<unsigned>(std::max<long>(1, remainingMs())));
            int n;
            if (ssl_) {
                n = SSL_read(ssl_, tmp, sizeof tmp);
                if (n <= 0) {
                    const int e = SSL_get_error(ssl_, n);
                    if (e == SSL_ERROR_ZERO_RETURN)
                        return 0;
                    if ((e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) && !expired())
                        continue;
                    if (e == SSL_ERROR_SYSCALL && n == 0 && ERR_peek_error() == 0)
                        return 0; // closed without close_notify
                    ERR_clear_error();
                    failure = expired() || cancelled() ? timeoutOrCancel() : Failure{"protocol", "the TLS connection failed while reading the response"};
                    return -1;
                }
            } else {
                n = static_cast<int>(recv(s_, tmp, sizeof tmp, 0));
                if (n == 0)
                    return 0;
                if (n < 0) {
                    if (sock::wouldBlock(sock::lastError()) && !expired())
                        continue;
                    failure = expired() || cancelled() ? timeoutOrCancel() : Failure{"protocol", "the connection failed while reading the response"};
                    return -1;
                }
            }
            buf.append(tmp, static_cast<std::size_t>(n));
            return n;
        }
    }

    const std::string &peer() const { return peer_; }

  private:
    /// Waits up to 100 ms for data, so a cancel is noticed while a server is slow (shutting a
    /// socket down does not wake a blocked receive on Windows).
    bool readable() {
        if (ssl_ && SSL_pending(ssl_) > 0)
            return true;
        fd_set r;
        FD_ZERO(&r);
        FD_SET(s_, &r);
        const long ms = std::min<long>(remainingMs(), 100);
        timeval tv{ms / 1000, (ms % 1000) * 1000};
        return select(sock::nfds(s_), &r, nullptr, nullptr, &tv) != 0; // an error: let the read report it
    }
    long remainingMs() const {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline_ - Clock::now()).count();
        return ms > 0 ? static_cast<long>(ms) : 0;
    }
    bool cancelled() const { return cancel_ && cancel_->cancelled(); }
    bool expired() const { return cancelled() || Clock::now() >= deadline_; }
    Failure timeoutOrCancel() const {
        if (cancelled())
            return {"cancelled", "the request was cancelled"};
        return {"timeout", "no complete response within the time limit"};
    }
    void close() {
        if (ssl_) {
            SSL_free(ssl_);
            ssl_ = nullptr;
        }
        if (attached_ && cancel_) {
            cancel_->detach();
            attached_ = false;
        }
        if (s_ != INVALID_SOCKET) {
            sock::close(s_);
            s_ = INVALID_SOCKET;
        }
    }

    Clock::time_point deadline_;
    Cancel *cancel_;
    SOCKET s_ = INVALID_SOCKET;
    SSL *ssl_ = nullptr;
    bool attached_ = false;
    std::string peer_;
};

/// The response reader: status line, headers and a body framed by Content-Length, chunked
/// transfer coding or the end of the connection.
class Reader {
  public:
    Reader(Conn &c, std::size_t maxBody) : c_(c), maxBody_(maxBody) {}

    std::optional<Failure> read(Response &r, bool head) {
        // Interim 1xx responses (100 Continue, 103 Early Hints) are skipped.
        for (;;) {
            if (auto f = readHead(r))
                return f;
            if (r.status >= 200 || r.status == 101)
                break;
        }
        if (r.status == 101)
            return Failure{"protocol", "the server switched protocols"};
        if (head || r.status == 204 || r.status == 304)
            return std::nullopt;
        std::string te, cl;
        bool clSeen = false;
        for (const auto &h : r.headers) {
            if (h.name == "transfer-encoding")
                te += (te.empty() ? "" : ",") + lower(h.value);
            else if (h.name == "content-length") {
                if (clSeen && h.value != cl)
                    return Failure{"protocol", "the response has conflicting Content-Length headers"};
                cl = h.value;
                clSeen = true;
            }
        }
        if (!te.empty()) {
            std::string last = te.substr(te.rfind(',') + 1);
            last.erase(0, last.find_first_not_of(" \t"));
            last.erase(last.find_last_not_of(" \t") + 1);
            if (last != "chunked")
                return Failure{"protocol", "unsupported Transfer-Encoding '" + te.substr(0, 40) + "'"};
            return readChunked(r.body);
        }
        if (clSeen) {
            if (cl.empty() || cl.size() > 18 || !std::all_of(cl.begin(), cl.end(), [](char c) { return c >= '0' && c <= '9'; }))
                return Failure{"protocol", "invalid Content-Length"};
            const unsigned long long n = std::strtoull(cl.c_str(), nullptr, 10);
            if (n > maxBody_)
                return tooLarge();
            return readExact(static_cast<std::size_t>(n), r.body);
        }
        // Until the server closes the connection.
        for (;;) {
            take(r.body, buf_.size() - pos_);
            if (r.body.size() > maxBody_)
                return tooLarge();
            Failure f;
            const int n = c_.readSome(buf_, f);
            if (n < 0)
                return f;
            if (n == 0)
                return std::nullopt;
        }
    }

  private:
    Failure tooLarge() const { return {"too_large", "the response body is over " + std::to_string(maxBody_) + " bytes"}; }

    void take(std::string &out, std::size_t n) {
        out.append(buf_, pos_, n);
        pos_ += n;
        if (pos_ > 64 * 1024 && pos_ * 2 > buf_.size()) {
            buf_.erase(0, pos_);
            pos_ = 0;
        }
    }
    /// One line without its CRLF (a bare LF is accepted).
    std::optional<Failure> line(std::string &out, std::size_t max) {
        for (;;) {
            const auto nl = buf_.find('\n', pos_);
            if (nl != std::string::npos) {
                if (nl - pos_ > max)
                    return Failure{"protocol", "a response line is too long"};
                out.assign(buf_, pos_, nl - pos_);
                if (!out.empty() && out.back() == '\r')
                    out.pop_back();
                pos_ = nl + 1;
                return std::nullopt;
            }
            if (buf_.size() - pos_ > max)
                return Failure{"protocol", "a response line is too long"};
            Failure f;
            const int n = c_.readSome(buf_, f);
            if (n < 0)
                return f;
            if (n == 0)
                return Failure{"protocol", "the connection closed before the response was complete"};
        }
    }
    std::optional<Failure> readHead(Response &r) {
        r.headers.clear();
        std::string l;
        if (auto f = line(l, 8 * 1024))
            return f;
        // HTTP/1.x SSS reason
        if (l.size() < 12 || l.compare(0, 7, "HTTP/1.") != 0 || l[8] != ' ' || !std::isdigit(static_cast<unsigned char>(l[9])) ||
            !std::isdigit(static_cast<unsigned char>(l[10])) || !std::isdigit(static_cast<unsigned char>(l[11])) || (l.size() > 12 && l[12] != ' '))
            return Failure{"protocol", "not an HTTP/1.x response"};
        r.status = std::atoi(l.substr(9, 3).c_str());
        if (r.status < 100 || r.status > 599)
            return Failure{"protocol", "invalid status code"};
        std::size_t total = l.size();
        for (;;) {
            if (auto f = line(l, kMaxHeaderBytes))
                return f;
            if (l.empty())
                return std::nullopt;
            total += l.size();
            if (total > kMaxHeaderBytes || r.headers.size() >= kMaxHeaders)
                return Failure{"too_large", "the response headers are over 64 KiB or 100 fields"};
            if (l.front() == ' ' || l.front() == '\t')
                return Failure{"protocol", "folded response header lines are not supported"};
            const auto colon = l.find(':');
            if (colon == std::string::npos || colon == 0 || !validHeaderName(std::string_view(l).substr(0, colon)))
                return Failure{"protocol", "invalid response header line"};
            std::string value = l.substr(colon + 1);
            value.erase(0, value.find_first_not_of(" \t"));
            const auto end = value.find_last_not_of(" \t");
            value.erase(end == std::string::npos ? 0 : end + 1);
            r.headers.push_back({lower(std::string_view(l).substr(0, colon)), std::move(value)});
        }
    }
    std::optional<Failure> readExact(std::size_t n, std::string &out) {
        while (buf_.size() - pos_ < n) {
            const std::size_t have = buf_.size() - pos_;
            take(out, have);
            n -= have;
            Failure f;
            const int got = c_.readSome(buf_, f);
            if (got < 0)
                return f;
            if (got == 0)
                return Failure{"protocol", "the connection closed before the body was complete"};
        }
        take(out, n);
        return std::nullopt;
    }
    std::optional<Failure> readChunked(std::string &out) {
        std::string l;
        for (;;) {
            if (auto f = line(l, 1024))
                return f;
            const std::string size = l.substr(0, l.find(';'));
            std::size_t digits = 0;
            unsigned long long n = 0;
            for (char ch : size) {
                if (ch == ' ' || ch == '\t')
                    continue;
                const int v = std::isdigit(static_cast<unsigned char>(ch)) ? ch - '0'
                              : (ch >= 'a' && ch <= 'f')                   ? ch - 'a' + 10
                              : (ch >= 'A' && ch <= 'F')                   ? ch - 'A' + 10
                                                                           : -1;
                if (v < 0 || ++digits > 15)
                    return Failure{"protocol", "invalid chunk size"};
                n = n * 16 + static_cast<unsigned>(v);
            }
            if (digits == 0)
                return Failure{"protocol", "invalid chunk size"};
            if (n == 0)
                break;
            if (out.size() + n > maxBody_)
                return tooLarge();
            if (auto f = readExact(static_cast<std::size_t>(n), out))
                return f;
            if (auto f = line(l, 2))
                return f;
            if (!l.empty())
                return Failure{"protocol", "a chunk is longer than its size"};
        }
        // Trailer fields until the empty line (ignored, bounded).
        for (std::size_t total = 0;;) {
            if (auto f = line(l, kMaxHeaderBytes))
                return f;
            if (l.empty())
                return std::nullopt;
            total += l.size();
            if (total > kMaxHeaderBytes)
                return Failure{"too_large", "the response trailers are over 64 KiB"};
        }
    }

    Conn &c_;
    std::size_t maxBody_;
    std::string buf_;
    std::size_t pos_ = 0;
};

bool hasHeader(const std::vector<Header> &headers, std::string_view name) {
    return std::any_of(headers.begin(), headers.end(), [&](const Header &h) { return lower(h.name) == name; });
}

/// One exchange with `url` (no redirects).
Response once(const Request &q, const Url &url, const AllowEntry &entry, SSL_CTX *trust, Clock::time_point deadline, Cancel *cancel) {
    Response r;
    r.url = url.text();
    Conn conn(deadline, cancel);
    auto fail = [&](const Failure &f) {
        r.code = f.code;
        r.error = f.error;
        r.status = 0;
        r.headers.clear();
        r.body.clear();
        return r;
    };
    if (auto f = conn.open(url, entry, trust))
        return fail(*f);
    std::string req = q.method + " " + url.target + " HTTP/1.1\r\nHost: " + url.hostHeader() + "\r\nConnection: close\r\n";
    if (!hasHeader(q.headers, "user-agent"))
        req += "User-Agent: " + q.userAgent + "\r\n";
    if (!hasHeader(q.headers, "accept"))
        req += "Accept: */*\r\n";
    if (!hasHeader(q.headers, "accept-encoding"))
        req += "Accept-Encoding: identity\r\n";
    for (const auto &h : q.headers)
        req += h.name + ": " + h.value + "\r\n";
    if (q.hasBody || q.method == "POST" || q.method == "PUT" || q.method == "PATCH")
        req += "Content-Length: " + std::to_string(q.body.size()) + "\r\n";
    req += "\r\n";
    req += q.body;
    if (auto f = conn.writeAll(req))
        return fail(*f);
    Reader reader(conn, q.maxResponseBytes);
    if (auto f = reader.read(r, q.method == "HEAD"))
        return fail(*f);
    return r;
}

} // namespace

void Cancel::cancel() {
    std::lock_guard lock(m_);
    cancelled_ = true;
    if (socket_ != ~std::uint64_t{0})
        ::shutdown(static_cast<SOCKET>(socket_), SD_BOTH); // the owning thread closes it
}
bool Cancel::cancelled() const {
    std::lock_guard lock(m_);
    return cancelled_;
}
bool Cancel::attach(std::uint64_t socket) {
    std::lock_guard lock(m_);
    if (cancelled_)
        return false;
    socket_ = socket;
    return true;
}
void Cancel::detach() {
    std::lock_guard lock(m_);
    socket_ = ~std::uint64_t{0};
}

std::shared_ptr<tls::Context> makeTrust(const std::string &caFile) {
    auto ctx = tls::clientContext({"", "system", ""}); // verify the peer against the system roots
    SSL_CTX_set_min_proto_version(ctx->get(), TLS1_2_VERSION); // public web servers
    if (!caFile.empty()) {
        std::ifstream in(caFile, std::ios::binary);
        if (!in)
            throw std::runtime_error("cannot read the CA file " + caFile);
        const std::string pem((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (pem.size() > 1024 * 1024)
            throw std::runtime_error("the CA file " + caFile + " is over 1 MiB");
        BIO *b = BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size()));
        int n = 0;
        while (X509 *x = PEM_read_bio_X509(b, nullptr, nullptr, nullptr)) {
            X509_STORE_add_cert(SSL_CTX_get_cert_store(ctx->get()), x);
            X509_free(x);
            ++n;
        }
        BIO_free(b);
        ERR_clear_error();
        if (n == 0)
            throw std::runtime_error("no PEM certificates in the CA file " + caFile);
    }
    SSL_CTX_set_verify(ctx->get(), SSL_VERIFY_PEER, nullptr);
    return ctx;
}

Response fetch(const Request &request, const Authorizer &authorize, SSL_CTX *trust, Cancel *cancel) {
    blockSigpipe();
    const auto deadline = Clock::now() + std::chrono::milliseconds(request.timeoutMs);
    Request q = request;
    Url url = request.url;
    Response r;
    for (int hop = 0;; ++hop) {
        const AllowEntry *entry = authorize ? authorize(url) : nullptr;
        if (!entry) {
            r = Response{};
            r.url = url.text();
            r.code = hop == 0 ? "blocked" : "redirect_blocked";
            r.error = (hop == 0 ? "" : "the redirect to ") + url.origin() + url.path() + " is not in the operator's [http] allow list";
            r.redirects = hop;
            return r;
        }
        r = once(q, url, *entry, trust, deadline, cancel);
        r.redirects = hop;
        const bool redirect = r.code.empty() && (r.status == 301 || r.status == 302 || r.status == 303 || r.status == 307 || r.status == 308);
        if (!redirect || hop >= q.maxRedirects)
            return r;
        std::string location;
        for (const auto &h : r.headers)
            if (h.name == "location")
                location = h.value;
        if (location.empty())
            return r;
        std::string why;
        auto next = resolveLocation(url, location, &why);
        if (!next) {
            r.code = "protocol";
            r.error = "invalid redirect Location: " + why;
            return r;
        }
        if (url.https() && !next->https()) {
            r.code = "redirect_blocked";
            r.error = "a redirect from https:// to http:// is refused";
            return r;
        }
        // 303, and 301/302 after a POST, continue as GET without a body (what browsers do).
        if (r.status == 303 || ((r.status == 301 || r.status == 302) && q.method == "POST")) {
            if (q.method != "HEAD")
                q.method = "GET";
            q.body.clear();
            q.hasBody = false;
            std::erase_if(q.headers, [](const Header &h) { return lower(h.name) == "content-type"; });
        }
        if (next->origin() != url.origin()) {
            std::set<std::string> drop(q.sensitive.begin(), q.sensitive.end());
            drop.insert({"authorization", "cookie"});
            std::erase_if(q.headers, [&](const Header &h) { return drop.contains(lower(h.name)); });
        }
        url = std::move(*next);
    }
}

} // namespace sixm::httpout
