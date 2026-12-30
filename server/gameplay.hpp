#pragma once
// Gameplay layer of the dedicated server (A008): MSix session coordinator, gameplay services,
// Lua resources and server management, bound to SixM connections.
//
// The SixM server owns connections, entities and movement. This layer owns who plays which
// character. Every call is made on the server's main loop thread. Identity and character
// always come from the connection (the session id); nothing a client sends can name them.
#include "server/arena_service.hpp"
#include "server/client_content.hpp"
#include "server/stream_content.hpp"
#include "shared/types.hpp"
#include "server/vehicle_world.hpp"
#include "server/npc_api.hpp"
#include "server/population_world.hpp"
#include "server/weapon_rules.hpp"
#include <optional>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sixm::hover {  // server/hover_rockets.hpp, shared/hover_rocket.hpp
struct Rider;
struct Mark;
struct Vec;
}
namespace sixm {
class VoiceChannels;  // server/voice_channels.hpp

struct GameplayReply {
    bool ok = false;
    std::string text;
};

/// What a status query and the server directory show about this server.
struct Listing {
    std::string name = "SixM server", description, region = "local", mode = "freeroam", visibility = "private";
    std::vector<std::string> tags;
    std::uint32_t capacity = 32;
    bool gameplay = false;
    bool requireAccountStatus = false;
    // 0.2.43: when the account service gives no answer, admit a login on its verified join token alone ([auth]
    // online_status_unavailable = "admit"; default for every realm but "official") instead of refusing it.
    bool admitWhenAccountServiceUnavailable = false;
    bool synthetic = false; // synthetic (development) authentication: anyone can log in as anyone
    // A011: the stable server id (the audience of join tokens), the accepted logins
    // ("sixm", "synthetic" or "sixm+synthetic") and the account service that issues tokens.
    std::string serverId, auth = "synthetic", issuer;
    std::string tokenAudience; // "pin" once join tokens are bound to the server's TLS key
    std::string modsPolicy;    // C016/C017: the "mods" status block (gameplay.toml [mods]); empty: none
    std::string minClientVersion; // 0.2.41.1: [gameplay] min_client_version (shared/release.hpp); empty: any client
    bool upnp = false;            // [network] upnp: ask the home router to open the port (server/upnp.hpp)
    std::string upnpRouter;       // [network] upnp_router: its description's address, where the search does not find it
};

/// C016: a character that left the world mid-session (runtime suspended) and may come back where it is.
struct ResumeWindow {
    Pose last;                    ///< where the server last had it
    unsigned long long elapsedMs; ///< since it left the world
};

struct GameplayCounters {
    std::uint64_t logins = 0, logins_refused = 0, commands = 0, commands_refused = 0, rate_limited = 0, movement_refused = 0;
};

class Gameplay {
  public:
    using Kick = std::function<void(const std::string &session, const std::string &reason)>;
    /// Loads <data>/server.toml (server management), <data>/gameplay.toml, the database and
    /// the resources, and starts the server management framework. Throws on bad configuration.
    /// `weapon` (0.2.43): the player's weapon state when its client sends one (server/weapon_rules.hpp), for combat's
    /// hit cross-check.
    /// sampleMs / sampleTime: the server time the game's last position sample arrived and its client time (0: the
    /// position does not follow samples); combat's teleport check measures a jump over the time between samples.
    struct SpatialState {
        Id entity, frame, epoch, tick;
        Pose pose;
        float speedMps;
        std::optional<weapons::Evidence> weapon{};
        Id sampleMs{};
        std::int64_t sampleTime{};
        bool onFoot{true}, flying{};  ///< in no car; shown flying (powers)
    };
    using LookupPose = std::function<std::optional<SpatialState>(const std::string &)>;
    struct VisiblePlayer { Id session, player, entity, generation; Pose pose; float speedMps; };
    using LookupVisible = std::function<std::optional<std::vector<VisiblePlayer>>(const std::string &)>;
    static std::unique_ptr<Gameplay> open(const std::filesystem::path &data, Kick kick, bool console,
                                          LookupPose lookup, LookupVisible visible);
    ~Gameplay();
    Gameplay(const Gameplay &) = delete;
    Gameplay &operator=(const Gameplay &) = delete;

