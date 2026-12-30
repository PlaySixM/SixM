// A game client's join on the wire, without a game (tests/join-spawn.py): logs in with a synthetic account, makes a
// character, waits for the server's spawn offer, reports the character ready exactly there and says what it was told.
//
//   join-peer <port> <account> <model> [stay ms] [burst | flood]
//
// burst: once in the world its game goes away (held), 250 inputs arrive at once, as after a stalled line, and it comes back.
// flood: held, it sends 1,200 inputs a second without end, and says when the server closed it.
// It asks for verified spawn placement (spawnTargetCapability), which sixm-client only does for a live game.
#include "networking/tcp.hpp"
#include "protocol/codec.hpp"
#include <chrono>
#include <iostream>
#include <regex>
#include <stdexcept>
#include <string>
#include <thread>

using namespace sixm;
namespace {
double nowMs() { return std::chrono::duration<double, std::milli>(Clock::now().time_since_epoch()).count(); }
std::string field(const std::string &text, const std::string &key) {
    std::smatch m;
    return std::regex_search(text, m, std::regex("\"" + key + "\":\"?([-0-9.]+)")) ? m[1].str() : std::string("0");
}
} // namespace

static double floodAt = 0;  // when the flood began
int main(int argc, char **argv) try {
    if (argc < 4) throw std::runtime_error("usage: join-peer <port> <account> <model> [stay ms] [burst | flood]");
    const std::string account = argv[2], model = argv[3];
    const double stay = argc > 4 ? std::stod(argv[4]) : 0;
    const std::string held = argc > 5 ? argv[5] : "";
    net::Runtime runtime;
    net::Stream io(net::connect(unsigned(std::stoul(argv[1]))));
    Message hello{Kind::hello};
    hello.major = majorVersion;
    hello.minor = minorVersion;
    hello.caps = markerCapability | spatialCapability | playerTagCapability | jumpCapability | gameplayCapability | runtimeReadyCapability | spawnTargetCapability;
    io.enqueue(encode(hello));
    Message welcome{};
    Id request = 0;
    const auto send = [&](Kind kind, const std::string &text) {
        Message m{kind};
        m.session = welcome.session;
        m.request = ++request;
        m.text = text;
        io.enqueue(encode(m));
    };
    Id sequence = 0;
    const auto inputs = [&](int count) {
        for (int i = 0; i < count; ++i) {
            Message m{Kind::intent};
            m.session = welcome.session, m.entity = welcome.entity, m.grant = welcome.grant;
            m.sequence = ++sequence, m.stamp = 1 + sequence;
            m.frameId = welcome.frameId, m.frameEpoch = welcome.frameEpoch;
            io.enqueue(encode(m));
        }
    };
    double leaveAt = 0, retryAt = 0, heldAt = 0;
    std::string ready, back, suspend;
    for (const double end = nowMs() + 25000; nowMs() < end;) {
        io.flush();
        for (auto &bytes : io.receive()) {
            const auto m = decode(bytes);
            if (m.kind == Kind::reject && floodAt) throw std::runtime_error("reject");
            if (m.kind == Kind::reject) throw std::runtime_error("rejected by the server: " + std::to_string(m.reason));
            if (m.kind == Kind::welcome) {
                welcome = m;
                Message accept{Kind::accept};
                accept.session = m.session;
                io.enqueue(encode(accept));
            } else if (m.kind == Kind::baselineEnd) {
                Message ack = m;
                ack.kind = Kind::ack;
                io.enqueue(encode(ack));
            } else if (m.kind == Kind::ready) {
                send(Kind::login, "synthetic:" + account);
                send(Kind::command, "ui {\"id\":1,\"method\":\"characters.create\",\"params\":{\"name\":\"" + account +
                                        " Walker\",\"appearance\":{\"schema\":2,\"model\":\"" + model + "\"}}}");
            } else if (m.kind == Kind::notice) {
                if (m.text.find("\"session.spawn_target\"") != std::string::npos) {
                    std::cout << m.text << std::endl;
                    ready = "runtime-ready " + field(m.text, "selection") + " " + model + " " + field(m.text, "frame") + " " + field(m.text, "epoch") +
                            " " + field(m.text, "x") + " " + field(m.text, "y") + " " + field(m.text, "z") + " " + field(m.text, "heading");
                    retryAt = nowMs();
                    back = ready;
                    suspend = "runtime-suspend " + field(m.text, "selection") + " " + field(m.text, "frame") + " " + field(m.text, "epoch");
                } else if (m.text.find("\"session.spawned\"") != std::string::npos) {
                    std::cout << m.text << std::endl;
                    ready.clear();
                    leaveAt = nowMs() + stay;
                    if (!held.empty() && !suspend.empty()) {
                        send(Kind::command, suspend);
                        suspend.clear();
                        heldAt = nowMs() + 500;  // the server holds the player at its next tick
                        leaveAt = 0;
                    }
                }
            } else if (m.kind == Kind::result)
                std::cerr << m.text << std::endl;
        }
        if (heldAt && nowMs() >= heldAt) {
            if (held == "burst") {
                inputs(250);
                ready = back;
                retryAt = nowMs() + 1500;  // still held for a while: the connection has to outlive the burst
                heldAt = 0;
            } else {
                if (!floodAt) floodAt = nowMs();
                inputs(120);
                heldAt = nowMs() + 100;
            }
        }
        if (io.eof) throw std::runtime_error("the server closed the connection");
        if (!ready.empty() && nowMs() >= retryAt) {  // the game reports again until it is let in
            send(Kind::command, ready);
            retryAt = nowMs() + 500;
        }
        if (leaveAt && nowMs() >= leaveAt) return 0;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    throw std::runtime_error("not in the world after 25 s");
} catch (const std::exception &e) {
    if (floodAt) {  // the reject itself may be lost: the server closes with inputs still unread
        std::cout << "{\"name\":\"closed\",\"after_ms\":" << nowMs() - floodAt << "}" << std::endl;
        return 0;
    }
    std::cerr << "join-peer: " << e.what() << '\n';
    return 1;
}
