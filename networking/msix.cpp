#include "networking/endpoint.hpp"
#include <algorithm>
#include <deque>
#include <fstream>
#include <map>
#include <msix/transport/msix_transport.hpp>
#include <thread>

namespace sixm::net {
namespace mx = msix::net;
namespace {
void check(mx::Status s) {
    if (!mx::succeeded(s))
        throw std::runtime_error(std::string(mx::to_string(s)));
}
struct PeerState {
    mx::ConnectionId id;
    bool connected{}, closed{};
    std::string reason;
    std::vector<Bytes> inbox;
};
class MsixConnection final : public Connection {
    mx::Transport &transport;
    std::shared_ptr<PeerState> state;
    struct Pending {
        Bytes data;
        Id key;
    };
    std::deque<Pending> outgoing;

  public:
    MsixConnection(mx::Transport &t, std::shared_ptr<PeerState> s)
        : transport(t), state(std::move(s)) {}
    ~MsixConnection() override {
        if (!state->closed)
            (void)transport.disconnect(state->id);
    }
    std::vector<Bytes> receive() override { return std::exchange(state->inbox, {}); }
    bool ended() const override { return state->closed; }
    bool drained() const override { return outgoing.empty(); }
    size_t queuedRecords() const override { return outgoing.size(); }
    void enqueue(Bytes data, Id key) override {
        if (data.empty() || data.size() > 65536)
            throw std::runtime_error("invalid application record size");
        if (key)
            for (auto it = outgoing.rbegin(); it != outgoing.rend() && it->key; ++it) {
                if (it->key == key) {
                    it->data = std::move(data);
                    return;
                }
            }
        if (outgoing.size() >= 256)
            throw std::runtime_error("MSix application queue full");
        outgoing.push_back({std::move(data), key});
    }
    void flush(RecordCounts *sent) override {
        if (state->closed) {
            outgoing.clear();
            return;
        }
        while (!outgoing.empty()) {
            auto &data = outgoing.front().data;
            auto result = transport.send(state->id, 0, std::as_bytes(std::span(data)));
            if (result == mx::ErrorCode::QueueFull)
                break;
            check(result);
            if (sent)
                sent->record(data.size());
            outgoing.pop_front();
        }
        transport.flush();
    }
};

class MsixEndpoint final : public Endpoint,
                           private mx::ITransportHandler,
                           private mx::IConnectionValidator {
    Options options;
    std::vector<std::byte> token;
    std::map<mx::ConnectionId, std::shared_ptr<PeerState>> peers;
    std::deque<std::shared_ptr<PeerState>> incoming;
    bool stopping{};
    Id rejected{};
    std::unique_ptr<mx::Transport> transport;
    mx::ValidationDecision validate(const mx::ConnectionRequest &request) override {
        if (request.auth_token.size() == token.size()) {
            unsigned difference = 0;
            for (size_t i = 0; i < token.size(); ++i)
                difference |= std::to_integer<unsigned>(request.auth_token[i] ^ token[i]);
            if (!difference)
                return mx::ValidationDecision::accept();
        }
        ++rejected;
        return mx::ValidationDecision::reject(401);
    }
    void on_connected(mx::ConnectionId id, const mx::ConnectionInfo &info) override {
        if (info.incoming) {
            if (stopping || incoming.size() >= 32) {
                (void)transport->disconnect(id);
                return;
            }
            auto state = std::make_shared<PeerState>();
            state->id = id;
            peers.emplace(id, state);
            incoming.push_back(state);
        }
        peers.at(id)->connected = true;
    }
    void on_disconnected(mx::ConnectionId id, const mx::DisconnectInfo &info) override {
        auto it = peers.find(id);
        if (it == peers.end())
            return;
        it->second->closed = true;
        it->second->reason = std::string(mx::to_string(info.reason)) + " (" +
                             std::to_string(info.application_code) + ")";
        peers.erase(it);
    }
    void on_message(mx::ConnectionId id, mx::ChannelId channel,
                    std::span<const std::byte> bytes) override {
        auto it = peers.find(id);
        if (it == peers.end() || it->second->closed)
            return;
        auto &peer = *it->second;
        if (channel != 0 || bytes.empty() || bytes.size() > 65536 || peer.inbox.size() >= 256) {
            peer.closed = true;
            peer.inbox.clear();
            (void)transport->disconnect(id);
            return;
        }
        peer.inbox.emplace_back(reinterpret_cast<const unsigned char *>(bytes.data()), bytes.size());
    }

  public:
    explicit MsixEndpoint(const Options &opt) : options(opt) {
        mx::verify_dll_abi();
        auto version = mx::library_version();
        if (version.major != 0 || version.minor != 3 || version.patch != 1)
            throw std::runtime_error("SixM requires the pinned MSix 0.3.1 runtime");
        std::ifstream file(opt.tokenFile, std::ios::binary);
        char c;
        while (file.get(c) && token.size() <= 4096)
            token.push_back(static_cast<std::byte>(c));
        if (!file.eof() || token.empty() || token.size() > 4096)
            throw std::runtime_error("MSix requires a readable 1..4096 byte admission token file");
        mx::TransportConfig cfg;
        cfg.backend = mx::BackendKind::MsQuic;
        cfg.application_id = 0x5349584d;
        cfg.channels = {{mx::Delivery::Reliable, mx::Priority::Normal}};
        cfg.protocol_versions = {1, 1};
        cfg.max_connections = 32;
        cfg.max_connections_per_address = 32;
        cfg.max_reliable_message_size = 65536;
        cfg.security.certificate_thumbprint = opt.thumbprint;
        cfg.security.allow_ephemeral_certificate = opt.developmentCertificate;
        auto r = mx::Transport::create(cfg);
        if (!r)
            check(r.error());
        transport = std::move(r).value();
    }
    Id admissionRejections() const override { return rejected; }
    unsigned listen(unsigned p) override {
        if (options.developmentCertificate && !options.thumbprint.empty())
            throw std::runtime_error("choose one certificate source");
        transport->set_connection_validator(this);
        check(transport->listen({options.address, static_cast<uint16_t>(p)}));
        return transport->bound_port();
    }
    std::string fingerprint() const override {
        auto fp = transport->certificate_fingerprint();
        return fp ? fp->to_string() : std::string{};
    }
    std::unique_ptr<Connection> connect(unsigned port) override {
        mx::ConnectOptions opts;
        opts.auth_token = token;
        if (!options.pin.empty()) {
            auto pin = mx::CertificateFingerprint::parse(options.pin);
            if (!pin)
                check(pin.error());
            opts.identity.pinned_sha256.push_back(pin.value());
        }
        auto id = transport->connect({options.address, static_cast<uint16_t>(port)}, opts);
        if (!id)
            check(id.error());
        auto peer = std::make_shared<PeerState>();
        peer->id = id.value();
        auto connection = std::make_unique<MsixConnection>(*transport, peer);
        peers.emplace(peer->id, peer);
        auto end = millis() + 5000;
        while (!peer->connected && !peer->closed && millis() < end)
            transport->poll(*this, std::chrono::milliseconds(1));
        if (peer->closed || !peer->connected)
            throw std::runtime_error("MSix connect failed: " +
                                     (peer->closed ? peer->reason : "timeout"));
        return connection;
    }
    void poll() override { transport->poll(*this); }
    std::unique_ptr<Connection> accept() override {
        if (incoming.empty())
            return {};
        auto state = std::move(incoming.front());
        incoming.pop_front();
        return std::make_unique<MsixConnection>(*transport, std::move(state));
    }
    void finish() override {
        stopping = true;
        auto end = millis() + 1100;
        for (auto &[id, peer] : peers)
            if (!peer->closed)
                (void)transport->disconnect(id);
        while (!peers.empty() && millis() < end)
            transport->poll(*this, std::chrono::milliseconds(1));
    }
};
} // namespace
std::unique_ptr<Endpoint> makeMsixEndpoint(const Options &opt) {
    return std::make_unique<MsixEndpoint>(opt);
}
} // namespace sixm::net
