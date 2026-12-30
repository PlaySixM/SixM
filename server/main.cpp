#include "networking/endpoint.hpp"
#include "server/world.hpp"
#include "server/marina_spawn.hpp"
#include "server/home_spawn.hpp"
#include "server/join_spawn.hpp"
#include "shared/heading.hpp"
#include "shared/sync_cadence.hpp"
#include "server/vehicle_world.hpp"
#include "server/diagnostics.hpp"
#include "server/voice_relay.hpp"
#include "server/population_world.hpp"
#include "server/held_inputs.hpp"
#include "shared/json.hpp"
#include "shared/player_tag.hpp"
#include "shared/host_profile.hpp"
#include "shared/relocation.hpp"
#include "shared/prewarm.hpp"
#include "shared/release.hpp"
#include "shared/server_notice.hpp"
#ifdef SIXM_WITH_GAMEPLAY
#include "server/gameplay.hpp"
#include "server/upnp.hpp"
#include "server/hover_rockets.hpp"
#include "server/account_status.hpp"
#include "server/login_checks.hpp"
#include "server/dev_tools.hpp"
#include "server/modes.hpp"
#include "server/stock_resources.hpp"
#include "shared/http.hpp"
#include <msix/server/json.hpp>
#include <future>
#endif
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <atomic>
#include <unordered_map>
#include <cerrno>
#include <cstring>
#include <charconv>
#include <iostream>
#include <list>
#include <random>
#include <thread>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif
#include "shared/platform.hpp"
#include "server/crash_report.hpp"
#include "server/process_restart.hpp"
#include "server/prelogin_limits.hpp"
using namespace sixm;
namespace {
std::atomic_bool stopping{};
bool terminalOutput() {
#ifdef _WIN32
    return _isatty(_fileno(stdout)) != 0;
#else
    return isatty(STDOUT_FILENO) != 0;
#endif
}
enum class Phase { hello, accept, ack, active, closing };
/// --hello-wait-ms: how long a connection may take to say hello (0.2.43: 5 min, d5faec7; a first start compiling
/// shaders), and the most any handshake step gets (--handshake-wait-ms). Tests of the timeout itself set it short.
inline Id helloWaitMs = 300000;
/// --max-hello-waiting: connections that have not said hello yet, at most (0.2.43: with 5 min for a hello, silent sockets
/// must not fill the peer table). Beyond it one is closed: the newest of the address holding the most, else the oldest
/// silent for 30 s+, else the newest (0.2.43 r3; it was the oldest). A real client sends its TLS handshake and hello
/// before its slow start steps (client 1880e5f), so it waits in this phase for moments only.
inline unsigned maxHelloWaiting = 16;
inline constexpr unsigned acceptBurst = 8;  // 0.2.43 world-sync: connections accepted per server loop at most
/// --silent-wait-ms: a connection that has not sent one byte by then goes (0: only the limits above). A player's client
/// opens the TLS handshake in the moment it connects, and a launcher asks its question in it, so neither is ever here;
/// one address that opened a socket every 30 s and said nothing held all its places before login for good.
inline Id silentWaitMs = 30000;
/// --handshake-wait-ms: the accept and ack steps after the hello (0.2.43 r3 review: 120 s, was 5 min as the hello). The
/// client answers them from its main loop, which starts after CEF; two games at 6 fps took 11-15 s for the whole start.
/// Never more than --hello-wait-ms. The game's own loading comes after, as a joined connection (--join-wait-ms, 5 min,
/// then --loading-timeout-s once it talks).
inline Id accountRecheckMs = 300000;  // --account-recheck-s
inline Id handshakeWaitMs = 120000;
/// --max-prelogin-per-ip, --prelogin-limit-loopback, and the silent-socket rule (server/prelogin_limits.hpp).
inline prelogin::Limits preloginLimits{};
inline Id joinWaitMs = 300000;  // --join-wait-ms (0.2.43 final review: 5 min, as each handshake step; was 120 s)
/// --loading-timeout-s: how long a joined player may load (runtime readiness) before it is dropped (0.2.43 final review:
/// 15 min for every case; it was 90 s, 180 s back from a pause, 300 s with a spawn target, and a first start compiling
/// shaders, a slow disk or a game in the background ran past them). A client that stops talking still goes after 60 s.
inline Id loadingTimeoutMs = 900000;
struct Peer {
    std::unique_ptr<net::Connection> io;
    Grant grant{};
    View view;
    Phase phase{Phase::hello};
    bool gameplay{};  // the client negotiated gameplayCapability
    bool spatial{}, playerTags{}, jumps{};
    bool relocations{};       // 0.2.41.3: negotiated relocationCapability ("relocate" commands)
    bool fastMotion{};        // 0.2.42: negotiated fastMotionCapability (intents up to Server::fastMotion units)
    Id relocatedAt{};         // when the server last took one of them (millis; 0: never)
    bool vehicles{};          // C013: negotiated vehicleCapability
    bool voice{};             // negotiated voiceCapability (docs/VOICE.md)
    bool content{};           // negotiated contentCapability (docs/developers/CLIENT_CONTENT.md)
    bool stream{};            // negotiated streamCapability: server-sent game content (docs/developers/STREAM_CONTENT.md)
    bool streamSound{};       // ...and streamSoundCapability: the server's sounds (stream.sound notices)
    bool population{};        // 0.2.43: negotiated populationCapability or trafficCapability (owns and sees server entities)
    bool peds{};              // ...populationCapability: the server's pedestrians ([population] classes "pedestrians")
    bool cars{};              // ...trafficCapability: the server's NPC and parked cars (classes "traffic" / "parked")
    bool drivers{};           // ...npcDriverCapability: people who drive for a script ([population] drivers)
    // Shared world v1 (feature/shared-world-v1): npcCombat-, npcHandover-, robberyClerk-, crewDispatchCapability.
    bool npcCombat{}, handover{}, clerks{}, crew{};
    world::ClaimWindows claimWindows;  // claim and paint records in the current second, one window each
    bool pedsSuppressed{};    // ...and its game was told to show only those (world.state pedestrians = 0)
    bool spots{};             // 0.2.43 fix: negotiated spotCapability (reports where its game puts people and cars)
    bool prewarm{};           // 0.2.43 teleport prewarm: negotiated prewarmCapability ("prewarm" commands, a dark screen)
    Id prewarmedAt{};         // when the server last took one (millis; 0: never)
    Id spotsWindow{};         // spotReport records in the current second
    unsigned spotsInWindow{};
    Id samplesWindow{};       // ownedSamples records in the current second
    unsigned samplesInWindow{};
    bool weapons{};           // 0.2.43: negotiated weaponCapability (server/weapon_rules.hpp)
    bool states{};            // 0.2.44: negotiated playerStateCapability (server/player_states.hpp)
    std::map<Id, pstates::Sent> statesSent;  // what this viewer was last sent of each player's state
    bool powers{};            // negotiated powersCapability ([powers] enabled; server/powers.hpp)
    bool hexes{};             // and hexCapability (server/hex_powers.hpp)
    bool arenas{};            // negotiated arenaCapability ([arena] enabled; server/arena_service.hpp)
    std::map<Id, powers::Sent> powersSent;   // what this viewer was last sent of each player's powers
    // Smooth sync (DESIGN-SMOOTH-SYNC 3B/3D/3E): negotiated playerSampleCapability (intents with the game's position, poses
    // with velocity), poseBatchCapability (compact batches) and adaptiveRateCapability (per-viewer rates and budget).
    bool samples{}, batches{}, adaptive{};
    std::map<Id, std::pair<std::string, Id>> namesSent;  // batch viewers: the tag each player entity was last sent with
    /// Smooth sync F: what this connection was sent in the current report window, by kind of record.
    struct Traffic {
        std::uint64_t bytes{}, records{}, poseBytes{}, poses{}, batchBytes{}, batches{}, batchEntries{}, vehicleBytes{},
            vehiclePoses{}, lifecycle{}, droppedBatches{}, samplesIn{}, intentsIn{};
    } traffic;
    std::uint64_t weaponShots{};  // shots accepted on this connection (every marker it had): the hit cross-check's budget
    Id fetchWindow{};         // content requests in the current second: count and bytes sent
    unsigned fetches{};
    std::uint64_t fetchBytes{};
    VehicleScope vehicleScope;
    Id hoverControl{};        // the last grant of a hoverbike this client was told of
    std::string publicName;
    Id readySelection{}, loadingSince{}, nextLoadingNotice{}, offeredSelection{}, offerSerial{};
    Id marinaWaitSince{};   ///< 0.2.43: since when every marina slot was taken for this joiner (marina::choose)
    bool crowdedSlot{};     ///< its offered slot was the crowded fallback: only vehicles make it blocked
    bool anySlot{};         ///< it waited too long: its offered join point counts as clear whatever stands there
    std::string heldCharacter;  // review fix 15: the character whose marker was held (its state carries over only to it)
    // C016: the character left the world mid-session (runtime suspended) and may come back where it is.
    Id resumeSelection{}, resumeSince{};
    Pose resumeFrom{};
    bool admittedOnce{};  // combat teleport protection: the first admission of the connection is a placement
    bool spawnTarget{};
    Pose spawnPose{};   // SixM Online: this session's offered spawn (its home, or the server spawn)
    bool farSpawn{};    // the offer is a home placed from any distance
    bool authenticated{}, loginPending{};
    unsigned statusAttempts{};
    std::string ticket;   // the join token this player signed in with, for the standing question (memory only)
    Id standingDue{};
    bool graceful{};  // the client said bye
    std::string host;  // A014: the compatibility host the client named (informational, never trusted)
    Id deadline = millis() + helloWaitMs, baseline{}, window{}, inputs{};  // a connection that never says hello: 5 min (0.2.43; shaders can take minutes on first start; test: two games starting at 6 fps took 11-15 s before the TLS hello)
    HeldInputs heldInputs;   // while not ready: dropped, and only a real flood closes (server/held_inputs.hpp)
    std::string address;     // 0.2.43 r3: the peer's IP for the limits before login ("" unknown)
    Id acceptedAt = millis();
    Id lastRecordAt{}, rejectedReason{};
    const char *closeCause = nullptr;  // Fixed labels only. Never log transport exception text.
    explicit Peer(std::unique_ptr<net::Connection> connection) : io(std::move(connection)) {
        if (io) address = io->remoteAddress();
    }
    void send(Message m) {
        auto bytes = encode(m);
        const auto n = bytes.size() + 4;  // and its frame length
        traffic.bytes += n;
        ++traffic.records;
        if (m.kind == Kind::pose && m.hasVehicle) traffic.vehicleBytes += n, ++traffic.vehiclePoses;
        else if (m.kind == Kind::pose) traffic.poseBytes += n, ++traffic.poses;
        else if (m.kind == Kind::poseBatch) traffic.batchBytes += n, ++traffic.batches, traffic.batchEntries += m.batch.size();
        else if (m.kind == Kind::enter || m.kind == Kind::leaveScope || m.kind == Kind::destroy) ++traffic.lifecycle;
        io->enqueue(std::move(bytes), m.kind == Kind::pose ? m.entity : 0);
    }
    void transition(Phase p) {
        phase = p;
        // 0.2.42 (report 2026-12-16, SIXM-NET-1001 while the game loaded): a client that said hello gets 30 s per
        // handshake step and joinWaitMs (--join-wait-ms, default 300 s) as an active connection before it must speak,
        // so a client busy with a slow game start keeps its place. Silent sockets: --hello-wait-ms and --max-hello-waiting.
        // 0.2.43 r3 review: the accept and ack steps 120 s (handshakeWaitMs), the hello and the joined wait 5 min.
        deadline = millis() + (p == Phase::active    ? joinWaitMs
                               : p == Phase::closing ? 5000
                               : p == Phase::hello   ? helloWaitMs
                                                     : (std::min)(helloWaitMs, handshakeWaitMs));
    }
    void failClose(const char *cause) {
        closeCause = cause;
        transition(Phase::closing);
        deadline = 0;
    }
    /// `detail` (A014, tag 8): which compatibility requirement failed, e.g. "missing=vehicles".
    /// `source`: which check closed it (a fixed label, only in the log).
    void reject(Reason reason, const char *source, Diagnostics &stats, std::string detail = {}) {
        rejectedReason = static_cast<Id>(reason);
        ++stats.rejected;
        if (reason == Reason::phase || reason == Reason::malformed)
            ++stats.protocolErrors;
        Message m{Kind::reject};
        m.reason = static_cast<Id>(reason);
        m.compat = std::move(detail);
        send(m);
        transition(Phase::closing);
        std::cout << "{\"event\":\"reject\",\"reason\":" << m.reason << ",\"source\":\"" << source << "\"";
        if (grant.session) std::cout << ",\"session\":" << grant.session;
        if (!m.compat.empty()) std::cout << ",\"detail\":\"" << jsonEscape(m.compat) << "\"";
        if (!host.empty()) std::cout << ",\"host\":\"" << jsonEscape(host) << "\"";
        std::cout << "}\n";
    }
};
constexpr const char *serverVersion = "0.4.0-a010";
/// What a status query shows (A009): from --name/--region/... or the gameplay configuration.
struct ServerInfo {
    std::string name = "SixM server", description, region = "local", mode = "freeroam";
    std::vector<std::string> tags;
    unsigned capacity = 32;
    bool gameplay = false, requireRuntimeReady = false, requireSpawnTarget = false;
    // SixM Online: a character may enter where it stands within this many metres of the spawn
    // (shared/spawn_pose.hpp withinAdmission). 0: only at the spawn point.
    unsigned admissionRadius = 0;
    bool requireAccountStatus = false, marinaSpawns = false;
    bool admitWhenAccountServiceUnavailable = false;  // [auth] online_status_unavailable = "admit"
    // A014: capabilities every admitted client must have been granted, and the compatibility
    // host families the operator admits (empty: any). Both are shown in status queries.
    Id requiredCaps{};
    std::vector<std::string> allowedHosts;
    // A011: stable server id, accepted logins, account issuer; TLS mode and the key's pin.
    std::string serverId, auth, issuer, tls = "off", tlsPin, tokenAudience;
    std::string modsPolicy; // C016/C017: the "mods" block, or empty
    // 0.2.41.1: the oldest client release admitted (shared/release.hpp); empty: any. Shown in status queries.
    std::string minClientVersion;
};
class Server {
    World world;
    VehicleWorld vehicleWorld;  // C013: spawned vehicles as world entities
    std::optional<PopulationWorld> population;  // 0.2.43 shared pedestrians ([population] enabled)
    std::map<Id, std::int64_t> arrivingLogged;  // 0.2.43 teleport prewarm: arrivals already logged (population_arrival), by their start
    std::uint64_t arrivalsLogged{};
    Id populationStepAt{}, populationFeetAt{}, populationReportAt{};
    bool vehicleRadiusSet{};
    const Id frameId;
    Diagnostics stats;
    Id epoch = (Id(std::random_device{}()) << 32) | std::random_device{}();
    std::list<Peer> peers;
    world::Scheduler rateScheduler;  // smooth sync D: per-viewer send rates (adaptiveRateCapability)
    // Stream files sent in the current second to all players together (gameplay.toml [stream] rate_mib_s).
    Id streamWindow{};
    std::uint64_t streamBytes{};
    VoiceRelay voices;
    unsigned snapshotAccumulator{}, fastAccumulator{};
    std::string statusText;
    // 0.2.41.1: the "restart notice" countdown and what players are told when the server closes.
    notice::RestartNotice restartNotice;
    std::string closingReason;
    double statusTokens = 40;
    Clock::time_point statusLast = Clock::now();
    // Players on the server: everyone admitted into the world this connection, dead or respawning included (0.2.42:
    // a death took the player's marker away for a moment and the lobby count went down, report 2026-12-16).
    std::size_t aiShown{};  ///< markers of AI players (SixM Arcade): never counted as players
    unsigned playing() const {
        std::size_t admitted = 0;
        for (const auto &p : peers)
            if (p.admittedOnce) ++admitted;
        return static_cast<unsigned>(std::max(admitted, world.markers.size() - aiShown));
    }
    std::string buildStatusText() const {
        std::string tags;
        for (const auto &t : info.tags)
            tags += (tags.empty() ? "\"" : ",\"") + jsonEscape(t) + "\"";
        std::string text;
        text = "{\"name\":\"" + jsonEscape(info.name) + "\",\"description\":\"" + jsonEscape(info.description) +
                 "\",\"version\":\"" + serverVersion + "\",\"protocol\":\"" + std::to_string(majorVersion) + "." +
                 std::to_string(minorVersion) + "\",\"region\":\"" + jsonEscape(info.region) + "\",\"mode\":\"" +
                 jsonEscape(info.mode) + "\",\"tags\":[" + tags + "],\"gameplay\":" + (info.gameplay ? "true" : "false") +
                 ",\"tls\":\"" + info.tls + "\"";
        if (!info.tlsPin.empty())
            text += ",\"tls_pin\":\"" + jsonEscape(info.tlsPin) + "\"";
        if (!info.serverId.empty())
            text += ",\"server_id\":\"" + jsonEscape(info.serverId) + "\"";
        if (!info.auth.empty())
            text += ",\"auth\":\"" + jsonEscape(info.auth) + "\"";
        if (!info.issuer.empty())
            text += ",\"issuer\":\"" + jsonEscape(info.issuer) + "\"";
        if (!info.tokenAudience.empty())
            text += ",\"token_audience\":\"" + info.tokenAudience + "\"";
        // A014: what a launcher must check before Join (see shared/host_profile.hpp).
        if (const auto required = compat::describe(info.requiredCaps | (info.requireRuntimeReady ? runtimeReadyCapability : 0) |
                                                   (info.requireSpawnTarget ? spawnTargetCapability : 0));
            !required.empty()) {
            std::string list;
            for (auto name : compat::splitList(required)) list += (list.empty() ? "\"" : ",\"") + name + "\"";
            text += ",\"requires\":[" + list + "]";
        }
        if (!info.allowedHosts.empty()) {
            std::string list;
            for (const auto &h : info.allowedHosts) list += (list.empty() ? "\"" : ",\"") + h + "\"";
            text += ",\"hosts\":[" + list + "]";
        }
        if (!info.modsPolicy.empty())
            text += ",\"mods\":" + info.modsPolicy;
        // 0.2.41.1: a launcher older than this says "Update required" before it starts the game.
        if (!info.minClientVersion.empty())
            text += ",\"min_client_version\":\"" + jsonEscape(info.minClientVersion) + "\"";
        if (voices.config().enabled)  // proximity voice: what a launcher or server list can show
            text += ",\"voice\":{\"range_m\":" + std::to_string(static_cast<int>(voices.config().rangeM)) + "}";
#ifdef SIXM_WITH_GAMEPLAY
        // Server-sent game content (STREAM_CONTENT.md): what a launcher shows when it asks the player before the join.
        // Left out (never the whole status) when it would not fit the record.
        if (gameplay && gameplay->stream().config().enabled && !gameplay->stream().digest().empty()) {
            const auto &ev = gameplay->streamEvent();
            const auto at = ev.find("\"data\":");
            if (at != std::string::npos && ev.size() >= at + 9) {
                const std::string block = ",\"stream\":" + ev.substr(at + 7, ev.size() - at - 8);
                if (text.size() + block.size() + 1 <= maxText) text += block;
            }
        }
        // 0.2.48: hoverbikes are on here. The launcher then starts the game with SixM's own model of them (HOVERBIKE_LOOK.md);
        // without the field, as on a server before 0.2.48, nothing is added to the start. Left out when it would not fit.
        if (constexpr std::string_view block = ",\"hoverbike\":true"; gameplay && gameplay->hoverbikesEnabled() && text.size() + block.size() + 1 <= maxText) text += block;
        // The same for the arenas' pieces (ARENA.md).
        if (constexpr std::string_view block = ",\"arena\":true"; gameplay && gameplay->arenasEnabled() && text.size() + block.size() + 1 <= maxText) text += block;
#endif
        // 0.2.47: the SixM release this server was built with. A launcher that sees a newer one on SixM Online (whose key it
        // knows) than its own tells the player, also when its own update check is broken. Left out when it would not fit.
        if (const std::string block = std::string(",\"release\":\"") + release::clientRelease + "\""; text.size() + block.size() + 1 <= maxText) text += block;
        text += "}";
        if (text.size() > maxText)
            throw std::runtime_error("server listing and approved mod policy exceed the status record size");
        return text;
    }
    /// Status query before admission: never joins, rate limited (about 20/s, burst 40).
    void answerStatus(Peer &p, const Message &m) {
        const auto now = Clock::now();
        statusTokens = std::min(40.0, statusTokens + std::chrono::duration<double>(now - statusLast).count() * 20);
        statusLast = now;
        if (statusTokens < 1) {
            p.reject(Reason::capacity, "status-queries", stats);
            return;
        }
        statusTokens -= 1;
        ++stats.statusQueries;
        Message s{Kind::status};
        s.request = m.request;
        s.players = playing();
        s.capacity = info.capacity;
        s.text = statusText;
        p.send(s);
        p.transition(Phase::closing);
    }
#ifdef SIXM_WITH_GAMEPLAY
    std::unique_ptr<Gameplay> gameplay;
    /// A login waiting for the account service (server/login_checks.hpp). `result` is valid while a request runs.
    struct PendingLogin {
        std::string session, credential, jti;
        std::int64_t exp{};
        Id since{}, notBefore{};
        unsigned answers{};
        accountcheck::Result last;
        std::future<accountcheck::Result> result;
    };
    std::list<PendingLogin> pendingLogins;
    logincheck::Limits loginLimits;
    logincheck::Allowance accountLogins{loginLimits.accountBurst, loginLimits.accountRefillMs},
        addressLogins{loginLimits.addressBurst, loginLimits.addressRefillMs};
    logincheck::Refused refusedTickets;
    Id checksPausedUntil{};
    static std::string id(const Peer &p) { return std::to_string(p.grant.session); }
    Peer *find(const std::string &session) {
        for (auto &p : peers)
            if (id(p) == session)
                return &p;
        return nullptr;
    }
    void reply(Peer &p, Id request, const GameplayReply &r) {
        Message m{Kind::result};
        m.session = p.grant.session;
        m.request = request;
        m.status = r.ok ? 0 : 1;
        m.text = r.text;
        // A reply is sent whole or refused, never cut (UI replies are bounded in gameplay.cpp; this
        // catches a resource command whose result is too large).
        if (m.text.size() > maxText) {
            m.status = 1;
            m.text = "too-large: the reply is larger than " + std::to_string(maxText) + " bytes";
        }
        p.send(m);
    }
#endif
#ifdef SIXM_WITH_GAMEPLAY
    void finishLogin(Peer &p, const std::string &credential) {
        auto result = gameplay->login(id(p), credential, "remote", p.io->secure());
        reply(p, 0, result);
        if (!result.ok) return;
        p.authenticated = true;
        if (info.requireAccountStatus && accountRecheckMs && credential.starts_with("sixm:")) {
            p.ticket = credential.substr(5);
            p.standingDue = millis() + accountRecheckMs + p.grant.session % 32 * accountRecheckMs / 128;  // not all at once
        }
        if (!info.requireRuntimeReady && info.auth == "sixm") world.join(p.grant);
        auto name = gameplay->publicName(id(p));
        p.publicName = usablePlayerName(name) ? name : std::string{};
        Message profile{Kind::notice};
        profile.session = p.grant.session;
        profile.text = gameplay->uiProfileEvent(info.name);
        if (profile.text.size() <= maxText) p.send(profile);
        if (p.content) sendContentIndex(p);
        if (p.stream) sendStreamEvent(p);
    }

