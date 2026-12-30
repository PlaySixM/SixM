#include "networking/endpoint.hpp"
#include "networking/tcp.hpp"
#include "shared/tls.hpp"
namespace sixm::net {
#ifdef SIXM_WITH_MSIX
std::unique_ptr<Endpoint> makeMsixEndpoint(const Options &);
#endif
namespace {
class TcpConnection final : public Connection {
    std::string address;  // before the stream: taken from the socket before it moves there
    Stream stream;

  public:
    TcpConnection(Socket s, std::shared_ptr<tls::Context> tls) : address(peerAddress(s)), stream(std::move(s), std::move(tls)) {}
    std::string remoteAddress() const override { return address; }
    std::vector<Bytes> receive() override { return stream.receive(); }
    void enqueue(Bytes p, Id k) override { stream.enqueue(std::move(p), k); }
    void flush(RecordCounts *sent) override { stream.flush(sent); }
    bool ended() const override { return stream.eof; }
    bool drained() const override { return stream.drained(); }
    size_t queuedBytes() const override { return stream.queuedBytes(); }
    size_t queuedRecords() const override { return stream.queuedRecords(); }
    bool secure() const override { return stream.secure(); }
    bool heard() const override { return stream.heard(); }
    bool verified() const override { return stream.verified(); }
    std::string peerPin() const override { return stream.peerPin(); }
};
class TcpEndpoint final : public Endpoint {
    Runtime runtime;
    Socket listener;
    std::string address;
    std::shared_ptr<tls::Context> server, client; // A011

  public:
    unsigned timeoutMs{};
    TcpEndpoint(const Options &o) : address(o.address), timeoutMs(o.connectTimeoutMs) {
#ifdef SIXM_WITH_TLS
        if (!o.tlsCert.empty() || !o.tlsDir.empty())
            server = tls::serverContext({o.tlsCert, o.tlsKey, o.tlsDir, "sixm-server"});
        if (o.tls || !o.tlsPin.empty() || !o.tlsCa.empty())
            client = tls::clientContext({o.tlsPin, o.tlsCa, o.address});
#else
        if (!o.tlsCert.empty() || !o.tlsDir.empty() || o.tls || !o.tlsPin.empty() || !o.tlsCa.empty())
            throw std::runtime_error("TLS options need a build with SIXM_WITH_TLS");
#endif
    }
    std::string fingerprint() const override { return server ? server->pin() : std::string(); }
    unsigned listen(unsigned p) override {
        listener = net::listen(p, address);
        return port(listener);
    }
    std::unique_ptr<Connection> connect(unsigned p) override {
        return std::make_unique<TcpConnection>(net::connect(p, address, timeoutMs), client);
    }
    void poll() override {}
    std::unique_ptr<Connection> accept() override {
        if (auto s = net::accept(listener))
            return std::make_unique<TcpConnection>(std::move(*s), server);
        return {};
    }
    void finish() override {}
};
} // namespace
std::unique_ptr<Endpoint> makeEndpoint(const Options &options) {
    if (options.address.empty())
        throw std::runtime_error("address cannot be empty");
    if (options.backend == "tcp") {
        if (!options.pin.empty() || !options.thumbprint.empty() || options.developmentCertificate ||
            !options.tokenFile.empty())
            throw std::runtime_error("security options require MSix");
        return std::make_unique<TcpEndpoint>(options);
    }
#ifdef SIXM_WITH_MSIX
    if (options.backend == "msix") {
        if (options.tls || !options.tlsPin.empty() || !options.tlsCa.empty() || !options.tlsDir.empty() || !options.tlsCert.empty() || !options.tlsKey.empty())
            throw std::runtime_error("TCP TLS options do not configure MSix certificate verification");
        return makeMsixEndpoint(options);
    }
#endif
    throw std::runtime_error("unavailable transport: " + options.backend);
}
} // namespace sixm::net