    /// `secure`: the connection runs inside TLS; SixM join tokens are refused otherwise.
    GameplayReply login(const std::string &session, const std::string &credential, const std::string &address, bool secure);
    /// A join token before the account service is asked about it: valid for this server and not used yet?
    struct Ticket {
        bool ok = false;
        std::string text;          ///< the refusal, a code first
        std::string account, jti;  ///< the player id and the token's id
        std::int64_t exp = 0;      ///< Unix seconds
    };
    Ticket inspectTicket(const std::string &credential);
    /// A player command. `request` is the record's request id (idempotency of UI calls).
    /// `resume`: the session's character left the world mid-session; runtime-ready may then report a
    /// position within withinResume() of where it was instead of the spawn (C016).
    /// `admissionRadius` (> 0): a first entry may report any position withinAdmission() of the spawn.
    GameplayReply command(const std::string &session, const std::string &line, std::uint64_t request = 0,
                          Id readyFrame = 0, Id readyEpoch = 0, bool spawned = true, const Pose *spawnTarget = nullptr,
                          const ResumeWindow *resume = nullptr, float admissionRadius = 0, bool farSpawn = false,
                          const std::function<bool(Pose)> &spawnClear = {});
    /// SixM Online: the session's character's own spawn (home), set by a resource with online.set_spawn.
    std::optional<Pose> spawnFor(const std::string &session) const;
    /// The owner's join points ([[vitals.spawn_points]] with join = true, server/join_spawn.hpp); empty: the marina or the server's spawn.
    const std::vector<Pose> &joinSpawns() const;
    /// Combat: after a respawn, where the character re-enters the world (nearest respawn point or home to where it
    /// died); nothing otherwise. respawnAdmitted() drops it once the character is back in the world.
    std::optional<Pose> respawnFor(const std::string &session) const;
    /// The character entered the world. `placed`: somewhere else than it left (the join, a respawn, a home; not a pause
    /// or a body change where it stood), which starts teleport protection (combat).
    void respawnAdmitted(const std::string &session, bool placed = false);
    /// server/main.cpp: players enter the world by runtime readiness (--require-runtime-ready).
    void setRuntimeAdmission(bool on);
    /// C016: the position the session's last accepted runtime-ready reported (shared frame).
    std::optional<Pose> readyPose(const std::string &session) const;
    bool supportsRuntimeAdmission() const;
    bool hasSelectedCharacter(const std::string &session) const;
    Id selectedActivation(const std::string &session) const;
    /// The character the session plays now ("" none or without gameplay capabilities).
    std::string playingCharacter(const std::string &session) const;
    Id readySelection(const std::string &session) const;
    std::string publicName(const std::string &session) const;
    // C013 networked vehicles (empty or false without the gameplay capabilities)
    /// Every spawned vehicle with its driver and occupants as sessions.
    std::vector<SpawnedVehicle> spawnedVehicles() const;
    /// A driver's sample, checked by the vehicle service (seat 0, generation, instance; never speed: a jump is a relocation).
    VehicleDriveResult driveVehicle(const std::string &session, const std::string &vehicleId, Id spawn, const VehicleSample &sample,
                                    bool flagged = false);
    /// A sample of a car nobody sits in, from the player super strength lent it to (VehicleWorld::lend).
    bool placeVehicle(const std::string &vehicleId, Id spawn, const VehicleSample &sample);
    /// Frees the driver's seat of a session whose client stopped driving the vehicle.
    bool releaseDriver(const std::string &session, const std::string &vehicleId);
    /// 0.2.43: the session's connection negotiated vehicleLookCapability (vehicle.look notices, vehicle-look reports).
    /// Gameplay::disconnect forgets it.
    void setVehicleLookClient(const std::string &session, bool on);
    /// 0.2.43 shared robbery world state (gameplay.toml [robbery_world] enabled; server/robbery_world_service.hpp): whether
    /// it is on, and a session negotiated robberyWorldCapability (Gameplay::disconnect forgets it).
    bool robberyWorldEnabled() const;
    void setRobberyWorldClient(const std::string &session, bool on);
    /// 0.2.43: the session's connection negotiated starterWeaponsCapability (player.starter_weapons notices, gameplay.toml
    /// [spawn] starter_weapons; server/starter_weapons.hpp). Gameplay::disconnect forgets it.
    void setStarterWeaponsClient(const std::string &session, bool on);
    /// 0.2.46: the session's connection negotiated interactCapability: its game draws msix.interact's prompts
    /// (server/interact.hpp). Gameplay::disconnect forgets it.
    void setInteractClient(const std::string &session, bool on);
    /// Skyhook hoverbikes ([hoverbike] enabled; server/hover_rockets.hpp). What the rockets need of the replicated world:
    /// who rides which one, everything they could hit as it was `agoMs` ago, and who is near with a client that shows them.
    struct HoverWorld {
        std::function<std::optional<hover::Rider>(const std::string &session)> rider;
        std::function<std::vector<hover::Mark>(const std::string &instance, double agoMs)> marks;
        std::function<std::vector<std::string>(const std::string &instance, const hover::Vec &at, double radius)> audience;
        std::function<bool(const std::string &session)> client;  ///< its game knows hoverbikes, so it can throw a body
    };
    bool hoverbikesEnabled() const;
    void setHoverWorld(HoverWorld world);
    /// The session was given the controls of a hoverbike: its HUD is told what is left.
    void hoverMounted(const std::string &session);
    /// SixM Arcade ([arena] enabled; server/arena_service.hpp): what the arenas need of the replicated world, a session
    /// that negotiated arenaCapability (disconnect() forgets it), and where a player inside comes back to life.
    struct ArenaWorld {
        std::function<std::optional<arena::Seen>(const std::string &session)> seen;
        std::function<void(const std::string &session, Pose at)> stand;
        std::function<void(const std::string &viewer, const std::string &target)> watch;
        std::function<std::uint64_t()> entity;  ///< for an AI player
        std::function<void(const arena::ServiceHost::Puppet &)> show;
        std::function<void(const arena::ai::Member &)> hide;
    };
    bool arenasEnabled() const;
    void setArenaWorld(ArenaWorld world);
    void setArenaClient(const std::string &session, bool on);
    std::optional<Pose> arenaHome(const std::string &session) const;
    const arena::Service &arenas() const;
    /// Powers (gameplay.toml [powers] enabled, msix.powers; server/powers.hpp): whether they are on, a session negotiated
    /// powersCapability (Gameplay::disconnect forgets it), what the session may show others now, how fast its powers can
    /// move it (m/s, 0: none), and that its shown state changed (powers.changed).
    bool powersEnabled() const;
    void setPowersClient(const std::string &session, bool on);
    /// The hexlord's powers (server/hex_powers.hpp): any is in [powers] allow; the session negotiated hexCapability (after
    /// setPowersClient); a gate opened, so the exit's street can be filled; and whether the player's game now stands at the
    /// exit of its gate (once: the server takes it there, without a teleport's protection and healing).
    bool hexEnabled() const;
    void setHexClient(const std::string &session);
    void setGateAhead(std::function<void(const std::string &session, const std::string &instance, const Pose &to)> ahead);
    bool hexStepped(const std::string &session, const Pose &at);
    struct PowerAllowance { std::uint8_t active{}, look{}; };
    PowerAllowance powersOf(const std::string &session) const;
    float powerSpeed(const std::string &session) const;
    /// A place players arrive: super strength is off around it ([powers] safe_spawn_m).
    void addPowerSpawn(const Pose &at);
    void powersShowed(const std::string &session, std::uint8_t before, std::uint8_t after);
    /// Heat vision, every tick for a player whose beam is or was on (server/power_beam.hpp). False: nothing left to do.
    bool powerBeam(const std::string &session, bool on, const std::optional<PowerAim> &aim, std::uint64_t aimMs);
    /// 0.2.43 shared pedestrians: [population] and the ambient_ped_models with their outfit counts.
    const PopulationSettings &population() const;
    bool snowing() const;  ///< the server's weather is one of the snow weathers
    /// 0.2.43 sites and police: the npcs.* Lua functions call this (nullptr: "population is off").
    void setNpcApi(NpcApi *api);
    /// Once a tick while [population] drivers is on: the event npcs.driver, and the drivers of a resource that stopped go.
    void npcDrivers();
    /// The players' own cars (VehicleWorld) for super strength and heat vision: those nobody sits in.
    struct LooseCars {
        std::function<std::vector<NpcApi::Body>(const std::string &instance, float x, float y, float z, float radius)> around;
        std::function<std::optional<NpcApi::Body>(Id entity)> find;
        std::function<bool(Id session, Id entity, std::uint32_t ms)> lend;
        std::function<void(Id entity, bool held)> carried;  ///< taken up, or let go
    };
    void setLooseCars(LooseCars cars);
    /// The server's effective wanted level of a session (0 without combat); `own`: only its own crime's stars (police
    /// units come for the origin, not again for each passenger who shares its stars).
    int wantedLevel(const std::string &session, bool own = false) const;
    /// 0.2.43 fix: the server's police caught the session's player (server/police.hpp): its stars end ("arrested"), its
    /// game plays the arrest, resources hear sixm.police.arrested {session, character_id, level}. False without combat.
    bool policeArrest(const std::string &session);
    /// A vehicle catalogue model's key (or a 16-hex key as is); 0 when unknown.
    std::uint64_t vehicleModelKey(const std::string &name) const;
    /// The session's game shows only the server's pedestrians (world.state density pedestrians = 0), or its own again.
    void suppressPedestrians(const std::string &session, bool on);
    /// The world entity replicating a vehicle (0 removes the link).
    void linkVehicleEntity(const std::string &vehicleId, Id entity, Id generation = 0);
    /// [vehicles] stream_radius_m (0 without the vehicle service).
    double vehicleStreamRadius() const;
    /// [vehicles] air_stream_radius_m: how far planes and helicopters are seen (0: no gameplay).
    double vehicleAirRadius() const;
    std::string instanceOf(const std::string &session) const;
    Listing listing() const;
    /// A011 follow-up: binds SixM join tokens to the server's TLS key. From now on the only
    /// accepted audience is "pin:<pin>". Call before players can join.
    void bindServerKey(const std::string &pin);
    /// Registers with the server directory (gameplay.toml [directory]) and keeps it updated.
    /// `tlsPin`: the pin of the server's TLS key ("" without TLS), published with the entry.
    void startDirectory(unsigned gamePort, std::string version, std::string protocol, std::string tlsPin = {});
    /// The website's registration (docs/hosting/REGISTRATION.md): with <data>/state/registration.json, sends the
    /// website a heartbeat every 30 seconds (port, TLS pin, players, version) on a background thread and
    /// applies the website team as operators. Its state is in <data>/state/registration-status.json.
    /// `skipReason` (a timed test run, a loopback-only server): print it and send nothing.
    void startRegistration(unsigned gamePort, std::string release, std::string tlsPin, std::string skipReason = {});
    void setPlayers(std::uint32_t playing);
    /// C016: the ui.profile event (gameplay.toml [ui]) a session receives after logging in.
    std::string uiProfileEvent(std::string_view serverName) const;
    /// Server content: the pages the running resources send their players (resource.toml [client],
    /// server/client_content.hpp). Rebuilt when a resource starts or restarts.
    const sixm::content::Store &content() const;
    /// True once after the pages changed: send the new content.index event to every player.
    bool takeContentChanged();
    /// Server-sent game content (gameplay.toml [stream], resource.toml [client] stream; server/stream_content.hpp).
    sixm::stream::Store &stream();
    const sixm::stream::Store &stream() const;
    /// The content.stream event for players who negotiated streamCapability.
    const std::string &streamEvent() const;
    /// True once after the stream files changed: send the new content.stream event to those players.
    bool takeStreamChanged();
    /// Server sounds (msix.sound.*): (session, stream.sound notice) for clients that negotiated streamSoundCapability.
    std::vector<std::pair<std::string, std::string>> takeSoundNotices();
    /// The connection ended: graceful (the player left) or lost (timeout, abrupt close).
    void disconnect(const std::string &session, bool graceful);
    /// Whether this connection's movement intents may be applied.
    bool dead(const std::string &session) const;
    void observeNativeDeath(const std::string &session, Id selection);
    bool downedMode() const;
    /// 0.2.43 weapon sync: spawn or teleport protection now (combat): the player is shown holstered.
    bool damageProtected(const std::string &session) const;
    /// 0.2.43 weapon sync: gameplay.toml [weapons] and [combat] weapon_checks (server/weapon_rules.hpp).
    const weapons::Config &weaponConfig() const;
    bool mayMove(const std::string &session);
    void update();
    /// Messages for players: (session, text).
    std::vector<std::pair<std::string, std::string>> takeNotices();
    /// "restart schedule" (server/process_restart.hpp). `processRestarts`: the process can start over, so the schedule only
    /// asks for it (takeRestart: the reason, once) and main.cpp stops. Otherwise the resources restart in this process.
    void setProcessRestarts(bool on);
    std::optional<std::string> takeRestart();
    void shutdown();
    /// A notice to every player (the plain notice and, on the online UI, a server line in the chat).
    void announce(const std::string &text);
    const GameplayCounters &counters() const;
    /// An administrative command handled by the SixM server itself (console and management API),
    /// with the players.kick permission: e.g. "voice mute <player>". `handler` gets the words after
    /// the command name. False if the name is taken or invalid.
    using AdminHandler = std::function<GameplayReply(const std::vector<std::string> &words)>;
    bool registerAdminCommand(const std::string &name, const std::string &description, const std::string &usage, AdminHandler handler);

