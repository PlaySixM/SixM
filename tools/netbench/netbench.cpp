// sixm-netbench (0.2.41.1): synthetic players against a running sixm-server, to measure what the server sends.
//
//   sixm-netbench --port P [--clients 6] [--seconds 20] [--tls 1] [--speed 5] [--status-every-ms 0]
//
// Each synthetic player joins like a game client (hello, accept, baseline ack; spatial, player-tag and jump
// capabilities), then walks a circle of about 10 m around the spawn, sending an intent every 50 ms as the game client
// does. Every connection runs through an in-process relay that counts the bytes and TLS records the server writes, so
// the figures include TLS framing. Printed at the end, one JSON line ("netbench"):
//   payload_bytes_per_s   SixM frames (4-byte length + record) per player per second
//   wire_bytes_per_s      TLS bytes on the connection (records, headers and tags) per player per second
//   tls_records_per_s     TLS records the server wrote per player per second
//   remote_pose_hz        pose records per second for each other player in view
//   interval_ms_*         time between two poses of the same remote player (p50, p95, p99, max)
//   late_ms_*             arrival lateness: (arrival - tick time) above the earliest arrival seen on that connection
//   self_pose_hz          pose records per second of the player's own entity
// --status-every-ms N also runs a server-list status query (new TLS connection, info, status) every N ms while
// measuring, as launchers do, and reports how many answered and their round trip (status_*).
#include "networking/tcp.hpp"
#include "protocol/codec.hpp"
#ifdef SIXM_WITH_TLS
#include "shared/tls.hpp"
#endif
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#if defined(_WIN32)
#include <timeapi.h>
#pragma comment(lib, "winmm.lib")
#endif

using namespace sixm;
namespace {
double nowMs() { return std::chrono::duration<double, std::milli>(Clock::now().time_since_epoch()).count(); }

/// Counts the bytes and TLS records of one direction of a relayed connection.
struct RecordCounter {
    unsigned char header[5]{};
    size_t have{}, remaining{};
    std::uint64_t bytes{}, records{};
    void feed(const unsigned char *p, size_t n) {
        bytes += n;
        while (n) {
            if (remaining) {
                const size_t k = (std::min)(remaining, n);
                remaining -= k;
                p += k;
                n -= k;
                continue;
            }
            header[have++] = *p++;
            --n;
            if (have == 5) {
                ++records;
                remaining = (size_t(header[3]) << 8) | header[4];
                have = 0;
            }
        }
    }
};

/// A pass-through between a bench client and the server (non-blocking both ways).
struct Relay {
    net::Socket down, up;
    Bytes toDown, toUp;
    RecordCounter fromServer;
    bool closed{};
    static bool pump(net::Socket &from, Bytes &into, RecordCounter *count, bool &closed) {
        unsigned char buf[16384];
        bool any = false;
        for (;;) {
            const int n = static_cast<int>(recv(from.fd, reinterpret_cast<char *>(buf), sizeof buf, 0));
            if (n > 0) {
                into.append(buf, size_t(n));
                if (count) count->feed(buf, size_t(n));
                any = true;
                continue;
            }
            if (n == 0 || !sock::wouldBlock(sock::lastError())) closed = true;
            return any;
        }
    }
    static void drain(net::Socket &to, Bytes &from, bool &closed) {
        while (!from.empty()) {
            const int n = static_cast<int>(send(to.fd, reinterpret_cast<const char *>(from.data()), static_cast<int>(from.size()), sock::sendFlags));
            if (n <= 0) {
                if (!sock::wouldBlock(sock::lastError())) closed = true;
                return;
            }
            from.erase(0, size_t(n));
        }
    }
    void step() {
        if (closed) return;
        pump(up, toDown, &fromServer, closed);
        pump(down, toUp, nullptr, closed);
        drain(down, toDown, closed);
        drain(up, toUp, closed);
    }
};

struct Stats {
    std::vector<double> intervals, late;
};

struct Player {
    std::unique_ptr<net::Stream> io;
    Message welcome{};
    enum class Phase { welcome, baseline, ready, active } phase{Phase::welcome};
    Id seq{};
    double nextInput{}, joined{};
    double angle{};
    std::uint64_t payload{}, frames{}, selfPoses{};
    std::map<Id, double> lastPose;      // remote entity -> arrival of its last pose (ms)
    std::map<Id, std::uint64_t> poses;  // remote entity -> poses received while measuring
    double minOffset = 1e300;
    std::vector<double> offsets;
};

void check(bool ok, const char *what) {
    if (!ok) throw std::runtime_error(what);
}
double percentile(std::vector<double> v, double q) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[std::min(v.size() - 1, size_t(q * double(v.size() - 1) + 0.5))];
}
} // namespace

