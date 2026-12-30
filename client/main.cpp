#include "adapters/mock/marker.hpp"
#include "client/login_refusal.hpp"
#include "shared/sync_cadence.hpp"
#include "client/rtt.hpp"
#include "client/ping_report.hpp"
#include "client/session.hpp"
#include "client/npc_combat.hpp"
#include <set>
#ifdef SIXM_LARP_EXTENSION
#include "client/vehicle_tracks.hpp"
#endif
#include "networking/endpoint.hpp"
#include "shared/json.hpp"
#include <algorithm>
#include <atomic>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <thread>
#include "shared/platform.hpp"
#include "client/discord_presence.hpp"  // portable: Discord is reached only on Windows
#ifdef SIXM_CLIENT_CONTENT
#include "client/content_fetch.hpp"
#include "client/own_models.hpp"
#include "client/stream_fetch.hpp"
#include "client/stream_stage.hpp"
#include "shared/stream_process.hpp"
#if defined(SIXM_WITH_VOICE)
#include "client/stream_sounds.hpp"
#endif
#endif
#ifdef SIXM_WITH_VOICE
#include "client/voice/link.hpp"
#endif
#if defined(SIXM_UI_OVERLAY) || defined(SIXM_LARP_EXTENSION)
#include "client/failure_text.hpp"
#include "client/session_status.hpp"
#endif
#ifdef SIXM_UI_OVERLAY
#include "client/ui_overlay.hpp"
#include "shared/chat_log.hpp"
#endif
#include "client/early_pump.hpp"  // every build (Linux too): the hello goes out before the slow start steps
#ifdef SIXM_LARP_EXTENSION
#include "adapters/larp/live_adapter.hpp"
#include "client/npc_channel.hpp"
#include "client/native_session_page.hpp"
#include "client/native_phone.hpp"
#ifdef SIXM_HANDSET_LAB
#include <thread>
namespace sixm::client { void runHandset(std::stop_token,DWORD,std::filesystem::path,DWORD); }
#endif
#include "client/menu_mailbox.hpp"
#include "client/social_link.hpp"
#include "client/interact_link.hpp"
#include "client/hover_link.hpp"
#include "client/powers_link.hpp"
#include "client/arena_trial.hpp"
#include "client/headless_moves.hpp"
#include "client/headless_hex.hpp"
#include "adapters/ui/peek_hotkey.hpp"
#include "client/golf_link.hpp"
#include "client/pool_mailbox.hpp"
#include "client/furniture_mailbox.hpp"
#include "client/house_mailbox.hpp"
#include "client/arena_link.hpp"
#include "client/hud_link.hpp"
#include "client/key_bindings_link.hpp"
#include "client/pages_way.hpp"
#include "client/starter_weapons_link.hpp"
namespace sixm::larp {
int check(std::string_view);
int presentationStatus(std::string_view, std::string_view);
int status(std::string_view);
}
#endif
using namespace sixm;
namespace {
struct Options {
    unsigned port = 30120, duration = 4000, repeat = 1, timeoutMs = 2000;
    bool limited{}, walking{}, gaitTrial{}, standing{}, query{}, spatial{}, requireAppearance{}, mirrorModel{};
    unsigned reloadMs{}, larpPid{};
    net::Options transport;
    // Gameplay (protocol minor 2): log in after joining, then send commands in order.
    std::string login, loginFile, providerPin, remoteConfig;
    unsigned tagRange{50};
    bool tagIds{}, worldPresentation{}, vehicleTrace{};
    // A014: compatibility host named in the hello (default: "larp" with --larp-pid, else "headless").
    std::string hostProfile;
    // C013: negotiate vehicle entities (needs --spatial and --login); drive a controlled vehicle
    // round a circuit at this speed with the mock adapter (0: report no samples).
    bool vehicles{};
    bool population{};    // 0.2.43 tests: a headless client asks for populationCapability and walks what it owns
    bool npcCombat{};     // shared world v1 tests: ...and the v1 bits (NPC fights, hand-over, clerks, crew dispatch)
    Id npcAttackAfterMs{};// shared world v1 tests: attack the nearest server NPC after this long (engage, then hits)
    Id npcAdoptAfterMs{}; // shared world v1 tests: adopt a robbery clerk where this client stands after this long
    bool npcDrivers{};    // tests: ...and npcDriverCapability (people who drive for a script)
    bool traffic{};       // 0.2.43 tests: ...and trafficCapability, and drives the cars it owns
    bool spots{};         // 0.2.43 tests: ...and spotCapability, and reports a street around itself (pavement, lanes, kerbs)
    Id claimAfterMs{};    // 0.2.43 tests: a headless client claims (enters) the nearest replica car after this long
    bool robberyWorld{};  // 0.2.43 tests: a headless client asks for robberyWorldCapability (the game client always does)
    bool vehicleLooks{};  // 0.2.43 tests: a headless client asks for vehicleLookCapability (the game client always does)
    // Smooth sync (DESIGN-SMOOTH-SYNC 3B/3D/3E): ask for player samples, pose batches and adaptive rates. A game client
    // always does (with the shared frame); a headless one only with --smooth-sync 1.
    bool smoothSync{}, smoothSyncSet{};
    // 0.2.44 player states: a game client always asks (with checked spawn); a headless one with --player-states 1, and
    // plays --state-trial (MarkerAdapter::stateTrial).
    bool playerStates{};
    unsigned long interactPid{};  // 0.2.46 tests (tests/interact-e2e.ps1): a headless client keeps the prompt records under this process id
    bool starterWeapons{};  // 0.2.43 tests (tests/starter-weapons.ps1): a headless client asks for starterWeaponsCapability
    std::string stateTrial;
    std::string hoverTrial;
    bool arenaTrial{};  // tests (tests/arena-e2e.py): a headless client plays in arenas (client/arena_trial.hpp)
    std::string arenaBot, arenaBotModel{"a_m_y_aa_streetwear_casual_mixed_mid_00"};  // tests: and by itself, among real games
    std::string moveTrial;   // tests (tests/powers-e2e.py): a headless client's scripted super strength (client/headless_moves.hpp)
    std::string hexTrial;   // tests (tests/powers-e2e.py): the hexlord's powers, scripted (client/headless_hex.hpp)
    bool noHex{};           // tests: a client from before them
    std::string powerTrial;  // tests (tests/powers-e2e.ps1): a headless client asks for powersCapability (MarkerAdapter::powerTrial)
    float vehicleDrive{}, vehicleJump{};
    std::vector<std::string> commands;
    bool interactive{}, loginStdin{}, requireRuntimeReady{}, requireSpawnTarget{};
    // C010: the in-game UI in an overlay over the game process's window (Windows, needs --login).
    unsigned uiGamePid{};
    std::string uiHost, uiEvidence;
    bool uiScript{}, uiKeep{};
    unsigned uiIdleMs = 120000;
    std::string chatLog;  // the lobby chat's log folder (default %LOCALAPPDATA%\SixM\logs; "off": none)
    // Proximity voice (docs/VOICE.md): on by default for a game client (--larp-pid or --ui-overlay).
    bool voiceSet{}, voice{};
    std::string voiceBackend = "wasapi", voiceSettings, voiceMode;
    double voiceTone{};
    std::vector<double> voiceListen;
    bool voiceRadio{}, voiceChannels{true};  // the mock's radio key held; 0: as a client from before channels (tests)
    // SixM Online: the game draws the multiplayer panel, session card and key hint (--native-hud 0: the CEF HUD does).
    bool nativeHud = true;
    std::string keysFile;  // the chat and player-list keys (default %LOCALAPPDATA%\SixM\keys.cfg)
    // Discord Rich Presence (client/discord_presence.hpp): SixM's Discord application, the player's own on/off file.
    std::string discordApp = SIXM_DISCORD_APP_ID, presenceFile;
    bool noPresence{};
    unsigned phoneLauncher{};
    std::string contentCache;  // server content: pages a server sends (docs/developers/CLIENT_CONTENT.md)
    // Server-sent game content (docs/developers/STREAM_CONTENT.md): what the player agreed to download (the launcher asks
    // before the join; absent: none, and the client does not even ask the server for it) and whether server sounds play.
    std::string streamConsent = "none", streamApproval;
    bool streamSounds = true;
    double streamSoundVolume = 100;  // the player's volume for server sounds, 0..100
    std::string streamStage;     // explicit development override, defaults to this process's PID and creation time
    std::string streamCompiler;  // sixm-compile (default: beside sixm-client)
    std::string streamGame;      // the player's game folder, where server models take their donors from
};


/// Server content is negotiated only by a client that can store it (--content-cache).
bool contentWanted(const Options &opt, bool gameplay) {
#ifdef SIXM_CLIENT_CONTENT
    return gameplay && !opt.contentCache.empty();
#else
    if (!opt.contentCache.empty()) throw std::runtime_error("--content-cache: this client build cannot download server content");
    return false;
#endif
}
/// Server-sent game content is negotiated only with a content cache and the player's consent.
bool streamWanted(const Options &opt, bool gameplay) {
#ifdef SIXM_CLIENT_CONTENT
    return contentWanted(opt, gameplay) && opt.streamConsent != "none";
#else
    (void)gameplay;
    if (opt.streamConsent != "none") throw std::runtime_error("--stream-consent: this client build cannot download server content");
    return false;
#endif
}
int uiFailures = 0;

// Graceful leave on Ctrl+C / Ctrl+Break, and in interactive mode on "quit" or end of input.
std::atomic_bool interrupted{};
std::mutex inputMutex;
std::deque<std::string> inputLines;
bool inputClosed{};
void readInput() {
    std::thread([] {
        std::string line;
        while (std::getline(std::cin, line)) {
            if (line.starts_with("\xEF\xBB\xBF"))  // a byte-order mark from piped PowerShell input
                line.erase(0, 3);
            while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
                line.pop_back();
            std::lock_guard lock(inputMutex);
            inputLines.push_back(line);
        }
        std::lock_guard lock(inputMutex);
        inputClosed = true;
    }).detach();
}

/// A011: a join token handed over in a file (the launcher writes it into its own profile). The
/// first line is the credential; the file is deleted at once, before the token is even checked,
/// so it never outlives this process and never appears on a command line or in a log.
std::string readLoginFile(const std::string &path) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_regular_file(path, ec))
        throw std::runtime_error("--login-file: no such file");
    const auto size = fs::file_size(path, ec);
    std::string line;
    if (!ec && size <= 4096) {
        std::ifstream in(path, std::ios::binary);
        std::getline(in, line);
    }
    fs::remove(path, ec);
    if (ec)
        std::cerr << "warning: could not delete the login file\n";
    if (size > 4096)
        throw std::runtime_error("--login-file: larger than 4 KiB");
    if (line.starts_with("\xEF\xBB\xBF"))
        line.erase(0, 3);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
        line.pop_back();
    if (line.empty())
        throw std::runtime_error("--login-file: empty");
    return line;
}