    /// The stream files this server offers (content.stream): only to a client that negotiated streamCapability.
    void sendStreamEvent(Peer &p) {
        Message index{Kind::notice};
        index.session = p.grant.session;
        index.text = gameplay->streamEvent();
        if (!index.text.empty() && index.text.size() <= maxText) p.send(index);
    }

    /// The pages this server sends (content.index); refreshContent keeps it within one record.
    void sendContentIndex(Peer &p) {
        Message index{Kind::notice};
        index.session = p.grant.session;
        index.text = gameplay->content().indexEvent();
        if (index.text.size() <= maxText) p.send(index);
    }

    /// One piece of a file the server sends (docs/developers/CLIENT_CONTENT.md). At most 64 requests
    /// and 16 MiB a second per player: past that the answer is "busy" (status 2) and the client
    /// waits; four times past it the connection is closed.
    void answerFetch(Peer &p, const Message &m) {
        const Id now = millis();
        if (now - p.fetchWindow >= 1000) {
            p.fetchWindow = now;
            p.fetches = 0;
            p.fetchBytes = 0;
        }
        p.deadline = (std::max)(p.deadline, now + 5000);
        // A client downloading stream files (up to hundreds of MiB) may ask four times as often; bytes stay capped.
        const unsigned busyAt = p.stream ? 256 : 64, closeAt = p.stream ? 1024 : 256;
        if (++p.fetches > closeAt) {
            p.reject(Reason::capacity, "fetch-rate", stats);
            return;
        }
        Message b{Kind::blob};
        b.session = p.grant.session;
        b.request = m.request;
        b.offset = m.offset;
        const std::string *bytes = p.authenticated ? gameplay->content().blob(m.text) : nullptr;
        bool streamFile = false;
        if (!bytes && p.authenticated && p.stream) {
            bytes = gameplay->stream().blob(m.text);
            streamFile = bytes != nullptr;
        }
        if (now - streamWindow >= 1000) {
            streamWindow = now;
            streamBytes = 0;
        }
        const bool streamBusy = streamFile && streamBytes >= std::uint64_t(gameplay->stream().config().rateMiBs) << 20;
        if (p.fetches > busyAt || p.fetchBytes >= (16u << 20) || streamBusy) {
            b.status = 2;  // busy: ask again later
        } else if (!bytes) {
            b.status = 1;  // not found (or not logged in yet)
        } else if (m.offset > bytes->size()) {
            b.status = 3;  // offset past the end
        } else {
            b.status = 0;
        }
        // A refusal carries no piece: offset and total 0 (the codec requires offset <= total), or the encoder throws and
        // the player is dropped as malformed.
        if (b.status != 0) {
            b.offset = 0;
        } else {
            b.total = static_cast<std::uint32_t>(bytes->size());
            const auto n = std::min<std::size_t>(maxBlobBytes, bytes->size() - m.offset);
            b.blob.assign(reinterpret_cast<const unsigned char *>(bytes->data()) + m.offset, n);
            p.fetchBytes += n;
            if (streamFile) streamBytes += n;
        }
        p.send(b);
    }