int main(int argc, char **argv) try {
    unsigned port = 0, clients = 6, seconds = 20, warmupMs = 3000;
    bool useTls = true;
    float speed = 5;
    unsigned statusEveryMs = 0;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string key = argv[i];
        const unsigned long v = std::strtoul(argv[i + 1], nullptr, 10);
        if (key == "--port") port = unsigned(v);
        else if (key == "--clients") clients = unsigned(v);
        else if (key == "--seconds") seconds = unsigned(v);
        else if (key == "--tls") useTls = v != 0;
        else if (key == "--warmup-ms") warmupMs = unsigned(v);
        else if (key == "--speed") speed = float(std::strtod(argv[i + 1], nullptr));
        else if (key == "--status-every-ms") statusEveryMs = unsigned(v);
        else throw std::runtime_error("unknown option " + key);
    }
    check(port && clients && clients <= 64 && seconds, "usage: sixm-netbench --port P [--clients N] [--seconds S] [--tls 0|1]");
#if defined(_WIN32)
    timeBeginPeriod(1);
#endif
    net::Runtime runtime;
    std::shared_ptr<tls::Context> context;
#ifdef SIXM_WITH_TLS
    if (useTls) context = tls::clientContext({});
#else
    check(!useTls, "this build has no TLS: pass --tls 0");
