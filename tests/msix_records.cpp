#include "networking/endpoint.hpp"
#include "protocol/codec.hpp"
#include <future>
#include <iostream>
#include <msix/transport/msix_transport.hpp>
#include <thread>
using namespace sixm;
namespace mx = msix::net;

// Hold the first admission beyond SixM's deadline. Observe cleanup from the
// other end while the client endpoint is still alive and reusable.
struct DeferredAdmission : mx::IConnectionValidator, mx::ITransportHandler {
    unsigned requests{};
    mx::ValidationDecision validate(const mx::ConnectionRequest &) override {
        return ++requests == 1 ? mx::ValidationDecision::defer() : mx::ValidationDecision::accept();
    }
    void on_connected(mx::ConnectionId, const mx::ConnectionInfo &) override {}
    void on_disconnected(mx::ConnectionId, const mx::DisconnectInfo &) override {}
    void on_message(mx::ConnectionId, mx::ChannelId, std::span<const std::byte>) override {}
};

void verifyTimeoutCleanup(net::Options options) {
    DeferredAdmission handler;
    mx::TransportConfig cfg;
    cfg.backend = mx::BackendKind::MsQuic;
    cfg.application_id = 0x5349584d;
    cfg.channels = {{mx::Delivery::Reliable, mx::Priority::Normal}};
    cfg.protocol_versions = {1, 1};
    cfg.security.allow_ephemeral_certificate = true;
    cfg.timeouts.handshake = std::chrono::seconds(30);
    auto result = mx::Transport::create(cfg);
    if (!result)
        throw std::runtime_error("timeout fixture creation failed");
    auto server = std::move(result).value();
    server->set_connection_validator(&handler);
    if (!mx::succeeded(server->listen({"127.0.0.1", 0})))
        throw std::runtime_error("timeout fixture listen failed");
    options.pin = server->certificate_fingerprint().value().to_string();
    auto endpoint = net::makeEndpoint(options);
    auto port = server->bound_port();
    auto connect = [&] {
        auto attempt = std::async(std::launch::async, [&] { return endpoint->connect(port); });
        while (attempt.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
            server->poll(handler, std::chrono::milliseconds(1));
        return attempt.get();
    };
    try {
        connect();
        throw std::runtime_error("deferred handshake unexpectedly completed");
    } catch (const std::runtime_error &e) {
        if (std::string_view(e.what()) != "MSix connect failed: timeout")
            throw;
    }
    auto deadline = millis() + 2000;
    while (server->stats().pending_connections && millis() < deadline)
        server->poll(handler, std::chrono::milliseconds(1));
    if (handler.requests != 1 || server->stats().pending_connections)
        throw std::runtime_error("timed-out client retained pending server admission");
    auto retry = connect();
    if (handler.requests != 2 || server->stats().active_connections != 1)
        throw std::runtime_error("endpoint reuse after timeout failed");
    retry.reset();
    endpoint->finish();
    std::cout << "timeout released deferred admission and endpoint reconnected\n";
}

int main(int argc, char **argv) try {
    if (argc != 4)
        throw std::runtime_error("expected port, pin and token path");
    net::Options options;
    options.backend = "msix";
    options.pin = argv[2];
    options.tokenFile = argv[3];
    verifyTimeoutCleanup(options);
    auto endpoint = net::makeEndpoint(options);
    auto connect = [&]() { return endpoint->connect(number(argv[1], 1, 65535)); };
    auto wait = [&](net::Connection &peer, Kind kind) {
        auto end = millis() + 7000;
        while (millis() < end) {
            endpoint->poll();
            peer.flush();
            for (auto &bytes : peer.receive()) {
                auto m = decode(bytes);
                if (m.kind == kind)
                    return m;
                if (m.kind != Kind::pose && m.kind != Kind::enter)
                    throw std::runtime_error("unexpected probe reply");
            }
            if (peer.ended())
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        throw std::runtime_error("missing probe reply");
    };
    auto reject = [&](Bytes bytes, Reason reason) {
        auto peer = connect();
        if (!bytes.empty())
            peer->enqueue(std::move(bytes));
        if (wait(*peer, Kind::reject).reason != static_cast<Id>(reason))
            throw std::runtime_error("wrong rejection reason");
    };
    Message hello{Kind::hello};
    hello.major = 2;
    hello.caps = markerCapability;
    reject(encode(hello), Reason::version);
    hello.major = majorVersion;
    hello.caps = 0;
    reject(encode(hello), Reason::capability);
    hello.caps = markerCapability;
    hello.inventory = 1;
    reject(encode(hello), Reason::inventory);
    reject({255}, Reason::malformed);
    reject({static_cast<unsigned char>(Kind::intent)}, Reason::malformed);
    reject({}, Reason::timeout);
    auto peer = connect();
    hello.inventory = 0;
    peer->enqueue(encode(hello));
    auto welcome = wait(*peer, Kind::welcome);
    if (welcome.minor != 0)
        throw std::runtime_error("minor negotiation failed");
    Message accept{Kind::accept};
    accept.session = welcome.session;
    peer->enqueue(encode(accept));
    auto ack = wait(*peer, Kind::baselineEnd);
    ack.kind = Kind::ack;
    peer->enqueue(encode(ack));
    wait(*peer, Kind::ready);
    if (wait(*peer, Kind::reject).reason != static_cast<Id>(Reason::timeout))
        throw std::runtime_error("idle active peer");
    peer.reset();
    // Hold the application queue without flushing. Same-entity poses coalesce until a control barrier.
    peer = connect();
    auto record = encode(hello);
    for (unsigned i = 0; i < 300; ++i)
        peer->enqueue(record, 1);
    for (unsigned i = 0; i < 255; ++i)
        peer->enqueue(record);
    bool full = false;
    try {
        peer->enqueue(record, 1);
    } catch (const std::runtime_error &e) {
        full = std::string_view(e.what()) == "MSix application queue full";
    }
    if (!full || peer->drained())
        throw std::runtime_error("application backpressure bound failed");
    peer.reset();
    endpoint->finish();
    std::cout << "seven application cases and bounded coalescing passed\n";
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