/// Status query (no join): info -> status, then the server closes the connection.
void query(const Options &opt, net::Endpoint &endpoint) {
    const auto started = millis();
    const auto deadline = started + opt.timeoutMs;
    auto link = endpoint.connect(opt.port);
    auto &io = *link;
    Message info{Kind::info};
    info.request = started ^ 0x5357u;
    io.enqueue(encode(info));
    // The ping is timed from when the request actually left (after TCP and TLS setup) to the reply: one round
    // trip, like the in-game ping. Timing from before connect counted the handshakes too (about 2-3x too high).
    Id sentAt = 0;
    for (;;) {
        endpoint.poll();
        io.flush();
        if (!sentAt && io.drained()) sentAt = millis();
        if (auto records = io.receive(); !records.empty()) {
            auto m = decode(records.front());
            if (m.kind == Kind::reject)
                throw std::runtime_error(m.reason == Id(Reason::capacity) ? "status query refused: rate limited"
                                                                           : "status query not supported");
            if (m.kind != Kind::status || m.request != info.request)
                throw std::runtime_error("status query not supported");
            const auto ping = millis() - (sentAt ? sentAt : started);
            std::string extra = m.text.empty() ? std::string("{}") : m.text;  // JSON object from the server
            if (extra.size() < 2 || extra.front() != '{' || extra.back() != '}')
                throw std::runtime_error("invalid status");
            // A011: "secure": this query ran inside TLS; "peer_pin": the key the server presented
            // (the server's own "tls" and "tls_pin" come in its status text).
            std::cout << "{\"event\":\"status\",\"players\":" << m.players << ",\"capacity\":" << m.capacity
                      << ",\"ping_ms\":" << ping << ",\"secure\":" << (io.secure() ? "true" : "false");
            if (io.secure())
                std::cout << ",\"peer_pin\":\"" << jsonEscape(io.peerPin()) << "\"";
            std::cout << (extra.size() > 2 ? "," : "") << extra.substr(1, extra.size() - 2) << "}\n";
            return;
        }
        if (io.ended())
            throw std::runtime_error("status query not supported");
        if (millis() >= deadline)
            throw std::runtime_error("status query timed out");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

void run(const Options &opt, net::Endpoint &endpoint) {
    if (opt.larpPid && opt.vehicleDrive > 0)
        throw std::runtime_error("Scripted vehicle driving is unavailable on a game host");
    if (opt.larpPid && opt.vehicles && (!opt.requireSpawnTarget || opt.remoteConfig.empty() || !opt.mirrorModel))
        throw std::runtime_error("The private vehicle trial needs checked spawn, calibrated frame and observed avatars");
    const auto started = millis();
    auto link = endpoint.connect(opt.port);
    auto &io = *link;
    // 0.2.43 test: the handshake and the hello go out before the slow start steps (client/early_pump.hpp).
    client::EarlyPump early;
    const bool tlsLink = opt.transport.tls && opt.transport.backend == "tcp";
    (void)early.pump(endpoint, io, 3000, tlsLink);
    bool lost = false, reloaded = false;
    std::unique_ptr<MarkerAdapter> selected;
#ifdef SIXM_LARP_EXTENSION
    if (opt.larpPid) {
        const auto policy = opt.mirrorModel ? larp::PeerModelPolicy::requireObservation :
            opt.requireAppearance ? larp::PeerModelPolicy::requireDocument : larp::PeerModelPolicy::allowFallback;
        selected = std::make_unique<larp::LiveAdapter>(opt.larpPid,opt.providerPin,opt.spatial,opt.remoteConfig,opt.tagRange,opt.tagIds,policy,opt.requireSpawnTarget,opt.vehicles);
    }
    else
#endif
        selected = std::make_unique<MarkerAdapter>(opt.limited, opt.walking, opt.gaitTrial, opt.standing);
    if (opt.vehicleDrive > 0)
        selected->driveVehicles(opt.vehicleDrive, opt.vehicleJump);
    if (!opt.hoverTrial.empty() && !opt.larpPid) selected->hoverTrial(opt.hoverTrial);
    if (!opt.stateTrial.empty()) {
        if (opt.larpPid) throw std::runtime_error("--state-trial is for headless clients");
        selected->stateTrial(opt.stateTrial);
    }
    if (!opt.powerTrial.empty()) {
        if (opt.larpPid) throw std::runtime_error("--power-trial is for headless clients");
        selected->powerTrial(opt.powerTrial);
    }
    auto &adapter = *selected;
    if (adapter.describe().major != adapterMajor)
        throw std::runtime_error("incompatible adapter contract");
    struct Stop {
        Adapter &a;
        ~Stop() { a.stop(); }
    } stop{adapter};
    adapter.start();
    // Gameplay is requested only with --login; --interactive alone (for "quit") works with any server.
    const bool gameplay = !opt.login.empty();
    unsigned delayMs = 200;
#ifdef SIXM_LARP_EXTENSION
    if (opt.larpPid && larp::pairCaptureEnabled(opt.larpPid)) delayMs = 100;
#endif
    const bool voiceWanted = opt.voiceSet ? opt.voice : (opt.larpPid != 0 || opt.uiGamePid != 0);
#ifdef SIXM_WITH_VOICE
    voice::Sounds serverSounds;  // before voiceLink: its audio thread mixes these until the link is gone
    std::unique_ptr<voice::Link> voiceLink;
    if (voiceWanted) {
        voice::LinkOptions vo;
        vo.backend = opt.voiceBackend;
        vo.toneHz = opt.voiceTone;
        vo.listen = opt.voiceListen;
        vo.radio = opt.voiceRadio;
        if (!opt.voiceMode.empty())
            vo.mode = opt.voiceMode == "off" ? voice::Mode::off : opt.voiceMode == "open" ? voice::Mode::open : voice::Mode::pushToTalk;
        vo.settingsFile = opt.voiceSettings;
        vo.gamePid = opt.larpPid ? opt.larpPid : opt.uiGamePid;
        voiceLink = std::make_unique<voice::Link>(vo);
    }
    // Server sounds (STREAM_CONTENT.md): mixed into the voice output; they need the player's consent and sounds on.
    serverSounds.setVolume(opt.streamSoundVolume / 100.f);
    if (voiceLink && opt.streamSounds) voiceLink->setSounds(&serverSounds);
#else
    if (opt.voiceSet && opt.voice) throw std::runtime_error("This client build does not include voice (SIXM_WITH_VOICE)");
#endif
    ClientSession session(adapter, endpoint, io, opt.larpPid == 0, started,
                          (voiceWanted ? voiceCapability | (gameplay && opt.voiceChannels ? voiceChannelCapability : 0) : 0) |
                          (gameplay ? gameplayCapability | playerTagCapability : 0) | (opt.spatial ? spatialCapability : 0) |
                          (gameplay && opt.spatial && (!opt.larpPid || (opt.mirrorModel && opt.worldPresentation)) ? runtimeReadyCapability : 0) |
                              (opt.requireSpawnTarget ? spawnTargetCapability : 0) | (gameplay && opt.spatial && opt.vehicles ? vehicleCapability : 0) |
                              (contentWanted(opt, gameplay) ? contentCapability : 0) | (gameplay ? lookCapability : 0) |
                              // 0.2.43: the server's starter weapons, given in game by the SixM Menu (client/starter_weapons_link.hpp)
                              (gameplay && (opt.larpPid || opt.starterWeapons) ? starterWeaponsCapability : 0) |
                              // 0.2.46: the press-E prompts resources show, drawn by the game module (client/interact_link.hpp)
                              (gameplay && opt.spatial && (opt.larpPid || opt.interactPid) ? interactCapability : 0) |
                              // Skyhook hoverbikes, where the server has them on (client/hover_link.hpp)
                              (gameplay && opt.spatial && opt.vehicles ? hoverbikeCapability : 0) |
                              // Arenas (client/arena_link.hpp), where the server has them on
                              (gameplay && opt.spatial && opt.larpPid && opt.requireSpawnTarget ? arenaCapability : 0) |
                              // Powers (shared/power_state.hpp): granted only by a server that turned them on
                              (gameplay && opt.spatial && (opt.larpPid ? opt.requireSpawnTarget : !opt.powerTrial.empty()) ? powersCapability | (opt.noHex ? 0 : hexCapability) : 0) |
                              // Server-sent game content (STREAM_CONTENT.md): only with the player's consent; sounds need the voice output
                              (streamWanted(opt, gameplay) ? streamCapability : 0) |
                              (streamWanted(opt, gameplay) && voiceWanted && opt.streamSounds ? streamSoundCapability : 0) |
                              // 0.2.41.3: the game's teleports move the avatar on the server too (LiveAdapter::relocationReport)
                              (gameplay && opt.spatial && ((opt.larpPid && opt.requireSpawnTarget) || opt.arenaTrial) ? relocationCapability : 0) |
                              // 0.2.42: movement faster than 10 m/s (a car the server did not spawn) followed, not relocated
                              (gameplay && opt.spatial && ((opt.larpPid && opt.requireSpawnTarget) || opt.arenaTrial) ? fastMotionCapability | (opt.arenaTrial ? arenaCapability : 0) : 0) |
                              // 0.2.43: every player sees a SixM car in the same paint (LiveVehicles looks)
                              (gameplay && opt.spatial && opt.vehicles && (opt.larpPid || opt.vehicleLooks) ? vehicleLookCapability : 0) |
                              // 0.2.43: the server's pedestrians (the game module shows and runs them, shared/world_entities_channel.hpp)
                              (gameplay && opt.spatial && (opt.larpPid || opt.population) ? populationCapability : 0) |
                              // 0.2.43 review fix 6: whether the server runs police (else the game's own police stay)
                              (gameplay && opt.spatial && (opt.larpPid || opt.population) ? policeCapability : 0) |
                              // 0.2.43: the server's traffic and parked cars (shared/world_vehicles_channel.hpp)
                              (gameplay && opt.spatial && (opt.larpPid || (opt.population && opt.traffic)) ? trafficCapability : 0) |
                              // People who drive for a server's script (msix.npcs.drive), with or without the server's street
                              (gameplay && opt.spatial && (opt.larpPid || opt.npcDrivers) ? npcDriverCapability : 0) |
                              // Shared world v1: NPC fights, in-place hand-over, adopted robbery clerks, crew dispatch
                              // (shared/npc_combat_channel.hpp); a headless client asks with --npc-combat 1
                              (gameplay && opt.spatial && (opt.larpPid || (opt.population && opt.npcCombat))
                                   ? npcCombatCapability | npcHandoverCapability | robberyClerkCapability | crewDispatchCapability : 0) |
                              // 0.2.43 fix: where the game puts people and cars near the player (the game module's spot scout)
                              (gameplay && opt.spatial && (opt.larpPid || (opt.population && opt.spots)) ? spotCapability : 0) |
                              // 0.2.43 teleport prewarm: the game says where it just put the player and holds the screen dark
                              // until the server's people and cars there are in (shared/prewarm.hpp)
                              (gameplay && opt.spatial && opt.larpPid && opt.requireSpawnTarget ? prewarmCapability : 0) |
                              // 0.2.43: weapon sync, what the player holds and does shown to others (WEAPONS.md)
                              (gameplay && opt.spatial && ((opt.larpPid && opt.requireSpawnTarget) || opt.arenaTrial) ? weaponCapability : 0) |
                              // smooth sync: the game's own position on intents, velocities on poses, batches, per-viewer rates
                              (opt.spatial && (opt.smoothSyncSet ? opt.smoothSync : opt.larpPid != 0) ? smoothSyncCapabilities : 0) |
                              // 0.2.44: postures, scenarios, carry links (shared/player_state.hpp)
                              (opt.spatial && (opt.larpPid ? opt.requireSpawnTarget : opt.playerStates) ? playerStateCapability : 0) |
                              (gameplay && opt.spatial && opt.requireSpawnTarget ? downedCapability : 0) |
                              // 0.2.43: robbery places the same for everyone (shared/robbery_world.hpp)
                              (gameplay && opt.spatial && (opt.larpPid || opt.robberyWorld) ? robberyWorldCapability : 0),
                          delayMs, opt.requireRuntimeReady,
                          !opt.hostProfile.empty() ? opt.hostProfile : opt.larpPid ? std::string("larp") : std::string("headless"));
    (void)early.pump(endpoint, io, 3000, tlsLink);  // the hello the session queued
#ifdef SIXM_WITH_VOICE
    if (voiceLink) session.onVoice = [&](const Message &m) { voiceLink->received(m, millis()); };
#endif
    session.onReject = [](Id reason, const std::string &detail) {
        std::cout << "{\"event\":\"rejected\",\"reason\":" << reason << ",\"detail\":\"" << jsonEscape(detail)
                  << "\",\"text\":\"" << jsonEscape(compat::explain(detail)) << "\"}\n";
    };
    std::cout << "{\"event\":\"adapter\",\"name\":\"" << adapter.describe().name
              << "\",\"capabilities\":" << adapter.describe().capabilities << "}\n";
    bool loginSent{}, awaiting{}, quit{}, tlsShown{}, joinedShown{};
    bool presentationAdmitted = !gameplay;
    std::uint32_t presentationWanted = 0;  // SixM Online presentation flags last requested
    // C016: round-trip latency on this connection ("ping" commands, every 2 s once logged in).
    client::RttTracker rtt;
    client::PingReport pingReport;  // the player list's ping: reported once the server accepts it
    size_t nextCommand{};
    Id commandPause{};  // C013 tests: "pause <ms>" in --commands waits before the next command
#ifdef SIXM_UI_OVERLAY
    std::unique_ptr<client::UiOverlay> ui;
    if (opt.uiGamePid) {
        if (!gameplay)
            throw std::runtime_error("--ui-overlay needs --login (the pages use this player's session)");
        client::UiOverlayOptions uo;
        uo.gamePid = opt.uiGamePid;
        uo.host = opt.uiHost; // empty: ui_host\msix_cef_ui_host.exe beside this client
        uo.script = opt.uiScript;
        uo.keepProfiles = opt.uiKeep;
        uo.evidence = opt.uiEvidence;
        uo.idleMs = opt.uiIdleMs;
        uo.hostProfile = opt.hostProfile;
        if (!opt.uiScript) uo.pagesFile = client::PagesWay::defaultFile();
        // The scripted check never writes into the player's own chat logs unless it names a folder.
        if (opt.chatLog != "off" && (!opt.chatLog.empty() || !opt.uiScript))
            uo.chatLogDir = opt.chatLog.empty() ? sixm::chat::defaultChatLogDir() : std::filesystem::path(opt.chatLog);
        ui = std::make_unique<client::UiOverlay>(uo, session);
        if (!ui->start())
            throw std::runtime_error("the in-game UI could not start");
        (void)early.pump(endpoint, io, 3000, tlsLink);  // after CEF's start
    }
#endif
#if defined(SIXM_UI_OVERLAY) || defined(SIXM_LARP_EXTENSION)
    client::SessionStatus status;
    // Discord Rich Presence: only a player's game client (not a test or script client), with SixM's Discord application
    // configured, and the player's own setting on.
    std::unique_ptr<client::presence::DiscordPresence> discord;
    const long long presenceStart = client::presence::unixMillis();
    if (!opt.noPresence && !opt.uiScript && (opt.larpPid || opt.uiGamePid) && client::presence::validAppId(opt.discordApp) &&
        client::presence::playerAllows(opt.presenceFile.empty() ? client::presence::defaultSettingsFile() : std::filesystem::path(opt.presenceFile))) {
        discord = std::make_unique<client::presence::DiscordPresence>(opt.discordApp);
        std::cout << "{\"event\":\"discord_presence\",\"running\":" << (discord->running() ? "true" : "false") << "}\n";
    }
    auto publishStatus = [&] {
#ifdef SIXM_UI_OVERLAY
        if (ui) ui->sessionChanged(status.json(millis(), rtt), !opt.uiScript && status.needsCharacterPicker());
#endif
        if (discord) {
            const auto &pp = status.profile().presence;
            client::presence::View v;
            v.allowed = pp.enabled;
            v.link = client::linkName(status.state());
            v.server = status.server();
            v.players = status.players();
            v.capacity = status.capacity();
            v.startUnixMs = presenceStart;
            discord->set(client::presence::activityJson(v));
        }
    };
#ifdef SIXM_UI_OVERLAY
    if (ui && !opt.uiScript) ui->enableResources(status.profile().resources); // freeroam until the server says otherwise
#endif
    publishStatus();
#endif
#ifdef SIXM_LARP_EXTENSION
    VehicleTracks vehicles;
    std::unique_ptr<client::NativeSessionPage> nativePage;
    std::unique_ptr<client::NativePhone> nativePhone;  // SixM app on the game's phone (client/native_phone.hpp)
    client::PhoneWallet phoneWallet;
    Id nextFrontendBind{}, nextPhoneBind{};
#ifdef SIXM_PHONE_MARKET
    client::MarketFeed marketFeed(client::fetchPhoneMarket);
    const auto phoneDir = std::filesystem::path(opt.contentCache).parent_path();
    const bool nativeMarket = !phoneDir.is_absolute() ||
        GetPrivateProfileIntW(L"phone", L"pooop", 1, (phoneDir / "phone.ini").c_str()) == 1;
#endif
#ifdef SIXM_HANDSET_LAB
    std::jthread handsetThread;
    if(nativeMarket && opt.larpPid && phoneDir.is_absolute())
        handsetThread=std::jthread(client::runHandset,opt.larpPid,phoneDir,opt.phoneLauncher);
#endif
    std::unique_ptr<client::MenuMailbox> menuMailbox;  // F8 menu (SixMMenu.asi): vehicle actions for the server
    std::unique_ptr<client::PoolMailbox> poolMailbox;  // SixM Online pool: the match for the game, its shots for the server
    std::unique_ptr<client::FurnitureMailbox> furnitureMailbox;  // SixM Online furniture: the room for the game, its H key for the server
    std::unique_ptr<client::HouseMailbox> houseMailbox;  // SixM Builder: the houses near the player for the game, its doors for the server
    Id nextHouseBind{};
    std::unique_ptr<client::ArenaLink> arenaLink;  // SixM Arcade: the arena for the game, what the game asks for the server
    client::StarterWeaponsLink starterWeapons;  // 0.2.43: the server's starter weapons for the SixM Menu, which gives them
    Id nextMenuBind{};
    std::string menuPolicyWire;  // the server's last "player.menu" event (the F8 menu's policy), for the mailbox
    std::unique_ptr<client::GolfLink> golfLink;  // SixM Online minigolf: the server's game for the game module, its putts back
    Id nextGolfBind{};
    bool menuLeave{};  // F8 menu > Online > Leave Server
    Id nextMenuPages{};  // F8 menu > Online > Server Pages
    client::SocialLink social;  // SixM Online name tags and emotes for the game module (client/social_link.hpp)
    Id nextSocialBind{};
    client::InteractLink interact;  // 0.2.46: the press-E prompts resources show (client/interact_link.hpp)
    // SixM Online: the game's own panel, session card and key hint, and the key bindings the F8 menu changes.
    client::HudLink hudLink;
    client::KeyBindingsLink keyLink(opt.keysFile.empty() ? client::defaultKeysFile() : std::filesystem::path(opt.keysFile));
    bool keyLinkBound{}, nativeHudAnnounced{};
    Id nextKeyBind{};
    const std::string release = client::releaseVersion();
#ifdef SIXM_UI_OVERLAY
    if (ui && opt.larpPid) {  // the saved bindings, before the first key press
        std::string why;
        if (!ui->setHotkey("chat", keyLink.keys().chat, why) || !ui->setHotkey("players", keyLink.keys().players, why))
            std::cout << "{\"event\":\"key_bindings_refused\",\"text\":\"" << jsonEscape(why) << "\"}\n";
    }
#endif
    Id modelRequest{};
    if (opt.requireSpawnTarget && opt.larpPid) session.onSelfPose=[&](Pose p){
        auto &live=static_cast<larp::LiveAdapter&>(adapter);
        live.setMotionLimit(session.welcome.caps & fastMotionCapability ? fastMotionLimit : 1.f);  // 0.2.42, as negotiated
        live.setSelfEntity(session.welcome.entity);  // 0.2.44: a remote player's carry link may name this player
        live.onSelfPose(p);
    };
#endif
#ifdef SIXM_CLIENT_CONTENT
    std::unique_ptr<client::ContentFetcher> contentFetch;
    if (!opt.contentCache.empty()) {
        contentFetch = std::make_unique<client::ContentFetcher>(opt.contentCache);
        session.onBlob = [&](const Message &m) { contentFetch->blob(m, millis()); };
    }
    std::unique_ptr<client::StreamFetcher> streamFetch;
    if (streamWanted(opt, gameplay)) {
        client::StreamConsent consent{};
        (void)client::parseStreamConsent(opt.streamConsent, consent);
        streamFetch = std::make_unique<client::StreamFetcher>(opt.contentCache, consent, opt.streamSounds, opt.streamApproval);
        session.onBlob = [&](const Message &m) {
            if (m.request >= client::streamRequestBase) streamFetch->blob(m, millis());
            else if (contentFetch) contentFetch->blob(m, millis());
        };
    }
    // Game files for this game process (client/stream_stage.hpp): only for a game client, or a test naming the folder.
    std::unique_ptr<client::StreamStage> streamStage;
    if (streamFetch) {
        std::filesystem::path folder = opt.streamStage;
        const unsigned gamePid = opt.larpPid ? opt.larpPid : opt.uiGamePid;
#ifdef _WIN32
        if (folder.empty() && gamePid) folder = stream::processFolder(gamePid);
        std::filesystem::path compiler = opt.streamCompiler;
        if (compiler.empty()) {
            wchar_t self[MAX_PATH]{};
            if (GetModuleFileNameW(nullptr, self, MAX_PATH)) compiler = std::filesystem::path(self).parent_path() / "sixm-compile.exe";
        }
        if (!folder.empty()) streamStage = std::make_unique<client::StreamStage>(opt.contentCache, folder, compiler, opt.streamGame);
#else
        (void)gamePid;
#endif
    }
#ifdef SIXM_WITH_VOICE
    std::unique_ptr<client::StreamSoundPlayer> soundPlayer;
    if (streamFetch && voiceLink && opt.streamSounds) soundPlayer = std::make_unique<client::StreamSoundPlayer>(*streamFetch, serverSounds);
#endif
#endif
    // Shared world v1 (client/npc_combat.hpp): NPC fights, adopted robbery clerks, crew dispatch; made once joined.
    std::unique_ptr<NpcCombatClient> npcCombat;
    HeadlessFighter fighter;            // the headless test client's own NPC fights (no game)
#ifdef SIXM_LARP_EXTENSION  // powers and Skyhook need the runtime SDK's JSON: only that build has them
    client::HeadlessMoves headlessMoves;
    if (!opt.moveTrial.empty() && opt.powerTrial.empty()) throw std::runtime_error("--move-trial needs --power-trial");
    std::optional<client::ArenaTrial> arenaTrial;
    if (opt.arenaTrial && !opt.larpPid) arenaTrial.emplace(static_cast<MarkerAdapter &>(*selected), opt.arenaBot, opt.arenaBotModel);
    headlessMoves.script(opt.moveTrial);
    client::HeadlessHex headlessHex;
    if (!opt.hexTrial.empty() && opt.powerTrial.empty()) throw std::runtime_error("--hex-trial needs --power-trial");
    headlessHex.script(opt.hexTrial);
    if (!opt.larpPid) headlessMoves.cars(selected.get());
#endif
    std::set<Id> npcRequests;           // npc-* commands in flight (their results are logged, never a scripted reply)
    auto sendNpc = [&](const std::string &line) {
        if (line.empty() || !session.active() || !session.gameplay()) return;
        npcRequests.insert(session.sendBackgroundCommand(line));
        std::cout << "{\"event\":\"npc_command\",\"text\":\"" << jsonEscape(line) << "\"}\n";
    };
    session.onText = [&](const Message &m) {
        if (m.kind == Kind::result && npcRequests.erase(m.request)) {
            std::cout << "{\"event\":\"npc_result\",\"ok\":" << (m.status == 0 ? "true" : "false") << ",\"text\":\"" << jsonEscape(m.text)
                      << "\"}\n";
            return;
        }
        if (npcCombat && m.kind == Kind::notice && npcCombat->notice(m.text)) {
            if (!npcCombat->hits().empty() && m.text.find("\"npc.hit\"") != std::string::npos) {
                const auto &h = npcCombat->hits().back();
                std::cout << "{\"event\":\"npc_hit_received\",\"entity\":" << h.entity << ",\"attacker\":" << h.attacker << ",\"damage\":"
                          << h.damage << "}\n";
                // Headless: an NPC this client runs takes the forwarded damage itself (a game applies it: npc_host.inl).
                if (!opt.larpPid && session.npcs)
                    if (auto it = session.npcs->all().find(h.entity); it != session.npcs->all().end() && it->second.owner)
                        if (auto body = fighter.damage(h.entity, it->second.grant, h.attacker, h.damage)) {
                            const auto &p = it->second.pose;
                            sendNpc(npcCombat->event(*body, p.x, p.y, p.z, p.heading, millis()));
                        }
            } else if (m.text.find("\"police.crew\"") != std::string::npos) {
                std::cout << "{\"event\":\"police_crew\",\"crew\":" << npcCombat->crewList().size() << ",\"stars\":" << npcCombat->stars()
                          << ",\"dispatch_off\":" << (npcCombat->dispatchOff() ? "true" : "false") << "}\n";
            }
            return;
        }
#ifdef SIXM_CLIENT_CONTENT
        if (contentFetch && m.kind == Kind::notice && contentFetch->notice(m.text, millis())) return;
        if (streamFetch && m.kind == Kind::notice && streamFetch->notice(m.text, millis())) return;
#ifdef SIXM_WITH_VOICE
        if (soundPlayer && m.kind == Kind::notice && soundPlayer->notice(m.text)) return;
#endif
#endif
        if (m.kind == Kind::result && m.request && rtt.reply(m.request, millis())) {
            if (m.status == 0) pingReport.pong(m.text);
            // C016: a latency probe's reply, never one of this client's commands or a page call.
            std::cout << "{\"event\":\"rtt\",\"ms\":" << rtt.lastMs() << ",\"smoothed_ms\":" << rtt.smoothedMs()
                      << ",\"samples\":" << rtt.samples() << ",\"lost\":" << rtt.lost() << "}\n";
#ifdef SIXM_LARP_EXTENSION
            if (opt.requireSpawnTarget && opt.larpPid) static_cast<larp::LiveAdapter&>(adapter).setRoundTrip(rtt.smoothedMs());
#endif
#if defined(SIXM_UI_OVERLAY) || defined(SIXM_LARP_EXTENSION)
            if (m.status == 0) (void)status.pong(m.text);
            publishStatus();
#endif
            return;
        }
#if defined(SIXM_UI_OVERLAY) || defined(SIXM_LARP_EXTENSION)
        // All background commands have their own request range. Late replies must not
        // acknowledge a foreground command or populate a subsequent visit to the menu.
        if (m.kind == Kind::result && m.request > ClientSession::backgroundBase) {
#ifdef SIXM_LARP_EXTENSION
            if (nativePage) nativePage->reply(m, GetTickCount64());
            if (nativePhone) nativePhone->reply(m);
            if (menuMailbox) menuMailbox->reply(m, GetTickCount64());
            if (golfLink) golfLink->reply(m, GetTickCount64());
            if (poolMailbox) poolMailbox->reply(m, GetTickCount64());
            if (furnitureMailbox) furnitureMailbox->reply(m);
            if (houseMailbox) houseMailbox->reply(m);
#endif
            return;
        }
        if (m.kind == Kind::result && m.request == 0 && status.login(m.status == 0, m.text))
            publishStatus();
        if (m.kind == Kind::notice) {
#ifdef SIXM_LARP_EXTENSION
            if (opt.larpPid) {
                if (m.text.starts_with("stopped playing (")) {
                    phoneWallet = {};
                    nativePhone.reset();
                } else phoneWallet.notice(m.text);
            }
#endif
#ifdef SIXM_UI_OVERLAY
            const bool hadProfile = status.profileKnown();
            const unsigned before = status.generation();
#endif
            if (status.notice(m.text)) {
#ifdef SIXM_LARP_EXTENSION
                if (opt.larpPid) static_cast<larp::LiveAdapter&>(adapter).serverRules = status.rules();
                // A loading and a subsequent spawn notice may arrive in one transport poll.
                if (status.state() != client::Link::connected || status.profile().name != "online") {
                    nativePage.reset();
                    nativePhone.reset();
                }
#endif
#ifdef SIXM_UI_OVERLAY
                if (ui && !opt.uiScript && status.profileKnown() && (!hadProfile || status.generation() != before))
                    ui->enableResources(status.profile().resources);
#endif
                publishStatus();
            }
        }
#endif
#ifdef SIXM_LARP_EXTENSION
        if (opt.requireSpawnTarget && opt.larpPid && m.kind==Kind::notice) {
            auto &live=static_cast<larp::LiveAdapter&>(adapter);
            live.onSpawnOffer(m.text,session.welcome.session,session.welcome.frameId,session.welcome.frameEpoch);
            const auto grant=live.spawnGrant(m.text,session.welcome.entity);
            if (grant>session.welcome.grant) session.welcome.grant=grant;
        }
        if (opt.mirrorModel && m.kind==Kind::notice)
            static_cast<larp::LiveAdapter&>(adapter).onOwnAppearance(m.text);
        if (modelRequest && m.kind==Kind::result && m.request==modelRequest) {
            if (m.status) static_cast<larp::LiveAdapter&>(adapter).modelReportDeclined();
            else static_cast<larp::LiveAdapter&>(adapter).modelReportAccepted();
            modelRequest=0;
        }
        if (opt.vehicles && opt.larpPid && m.kind == Kind::notice && presentationAdmitted) {
            auto &live=static_cast<larp::LiveAdapter&>(adapter);
            live.enableVehicleLooks((session.welcome.caps & vehicleLookCapability) != 0);  // 0.2.43, as negotiated
            live.vehicleNotice(m.text,session.welcome.entity);
        }
        if (opt.vehicleTrace && m.kind == Kind::notice && presentationAdmitted)
            vehicles.apply(m.text, millis());
        if (opt.larpPid && m.kind == Kind::notice && presentationAdmitted)
            static_cast<larp::LiveAdapter&>(adapter).onPeerAppearance(m.text);
        // SixM Online: objectives, checkpoints, notifications and health for the game-side presenter.
        if (opt.larpPid && m.kind == Kind::notice && presentationAdmitted) {
            auto &live = static_cast<larp::LiveAdapter&>(adapter);
            live.enableRobberyWorld((session.welcome.caps & robberyWorldCapability) != 0);  // 0.2.43, as negotiated
            live.onPresentationNotice(m.text);
        }
        if (opt.larpPid && m.kind == Kind::notice) (void)starterWeapons.notice(m.text);  // 0.2.43 player.starter_weapons
        if (opt.larpPid && m.kind == Kind::notice && (session.welcome.caps & arenaCapability) && arena::wire::isNotice(m.text)) {
            if (!arenaLink) arenaLink = std::make_unique<client::ArenaLink>();
            const auto &live = static_cast<larp::LiveAdapter&>(adapter);
            (void)arenaLink->notice(m.text, larp::presentationMicros() / 1000, [&](const arena::V3 &at, float clockwise) -> std::optional<arena::Frame> {
                const auto n = live.gameSpot({at.x, at.y, clockwise, at.z});
                if (!n) return std::nullopt;
                return arena::Frame{{n->x, n->y, n->z}, n->radians * 180.f / std::numbers::pi_v<float>};
            });
            return;
        }
        if (m.kind == Kind::notice && (session.welcome.caps & hoverbikeCapability)) {  // Skyhook rockets and flares
            const auto told = client::hoverNoticeFromEvent(m.text);
            if (const auto *l = std::get_if<hover::Launch>(&told)) adapter.hoverLaunched(*l);
            if (const auto *d = std::get_if<hover::Decoy>(&told)) adapter.hoverFlares(*d);
            if (const auto *x = std::get_if<hover::End>(&told)) adapter.hoverEnded(*x);
            if (const auto *a = std::get_if<hover::Ammo>(&told)) adapter.hoverAmmo(*a);
            if (const auto *r = std::get_if<hover::Refused>(&told)) adapter.hoverRefused(*r);
#ifdef SIXM_WITH_VOICE
            if (const auto *l = std::get_if<hover::Launch>(&told); l && voiceLink) voiceLink->rocket(session, false, 0, l->at.x, l->at.y, l->at.z);
            if (const auto *d = std::get_if<hover::Decoy>(&told); d && voiceLink) voiceLink->flares(session, d->at.x, d->at.y, d->at.z);
            if (const auto *x = std::get_if<hover::End>(&told); x && voiceLink) voiceLink->rocket(session, true, x->entity, x->at.x, x->at.y, x->at.z);
#endif
            if (told.index()) {
                if (!opt.larpPid) std::cout << "{\"event\":\"hover_notice\",\"kind\":" << told.index() << ",\"text\":\"" << jsonEscape(m.text) << "\"}\n";
                return;
            }
        }
        // SixM Online name tags and emotes (online.social): the server's setting arrives right after login.
        if (opt.larpPid && m.kind == Kind::notice) social.notice(m.text, GetTickCount64());
        if (m.kind == Kind::notice && (session.welcome.caps & powersCapability))
            if (const auto g = client::powerGrantFromEvent(m.text)) {
                adapter.setPowerGrant(*g);
                std::cout << "{\"event\":\"power_grant\",\"rev\":" << g->rev << ",\"powers\":" << unsigned(g->powers) << ",\"look\":"
                          << unsigned(g->look) << ",\"flight_mps\":" << g->flightMps << ",\"jump_m\":" << g->jumpM << "}\n";
            }
        if (arenaTrial && m.kind == Kind::notice)
            if (const auto grant = arenaTrial->join(m.text); grant && *grant > session.welcome.grant) session.welcome.grant = *grant;
        if (arenaTrial && m.kind == Kind::result) arenaTrial->result(m.text);
        if (arenaTrial && m.kind == Kind::notice && arenaTrial->notice(m.text, millis())) return;
        // Super strength (shared/power_moves.hpp); a rocket's blast on the street comes the same way, also without powers.
        if (m.kind == Kind::notice && (session.welcome.caps & (powersCapability | hoverbikeCapability))) {
            const auto move = client::moveNoticeFromEvent(m.text);
            if (const auto *s = std::get_if<power::MoveStart>(&move)) adapter.moveBegun(*s);
            if (const auto *i = std::get_if<power::MoveImpact>(&move)) adapter.moveLanded(*i);
            if (const auto *r = std::get_if<power::MoveRefused>(&move)) adapter.moveRefused(*r);
            if (move.index()) {
                if (!opt.larpPid) headlessMoves.heard(move, session.welcome.entity, millis());
                return;
            }
        }
        if (m.kind == Kind::notice && (session.welcome.caps & hexCapability)) {  // shared/hex_power.hpp
            const auto told = client::hexNoticeFromEvent(m.text);
            if (const auto *b = std::get_if<hex::Bolt>(&told)) adapter.hexBolt(*b);
            if (const auto *s = std::get_if<hex::Shown>(&told)) adapter.hexShown(*s);
            if (const auto *e = std::get_if<hex::Ended>(&told)) adapter.hexEnded(*e);
            if (const auto *k = std::get_if<hex::Struck>(&told)) adapter.hexStruck(*k);
            if (const auto *r = std::get_if<hex::Refused>(&told)) adapter.hexRefused(*r);
            if (const auto *o = std::get_if<hex::Own>(&told)) adapter.hexOwn(*o);
            if (told.index()) {
                if (!opt.larpPid) headlessHex.heard(told, session.welcome.entity, millis());
                return;
            }
        }
        if ((opt.larpPid || opt.interactPid) && m.kind == Kind::notice) interact.notice(m.text, GetTickCount64());
        // The F8 menu's policy on this server (player.menu, server/menu_policy.hpp): kept for a menu mailbox bound later.
        if (opt.larpPid && m.kind == Kind::notice && m.text.find("\"player.menu\"") != std::string::npos) {
            larp::MenuPolicy probe{};
            if (client::menuPolicyFromEvent(m.text, probe)) {
                menuPolicyWire = m.text;
                if (menuMailbox) menuMailbox->notice(m.text);
            }
        }
        if (golfLink && m.kind == Kind::notice && presentationAdmitted) golfLink->notice(m.text, GetTickCount64());
        if (poolMailbox && m.kind == Kind::notice && presentationAdmitted) (void)poolMailbox->notice(m.text, GetTickCount64());
        if (furnitureMailbox && m.kind == Kind::notice && presentationAdmitted) (void)furnitureMailbox->notice(m.text);
        if (m.kind == Kind::notice && presentationAdmitted && m.text.find("\"online.builder.") != std::string::npos) {
            // The server sends a house once: it is kept from the first one on, also before the game's records are bound.
            if (!houseMailbox) houseMailbox = std::make_unique<client::HouseMailbox>();
            (void)houseMailbox->notice(m.text);
        }
        // The activation snapshot may precede the login reply. Placement is published only
        // after successful login and checkFrame, so retain the validated snapshot here.
        if (opt.worldPresentation && opt.larpPid && m.kind == Kind::notice)
            static_cast<larp::LiveAdapter&>(adapter).onWorldSettings(m.text);
#endif
#ifdef SIXM_UI_OVERLAY
        if (ui && ui->onText(m))
            return; // the reply to a page call, not to one of this client's commands
#endif
        if (m.kind == Kind::result) {
            awaiting = false;
            if (m.request == 0) {
                presentationAdmitted = m.status == 0;
                if (!presentationAdmitted && !opt.remoteConfig.empty())
                    throw std::runtime_error(client::loginRefusal(m.text));
            }
            std::cout << "{\"event\":\"" << (m.request == 0 ? "login" : "result") << "\",\"request\":" << m.request
                      << ",\"ok\":" << (m.status == 0 ? "true" : "false") << ",\"text\":\"" << jsonEscape(m.text) << "\""
                      // 0.2.43: a refused login says what happened (the launcher's join shows "message").
                      << (m.request == 0 && m.status ? ",\"message\":\"" + jsonEscape(client::loginRefusal(m.text)) + "\"" : std::string())
                      << "}\n";
        } else
            std::cout << "{\"event\":\"notice\",\"text\":\"" << jsonEscape(m.text) << "\"}\n";
    };
    auto send = [&](Kind kind, const std::string &text) {
        auto request = session.sendText(kind, text);
        awaiting = true;
        std::cout << "{\"event\":\"sent\",\"request\":" << request << ",\"text\":\"" << (kind == Kind::login ? "[redacted]" : jsonEscape(text)) << "\"}\n";
        return request;
    };
    const char *leaveReason = "duration";
    Id lastReport{};
    std::exception_ptr failure;
    Id npcSampleAt{}, npcPublishAt{}, carSampleAt{}, carPublishAt{}, spotAt{}, startedAt = millis();
    unsigned spotRound{};
    Id npcAttackAt{}, npcTarget{};
    unsigned npcAttacks{};
    bool npcAdopted{};
    bool claimed{};
    Id claimedAt{};
#ifdef SIXM_LARP_EXTENSION
    std::unique_ptr<NpcChannel> npcChannel;
    std::unique_ptr<CarChannel> carChannel;
#endif
    bool linkTroubled{};  // r3 review fix 5: the HUD's "connection problem" state, for the log lines
    Id linkSilentWas{};
    (void)early.pump(endpoint, io, 3000, tlsLink);  // after the rest of the start
    session.startWaiting(millis());  // the client's own slow start does not count against the server (link_deadline.hpp)
    try {
    early.rethrow();  // a failure while pumping early is the loop's, so the player is told in game
    for (;;) {
        auto now = millis();
        session.receive(now);
#ifdef SIXM_LARP_EXTENSION
        if (opt.larpPid && opt.vehicles) {  // 0.2.43 fix 3: the server's clock, for the radio track's start (LiveVehicles)
            std::optional<std::int64_t> serverMinusTick;
            if (const auto offset = session.serverClockOffsetMs())
                serverMinusTick = std::int64_t(double(now) - *offset) - std::int64_t(GetTickCount64());
            static_cast<larp::LiveAdapter&>(adapter).setVehicleServerClock(serverMinusTick);
        }
#endif
        // r3 review fix 5: nothing heard for a few seconds (a Wi-Fi blip): the HUD says so; the session ends only at 60 s.
        if (const bool troubled = session.linkTroubled(now); troubled != linkTroubled) {
            linkTroubled = troubled;
            std::cout << "{\"event\":\"" << (troubled ? "link_problem" : "link_recovered") << "\",\"silent_ms\":"
                      << (troubled ? session.linkSilentMs(now) : linkSilentWas) << "}\n";
        }
        if (linkTroubled) linkSilentWas = session.linkSilentMs(now);
#ifdef SIXM_LARP_EXTENSION
        if (arenaLink && !session.active()) arenaLink.reset();  // the game puts the player back by itself
        if (arenaLink)
            arenaLink->tick(opt.larpPid, larp::presentationMicros() / 1000, session.welcome.entity, [&](const std::string &line) { session.sendBackgroundCommand(line); });
        if (session.active() && session.gameplay() && (session.welcome.caps & hoverbikeCapability))  // Skyhook rockets, flares
            for (auto &a : adapter.takeHoverAsks()) {
                if (opt.hoverTrial == "street" && a.kind == hover::Ask::fire) {  // headless: at a street car, when there is one ahead
                    a.target = session.npcs ? headlessMoves.carAhead(a.at, a.heading, *session.npcs) : 0;
                    if (!a.target) continue;
                }
                session.sendBackgroundCommand(hover::askCommand(a));
            }
        if (arenaTrial && session.active() && session.gameplay()) {
            arenaTrial->self(session.welcome.entity);
            arenaTrial->tick(now, session.welcome.frameId, session.welcome.frameEpoch, [&](const std::string &line) { session.sendBackgroundCommand(line); });
        }
        if (!opt.larpPid && session.active() && session.gameplay() && (session.welcome.caps & hoverbikeCapability) && !(session.welcome.caps & powersCapability) &&
            session.npcs && session.haveSelf)  // throws what a blast hit and this client runs
            headlessMoves.tick(now - startedAt, now, session.selfPose(), *session.npcs, [&](const std::string &line) { session.sendBackgroundCommand(line); });
        if (session.active() && session.gameplay() && (session.welcome.caps & powersCapability)) {  // super strength
            for (const auto &u : adapter.takeMoves()) session.sendBackgroundCommand(power::moveCommand(u));
            if (session.welcome.caps & hexCapability)
                for (const auto &a : adapter.takeHexAsks()) session.sendBackgroundCommand(hex::askCommand(a));
            if (!opt.larpPid && session.haveSelf && !opt.hexTrial.empty())
                headlessHex.tick(now - startedAt, now, session.selfPose(), session.welcome.entity, session.npcs ? &*session.npcs : nullptr, *selected, [&](const std::string &line) { session.sendBackgroundCommand(line); });
            if (!opt.larpPid) selected->trialHolds(headlessMoves.holding());
            if (!opt.larpPid && session.npcs) selected->trialGoal(headlessMoves.goal(*session.npcs));
            if (!opt.larpPid && session.npcs && session.haveSelf) selected->trialShines(headlessMoves.aim(session.selfPose(), *session.npcs, now));
            if (!opt.larpPid && session.npcs && session.haveSelf)
                headlessMoves.tick(now - startedAt, now, session.selfPose(), *session.npcs, [&](const std::string &line) { session.sendBackgroundCommand(line); });
        }
#endif
        // 0.2.43 shared pedestrians: the server's NPCs into the game (every 4 ms), the owned ones' samples back (10 Hz).
        if (session.active() && session.npcs) {
            if (session.haveSelf) session.npcs->setViewer(session.selfPose());  // 0.2.43 no dead zone: near releases, census
            session.npcs->census(now);
            // Shared world v1: what the server granted (any of the v1 bits) makes the notice and event relay.
            // Crime witnesses (2026-12-18 follow-up) ride the same event channel: with the server's pedestrians the relay is
            // made even without the v1 bits (each event type keeps its own grant).
            if (!npcCombat && (session.pedestrians() ||
                               (session.welcome.caps & (npcCombatCapability | npcHandoverCapability | robberyClerkCapability | crewDispatchCapability))))
                npcCombat = std::make_unique<NpcCombatClient>(session.welcome.caps, session.welcome.entity);
#ifdef SIXM_LARP_EXTENSION
            if (opt.larpPid && !npcChannel) npcChannel = std::make_unique<NpcChannel>(opt.larpPid, opt.remoteConfig, session.spotReports());
            if (npcChannel && now >= npcPublishAt) {
                npcPublishAt = now + 4;
                const Pose self = session.selfPose();
                npcChannel->publish(*session.npcs, session.welcome.session, session.pedestrians(), now, session.police(), session.haveSelf ? &self : nullptr);
                if (npcCombat) npcChannel->publishCombat(*npcCombat, session.welcome.session);
            }
            if (npcCombat && opt.larpPid) npcCombat->setWitness(static_cast<larp::LiveAdapter &>(adapter).witnessReports());
            if (npcChannel && npcCombat) {  // the game's engage / hit / body / adopt / release events -> npc-* commands
                for (const auto &line : npcChannel->takeEvents(*npcCombat, now)) sendNpc(line);
                for (const auto &line : npcCombat->flush(now)) sendNpc(line);
            }
            if (npcChannel && syncDue(npcSampleAt, now, ownerPollMs)) {
                (void)session.sendOwnedSamples(npcChannel->takeSamples(*session.npcs));
            }
            // 0.2.43 fix: the game's spot scout (pavement, lanes, kerbs near the player) to the server, once a second.
            if (npcChannel && session.spotReports() && now >= spotAt) {
                spotAt = now + 1000;
                (void)session.sendSpots(npcChannel->takeSpots());
            }
            // 0.2.43 cars: into the game every 4 ms, owned cars and claims back at 10 Hz.
            if (opt.larpPid && session.traffic() && !carChannel) carChannel = std::make_unique<CarChannel>(opt.larpPid, opt.remoteConfig);
            if (carChannel && now >= carPublishAt) {
                carPublishAt = now + 4;
                carChannel->publish(*session.npcs, session.welcome.session, session.street(), session.selfPose(), now, session.remoteEntering,
                                    presentationAdmitted && session.spotReports() && (session.welcome.caps & prewarmCapability),
                                    static_cast<larp::LiveAdapter&>(adapter).readyForPrewarm());
            }
            if (carChannel && syncDue(carSampleAt, now, ownerPollMs)) {
                std::vector<std::pair<Id, std::uint8_t>> claims;
                std::vector<std::pair<Id, std::string>> looks;
                std::optional<EnteringState> entering;
                std::vector<Id> wrecks;
                (void)session.sendOwnedSamples(carChannel->take(*session.npcs, claims, looks, entering, wrecks), true);
                for (const auto entity : wrecks) (void)session.sendWreck(entity);
                for (const auto &[entity, reason] : claims) (void)session.sendClaim(entity, reason);
                for (const auto &[entity, look] : looks) (void)session.sendCarLook(entity, look);
                if (entering) session.setEntering(*entering, now);
            }
#endif
            if (!opt.larpPid && session.spotReports() && now >= spotAt) {  // headless: a street around itself, once a second
                spotAt = now + 1000;
                const auto self = session.selfPose();
                std::vector<SpotReport> spots;
                for (unsigned i = 0; i < 16; ++i, ++spotRound) {  // pavement on a 30-80 m ring, lanes and kerbs on 60-170 m
                    const float a = float(spotRound) * 2.39996f;  // the golden angle: evenly spread rounds
                    const float r = 30.f + float(spotRound * 7 % 51);
                    spots.push_back({spotSidewalk, self.x + r * std::cos(a), self.y + r * std::sin(a), self.z, 0.f});
                    if (i % 2 == 0) {
                        const float rr = 60.f + float(spotRound * 13 % 111);
                        const float x = self.x + rr * std::cos(a), y = self.y + rr * std::sin(a);
                        spots.push_back({spotRoad, x, y, self.z, float(spotRound * 37 % 360)});
                        spots.push_back({spotKerb, x + 4.f, y, self.z, float(spotRound * 37 % 360)});
                    }
                }
                (void)session.sendSpots(std::move(spots));
            }
            if (!opt.larpPid && syncDue(npcSampleAt, now, 200)) {  // headless: walk the owned pedestrians
                (void)session.sendOwnedSamples(session.npcs->walk(0.2f));
            }
            // Shared world v1 tests (tests/shared-combat.ps1): the headless client fights the nearest server NPC (engage,
            // then a hit every 250 ms: through the server while another game runs it, its own damage once it runs it) and
            // adopts a robbery clerk where it stands.
            if (!opt.larpPid && npcCombat && npcCombat->combat() && opt.npcAttackAfterMs && now - startedAt >= opt.npcAttackAfterMs &&
                now >= npcAttackAt && npcAttacks < 40) {
                npcAttackAt = now + 250;
                const auto &all = session.npcs->all();
                if (!npcTarget || !all.count(npcTarget)) {
                    const auto self = session.selfPose();
                    float bestD = 1e9f;
                    npcTarget = 0;
                    for (const auto &[id, n] : all)
                        if (!n.vehicle && n.kind != entityAdoptedPed && n.state != npcb::dead)
                            if (const float d = std::hypot(n.pose.x - self.x, n.pose.y - self.y); d < bestD) bestD = d, npcTarget = id;
                    if (npcTarget) std::cout << "{\"event\":\"npc_target\",\"entity\":" << npcTarget << ",\"distance\":" << bestD << "}\n";
                }
                if (auto it = all.find(npcTarget); it != all.end() && it->second.state != npcb::dead) {
                    const auto &n = it->second;
                    ++npcAttacks;
                    if (n.owner) {  // its own hit on an NPC it runs: its "engine" applies it (10 a hit: ten hits)
                        if (auto body = fighter.damage(n.entity, n.grant, session.welcome.entity, 10))
                            sendNpc(npcCombat->event(*body, n.pose.x, n.pose.y, n.pose.z, n.pose.heading, now));
                    } else {
                        NpcEventV1 e{};
                        e.entity = n.entity;
                        e.type = NpcEventV1::engage;
                        e.reason = NpcEventV1::reasonShot;
                        sendNpc(npcCombat->event(e, 0, 0, 0, 0, now));
                        e.type = NpcEventV1::hit;
                        e.hits = 1;
                        sendNpc(npcCombat->event(e, 0, 0, 0, 0, now));
                    }
                }
            }
            if (!opt.larpPid && npcCombat)
                for (const auto &line : npcCombat->flush(now)) sendNpc(line);
            if (!opt.larpPid && npcCombat && npcCombat->clerks() && opt.npcAdoptAfterMs && !npcAdopted &&
                now - startedAt >= opt.npcAdoptAfterMs) {
                npcAdopted = true;
                const auto self = session.selfPose();
                NpcEventV1 e{};
                e.type = NpcEventV1::adopt;
                e.other = 0x5EED0C1Eu;            // a test robbery site
                e.model = 0x2D0764B63AE0CB7Eull;  // Streetwear man
                sendNpc(npcCombat->event(e, self.x + 2.f, self.y, self.z, 90.f, now));
            }
            if (!opt.larpPid && session.traffic() && syncDue(carSampleAt, now, 100)) {  // headless: drive the owned cars at 10 Hz
                (void)session.sendOwnedSamples(session.npcs->drive(0.1f), true);
                for (const auto &[entity, look] : session.npcs->readLooks(session.welcome.session)) (void)session.sendCarLook(entity, look);
                if (claimed && now - claimedAt >= 1500 && session.localEntering.flags != enteringSeated) {  // tests: the jack completes
                    session.setEntering({session.localEntering.car, -1, enteringSeated}, now);
                    std::cout << "{\"event\":\"car_seated\",\"entity\":" << session.localEntering.car << "}\n";
                }
                if (claimed && session.localEntering.flags) session.localEnteringMs = now;  // keep it fresh
                if (opt.claimAfterMs && !claimed && now - startedAt >= opt.claimAfterMs) {  // tests: enter the nearest car
                    const auto self = session.selfPose();
                    Id best{};
                    float bestD = 25.f;
                    for (const auto &[id, n] : session.npcs->all())
                        if (n.vehicle && !n.owner)
                            if (const float d = std::hypot(n.pose.x - self.x, n.pose.y - self.y); d < bestD) bestD = d, best = id;
                    if (best && session.sendClaim(best, claimEntered)) {  // the claim comes at the start of the enter
                        claimed = true;
                        claimedAt = now;
                        session.setEntering({best, -1, std::uint8_t(enteringEntering | enteringJacking)}, now);
                        std::cout << "{\"event\":\"car_claim_sent\",\"entity\":" << best << "}\n";
                    }
                }
            }
        }
#ifdef SIXM_CLIENT_CONTENT
        if (streamFetch) {
            streamFetch->tick(now, [&](Id request, const std::string &hash, std::uint32_t offset) { return session.sendFetch(request, hash, offset); });
#ifdef SIXM_WITH_VOICE
            if (soundPlayer) serverSounds.setListener(session.selfPose());  // the player's own pose as the server has it
#endif
            if (streamStage) {
                if (streamFetch->finished() && streamFetch->takeChanged()) streamStage->update(streamFetch->ready());
                streamStage->tick();
            }
        }
        if (contentFetch) {
            contentFetch->tick(now, [&](Id request, const std::string &hash, std::uint32_t offset) { return session.sendFetch(request, hash, offset); });
#ifdef SIXM_UI_OVERLAY
            // The in-game UI shows every page whose files are all verified (each in a UI host of its own).
            if (ui && contentFetch->takeChanged()) {
                std::vector<client::UiServerPage> pages;
                for (const auto &p : contentFetch->pages())
                    pages.push_back({p.id, p.resource, p.digest, p.root,
                                     [&, id = p.id, digest = p.digest](const std::filesystem::path &bad) { return contentFetch->another(id, digest, bad); }});
                ui->setServerPages(pages);
            }
#endif
        }
#endif
        if (session.active() && !joinedShown) {
            joinedShown = true;
#if defined(SIXM_UI_OVERLAY) || defined(SIXM_LARP_EXTENSION)
            if (status.joined(session.welcome.entity, (session.welcome.caps & runtimeReadyCapability) != 0)) publishStatus();
#endif
        }
#ifdef SIXM_WITH_VOICE
        if (voiceLink && voiceLink->tick(now, session)) {
#if defined(SIXM_UI_OVERLAY) || defined(SIXM_LARP_EXTENSION)
            if (status.setVoice(voiceLink->hudJson())) publishStatus();
#endif
        }
#endif
        if (session.active() && gameplay && loginSent) {  // also while loading: the ping keeps the session alive
            if (rtt.expire(now)) {
                std::cout << "{\"event\":\"rtt_lost\",\"lost\":" << rtt.lost() << "}\n";
#ifdef SIXM_UI_OVERLAY
                publishStatus();
#endif
            }
            if (rtt.due(now)) rtt.sent(session.sendBackgroundCommand(pingReport.line(rtt.smoothedMs())), now);
        }
#ifdef SIXM_LARP_EXTENSION
        if (opt.larpPid && session.active() && gameplay && status.state() == client::Link::connected &&
            status.profileKnown() && status.profile().name == "online") {
            const Id uptime = GetTickCount64();
            if (!nativePage && uptime >= nextFrontendBind) {
                auto candidate = std::make_unique<client::NativeSessionPage>();
                if (candidate->bind(opt.larpPid)) nativePage = std::move(candidate);
                nextFrontendBind = uptime + 1000;
            }
            if (nativePage) nativePage->tick(uptime, [&](const char *command) { return session.sendBackgroundCommand(command); });
            if (!nativePhone && uptime >= nextPhoneBind) {
                auto candidate = std::make_unique<client::NativePhone>();
                if (candidate->bind(opt.larpPid,
#ifdef SIXM_PHONE_MARKET
                                    nativeMarket ? &marketFeed :
#endif
                                                 nullptr)) nativePhone = std::move(candidate);
                nextPhoneBind = uptime + 1000;
            }
            if (nativePhone) nativePhone->tick(uptime, [&](const char *command) { return session.sendBackgroundCommand(command); }, phoneWallet);
        } else {
            nativePage.reset();
            nativePhone.reset();
        }
        // F8 menu: relays its vehicle actions while this client holds a live admission (any server profile; a
        // server without SixM Online's freeroam resources refuses them, and the menu shows why).
        if (opt.larpPid && session.active() && gameplay && status.state() == client::Link::connected) {
            const Id uptime = GetTickCount64();
            if (!menuMailbox && uptime >= nextMenuBind) {
                auto candidate = std::make_unique<client::MenuMailbox>();
                if (candidate->bind(opt.larpPid)) {
                    menuMailbox = std::move(candidate);
                    if (!menuPolicyWire.empty()) menuMailbox->notice(menuPolicyWire);  // the policy came before the menu bound
                }
                if (!poolMailbox) {
                    auto pool = std::make_unique<client::PoolMailbox>();
                    if (pool->bind(opt.larpPid)) poolMailbox = std::move(pool);
                }
                if (!furnitureMailbox) {
                    auto furniture = std::make_unique<client::FurnitureMailbox>();
                    if (furniture->bind(opt.larpPid)) furnitureMailbox = std::move(furniture);
                }
                nextMenuBind = uptime + 1000;
            }
            if (poolMailbox) poolMailbox->tick(uptime, [&](const char *command) { return session.sendBackgroundCommand(command); });
            if (furnitureMailbox) furnitureMailbox->tick(uptime, [&](const char *command) { return session.sendBackgroundCommand(command); });
            if (!houseMailbox || uptime >= nextHouseBind) {
                if (!houseMailbox) houseMailbox = std::make_unique<client::HouseMailbox>();
                (void)houseMailbox->bind(opt.larpPid);
                nextHouseBind = uptime + 1000;
            }
            if (houseMailbox) houseMailbox->tick(uptime, [&](const char *command) { return session.sendBackgroundCommand(command); });
            if (menuMailbox) {
                if (!menuMailbox->locate)
                    menuMailbox->locate = [&](const std::string &name, float &x, float &y, float &z) {
                        return static_cast<larp::LiveAdapter&>(adapter).locatePlayer(name, x, y, z);
                    };
                menuMailbox->facts(rtt.samples() ? rtt.smoothedMs() : -1, release, status.server(), status.players(), status.capacity());
                menuMailbox->tick(uptime, [&](const char *command) { return session.sendBackgroundCommand(command); });
#ifdef SIXM_UI_OVERLAY
                if (ui && uptime >= nextMenuPages) {
                    nextMenuPages = uptime + 500;
                    menuMailbox->pages(ui->serverPages());
                }
#endif
                switch (menuMailbox->takeLocal()) {
                case larp::MenuAction::openPage:
#ifdef SIXM_UI_OVERLAY
                    if (ui) ui->openServerPage(menuMailbox->localPage());
#endif
                    break;
                case larp::MenuAction::openChat:
#ifdef SIXM_UI_OVERLAY
                    if (ui) ui->openChat();
#endif
                    break;
                case larp::MenuAction::leaveServer: menuLeave = true; break;
                default: break;
                }
            }
        } else {
            menuMailbox.reset();
            poolMailbox.reset();
            furnitureMailbox.reset();
            // A moment without gameplay (the character is replaced, the world loads) keeps the houses: the server sends each only once.
            if (!session.active()) houseMailbox.reset();
        }
        // 0.2.43 starter weapons: the record lives while this client is admitted on a server that granted them.
        if (opt.larpPid)
            starterWeapons.tick(opt.larpPid, session.active() && gameplay && status.state() == client::Link::connected && presentationAdmitted &&
                                                 (session.welcome.caps & starterWeaponsCapability) != 0, GetTickCount64(), session.active());
        // Minigolf (online.minigolf): bound like the menu mailbox, for a live admission only.
        if (opt.larpPid && session.active() && gameplay && status.state() == client::Link::connected) {
            const Id uptime = GetTickCount64();
            if (!golfLink && uptime >= nextGolfBind) {
                auto candidate = std::make_unique<client::GolfLink>();
                if (candidate->bind(opt.larpPid)) golfLink = std::move(candidate);
                nextGolfBind = uptime + 1000;
            }
            if (golfLink) golfLink->tick(uptime, [&](const char *command) { return session.sendBackgroundCommand(command); });
            // Emotes: the game ended or refused the player's own emote (a key press, a vehicle): stopped for everyone.
            social.reportCancel(uptime, [&](const char *command) { return session.sendBackgroundCommand(command); });
            [[maybe_unused]] const bool pressed = interact.press(uptime, [&](const std::string &command) { return session.sendBackgroundCommand(command); });
#ifdef SIXM_UI_OVERLAY
            if (ui && session.haveSelf) {
                const Pose at = session.selfPose();
                if (pressed) ui->promptPressed(at.x, at.y);
                ui->playerAt(at.x, at.y);
            }
            if (ui && (session.welcome.caps & interactCapability) && interact.keysDue(uptime)) {
                std::vector<std::pair<std::string, std::string>> pages;
                for (const auto &p : ui->serverPages())
                    if (p.key) pages.emplace_back(p.id, sixm::ui::hotkey_name(p.key));
                interact.keys(uptime, pages, [&](const std::string &command) { return session.sendBackgroundCommand(command); });
            }
#endif
        } else {
            golfLink.reset();
        }
        if (opt.interactPid && session.active() && gameplay && status.state() == client::Link::connected) {  // tests only
            const Id uptime = GetTickCount64();
            interact.press(uptime, [&](const std::string &command) { return session.sendBackgroundCommand(command); });
            if (interact.keysDue(uptime))
                interact.keys(uptime, {{"test", "F4"}}, [&](const std::string &command) { return session.sendBackgroundCommand(command); });
            interact.tick(opt.interactPid, uptime, session.welcome.entity);
        }
        if (opt.larpPid) {
            const Id uptime = GetTickCount64();
            if (!social.bound() && uptime >= nextSocialBind) {
                (void)social.bind(opt.larpPid);
                nextSocialBind = uptime + 1000;
            }
            social.tick(uptime);
            interact.tick(opt.larpPid, uptime, session.welcome.entity);
            if (!keyLinkBound && uptime >= nextKeyBind) {
                keyLinkBound = keyLink.bind(opt.larpPid);
                nextKeyBind = uptime + 1000;
            }
            std::uint32_t pttKey = 0;
#ifdef SIXM_WITH_VOICE
            if (voiceLink) pttKey = voiceLink->settings().pttKey;
#endif
#ifdef SIXM_UI_OVERLAY
            if (ui) ui->setGameMenuOpen(keyLink.menuOpen(uptime));
            keyLink.setPageKeys(ui ? ui->pageKeys() : 0);  // the F8 menu's Controls lists only the page keys that work here
#endif
#ifdef SIXM_WITH_VOICE
            if (voiceLink) voiceLink->setTyping(keyLink.typing(uptime)
#ifdef SIXM_UI_OVERLAY
                                                || (ui && ui->typing())
#endif
            );
#endif
            (void)keyLink.tick(uptime, pttKey, [&](const keys::Bindings &b, std::string &why) {
#ifdef SIXM_UI_OVERLAY
                if (ui) {
                    const auto was = keyLink.keys();
                    if (!ui->setHotkey("chat", b.chat, why)) return false;
                    if (!ui->setHotkey("players", b.players, why)) {
                        std::string ignored;
                        (void)ui->setHotkey("chat", was.chat, ignored);
                        return false;
                    }
                }
#else
                (void)b; (void)why;
#endif
                return true;
            });
            auto &live = static_cast<larp::LiveAdapter&>(adapter);
            live.enableHud(opt.nativeHud);
            if (opt.nativeHud && live.hudActive()) {
                live.setHud(hudLink.make(status, rtt, uptime, keyLink.keys(), session.linkTroubled(millis())));
                live.presentationTick();  // before admission too: the session card shows the way in
                if (!nativeHudAnnounced) {  // the CEF HUD hides its own panel and card
                    nativeHudAnnounced = true;
#ifdef SIXM_UI_OVERLAY
                    if (status.setNative(Presentation::nativeFlags(presentationWanted | PresentationRecord::gameHud))) publishStatus();
#endif
                }
            }
        }
        if (opt.larpPid && static_cast<larp::LiveAdapter&>(adapter).hostExited()) {
            leaveReason = "host_exit";
            break;
        }
        if (opt.larpPid && session.active() && presentationAdmitted)
            static_cast<larp::LiveAdapter&>(adapter).checkFrame(session.welcome.frameId,session.welcome.frameEpoch);
        if (opt.larpPid && session.active() && presentationAdmitted && gameplay) {
            // SixM Online native-first presentation: the game draws text and sets its own GPS waypoint
            // on Larp; it keeps its health bar at the server's health on the first-party online profile.
            auto &live = static_cast<larp::LiveAdapter&>(adapter);
            std::uint32_t wanted = PresentationRecord::gameText | PresentationRecord::gameWaypoint;
            if (opt.nativeHud) wanted |= PresentationRecord::gameHud;  // drawn by the game: the CEF HUD hides its own
#ifdef SIXM_UI_OVERLAY
            if (status.profileKnown() && status.profile().name == "online") {
                wanted |= PresentationRecord::gameBlips;
                wanted |= PresentationRecord::gameMinimap;  // always shown in gameplay, as in GTA Online (0.2.40)
                if (status.state() == client::Link::connected) wanted |= PresentationRecord::gameHealth;
            }
#endif
            if (wanted != presentationWanted) {
                presentationWanted = wanted;
                const auto granted = live.setPresentation(session.welcome.session, wanted);
#ifdef SIXM_UI_OVERLAY
                if (status.setNative(Presentation::nativeFlags(granted))) publishStatus();
#else
                (void)granted;
#endif
            }
            live.presentationTick();
        }
#endif
        if (interrupted) {
            leaveReason = "signal";
            break;
        }
#ifdef SIXM_UI_OVERLAY
        if (ui && ui->leaveRequested()) {  // SixM Online menu: Leave Online
            leaveReason = "player_left";
            break;
        }
#endif
#ifdef SIXM_LARP_EXTENSION
        if (nativePage && nativePage->leaveRequested()) {  // native pause menu: Online > Leave Online
            leaveReason = "player_left";
            break;
        }
        if (menuLeave) {  // F8 menu > Online > Leave Server
            leaveReason = "player_left";
            break;
        }
#endif
        if (session.active() && !tlsShown) {
            tlsShown = true; // A011: how this connection is protected
            std::cout << "{\"event\":\"tls\",\"secure\":" << (io.secure() ? "true" : "false")
                      << ",\"verified\":" << (io.verified() ? "true" : "false") << ",\"peer_pin\":\"" << jsonEscape(io.peerPin()) << "\"}\n";
        }
        if (session.active()) {
            auto joined = session.joined;
            if (opt.reloadMs && !lost && now - joined >= opt.reloadMs) {
                adapter.loseWorld();
                lost = true;
                std::cout << "{\"event\":\"world_lost\",\"bindings\":" << adapter.bindings().size()
                          << "}\n";
            } else if (lost && !reloaded && now - joined >= opt.reloadMs + 150) {
                adapter.loadWorld();
                reloaded = true;
                std::cout << "{\"event\":\"world_ready\",\"world\":" << adapter.world() << "}\n";
            }
#ifdef SIXM_LARP_EXTENSION
            if (opt.larpPid) static_cast<larp::LiveAdapter&>(adapter).refreshCash();
#endif
            if ((gameplay || opt.interactive) && !awaiting) {
#ifdef SIXM_LARP_EXTENSION
                std::string sourceReport;
#endif
                if (!opt.login.empty() && !loginSent) {
                    loginSent = true;
                    send(Kind::login, opt.login);
                } else if (std::string report; session.vehicles && !(report = session.vehicles->conditionReport(millis())).empty()) {
                    send(Kind::command, report);  // C013: the driven vehicle's runtime readback
                } else if (nextCommand < opt.commands.size() && millis() >= commandPause) {
                    const auto &next = opt.commands[nextCommand++];
                    if (next.starts_with("pause "))
                        commandPause = millis() + number(next.c_str() + 6, 0, 600000);
                    else
                        send(Kind::command, next);
#ifdef SIXM_LARP_EXTENSION
                } else if (opt.larpPid && presentationAdmitted && (session.welcome.caps & prewarmCapability) &&
                           !(sourceReport=static_cast<larp::LiveAdapter&>(adapter).prewarmReport(
                               carChannel && carChannel->parking.covered(session.welcome.session, GetTickCount64()))).empty()) {
                    if (carChannel) carChannel->parking.sent = true;
                    send(Kind::command,sourceReport);  // 0.2.43: the game just put the player somewhere new ("prewarm")
                } else if (opt.larpPid && presentationAdmitted &&
                           !(sourceReport=static_cast<larp::LiveAdapter&>(adapter).combatReport()).empty()) {
                    send(Kind::command,sourceReport);  // SixM Online combat: hits on other players, the game's wanted level
                } else if (opt.larpPid && presentationAdmitted && session.weapons() &&
                           !(sourceReport=static_cast<larp::LiveAdapter&>(adapter).weaponAimReport()).empty()) {
                    send(Kind::command,sourceReport);  // 0.2.43 weapon sync: the player aimed at ("weapon-aim")
                } else if (opt.larpPid && presentationAdmitted &&
                           !(sourceReport=static_cast<larp::LiveAdapter&>(adapter).walletReport()).empty()) {
                    send(Kind::command,sourceReport);  // [economy] game_wallet: the game's wallet and BuckMe for resources
                } else if (opt.larpPid && presentationAdmitted &&
                           !(sourceReport=static_cast<larp::LiveAdapter&>(adapter).robberyReport()).empty()) {
                    send(Kind::command,sourceReport);  // 0.2.43 shared robberies: the game's robbery site ("rob-site")
                } else if (opt.larpPid && presentationAdmitted && (session.welcome.caps & robberyWorldCapability) &&
                           !(sourceReport=static_cast<larp::LiveAdapter&>(adapter).robberyWorldReport()).empty()) {
                    send(Kind::command,sourceReport);  // 0.2.43: a robbery fixture this game changed ("robbery-fixture")
                } else if (opt.larpPid && presentationAdmitted && (session.welcome.caps & relocationCapability) &&
                           !(sourceReport=static_cast<larp::LiveAdapter&>(adapter).relocationReport()).empty()) {
                    send(Kind::command,sourceReport);  // 0.2.41.3: the game moved the player at once (a teleport, a door)
                } else if (opt.vehicles && opt.larpPid && presentationAdmitted &&
                           !(sourceReport=static_cast<larp::LiveAdapter&>(adapter).vehicleSeatReport()).empty()) {
                    send(Kind::command,sourceReport);
                } else if (opt.vehicles && opt.larpPid && presentationAdmitted && (session.welcome.caps & vehicleLookCapability) &&
                           !(sourceReport=static_cast<larp::LiveAdapter&>(adapter).vehicleLookReport()).empty()) {
                    send(Kind::command,sourceReport);  // 0.2.43: what the game reads on its copy of a car (first look, driver's change)
                } else if (opt.mirrorModel && presentationAdmitted &&
                           !(sourceReport=static_cast<larp::LiveAdapter&>(adapter).sourceModelCommand(session.welcome.caps & runtimeReadyCapability)).empty()) {
                    modelRequest=send(Kind::command,sourceReport);
                } else if (opt.larpPid && presentationAdmitted && (presentationWanted & PresentationRecord::gameHealth) &&
                           !(sourceReport=static_cast<larp::LiveAdapter&>(adapter).healthReport()).empty()) {
                    send(Kind::command,sourceReport);  // SixM Online: the game's health dropped
#endif
                } else if (opt.interactive) {
                    std::string line;
                    bool closed{};
                    {
                        std::lock_guard lock(inputMutex);
                        if (!inputLines.empty()) {
                            line = inputLines.front();
                            inputLines.pop_front();
                        }
                        closed = inputClosed && inputLines.empty();
                    }
                    if (line == "quit" || (line.empty() && closed))
                        quit = true;
                    else if (!line.empty() && gameplay)
                        send(Kind::command, line);
                    else if (!line.empty())
                        std::cout << "{\"event\":\"result\",\"request\":0,\"ok\":false,\"text\":\"no gameplay on this connection (use --login)\"}\n";
                }
            }
            if (quit) {
                leaveReason = "quit";
                break;
            }
            session.update(now);
            if (now - lastReport >= 100) {
                if (auto local = adapter.observeLocal())
                    std::cout << "{\"event\":\"local_pose\",\"sample_ms\":" << local->timestampMs
                              << ",\"world\":" << local->world << ",\"x\":" << local->pose.x
                              << ",\"y\":" << local->pose.y << ",\"heading\":" << local->pose.heading
                              << "}\n";
                for (auto &[id, r] : session.replicas->visible())
                    if (id != session.welcome.entity && r.handle) {
                        auto p = adapter.bindings().at(r.handle);
                        std::cout << "{\"event\":\"remote\",\"entity\":" << id << ",\"generation\":" << r.generation << ",\"x\":" << p.x << ",\"y\":" << p.y
                                  << ",\"player_name\":\"" << jsonEscape(r.playerName) << "\",\"z\":" << p.z << ",\"frame\":" << session.welcome.frameId
                                  << ",\"heading\":" << p.heading;
                        if (opt.arenaTrial)
                            std::cout << ",\"player\":\"" << r.player << "\",\"weapon\":" << r.weapon.weapon << ",\"weapon_flags\":" << unsigned(r.weapon.flags)
                                      << ",\"shots\":" << unsigned(r.weapon.shots) << ",\"posture\":" << unsigned(r.state.posture) << ",\"jump\":" << r.lastJumpTick;
                        std::cout << "}\n";
                    }
                if (session.vehicles)
                    for (auto &[id, v] : session.vehicles->visible()) {
                        const auto &s = v.shown;
                        std::cout << "{\"event\":\"vehicle\",\"entity\":" << id << ",\"spawn\":\"" << v.spawn << "\",\"model_key\":" << v.modelKey
                                  << ",\"controlled\":" << (v.controlling ? "true" : "false") << ",\"bound\":" << (v.handle ? "true" : "false")
                                  << ",\"flight_mps\":" << unsigned(v.flightSpeed)
                                  << ",\"x\":" << s.pose.x << ",\"y\":" << s.pose.y << ",\"z\":" << s.pose.z << ",\"heading\":" << s.pose.heading
                                  << ",\"pitch\":" << s.motion.pitch << ",\"roll\":" << s.motion.roll
                                  << ",\"speed\":" << std::hypot(s.motion.vx, s.motion.vy, s.motion.vz) << ",\"samples\":" << v.samples.size() << ",\"latest_tick\":" << v.samples.back().tick
                                  << ",\"render_tick\":" << session.vehicles->renderedAt() << "}\n";
                    }
#ifdef SIXM_LARP_EXTENSION
                if (opt.vehicleTrace)
                    for (auto &[id, v] : vehicles.visible()) {
                        const auto p = v.at(now);
                        std::cout << "{\"event\":\"vehicle_sample\",\"vehicle_id\":\"" << jsonEscape(id)
                                  << "\",\"generation\":\"" << v.generation << "\",\"x\":" << p.x << ",\"y\":" << p.y
                                  << ",\"z\":" << p.z << ",\"heading\":" << p.heading << "}\n";
                    }
#endif
                lastReport = now;
            }
            if (!opt.interactive && !opt.uiGamePid && now - joined >= opt.duration &&
                !(gameplay && (awaiting || nextCommand < opt.commands.size())))
                break;
        }
#ifdef SIXM_UI_OVERLAY
        if (ui && !ui->pump()) { // the game and its window are gone: the player has left the game
            leaveReason = "game exited";
            break;
        }
#ifdef SIXM_LARP_EXTENSION
        if (ui && opt.larpPid && presentationAdmitted)  // a page that cannot be shown: the game says so in its own note
            for (const auto &line : ui->takeTold())
                static_cast<larp::LiveAdapter&>(adapter).onPresentationNotice(
                    "{\"t\":\"event\",\"name\":\"online.notify\",\"script\":false,\"data\":{\"text\":\"" + jsonEscape(line) + "\"}}");
#endif
#endif
        io.flush();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    } catch (const std::exception &e) {
        failure = std::current_exception();
        session.farewell();  // the player goes now, not after the card below
#ifdef SIXM_LARP_EXTENSION
        nativePage.reset();
        nativePhone.reset();
        menuMailbox.reset();
        golfLink.reset();
        poolMailbox.reset();
        furnitureMailbox.reset();
        houseMailbox.reset();
        arenaLink.reset();
#endif
#if defined(SIXM_UI_OVERLAY) || defined(SIXM_LARP_EXTENSION)
        // C016: say in game what happened, with the real reason, before the UI and this process close.
        const std::string what = e.what();
        // A refused login has already set its own failure message: keep it.
        bool wasIn = false;
#ifdef SIXM_LARP_EXTENSION
        wasIn = hudLink.wasConnected();
#endif
        (void)status.end(true, client::failureText(what, wasIn));
        bool show = false;
#ifdef SIXM_UI_OVERLAY
        if (ui && status.state() == client::Link::failed) {
            publishStatus();
            show = true;
        }
#endif
#ifdef SIXM_LARP_EXTENSION
        larp::LiveAdapter *nativeHud = opt.larpPid && opt.nativeHud ? &static_cast<larp::LiveAdapter&>(adapter) : nullptr;
        if (nativeHud && nativeHud->hudActive() && status.state() == client::Link::failed) {
            nativeHud->setHud(hudLink.make(status, rtt, GetTickCount64(), keyLink.keys()));
            show = true;
        } else {
            nativeHud = nullptr;
        }
#endif
        const Id until = millis() + 5000;
        while (show && millis() < until) {
#ifdef SIXM_UI_OVERLAY
            if (ui && !ui->pump()) break;
#endif
#ifdef SIXM_LARP_EXTENSION
            if (nativeHud) nativeHud->presentationTick();  // the card stays up while this waits
#endif
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
#ifdef SIXM_UI_OVERLAY
        if (ui && status.state() == client::Link::failed) ui->stop(false);
#endif
#else
        (void)e;
#endif
    }
#ifdef SIXM_WITH_VOICE
    if (voiceLink) voiceLink->report(millis());
#if defined(SIXM_WITH_VOICE) && defined(SIXM_CLIENT_CONTENT)
    if (soundPlayer) {
        const auto st = serverSounds.stats();
        std::cout << "{\"event\":\"sound_stats\",\"started\":" << st.started << ",\"finished\":" << st.finished << ",\"stopped\":" << st.stopped
                  << ",\"refused\":" << st.refused << ",\"decode_errors\":" << st.decodeErrors << ",\"playing\":" << st.playing
                  << ",\"last_gain\":" << st.lastGain << ",\"last_pan\":" << st.lastPan << "}\n";
        serverSounds.stopAll();
    }
#endif
#endif
    if (failure) std::rethrow_exception(failure);
#ifdef SIXM_LARP_EXTENSION
    nativePage.reset();
    nativePhone.reset();
    menuMailbox.reset();
    golfLink.reset();
    poolMailbox.reset();
    furnitureMailbox.reset();
    houseMailbox.reset();
    arenaLink.reset();
#endif
#ifdef SIXM_UI_OVERLAY
    if (ui && !opt.uiScript && std::string_view(leaveReason) != "game exited" && std::string_view(leaveReason) != "host_exit" &&
        status.end(false, "You left the server.")) {
        publishStatus();
        const Id until = millis() + 1500;
        while (millis() < until && ui->pump()) std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
#endif
    std::cout << "{\"event\":\"leaving\",\"reason\":\"" << leaveReason << "\"}\n";
#ifdef SIXM_LARP_EXTENSION
    if (opt.larpPid) {
        auto &live = static_cast<larp::LiveAdapter&>(adapter);
        live.clearPresentation();  // the waypoint and text go
        social.clear(GetTickCount64());  // no emote outlives the session
        interact.clear(GetTickCount64());  // no prompt either
        // The session card says the player left (it fades when this client's record goes stale, 5 s).
        const std::string_view reason(leaveReason);
        if (opt.nativeHud && live.hudActive() && reason != "game exited" && reason != "host_exit") {
            (void)status.end(false, "You left the server.");
            live.setHud(hudLink.make(status, rtt, GetTickCount64(), keyLink.keys()));
        }
    }
#endif
#ifdef SIXM_LARP_EXTENSION
    npcChannel.reset();
#endif
    if (session.welcome.session)
        session.leave();
    else
        link.reset(); // No grant yet: close the transport without sending an invalid Bye.
    // After the goodbye: whoever reads this output may have stopped (the join script when the game has closed), and a full
    // pipe holds the process. Until 0.2.48 it stood here until it was killed, and the player stood in the world for 5 s more.
    if (session.npcs) {
        session.npcs->summary();
        std::cout << "{\"event\":\"npc_stats\",\"known\":" << session.npcs->all().size() << ",\"own_changes\":"
                  << session.npcs->ownChanges << ",\"samples_sent\":" << session.npcs->samplesSent << ",\"spots_sent\":" << session.spotsSent << "}\n";
    }
    session.vehicles.reset();
    session.replicas.reset();
    adapter.stop();
#ifdef SIXM_UI_OVERLAY
    if (ui) {
        const std::string_view reason(leaveReason);
        ui->stop(reason == "game exited" || reason == "host_exit");
        uiFailures += ui->failures();
    }
#endif
    std::cout << "{\"event\":\"stopped\",\"bindings\":" << adapter.bindings().size() << ",\"caps\":" << session.welcome.caps
              << ",\"pose_batches\":" << session.batchesReceived << ",\"states_presented\":" << adapter.statesPresented
              << ",\"state_rebases\":" << adapter.stateRebases << "}\n";
}
} // namespace
int main(int argc, char **argv) try {
#ifdef SIXM_LARP_EXTENSION
    if ((argc == 3 || argc == 4) && std::string_view(argv[1]) == "--larp-presentation-status")
        return larp::presentationStatus(argv[2], argc == 4 ? argv[3] : "");
    if (argc == 3 && std::string_view(argv[1]) == "--larp-check")
        return larp::check(argv[2]);
    if (argc == 3 && std::string_view(argv[1]) == "--larp-status")
        return larp::status(argv[2]);
#endif
#if defined(_WIN32) && defined(SIXM_CLIENT_CONTENT)
    if (argc > 1 && std::string_view(argv[1]) == "--own-models") return client::prepareOwnModels();  // before the game starts
#endif
    Options opt;
    for (int i = 1; i < argc; i += 2) {
        if (i + 1 == argc)
            throw std::runtime_error("missing value");
        std::string key = argv[i];
        if (key == "--port")
            opt.port = number(argv[i + 1], 1, 65535);
        else if (key == "--vehicles") opt.vehicles = number(argv[i+1],0,1) != 0;  // C013
        else if (key == "--host-profile") {  // A014
            if (!compat::validToken(argv[i + 1])) throw std::runtime_error("--host-profile: 1..64 of a-z 0-9 . _ / -");
            opt.hostProfile = argv[i + 1];
        }
        else if (key == "--vehicle-drive") opt.vehicleDrive = static_cast<float>(number(argv[i+1],0,400));  // 0.2.41.6: jets
        else if (key == "--hover-trial") opt.hoverTrial = argv[i + 1];  // headless: "fire", "flares" (tests/hoverbike-e2e.ps1) or "street" (tests/powers-e2e.py rockets)
        else if (key == "--vehicle-jump") opt.vehicleJump = static_cast<float>(number(argv[i+1],0,100000));
        else if (key == "--duration-ms")
            opt.duration = number(argv[i + 1], 0, 3600000);
        else if (key == "--repeat")
            opt.repeat = number(argv[i + 1], 1, 1000);
        else if (key == "--reload-ms")
            opt.reloadMs = number(argv[i + 1], 1, 3600000);
#ifdef SIXM_LARP_EXTENSION
        else if (key == "--vehicle-trace") opt.vehicleTrace = number(argv[i+1],0,1) != 0;
        else if (key == "--robbery-world") opt.robberyWorld = number(argv[i+1],0,1) != 0;  // 0.2.43 tests
        else if (key == "--vehicle-looks") opt.vehicleLooks = number(argv[i+1],0,1) != 0;  // tests/vehicle-looks.ps1
        else if (key == "--smooth-sync") opt.smoothSync = number(argv[i+1],0,1) != 0, opt.smoothSyncSet = true;  // tests/smooth-sync.ps1
        else if (key == "--player-states") opt.playerStates = number(argv[i+1],0,1) != 0;  // tests/player-states.ps1
        else if (key == "--state-trial") opt.stateTrial = argv[i+1];                        // tests/player-states.ps1
        else if (key == "--move-trial") opt.moveTrial = argv[i+1];                          // tests/powers-e2e.py
        else if (key == "--arena-trial") opt.arenaTrial = number(argv[i+1],0,1) != 0;       // tests/arena-e2e.py
        else if (key == "--arena-bot") opt.arenaBot = argv[i+1];                            // <game | quick | tour | follow | wait>
        else if (key == "--arena-bot-model") opt.arenaBotModel = argv[i+1];                 // one of reportable_base_models
        else if (key == "--hex-trial") opt.hexTrial = argv[i+1];                            // tests/powers-e2e.py
        else if (key == "--no-hex") opt.noHex = std::string(argv[i+1]) == "1";              // tests/powers-e2e.py
        else if (key == "--power-trial") opt.powerTrial = argv[i+1];                        // tests/powers-e2e.ps1
        else if (key == "--population") opt.population = number(argv[i+1],0,1) != 0;  // tests/shared-world.ps1 population
        else if (key == "--npc-drivers") opt.npcDrivers = number(argv[i+1],0,1) != 0;  // tests/npc-drivers.ps1
        else if (key == "--traffic") opt.traffic = number(argv[i+1],0,1) != 0;        // tests/shared-traffic.ps1
        else if (key == "--spots") opt.spots = number(argv[i+1],0,1) != 0;            // tests/shared-spots.ps1
        else if (key == "--interact-pid") opt.interactPid = static_cast<DWORD>(number(argv[i+1],1,0xFFFFFFFFll));  // tests/interact-e2e.ps1
        else if (key == "--starter-weapons") opt.starterWeapons = number(argv[i+1],0,1) != 0;  // tests/starter-weapons.ps1
        else if (key == "--claim-after-ms") opt.claimAfterMs = number(argv[i+1],0,600000);
        else if (key == "--npc-combat") opt.npcCombat = number(argv[i+1],0,1) != 0;              // tests/shared-combat.ps1
        else if (key == "--npc-attack-after-ms") opt.npcAttackAfterMs = number(argv[i+1],0,600000);
        else if (key == "--npc-adopt-after-ms") opt.npcAdoptAfterMs = number(argv[i+1],0,600000);
        else if (key == "--require-spawn-target") opt.requireSpawnTarget = number(argv[i+1],0,1) != 0;
        else if (key == "--require-runtime-ready") opt.requireRuntimeReady = number(argv[i+1],0,1) != 0;
        else if (key == "--world-presentation") opt.worldPresentation = number(argv[i+1],0,1) != 0;
        else if (key == "--tag-distance") opt.tagRange = number(argv[i+1],0,100);
        else if (key == "--tag-ids") opt.tagIds = number(argv[i+1],0,1) != 0;
        else if (key == "--larp-require-appearance") opt.requireAppearance = number(argv[i+1],0,1) != 0;
        else if (key == "--larp-mirror-model") opt.mirrorModel = number(argv[i+1],0,1) != 0;
        else if (key == "--larp-remote-config") opt.remoteConfig = argv[i+1];
        else if (key == "--larp-provider-sha256") opt.providerPin = argv[i+1];
        else if (key == "--larp-pid")
            opt.larpPid = number(argv[i + 1], 1, 0xffffffffu);
#endif
        else if (key == "--shared-world") opt.spatial = number(argv[i+1], 0, 1) != 0;
        else if (key == "--host")
            opt.transport.address = argv[i + 1];
        else if (key == "--transport")
            opt.transport.backend = argv[i + 1];
        else if (key == "--pin")
            opt.transport.pin = argv[i + 1];
        else if (key == "--token-file")
            opt.transport.tokenFile = argv[i + 1];
        else if (key == "--query")
            opt.query = number(argv[i + 1], 0, 1) != 0;
        else if (key == "--timeout-ms")
            opt.timeoutMs = number(argv[i + 1], 100, 30000);
        else if (key == "--phone-launcher")
            opt.phoneLauncher = number(argv[i + 1], 1, 2147483647);
        else if (key == "--login-stdin")
            opt.loginStdin = number(argv[i + 1], 0, 1) != 0;
        else if (key == "--login") {
            opt.login = argv[i + 1];
            if (opt.login.starts_with("sixm:"))
                throw std::runtime_error("join tokens are passed with --login-file, never on the command line");
        } else if (key == "--login-file")
            opt.loginFile = argv[i + 1];
        else if (key == "--tls")
            opt.transport.tls = number(argv[i + 1], 0, 1) != 0;
        else if (key == "--tls-pin") {
            opt.transport.tlsPin = argv[i + 1];
            opt.transport.tls = true;
        } else if (key == "--tls-ca") {
            opt.transport.tlsCa = argv[i + 1];
            opt.transport.tls = true;
        }
        else if (key == "--commands") {
            std::string all = argv[i + 1];
            size_t p = 0;
            while (p <= all.size()) {
                auto e = all.find(';', p);
                auto c = all.substr(p, e == std::string::npos ? std::string::npos : e - p);
                while (!c.empty() && c.front() == ' ')
                    c.erase(c.begin());
                if (!c.empty())
                    opt.commands.push_back(c);
                if (e == std::string::npos)
                    break;
                p = e + 1;
            }
        } else if (key == "--commands-file") {
            std::ifstream in(argv[i + 1], std::ios::binary);
            if (!in)
                throw std::runtime_error("cannot read commands file");
            for (std::string line; std::getline(in, line);) {
                if (line.starts_with("\xEF\xBB\xBF"))
                    line.erase(0, 3);
                while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
                    line.pop_back();
                if (!line.empty() && line.front() != '#')
                    opt.commands.push_back(line);
            }
        } else if (key == "--interactive")
            opt.interactive = number(argv[i + 1], 0, 1) != 0;
        else if (key == "--voice") {  // proximity voice (docs/VOICE.md)
            opt.voiceSet = true;
            opt.voice = number(argv[i + 1], 0, 1) != 0;
        } else if (key == "--voice-backend") {
            opt.voiceBackend = argv[i + 1];
            if (opt.voiceBackend != "wasapi" && opt.voiceBackend != "mock") throw std::runtime_error("--voice-backend: wasapi or mock");
        } else if (key == "--voice-mode") {
            opt.voiceMode = argv[i + 1];
            if (opt.voiceMode != "off" && opt.voiceMode != "open" && opt.voiceMode != "ptt") throw std::runtime_error("--voice-mode: off, open or ptt");
        } else if (key == "--voice-settings")
            opt.voiceSettings = argv[i + 1];
        else if (key == "--native-hud")
            opt.nativeHud = number(argv[i + 1], 0, 1) != 0;
        else if (key == "--keys-file")
            opt.keysFile = argv[i + 1];
        else if (key == "--discord-presence")  // 0: never show SixM in Discord (the player's file can also turn it off)
            opt.noPresence = number(argv[i + 1], 0, 1) == 0;
        else if (key == "--discord-app") {  // SixM's Discord application id (overrides the build's SIXM_DISCORD_APP_ID)
            opt.discordApp = argv[i + 1];
            if (!opt.discordApp.empty() && !client::presence::validAppId(opt.discordApp))
                throw std::runtime_error("--discord-app: a Discord application id is 17-20 digits");
        } else if (key == "--presence-file")  // the player's on/off file (default %LOCALAPPDATA%\SixM\presence.cfg)
            opt.presenceFile = argv[i + 1];
        else if (key == "--content-cache")  // download and verify the pages the server sends
            opt.contentCache = argv[i + 1];
        else if (key == "--stream-approval") opt.streamApproval = argv[i + 1];
        else if (key == "--stream-consent") {  // server-sent game content the player agreed to: none, required or all
            opt.streamConsent = argv[i + 1];
            if (opt.streamConsent != "none" && opt.streamConsent != "required" && opt.streamConsent != "all")
                throw std::runtime_error("--stream-consent: none, required or all");
        } else if (key == "--stream-sounds")  // 0: the server's sounds are not downloaded (unless required) and never play
            opt.streamSounds = number(argv[i + 1], 0, 1) != 0;
        else if (key == "--stream-sound-volume")  // 0..100: how loud the server's sounds play
            opt.streamSoundVolume = number(argv[i + 1], 0, 100);
        else if (key == "--stream-stage")  // the session folder the game module reads (tests; default from the game pid)
            opt.streamStage = argv[i + 1];
        else if (key == "--stream-compiler")  // sixm-compile (default: beside sixm-client)
            opt.streamCompiler = argv[i + 1];
        else if (key == "--stream-game")  // the game folder server models take their donors from (read only)
            opt.streamGame = argv[i + 1];
        else if (key == "--voice-tone")  // mock backend: the microphone's tone in Hz
            opt.voiceTone = number(argv[i + 1], 0, 20000);
        else if (key == "--voice-radio")  // mock backend: the radio key is held all the time (1)
            opt.voiceRadio = number(argv[i + 1], 0, 1) != 0;
        else if (key == "--voice-channels")  // 0: a client from before voice channels (tests)
            opt.voiceChannels = number(argv[i + 1], 0, 1) != 0;
        else if (key == "--voice-listen")  // mock backend: a tone the speakers measure (repeatable)
            opt.voiceListen.push_back(number(argv[i + 1], 1, 20000));
        else if (key == "--ui-overlay") // C010: game process id
            opt.uiGamePid = number(argv[i + 1], 1, 0xffffffffu);
        else if (key == "--ui-host")
            opt.uiHost = argv[i + 1];
        else if (key == "--ui-script")
            opt.uiScript = number(argv[i + 1], 0, 1) != 0;
        else if (key == "--ui-evidence")
            opt.uiEvidence = argv[i + 1];
        else if (key == "--ui-idle-ms")
            opt.uiIdleMs = number(argv[i + 1], 0, 86400000);
        else if (key == "--chat-log")  // the lobby chat's log folder, or "off"
            opt.chatLog = argv[i + 1];
        else if (key == "--ui-keep-profiles")
            opt.uiKeep = number(argv[i + 1], 0, 1) != 0;
        else if (key == "--adapter") {
            std::string name = argv[i + 1];
            if (name != "marker" && name != "limited" && name != "walking-marker" && name != "gait-marker" && name != "standing-marker")
                throw std::runtime_error("unknown adapter");
            opt.limited = name == "limited";
            opt.walking = name == "walking-marker";
            opt.gaitTrial = name == "gait-marker";
            opt.standing = name == "standing-marker";
        } else
            throw std::runtime_error("unknown client option");
    }
    if (opt.loginStdin && (opt.query || !opt.login.empty() || !opt.loginFile.empty()))
        throw std::runtime_error("choose one gameplay login input and a joining client");
    if ((opt.loginStdin || (opt.larpPid && !opt.login.empty())) && opt.transport.backend == "tcp" && opt.transport.tlsPin.empty() && opt.transport.tlsCa.empty() &&
        opt.transport.address != "127.0.0.1" && opt.transport.address != "::1")
        throw std::runtime_error("runtime login requires loopback TCP or authenticated MSix");
    const bool local = opt.transport.address == "127.0.0.1" || opt.transport.address == "::1" || opt.transport.address == "localhost";
    const bool privateLogin = opt.transport.backend == "tcp" && opt.transport.tls && !opt.transport.tlsPin.empty() &&
                              (opt.loginStdin || !opt.loginFile.empty());
    if (!opt.remoteConfig.empty() && (!opt.larpPid || !opt.spatial || (!local && !privateLogin)))
        throw std::runtime_error("Remote presentation requires shared-world Larp and loopback or key-pinned TLS with redirected or file-based account login");
#ifndef SIXM_UI_OVERLAY
    if (opt.uiGamePid) throw std::runtime_error("This client build does not include CEF overlay support");
#endif
#ifdef SIXM_LARP_EXTENSION
    if (!opt.arenaBot.empty()) {
        // A test player and nothing else: never beside a game, never with somebody's account.
        if (opt.larpPid || opt.uiGamePid || opt.requireSpawnTarget || opt.loginStdin || !opt.loginFile.empty() || !opt.login.starts_with("synthetic:"))
            throw std::runtime_error("--arena-bot is a headless test player: no game, and --login synthetic:<name>");
        for (const auto &word : {opt.arenaBot, opt.arenaBotModel})
            if (word.empty() || word.size() > 64 || word.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") != std::string::npos)
                throw std::runtime_error("--arena-bot: a name of a-z, 0-9 and _");
        opt.arenaTrial = opt.requireSpawnTarget = opt.requireRuntimeReady = opt.spatial = opt.vehicles = true;
        opt.smoothSync = opt.smoothSyncSet = true;
    }
#endif
    if (opt.uiScript && opt.larpPid) throw std::runtime_error("Scripted UI fixture cannot own the live host input link");
    if(opt.requireSpawnTarget && opt.arenaBot.empty() && (!opt.requireRuntimeReady || !opt.larpPid || !opt.worldPresentation || !opt.mirrorModel))
        throw std::runtime_error("Automatic spawn needs runtime readiness, model reporting and world presentation");
    if(opt.mirrorModel && (!opt.larpPid || !opt.requireAppearance || opt.remoteConfig.empty()))
        throw std::runtime_error("Source model reporting needs the authenticated Larp appearance profile");
    if (opt.uiGamePid && opt.larpPid && opt.uiGamePid != opt.larpPid)
        throw std::runtime_error("UI and gameplay must target the same host PID");
    if (opt.larpPid && (opt.query || opt.reloadMs || opt.limited))
        throw std::runtime_error("incompatible runtime options");
    if (opt.loginStdin) {
        if (platform::stdinIsTerminal())
            throw std::runtime_error("launcher login requires redirected standard input");
        for (char c; std::cin.get(c) && c != '\n';) {
            if (c == '\r' && std::cin.peek() == '\n') continue;
            if (static_cast<unsigned char>(c) < 0x20 || opt.login.size() >= maxText)
                throw std::runtime_error("invalid launcher login record");
            opt.login.push_back(c);
        }
        // Windows PowerShell 5.1 prefixes the first write to a child's stdin with a UTF-8
        // byte-order mark when the console input code page is 65001 (Windows "Beta: Use Unicode
        // UTF-8"), as the other readers above already allow for.
        if (opt.login.starts_with("\xEF\xBB\xBF")) opt.login.erase(0, 3);
        if (opt.login.empty()) throw std::runtime_error("missing launcher login record");
    }
    std::cout << std::unitbuf;
    if (opt.query) {
        // Bounded connect for unreachable hosts (the launcher queries many servers).
        opt.transport.connectTimeoutMs = opt.timeoutMs;
        auto endpoint = net::makeEndpoint(opt.transport);
        query(opt, *endpoint);
        endpoint->finish();
        return 0;
    }
    if (!opt.loginFile.empty()) {
        if (!opt.login.empty())
            throw std::runtime_error("use --login or --login-file, not both");
        opt.login = readLoginFile(opt.loginFile);
    }
    if (!opt.remoteConfig.empty() && !local && !opt.login.starts_with("sixm:"))
        throw std::runtime_error("Remote presentation requires a SixM account join token");
    // A011: a join token goes only to a server verified by its pin or a trusted CA; on an
    // unverified channel a man in the middle could take it and join as the player.
    if (opt.login.starts_with("sixm:") && opt.transport.tlsPin.empty() && opt.transport.tlsCa.empty())
        throw std::runtime_error("a SixM login needs a verified TLS connection: pass --tls-pin (or --tls-ca)");
    platform::onStop(interrupted); // Ctrl+C / Ctrl+Break (Windows), SIGINT / SIGTERM / SIGHUP (Linux)
    platform::fineTimer();          // 1 ms sleeps in the client loop, as on the server
    if (opt.interactive)
        readInput();
    auto endpoint = net::makeEndpoint(opt.transport);
    for (unsigned n = 0; n < opt.repeat && !interrupted; ++n) {
        // Pace repeated MSix joins within the default per-address five attempts per second.
        if (n && opt.transport.backend == "msix")
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        run(opt, *endpoint);
    }
    endpoint->finish();
    return uiFailures ? 1 : 0; // C010: a failed scripted UI check
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
