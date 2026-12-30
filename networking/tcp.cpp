#include "networking/tcp.hpp"
#ifdef SIXM_WITH_TLS
#include "shared/tls.hpp"
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#endif
#include <algorithm>
#include <cstring>
#include <utility>
#include <stdexcept>
#include <string>
namespace sixm::net {
namespace {
void require(bool ok) {
    if (!ok)
        throw std::runtime_error("socket error " + std::to_string(sock::lastError()));
}
bool blocked() { return sock::wouldBlock(sock::lastError()); }
bool connectionLost() { return sock::connectionLost(sock::lastError()); }
sockaddr_in endpoint(unsigned p, const std::string &address) {
    sockaddr_in a{};
    a.sin_family = AF_INET;
    if (inet_pton(AF_INET, address.c_str(), &a.sin_addr) != 1)
        throw std::runtime_error("TCP requires a numeric IPv4 address");
    a.sin_port = htons(static_cast<u_short>(p));
    return a;
}
void configure(Socket &s) {
    require(sock::setNonBlocking(s.fd, true));
    int yes = 1;
    require(setsockopt(s.fd, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&yes),
                       sizeof yes) == 0);
}
Socket create() {
    Socket s(::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    require(s.fd != INVALID_SOCKET);
    return s;
}
} // namespace
Runtime::Runtime() {
#if defined(_WIN32)
    WSADATA data{};
    require(WSAStartup(MAKEWORD(2, 2), &data) == 0);
#endif
}
Runtime::~Runtime() {
#if defined(_WIN32)
    WSACleanup();
#endif
}
Socket::~Socket() {
    if (fd != INVALID_SOCKET)
        sock::close(fd);
}
Socket::Socket(Socket &&s) noexcept : fd(std::exchange(s.fd, INVALID_SOCKET)) {}
Socket &Socket::operator=(Socket &&s) noexcept {
    std::swap(fd, s.fd);
    return *this;
}
Socket listen(unsigned p, const std::string &address) {
    auto s = create();
    auto a = endpoint(p, address);
    sock::prepareListener(s.fd);
    require(bind(s.fd, reinterpret_cast<sockaddr *>(&a), sizeof a) == 0);
    require(::listen(s.fd, 128) == 0);  // 0.2.43 world-sync: 64 players joining at once (a restart) fit the backlog
    configure(s);
    return s;
}
std::string peerAddress(const Socket &s) {
    sockaddr_storage a{};
    socklen_t len = sizeof a;
    if (getpeername(s.fd, reinterpret_cast<sockaddr *>(&a), &len) != 0) return {};
    char text[INET6_ADDRSTRLEN]{};
    if (a.ss_family == AF_INET) {
        const auto *v4 = reinterpret_cast<const sockaddr_in *>(&a);
        return inet_ntop(AF_INET, &v4->sin_addr, text, sizeof text) ? std::string(text) : std::string();
    }
    if (a.ss_family == AF_INET6) {
        const auto *v6 = reinterpret_cast<const sockaddr_in6 *>(&a);
        const auto *b = reinterpret_cast<const unsigned char *>(&v6->sin6_addr);
        static constexpr unsigned char mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
        if (std::equal(b, b + 12, mapped)) {  // an IPv4 peer of a dual-stack socket
            in_addr v4{};
            std::memcpy(&v4, b + 12, 4);
            return inet_ntop(AF_INET, &v4, text, sizeof text) ? std::string(text) : std::string();
        }
        in6_addr prefix{};  // one subscriber holds a whole /64: count it as one address
        std::memcpy(&prefix, b, 8);
        if (!inet_ntop(AF_INET6, &prefix, text, sizeof text)) return {};
        return std::string(text) + "/64";
    }
    return {};
}
unsigned port(const Socket &s) {
    sockaddr_in a{};
    socklen_t n = sizeof a;
    require(getsockname(s.fd, reinterpret_cast<sockaddr *>(&a), &n) == 0);
    return ntohs(a.sin_port);
}
Socket connect(unsigned p, const std::string &address, unsigned timeoutMs) {
    auto s = create();
    auto a = endpoint(p, address);
    if (!timeoutMs) {
        require(::connect(s.fd, reinterpret_cast<sockaddr *>(&a), sizeof a) == 0);
        configure(s);
        return s;
    }
    // Bounded connect: non-blocking, then wait for writability or an error.
    configure(s);
    if (::connect(s.fd, reinterpret_cast<sockaddr *>(&a), sizeof a) != 0) {
        if (!sock::connectPending(sock::lastError()))
            throw std::runtime_error("connection refused");
        fd_set writable, failed;
        FD_ZERO(&writable);
        FD_ZERO(&failed);
        FD_SET(s.fd, &writable);
        FD_SET(s.fd, &failed);
        timeval tv{static_cast<long>(timeoutMs / 1000), static_cast<long>(timeoutMs % 1000) * 1000};
        const int n = select(sock::nfds(s.fd), nullptr, &writable, &failed, &tv);
        if (n == 0)
            throw std::runtime_error("status query timed out");
        // Windows reports a failed connect in the exception set; POSIX makes the socket
        // writable and leaves the result in SO_ERROR.
        int error = 0;
        socklen_t len = sizeof error;
        getsockopt(s.fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&error), &len);
        if (n < 0 || FD_ISSET(s.fd, &failed) || error != 0)
            throw std::runtime_error("connection refused");
    }
    return s;
}
std::optional<Socket> accept(const Socket &listener) {
    Socket s(::accept(listener.fd, nullptr, nullptr));
    if (s.fd == INVALID_SOCKET && blocked())
        return {};
    require(s.fd != INVALID_SOCKET);
    configure(s);
    return s;
}
// ---- TLS (A011) ----------------------------------------------------------------------------
#ifdef SIXM_WITH_TLS
namespace {
bool isIpAddress(const std::string &host) {
    in_addr a4{};
    in6_addr a6{};
    return inet_pton(AF_INET, host.c_str(), &a4) == 1 || inet_pton(AF_INET6, host.c_str(), &a6) == 1;
}
} // namespace
Stream::Stream(Socket s, std::shared_ptr<tls::Context> tls) : socket(std::move(s)), context(std::move(tls)) {
    if (!context)
        return;
    if (context->server()) {
        mode = Mode::sniff;
        return;
    }
    ssl = SSL_new(context->get());
    if (!ssl)
        throw std::runtime_error("TLS: " + tls::lastError());
    SSL_set_fd(ssl, static_cast<int>(socket.fd));
    SSL_set_connect_state(ssl);
    const auto &cfg = context->client();
    if (!cfg.host.empty() && !isIpAddress(cfg.host))
        SSL_set_tlsext_host_name(ssl, cfg.host.c_str());
    if (!cfg.ca.empty() && !cfg.host.empty()) {
        // The certificate must name the address the client dialled.
        if (isIpAddress(cfg.host))
            X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(ssl), cfg.host.c_str());
        else
            SSL_set1_host(ssl, cfg.host.c_str());
    }
    mode = Mode::handshake;
}
Stream::~Stream() {
    if (ssl) {
        if (mode == Mode::tls)
            SSL_shutdown(ssl); // best effort close_notify; never waits
        SSL_free(ssl);
    }
}
bool Stream::advance() {
    if (mode == Mode::plain || mode == Mode::tls)
        return true;
    if (mode == Mode::sniff) {
        unsigned char head[2];
        const int n = static_cast<int>(recv(socket.fd, reinterpret_cast<char *>(head), 2, MSG_PEEK));
        if (n == 0 || (n < 0 && connectionLost())) {
            eof = true;
            return false;
        }
        if (n < 0) {
            require(blocked());
            return false;
        }
        heard_ = true;
        if (n < 2 && head[0] == 0x16)
            return false; // wait for the second byte
        if (head[0] != 0x16 || (n == 2 && head[1] != 0x03)) {
            mode = Mode::plain; // a SixM frame: its length is far below 0x0316
            return true;
        }
        ssl = SSL_new(context->get());
        if (!ssl)
            throw std::runtime_error("TLS: " + tls::lastError());
        SSL_set_fd(ssl, static_cast<int>(socket.fd));
        SSL_set_accept_state(ssl);
        mode = Mode::handshake;
    }
    // OpenSSL reports errors through a per-thread queue: anything left there by other code on this
    // thread (a failed signature check, say) would turn "no data yet" into a fatal error.
    ERR_clear_error();
    const int r = SSL_do_handshake(ssl);
    if (r == 1) {
        peerPin_ = tls::peerPin(ssl);
        if (!context->server()) {
            const auto &cfg = context->client();
            if (!cfg.pin.empty() && peerPin_ != cfg.pin)
                throw std::runtime_error("TLS: the server's key " + peerPin_ + " does not match the pin " + cfg.pin);
            if (!cfg.ca.empty() && SSL_get_verify_result(ssl) != X509_V_OK)
                throw std::runtime_error(std::string("TLS: the server's certificate is not trusted: ") +
                                         X509_verify_cert_error_string(SSL_get_verify_result(ssl)));
            verified_ = !cfg.pin.empty() || !cfg.ca.empty();
        }
        mode = Mode::tls;
        return true;
    }
    const int e = SSL_get_error(ssl, r);
    if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE)
        return false;
    if ((e == SSL_ERROR_SYSCALL || e == SSL_ERROR_ZERO_RETURN) && ERR_peek_error() == 0) {
        eof = true; // the peer went away during the handshake
        return false;
    }
    throw ProtocolError("TLS handshake failed: " + tls::lastError());
}
int Stream::readSome(unsigned char *buf, int n) {
    if (!ssl) {
        const int r = static_cast<int>(recv(socket.fd, reinterpret_cast<char *>(buf), n, 0));
        if (r < 0 && connectionLost())
            return -2; // reset: what was buffered is dropped, as before A011
        if (r < 0) {
            require(blocked());
            return -1;
        }
        heard_ = heard_ || r > 0;
        return r;
    }
    ERR_clear_error();
    const int r = SSL_read(ssl, buf, n);
    if (r > 0)
        return r;
    const int e = SSL_get_error(ssl, r);
    if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE)
        return -1;
    if (e == SSL_ERROR_ZERO_RETURN || (e == SSL_ERROR_SYSCALL && ERR_peek_error() == 0))
        return 0;
    throw ProtocolError("TLS read failed: " + tls::lastError());
}
int Stream::writeSome(const unsigned char *data, int n) {
    if (!ssl) {
        const int r = static_cast<int>(send(socket.fd, reinterpret_cast<const char *>(data), n, sock::sendFlags));
        if (r < 0 && connectionLost())
            throw std::runtime_error("connection closed while sending");
        if (r < 0 && blocked())
            return -1;
        require(r > 0);
        return r;
    }
    ERR_clear_error();
    const int r = SSL_write(ssl, data, n);
    if (r > 0)
        return r;
    const int e = SSL_get_error(ssl, r);
    if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE)
        return -1;
    throw std::runtime_error("connection closed while sending (TLS): " + tls::lastError());
}
#else
Stream::Stream(Socket s, std::shared_ptr<tls::Context> tls) : socket(std::move(s)) {
    if (tls)
        throw std::runtime_error("this build has no TLS support (SIXM_WITH_TLS)");
}
Stream::~Stream() = default;
bool Stream::advance() { return true; }
int Stream::readSome(unsigned char *buf, int n) {
    const int r = static_cast<int>(recv(socket.fd, reinterpret_cast<char *>(buf), n, 0));
    if (r < 0 && connectionLost())
        return -2;
    if (r < 0) {
        require(blocked());
        return -1;
    }
    return r;
}
int Stream::writeSome(const unsigned char *data, int n) {
    const int r = static_cast<int>(send(socket.fd, reinterpret_cast<const char *>(data), n, sock::sendFlags));
    if (r < 0 && connectionLost())
        throw std::runtime_error("connection closed while sending");
    if (r < 0 && blocked())
        return -1;
    require(r > 0);
    return r;
}
#endif