#endif
    auto listener = net::listen(0);
    const unsigned relayPort = net::port(listener);
    std::vector<std::unique_ptr<Relay>> relays;
    std::vector<Player> players(clients);
    for (unsigned i = 0; i < clients; ++i) {
        auto client = net::connect(relayPort);
        std::optional<net::Socket> accepted;
        for (int tries = 0; !accepted && tries < 1000; ++tries) {
            accepted = net::accept(listener);
            if (!accepted) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(accepted.has_value(), "relay accept");
        auto relay = std::make_unique<Relay>();
        relay->down = std::move(*accepted);
        relay->up = net::connect(port);
        relays.push_back(std::move(relay));
        players[i].io = std::make_unique<net::Stream>(std::move(client), context);
        players[i].angle = 6.2831853 * i / clients;
        Message hello{Kind::hello};
        hello.major = majorVersion;
        hello.minor = minorVersion;
        hello.caps = markerCapability | spatialCapability | playerTagCapability | jumpCapability;
        players[i].io->enqueue(encode(hello));
    }
    const double start = nowMs();
    double measureFrom = 0, measureTo = 0;
    Stats stats;
    struct Query {
        std::unique_ptr<net::Stream> io;
        double started{};
    };
    std::vector<Query> queries;
    std::vector<double> statusMs;
    unsigned statusFailed = 0;
    double nextQuery = 0;
    std::uint64_t wireAtStart = 0, recordsAtStart = 0, payloadAtStart = 0, framesAtStart = 0, selfAtStart = 0;
    for (;;) {
        const double now = nowMs();
        for (auto &r : relays) r->step();
        bool allActive = true;
        for (auto &p : players) {
            p.io->flush();
            for (auto &bytes : p.io->receive()) {
                const auto m = decode(bytes);
                const bool measuring = measureFrom && now >= measureFrom;
                p.payload += bytes.size() + 4;
                ++p.frames;
                check(m.kind != Kind::reject, "rejected by the server");
                if (p.phase == Player::Phase::welcome) {
                    check(m.kind == Kind::welcome, "expected welcome");
                    p.welcome = m;
                    Message accept{Kind::accept};
                    accept.session = m.session;
                    p.io->enqueue(encode(accept));
                    p.phase = Player::Phase::baseline;
                    continue;
                }
                if (p.phase == Player::Phase::baseline) {
                    if (m.kind != Kind::baselineEnd) continue;
                    Message ack = m;
                    ack.kind = Kind::ack;
                    p.io->enqueue(encode(ack));
                    p.phase = Player::Phase::ready;
                    continue;
                }
                if (m.kind == Kind::ready) {
                    p.phase = Player::Phase::active;
                    p.joined = now;
                    continue;
                }
                if (m.kind != Kind::pose) continue;
                if (m.entity == p.welcome.entity) {
                    if (measuring) ++p.selfPoses;
                    continue;
                }
                const double offset = now - double(m.tick) * 1000.0 / double(p.welcome.hz);
                p.minOffset = (std::min)(p.minOffset, offset);
                auto last = p.lastPose.find(m.entity);
                if (measuring) {
                    ++p.poses[m.entity];
                    p.offsets.push_back(offset);
                    if (last != p.lastPose.end()) stats.intervals.push_back(now - last->second);
                }
                p.lastPose[m.entity] = now;
            }
            if (p.io->eof) throw std::runtime_error("the server closed a connection");
            if (p.phase != Player::Phase::active) {
                allActive = false;
                continue;
            }
            if (now >= p.nextInput) {
                // A circle of radius speed/omega around where the player started (omega 0.5 rad/s).
                p.angle += 0.5 * 0.05;
                Message input{Kind::intent};
                input.session = p.welcome.session;
                input.entity = p.welcome.entity;
                input.grant = p.welcome.grant;
                input.sequence = ++p.seq;
                input.stamp = Id(now - p.joined) + 1;
                input.frameId = p.welcome.frameId;
                input.frameEpoch = p.welcome.frameEpoch;
                const float unit = speed / 10;  // the server moves 10 m/s per unit of motion
                input.motion = {float(std::cos(p.angle)) * unit, float(std::sin(p.angle)) * unit, float(std::fmod(p.angle * 57.29578, 360.0) - 180), 0};
                p.io->enqueue(encode(input));
                p.nextInput = p.nextInput ? p.nextInput + 50 : now + 50;
            }
        }
        if (allActive && !measureFrom) {
            measureFrom = now + warmupMs;
            measureTo = measureFrom + seconds * 1000.0;
        }
        if (measureFrom && !wireAtStart && now >= measureFrom) {
            for (auto &r : relays) {
                wireAtStart += r->fromServer.bytes;
                recordsAtStart += r->fromServer.records;
            }
            for (auto &p : players) {
                payloadAtStart += p.payload;
                framesAtStart += p.frames;
                selfAtStart += p.selfPoses;
            }
            wireAtStart = (std::max)(wireAtStart, std::uint64_t(1));
        }
        if (statusEveryMs && measureFrom && now >= measureFrom) {
            if (now >= nextQuery) {
                nextQuery = (nextQuery ? nextQuery : now) + statusEveryMs;
                Query q{std::make_unique<net::Stream>(net::connect(port), context), now};
                Message info{Kind::info};
                info.request = Id(now);
                q.io->enqueue(encode(info));
                queries.push_back(std::move(q));
            }
            for (auto it = queries.begin(); it != queries.end();) {
                bool done = false;
                try {
                    it->io->flush();
                    for (auto &bytes : it->io->receive())
                        if (decode(bytes).kind == Kind::status) {
                            statusMs.push_back(now - it->started);
                            done = true;
                        }
                    if (!done && (it->io->eof || now - it->started > 3000)) {
                        ++statusFailed;
                        done = true;
                    }
                } catch (const std::exception &) {
                    ++statusFailed;
                    done = true;
                }
                it = done ? queries.erase(it) : std::next(it);
            }
        }
        if (measureTo && now >= measureTo) break;
        check(now - start < 30000 + warmupMs + seconds * 1000.0, "players did not join in time");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::uint64_t wire = 0, records = 0, payload = 0, frames = 0, self = 0, remotePoses = 0, remotePairs = 0;
    for (auto &r : relays) {
        wire += r->fromServer.bytes;
        records += r->fromServer.records;
    }
    for (auto &p : players) {
        payload += p.payload;
        frames += p.frames;
        self += p.selfPoses;
        for (auto &[entity, n] : p.poses) {
            remotePoses += n;
            ++remotePairs;
        }
        for (double o : p.offsets) stats.late.push_back(o - p.minOffset);
    }
    const double span = seconds * double(clients);
    std::printf("{\"event\":\"netbench\",\"clients\":%u,\"seconds\":%u,\"tls\":%s,\"payload_bytes_per_s\":%.0f,\"wire_bytes_per_s\":%.0f,"
                "\"frames_per_s\":%.1f,\"tls_records_per_s\":%.1f,\"remote_pose_hz\":%.2f,\"self_pose_hz\":%.2f,"
                "\"interval_ms_p50\":%.1f,\"interval_ms_p95\":%.1f,\"interval_ms_p99\":%.1f,\"interval_ms_max\":%.1f,"
                "\"late_ms_p50\":%.1f,\"late_ms_p95\":%.1f,\"late_ms_p99\":%.1f,\"late_ms_max\":%.1f,"
                "\"status_answered\":%zu,\"status_failed\":%u,\"status_ms_p50\":%.1f,\"status_ms_max\":%.1f}\n",
                clients, seconds, useTls ? "true" : "false", double(payload - payloadAtStart) / span,
                double(wire - wireAtStart) / span, double(frames - framesAtStart) / span, double(records - recordsAtStart) / span,
                remotePairs ? double(remotePoses) / seconds / double(remotePairs) : 0.0, double(self - selfAtStart) / span,
                percentile(stats.intervals, .5), percentile(stats.intervals, .95), percentile(stats.intervals, .99),
                percentile(stats.intervals, 1), percentile(stats.late, .5), percentile(stats.late, .95), percentile(stats.late, .99),
                percentile(stats.late, 1), statusMs.size(), statusFailed, percentile(statusMs, .5), percentile(statusMs, 1));
    for (auto &p : players) {
        Message bye{Kind::bye};
        bye.session = p.welcome.session;
        p.io->enqueue(encode(bye));
    }
    const double end = nowMs() + 500;
    while (nowMs() < end) {
        for (auto &r : relays) r->step();
        for (auto &p : players) try { p.io->flush(); (void)p.io->receive(); } catch (const std::exception &) {}
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
#if defined(_WIN32)
    timeEndPeriod(1);
#endif
    return 0;
} catch (const std::exception &e) {
    std::cerr << "netbench: " << e.what() << '\n';
    return 1;
}