    /// The account check (server/account_status.hpp): IPv4 first, then any address family, 3 s each.
    static accountcheck::Result queryAccountStatus(const std::string &issuer, const std::string &audience, const std::string &token) {
        return accountcheck::query([&](bool ipv4Only, unsigned timeoutMs) {
            auto url = http::parseUrl(issuer);
            url.ipv4Only = ipv4Only;
            auto r = http::request(url, "POST", "/v1/join-token/status", {"Accept: application/json"},
                "{\"token\":\"" + jsonEscape(token) + "\",\"audience\":\"" + jsonEscape(audience) + "\"}", timeoutMs, true);
            return std::tuple<int, std::string, std::string>{r.status, std::move(r.body), std::move(r.error)};
        }, 3000);
    }
    /// A login the server refused before the account system saw it: the log says why (0.2.42 said nothing, and the
    /// operator saw only the movement refusal of a player who never signed in).
    void refuseLogin(Peer &p, const GameplayReply &why, const std::string &stage, const std::string &detail, bool serviceFailed = false) {
        reply(p, 0, why);
        std::cout << "{\"event\":\"login_refused\",\"session\":\"" << p.grant.session << "\",\"stage\":\"" << stage
                  << "\",\"reason\":\"" << jsonEscape(why.text.substr(0, why.text.find(':'))) << "\",\"detail\":\""
                  << jsonEscape(detail) << "\"}\n";
        if (serviceFailed) recordAccountCheck(false, detail, CheckFor::refused);
    }
    /// <data>/state/account-status.json: the last account check and the last login it refused (the doctor reads it).
    std::string accountStatusFile;
    std::int64_t accountRefusals{}, accountUnchecked{};
    bool accountFailing{};
    enum class CheckFor { startup, refused, unchecked, recovered };
    void recordAccountCheck(bool ok, const std::string &detail, CheckFor what) {
        if (what == CheckFor::refused) ++accountRefusals;
        if (what == CheckFor::unchecked) ++accountUnchecked;
        accountFailing = !ok;
        std::cout << "{\"event\":\"account_check\",\"ok\":" << (ok ? "true" : "false") << ",\"detail\":\"" << jsonEscape(detail) << "\"}\n";
        if (accountStatusFile.empty()) return;
        const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        auto status = msix::server::Json::object({{"state", msix::server::Json(std::string(ok ? "ok" : "failing"))},
            {"message", msix::server::Json(detail)}, {"issuer", msix::server::Json(info.issuer)}, {"at", msix::server::Json(static_cast<std::int64_t>(now))},
            {"refused_logins", msix::server::Json(accountRefusals)}, {"unchecked_logins", msix::server::Json(accountUnchecked)},
            {"unavailable", msix::server::Json(std::string(info.admitWhenAccountServiceUnavailable ? "admit" : "refuse"))}});
        std::error_code ec;
        const std::filesystem::path file(accountStatusFile), tmp(accountStatusFile + ".tmp");
        std::filesystem::create_directories(file.parent_path(), ec);
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out) return;
            out << status.dump() << "\n";
        }
        std::filesystem::rename(tmp, file, ec);
        if (ec) std::filesystem::remove(tmp, ec);
    }
    /// At startup: can this machine reach the account check at all? (A made-up token: the answer is "not active".)
    std::future<accountcheck::Result> startupCheck;
    void startAccountCheck() {
        std::error_code ec;
        if (!gameplay || !info.requireAccountStatus) {  // nothing to report: no stale file for the doctor
            if (!accountStatusFile.empty()) std::filesystem::remove(accountStatusFile, ec);
            return;
        }
        startupCheck = std::async(std::launch::async, [issuer = info.issuer, audience = "pin:" + info.tlsPin] {
            return queryAccountStatus(issuer, audience, "sixm-server-startup-check");
        });
    }

    void startLogin(Peer &p, const std::string &credential) {
        if (!info.requireAccountStatus) { finishLogin(p, credential); return; }
        if (p.loginPending || p.authenticated || ++p.statusAttempts > 3) {
            refuseLogin(p, {false, "not_accepted: session already used or login pending"}, "admission", "a second login on one connection");
            return;
        }
        if (!p.io->secure()) {
            refuseLogin(p, {false, "unavailable: secure account admission unavailable"}, "admission", "the connection is not encrypted");
            return;
        }
        const auto ticket = gameplay->inspectTicket(credential);
        if (!ticket.ok) { refuseLogin(p, {false, ticket.text}, "join_token", ticket.text); return; }
        if (refusedTickets.has(ticket.jti)) {
            accountcheck::Result inactive;
            inactive.status = 200;
            refuseLogin(p, {false, accountcheck::playerText(inactive)}, "account_status", "the account service already said this sign-in is no longer active");
            return;
        }
        const Id now = millis();
        // The same token again while its check runs: the player's connection broke and this is the new one.
        if (const auto same = std::ranges::find(pendingLogins, ticket.jti, &PendingLogin::jti); same != pendingLogins.end()) {
            if (auto *old = find(same->session); old && old->loginPending) {
                old->loginPending = false;
                if (old->phase == Phase::active)
                    refuseLogin(*old, {false, "not_accepted: this sign-in continues on a newer connection"}, "admission", "the same join token on a newer connection");
            }
            same->session = id(p);
            p.loginPending = true;
            return;
        }
        const bool perAddress = preloginLimits.limitLoopback || !logincheck::sharedAddress(p.address);
        const auto wait = (std::max)(accountLogins.wait(ticket.account, now), perAddress ? addressLogins.wait(p.address, now) : 0);
        if (wait) {
            refuseLogin(p, {false, logincheck::waitText(wait)}, "rate_limit", "too many logins of this account or address in a short time");
            return;
        }
        accountLogins.take(ticket.account, now);
        if (perAddress) addressLogins.take(p.address, now);
        PendingLogin login;
        login.session = id(p);
        login.credential = credential;
        login.jti = ticket.jti;
        login.exp = ticket.exp;
        login.since = now;
        pendingLogins.push_back(std::move(login));
        p.loginPending = true;
        startChecks(now);
    }

    /// Starts the checks that are due, the longest waiting first. A player who is gone is not asked about.
    void startChecks(Id now) {
        std::size_t running = 0;
        for (const auto &l : pendingLogins) running += l.result.valid();
        for (auto &l : pendingLogins) {
            if (running >= loginLimits.maxRunning || now < checksPausedUntil) return;
            if (l.result.valid() || now < l.notBefore) continue;
            const auto *p = find(l.session);
            if (!p || p->phase != Phase::active || !p->loginPending) continue;
            // Each worker owns only its request. World state and token consumption stay on the main thread.
            l.result = std::async(std::launch::async, [issuer = info.issuer, audience = "pin:" + info.tlsPin, token = l.credential.substr(5)] {
                return queryAccountStatus(issuer, audience, token);
            });
            ++running;
        }
    }

    /// The account service's word on one waiting login, or its silence, is final now.
    void settleLogin(Peer &p, const std::string &credential, const accountcheck::Result &check) {
        p.loginPending = false;
        const bool answered = accountcheck::answered(check);
        if (answered && accountFailing)  // the service answers again
            recordAccountCheck(true, "the account check works again: " + info.issuer + " answered in " + std::to_string(check.ms) + " ms", CheckFor::recovered);
        if (answered && check.active)
            finishLogin(p, credential);
        else if (!answered && info.admitWhenAccountServiceUnavailable) {
            // A community server: the join token was verified; only the account service's word is missing.
            std::cout << "{\"event\":\"login_unchecked\",\"session\":\"" << p.grant.session << "\",\"detail\":\""
                      << jsonEscape(accountcheck::detail(check, info.issuer)) << "\"}\n";
            recordAccountCheck(false, accountcheck::detail(check, info.issuer) + "; the login was admitted on its verified join token", CheckFor::unchecked);
            finishLogin(p, credential);
        } else
            refuseLogin(p, {false, accountcheck::playerText(check)}, "account_status", accountcheck::detail(check, info.issuer), !answered);
    }

    // Players in the game: is their account still in good standing (POST /v1/join-token/standing)? Asked every
    // accountRecheckMs in batches, one request at a time. Only a clear "ended" removes a player; no answer, a busy or an
    // older account service changes nothing.
    struct StandingAnswer { int status = 0; std::string body; };
    std::future<StandingAnswer> standing;
    std::vector<std::pair<std::string, std::string>> standingAsked;  // session, ticket
    Id standingPausedUntil{};
    void standingTick() {
        if (!accountRecheckMs || !info.requireAccountStatus) return;
        const Id now = millis();
        if (standing.valid()) {
            if (standing.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
            StandingAnswer answer;
            try { answer = standing.get(); } catch (const std::exception &) {}
            if (answer.status == 404) standingPausedUntil = now + 3600000;  // an account service without this question
            if (const auto ended = logincheck::parseStanding(answer.status, answer.body, standingAsked.size()))
                for (std::size_t i = 0; i < ended->size(); ++i)
                    if (auto *p = (*ended)[i] ? find(standingAsked[i].first) : nullptr; p && p->phase == Phase::active && p->ticket == standingAsked[i].second) {
                        std::cout << "{\"event\":\"account_ended\",\"session\":\"" << p->grant.session
                                  << "\",\"detail\":\"the account service says this account is suspended or deleted\"}\n";
                        p->reject(Reason::kicked, "account-ended", stats);
                    }
            standingAsked.clear();
        }
        if (now < standingPausedUntil) return;
        std::string body = "{\"audience\":\"pin:" + jsonEscape(info.tlsPin) + "\",\"tokens\":[";
        for (auto &p : peers) {
            if (p.phase != Phase::active || !p.authenticated || p.ticket.empty() || now < p.standingDue) continue;
            if (standingAsked.size() == logincheck::standingBatch || body.size() + p.ticket.size() > logincheck::standingBytes) break;
            p.standingDue = now + accountRecheckMs;
            body += (standingAsked.empty() ? "\"" : ",\"") + jsonEscape(p.ticket) + "\"";
            standingAsked.emplace_back(id(p), p.ticket);
        }
        if (standingAsked.empty()) return;
        standing = std::async(std::launch::async, [issuer = info.issuer, body = body + "]}"] {
            auto url = http::parseUrl(issuer);
            url.ipv4Only = true;
            auto r = http::request(url, "POST", "/v1/join-token/standing", {"Accept: application/json"}, body, 3000, true);
            return StandingAnswer{r.status, std::move(r.body)};
        });
    }

    void finishPendingLogins() {
        if (startupCheck.valid() && startupCheck.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            accountcheck::Result r;
            try { r = startupCheck.get(); } catch (const std::exception &e) { r.error = e.what(); }
            recordAccountCheck(accountcheck::answered(r), accountcheck::answered(r) ? "the account check works: " + info.issuer +
                               " answered in " + std::to_string(r.ms) + " ms" : accountcheck::detail(r, info.issuer) +
                               (info.admitWhenAccountServiceUnavailable ? "; logins are admitted on their verified join token alone until it answers"
                                                                       : "; every SixM login is refused until it answers"), CheckFor::startup);
        }
        const Id now = millis();
        const Id maxWait = info.admitWhenAccountServiceUnavailable ? loginLimits.waitAdmitMs : loginLimits.waitRefuseMs;
        for (auto it = pendingLogins.begin(); it != pendingLogins.end();) {
            const bool asked = it->result.valid();
            if (asked && it->result.wait_for(std::chrono::seconds(0)) != std::future_status::ready) { ++it; continue; }
            if (asked) {
                try { it->last = it->result.get(); } catch (const std::exception &e) { it->last = {}; it->last.error = e.what(); }
                ++it->answers;
                if (accountcheck::answered(it->last) && !it->last.active) refusedTickets.add(it->jti, it->exp, std::time(nullptr));
            }
            auto *p = find(it->session);
            if (!p || p->phase != Phase::active || !p->loginPending) { it = pendingLogins.erase(it); continue; }
            const Id waited = now - it->since;
            if (asked) {
                if (const auto delay = logincheck::retryIn(it->last, it->answers, waited, maxWait)) {
                    it->notBefore = now + *delay;
                    if (it->last.status == 429) checksPausedUntil = now + 1000;
                    ++it;
                    continue;
                }
            } else if (waited < maxWait) {
                ++it;
                continue;
            } else if (it->last.error.empty())
                it->last.error = "too many sign-ins were waiting for it";
            // Off the list first: what the login does may look at it.
            const auto login = std::move(*it);
            it = pendingLogins.erase(it);
            settleLogin(*p, login.credential, login.last);
        }
        startChecks(now);
    }
#endif
    /// `fast` (0.2.41.1): a full-rate tick between the 10 Hz snapshots: nearby players and vehicles that moved.
    /// Who plays which entity, rebuilt before each pass of emitView over the peers (smooth sync E: the name and weapon
    /// lookups were a scan of every peer per record, O(N^3) a tick at N players).
    std::unordered_map<Id, const Peer *> peerByEntity;
    std::unordered_map<Id, Id> entityBySession;
    void indexPeers() {
        peerByEntity.clear();
        entityBySession.clear();
        for (const auto &peer : peers)
            if (peer.grant.entity) {
                peerByEntity[peer.grant.entity] = &peer;
                entityBySession[peer.grant.session] = peer.grant.entity;
            }
#ifdef SIXM_WITH_GAMEPLAY
        if (aiShown)
            for (const auto &[entity, marker] : world.markers)
                if (arena::ai::isId(marker.grant.session)) entityBySession[marker.grant.session] = entity;
#endif
    }
    const Peer *ownerOf(Id entity) const {
        const auto it = peerByEntity.find(entity);
        return it == peerByEntity.end() ? nullptr : it->second;
    }
    /// `fast` (0.2.41.1): a full-rate tick between the 10 Hz snapshots: nearby players and vehicles that moved.
    /// Smooth sync: an adaptive-rate viewer gets the rate scheduler's pick instead (D), a sampling one velocities on
    /// player poses (B), a batch one its plain poses in one compact record (E).
    void emitView(Peer &p, bool snapshots, bool fast = false) {
        if ((info.requireRuntimeReady || info.auth == "sixm") && !world.markers.contains(p.grant.entity)) return;
        // 0.2.41.6: the players riding a vehicle this viewer sees stay in its view whatever the distance (the vehicle is
        // seen from 400 m or more, players from 50): a passing car or jet is never shown with nobody in it.
        std::set<Id> riders, coRiders;
        if (p.vehicles)
            for (const auto &[vehicle, seen] : p.vehicleScope.visible)
                if (const auto it = vehicleWorld.entities().find(vehicle); it != vehicleWorld.entities().end())
                    for (const Id session : it->second.occupants)
                        if (session != p.grant.session)
                            if (const auto e = entityBySession.find(session); e != entityBySession.end() && world.markers.contains(e->second)) {
                                riders.insert(e->second);
                                if (it->second.occupants.contains(p.grant.session)) coRiders.insert(e->second);
                            }
#ifdef SIXM_WITH_GAMEPLAY
        if (p.arenas)
            gameplay->arenas().others(id(p), [&](std::uint64_t entity) { if (world.markers.contains(entity)) riders.insert(entity); });
#endif
        const bool active = p.phase == Phase::active;
        const auto self = world.markers.find(p.grant.entity);
        const Pose playerOrigin = world.interestOrigin(p.grant, p.view);
        // A rider's avatar position lags behind the car it is in: what it can see follows the car. A spectator
        // (online.chat) sees around the spectated player: their car when they ride one.
        Pose vehicleOrigin = playerOrigin;
        const Id followed = world.following(p.grant, p.view) ? world.markers.at(p.view.focus).grant.session : p.grant.session;
        if (const auto *ride = vehicleWorld.seatOf(followed)) vehicleOrigin = ride->sample.pose;
        const std::string instance = self == world.markers.end() ? std::string() : self->second.instance;
        // Smooth sync D: which players and vehicles this viewer is sent this tick, by distance and speed, within its budget.
        const bool adaptive = p.adaptive && active;
        std::set<Id> chosenPlayers, chosenVehicles;
        ObserveOptions options;
        options.nowMs = millis();
        options.coRiders = &coRiders;
        if (adaptive) {
            options.enterM = replication.playerInterestM;
            options.leaveM = replication.playerInterestM * 7.f / 6.f;
            options.maxOthers = replication.maxOthers;
            options.chosen = &chosenPlayers;
            std::vector<world::Scheduler::Candidate> candidates;
            candidates.reserve(p.view.visible.size() + p.vehicleScope.visible.size());
            for (const auto &[id, generation] : p.view.visible) {
                const auto it = world.markers.find(id);
                if (it == world.markers.end()) continue;
                const auto &e = it->second;
                const auto v = world.velocityOf(e);
                const bool kept = id == p.grant.entity || riders.contains(id) || options.threatenedBy(e, p.grant.entity);
                const bool relocated = e.relocatedTick && world.tick + 1 - e.relocatedTick <= world.relocationTicks();
                candidates.push_back({id, world::Kind::playerPed,
                                      kept ? 0.f : std::hypot(e.pose.x - playerOrigin.x, e.pose.y - playerOrigin.y, e.pose.z - playerOrigin.z),
                                      std::hypot(v.x, v.y, v.z), e.presentationVersion(v), false, relocated,
                                      p.batches ? batchPoseBytes : std::size_t(96)});
            }
            if (p.vehicles)
                for (const auto &[id, seen] : p.vehicleScope.visible) {
                    const auto it = vehicleWorld.entities().find(id);
                    if (it == vehicleWorld.entities().end() || it->second.controller == p.grant.session) continue;
                    const auto &e = it->second;
                    const auto &q = e.sample.pose;
                    const bool jumped = e.relocatedVersion && seen.version < e.relocatedVersion;
                    candidates.push_back({id, world::Kind::playerVehicle,
                                          e.occupants.contains(p.grant.session) ? 0.f
                                              : std::hypot(q.x - vehicleOrigin.x, q.y - vehicleOrigin.y, q.z - vehicleOrigin.z),
                                          std::hypot(e.sample.motion.vx, e.sample.motion.vy, e.sample.motion.vz), e.version, e.air,
                                          jumped, p.batches ? batchVehicleBytes : std::size_t(110)});
                }
            for (const Id id : rateScheduler.pickDue(p.grant.session, candidates, world.hz, world.tick, replication.rates, replication.budgetBytes))
                (world.markers.contains(id) ? chosenPlayers : chosenVehicles).insert(id);
        }
        std::vector<BatchPose> batch;
        const bool batching = p.batches && active;
        // 0.2.43 world-sync (64 players): a viewer without adaptive rates is capped at maxOthers too (default interest,
        // snapshot rule): a client refuses a 33rd player replica ("replica limit") and leaves, which 64 stand-in clients did.
        ObserveOptions plain;
        plain.nowMs = options.nowMs;
        plain.coRiders = &coRiders;
        plain.maxOthers = replication.maxOthers;
        for (auto m : world.observe(p.grant, p.view, snapshots, fast ? replication.fullRatePlayers : 0, &riders, adaptive ? &options : &plain)) {
            const bool posed = m.kind == Kind::pose || m.kind == Kind::enter;
            if (!posed) {
                // The checked aim belongs to this visibility generation only.
                if (self != world.markers.end() && self->second.weapon.aimTarget == m.entity)
                    self->second.weapon.aimTarget = 0;
                p.namesSent.erase(m.entity);
                p.statesSent.erase(m.entity);
                p.powersSent.erase(m.entity);
                p.send(m);
                continue;
            }
            if (p.spatial) {
                m.frameId = frameId;
                m.frameEpoch = epoch;
            }
            const auto &marker = world.markers.at(m.entity);
            if (p.samples) {  // smooth sync B: the velocity the viewer's curve goes through
                m.hasPlayerSample = true;
                m.playerSample.velocity = world.velocityOf(marker);
            }
            if (p.playerTags)
                if (const auto *owner = ownerOf(m.entity)) {
                    m.playerName = owner->publicName;
                    m.player = owner->grant.player;
                }
#ifdef SIXM_WITH_GAMEPLAY
                else if (const auto *ai = gameplay->arenas().aiById(marker.grant.session)) {
                    m.playerName = ai->name;
                    m.player = ai->id;
                }
#endif
            if (p.jumps && m.kind == Kind::pose) {
                const auto event = marker.lastJumpTick;
                if (event && m.tick - event <= (world.hz + 2) / 3) m.jump = event;
            }
            if (m.entity != p.grant.entity) attachWeapon(p, m);
            if (m.entity != p.grant.entity && (p.cars || p.drivers)) attachEntering(m);
            if (m.entity != p.grant.entity && p.states) attachState(p, m);
            if (m.entity != p.grant.entity && p.powers) attachPower(p, m), attachAim(m);
            // Smooth sync E: a plain pose (the tag the viewer already has, no jump, weapon or entering news) goes in the batch.
            if (batching && m.kind == Kind::pose && !m.jump && !m.hasWeapon && !m.hasEntering && !m.hasPlayerState &&
                !m.hasPowerState && !m.hasPowerAim && batchable(m.entity, m.playerSample.velocity)) {
                const auto sent = p.namesSent.find(m.entity);
                const bool tagKnown = !p.playerTags || (sent != p.namesSent.end() && sent->second == std::pair{m.playerName, m.player});
                if (tagKnown) {
                    BatchPose b;
                    b.entity = m.entity;
                    b.generation = static_cast<std::uint8_t>(m.generation);
                    b.flags = m.teleport ? batchTeleport : 0;
                    b.pose = m.position;
                    b.velocity = m.playerSample.velocity;
                    batch.push_back(b);
                    continue;
                }
            }
            if (p.batches && p.playerTags) p.namesSent[m.entity] = {m.playerName, m.player};
            p.send(m);
        }
        if (p.vehicles && active) {  // not in the baseline: vehicles follow once active
            for (auto m : vehicleWorld.observe(p.grant.session, vehicleOrigin, instance, p.vehicleScope, snapshots, world.tick,
                                               fast ? replication.fullRateVehicleM : 0.f, adaptive ? &chosenVehicles : nullptr)) {
                if (m.kind == Kind::pose || m.kind == Kind::enter) {
                    m.frameId = frameId;
                    m.frameEpoch = epoch;
                }
#ifdef SIXM_WITH_GAMEPLAY
                if (m.hoverGrant && gameplay && p.hoverControl != m.vehicleControl) {
                    p.hoverControl = m.vehicleControl;
                    gameplay->hoverMounted(id(p));
                }
#endif
                const Velocity v{m.vehicle.motion.vx, m.vehicle.motion.vy, m.vehicle.motion.vz};
                // Takeoff and landing must survive batch shedding. All the
                // intervening poses keep the existing compact vehicle layout.
                if (batching && canBatchVehicle(m, v)) {
                    BatchPose b;
                    b.entity = m.entity;
                    b.generation = static_cast<std::uint8_t>(m.generation);
                    b.flags = batchVehicle | (m.teleport ? batchTeleport : 0);
                    b.pose = m.position;
                    b.velocity = v;
                    b.pitch = m.vehicle.motion.pitch;
                    b.roll = m.vehicle.motion.roll;
                    b.yawRate = m.vehicle.motion.yawRate;
                    batch.push_back(b);
                    continue;
                }
                p.send(m);
            }
        }
        if (!batch.empty()) {
            // A connection that is behind (its records are not leaving) skips this batch rather than queueing it: the
            // poses are state, the next one says where everyone is (lifecycle records still go, in order).
            if (p.io->queuedRecords() > 64) {
                ++p.traffic.droppedBatches;
                return;
            }
            for (size_t at = 0; at < batch.size(); at += maxBatchPoses) {
                Message m{Kind::poseBatch};
                m.session = p.grant.session;
                m.tick = world.tick;
                m.batch.assign(batch.begin() + std::ptrdiff_t(at), batch.begin() + std::ptrdiff_t(std::min(batch.size(), at + maxBatchPoses)));
                p.send(m);
            }
        }
    }
#ifdef SIXM_WITH_GAMEPLAY
    /// 0.2.41.3: "relocate <frame> <epoch> <x> <y> <z> <heading>": the player's game moved its avatar at once (Teleport
    /// to Player, the F8 menu's teleports, an apartment door, a fall faster than 10 m/s). Bounded movement would take
    /// minutes to follow and the player's interest (50 m) would stay behind meanwhile: the server takes it there, as it
    /// takes a car's relocation (shared/relocation.hpp has the rules). Combat sees the jump (teleport protection).
    GameplayReply relocateAvatar(Peer &p, const std::string &text) {
        const auto request = relocation::parse(text);
        const auto marker = world.markers.find(p.grant.entity);
        const auto session = id(p);
        relocation::Subject subject{marker != world.markers.end(), gameplay->dead(session),
                                    vehicleWorld.seatOf(p.grant.session) != nullptr,
                                    marker != world.markers.end() ? marker->second.pose : Pose{}, p.relocatedAt};
        const Id now = millis();
        const auto verdict = relocation::judge(request, frameId, epoch, subject, now);
        if (verdict == relocation::Verdict::accepted) {
            const Pose from = subject.at;
            if (p.hexes) (void)gameplay->hexStepped(session, request->to);  // through its gate: heard here before the sample
            if (!world.relocate(p.grant, request->to)) return {false, "player no longer present"};
            const auto &to = request->to;
            const auto &mk = marker->second;
            const bool movedCar = (p.cars || p.drivers) && population && population->relocateDriver(
                p.grant.session, mk.instance, {from.x, from.y, from.z}, mk.entering, mk.enteringMs, now,
                {to.x, to.y, to.z}, to.heading);
            p.relocatedAt = now;
            std::cout << "{\"event\":\"player_relocated\",\"session\":" << p.grant.session << ",\"jump_m\":"
                      << std::round(std::hypot(request->to.x - from.x, request->to.y - from.y, request->to.z - from.z) * 10) / 10
                      << ",\"shared_car\":" << (movedCar ? "true" : "false")
                      << ",\"instance\":\"" << jsonEscape(marker->second.instance) << "\"}\n";
            return {true, relocation::reason(verdict)};
        }
        if (verdict != relocation::Verdict::tooSoon && verdict != relocation::Verdict::shortGap)
            std::cout << "{\"event\":\"player_relocation_refused\",\"session\":" << p.grant.session << ",\"reason\":\""
                      << jsonEscape(relocation::reason(verdict)) << "\"}\n";
        return {false, relocation::reason(verdict)};
    }
    /// 0.2.43 teleport prewarm: "prewarm <frame> <epoch> <x> <y> <z> <heading>": the player's game just put it somewhere
    /// new and holds the screen dark; the server fills that area at once (PopulationWorld::arrive). The avatar itself
    /// still moves by "relocate". In the player's own instance; never while it is out of the world; one per
    /// prewarm::serverEveryMs. Dead is fine (the game's own respawn is one).
    GameplayReply prewarmArea(Peer &p, const std::string &text) {
        const auto request = prewarm::parse(text);
        if (!request) return {false, "invalid: prewarm <frame> <epoch> <x> <y> <z> <heading>"};
        if (!frameId || request->frame != frameId || request->epoch != epoch) return {false, "frame: not this server's shared frame"};
        const auto marker = world.markers.find(p.grant.entity);
        if (marker == world.markers.end() || !population) return {false, "loading: not in the world"};
        const Id now = millis();
        if (p.prewarmedAt && now >= p.prewarmedAt && now - p.prewarmedAt < prewarm::serverEveryMs) return {false, "too-fast"};
        p.prewarmedAt = now;
        const auto &to = request->to;
        const bool started = population->arrive(p.grant.session, marker->second.instance, {to.x, to.y, to.z}, to.heading, true, std::int64_t(now));
        if (p.cars && started && !gameplay->dead(id(p)) && !vehicleWorld.seatOf(p.grant.session)) {
            const auto &mk = marker->second;
            population->prepareDriver(p.grant.session, mk.instance, {mk.pose.x, mk.pose.y, mk.pose.z}, mk.entering, mk.enteringMs, now);
        }
        std::cout << "{\"event\":\"population_prewarm\",\"session\":" << p.grant.session << ",\"x\":" << to.x << ",\"y\":" << to.y
                  << ",\"z\":" << to.z << ",\"new\":" << (started ? "true" : "false") << "}\n";
        return {true, started ? "prewarmed" : "prewarm kept"};
    }
#endif
    // ---- 0.2.43 weapon sync (server/weapon_rules.hpp) ----
    std::uint64_t weaponFireRateSignals{};
    /// A state on the player's intent: checked and kept on its marker.
    void takeWeapon(Peer &p, const WeaponState &in, Id now) {
        const auto it = world.markers.find(p.grant.entity);
        if (it == world.markers.end()) return;
        auto &t = it->second.weapon;
        const std::uint32_t was = t.shown.weapon, sent = t.received.weapon;
        const bool first = !t.seen;
        const auto a = weapons::accept(weaponConfig(), t, in, now);
        p.weaponShots += a.granted;
        if (a.clamped && (++weaponFireRateSignals <= 20 || weaponFireRateSignals % 50 == 1))  // a GOY signal
            std::cout << "{\"event\":\"weapon_fire_rate\",\"session\":" << p.grant.session << ",\"weapon\":\"" << weaponHex(in.weapon)
                      << "\",\"clamped\":" << a.clamped << ",\"total_clamped\":" << t.clampedShots << "}\n";
        if (a.denied && (first || in.weapon != sent))  // once per weapon drawn
            std::cout << "{\"event\":\"weapon_denied\",\"session\":" << p.grant.session << ",\"weapon\":\"" << weaponHex(in.weapon) << "\"}\n";
        if (first || t.shown.weapon != was)
            std::cout << "{\"event\":\"weapon_state\",\"session\":" << p.grant.session << ",\"weapon\":\"" << weaponHex(t.shown.weapon)
                      << "\",\"flags\":" << unsigned(t.shown.flags) << ",\"shots\":" << t.shotsTotal << "}\n";
    }
    static std::string weaponHex(std::uint32_t w) {
        char hex[12];
        std::snprintf(hex, sizeof hex, "%08X", unsigned(w));
        return hex;
    }
    const weapons::Config &weaponConfig() const {
#ifdef SIXM_WITH_GAMEPLAY
        if (gameplay) return gameplay->weaponConfig();
#endif
        static const weapons::Config defaults;
        return defaults;
    }
#ifdef SIXM_WITH_GAMEPLAY
    /// "weapon-aim <entity> <generation>": the player aims at the player its game shows as that replica ("weapon-aim 0 0"
    /// or none: no one). Checked against what this player is shown, as "combat-hit" is.
    GameplayReply weaponAim(Peer &p, const std::string &text) {
        const auto it = world.markers.find(p.grant.entity);
        if (it == world.markers.end()) return {false, "not in the world"};
        Id entity{}, generation{};
        char tail{};
        const int n = std::sscanf(text.c_str(), "weapon-aim %llu %llu %c", reinterpret_cast<unsigned long long *>(&entity),
                                  reinterpret_cast<unsigned long long *>(&generation), &tail);
        if (text != "weapon-aim" && n != 2) return {false, "usage: weapon-aim <entity> <generation>"};
        if (!entity) {
            it->second.weapon.aimTarget = 0;
            return {true, "cleared"};
        }
        const auto seen = p.view.visible.find(entity);
        if (entity == p.grant.entity || seen == p.view.visible.end() || seen->second != generation || !world.markers.contains(entity))
            return {false, "stale: no visible player has this entity"};
        it->second.weapon.aimTarget = entity;
        return {true, "aiming"};
    }
#endif
    /// The viewer's character leaves the world: its marker goes, and every replica it was shown leaves its scope.
    void dropView(Peer &p) {
        world.depart(p.grant);
        // Expire the viewer's own scoped replicas when returning to selection.
        for (auto [entity, generation] : p.view.visible) {
            Message lost{Kind::leaveScope};
            lost.session=p.grant.session; lost.entity=entity; lost.generation=generation; lost.tick=world.tick;
            p.send(lost);
        }
        p.view.visible.clear();
        for (const auto &[vehicle, seen] : p.vehicleScope.visible) {
            Message lost{Kind::leaveScope};
            lost.session=p.grant.session; lost.entity=vehicle; lost.generation=seen.generation; lost.tick=world.tick;
            p.send(lost);
        }
        p.vehicleScope.visible.clear();
        p.statesSent.clear();
        p.powersSent.clear();
    }
    // ---- powers (server/powers.hpp, server/power_track.hpp) ----
#ifdef SIXM_WITH_GAMEPLAY
    std::uint64_t powerLogs{};
    /// What the player may show others now: nothing in a car, dead or without the grant.
    Gameplay::PowerAllowance powerAllowance(const Marker &marker) {
        if (!gameplay || vehicleWorld.seatOf(marker.grant.session)) return {};
        return gameplay->powersOf(std::to_string(marker.grant.session));
    }
    void powerShowed(const Marker &marker, const PowerState &before, const char *why) {
        const auto &now = marker.power.shown;
        if (before.active == now.active) return;
        if (++powerLogs <= 200 || powerLogs % 100 == 1)
            std::cout << "{\"event\":\"power_state\",\"session\":" << marker.grant.session << ",\"active\":" << unsigned(now.active)
                      << ",\"serial\":" << now.serial << ",\"look\":" << unsigned(now.look) << ",\"why\":\"" << why << "\"}\n";
        gameplay->powersShowed(std::to_string(marker.grant.session), before.active, now.active);
    }
    /// A power state on the player's intent: checked against its grant and kept on its marker.
    void takePower(Peer &p, const Message &input, Id now) {
        const auto it = world.markers.find(p.grant.entity);
        if (it == world.markers.end() || !gameplay) return;
        auto &marker = it->second;
        if (input.hasPowerAim) marker.power.aim = input.powerAim, marker.power.aimedMs = now;
        if (!input.hasPowerState) return;
        const PowerState before = marker.power.shown;
        const auto may = powerAllowance(marker);
        const auto refused = marker.power.refused;
        powers::accept(marker.power, input.powerState, may.active, may.look, now);
        if (marker.power.refused != refused && (refused == 0 || refused % 100 == 0))
            std::cout << "{\"event\":\"power_not_shown\",\"session\":" << p.grant.session << ",\"claimed\":"
                      << unsigned(input.powerState.active) << ",\"allowed\":" << unsigned(may.active) << "}\n";
        powerShowed(marker, before, "player");
    }
    /// Once a tick: death, a car or a revoked power ends the shown state now, whatever the client says.
    void enforcePowers(Id now) {
        for (auto &[_, marker] : world.markers) {
            auto &power = marker.power;
            if (!power.shown.active && !power.lit) continue;
            const PowerState before = power.shown;
            if (before.active && powers::enforce(power, powerAllowance(marker).active, now)) powerShowed(marker, before, "server");
            const bool on = power.shown.has(PowerState::beam);  // heat vision: its energy and what it hits
            if (on || power.lit) power.lit = gameplay->powerBeam(std::to_string(marker.grant.session), on, power.aim, now - std::min(now, power.aimedMs));
        }
    }
#endif
    /// The checked power state of the player `m` shows, on the record to viewer `p` when it is due.
    void attachPower(Peer &p, Message &m) {
        const auto it = world.markers.find(m.entity);
        if (it == world.markers.end()) return;
        const Id now = millis();
        auto &sent = p.powersSent[m.entity];
        if (m.kind == Kind::enter) sent = {};
        if (!powers::due(it->second.power, m.kind == Kind::enter, sent, now)) return;
        m.hasPowerState = true;
        m.powerState = powers::forward(it->second.power, now);
        sent = {m.powerState, now ? now : 1};
    }
    /// Where that player's heat vision goes, on every record while it is on.
    void attachAim(Message &m) {
        const auto it = world.markers.find(m.entity);
        if (it == world.markers.end() || !it->second.power.shown.has(PowerState::beam) || !it->second.power.aim) return;
        m.hasPowerAim = true;
        m.powerAim = *it->second.power.aim;
    }
#ifdef SIXM_WITH_GAMEPLAY
    // ---- SixM Arcade (server/arena_service.hpp) ----
    Gameplay::ArenaWorld arenaWorld() {
        Gameplay::ArenaWorld out;
        out.seen = [this](const std::string &session) -> std::optional<arena::Seen> {
            const auto *p = find(session);
            if (!p || p->phase != Phase::active) return std::nullopt;
            const auto it = world.markers.find(p->grant.entity);
            if (it == world.markers.end() || it->second.held) return std::nullopt;
            const auto &m = it->second;
            arena::Seen s{it->first, {m.pose.x, m.pose.y, m.pose.z}, m.pose.heading, {}, m.sampled ? Id(m.sampleTime) : world.tick, 0};
            const auto v = world.velocityOf(m);
            s.velocity = {v.x, v.y, v.z};
            if (const auto *car = vehicleWorld.seatOf(p->grant.session)) {
                const auto &q = car->sample;
                s.at = {q.pose.x, q.pose.y, q.pose.z}, s.heading = q.pose.heading, s.velocity = {q.motion.vx, q.motion.vy, q.motion.vz};
                s.car = car->entity, s.sample = car->version;
            }
            return s;
        };
        out.stand = [this](const std::string &session, Pose at) {
            // A driver's car says itself where it is, and its riders are with it.
            if (auto *p = find(session); p && !vehicleWorld.seatOf(p->grant.session)) world.relocate(p->grant, at);
        };
        out.watch = [this](const std::string &viewer, const std::string &target) {
            auto *v = find(viewer);
            const auto *t = target.empty() ? nullptr : find(target);
            const auto *ai = gameplay->arenas().ai(target);
            if (v) v->view.focus = t && t != v ? t->grant.entity : ai ? ai->entity : 0;
        };
        // AI players: markers like everybody's, moved by the arena instead of by a client.
        out.entity = [this] { return world.allocate(); };
        out.show = [this](const arena::ServiceHost::Puppet &q) {
            const auto now = millis();
            const auto [it, first] = world.markers.try_emplace(q.who->entity);
            auto &m = it->second;
            const Pose at{q.at.at.x, q.at.at.y, normalHeading(q.at.heading), q.at.at.z};
            if (first) ++aiShown, m.grant = {q.who->id, q.who->id, q.who->entity, 1};
            m.instance = q.who->instance;
            if (first || q.placed) {
                world.relocate(m.grant, at);
                if (q.who->car) vehicleWorld.noteRelocated(q.who->car, world.tick);
            }
            m.samplePose = at;
            m.velocity = {q.velocity.x, q.velocity.y, q.velocity.z};
            m.sampled = true, m.sampleAtMs = now, m.sampleEveryS = .05f, m.sampleTick = world.tick + 1;
            if (q.jumped) m.lastJumpTick = world.tick + 1;
            const auto posture = q.dead ? PlayerState::dead : q.rises ? PlayerState::gettingUp : q.down ? PlayerState::ragdoll : PlayerState::normal;
            auto &s = m.state;
            if (!s.seen || s.shown.posture != posture) {
                const auto serial = std::uint16_t(s.shown.serial + 1);
                s.shown = {}, s.shown.posture = posture, s.shown.serial = serial;
                s.seen = true, s.changedMs = now;
            }
            s.receivedMs = now;
            weapons::accept(weaponConfig(), m.weapon, q.weapon, now);
            m.weapon.aimTarget = q.who->aimEntity;
        };
        out.hide = [this](const arena::ai::Member &m) { aiShown -= world.markers.erase(m.entity); };
        return out;
    }
    // ---- Skyhook hoverbikes (server/hover_rockets.hpp) ----
    Gameplay::HoverWorld hoverWorld() {
        Gameplay::HoverWorld out;
        const auto of = [this](const std::string &session) -> const Peer * {
            for (const auto &p : peers)
                if (p.phase == Phase::active && id(p) == session) return &p;
            return nullptr;
        };
        out.rider = [this, of](const std::string &session) -> std::optional<hover::Rider> {
            const auto *p = of(session);
            const auto *v = p ? vehicleWorld.seatOf(p->grant.session) : nullptr;
            if (!v || v->controller != p->grant.session || !v->hoverGrant || !p->vehicleScope.hoverbikes) return std::nullopt;
            const auto &s = v->sample;
            return hover::Rider{v->entity, v->instance, {s.pose.x, s.pose.y, s.pose.z}, {s.motion.vx, s.motion.vy, s.motion.vz}, s.pose.heading, s.motion.pitch, v->hoverGrant, 0};
        };
        out.marks = [this](const std::string &instance, double agoMs) {
            std::vector<hover::Mark> list;
            std::set<Id> seated;
            for (const auto &[entity, v] : vehicleWorld.entities()) {
                seated.insert(v.occupants.begin(), v.occupants.end());
                if (v.instance != instance) continue;
                const auto was = v.controller ? vehicleWorld.sampleAt(entity, double(world.tick) - agoMs * world.hz / 1000.) : std::nullopt;
                const auto &s = was ? *was : v.sample;
                hover::Mark m{entity, true, {s.pose.x, s.pose.y, s.pose.z}, {s.motion.vx, s.motion.vy, s.motion.vz}, 2.4, {}};
                for (const Id who : v.occupants) m.people.push_back(std::to_string(who));
                list.push_back(std::move(m));
            }
            for (const auto &[entity, marker] : world.markers)
                if (marker.instance == instance && !arena::ai::isId(marker.grant.session) && !seated.contains(marker.grant.session))
                    list.push_back({entity, false, {marker.pose.x, marker.pose.y, marker.pose.z}, {marker.velocity.x, marker.velocity.y, marker.velocity.z}, 1.1,
                                    {std::to_string(marker.grant.session)}});
            return list;
        };
        out.client = [of](const std::string &session) {
            const auto *p = of(session);
            return p && p->vehicleScope.hoverbikes;
        };
        out.audience = [this](const std::string &instance, const hover::Vec &at, double radius) {
            std::vector<std::string> list;
            for (const auto &p : peers) {
                if (p.phase != Phase::active || !p.vehicleScope.hoverbikes) continue;
                const auto marker = world.markers.find(p.grant.entity);
                if (marker == world.markers.end() || marker->second.instance != instance) continue;
                const auto &pose = marker->second.pose;
                if (std::hypot(pose.x - at.x, pose.y - at.y, pose.z - at.z) <= radius) list.push_back(id(p));
            }
            return list;
        };
        return out;
    }
#endif
    // ---- 0.2.44 player states (server/player_states.hpp) ----
    std::uint64_t stateLogs{};
    /// A state on the player's intent: checked and kept on its marker.
    void takeState(Peer &p, const Message &input, Id now) {
        const auto &in = input.playerState;
        const auto it = world.markers.find(p.grant.entity);
        if (it == world.markers.end()) return;
        auto &self = it->second;
        const PlayerState before = self.state.shown;
        const bool first = !self.state.seen;
        const auto verdict = pstates::accept(playerStates, self.state, in, p.grant.entity, [&](std::uint64_t entity) -> std::optional<pstates::Partner> {
            const auto other = world.markers.find(entity);
            if (other == world.markers.end()) return std::nullopt;
            const auto &q = other->second.pose;
            return pstates::Partner{std::hypot(q.x - self.pose.x, q.y - self.pose.y, q.z - self.pose.z), other->second.instance == self.instance};
        }, now);
        const bool news = verdict == pstates::Verdict::accepted && (first || before.posture != in.posture || before.link != in.link ||
                                                                  before.linkRole != in.linkRole || before.arg != in.arg);
#ifdef SIXM_WITH_GAMEPLAY
        // A runtime hold can arrive just before the final dead posture. It is
        // still this activation, but a delayed intent from a previous grant is not.
        if (pstates::deathEdge(verdict, first, before, in) && gameplay && p.gameplay && p.authenticated && p.admittedOnce &&
            input.grant == p.grant.version && input.sequence > self.sequence && (!self.sequence || input.stamp >= self.stamp)) {
            const auto selection = p.readySelection ? p.readySelection : p.resumeSelection;
            if (selection) gameplay->observeNativeDeath(id(p), selection);
        }
#endif
        if ((news || verdict == pstates::Verdict::refused) && (++stateLogs <= 200 || stateLogs % 100 == 1))
            std::cout << "{\"event\":\"player_state\",\"session\":" << p.grant.session << ",\"posture\":\""
                      << pstate::postureName(in.posture) << "\",\"arg\":" << in.arg << ",\"link\":" << in.link << ",\"role\":"
                      << unsigned(in.linkRole) << ",\"accepted\":" << (verdict == pstates::Verdict::refused ? "false" : "true") << "}\n";
    }
    /// The checked state of the player `m` shows, on the record to viewer `p` when it is due (an enter while not plain, a
    /// change, a refresh).
    void attachState(Peer &p, Message &m) {
        const auto it = world.markers.find(m.entity);
        if (it == world.markers.end()) return;
        const Id now = millis();
        auto &sent = p.statesSent[m.entity];
        if (m.kind == Kind::enter) sent = {};
        if (!pstates::due(it->second.state, m.kind == Kind::enter, sent, now)) return;
        m.hasPlayerState = true;
        m.playerState = pstates::forward(it->second.state, now);
        sent = {m.playerState, now ? now : 1};
    }
    /// 0.2.43 shared traffic: the player's enter/jack/exit state (tag 17) on its poses, while it is fresh (2 s).
    void attachEntering(Message &m) {
        const auto it = world.markers.find(m.entity);
        if (it == world.markers.end() || !it->second.entering.flags || millis() - it->second.enteringMs > 2000) return;
        m.hasEntering = true;
        m.entering = it->second.entering;
    }
    /// The checked state of the player `m` shows, on the record to viewer `p` when it is due (WEAPONS.md 3b rates).
    void attachWeapon(const Peer &p, Message &m) {
        const auto it = world.markers.find(m.entity);
        if (!p.weapons || it == world.markers.end() || !it->second.weapon.seen) return;  // older viewers get nothing
        const auto &t = it->second.weapon;
        weapons::Subject subject;
        const Peer *owner = ownerOf(m.entity);
#ifdef SIXM_WITH_GAMEPLAY
        if (owner && gameplay) {
            const auto session = id(*owner);
            subject.alive = !gameplay->dead(session);
            subject.protectedNow = gameplay->damageProtected(session);
        }
#endif
        if (p.vehicles) subject.inVehicle = vehicleWorld.seatOf(it->second.grant.session) != nullptr;
        std::optional<float> targetDist;
        if (t.aimTarget)
            if (const auto target = world.markers.find(t.aimTarget); target != world.markers.end())
                targetDist = std::hypot(target->second.pose.x - it->second.pose.x, target->second.pose.y - it->second.pose.y,
                                        target->second.pose.z - it->second.pose.z);
        if (const auto w = weapons::forRecord(t, subject, p.weapons, m.kind == Kind::enter, p.grant.entity, targetDist, millis())) {
            m.hasWeapon = true;
            m.weapon = *w;
        }
    }
    /// C013: a driver's sample for the vehicle entity it controls.
    void vehicleSample(Peer &p, const Message &m, Id now) {
#ifdef SIXM_WITH_GAMEPLAY
        if (!p.vehicles || !gameplay || m.jump) {
            p.reject(Reason::phase, "vehicle-sample", stats);
            return;
        }
        if (++p.inputs > 120)
            return;  // over the shared input budget: dropped quietly (no log flood)
        const auto *e = vehicleWorld.propose(p.grant.session, m);
        if (!e)
            return;  // not the controller, an old grant or an old sequence (counted)
        const Id entity = e->entity, spawn = e->spawn;
        const std::string vehicleId = e->vehicleId;
        if (e->lentTo) {  // super strength: it carries or threw this car, nobody sits in it
            const bool ok = vehicleWorld.lentAllows(entity, m.vehicle, world.tick, world.hz) && gameplay->placeVehicle(vehicleId, spawn, m.vehicle);
            vehicleWorld.settle(entity, m, ok, world.tick);
            if (ok) p.deadline = (std::max)(p.deadline, now + 5000);
            return;
        }
        // Never refused for speed (0.2.41.6): a jump no driving explains is taken as a relocation by the gameplay
        // side. Viewers then get the next pose as a teleport (placed there, no drive across the map), when the jump
        // is one: the client flagged it or the server had to relocate, and it is further than the car's speed explains.
        const auto drive = gameplay->driveVehicle(id(p), vehicleId, spawn, m.vehicle, m.teleport != 0);
        const bool ok = drive.ok;
        if (ok && (drive.relocated || m.teleport) && vehicleWorld.isJump(entity, m.vehicle, world.tick, world.hz))
            vehicleWorld.noteRelocated(entity, world.tick);
        vehicleWorld.settle(entity, m, ok, world.tick);
        if (ok)
            p.deadline = (std::max)(p.deadline, now + 5000);
#else
        (void)now;
        (void)m;
        p.reject(Reason::phase, "vehicle-sample", stats);
#endif
    }
    /// C013: reconciles vehicle entities with the gameplay vehicle service; occupants' avatars
    /// ride with their vehicle.
    void syncVehicles() {
#ifdef SIXM_WITH_GAMEPLAY
        if (!gameplay)
            return;
        if (!vehicleRadiusSet) {  // [vehicles] stream_radius_m, once the gameplay configuration is loaded
            vehicleRadiusSet = true;
            if (const double r = gameplay->vehicleStreamRadius(); r > 0)
                vehicleWorld = VehicleWorld(static_cast<float>(r), static_cast<float>(r * 1.1));
            if (const double a = gameplay->vehicleAirRadius(); a > 0)
                vehicleWorld.setAirRadius(static_cast<float>(a), static_cast<float>(a * 1.1));
        }
        auto result = vehicleWorld.sync(gameplay->spawnedVehicles(), [this] { return world.allocate(); },
            [this](Id session) {
                return std::any_of(peers.begin(), peers.end(),
                                   [&](const Peer &p) { return p.grant.session == session && p.vehicles && p.phase == Phase::active &&
                                       (!info.requireRuntimeReady || p.readySelection) && gameplay->mayMove(id(p)); });
            }, world.tick);
        for (const auto &b : result.back)
            if (VehicleSample at; at.pose = b.pose, gameplay->placeVehicle(b.vehicle, b.spawn, at)) {
                vehicleWorld.noteRelocated(b.entity, world.tick);
                std::cout << "{\"event\":\"power_car_back\",\"entity\":" << b.entity << "}\n";
            }
        // Unlink first: a respawn within one tick both unlinks the old entity and links the new one.
        for (const auto &vehicle : result.unlinked)
            gameplay->linkVehicleEntity(vehicle, 0);
        for (const auto &[vehicle, entity] : result.linked)
            gameplay->linkVehicleEntity(vehicle, entity, vehicleWorld.entities().at(entity).spawn);
        // A driver whose client stopped sending the car's samples (its car is gone or it left it without a "get out")
        // loses the seat: no stale driver stays at a frozen car (0.2.41). 15 s quiet after driving, 60 s without any
        // sample since the grant (the car may take that long to load).
        for (const auto &[session, vehicle] : vehicleWorld.staleDrivers(world.tick, 15 * world.hz, 60 * world.hz))
            gameplay->releaseDriver(std::to_string(session), vehicle);
#endif
    }
    void pinOccupants() {
        // A driver's avatar is held at the car only while its client is driving it (samples accepted within 2 s):
        // otherwise the player's own movement moves it (VehicleWorld::holds).
        for (auto &[_, marker] : world.markers)
            if (const auto *v = vehicleWorld.seatOf(marker.grant.session); v && vehicleWorld.holds(marker.grant.session, world.tick, 2 * world.hz))
                world.pin(marker, v->sample.pose, {v->sample.motion.vx, v->sample.motion.vy, v->sample.motion.vz});
    }
    /// Proximity voice: who is where, as the relay needs it (docs/VOICE.md).
    std::vector<VoicePeer> voicePeers() const {
        std::vector<VoicePeer> out;
        for (const auto &p : peers) {
            if (p.phase != Phase::active || !p.voice) continue;
            VoicePeer v{p.grant.session, p.grant.player, p.grant.entity, true};
            if (const auto it = world.markers.find(p.grant.entity); it != world.markers.end()) {
                v.inWorld = true;
                v.pose = it->second.pose;
                v.instance = it->second.instance;
            }
            v.visible = &p.view.visible;
            v.queuedRecords = p.io->queuedRecords();
            v.queuedBytes = p.io->queuedBytes();
            out.push_back(std::move(v));
        }
        return out;
    }
    void sendVoice(VoiceOut &out) {
        for (auto &p : peers)
            if (p.grant.session == out.session && p.phase == Phase::active && p.voice) {
                try {
                    p.send(out.message);
                } catch (const std::exception &) {  // a full queue: this listener misses the frame
                }
                return;
            }
    }
    void voiceTick() {
        if (!voices.config().enabled) return;
        for (auto &out : voices.tick(millis(), voicePeers()))
            sendVoice(out);
    }
    void dispatch(Peer &p, const Message &m) {
        if (p.phase == Phase::hello && m.kind == Kind::info) {
            answerStatus(p, m);
            return;
        }
        if (p.phase == Phase::hello && m.kind == Kind::hello) {
            // A011: with TLS required, a plain connection may ask for status but not join.
            if (info.tls == "required" && !p.io->secure()) {
                p.reject(Reason::insecure, "tls-required", stats);
                return;
            }
            auto reason = incompatibility(m);
            if (reason != Reason{}) {
                p.reject(reason, "hello", stats);
                return;
            }
            // 0.2.41.1: a client older than the server's minimum (or naming no release: 0.2.41 and older) is told to
            // update. Older clients show the tag-8 sentence as is.
            if (!release::admitted(m.release, info.minClientVersion)) {
                p.reject(Reason::version, "client-version", stats, release::updateRequiredText(info.minClientVersion));
                return;
            }
            // A014: the client's compatibility host, if named. Malformed names are refused;
            // the name itself grants nothing.
            if (!m.compat.empty() && !compat::validToken(m.compat)) {
                p.reject(Reason::malformed, "host-name", stats);
                return;
            }
            p.host = m.compat;
            if (!compat::hostAllowed(p.host, info.allowedHosts)) {
                std::string allowed;
                for (const auto &h : info.allowedHosts) allowed += (allowed.empty() ? "" : ",") + h;
                p.reject(Reason::capability, "host", stats,
                         "host=" + std::string(p.host.empty() ? "unspecified" : compat::family(p.host)) + ";allowed=" + allowed);
                return;
            }
            p.grant = world.reserve();
            Message reply{Kind::welcome};
            reply.major = majorVersion;
            reply.minor = std::min(minorVersion, m.minor);
            reply.world = epoch;
            reply.session = p.grant.session;
            reply.player = p.grant.player;
            reply.entity = p.grant.entity;
            reply.grant = p.grant.version;
            reply.hz = world.hz;
            reply.caps = markerCapability;
            p.playerTags = reply.minor >= 2 && (m.caps & playerTagCapability);
            if (p.playerTags) reply.caps |= playerTagCapability;
            if (frameId && reply.minor >= 2 && (m.caps & spatialCapability)) {
                p.spatial = true;
                p.jumps = (m.caps & jumpCapability) != 0;
                if (p.jumps) reply.caps |= jumpCapability;
                reply.caps |= spatialCapability;
                reply.frameId = frameId;
                reply.frameEpoch = epoch;
            }
#ifdef SIXM_WITH_GAMEPLAY
            if (gameplay && (m.caps & gameplayCapability) && reply.minor >= 2) {
                reply.caps |= gameplayCapability;
                p.gameplay = true;
            }
            // C013: vehicle entities need the spatial frame and the gameplay vehicle service.
            if (p.gameplay && p.spatial && (m.caps & vehicleCapability)) {
                reply.caps |= vehicleCapability;
                p.vehicles = true;
            }
#endif
#ifdef SIXM_WITH_GAMEPLAY
            if (p.gameplay && (m.caps & lookCapability)) reply.caps |= lookCapability;
            // 0.2.43: starter weapons, player.starter_weapons on joining and after a respawn (server/starter_weapons.hpp).
            if (p.gameplay && (m.caps & starterWeaponsCapability)) reply.caps |= starterWeaponsCapability;
            // Skyhook hoverbikes, only where [hoverbike] is on (server/hover_rockets.hpp).
            if (gameplay && gameplay->hoverbikesEnabled() && p.gameplay && p.spatial && p.vehicles && (m.caps & hoverbikeCapability)) {
                reply.caps |= hoverbikeCapability;
                p.vehicleScope.hoverbikes = true;
            }
            // 0.2.46: the press-E prompts resources show (server/interact.hpp).
            if (p.gameplay && p.spatial && (m.caps & interactCapability)) reply.caps |= interactCapability;
            // 0.2.41.3: a teleport, a door or a fall moves the avatar where the game put it (shared/relocation.hpp).
            if (p.gameplay && p.spatial && (m.caps & relocationCapability)) {
                reply.caps |= relocationCapability;
                p.relocations = true;
            }
            // 0.2.42: movement faster than 10 m/s follows the game instead of a relocation every 3 s.
            if (p.gameplay && p.spatial && fastMotion > 1.f && (m.caps & fastMotionCapability)) {
                reply.caps |= fastMotionCapability;
                p.fastMotion = true;
            }
            // 0.2.43: one look per SixM car for every player (server/vehicle_looks.hpp).
            if (p.vehicles && (m.caps & vehicleLookCapability)) reply.caps |= vehicleLookCapability;
            // 0.2.43: the server's pedestrians, only while [population] is on (else the client keeps its own).
            // Pedestrians and cars are granted separately (0.2.43 stages 5-6): a client shows only the classes it was granted
            // and keeps the game's own for the rest. Cars need the client to ask for both bits.
            if (population && p.gameplay && p.spatial && (m.caps & populationCapability)) {
                if (population->pedestrians()) {
                    reply.caps |= populationCapability;
                    p.peds = true;
                    // Review fix 6: the game turns its own cops off only where the server sends police of its own.
                    if (population->police().enabled() && (m.caps & policeCapability)) reply.caps |= policeCapability;
                }
                if (population->cars() && (m.caps & trafficCapability)) {
                    reply.caps |= trafficCapability;
                    p.cars = true;
                }
                p.population = p.peds || p.cars;
                // Shared world v1: each bit only while its switch is on and with the pedestrians it builds on.
                const auto grant = [&](bool on, Id bit, bool &flag) {
                    if (on && p.peds && (m.caps & bit)) reply.caps |= bit, flag = true;
                };
                grant(population->npcCombat(), npcCombatCapability, p.npcCombat);
                grant(population->handover(), npcHandoverCapability, p.handover);
                grant(population->robberyClerks(), robberyClerkCapability, p.clerks);
                grant(population->crewDispatch(), crewDispatchCapability, p.crew);
                // 0.2.43 fix: its game reports pavement, lanes and kerbs around its player, so people and cars appear
                // wherever the player is (not only where players walked or drove before).
                if (p.population && (m.caps & spotCapability)) {
                    reply.caps |= spotCapability;
                    p.spots = true;
                }
                // 0.2.43 teleport prewarm: its game says where it just put the player and holds the screen dark until the
                // server's people and cars there are created (shared/prewarm.hpp).
                if (p.population && (m.caps & prewarmCapability)) {
                    reply.caps |= prewarmCapability;
                    p.prewarm = true;
                }
            }
            // People who drive for a script: their own bit, so that a server without its own street has them too and an older
            // client, which would not know their order, never sees one.
            if (population && population->drivers() && p.gameplay && p.spatial && (m.caps & npcDriverCapability)) {
                reply.caps |= npcDriverCapability;
                p.drivers = p.population = true;
            }
            if (p.gameplay && (m.caps & contentCapability)) {
                reply.caps |= contentCapability;
                p.content = true;
            }
            // Server-sent game content (docs/developers/STREAM_CONTENT.md): only while gameplay.toml [stream] is on.
            if (p.content && (m.caps & streamCapability) && gameplay->stream().config().enabled) {
                reply.caps |= streamCapability;
                p.stream = true;
                if (m.caps & streamSoundCapability) {
                    reply.caps |= streamSoundCapability;
                    p.streamSound = true;
                }
            }
            // 0.2.43: weapon sync (draw, aim, shots, reloads shown to other players; WEAPONS.md). Needs the shared frame.
            if (p.gameplay && p.spatial && (m.caps & weaponCapability) && gameplay->weaponConfig().enabled) {
                reply.caps |= weaponCapability;
                p.weapons = true;
            }
            // 0.2.43: shared robbery world state (server/robbery_world_service.hpp), only while [robbery_world] is on.
            if (p.gameplay && p.spatial && (m.caps & robberyWorldCapability) && gameplay->robberyWorldEnabled())
                reply.caps |= robberyWorldCapability;
#endif
            // Smooth sync (DESIGN-SMOOTH-SYNC 3B/3D/3E): the game's own position in intents and velocities on poses need the
            // spatial frame; batches and per-viewer rates only with them. --smooth-sync 0 grants none (as before).
            if (replication.smoothSync && p.spatial && (m.caps & playerSampleCapability)) {
                reply.caps |= playerSampleCapability;
                p.samples = true;
                if (m.caps & poseBatchCapability) {
                    reply.caps |= poseBatchCapability;
                    p.batches = true;
                }
                if (m.caps & adaptiveRateCapability) {
                    reply.caps |= adaptiveRateCapability;
                    p.adaptive = true;
                }
            }
            // 0.2.44 player states (tag 19): postures, scenarios, carry links. Needs the spatial frame only.
            if (playerStates.enabled && p.spatial && (m.caps & playerStateCapability)) {
                reply.caps |= playerStateCapability;
                p.states = true;
            }
#ifdef SIXM_WITH_GAMEPLAY
            // Powers (tag 23), only where [powers] is enabled; the samples carry the flight itself.
            if (gameplay && gameplay->powersEnabled() && p.gameplay && p.spatial && p.samples && (m.caps & powersCapability)) {
                reply.caps |= powersCapability;
                p.powers = true;
                if (gameplay->hexEnabled() && (m.caps & hexCapability)) reply.caps |= hexCapability, p.hexes = true;
            }
            if (gameplay && gameplay->arenasEnabled() && p.gameplay && p.spatial && p.samples && (m.caps & arenaCapability)) {
                reply.caps |= arenaCapability;
                p.arenas = true;
            }
            if (gameplay && gameplay->downedMode()) {
                if (!p.states || !(m.caps & downedCapability)) {
                    p.reject(Reason::capability, "downed-mode", stats, "missing=downed,player-states");
                    return;
                }
                reply.caps |= downedCapability;
            }
#endif
            if (voices.config().enabled && reply.minor >= 2 && (m.caps & voiceCapability)) {
                reply.caps |= voiceCapability;
                p.voice = true;
#ifdef SIXM_WITH_GAMEPLAY
                if (p.gameplay && (m.caps & voiceChannelCapability)) {  // msix.voice (server/voice_channels.hpp)
                    reply.caps |= voiceChannelCapability;
                    voices.channels().setClient(p.grant.session);
                }
#endif
            }
            if (info.requireRuntimeReady) {
                if (!p.gameplay || !p.spatial || !(m.caps & runtimeReadyCapability)) {
                    const Id need = gameplayCapability | spatialCapability | runtimeReadyCapability;
                    p.reject(Reason::capability, "runtime-ready", stats, "missing=" + compat::describe(need & ~(reply.caps | (m.caps & runtimeReadyCapability))));
                    return;
                }
                reply.caps |= runtimeReadyCapability;
                p.spawnTarget=(m.caps & spawnTargetCapability)!=0;
                if (info.requireSpawnTarget && !p.spawnTarget) {
                    p.reject(Reason::capability, "spawn-target", stats,"missing=spawn-target");
                    return;
                }
                if (p.spawnTarget) reply.caps |= spawnTargetCapability;
            }
            // A014: operator requirements, checked against what was granted, not claimed.
            if (const Id missing = info.requiredCaps & ~reply.caps) {
                p.reject(Reason::capability, "required-capability", stats, "missing=" + compat::describe(missing));
                return;
            }
            std::cout << "{\"event\":\"admit\",\"session\":" << p.grant.session << ",\"host\":\""
                      << jsonEscape(p.host.empty() ? std::string("unspecified") : p.host) << "\",\"caps\":\""
                      << compat::describe(reply.caps) << "\",\"release\":\"" << (m.release.empty() ? "unspecified" : m.release) << "\"}\n";
#ifdef SIXM_WITH_GAMEPLAY
            if (gameplay && (reply.caps & vehicleLookCapability)) gameplay->setVehicleLookClient(id(p), true);
            if (gameplay && (reply.caps & robberyWorldCapability)) gameplay->setRobberyWorldClient(id(p), true);
            if (gameplay && (reply.caps & starterWeaponsCapability)) gameplay->setStarterWeaponsClient(id(p), true);
            if (gameplay && (reply.caps & interactCapability)) gameplay->setInteractClient(id(p), true);
            if (gameplay && p.powers) gameplay->setPowersClient(id(p), true);
            if (gameplay && p.hexes) gameplay->setHexClient(id(p));
            if (gameplay && p.arenas) gameplay->setArenaClient(id(p), true);
#endif
            p.send(reply);
            p.transition(Phase::accept);
            return;
        }
        if (!p.grant.session || m.session != p.grant.session) {
            p.reject(Reason::phase, "session", stats);
            return;
        }
        if (m.kind == Kind::bye) {
            p.graceful = true;
            p.transition(Phase::closing);
            return;
        }
#ifdef SIXM_WITH_GAMEPLAY
        if (p.phase == Phase::active && p.gameplay && (m.kind == Kind::login || m.kind == Kind::command)) {
            p.deadline = (std::max)(p.deadline, millis() + 5000);
            if (m.kind == Kind::login) {
                startLogin(p, m.text);
            } else if (p.relocations && relocation::isCommand(m.text)) {
                reply(p, m.request, relocateAvatar(p, m.text));
            } else if (p.prewarm && prewarm::isCommand(m.text)) {
                reply(p, m.request, prewarmArea(p, m.text));
            } else if (p.weapons && (m.text == "weapon-aim" || m.text.starts_with("weapon-aim "))) {
                reply(p, m.request, weaponAim(p, m.text));
            } else {
                ResumeWindow window{};
                const ResumeWindow *resume = nullptr;
                if (p.resumeSelection && p.resumeSelection == gameplay->selectedActivation(id(p))) {
                    window = {p.resumeFrom, millis() - p.resumeSince};
                    resume = &window;
                }
                reply(p, m.request, gameplay->command(id(p), m.text, m.request, info.requireRuntimeReady ? frameId : 0, epoch,
                    p.readySelection && p.readySelection==gameplay->readySelection(id(p)), p.spawnTarget ? (p.offeredSelection ? &p.spawnPose : &world.spawn) : nullptr, resume,
                    // Area admission is only for first entry without a more specific server target.
                    resume || p.farSpawn ? 0.f : static_cast<float>(info.admissionRadius), p.farSpawn,
                    info.marinaSpawns ? std::function<bool(Pose)>([&](Pose observed) {
                        if (!p.offeredSelection || p.offeredSelection!=gameplay->selectedActivation(id(p))) return false;
                        // 0.2.43 owner's live test (F8 Edit Appearance, another person: sent to the marina): a resume is
                        // where the game already has the player's body (a body change, a pause, a reconnect); a car or a
                        // player standing next to it is normal there, so the clear-spawn check (meant for a spot the
                        // server chooses) does not apply to it. Before, a car within 6 m or a player within 2 m dropped
                        // the resume and offered a marina berth.
                        if (resume && withinResume(observed, resume->last, resume->elapsedMs)) return true;
                        // A crowded marina slot (marina::choose) is checked against vehicles only, as when it was offered.
                        if (p.anySlot || clearSpawn(p,observed,p.crowdedSlot)) return true;
                        // The saved return point may now hold another actor. Offer a reserved marina
                        // position rather than retrying the same blocked return until timeout.
                        if (p.resumeSelection && !p.readySelection) {
                            p.resumeSelection=0;
                            p.offeredSelection=0;
                        }
                        return false;
                    }) : std::function<bool(Pose)>{}));
            }
            return;
        }
#endif
        if (p.phase == Phase::accept && m.kind == Kind::accept) {
            indexPeers();
            emitView(p, false);
            p.baseline = world.tick;
            Message end{Kind::baselineEnd};
            end.session = m.session;
            end.tick = p.baseline;
            p.send(end);
            p.transition(Phase::ack);
            return;
        }
        if (p.phase == Phase::ack && m.kind == Kind::ack && m.tick == p.baseline) {
            if (info.requireRuntimeReady) p.loadingSince = millis();
            else if (info.auth != "sixm") world.join(p.grant);
            indexPeers();
            emitView(p, true);
            Message ready{Kind::ready};
            ready.session = m.session;
            p.send(ready);
            p.transition(Phase::active);
            std::cout << "{\"event\":\"join\",\"session\":" << m.session
                      << ",\"entity\":" << p.grant.entity << "}\n";
            return;
        }
#ifdef SIXM_WITH_GAMEPLAY
        if (p.phase == Phase::active && m.kind == Kind::fetch) {
            if (!p.content) {
                p.reject(Reason::phase, "fetch", stats);
                return;
            }
            answerFetch(p, m);
            return;
        }
#endif
        if (p.phase == Phase::active && (m.kind == Kind::voice || m.kind == Kind::voiceState)) {
            if (!p.voice) {
                p.reject(Reason::phase, "voice", stats);
                return;
            }
            if (m.kind == Kind::voiceState) {
                voices.selfState(p.grant.session, m.voiceFlags);
                return;
            }
            const auto peersNow = voicePeers();
            const auto self = std::find_if(peersNow.begin(), peersNow.end(), [&](const VoicePeer &v) { return v.session == p.grant.session; });
            if (self == peersNow.end()) return;
            for (auto &out : voices.relay(millis(), *self, m, peersNow))
                sendVoice(out);
            return;
        }
#ifdef SIXM_WITH_GAMEPLAY
        if (p.phase == Phase::active && m.kind == Kind::ownedSamples) {
            if (!p.population || !population) {
                p.reject(Reason::phase, "owned-samples", stats);
                return;
            }
            const Id now = millis();
            if (world::admitSampleRecord(p.samplesWindow, p.samplesInWindow, now)) population->samples(p.grant.session, m, std::int64_t(now));
            else ++population->sampleRecordsDropped;  // counted (population_stats); never held against the player
            p.deadline = (std::max)(p.deadline, now + 5000);
            return;
        }
        if (p.phase == Phase::active && m.kind == Kind::spotReport) {
            if (!p.spots || !population) {
                p.reject(Reason::phase, "spots", stats);
                return;
            }
            const Id now = millis();
            if (now - p.spotsWindow >= 1000) p.spotsWindow = now, p.spotsInWindow = 0;
            if (++p.spotsInWindow > 2) return;  // the game reports about once a second; the rest are dropped
            const auto marker = world.markers.find(p.grant.entity);
            if (marker == world.markers.end()) return;
            const auto &pose = marker->second.pose;
            population->streetHeard(p.grant.session, std::int64_t(now));
            population->spots(marker->second.instance, {pose.x, pose.y, pose.z}, m.spots, std::int64_t(now));
            p.deadline = (std::max)(p.deadline, now + 5000);
            return;
        }
        if (p.phase == Phase::active && m.kind == Kind::carUpdate) {
            if (!(p.cars || p.drivers) || !population) {
                p.reject(Reason::phase, "car-look", stats);
                return;
            }
            const Id now = millis();
            if (!p.claimWindows.admitPaint(now)) {  // at most 8 paint reports a second; the rest are dropped and counted
                ++population->paintRecordsDropped;
                return;
            }
            if (m.status & carWrecked) {  // a script's car it runs
                if (population->carWreck(p.grant.session, m))
                    std::cout << "{\"event\":\"npc_driver_wrecked\",\"session\":" << p.grant.session << ",\"entity\":" << m.entity << "}\n";
                return;
            }
            const auto before = population->looksAccepted;
            for (auto &out : population->carLook(p.grant.session, m)) sendPopulation(out);
            if (!quietConsole) std::cout << "{\"event\":\"car_look\",\"session\":" << p.grant.session << ",\"entity\":" << m.entity << ",\"accepted\":"
                      << (population->looksAccepted != before ? "true" : "false") << "}\n";
            return;
        }
        if (p.phase == Phase::active && m.kind == Kind::claim) {
            if (!(p.cars || p.drivers) || !population) {
                p.reject(Reason::phase, "claim", stats);
                return;
            }
            const Id now = millis();
            if (!p.claimWindows.admitClaim(now)) {  // at most 4 claims a second; the rest are dropped and counted
                ++population->claimRecordsDropped;
                return;
            }
            const auto refusedBefore = population->claimsRefused;
            for (auto &out : population->claim(p.grant.session, m, std::int64_t(now))) sendPopulation(out);
            std::cout << "{\"event\":\"car_claim\",\"session\":" << p.grant.session << ",\"entity\":" << m.entity
                      << ",\"reason\":" << m.reason << ",\"accepted\":" << (population->claimsRefused == refusedBefore ? "true" : "false")
                      << "}\n";
            return;
        }
#endif
        if (p.phase == Phase::active && m.kind == Kind::intent) {
            if ((m.jump && !p.jumps) || (m.hasWeapon && !p.weapons) || (m.hasPlayerSample && !p.samples) ||
                (m.hasPlayerState && !p.states) || (m.hasPowerState && !p.powers) || p.spatial != bool(m.frameId) ||
                (p.spatial && (m.frameId != frameId || m.frameEpoch != epoch))) {
                p.reject(Reason::phase, "intent", stats);
                return;
            }
            auto now = millis();
            if (now - p.window >= 1000) {
                p.window = now;
                p.inputs = 0;
            }
            // 0.2.44: before the movement gates, so a player whose game is away (dead, a body change) still reports its
            // state on its held marker; only an entity in the world has one.
            if (m.hasPlayerState && m.session == p.grant.session && m.entity == p.grant.entity) takeState(p, m, now);
#ifdef SIXM_WITH_GAMEPLAY
            if ((m.hasPowerState || m.hasPowerAim) && m.session == p.grant.session && m.entity == p.grant.entity) takePower(p, m, now);
            // Movement needs an active character (anti-cheat: no moving from the login menu).
            if (p.gameplay && !gameplay->mayMove(id(p))) {
                p.deadline = (std::max)(p.deadline, now + 5000);
                return;
            }
#endif
            if (info.requireRuntimeReady && !p.readySelection) {
                if (p.heldInputs.flooding(now)) p.reject(Reason::capacity, "held-inputs", stats);
                else p.deadline = (std::max)(p.deadline, now + 5000);
                return;
            }
            if (m.hasWeapon) takeWeapon(p, m.weapon, now);  // 0.2.43: after the same gates as movement
            if (p.cars || p.drivers)  // 0.2.43 shared traffic: entering/jacking/exiting a shared car
                if (auto mk = world.markers.find(p.grant.entity); mk != world.markers.end()) mk->second.intentMs = now;
            if (m.hasEntering && (p.cars || p.drivers))
                if (auto mk = world.markers.find(p.grant.entity); mk != world.markers.end()) {
                    if (mk->second.entering != m.entering)
                        std::cout << "{\"event\":\"car_entering\",\"session\":" << p.grant.session << ",\"car\":" << m.entering.car
                                  << ",\"seat\":" << int(m.entering.seat) << ",\"flags\":" << int(m.entering.flags) << "}\n";
                    mk->second.entering = m.entering;
                    mk->second.enteringMs = now;
                }
            if (m.hasVehicle) {  // C013: after the same character and readiness gates as movement
                vehicleSample(p, m, now);
                return;
            }
            if (m.hasPlayerSample) {  // smooth sync B: the game's own position and velocity (World::sample)
                float limit = 10.f * (p.fastMotion ? fastMotion : 1.f);
#ifdef SIXM_WITH_GAMEPLAY
                if (p.powers && gameplay) limit = (std::max)(limit, gameplay->powerSpeed(id(p)));  // never lower than without
                if (p.hexes && gameplay && p.inputs < 120 && world.markers.count(p.grant.entity) && gameplay->hexStepped(id(p), m.playerSample.pose)) {
                    const Pose from = world.markers.at(p.grant.entity).pose, to = m.playerSample.pose;
                    if (world.relocate(p.grant, to)) {
                        p.relocatedAt = now;
                        std::cout << "{\"event\":\"player_gate\",\"session\":" << p.grant.session << ",\"jump_m\":"
                                  << std::round(std::hypot(to.x - from.x, to.y - from.y, to.z - from.z) * 10) / 10 << "}\n";
                    }
                }
#endif
                const auto verdict = ++p.inputs > 120 ? SampleVerdict::refused
                                                      : world.sample(p.grant, m, limit, now);
                if (verdict == SampleVerdict::refused)
                    std::cout << "{\"event\":\"input_rejected\",\"session\":" << m.session << "}\n";
                else
                    p.deadline = (std::max)(p.deadline, now + 5000), ++p.traffic.samplesIn;
                if (verdict == SampleVerdict::clamped) ++samplesClamped;
                return;
            }
            if (++p.inputs > 120 || !world.intent(p.grant, m, p.fastMotion ? fastMotion : 1.f))
                std::cout << "{\"event\":\"input_rejected\",\"session\":" << m.session << "}\n";
            else
                p.deadline = (std::max)(p.deadline, now + 5000), ++p.traffic.intentsIn;
            return;
        }
        p.reject(Reason::phase, "record", stats);
    }

  public:
    ServerInfo info;
    /// 0.2.41.1: how often nearby entities are replicated (see step()).
    struct Replication {
        unsigned snapshotHz = 20;       // nearby players and vehicles; 10: only the snapshots (as before)
        size_t fullRatePlayers = 16;    // the nearest players in view at snapshotHz; the rest at 10 Hz
        float fullRateVehicleM = 150;   // vehicles within this distance at snapshotHz; farther ones at 10 Hz
        // Smooth sync (DESIGN-SMOOTH-SYNC 3B/3D/3E): granted at all (--smooth-sync), the player interest of an
        // adaptive-rate viewer (--player-interest-m, leave 1/6 further, nearest maxOthers), and its byte budget per tick
        // (--pose-budget-bytes).
        bool smoothSync = true;
        float playerInterestM = 150;
        size_t maxOthers = 31;
        size_t budgetBytes = 4096;
        world::Scheduler::Rates rates;
    } replication;
    pstates::Config playerStates;  // 0.2.44 player states (--player-states)
    std::uint64_t samplesClamped{};
    /// 0.2.42: the longest movement intent of a client with fastMotionCapability, in units of 10 m/s
    /// (--fast-motion-mps / 10; 1: the capability is never granted).
    float fastMotion = fastMotionLimit;
    bool quietConsole{};
    Server(unsigned hz, Id frame, Pose spawn) : world(hz, spawn), frameId(frame) { if (!epoch) epoch = 1; }
    void prepareStatus() { statusText = buildStatusText(); }
    void configureVoice(const VoiceConfig &c) { voices = VoiceRelay(c); }
    VoiceRelay &voiceRelay() { return voices; }
#ifdef SIXM_WITH_GAMEPLAY
    bool syntheticAuth() const { return gameplay && gameplay->listing().synthetic; }
    /// A011 follow-up: SixM join tokens name the server's TLS key; accounts need TLS.
    /// The account check once at startup, when logins need it (server/account_status.hpp).
    void checkAccountServiceAtStartup() { startAccountCheck(); }
    void bindServerKey() {
        if (!gameplay || info.auth.find("sixm") == std::string::npos)
            return;
        if (info.tlsPin.empty())
            throw std::runtime_error("SixM accounts need TLS (join tokens are bound to the server's TLS key): do not use --tls off");
        gameplay->bindServerKey(info.tlsPin);
        info.tokenAudience = gameplay->listing().tokenAudience;
    }
    void enableGameplay(const std::string &data, bool console) {
        accountStatusFile = (std::filesystem::path(data) / "state" / "account-status.json").string();
        gameplay = Gameplay::open(data, [this](const std::string &session, const std::string &why) {
            if (auto *p = find(session); p && p->phase != Phase::closing) {
                std::cout << "{\"event\":\"kick\",\"session\":" << session << ",\"reason\":\"" << jsonEscape(why) << "\"}\n";
                p->reject(Reason::kicked, "kick", stats);
            }
        }, console, [this](const std::string &session) -> std::optional<Gameplay::SpatialState> {
            auto *p = find(session);
            if (!p || p->phase != Phase::active) return {};
            auto it = world.markers.find(p->grant.entity);
            if (it == world.markers.end()) return {};
            Gameplay::SpatialState state{it->first, frameId, epoch, world.tick, it->second.pose, it->second.speedMps};
            if (it->second.sampled) {  // combat's teleport check measures a jump between the game's samples
                state.sampleMs = it->second.sampleMs;
                state.sampleTime = it->second.sampleTime;
            }
            // 0.2.43: the weapon state for combat's hit cross-check ([combat] weapon_checks).
            if (const auto &w = it->second.weapon; p->weapons && w.seen)
                state.weapon = weapons::Evidence{true, w.receivedMs, w.shown.weapon, w.previousWeapon, w.previousUntil, p->weaponShots,
                                                 w.shown.flags, weapon::yawFromWire(w.shown.aimYaw), w.shotMs, w.aimMs};
            const auto &m = it->second;
            state.onFoot = !vehicleWorld.seatOf(p->grant.session) &&
                           !((m.entering.flags & enteringSeated) && millis() - m.enteringMs <= 2000);
            state.flying = m.power.shown.has(PowerState::flying);
            return state;
        }, [this](const std::string &session) -> std::optional<std::vector<Gameplay::VisiblePlayer>> {
            auto *viewer = find(session);
            if (!viewer || viewer->phase != Phase::active) return {};
            std::vector<Gameplay::VisiblePlayer> visible;
            for (const auto &other : peers) {
                if (&other == viewer || other.phase != Phase::active ||
                    gameplay->instanceOf(session)!=gameplay->instanceOf(id(other))) continue;
                auto it = viewer->view.visible.find(other.grant.entity);
                const auto marker = world.markers.find(other.grant.entity);
                if (it != viewer->view.visible.end() && marker != world.markers.end())
                    visible.push_back({other.grant.session, other.grant.player, it->first, it->second,
                                       marker->second.pose, marker->second.speedMps});
            }
            if (aiShown)
                for (const auto &[entity, generation] : viewer->view.visible)
                    if (const auto it = world.markers.find(entity); it != world.markers.end() && arena::ai::isId(it->second.grant.session))
                        visible.push_back({it->second.grant.session, it->second.grant.player, entity, generation, it->second.pose, it->second.speedMps});
            return visible;
        });
        if (info.requireRuntimeReady && !gameplay->supportsRuntimeAdmission())
            throw std::runtime_error("--require-runtime-ready needs C011 and configured reportable_base_models");
        gameplay->setRuntimeAdmission(info.requireRuntimeReady);  // combat: spawn protection starts at re-admission
        if (gameplay->hoverbikesEnabled()) gameplay->setHoverWorld(hoverWorld());
        if (gameplay->arenasEnabled()) gameplay->setArenaWorld(arenaWorld());
        if (gameplay->downedMode() && (!info.requireSpawnTarget || !playerStates.enabled))
            throw std::runtime_error("[vitals] on_death=downed requires --require-spawn-target 1, --require-runtime-ready 1 and --player-states 1");
        gameplay->addPowerSpawn(world.spawn);
        if (info.marinaSpawns)
            for (const auto &at : marina::starts) gameplay->addPowerSpawn(at);
        if (gameplay->powersEnabled()) {
            const auto body = [](const VehicleEntity &e) {
                return NpcApi::Body{e.entity, true, e.sample.pose.x, e.sample.pose.y, e.sample.pose.z, e.sample.motion.vx, e.sample.motion.vy, e.sample.motion.vz, e.instance, e.lentTo};
            };
            const auto loose = [](const VehicleEntity &e) { return !e.driver && e.occupants.empty() && !e.air; };
            gameplay->setLooseCars({[this, body, loose](const std::string &instance, float x, float y, float z, float radius) {
                                        std::vector<NpcApi::Body> out;
                                        for (const auto &[id, e] : vehicleWorld.entities())
                                            if (loose(e) && e.instance == instance && std::hypot(e.sample.pose.x - x, e.sample.pose.y - y, e.sample.pose.z - z) <= radius) out.push_back(body(e));
                                        return out;
                                    },
                                    [this, body, loose](Id entity) -> std::optional<NpcApi::Body> {
                                        const auto it = vehicleWorld.entities().find(entity);
                                        return it != vehicleWorld.entities().end() && loose(it->second) ? std::optional(body(it->second)) : std::nullopt;
                                    },
                                    [this](Id session, Id entity, std::uint32_t ms) { return vehicleWorld.lend(entity, session, world.tick, Id(ms) * world.hz / 1000 + 1, world.hz); },
                                    [this](Id entity, bool held) { vehicleWorld.carried(entity, held, world.tick, world.hz); }});
        }
        const auto l = gameplay->listing();
        info.name = l.name;
        info.description = l.description;
        info.region = l.region;
        info.mode = l.mode;
        info.tags = l.tags;
        info.capacity = l.capacity;
        info.serverId = l.serverId;
        info.auth = l.auth;
        info.issuer = l.issuer;
        info.requireAccountStatus = info.requireAccountStatus || l.requireAccountStatus;
        info.admitWhenAccountServiceUnavailable = l.admitWhenAccountServiceUnavailable;
        info.modsPolicy = l.modsPolicy;
        if (info.minClientVersion.empty()) info.minClientVersion = l.minClientVersion;  // --min-client-version wins
        info.gameplay = true;
        if (auto ps = gameplay->population(); ps.enabled || ps.maxDrivers) {
            if (!ps.enabled) ps.scriptsOnly();  // the games keep their own street
            // Police cars: vehicle catalogue names (or keys); an unknown one is left out (officers then come on foot).
            for (const auto &name : ps.policeVehicleNames)
                if (const auto key = gameplay->vehicleModelKey(name)) ps.police.vehicles.push_back(key);
                else std::cout << "{\"event\":\"config_warning\",\"key\":\"population.police.vehicle_models\",\"text\":\"unknown vehicle "
                               << jsonEscape(name.substr(0, 40)) << "\"}\n";
            population.emplace(ps, [this] { return world.allocate(); });
            gameplay->setNpcApi(&*population);
            gameplay->setGateAhead([this](const std::string &session, const std::string &instance, const Pose &to) {
                (void)population->arrive(std::strtoull(session.c_str(), nullptr, 10), instance, {to.x, to.y, to.z}, to.heading, false, std::int64_t(millis()));
            });
            std::cout << "{\"event\":\"population_extras\",\"police\":" << (ps.police.enabled ? "true" : "false")
                      << ",\"police_vehicles\":" << ps.police.vehicles.size() << ",\"sites\":" << ps.sites.size() << "}\n";
            if (ps.maxDrivers) std::cout << "{\"event\":\"npc_drivers\",\"max\":" << ps.maxDrivers << "}\n";
            std::cout << "{\"event\":\"population\",\"enabled\":" << (ps.enabled ? "true" : "false") << ",\"pedestrians\":" << (population->pedestrians() ? "true" : "false")
                      << ",\"traffic\":" << (ps.traffic.traffic ? "true" : "false") << ",\"parked\":" << (ps.traffic.parked ? "true" : "false")
                      << ",\"car_models\":" << ps.traffic.models.size() << ",\"drivers\":" << ps.traffic.drivers.size() << ",\"models\":" << ps.director.models.size()
                      << ",\"peds_per_area\":" << ps.director.pedsPerArea << ",\"spots\":" << ps.director.spots.size() << "}\n";
        }
    }
    /// One population record to its session (frame, tick and the owner log line added here).
    void sendPopulation(PopulationWorld::Out &out) {
        auto *p = find(std::to_string(out.session));
        if (!p || p->phase != Phase::active) return;
        auto &m = out.record;
        if (m.kind == Kind::enter || m.kind == Kind::pose) {
            m.frameId = frameId;
            m.frameEpoch = epoch;
            m.tick = world.tick;
        }
        if (!quietConsole && (m.kind == Kind::own || (m.kind == Kind::enter && m.hasOwnership)))
            std::cout << "{\"event\":\"npc_owner\",\"session\":" << out.session << ",\"entity\":" << m.entity << ",\"kind\":"
                      << int(m.hasIdentity ? m.identity.kind : 0) << ",\"role\":" << int(m.ownership.role) << ",\"intent\":"
                      << int(m.ownership.intent) << ",\"grant\":" << m.ownership.grant << "}\n";
        try {
            p->send(m);
        } catch (const std::exception &) {
            p->failClose("population_send_error");
        }
    }
    /// 0.2.43 shared pedestrians: footprints (1 Hz), the director and ownership (2 Hz), interest and poses (every tick).
    /// `tickMs`: the time this tick was due (Server::step); the poses it relays are for that time, not for a late pass's.
    void populationTick(Id tickMs = 0) {
        if (!population || !gameplay) return;
        const Id now = millis();
        const bool step = syncDue(populationStepAt, now, 500);
        const bool feet = syncDue(populationFeetAt, now, 1000);
        std::vector<PopulationWorld::Player> players;
        for (auto &p : peers) {
            if (p.phase != Phase::active) continue;
            const auto marker = world.markers.find(p.grant.entity);
            PopulationWorld::Player pl;
            pl.session = p.grant.session;
            pl.inWorld = marker != world.markers.end();  // world-sync audit: dead players keep their street in view
            pl.capable = p.population;
            pl.entity = p.grant.entity;
            pl.wanted = gameplay->wantedLevel(id(p), true);  // the origin's stars: its passengers ride in the same chase
            pl.traffic = p.cars;
            pl.drivers = p.drivers;
            pl.peds = p.peds;
            pl.combat = p.npcCombat;
            pl.handover = p.handover;
            pl.clerks = p.clerks;
            pl.crew = p.crew;
            pl.prewarm = p.prewarm;
            if (marker != world.markers.end()) {
                const auto &pose = marker->second.pose;
                pl.at = {pose.x, pose.y, pose.z};
                pl.heading = pose.heading;
                pl.instance = marker->second.instance;
                // 0.2.43 fix: police arrests are on foot and still (seated: its game sends enteringSeated every 250 ms).
                // Review fix 7: seated in any car counts (a SixM car's seat, the weapon state's inVehicle flag).
                pl.speed = marker->second.speedMps;
                const auto &wt = marker->second.weapon;
                pl.onFoot = world::onFootForArrest((marker->second.entering.flags & enteringSeated) && now - marker->second.enteringMs <= 2000,
                                                   vehicleWorld.seatOf(p.grant.session) != nullptr, wt.seen,
                                                   (wt.received.flags & WeaponState::inVehicle) != 0);
                pl.active = !gameplay->dead(id(p));
                if (!vehicleWorld.seatOf(p.grant.session)) pl.seat = marker->second.entering, pl.seatMs = marker->second.enteringMs;
                pl.heardMs = marker->second.intentMs;
                if (pl.active && pl.combat && pl.handover && pl.traffic && !pl.onFoot) {
                    const auto *ride = vehicleWorld.seatOf(pl.session);
                    if (!ride) {
                        pl.drive = population->streetDrive(pl.session, pl.instance, pl.at, marker->second.entering,
                                                           marker->second.enteringMs, now);
                    } else if (ride->driver == pl.session && ride->controller == pl.session && !ride->air &&
                               !ride->correction && ride->drivenTick && world.tick >= ride->drivenTick &&
                               world.tick - ride->drivenTick <= world.hz / 4 && ride->instance == pl.instance) {
                        const auto &s = ride->sample;
                        pl.drive = world::Sample{{s.pose.x,s.pose.y,s.pose.z},s.pose.heading,
                                                  {s.motion.vx,s.motion.vy,s.motion.vz}};
                    }
                }
                if (feet && pl.active) population->observe(pl.session, pl.instance, pl.at, std::int64_t(now));
            }
            players.push_back(std::move(pl));
        }
        if (step && population->snow(gameplay->snowing()))
            std::cout << "{\"event\":\"winter_clothes\",\"on\":" << (population->season().winter() ? "true" : "false")
                      << ",\"models\":" << population->season().models() << "}\n";
        for (auto &out : population->tick(players, std::int64_t(now), step, std::int64_t(tickMs))) sendPopulation(out);
        // Since the last tick, not during it: a prewarm begins its arrival between two (0.2.48 logged only the others).
        if (population->arrivals != arrivalsLogged)
            for (const auto &pl : players)
                if (const auto [at, since] = population->arrival(pl.session); since && arrivingLogged[pl.session] != since) {
                    arrivingLogged[pl.session] = since;
                    std::cout << "{\"event\":\"population_arrival\",\"session\":" << pl.session << ",\"x\":" << at.x << ",\"y\":"
                              << at.y << ",\"z\":" << at.z << ",\"prewarm\":" << (pl.prewarm ? "true" : "false") << "}\n";
                }
        arrivalsLogged = population->arrivals;
        std::erase_if(arrivingLogged, [&](const auto &s) { return !population->arriving(s.first); });
        // No dead zone: a person or car taken off a game's screen near its player (never meant to happen).
        if (!quietConsole) for (const auto &n : population->nearReleases)
            std::cout << "{\"event\":\"npc_near_release\",\"session\":" << n.session << ",\"entity\":" << n.entity << ",\"car\":"
                      << (n.car ? "true" : "false") << ",\"reason\":\"" << n.reason << "\",\"distance_m\":" << std::round(n.distance) << ",\"budget\":" << n.budget << ",\"ranked\":" << n.ranked
                      << ",\"players_near\":" << n.playersNear << ",\"speed\":" << std::round(n.speed) << "}\n";
        population->nearReleases.clear();
        // 0.2.43 fix: the server's police caught a wanted player: the server's arrest (stars cleared, resources told).
        for (const Id session : population->takeArrests()) {
            const bool done = gameplay->policeArrest(std::to_string(session));
            std::cout << "{\"event\":\"police_arrest\",\"session\":" << session << ",\"applied\":" << (done ? "true" : "false") << "}\n";
        }
        // The empty-world guard (0.2.43 fix): a game drops its own pedestrians (world.state 0) only while the server's are
        // really around its player (PopulationWorld::suppressPeds); with too few for a while it gets them back.
        for (auto &p : peers) {
            if (p.phase != Phase::active || !p.peds) continue;
            const bool suppress = population->suppressPeds(p.grant.session);
            if (suppress == p.pedsSuppressed) continue;
            p.pedsSuppressed = suppress;
            gameplay->suppressPedestrians(id(p), suppress);
            std::cout << "{\"event\":\"population_handover\",\"session\":" << p.grant.session << ",\"server_peds\":"
                      << (suppress ? "true" : "false") << ",\"near\":" << population->pedsAround(p.grant.session) << "}\n";
        }
        if (!quietConsole && now >= populationReportAt) {
            populationReportAt = now + 5000;
            std::size_t npcs = 0, cars = 0, parked = 0, police = 0, dormant = 0;
            for (const auto &[eid, e] : population->registry().all()) {
                dormant += !e.owner;
                npcs += e.kind == world::Kind::npcPed;
                cars += e.kind == world::Kind::npcVehicle;
                parked += e.kind == world::Kind::parkedVehicle;
                police += e.kind == world::Kind::policePed;
            }
            std::cout << "{\"event\":\"population_stats\",\"npcs\":" << npcs << ",\"cars\":" << cars << ",\"parked\":" << parked
                      << ",\"claims\":" << population->claimsAccepted << ",\"looks\":" << population->looksAccepted
                      << ",\"jacked\":" << population->carsJacked << ",\"spawned\":" << population->spawnedTotal
                      << ",\"destroyed\":" << population->destroyedTotal << ",\"owner_changes\":" << population->ownerChanges
                      << ",\"superseded_grants\":" << population->supersededGrants
                      << ",\"owner_spawn\":" << population->changesByReason[std::size_t(world::OwnerReason::spawn)]
                      << ",\"owner_claim\":" << population->changesByReason[std::size_t(world::OwnerReason::claim)]
                      << ",\"owner_distance\":" << population->changesByReason[std::size_t(world::OwnerReason::distance)]
                      << ",\"owner_lease\":" << population->changesByReason[std::size_t(world::OwnerReason::lease)]
                      << ",\"owner_left\":" << population->changesByReason[std::size_t(world::OwnerReason::left)]
                      << ",\"owner_dormant\":" << population->changesByReason[std::size_t(world::OwnerReason::dormant)]
                      << ",\"owner_assigned\":" << population->changesByReason[std::size_t(world::OwnerReason::assigned)]
                      << ",\"owner_room\":" << population->changesByReason[std::size_t(world::OwnerReason::room)]
                      << ",\"owner_arrival\":" << population->changesByReason[std::size_t(world::OwnerReason::arrival)]
                      << ",\"owner_wake\":" << population->changesByReason[std::size_t(world::OwnerReason::wake)]
                      << ",\"owner_radius\":" << population->changesByReason[std::size_t(world::OwnerReason::radius)]
                      << ",\"refused_unknown\":" << population->samplesByResult[std::size_t(world::SampleResult::unknown)]
                      << ",\"refused_notOwner\":" << population->samplesByResult[std::size_t(world::SampleResult::notOwner)]
                      << ",\"refused_staleGrant\":" << population->samplesByResult[std::size_t(world::SampleResult::staleGrant)]
                      << ",\"refused_tooFast\":" << population->samplesByResult[std::size_t(world::SampleResult::tooFast)]
                      << ",\"samples\":" << population->samplesAccepted << ",\"refused\":" << population->refused
                      << ",\"sample_records_dropped\":" << population->sampleRecordsDropped
                      << ",\"claim_records_dropped\":" << population->claimRecordsDropped
                      << ",\"paint_records_dropped\":" << population->paintRecordsDropped
                      << ",\"police_officers\":" << police << ",\"police_units\":" << population->police().total()
                      << ",\"engages\":" << population->engagesAccepted << ",\"engages_refused\":" << population->engagesRefused
                      << ",\"hits_forwarded\":" << population->hitsForwarded << ",\"deaths\":" << population->deaths
                      << ",\"kills_credited\":" << population->killsCredited << ",\"bodies\":" << population->combat().bodies()
                      << ",\"bodies_removed\":" << population->bodiesRemoved << ",\"clerks_adopted\":" << population->clerksAdopted
                      << ",\"crew_notices\":" << population->crewNoticesSent << ",\"peds_shed\":" << population->pedsShed
                      << ",\"peds_bumped\":" << population->pedsBumped << ",\"surplus_retired\":" << population->surplusRetired
                      << ",\"cars_bumped\":" << population->carsBumped << ",\"peds_recycled\":" << population->pedsRecycled()
                      << ",\"cars_recycled\":" << population->carsRecycled() << ",\"cars_wide\":" << population->carsWide()
                      << ",\"zone_models\":" << population->zoneModelsAccepted
                      << ",\"zone_refused\":" << population->zoneModelsRefused << ",\"area_ped_models\":" << population->learnedPedModels()
                      << ",\"area_car_models\":" << population->learnedCarModels() << ",\"car_model_looks\":" << population->carModelLooks()
                      << ",\"ped_spots\":" << population->pedSpots() << ",\"road_spots\":" << population->roadSpots()
                      << ",\"kerb_spots\":" << population->kerbSpots() << ",\"spots_reported\":" << population->spotsAccepted
                      << ",\"arrivals\":" << population->arrivals << ",\"arrival_handoffs\":" << population->arrivalHandOffs
                      << ",\"near_releases\":" << population->nearReleaseCount << ",\"dormant\":" << dormant
                      << ",\"kept_capped\":" << population->keptCapped() << "}\n";
        }
        if (!quietConsole) for (const auto &[site, on] : population->siteEvents)
            std::cout << "{\"event\":\"npc_site\",\"site\":\"" << jsonEscape(site) << "\",\"active\":" << (on ? "true" : "false") << "}\n";
        population->siteEvents.clear();
        if (population->drivers()) gameplay->npcDrivers();
    }
    /// Operator hooks for proximity voice (console and management API, players.kick permission).
    /// A player is named by session number or public name. Kicking uses the existing kick command.
    void registerVoiceCommands() {
        if (!gameplay || !voices.config().enabled) return;
        gameplay->setVoiceChannels(&voices.channels());
        auto findPlayer = [this](const std::string &who) -> Peer * {
            for (auto &p : peers)
                if (p.phase == Phase::active && p.voice && (id(p) == who || (!p.publicName.empty() && p.publicName == who))) return &p;
            return nullptr;
        };
        gameplay->registerAdminCommand("voice status", "Proximity voice: players, talking, muted and range", "", [this](const std::vector<std::string> &) {
            std::string text = "voice range " + std::to_string(static_cast<int>(voices.config().rangeM)) + " m";
            const auto now = millis();
            for (const auto &p : peers) {
                if (p.phase != Phase::active || !p.voice) continue;
                const auto f = voices.flags(p.grant.session, now);
                text += "\n" + id(p) + " " + (p.publicName.empty() ? std::string("-") : p.publicName) + " range " +
                        std::to_string(static_cast<int>(voices.range(p.grant.session))) + " m" + ((f & voice::talking) ? " talking" : "") +
                        ((f & voice::operatorMuted) ? " muted" : "") + ((f & voice::selfMuted) ? " voice-off" : "");
            }
            return GameplayReply{true, text};
        });
        for (const bool mute : {true, false})
            gameplay->registerAdminCommand(mute ? "voice mute" : "voice unmute", mute ? "Stop relaying a player's voice" : "Relay a muted player's voice again",
                                           "<session or name>", [this, mute, findPlayer](const std::vector<std::string> &words) {
                auto *p = words.size() == 1 ? findPlayer(words[0]) : nullptr;
                if (!p) return GameplayReply{false, "usage: voice " + std::string(mute ? "mute" : "unmute") + " <session or name> (an active player with voice)"};
                voices.mute(p->grant.session, mute);
                std::cout << "{\"event\":\"voice_mute\",\"session\":" << p->grant.session << ",\"muted\":" << (mute ? "true" : "false") << "}\n";
                return GameplayReply{true, std::string(mute ? "muted " : "unmuted ") + id(*p)};
            });
        // In-game operator commands (/mute, /unmute, /voicerange, /serverinfo; server/operators.hpp).
        Gameplay::OperatorHooks hooks;
        hooks.mute = [this](const std::string &session, bool mute) {
            for (auto &p : peers)
                if (p.phase == Phase::active && id(p) == session) {
                    if (!p.voice) return GameplayReply{false, "that player has no voice chat"};
                    voices.mute(p.grant.session, mute);
                    std::cout << "{\"event\":\"voice_mute\",\"session\":" << p.grant.session << ",\"muted\":" << (mute ? "true" : "false") << "}\n";
                    return GameplayReply{true, {}};
                }
            return GameplayReply{false, "that player is not in the world"};
        };
        hooks.voiceRange = [this](float metres) {
            if (!voices.setDefaultRange(metres))
                return GameplayReply{false, "1 to " + std::to_string(static_cast<int>(voices.config().maxRangeM)) + " m"};
            std::cout << "{\"event\":\"voice_range\",\"range_m\":" << metres << "}\n";
            prepareStatus();  // the status reply advertises the range
            return GameplayReply{true, {}};
        };
        hooks.voiceInfo = [this] {
            int talking = 0, muted = 0, with = 0;
            const auto now = millis();
            for (const auto &p : peers) {
                if (p.phase != Phase::active || !p.voice) continue;
                ++with;
                const auto f = voices.flags(p.grant.session, now);
                talking += (f & voice::talking) ? 1 : 0;
                muted += (f & voice::operatorMuted) ? 1 : 0;
            }
            return "Proximity voice " + std::to_string(static_cast<int>(voices.config().rangeM)) + " m: " + std::to_string(with) +
                   " with voice, " + std::to_string(talking) + " talking, " + std::to_string(muted) + " muted";
        };
        // The player list's voice column (online.chat through players.status): what the relay knows, so the list
        // no longer says "no voice" for players whose voice chat is running.
        hooks.voiceState = [this](const std::string &session) -> std::string {
            for (const auto &p : peers)
                if (p.phase == Phase::active && id(p) == session) return VoiceRelay::listState(p.voice, voices.flags(p.grant.session, millis()));
            return {};
        };
        // Spectate (online.chat): the viewer's replication follows the target's entity (World::interestOrigin).
        hooks.spectate = [this](const std::string &viewer, const std::string &target) -> std::optional<Id> {
            auto *v = find(viewer);
            if (!v || v->phase != Phase::active) return std::nullopt;
            if (target.empty()) {
                v->view.focus = 0;
                return Id{0};
            }
            auto *t = find(target);
            if (!t || t == v || t->phase != Phase::active || !world.markers.contains(t->grant.entity) ||
                !world.markers.contains(v->grant.entity) || gameplay->instanceOf(viewer) != gameplay->instanceOf(target))
                return std::nullopt;
            v->view.focus = t->grant.entity;
            std::cout << "{\"event\":\"spectate\",\"session\":" << viewer << ",\"target\":" << target << "}\n";
            return t->grant.entity;
        };
        gameplay->setOperatorHooks(std::move(hooks));
        gameplay->registerAdminCommand("voice range", "Set one player's voice range in metres (0: server default)", "<session or name> <metres>",
                                       [this, findPlayer](const std::vector<std::string> &words) {
            auto *p = words.size() == 2 ? findPlayer(words[0]) : nullptr;
            float metres = -1;
            if (p && !words[1].empty() && words[1].size() <= 3 && words[1].find_first_not_of("0123456789") == std::string::npos)
                metres = static_cast<float>(std::stoi(words[1]));
            if (!p || !voices.setRange(p->grant.session, metres))
                return GameplayReply{false, "usage: voice range <session or name> <0 | 1.." + std::to_string(static_cast<int>(voices.config().maxRangeM)) + ">"};
            return GameplayReply{true, "range of " + id(*p) + " is " + std::to_string(static_cast<int>(voices.range(p->grant.session))) + " m"};
        });
    }
    /// 0.2.41.1: console commands (sixm cmd, --console, <data>/operator-commands.txt, the management API) that tell
    /// players about a restart before the operator restarts the server. Nothing here restarts the server.
    void registerNoticeCommands() {
        if (!gameplay) return;
        gameplay->registerAdminCommand("restart notice", "Tell every player the server restarts in N minutes (announced again at 1 minute and 10 seconds); you restart it",
                                       "<minutes, or 90s> [reason] | cancel | status", [this](const std::vector<std::string> &words) {
            const auto now = millis();
            if (words.size() == 1 && words[0] == "status") {
                if (!restartNotice.active()) return GameplayReply{true, "no restart notice is running"};
                return GameplayReply{true, "restart in " + notice::spoken(restartNotice.remainingSeconds(now)) +
                                               (restartNotice.reason().empty() ? "" : ": " + restartNotice.reason())};
            }
            if (words.size() == 1 && words[0] == "cancel") {
                if (!restartNotice.cancel()) return GameplayReply{false, "no restart notice is running"};
                closingReason.clear();
                gameplay->announce("The server restart was called off.");
                std::cout << "{\"event\":\"restart_notice\",\"cancelled\":true}\n";
                return GameplayReply{true, "restart notice cancelled"};
            }
            const auto delay = words.empty() ? std::nullopt : notice::parseDelay(words[0]);
            if (!delay) return GameplayReply{false, "usage: restart notice <minutes, or 90s> [reason] | cancel | status"};
            std::string reason;
            for (std::size_t i = 1; i < words.size(); ++i) reason += (i > 1 ? " " : "") + words[i];
            const auto first = restartNotice.start(now, *delay, reason);
            closingReason = restartNotice.reason();
            gameplay->announce(first);
            std::cout << "{\"event\":\"restart_notice\",\"in_s\":" << *delay << ",\"reason\":\"" << jsonEscape(closingReason) << "\"}\n";
            return GameplayReply{true, "announced: " + first + " Restart the server when it reaches zero."};
        });
        gameplay->registerAdminCommand("restart reason", "What players are told when the server closes (empty: the default sentence)",
                                       "[text]", [this](const std::vector<std::string> &words) {
            std::string reason;
            for (std::size_t i = 0; i < words.size(); ++i) reason += (i ? " " : "") + words[i];
            closingReason = notice::plainText(reason, 160);
            return GameplayReply{true, "players will be told: " + notice::closingText(closingReason)};
        });
    }
    void noticeTick() {
        if (!gameplay) return;
        if (auto line = restartNotice.tick(millis())) {
            gameplay->announce(*line);
            if (!restartNotice.active()) std::cout << "{\"event\":\"restart_notice\",\"due\":true}\n";
        }
    }
    Listing listing() const { return gameplay ? gameplay->listing() : Listing{}; }
    void startDirectory(unsigned port, unsigned publicPort, const std::string &release, const std::string &registrationSkip) {
        if (!gameplay)
            return;
        gameplay->startDirectory(port, serverVersion, std::to_string(majorVersion) + "." + std::to_string(minorVersion), info.tlsPin);
        gameplay->startRegistration(publicPort, release, info.tlsPin, registrationSkip);
    }
    /// `vehiclesOnly`: only SixM vehicles keep the point free (the marina's crowded fallback, marina::choose).
    bool clearSpawn(const Peer &joining, const Pose &pose, bool vehiclesOnly = false) const {
        const auto overlaps = [&](Pose other, double radius) {
            return marina::overlaps(other, pose, radius);
        };
        const auto instance=gameplay->instanceOf(id(joining));
        if (!vehiclesOnly) {
            for (const auto &[entity, marker] : world.markers)
                if (entity != joining.grant.entity && marker.instance==instance && overlaps(marker.pose, 2.0)) return false;
            for (const auto &other : peers)
                if (&other != &joining && other.phase == Phase::active && other.offeredSelection &&
                    !other.readySelection && !other.resumeSelection && gameplay->instanceOf(id(other))==instance && overlaps(other.spawnPose, 2.0)) return false;
        }
        // 0.2.43 real-PC audit: an empty parked car blocks only the spot it stands on (marina::vehicleBlocks).
        for (const auto &[entity, vehicle] : vehicleWorld.entities())
            if (vehicle.instance==instance && marina::vehicleBlocks(vehicle.sample.pose, pose, vehicle.driver || !vehicle.occupants.empty())) return false;
        return true;
    }

    void updateRuntimeAdmissions() {
        const auto now = millis();
        for (auto &p : peers) {
            if (p.phase != Phase::active) continue;
            try {
                if (p.spawnTarget && p.authenticated) {
                    const auto selected=gameplay->selectedActivation(id(p));
                    const bool slotBlocked = info.marinaSpawns && p.offeredSelection && !p.readySelection &&
                                             !p.resumeSelection && !p.anySlot && !clearSpawn(p, p.spawnPose, p.crowdedSlot);
                    if (selected && (selected != p.offeredSelection || slotBlocked)) {
                        Message target{Kind::notice};
                        target.session=p.grant.session;
                        // The character's home (online.homes) wins when it has one and the doorstep or a point beside it is
                        // clear; the marina slots are the fallback on servers that use them (every official launch).
                        // Community realms without marina slots keep their per-character home placement unchanged.
                        // Combat: back from a respawn, the nearest respawn point or home to where it died (a clear point
                        // beside it); otherwise, or when none is clear, the ordinary choice below.
                        auto destination = gameplay->arenaHome(id(p));  // to the centimetre: beside it is nothing to stand on
                        if (!destination) destination = homespawn::atHome(gameplay->respawnFor(id(p)), [&](Pose at) { return clearSpawn(p, at); });
                        p.crowdedSlot = p.anySlot = false;
                        const auto &joinPoints = gameplay->joinSpawns();
                        if (!destination && !joinPoints.empty()) {
                            // The owner's own points (server/join_spawn.hpp) in place of the marina; a home still wins.
                            const auto home = gameplay->spawnFor(id(p));
                            destination = info.marinaSpawns ? homespawn::atHome(home, [&](Pose at) { return clearSpawn(p, at); }) : home;
                            if (!destination) {
                                if (!p.marinaWaitSince) p.marinaWaitSince = now;
                                if (const auto choice = joinspawn::choose(joinPoints, [&](Pose at) { return clearSpawn(p, at); },
                                                                          [&](Pose at) { return clearSpawn(p, at, true); }, now - p.marinaWaitSince)) {
                                    destination = choice->at;
                                    p.crowdedSlot = choice->kind == joinspawn::Kind::crowded;
                                    p.anySlot = choice->kind == joinspawn::Kind::any;
                                }
                            }
                        } else if (!destination)
                            destination = homespawn::destination(gameplay->spawnFor(id(p)), info.marinaSpawns,
                                world.spawn.heading, [&](Pose at) { return clearSpawn(p, at); });
                        if (info.marinaSpawns && joinPoints.empty() && !destination) {
                            // 0.2.43 real-PC audit: every slot taken by players for crowdedAfterMs: one only vehicles must
                            // leave free (marina::choose), never a join that waits until the loading timeout.
                            if (!p.marinaWaitSince) p.marinaWaitSince = now;
                            destination = marina::choose(world.spawn.heading, [&](Pose at) { return clearSpawn(p, at); },
                                                         [&](Pose at) { return clearSpawn(p, at, true); }, now - p.marinaWaitSince, p.crowdedSlot);
                        }
                        if ((info.marinaSpawns || !joinPoints.empty()) && !destination) {
                            // Let the ordinary loading notice and admission timeout continue below. A JSON event the game
                            // shows (it was plain text, which no game reads).
                            if (now >= p.nextLoadingNotice) {
                                Message wait{Kind::notice};
                                wait.session = p.grant.session;
                                wait.text = "{\"t\":\"event\",\"name\":\"session.loading\",\"script\":false,\"data\":{\"server\":\"" +
                                            jsonEscape(info.name.size() <= 128 ? info.name : "SixM") +
                                            "\",\"message\":\"Waiting for a clear spot" + (joinPoints.empty() ? " at the marina" : "") +
                                            "\",\"phase\":\"world\"}}";
                                p.send(wait);
                                p.nextLoadingNotice = now + 2000;
                            }
                        } else {
                            p.marinaWaitSince = 0;
                            p.spawnPose=destination.value_or(world.spawn);
                            // 0.2.43: the game refuses an offer whose heading is outside -180..180 (adapters/larp/
                            // spawn_offer.hpp); a home entrance at 270 degrees left the join stuck at "world".
                            p.spawnPose.heading=normalHeading(p.spawnPose.heading);
                            p.farSpawn=destination.has_value();
                            const auto &s=p.spawnPose;
                            target.text=homespawn::offerText(selected, ++p.offerSerial, frameId, epoch, s, float(info.admissionRadius), p.farSpawn);
                            p.send(target);
                            p.offeredSelection=selected;
                        }
                    } else if (!selected) p.offeredSelection=0;
                }
                const auto selection = gameplay->readySelection(id(p));
                if (p.readySelection && p.readySelection != selection) {
                    // C016: the same character stopped being ready (pause, loading screen, fade, death):
                    // remember where it was so it can come back there. A character switch starts over.
                    p.resumeSelection = 0;
                    if (p.spawnTarget && !selection && gameplay->selectedActivation(id(p)) == p.readySelection)
                        if (const auto it = world.markers.find(p.grant.entity); it != world.markers.end()) {
                            p.resumeSelection = p.readySelection;
                            p.resumeSince = now;
                            p.resumeFrom = it->second.pose;
                        }
                    // 0.2.44 (report: every body change of the character creator released and made again every
                    // other player's replica): the same character away for a moment (a body change, a death, a pause) keeps
                    // its marker in the world, still, and its view. Nobody's replica of it, and none of its replicas of
                    // others, is destroyed and made again; it comes back where it is (World::resume).
                    const bool held = p.resumeSelection && (info.requireRuntimeReady || info.auth == "sixm") && world.hold(p.grant);
                    if (held) p.heldCharacter = gameplay->playingCharacter(id(p));  // review fix 15
                    if (held)
                        std::cout << "{\"event\":\"player_held\",\"session\":" << p.grant.session << ",\"selection\":" << p.resumeSelection
                                  << ",\"in_view\":" << p.view.visible.size() << "}\n";
                    else
                        dropView(p);
                    p.readySelection=0;
                    p.loadingSince=now;
                } else if (selection && !p.readySelection) {
                    p.readySelection=selection;
                    if (p.spawnTarget) ++p.grant.version;
                    std::optional<Pose> at;
                    // C016 resume, or SixM Online current-location admission: enter where it reported.
                    const bool resuming = p.resumeSelection && p.resumeSelection == selection;
                    if (resuming || info.admissionRadius || p.farSpawn) at = gameplay->readyPose(id(p));
                    // Combat teleport protection: an admission is a teleport when the player was placed (the server's
                    // spawn offer, the first entry, or back more than 25 m from where it left); a pause or a body change
                    // where it stood is not. A respawn always is (the capabilities know it is awaited).
                    const bool placed = resuming ? (!at || std::hypot(at->x - p.resumeFrom.x, at->y - p.resumeFrom.y,
                                                                      at->z - p.resumeFrom.z) > 25.0)
                                                 : (p.spawnTarget || !p.admittedOnce);
                    p.admittedOnce = true;
                    gameplay->respawnAdmitted(id(p), placed);
                    if (at && !resuming) {
                        std::cout << "{\"event\":\"gameplay_admission\",\"session\":" << p.grant.session << ",\"selection\":" << selection
                                  << ",\"from_spawn_m\":" << std::hypot(at->x - world.spawn.x, at->y - world.spawn.y) << "}\n";
                    } else if (at) {
                        std::cout << "{\"event\":\"gameplay_resume\",\"session\":" << p.grant.session << ",\"selection\":" << selection
                                  << ",\"away_ms\":" << (now - p.resumeSince) << ",\"distance_m\":"
                                  << std::hypot(at->x - p.resumeFrom.x, at->y - p.resumeFrom.y, at->z - p.resumeFrom.z) << "}\n";
                    }
                    p.resumeSelection = 0;
                    if (const auto mk = world.markers.find(p.grant.entity); mk != world.markers.end() && mk->second.held) {
                        if (resuming) {
                            world.resume(p.grant, at);  // its replicas everywhere stay as they are (placed there when it moved)
                        } else {  // another character, or no resume: as before, out and in again
                            // 0.2.43 two-client test: a respawn's "normal" reached the held marker just
                            // before this made a new one, which forgot it; viewers kept the respawn's scenario and
                            // their replica stood frozen for 5 minutes. The player's checked state carries over.
                            // Review fix 15: only for the same character (a respawn makes a new selection of it);
                            // another character starts with no scenario or knockout of the one before.
                            const auto keptState = mk->second.state;
                            const auto character = gameplay->playingCharacter(id(p));
                            const bool sameCharacter = !character.empty() && character == p.heldCharacter;
                            dropView(p);
                            world.join(p.grant, at);
                            if (const auto joined = world.markers.find(p.grant.entity); joined != world.markers.end() && sameCharacter)
                                joined->second.state = keptState;
                        }
                    } else {
                        world.join(p.grant, at);
                    }
                    Message spawned{Kind::notice};
                    spawned.session=p.grant.session;
                    spawned.text="{\"t\":\"event\",\"name\":\"session.spawned\",\"script\":false,\"data\":{\"entity\":\""+
                        std::to_string(p.grant.entity)+"\",\"selection\":\""+std::to_string(selection)+"\""+
                        (p.spawnTarget ? ",\"movement_grant\":\""+std::to_string(p.grant.version)+"\"" : "")+"}}";
                    p.send(spawned);
                    std::cout << "{\"event\":\"gameplay_spawn\",\"session\":" << p.grant.session
                              << ",\"entity\":" << p.grant.entity << ",\"selection\":" << selection << "}\n";
                }
                // A character coming back gets longer: a death or a long loading screen can take a while.
                // With a spawn target the player has to travel to the marker first; a save can load several
                // hundred metres away. 0.2.43 final review: one tolerant limit for all (loadingTimeoutMs, 15 min).
                if (!p.readySelection && now-p.loadingSince >= loadingTimeoutMs)
                    p.reject(Reason::timeout, "loading", stats);
                else if (!p.readySelection && now>=p.nextLoadingNotice) {
                    Message status{Kind::notice};
                    status.session=p.grant.session;
                    const char *phase = !p.authenticated ? "account" :
                        (gameplay->hasSelectedCharacter(id(p)) ? "world" : "character");
                    status.text="{\"t\":\"event\",\"name\":\"session.loading\",\"script\":false,\"data\":{\"server\":\""+
                        jsonEscape(info.name.size() <= 128 ? info.name : "SixM")+"\",\"message\":\""+
                        jsonEscape(info.description.size() <= 384 ? info.description : "")+
                        "\",\"phase\":\""+phase+"\"}}";
                    p.send(status); p.nextLoadingNotice=now+2000;
                }
            } catch (const std::exception &) {
                p.failClose("loading_send_error");
            }
        }
    }
    void gameplayTick() {
        if (!gameplay)
            return;
        finishPendingLogins();
        standingTick();
        noticeTick();
        gameplay->setPlayers(playing());
        gameplay->update();
        if (gameplay->takeContentChanged())
            for (auto &p : peers)
                if (p.phase == Phase::active && p.content && p.authenticated) sendContentIndex(p);
        if (gameplay->takeStreamChanged()) {
            prepareStatus();  // the status reply lists the stream offer
            for (auto &p : peers)
                if (p.phase == Phase::active && p.stream && p.authenticated) sendStreamEvent(p);
        }
        // Server sounds (msix.sound.*): only to clients that negotiated streamSoundCapability.
        for (auto &[session, text] : gameplay->takeSoundNotices())
            if (auto *p = find(session); p && p->phase == Phase::active && p->streamSound && text.size() <= maxText) {
                Message m{Kind::notice};
                m.session = p->grant.session;
                m.text = std::move(text);
                try {
                    p->send(m);
                } catch (const std::exception &) {
                }
            }
        for (auto &[session, text] : gameplay->takeNotices())
            if (auto *p = find(session); p && p->phase == Phase::active && p->gameplay && text.size() <= maxText) {
                // Notices are bounded in gameplay.cpp; one that is not is dropped, never cut.
                Message m{Kind::notice};
                m.session = p->grant.session;
                m.text = std::move(text);
                try {
                    p->send(m);
                } catch (const std::exception &) {
                }
            }
    }
#endif
    void poll(net::Endpoint &listener) {
        listener.poll();
        // 0.2.43 world-sync (64 players): several joins per loop (one a loop refused the rest at the TCP backlog while a
        // join made a tick long: 21 of 64 stand-in clients got "connection refused").
        for (unsigned burst = 0; burst < acceptBurst; ++burst) {
            auto s = listener.accept();
            if (!s) break;
            ++stats.connections;
            const bool added = peers.size() < std::max(32u, info.capacity + 8);
            if (added)
                peers.emplace_back(std::move(s));
            else {
                ++stats.rejected;
                ++stats.disconnections;
            }
            // 0.2.43 r3 review: connections before login (server/prelogin_limits.hpp). Silent sockets cannot hold the
            // table for 5 min each, nor one address fill it; a real joiner, even a slow one, is never the one to go.
            const auto close = [&](Peer &p) {
                try {
                    p.reject(Reason::timeout, "before-login", stats);
                } catch (const std::exception &) {
                    p.failClose("timeout_send_error");
                }
            };
            std::vector<Peer *> open;
            std::vector<prelogin::Conn> conns;
            for (auto &p : peers) {
                if (p.phase == Phase::closing) continue;
                open.push_back(&p);
                // Before login: the handshake, or joined and not signed in where SixM accounts are required.
                conns.push_back({p.address, p.phase == Phase::hello,
                                 p.phase != Phase::active || (info.auth == "sixm" && !p.authenticated), p.acceptedAt});
            }
            preloginLimits.maxSilent = maxHelloWaiting;
            if (added && !open.empty() && open.back() == &peers.back() && prelogin::overAddressLimit(preloginLimits, conns)) {
                std::cout << "{\"event\":\"prelogin_address_limit\",\"address\":\"" << jsonEscape(peers.back().address)
                          << "\",\"limit\":" << preloginLimits.maxPerAddress << "}\n";
                close(peers.back());
                open.pop_back();
                conns.pop_back();
            }
            const auto evict = prelogin::silentToClose(preloginLimits, conns, millis());
            unsigned waiting = 0;
            for (const auto &c : conns) waiting += c.silent;
            for (const auto i : evict) {
                auto &p = *open[i];
                std::cout << "{\"event\":\"hello_evicted\",\"waiting\":" << waiting-- << ",\"limit\":" << maxHelloWaiting
                          << ",\"address\":\"" << jsonEscape(p.address) << "\",\"silent_ms\":" << millis() - (std::min)(millis(), p.acceptedAt)
                          << "}\n";
                close(p);
            }
        }
        for (auto it = peers.begin(); it != peers.end();) {
            auto &p = *it;
            bool remove = false, cutOff = false;
            const char *stage = "receive_error";
            try {
                if (p.phase != Phase::closing) {
                    auto records = p.io->receive();
                    if (!records.empty()) p.lastRecordAt = millis();
                    stage = "dispatch_error";
                    for (const auto &bytes : records)
                        stats.received.record(bytes.size());
                    for (const auto &bytes : records) {
                        dispatch(p, decode(bytes));
                        if (p.phase == Phase::closing)
                            break;
                    }
                    // A signed-in player who is still talking keeps the session through loading screens, pauses
                    // and hitches: any message buys 60 s (report 2026-12-13). Silence past that still ends it.
                    if (!records.empty() && p.phase == Phase::active && p.authenticated)
                        p.deadline = (std::max)(p.deadline, millis() + 60000);
                    if (p.phase != Phase::closing && (millis() >= p.deadline || (silentWaitMs && p.phase == Phase::hello && !p.io->heard() &&
                                                                                 millis() - p.acceptedAt >= silentWaitMs)))
                        p.reject(Reason::timeout, "silence", stats);
                }
                stage = "flush_error";
                p.io->flush(&stats.sent);
                stage = p.phase != Phase::closing ? "transport_ended" : p.rejectedReason ? "reject" : "server_close";
                remove = p.io->ended() ||
                         (p.phase == Phase::closing && (p.io->drained() || millis() >= p.deadline));
            } catch (const ProtocolError &e) {
                // TLS: gone without a word (its process was ended, the line broke). Nothing was wrong with what it sent.
                cutOff = std::string_view(e.what()).find("unexpected eof") != std::string_view::npos;
                stage = cutOff ? "transport_ended" : "protocol_error";
                if (!cutOff) {
                    std::cout << "{\"event\":\"protocol_error\",\"session\":" << p.grant.session << ",\"what\":\"" << jsonEscape(e.what())
                              << "\"}\n";
                    try {
                        p.reject(Reason::malformed, "decode", stats);
                        p.io->flush(&stats.sent);
                    } catch (const std::exception &) {
                    }
                }
                remove = true;
            } catch (const std::exception &) {
                remove = true;
            }
            if (remove) {
                ++stats.disconnections;
                const auto session = p.grant.session;
                // A status probe or aborted handshake never reserved a grant. Peers
                // live in a list and only granted peers are in the lookup tables.
                if (!session) {
                    it = peers.erase(it);
                    continue;
                }
                const bool graceful = p.graceful;
                const auto now = millis();
                const auto connectedMs = now - p.acceptedAt;
                const auto lastRxAge = p.lastRecordAt ? now - p.lastRecordAt : 0;
                const auto rejected = p.rejectedReason;
                const char *cause = graceful ? "client_bye" : p.closeCause ? p.closeCause : stage;
                // Who ended it, to count without knowing every cause: the player left ("quit", the game's end included), the
                // server closed it ("removed"), nothing came for a minute ("silent"), or the connection just stopped
                // ("stopped": a crash, a closed launcher, a lost line; only the client could say which).
                const char *end = graceful ? "quit" : cutOff ? "stopped" : rejected == Id(Reason::timeout) ? "silent"
                                  : rejected ? "removed" : "stopped";
#ifdef SIXM_WITH_GAMEPLAY
                if (gameplay && p.gameplay)
                    gameplay->disconnect(id(p), p.graceful);
#endif
                world.depart(p.grant);
                voices.remove(session);
                rateScheduler.forget(session);
                it = peers.erase(it);
                peerByEntity.clear();  // rebuilt before the next pass (it held this peer)
                entityBySession.clear();
                std::cout << "{\"event\":\"cleanup\",\"session\":" << session
                          << ",\"tick\":" << world.tick << ",\"entities\":" << world.markers.size()
                          << ",\"grants\":" << world.markers.size();
                std::cout << ",\"cause\":\"" << cause << "\",\"end\":\"" << end << "\",\"reject_reason\":" << rejected
                          << ",\"connected_ms\":" << connectedMs << ",\"last_rx_age_ms\":" << lastRxAge;
                std::cout << ",\"graceful\":" << (graceful ? "true" : "false") << "}\n";
            } else
                ++it;
        }
    }
    /// `tickMs`: the time this tick was due (the clock viewers map its number to), not when a late pass ran it.
    void step(Id tickMs = 0) {
        const auto start = Clock::now();
#ifdef SIXM_WITH_GAMEPLAY
        if (info.requireRuntimeReady && gameplay) updateRuntimeAdmissions();
        if(gameplay)
            for(auto &[_, marker] : world.markers) {
                if (arena::ai::isId(marker.grant.session)) continue;  // the arena says
                const auto session = std::to_string(marker.grant.session);
                marker.instance=gameplay->instanceOf(session);
                const bool dead = gameplay->dead(session);
                if (gameplay->downedMode()) pstates::holdDowned(marker.state, dead, millis());
                if (dead) {
                    marker.motion = {0, 0, marker.pose.heading, 0};
                    marker.velocity = {};  // smooth sync B: a dead player is not carried on
                }
            }
#endif
        syncVehicles();
#ifdef SIXM_WITH_GAMEPLAY
        enforcePowers(millis());
#endif
        world.step(tickMs ? tickMs : millis());
        pinOccupants();
        const auto worldDone = Clock::now();
        // Every entity in view at 10 Hz (snapshots, as before 0.2.41.1); nearby ones also on the ticks between
        // (replication.snapshotHz, the tick rate by default; --snapshot-hz 10 restores the old rate).
        snapshotAccumulator += 10;
        bool snapshot = snapshotAccumulator >= world.hz;
        if (snapshot)
            snapshotAccumulator -= world.hz;
        fastAccumulator += replication.snapshotHz;
        bool fast = fastAccumulator >= world.hz;
        if (fast)
            fastAccumulator -= world.hz;
        fast = fast && replication.snapshotHz > 10;
        indexPeers();
        for (auto &p : peers)
            if (p.phase == Phase::active) {
                try {
                    emitView(p, snapshot, fast);
                } catch (const std::exception &) {
                    p.failClose("snapshot_error");
                }
            }
        const auto viewsDone = Clock::now();
#ifdef SIXM_WITH_GAMEPLAY
        populationTick(tickMs);
        const auto populationDone = Clock::now();
#else
        const auto populationDone = viewsDone;
#endif
        voiceTick();
        // The tick's records leave now, in one write per player (networking/tcp.cpp), not at the next poll.
        for (auto &p : peers)
            if (p.phase == Phase::active) {
                try {
                    p.io->flush(&stats.sent);
                } catch (const std::exception &) {
                    p.failClose("tick_flush_error");
                }
            }
        const auto finished = Clock::now();
        const auto spent = finished - start;
        stats.tickTime += spent;
        stats.tickDone({spent, worldDone - start, viewsDone - worldDone, populationDone - viewsDone, finished - populationDone});
    }
    Id peerReportAt = millis();
    void report(const net::Endpoint &listener, bool final) {
        stats.report(world.hz, world.tick, peers.size(), playing(), world.markers.size(),
                     listener.admissionRejections(), final);
        stats.reportNetwork(replication.snapshotHz);
        reportPeers();
    }
    /// Smooth sync F: one peer_stats line per playing connection per report window: what it was sent (bytes and records
    /// per second, by kind), what it has in view, and its queue. Before/after numbers for the rate and batch changes.
    void reportPeers() {
        const Id now = millis();
        const double seconds = now > peerReportAt ? double(now - peerReportAt) / 1000.0 : 0.0;
        peerReportAt = now;
        if (seconds <= 0) return;
        auto rate = [&](std::uint64_t v) { return std::round(double(v) / seconds * 10) / 10; };
        for (auto &p : peers) {
            if (p.phase != Phase::active) continue;
            const auto &t = p.traffic;
            std::cout << "{\"event\":\"peer_stats\",\"session\":" << p.grant.session << ",\"window_s\":" << std::round(seconds * 10) / 10
                      << ",\"bytes_per_s\":" << rate(t.bytes) << ",\"records_per_s\":" << rate(t.records)
                      << ",\"pose_bytes_per_s\":" << rate(t.poseBytes) << ",\"poses_per_s\":" << rate(t.poses)
                      << ",\"vehicle_bytes_per_s\":" << rate(t.vehicleBytes) << ",\"vehicle_poses_per_s\":" << rate(t.vehiclePoses)
                      << ",\"batch_bytes_per_s\":" << rate(t.batchBytes) << ",\"batches_per_s\":" << rate(t.batches)
                      << ",\"batch_entries_per_s\":" << rate(t.batchEntries) << ",\"lifecycle\":" << t.lifecycle
                      << ",\"batches_dropped\":" << t.droppedBatches << ",\"samples_in_per_s\":" << rate(t.samplesIn)
                      << ",\"intents_in_per_s\":" << rate(t.intentsIn) << ",\"players_in_view\":" << p.view.visible.size()
                      << ",\"vehicles_in_view\":" << p.vehicleScope.visible.size() << ",\"queued_records\":" << p.io->queuedRecords()
                      << ",\"smooth\":\"" << (p.samples ? "s" : "") << (p.batches ? "b" : "") << (p.adaptive ? "a" : "") << "\"}\n";
            p.traffic = {};
        }
        if (samplesClamped) {
            std::cout << "{\"event\":\"player_samples_clamped\",\"count\":" << samplesClamped << "}\n";
            samplesClamped = 0;
        }
    }
    /// 0.2.41.1 diagnostics: how late a tick started, and the longest loop pass (receiving, gameplay) before it.
    void noteLoop(Clock::duration loop, Clock::duration late) {
        stats.loopMax = (std::max)(stats.loopMax, loop);
        stats.tickLateMax = (std::max)(stats.tickLateMax, late);
    }
#ifdef SIXM_WITH_GAMEPLAY
    /// server/process_restart.hpp: "restart schedule" may stop this process to start it over.
    void allowProcessRestart(bool on) {
        if (gameplay) gameplay->setProcessRestarts(on);
    }
    /// The schedule ran out: players are told its reason, unless the operator set one ("restart reason").
    bool restartDue() {
        const auto why = gameplay ? gameplay->takeRestart() : std::nullopt;
        if (why && closingReason.empty()) closingReason = notice::plainText(*why, 160);
        return why.has_value();
    }
#endif
    /// 0.2.41.1: every connected player is told why the server closes (Reason::closing, the sentence in tag 8), and
    /// the server waits up to `waitMs` for those records to leave before it closes the connections.
    void tellClosing(net::Endpoint &listener, unsigned waitMs) {
        const std::string text = notice::closingText(closingReason);
        unsigned told = 0;
        for (auto &p : peers) {
            if (p.phase == Phase::closing) continue;
            try {
                p.reject(Reason::closing, "closing", stats, text);
                p.io->flush(&stats.sent);
                ++told;
            } catch (const std::exception &) {
            }
        }
        std::cout << "{\"event\":\"closing_notice\",\"players\":" << told << ",\"text\":\"" << jsonEscape(text) << "\"}\n";
        const auto until = millis() + waitMs;
        while (told && millis() < until) {
            listener.poll();
            bool pending = false;
            for (auto &p : peers) {
                try {
                    p.io->flush(&stats.sent);
                    pending = pending || (!p.io->ended() && !p.io->drained());
                } catch (const std::exception &) {
                }
            }
            if (!pending) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    void shutdown() {
#ifdef SIXM_WITH_GAMEPLAY
        if (gameplay) {
            const auto &c = gameplay->counters();
            std::cout << "{\"event\":\"anticheat\",\"logins\":" << c.logins << ",\"logins_refused\":" << c.logins_refused
                      << ",\"commands\":" << c.commands << ",\"commands_refused\":" << c.commands_refused
                      << ",\"rate_limited\":" << c.rate_limited << ",\"movement_refused\":" << c.movement_refused << "}\n";
            const auto &v = vehicleWorld.counters();
            std::cout << "{\"event\":\"vehicles\",\"samples\":" << v.samples << ",\"accepted\":" << v.accepted
                      << ",\"refused_grant\":" << v.refusedGrant << ",\"refused_sequence\":" << v.refusedSequence
                      << ",\"refused_gameplay\":" << v.refusedGameplay << ",\"control_changes\":" << v.controlChanges << "}\n";
            gameplay->shutdown();
        }
#endif
        if (voices.config().enabled) {
            const auto &v = voices.counters();
            std::cout << "{\"event\":\"voice\",\"records\":" << v.records << ",\"frames\":" << v.frames << ",\"relayed\":" << v.relayed
                      << ",\"dropped_rate\":" << v.droppedRate << ",\"dropped_muted\":" << v.droppedMuted
                      << ",\"dropped_order\":" << v.droppedOrder << ",\"dropped_backlog\":" << v.droppedBacklog
                      << ",\"dropped_no_world\":" << v.droppedNoWorld << ",\"radio_relayed\":" << v.radioRelayed
                      << ",\"dropped_radio\":" << v.droppedRadio << "}\n";
        }
        stats.disconnections += peers.size();
        for (auto &peer : peers)
            if (peer.grant.session) world.depart(peer.grant);
        peers.clear();
        std::cout << "{\"event\":\"shutdown\",\"entities\":" << world.markers.size() << "}\n";
    }
};
} // namespace
// The process exit status, for the console exit handler below.
static int exitStatus = 0;

// `restart`: the server stopped for "restart schedule" and wants to start over (server/process_restart.hpp).
static int serve(int argc, char **argv, bool &restart) try {
#ifdef SIXM_WITH_GAMEPLAY
    // Developer tools (--new-resource, --check-resources, --test-resource): run instead of the server.
    if (argc >= 2 && sixm::dev::isTool(argv[1]))
        return sixm::dev::run(argc, argv);
#endif
    unsigned port = 30120, hz = 20, runMs = 0, diagnosticsMs = 10000, snapshotHz = 0;
    unsigned fastMotionMps = unsigned(fastMotionLimit * 10);
    bool smoothSync = true, playerStates = true;
    unsigned playerInterestM = 150, poseBudgetBytes = 4096;
    net::Options options;
    Id frameId{};
    Pose spawn{};
    std::string data, stopFile;
    ServerInfo info;
    bool console{}, allowRemoteSynthetic{}, supervisorLog{};
    std::optional<bool> quietConsole, upnpAsked;
    std::string tlsMode = "auto"; // A011: auto | off | optional | required
    VoiceConfig voiceConfig;
    for (int i = 1; i < argc; i += 2) {
        if (i + 1 == argc)
            throw std::runtime_error("missing value");
        std::string key = argv[i];
        if (key == "--port")
            port = number(argv[i + 1], 0, 65535);
        else if (key == "--require-runtime-ready")
            info.requireRuntimeReady = number(argv[i+1],0,1) != 0;
        else if (key == "--require-caps")
            info.requiredCaps = compat::parseCapabilities(argv[i + 1]);
        else if (key == "--allow-hosts") {
            if (std::string_view(argv[i+1]).size() > compat::maxBytes - 64 - std::string_view("host=;allowed=").size())
                throw std::runtime_error("--allow-hosts list is too long");
            info.allowedHosts = compat::splitList(argv[i + 1]);
        }
        else if (key == "--require-spawn-target")
            info.requireSpawnTarget = number(argv[i+1],0,1) != 0;
        else if (key == "--require-account-status")
            info.requireAccountStatus = number(argv[i+1],0,1) != 0;
        else if (key == "--account-recheck-s")  // players in the game: is the account still in good standing (0: never)
            accountRecheckMs = Id(number(argv[i + 1], 0, 86400)) * 1000;
        else if (key == "--marina-spawns")
            info.marinaSpawns = number(argv[i+1],0,1) != 0;
        else if (key == "--admission-radius")
            info.admissionRadius = number(argv[i+1],0,20000);
        else if (key == "--world-id")
            frameId = number(argv[i + 1], 1, 0xffffffffu);
        else if (key == "--spawn-x" || key == "--spawn-y" || key == "--spawn-z" || key == "--spawn-heading") {
            std::string_view value(argv[i+1]);
            float coord{};
            auto end = value.data() + value.size();
            auto parsed = std::from_chars(value.data(), end, coord);
            if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(coord) || std::abs(coord) > 1e6f)
                throw std::runtime_error("invalid spawn coordinate");
            if (key == "--spawn-x") spawn.x = coord;
            else if (key == "--spawn-y") spawn.y = coord;
            else if (key=="--spawn-heading") {
                if (std::abs(coord)>180) throw std::runtime_error("spawn heading outside [-180,180] degrees");
                spawn.heading=coord;
            } else spawn.z = coord;
        }
        else if (key == "--hz")
            hz = number(argv[i + 1], 10, 120);
        else if (key == "--snapshot-hz")  // 0.2.41.1: nearby players and vehicles; default the tick rate, 10 = before
            snapshotHz = number(argv[i + 1], 10, 120);
        else if (key == "--join-wait-ms")  // 0.2.42: how long a joined client may stay silent before its first message
            joinWaitMs = number(argv[i + 1], 1000, 600000);
        else if (key == "--hello-wait-ms")  // 0.2.43: hello and each handshake step (default 300000)
            helloWaitMs = number(argv[i + 1], 1000, 600000);
        else if (key == "--upnp")  // after 0.2.48: ask the home router to open the port; wins over gameplay.toml [network] upnp
            upnpAsked = number(argv[i + 1], 0, 1) != 0;
        else if (key == "--silent-wait-ms")  // after 0.2.48: a connection that never sent a byte (default 30000; 0: no limit)
            silentWaitMs = number(argv[i + 1], 0, 600000);
        else if (key == "--max-hello-waiting")  // 0.2.43: connections waiting for their hello, at most (default 16)
            maxHelloWaiting = number(argv[i + 1], 1, 4096);
        else if (key == "--handshake-wait-ms")  // 0.2.43 r3: the accept and ack steps (default 120000, at most --hello-wait-ms)
            handshakeWaitMs = number(argv[i + 1], 1000, 600000);
        else if (key == "--max-prelogin-per-ip")  // 0.2.43 r3: connections before login per address (default 8; 0: no limit)
            preloginLimits.maxPerAddress = number(argv[i + 1], 0, 4096);
        else if (key == "--prelogin-limit-loopback")  // 0.2.43 r3 tests: limit loopback addresses too (default 0: not)
            preloginLimits.limitLoopback = number(argv[i + 1], 0, 1) != 0;
        else if (key == "--loading-timeout-s")  // 0.2.43 final review: how long a joined player may load (default 900)
            loadingTimeoutMs = Id(number(argv[i + 1], 30, 7200)) * 1000;
        else if (key == "--fast-motion-mps")  // 0.2.42: movement intents up to this speed (10: never faster, as before)
            fastMotionMps = number(argv[i + 1], 10, unsigned(fastMotionLimit * 10));
        else if (key == "--smooth-sync")  // smooth sync B/D/E: grant player samples, batches and adaptive rates (0: as before)
            smoothSync = number(argv[i + 1], 0, 1) != 0;
        else if (key == "--player-states")  // 0.2.44: grant player states (tag 19: postures, scenarios, carry); 0: as before
            playerStates = number(argv[i + 1], 0, 1) != 0;
        else if (key == "--player-interest-m")  // smooth sync D: player interest of an adaptive-rate viewer (leave 1/6 further)
            playerInterestM = number(argv[i + 1], 50, 1000);
        else if (key == "--pose-budget-bytes")  // smooth sync D: pose bytes per adaptive-rate viewer per tick
            poseBudgetBytes = number(argv[i + 1], 512, 65536);
        else if (key == "--run-ms")
            runMs = number(argv[i + 1], 1, 3600000);
        else if (key == "--diagnostics-ms")
            diagnosticsMs = number(argv[i + 1], 0, 3600000);
        else if (key == "--bind")
            options.address = argv[i + 1];
        else if (key == "--transport")
            options.backend = argv[i + 1];
        else if (key == "--token-file")
            options.tokenFile = argv[i + 1];
        else if (key == "--certificate")
            options.thumbprint = argv[i + 1];
        else if (key == "--name")
            info.name = std::string(argv[i + 1]).substr(0, 64);
        else if (key == "--description")
            info.description = std::string(argv[i + 1]).substr(0, 512);
        else if (key == "--region")
            info.region = std::string(argv[i + 1]).substr(0, 32);
        else if (key == "--mode")
            info.mode = std::string(argv[i + 1]).substr(0, 32);
        else if (key == "--data")
            data = argv[i + 1];
        else if (key == "--stop-file")
            stopFile = argv[i + 1];
        else if (key == "--supervisor-log")
            supervisorLog = number(argv[i + 1], 1, 1) != 0;
        else if (key == "--console")
            console = number(argv[i + 1], 0, 1) != 0;
        else if (key == "--console-quiet")
            quietConsole = number(argv[i + 1], 0, 1) != 0;
        else if (key == "--allow-remote-synthetic")
            allowRemoteSynthetic = number(argv[i + 1], 0, 1) != 0;
        else if (key == "--tls") {
            tlsMode = argv[i + 1];
            if (tlsMode != "auto" && tlsMode != "off" && tlsMode != "optional" && tlsMode != "required")
                throw std::runtime_error("--tls is auto, off, optional or required");
        } else if (key == "--tls-cert")
            options.tlsCert = argv[i + 1];
        else if (key == "--tls-key")
            options.tlsKey = argv[i + 1];
        else if (key == "--tls-dir")
            options.tlsDir = argv[i + 1];
        else if (key == "--dev-cert")
            options.developmentCertificate = number(argv[i + 1], 1, 1) != 0;
#ifdef SIXM_WITH_GAMEPLAY
        else if (key == "--server-mode")  // server mode (docs/developers/SERVER_MODES.md); wins over SIXM_MODE and gameplay.toml
            sixm::modes::setCommandLine(argv[i + 1]);
#endif
        else if (key == "--min-client-version") {  // 0.2.41.1: refuse older clients with "Update required"
            info.minClientVersion = argv[i + 1];
            if (!release::valid(info.minClientVersion)) throw std::runtime_error("--min-client-version is a release such as 0.2.41.1");
        }
        else if (key == "--voice")  // proximity voice relay (docs/VOICE.md)
            voiceConfig.enabled = number(argv[i + 1], 0, 1) != 0;
        else if (key == "--voice-range")
            voiceConfig.rangeM = static_cast<float>(number(argv[i + 1], 1, 50));
        else
            throw std::runtime_error("unknown server option");
    }
    // --console: the console reader thread stays blocked on standard input until the process ends.
    // At exit the C runtime locks every stream (standard input included), which waits for that read
    // forever, so a stopped server never exits (seen on Linux with SIGINT from a Pterodactyl panel).
    // Once main has returned and its objects are destroyed, end the process before that cleanup.
    if (console)
        std::atexit([] {
            std::fflush(stdout);
            std::fflush(stderr);
            std::_Exit(exitStatus);
        });
    std::filesystem::path stopPath;
    if (!stopFile.empty()) {
        constexpr std::string_view prefix = ".sixm-stop-";
        if (data.empty() || !stopFile.starts_with(prefix) || stopFile.size() != prefix.size()+32 ||
            stopFile.find_first_not_of("0123456789abcdef", prefix.size()) != std::string::npos)
            throw std::runtime_error("invalid supervisor stop marker");
        stopPath = std::filesystem::path(data) / stopFile;
        if (std::filesystem::exists(stopPath)) throw std::runtime_error("stale supervisor stop marker");
    }
    if (supervisorLog) {
        if (stopPath.empty()) throw std::runtime_error("supervisor logging requires a managed run");
        const auto logs = std::filesystem::path(data) / "logs";
        std::filesystem::create_directories(logs);
        const auto generation = stopFile.substr(11);
        if (!std::freopen((logs / (generation + ".err")).string().c_str(), "ab", stderr) ||
            !std::freopen((logs / (generation + ".jsonl")).string().c_str(), "ab", stdout))
            throw std::runtime_error("could not open managed log files");
    }
    // A011 TLS identity: a certificate, a self-signed key directory, or (with --data) a
    // self-signed key kept in <data>/state/tls, created once so its pin never changes.
    if (tlsMode == "off") {
        options.tlsCert.clear();
        options.tlsKey.clear();
        options.tlsDir.clear();
    } else if (options.backend == "tcp" && options.tlsCert.empty() && options.tlsDir.empty() && !data.empty())
        options.tlsDir = (std::filesystem::path(data) / "state" / "tls").string();
    auto listener = net::makeEndpoint(options);
    auto boundPort = listener->listen(port);
    if (!frameId && (spawn.x || spawn.y || spawn.z)) throw std::runtime_error("spawn coordinates require --world-id");
    if (info.requireSpawnTarget && !info.requireRuntimeReady) throw std::runtime_error("--require-spawn-target needs --require-runtime-ready");
    // Fatal faults leave a report in <data>/crashes (server/crash_report.hpp).
    if (!data.empty()) sixm::crash::install(std::filesystem::path(data) / "crashes", serverVersion);
    if (info.marinaSpawns && (!info.requireSpawnTarget || info.admissionRadius || frameId != 7001 ||
        std::hypot(spawn.x - marina::starts[0].x, spawn.y - marina::starts[0].y, spawn.z - marina::starts[0].z) > 0.01f))
        throw std::runtime_error("--marina-spawns requires the registered marina origin, world 7001 and strict spawn offers");
    if (info.admissionRadius && !info.requireSpawnTarget) throw std::runtime_error("--admission-radius needs --require-spawn-target");
    if (info.requireRuntimeReady && (data.empty() || !frameId))
        throw std::runtime_error("--require-runtime-ready needs --data and --world-id");
    // A014: refuse requirements this server could never grant, rather than rejecting everyone.
    if ((info.requiredCaps & (spatialCapability | vehicleCapability | runtimeReadyCapability | spawnTargetCapability)) && !frameId)
        throw std::runtime_error("--require-caps " + compat::describe(info.requiredCaps) + " needs --world-id (a shared frame)");
    if ((info.requiredCaps & (gameplayCapability | vehicleCapability | runtimeReadyCapability | spawnTargetCapability)) && data.empty())
        throw std::runtime_error("--require-caps " + compat::describe(info.requiredCaps) + " needs --data (gameplay services)");
    if ((info.requiredCaps & (runtimeReadyCapability | spawnTargetCapability)) && !info.requireRuntimeReady)
        throw std::runtime_error("runtime-ready and spawn-target admission are enabled with --require-runtime-ready / --require-spawn-target");
    Server server(hz, frameId, spawn);
    server.quietConsole = !supervisorLog && quietConsole.value_or(terminalOutput());
    server.info = info;
    server.replication.snapshotHz = snapshotHz ? (std::min)(snapshotHz, hz) : hz;
    server.fastMotion = float(fastMotionMps) / 10.f;
    server.replication.smoothSync = smoothSync;
    server.playerStates.enabled = playerStates;
    server.replication.playerInterestM = float(playerInterestM);
    server.replication.budgetBytes = poseBudgetBytes;
    server.configureVoice(voiceConfig);
    std::cout << std::unitbuf;
    if (!data.empty()) {
#ifdef SIXM_WITH_GAMEPLAY
        {   // The server package this program came from (bin/..), for the resources an update left behind.
            std::error_code ec;
            const auto folder = std::filesystem::absolute(argv[0], ec).parent_path().parent_path();
            if (!ec && std::filesystem::is_regular_file(folder / "presets" / "stock-resources.txt", ec)) sixm::stock::setPackage(folder);
        }
        server.enableGameplay(data, console);
        // A010: synthetic logins ("synthetic:<name>") let anyone play as anyone. Such a server
        // stays on a loopback address unless the operator opts in (a firewalled playtest).
        const bool loopback = options.address.rfind("127.", 0) == 0 || options.address == "::1";
        if (server.syntheticAuth() && !loopback) {
            if (!allowRemoteSynthetic)
                throw std::runtime_error("refusing to serve synthetic authentication on " + options.address +
                                         ": anyone could log in as any player. Bind 127.0.0.1, or pass "
                                         "--allow-remote-synthetic 1 for a firewalled playtest");
            std::cout << "{\"event\":\"warning\",\"text\":\"synthetic authentication on a non-loopback address; "
                         "restrict access with a firewall\"}\n";
        }
#else
        throw std::runtime_error("--data needs a server built with SIXM_WITH_GAMEPLAY");
#endif
    }
    // A011: the TLS mode, now that the accepted logins are known. auto: required when only SixM
    // accounts may join, optional otherwise (development logins and older clients still work).
    server.info.tlsPin = options.backend == "tcp" ? listener->fingerprint() : std::string();
    if (server.info.tlsPin.empty()) {
        if (tlsMode == "optional" || tlsMode == "required")
            throw std::runtime_error("--tls " + tlsMode + " needs --tls-cert and --tls-key, --tls-dir, or --data");
        server.info.tls = "off";
    } else if (tlsMode == "auto")
        server.info.tls = server.info.auth == "sixm" ? "required" : "optional";
    else
        server.info.tls = tlsMode;
    std::cout << "{\"event\":\"tls\",\"mode\":\"" << server.info.tls << "\",\"pin\":\"" << server.info.tlsPin << "\"}\n";
#ifdef SIXM_WITH_GAMEPLAY
    server.bindServerKey();
    server.registerVoiceCommands();
    server.registerNoticeCommands();
#endif
    if (voiceConfig.enabled)
        std::cout << "{\"event\":\"voice\",\"enabled\":true,\"range_m\":" << voiceConfig.rangeM << "}\n";
    if (server.info.requireAccountStatus && (server.info.auth != "sixm" || server.info.tls != "required" ||
            !server.info.issuer.starts_with("https://")))
        throw std::runtime_error("--require-account-status needs SixM-only accounts, HTTPS issuer and required TLS");
#ifdef SIXM_WITH_GAMEPLAY
    server.checkAccountServiceAtStartup();
#endif
    // Ctrl+C / Ctrl+Break (Windows); SIGINT / SIGTERM / SIGHUP (Linux, e.g. systemctl stop):
    server.prepareStatus();
    // the loop ends and the server shuts down gracefully (sessions saved, directory entry removed).
    platform::onStop(stopping);
    // 1 ms timer resolution: the loop sleeps 1 ms between polls; at the default 15.6 ms the
    // server drops ticks under load (A009 flake investigation). Linux needs nothing.
    platform::fineTimer();
    platform::keepForegroundTiming();
    std::cout << std::unitbuf << "{\"event\":\"listen\",\"pin\":\"" << listener->fingerprint()
              << "\",\"port\":" << boundPort << ",\"hz\":" << hz << "}\n";
#ifdef SIXM_WITH_GAMEPLAY
    std::optional<upnp::PortMapping> portMapping;  // [network] upnp; its end takes the port back
    {
        // The release (0.2.39) is the VERSION file of the server artifact this binary came from (bin/..).
        std::string release;
        std::error_code ec;
        const auto versionFile = std::filesystem::absolute(argv[0], ec).parent_path().parent_path() / "VERSION";
        if (std::ifstream in(versionFile); in && std::getline(in, release))
            release.erase(std::remove_if(release.begin(), release.end(), [](unsigned char c) { return std::isspace(c); }), release.end());
        if (release.empty() || release.size() > 32 || release.find_first_not_of("0123456789.-abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ") != std::string::npos)
            release = serverVersion;
        // Registration heartbeats only from a server players can reach: not from a timed run
        // (the start scripts' TLS key check) and not from a server that listens on loopback only.
        std::string skip;
        if (runMs)
            skip = "a timed run (--run-ms): no registration heartbeat";
        else if (options.address.rfind("127.", 0) == 0 || options.address == "localhost" || options.address == "::1")
            skip = "the server listens on " + options.address + " only, so players cannot reach it: no registration heartbeat. Listen on 0.0.0.0 (--address 0.0.0.0)";
        // The port players use, when a container publishes the game port under another number.
        unsigned publicPort = boundPort;
        if (const char *pp = std::getenv("SIXM_PUBLIC_PORT"); pp && *pp) {
            char *end = nullptr;
            const unsigned long v = std::strtoul(pp, &end, 10);
            if (end && !*end && v >= 1 && v <= 65535) publicPort = static_cast<unsigned>(v);
        }
        server.startDirectory(boundPort, publicPort, release, skip);
        const auto listing = server.listing();
        if (upnpAsked.value_or(listing.upnp) && !runMs) {
            if (options.address.rfind("127.", 0) == 0 && listing.upnpRouter.empty())
                std::cout << "{\"event\":\"upnp\",\"state\":\"failed\",\"text\":\"the server listens on this machine only. Listen on 0.0.0.0\"}\n";
            else
                portMapping.emplace(boundPort, publicPort, options.address, listing.upnpRouter);
        }
    }
#endif
    auto next = Clock::now();
    auto period = std::chrono::nanoseconds(1000000000 / hz);
    auto startMs = millis();
    auto nextReport = startMs + diagnosticsMs;
    auto nextStopCheck = startMs;
#ifdef SIXM_WITH_GAMEPLAY
    // A managed run (--stop-file) belongs to its supervisor, which watches this very process.
    server.allowProcessRestart(sixm::restart::available() && stopPath.empty());
#endif
    while (!stopping && (!runMs || millis() - startMs < runMs)) {
        if (!stopPath.empty() && millis() >= nextStopCheck) {
            if (std::filesystem::is_regular_file(stopPath)) break;
            nextStopCheck = millis() + 250;
        }
        const auto pass = Clock::now();
        server.poll(*listener);
#ifdef SIXM_WITH_GAMEPLAY
        server.gameplayTick();
        if (server.restartDue()) {
            restart = true;
            break;
        }
#endif
        auto now = Clock::now();
        if (now >= next) {
            server.noteLoop(now - pass, now - next);
            server.step(Id(std::chrono::duration_cast<std::chrono::milliseconds>(next.time_since_epoch()).count()));
            // 0.2.41.1: ticks stay on the wall clock. A late tick is made up on the next passes (one per pass) instead of
            // moving every later tick back: clients map tick numbers to time, and a shifted tick clock made every later
            // snapshot look late. Only a stall of over a second starts a new schedule.
            next += period;
            if (now - next > std::chrono::seconds(1))
                next = now;
        } else
            server.noteLoop(now - pass, {});
        if (!server.quietConsole && diagnosticsMs && millis() >= nextReport) {
            server.report(*listener, false);
            nextReport = millis() + diagnosticsMs;
        }
        if (Clock::now() < next)  // behind schedule: the next pass makes up a tick at once
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    server.tellClosing(*listener, 1500);
    server.shutdown();
    listener->finish();
    if (diagnosticsMs)
        server.report(*listener, true);
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    restart = false;
    exitStatus = 1;
    return 1;
}

int main(int argc, char **argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);  // names in every alphabet, not ???, in the window of a server started by hand
#endif
    bool restart = false;
    const int status = serve(argc, argv, restart);
#if !defined(_WIN32)
    if (restart) sixm::restart::holdSignals();  // a stop from here on reaches the new server
#endif
    if (!restart || stopping) return status;  // a stop during the closing wins over the restart
    std::cout << "{\"event\":\"process_restart\"}\n";
    std::cout.flush();
    std::cerr.flush();
#if !defined(_WIN32)
    sixm::restart::replaceProcess(argv);
    std::cerr << "the server could not start itself again: " << std::strerror(errno) << '\n';
    return exitStatus = 1;  // systemd and panels start a failed server again
#else
    return exitStatus = sixm::restart::exitStatus().value_or(1);
#endif
}