std::vector<Bytes> Stream::receive() {
    if (!advance())
        return {};
    unsigned char buf[4096];
    // TLS keeps decrypted bytes inside the session: read until it has nothing more.
    for (int round = 0; round < (ssl ? 64 : 1); ++round) {
        const int n = readSome(buf, sizeof buf);
        if (n == -2) {
            eof = true;
            input.clear();
            return {};
        }
        if (n == 0) {
            eof = true;
            break;
        }
        if (n < 0)
            break;
        input.append(buf, n);
    }
    size_t cursor = 0;
    std::vector<Bytes> frames;
    while (input.size() - cursor >= 4) {
        uint32_t len{};
        for (unsigned i = 0; i < 4; ++i)
            len |= uint32_t(input[cursor + i]) << (8 * i);
        if (!len || len > 65536)
            throw ProtocolError("invalid frame length");
        if (input.size() - cursor - 4 < len)
            break;
        frames.push_back(input.substr(cursor + 4, len));
        cursor += 4 + len;
    }
    input.erase(0, cursor);
    if (eof && !input.empty())
        throw ProtocolError("partial frame on close");
    return frames;
}
void Stream::enqueue(Bytes payload, Id key) {
    if (payload.empty() || payload.size() > 65536)
        throw std::runtime_error("invalid outgoing length");
    Bytes frame;
    for (unsigned i = 0; i < 4; ++i)
        frame.push_back(static_cast<unsigned char>(payload.size() >> (8 * i)));
    frame += payload;
    // Never cross a reliable control barrier. Frames already in the write buffer are no longer in `output`.
    if (key)
        for (auto it = output.rbegin(); it != output.rend() && it->key; ++it) {
            if (it->key == key) {
                it->frame = std::move(frame);
                return;
            }
        }
    // 0.2.43 world-sync (64 players): 1024 frames (was 256). 64 players joining in one place queue every enter at once;
    // 47 of 64 stand-in clients were dropped here in a burst while their reads lagged a moment.
    if (output.size() >= 1024)
        throw std::runtime_error("output queue full");
    output.push_back({std::move(frame), key});
}
void Stream::flush(RecordCounts *completed) {
    if (!advance())
        return; // nothing leaves before the handshake (and the pin check) is done
    for (;;) {
        if (wire.empty()) {
            if (output.empty())
                return;
            // Batch whole frames; a single frame larger than the batch goes alone.
            while (!output.empty() && (wire.empty() || wire.size() + output.front().frame.size() <= batchBytes)) {
                wireFrames.push_back(output.front().frame.size() - 4);
                wire += output.front().frame;
                output.pop_front();
            }
            sent = 0;
        }
        const int n = writeSome(wire.data() + sent, static_cast<int>(wire.size() - sent));
        if (n < 0)
            return; // TLS: the retry passes the same remaining bytes (wire is unchanged until it has gone)
        if (completed)
            ++completed->writes;
        sent += n;
        if (sent < wire.size())
            continue;
        if (completed)
            for (auto size : wireFrames)
                completed->record(size);
        wire.clear();
        wireFrames.clear();
        sent = 0;
    }
}
} // namespace sixm::net
