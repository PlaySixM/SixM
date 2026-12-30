// sixm-worldload: players spread over the map of a running sixm-server, to measure its tick with a full shared world
// (the server's own "diagnostics" lines: tick_p95_us, slowest_world_us, slowest_views_us, slowest_population_us ...).
//
//   sixm-worldload <port> <model> <players> <seconds> [spacing m] [status queries a second]
//
// Each player logs in with a synthetic account, enters where it stands (the server needs --admission-radius 20000,
// --require-runtime-ready 1, --require-spawn-target 1, authentication = "synthetic", characters made on join
// (gameplay.characters auto_create) and no resource that sets a spawn (online.homes)), then runs at 7 m/s along its
// own street and turns round every 60 s. It takes the server's people and cars like a game (population and traffic
// capabilities), walks and drives the ones it runs eight times a second, and reports streets on an 80 m grid.
#include "networking/tcp.hpp"
#include "protocol/codec.hpp"
#include "client/npc_entities.hpp"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <map>
#include <memory>
#include <regex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace sixm;
namespace {
double nowMs() { return std::chrono::duration<double, std::milli>(Clock::now().time_since_epoch()).count(); }
std::string field(const std::string &text, const std::string &key) {
    static std::map<std::string, std::regex> cache;
    auto it = cache.find(key);
    if (it == cache.end()) it = cache.emplace(key, std::regex("\"" + key + "\":\"?([-0-9.]+)")).first;
    std::smatch m;
    return std::regex_search(text, m, it->second) ? m[1].str() : std::string("0");
}
struct Player {
    std::unique_ptr<net::Stream> io;
    std::string account, ready;
    Message welcome{};
    double x{}, y{}, z{}, retryAt{}, nextInput{}, in{}, start{};
    Id request{}, seq{}, grantVersion{};
    std::uint64_t bytes{}, frames{}, enters{}, samples{};
    bool joined{}, gone{};
    std::unique_ptr<NpcEntities> npcs;
    double nextSamples{}, nextSpots{};
    unsigned spotRound{};
};
} // namespace

