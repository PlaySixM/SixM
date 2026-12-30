#pragma once
#include "networking/record_counts.hpp"
#include <algorithm>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "shared/socket_compat.hpp"
typedef struct ssl_st SSL;
namespace sixm::tls {
class Context;
}
namespace sixm::net {
struct Runtime {
    Runtime();
    ~Runtime();
};
class Socket {
  public:
    SOCKET fd{INVALID_SOCKET};
    explicit Socket(SOCKET s = INVALID_SOCKET) : fd(s) {}
    ~Socket();
    Socket(Socket &&s) noexcept;
    Socket &operator=(Socket &&s) noexcept;
};
Socket listen(unsigned port, const std::string &address = "127.0.0.1");
unsigned port(const Socket &);
Socket connect(unsigned port, const std::string &address = "127.0.0.1", unsigned timeoutMs = 0);
std::optional<Socket> accept(const Socket &);
/// The peer's IP address ("" when unknown); an IPv4 peer of a dual-stack socket as IPv4, an IPv6 peer as its /64.
std::string peerAddress(const Socket &);
/// Length-prefixed frames over a socket, optionally inside TLS (A011).
///   * no context: plain TCP (as before);
///   * client context: TLS from the first byte; frames wait until the handshake is done and
///     the server is verified against the pin or CA (a mismatch throws, nothing is sent);
///   * server context: the first bytes decide: a TLS ClientHello (16 03) starts TLS, anything
///     else stays plain. The game layer decides what a plain connection may do (secure()).
class Stream {
    struct Pending {
        Bytes frame;
        Id key;
    };
    enum class Mode { plain, sniff, handshake, tls };
    Socket socket;
    Bytes input;
    std::deque<Pending> output;
    // 0.2.41.1: flush() moves the queued frames (up to batchBytes) into one buffer and hands it to the socket in one
    // write: one TLS record and, with TCP_NODELAY, one segment per flush instead of one per frame. Frames in `wire`
    // are committed (OpenSSL retries a write with the same bytes); frames still in `output` can be replaced.
    static constexpr size_t batchBytes = 16384;
    Bytes wire;
    std::vector<size_t> wireFrames;  // record sizes in `wire`, counted when the whole buffer has gone
    size_t sent{};                   // bytes of `wire` already written
    std::shared_ptr<tls::Context> context;
    SSL *ssl{};
    Mode mode{Mode::plain};
    bool verified_{};
    std::string peerPin_;
    bool heard_{};
    bool advance();  // drives sniffing and the handshake; true once frames can flow
    int readSome(unsigned char *buf, int n);
    int writeSome(const unsigned char *data, int n);

  public:
    explicit Stream(Socket s) : socket(std::move(s)) {}
    Stream(Socket s, std::shared_ptr<tls::Context> tls);
    ~Stream();
    Stream(const Stream &) = delete;
    Stream &operator=(const Stream &) = delete;
    bool eof{};
    std::vector<Bytes> receive();
    void enqueue(Bytes payload, Id replaceKey = 0);
    void flush(RecordCounts *completed = nullptr);
    bool drained() const { return output.empty() && wire.empty(); }
    size_t queuedBytes() const {
        size_t n = wire.size() - sent;
        for (const auto &p : output) n += p.frame.size();
        return n;
    }
    size_t queuedRecords() const { return output.size() + wireFrames.size(); }
    /// The connection runs inside TLS (handshake complete).
    bool secure() const { return mode == Mode::tls; }
    /// The peer has sent something, the first bytes of a TLS handshake included.
    bool heard() const { return heard_; }
    /// Client: the server matched the required pin or chained to a trusted CA.
    bool verified() const { return verified_; }
    /// The pin of the peer's certificate ("sha256/..."), once the handshake is done.
    const std::string &peerPin() const { return peerPin_; }
};
} // namespace sixm::net
