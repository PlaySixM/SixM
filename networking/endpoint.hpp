#pragma once
#include "networking/record_counts.hpp"
#include <memory>
#include <vector>

namespace sixm::net {
struct Options {
    std::string backend = "tcp", pin, thumbprint, tokenFile;
    std::string address = "127.0.0.1";
    bool developmentCertificate{};
    unsigned connectTimeoutMs{};  // 0: blocking connect (TCP)
    // A011 TLS on the TCP transport. Server: a certificate and key, or a directory for a
    // self-signed key. Client: tls on, and the server checked by pin or CA (system or a file).
    std::string tlsCert, tlsKey, tlsDir;
    bool tls{};
    std::string tlsPin, tlsCa;
};
class Connection {
  public:
    virtual ~Connection() = default;
    virtual std::vector<Bytes> receive() = 0;
    virtual void enqueue(Bytes payload, Id replaceKey = 0) = 0;
    virtual void flush(RecordCounts *sent = nullptr) = 0;
    virtual bool ended() const = 0;
    virtual bool drained() const = 0;
    /// Bytes enqueued and not yet handed to the socket (voice skips a listener that is behind).
    virtual size_t queuedBytes() const { return 0; }
    /// Records waiting (TCP refuses more than 256: voice stays well below that).
    virtual size_t queuedRecords() const { return 0; }
    /// A011: the connection runs inside TLS.
    virtual bool secure() const { return false; }
    /// A011 client: the server was verified (pin or CA) before anything was sent.
    virtual bool verified() const { return false; }
    /// A011: the pin of the peer's certificate, once known.
    virtual std::string peerPin() const { return {}; }
    /// 0.2.43 r3: the peer's IP address for per-address limits before login ("" unknown: not limited).
    virtual std::string remoteAddress() const { return {}; }
    /// The peer has sent at least one byte (true where a transport cannot tell).
    virtual bool heard() const { return true; }
};
class Endpoint {
  public:
    virtual ~Endpoint() = default;
    virtual Id admissionRejections() const { return 0; }
    virtual unsigned listen(unsigned port) = 0;
    virtual std::string fingerprint() const { return {}; }
    virtual std::unique_ptr<Connection> connect(unsigned port) = 0;
    virtual void poll() = 0;
    virtual std::unique_ptr<Connection> accept() = 0;
    virtual void finish() = 0;
};
std::unique_ptr<Endpoint> makeEndpoint(const Options &options);
} // namespace sixm::net