int main(int argc, char **argv) try {
    if (argc < 5) throw std::runtime_error("usage: sixm-worldload <port> <model> <players> <seconds> [spacing m] [status queries a second]");
    const unsigned port = unsigned(std::stoul(argv[1])), count = unsigned(std::stoul(argv[3]));
    const std::string model = argv[2];
    const double seconds = std::stod(argv[4]), spacing = argc > 5 ? std::stod(argv[5]) : 600, queries = argc > 6 ? std::stod(argv[6]) : 0;
    const bool verbose = std::getenv("WORLDLOAD_VERBOSE") != nullptr;  // the first player's notices
    if (!verbose) std::cout.setstate(std::ios::failbit);  // NpcEntities' own lines
    net::Runtime runtime;
    std::vector<Player> players(count);
    const unsigned side = unsigned(std::ceil(std::sqrt(double(count))));
    const auto send = [](Player &p, Kind kind, const std::string &text) {
        Message m{kind};
        m.session = p.welcome.session;
        m.request = ++p.request;
        m.text = text;
        p.io->enqueue(encode(m));
    };
    std::vector<std::pair<std::unique_ptr<net::Stream>, double>> polls;
    std::uint64_t answered = 0, asked = 0;
    const double begin = nowMs(), end = begin + seconds * 1000;
    double nextPoll = begin;
    unsigned connected = 0;
    while (nowMs() < end) {
        const double now = nowMs();
        if (connected < count && now >= begin + connected * 250.0) {  // four joins a second
            auto &p = players[connected];
            p.account = "load" + std::to_string(connected);
            p.x = (double(connected % side) - side / 2.0) * spacing;
            p.y = (double(connected / side) - side / 2.0) * spacing;
            p.io = std::make_unique<net::Stream>(net::connect(port));
            Message hello{Kind::hello};
            hello.major = majorVersion;
            hello.minor = minorVersion;
            hello.caps = markerCapability | spatialCapability | playerTagCapability | jumpCapability | gameplayCapability | runtimeReadyCapability |
                         spawnTargetCapability | populationCapability | trafficCapability | spotCapability |
                         npcHandoverCapability;
            p.io->enqueue(encode(hello));
            ++connected;
        }
        for (auto &p : players) {
            if (!p.io || p.gone) continue;
            p.io->flush();
            for (auto &bytes : p.io->receive()) {
                p.bytes += bytes.size() + 4;
                ++p.frames;
                const auto m = decode(bytes);
                if (verbose && &p == &players[0] && m.kind == Kind::notice) std::cerr << m.text.substr(0, 300) << '\n';
                if (m.kind == Kind::reject) throw std::runtime_error(p.account + " rejected: " + std::to_string(m.reason));
                if (m.kind == Kind::welcome) {
                    p.welcome = m;
                    p.npcs = std::make_unique<NpcEntities>(unsigned(m.hz));
                    Message accept{Kind::accept};
                    accept.session = m.session;
                    p.io->enqueue(encode(accept));
                } else if (m.kind == Kind::baselineEnd) {
                    Message ack = m;
                    ack.kind = Kind::ack;
                    p.io->enqueue(encode(ack));
                } else if (m.kind == Kind::ready) {
                    send(p, Kind::login, "synthetic:" + p.account);
                } else if (p.npcs && p.npcs->handles(m)) {
                    p.enters += m.kind == Kind::enter;
                    p.npcs->apply(m, Id(now));
                } else if (m.kind == Kind::notice && m.text.find("\"session.spawn_target\"") != std::string::npos) {
                    p.ready = "runtime-ready " + field(m.text, "selection") + " " + model + " " + field(m.text, "frame") + " " + field(m.text, "epoch") +
                              " " + std::to_string(p.x) + " " + std::to_string(p.y) + " " + field(m.text, "z") + " 0";
                    p.z = std::stod(field(m.text, "z"));
                    p.retryAt = now;
                } else if (m.kind == Kind::notice && m.text.find("\"session.spawned\"") != std::string::npos) {
                    p.grantVersion = std::stoull(field(m.text, "movement_grant"));
                    p.ready.clear();
                    if (!p.joined) p.in = now;
                    p.joined = true;
                }
            }
            if (p.io->eof) {
                p.gone = true;
                std::cerr << p.account << ": the server closed the connection\n";
                continue;
            }
            if (!p.ready.empty() && now >= p.retryAt) {
                send(p, Kind::command, p.ready);
                p.retryAt = now + 1000;
            }
            if (p.joined && now >= p.nextInput) {
                Message input{Kind::intent};
                input.session = p.welcome.session;
                input.entity = p.welcome.entity;
                input.grant = p.grantVersion ? p.grantVersion : p.welcome.grant;
                input.sequence = ++p.seq;
                input.stamp = Id(now - p.in) + 1;
                input.frameId = p.welcome.frameId;
                input.frameEpoch = p.welcome.frameEpoch;
                const float way = std::fmod(now - p.in, 120000.0) < 60000 ? .7f : -.7f;
                input.motion = {way, 0, way > 0 ? 90.f : -90.f, 0};
                p.io->enqueue(encode(input));
                p.nextInput = p.nextInput ? p.nextInput + 50 : now + 50;
                p.x += way * .5;  // 1 is 10 m/s, for 50 ms
            }
            if (p.joined && now >= p.nextSamples) {  // the people walk and the cars drive in the game that runs them
                p.nextSamples = now + 125;
                for (const bool cars : {false, true}) {
                    Message out{Kind::ownedSamples};
                    out.session = p.welcome.session;
                    out.ownedAttitude = cars;
                    out.owned = cars ? p.npcs->drive(.125f) : p.npcs->walk(.125f);
                    if (out.owned.size() > maxOwnedSamples) out.owned.resize(maxOwnedSamples);
                    p.samples += out.owned.size();
                    if (!out.owned.empty()) p.io->enqueue(encode(out));
                }
            }
            if (p.joined && now >= p.nextSpots) {  // a grid of streets, 80 m apart: pavement, a lane and a kerb
                p.nextSpots = now + 1000;
                Message out{Kind::spotReport};
                out.session = p.welcome.session;
                for (unsigned i = 0; i < 16; ++i, ++p.spotRound) {
                    const float a = float(p.spotRound) * 2.39996f, r = 30.f + float(p.spotRound * 13 % 141);
                    const float x = float(p.x) + r * std::cos(a), y = float(p.y) + r * std::sin(a), street = std::round(y / 80) * 80;
                    const bool east = p.spotRound % 2;
                    out.spots.push_back({spotSidewalk, x, street + (east ? 9.f : -9.f), float(p.z), 0.f});
                    out.spots.push_back({spotRoad, x, street + (east ? -3.f : 3.f), float(p.z), east ? 270.f : 90.f});
                    if (i % 2) out.spots.push_back({spotKerb, x, street + (east ? -7.f : 7.f), float(p.z), east ? 270.f : 90.f});
                }
                p.io->enqueue(encode(out));
            }
        }
        if (queries > 0 && now >= nextPoll) {
            nextPoll += 1000 / queries;
            ++asked;
            polls.emplace_back(std::make_unique<net::Stream>(net::connect(port)), now);
            Message info{Kind::info};
            info.request = asked;
            polls.back().first->enqueue(encode(info));
        }
        for (auto it = polls.begin(); it != polls.end();) {
            bool done = now - it->second > 3000;
            try {
                it->first->flush();
                if (!it->first->receive().empty()) ++answered, done = true;
            } catch (const std::exception &) {
                done = true;
            }
            it = done ? polls.erase(it) : it + 1;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    std::uint64_t bytes = 0, enters = 0, samples = 0;
    std::size_t shown = 0, owned = 0;
    unsigned joined = 0, gone = 0;
    for (auto &p : players) {
        if (p.npcs)
            for (const auto &[id, n] : p.npcs->all()) ++shown, owned += n.owner;
        samples += p.samples, bytes += p.bytes, enters += p.enters, joined += p.joined, gone += p.gone;
    }
    std::printf("{\"event\":\"worldload\",\"players\":%u,\"joined\":%u,\"dropped\":%u,\"seconds\":%.0f,\"bytes_per_player_s\":%.0f,\"enters\":%llu,\"samples\":%llu,\"shown_per_player\":%.1f,\"run_per_player\":%.1f,"
                "\"status_asked\":%llu,\"status_answered\":%llu}\n",
                count, joined, gone, seconds, double(bytes) / seconds / count, (unsigned long long)enters, (unsigned long long)samples, double(shown) / count, double(owned) / count,
                (unsigned long long)asked, (unsigned long long)answered);
    return 0;
} catch (const std::exception &e) {
    std::cerr << "worldload: " << e.what() << '\n';
    return 1;
}