    /// What in-game operator commands (server/operators.hpp) need from the SixM server itself.
    /// Without a hook, the command answers that the feature is off on this server.
    struct OperatorHooks {
        std::function<GameplayReply(const std::string &session, bool muted)> mute;  ///< proximity voice operator mute
        std::function<GameplayReply(float metres)> voiceRange;                     ///< the server's default voice range
        std::function<std::string()> voiceInfo;                                    ///< one line for /serverinfo
        /// A player's proximity voice for the player list (players.status "voice"): "on", "off", "talking", or ""
        /// when that player has no voice chat.
        std::function<std::string(const std::string &session)> voiceState;
        /// Spectate (online.chat's player actions): what `viewer` replicates follows `target`'s entity instead of its own
        /// (an empty target: back to its own). The target's world entity, 0 when cleared; nothing when either is not in
        /// the world or they are in different instances.
        std::function<std::optional<Id>(const std::string &viewer, const std::string &target)> spectate;
    };
    void setOperatorHooks(OperatorHooks hooks);
    /// The voice relay's channels and calls (server/voice_channels.hpp) for msix.voice.*. Never set on a server without voice:
    /// the functions then say false. They outlive this object.
    void setVoiceChannels(VoiceChannels *channels);
    /// The operator role of a session's player ("" for a player who is not an operator).
    std::string operatorRole(const std::string &session) const;

  private:
    struct Impl;
    explicit Gameplay(std::unique_ptr<Impl> impl);
    static void registerSoundApi(Impl &m);  // msix.sound.* (server/stream_sounds.hpp)
    std::unique_ptr<Impl> impl_;
};

} // namespace sixm
