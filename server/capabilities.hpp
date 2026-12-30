#pragma once
// C009: gameplay capabilities of the dedicated server. Vitals and the player lifecycle,
// world state (clock, weather, density) and vehicles come from MSix gameplay 0.3. This
// module builds them from gameplay.toml, binds their Lua functions and turns their state into
// notices for players.
//
// Notices use the existing UI event form {"t":"event","name":...,"data":...}:
//   world.state       to every playing session on any change, and on activation
//   player.vitals     to the character's own session on any change, and on activation
//   player.died       to the character's own session
//   player.respawned  to the character's own session, with the server's respawn location
//   vehicle.state     to sessions within stream_radius_m of a spawned vehicle, and to its occupants
//   vehicle.removed   when a vehicle leaves a session's stream (despawned, destroyed, out of range)
//                     (C013: vehicle.state adds the replicated world entity, health and temporary)
//   vehicle.look      0.2.43, vehicleLookCapability only: a car's look (paint, parts) when it enters the session's
//                     stream with one and when it changes; vehicle.state then adds look_rev (server/vehicle_looks.hpp)
//   player.instance   to the character's own session when it moves between instances
//   peer.appearance   to a session that can see another playing character: the visual part of
//                     its appearance (no roleplay traits), keyed by the peer's session, with the
//                     replica's entity and generation and the appearance revision; again after
//                     a change or a new replica
//   player.appearance to the character's own session on activation and after every change (C011)
//   appearance.preview to the session that owns a preview: its state while it is edited, then
//                     "ended" with the reason (C011)
// Appearance notices that do not fit one notice are sent in parts (part, parts) with the same
// revision; a client merges their parameters, items and traits (docs/CHARACTER_APPEARANCE.md).
// The server decides these values. What a client runtime can show is a separate runtime
// capability (docs/GAMEPLAY_CAPABILITIES_C009.md).
//
// Every call is made on the server's main loop thread.
#include "server/gameplay.hpp"
#include "server/combat_rules.hpp"
#include "server/npc_rate.hpp"
#include "server/vehicle_looks.hpp"
#include "server/weather_cycle.hpp"

#include <msix/gameplay/capability_bindings.hpp>
#if __has_include(<msix/gameplay/appearance.hpp>)
#include <msix/gameplay/appearance.hpp>
#define SIXM_GAMEPLAY_APPEARANCE 1  // msix_gameplay 0.4: character appearance schema 2 (C011)
#endif
#include <msix/gameplay/services.hpp>
#include <msix/gameplay/vehicles.hpp>
#ifdef MSIX_GAMEPLAY_VEHICLES_C013
#define SIXM_GAMEPLAY_VEHICLES 1  // msix_gameplay 0.5: vehicle transform, damage, cleanup, entitlements (C013)
#endif
#include <msix/gameplay/session.hpp>
#include <msix/scripting/resource_manager.hpp>

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>

namespace sixm {

namespace arena {
class Service;
struct ServiceHost;
}
class GameplayCapabilities {
  public:
    using Notify = std::function<void(const std::string &session, std::string text)>;
    /// Reads [vitals], [world] and [vehicles] of gameplay.toml (`cfg`), creates the services
    /// on `db`, and binds their functions. Throws on bad configuration.
    static std::unique_ptr<GameplayCapabilities> open(const msix::script::Value &cfg, const std::filesystem::path &dir,
                                                      msix::data::Database &db, msix::gameplay::GameplayServices &services,
                                                      msix::gameplay::SessionCoordinator &sessions, msix::script::ResourceManager &resources,
                                                      const std::string &serverId, Notify notify, Gameplay::LookupPose pose,
                                                      Gameplay::LookupVisible visible = {});
    ~GameplayCapabilities();
    GameplayCapabilities(const GameplayCapabilities &) = delete;
    GameplayCapabilities &operator=(const GameplayCapabilities &) = delete;

    /// Session events from the coordinator (session.character_activated, ...).
    void observe(std::string_view event, const msix::script::Value &payload);
    /// Advances the weather cycle and streams vehicles. Call once per server tick.
    void update();

    msix::gameplay::VitalsService &vitals() { return *vitals_; }
    msix::gameplay::WorldStateService &world() { return *world_; }
    /// /weather <name>: the weather now (10 s blend), held against [world.dynamic_weather] until resumeWeatherCycle().
    GameplayReply holdWeather(const std::string &name);
    /// /weather auto: the cycle moves on from the held weather at once. Refused without a cycle.
    GameplayReply resumeWeatherCycle();
    /// "cycle", "held (...)", or "" without a weather cycle (/serverinfo).
    std::string weatherMode() const;
    msix::gameplay::VehicleService &vehicles() { return *vehicles_; }
    msix::gameplay::InstanceService &instances() { return *instances_; }
    bool dead(const std::string &session) const { return deadSessions_.contains(session); }
    bool downedMode() const { return downedMode_; }
    void observeNativeDeath(const std::string &session, Id selection);
    /// Spawn or teleport protection now (0.2.43 weapon sync: such a player is shown holstered).
    bool damageProtected(const std::string &session) const;
    /// gameplay.toml [weapons] and [combat] weapon_checks (server/weapon_rules.hpp; read with [combat]).
    const weapons::Config &weaponConfig() const { return weapons_; }
#ifdef SIXM_GAMEPLAY_APPEARANCE
    msix::gameplay::AppearanceService &appearance() { return *appearance_; }
    bool reportModel(const std::string &session, const std::string &activation, const std::string &model);
    bool supportsRuntimeAdmission() const { return !reportableModels_.empty(); }
    bool suspendRuntime(const std::string &session, const std::string &activation);
    Id selectedActivation(const std::string &session) const;
    /// The character the session plays ("" none; review fix 15).
    std::string playingCharacter(const std::string &session) const {
        const auto it = playing_.find(session);
        return it == playing_.end() ? std::string{} : it->second;
    }
    Id readySelection(const std::string &session) const;
    std::string reportedModel(const std::string &session) const;
#endif
    // C013 networked vehicles (server/vehicle_world.hpp)
    /// Every spawned vehicle with its driver and occupants as sessions.
    std::vector<SpawnedVehicle> spawnedVehicles() const;
    /// A driver's sample for a spawn: the vehicle service checks seat 0, the generation and the instance. Speed is no
    /// reason to refuse (0.2.41.6, boosted cars, bikes, boats, helicopters and fighter jets sync at any speed):
    /// the service's limit is lifted (unlimitedSpeedMps) and a jump that even that does not explain (a teleport, a
    /// burst of late samples) moves the car there as a relocation (result.relocated, logged as vehicle_relocated).
    /// `flagged`: the client marked the sample as a relocation (its game moved the car at once), for the log.
    VehicleDriveResult driveVehicle(const std::string &session, const std::string &vehicleId, Id spawn, const VehicleSample &sample,
                                    bool flagged = false);
    /// A sample of a car nobody sits in, from the player it is lent to (VehicleWorld::lend, which checked who and how far).
    bool placeVehicle(const std::string &vehicleId, Id spawn, const VehicleSample &sample);
    /// The speed every catalogue model is given in the vehicle service (m/s, its largest valid value): with the
    /// service's tolerance, about 1250 m/s, so the movement check only ever catches a jump.
    static constexpr double unlimitedSpeedMps = 1000.0;
    /// Frees the driver's seat of a session whose client stopped driving the vehicle (VehicleWorld::staleDrivers).
    bool releaseDriver(const std::string &session, const std::string &vehicleId);
    /// The world entity that replicates a vehicle (0 removes the link); vehicle.state names it.
    void linkVehicleEntity(const std::string &vehicleId, Id entity, Id generation);
    double vehicleStreamRadius() const { return streamRadius_; }
    double vehicleAirRadius() const { return airRadius_; }
    /// Player commands from the runtime adapter for the vehicle entity the player drives:
    /// "vehicle-damage <entity> <engine> <body> <tank> [wrecked]" and "vehicle-model <entity> <0x key>".
    GameplayReply vehicleCommand(const std::string &session, const std::vector<std::string> &words);
    /// 0.2.43 (vehicleLookCapability): "vehicle-look <entity> <generation> <look>", what the session's game reads on
    /// its copy of the car (shared/vehicle_look.hpp). The car's first look comes from its driver, or with no driver
    /// that reports, from any player within the stream; after that only the driver changes it (server/vehicle_looks.hpp).
    GameplayReply vehicleLookCommand(const std::string &session, const std::vector<std::string> &words);
    /// The session's connection negotiated vehicleLookCapability (on), or ended (off).
    void setVehicleLookClient(const std::string &session, bool on) { looks_.setClient(session, on); }
    /// 0.2.43 shared pedestrians: this session's world.state carries pedestrians = 0 (the server sends its pedestrians);
    /// a change re-sends world.state at once.
    void suppressPedestrians(const std::string &session, bool on);
    void forgetPedestrians(const std::string &session) { pedGate_.erase(session); }
    /// "vitals-observed <permille>": the game's health fell to permille/1000 of its maximum. Lowers the
    /// server's health only when there is no authoritative armour to reconcile; never raises
    /// it. At most twice a second per session.
    GameplayReply observedHealth(const std::string &session, const std::vector<std::string> &words);
    /// SixM Online crime and combat (server/combat.cpp, server/combat_rules.hpp; gameplay.toml [combat]). Player
    /// commands from the game module: "combat-client <0|1>" (this client takes part in combat, or stops: required
    /// before the others, audit 0.2.40 S5), "combat-hit <entity> <generation> <weapon hex> <hits> <f|m>" (a bullet or
    /// swing of this player's landed on a visible player: the server decides the damage), "wanted-observed <0-5>"
    /// (what this player's own game shows) and "use-item <name>" (a heal or armour item of this life's stock).
    GameplayReply combatCommand(const std::string &session, const std::vector<std::string> &words);
    bool combatEnabled() const { return combat_.enabled; }
    /// Shared world v1 (feature/shared-world-v1, server/npc_combat.hpp): the server's NPCs (server/population_world.hpp),
    /// for "npc-engage <entity> <a|s|m>", "npc-hit <entity> <weapon hex> <hits> <f|m>" (judged as combat-hit is, then
    /// forwarded to the NPC's owner as the notice npc.hit {entity, attacker, weapon, damage, kind}), "npc-body <entity>
    /// <grant> <state> <x> <y> <z> <heading> <killer entity>" (the owner's engine: ragdoll, down, dead; a credited kill
    /// counts as one NPC kill for loot, once per entity), "npc-adopt <site hex> <model hex> <x> <y> <z> <heading>" and
    /// "npc-release <entity>" (the robbery clerk the robber's game adopts).
    void setNpcApi(NpcApi *api) { npcApi_ = api; }
    GameplayReply npcCommand(const std::string &session, const std::vector<std::string> &words);
    /// Super strength (server/power_moves.hpp) hits a player. False: that player may not be hit by this one now (PvP off,
    /// PvP or spawn protection, dead), so it is not pushed either. The damage goes through the vitals as any other.
    /// Asked before a blow on a player costs health: true when a ward took it (server/hex_powers.hpp).
    void setWard(std::function<bool(const std::string &victim, int damage, const std::string &from)> ward) { ward_ = std::move(ward); }
    void steppedThrough(const std::string &session) { teleport_.lost(session); }  ///< a gate: its next position is no teleport
    bool powerStrike(const std::string &session, const std::string &victim, int damage, const char *kind = "power");  ///< "rocket": a hoverbike's
    /// SixM Arcade (server/arena_host.cpp): the arenas, and what they need of health, instances and cars. A player inside is
    /// the arena's: no stars, protections, regeneration or hospital, and who may hurt whom is for its rules.
    void setArenas(arena::Service *arenas) { arenas_ = arenas; }
    void forgetAi(const std::string &session) { poseHistory_.forget(session), hitBudget_.forget(session); }
    void arenaHost(arena::ServiceHost &host);
    bool inArena(const std::string &session) const;
    /// PvP protection (0.2.43, F8 > Online > PvP Protection, "online.freeroam.pvp_protection" {enabled}): the player's
    /// own switch (combat_rules.hpp PvpBook). The reply's text is the sentence for the player.
    GameplayReply pvpProtection(const std::string &session, bool want);
    /// Whether the menu policy lets the session use PvP protection (gameplay.cpp: its "pvp_protection" feature). Unset:
    /// everyone may.
    void setPvpAllowed(std::function<bool(const std::string &)> allowed) { pvpAllowed_ = std::move(allowed); }
    void setFlightAllowed(std::function<bool(const std::string &)> allowed) { flightAllowed_ = std::move(allowed); }
    /// Skyhook ([hoverbike], server/hover_rockets.hpp): what its riders may do (hover::Grant flags, 0: off), their top
    /// speed (m/s) and how many there may be. Set before the first hoverbike is spawned.
    void setHoverbikes(std::uint8_t flags, std::uint8_t speedMps, int most) { hoverFlags_ = flags, hoverSpeed_ = speedMps, hoverMost_ = most; }
    /// A hoverbike its rider left in the air falls in every game by itself; the rider's game then says where it lies.
    GameplayReply hoverDown(const std::string &session, Id entity, double x, double y, double z, double heading);
    /// The menu policy changed for the session: a protection it no longer allows is switched off (and the game told).
    void pvpPolicyChanged(const std::string &session);
    /// PvP protection counts for the session now: switched on, and allowed by the menu policy.
    bool pvpProtected(const std::string &session) const;
    /// The session's shared-or-own wanted level as the server decides it (0..5).
    int wantedLevel(const std::string &session) const;
    /// The stars of the session's own crime (not shared from a vehicle's wanted driver).
    int dispatchWantedLevel(const std::string &session) const;
    /// A resource raises a playing session's wanted level (msix.combat.raise_wanted; online.robberies's alarm): a shared
    /// level labelled `label` ("Wanted: <label>"). Never lowers; false when combat is off or the session
    /// is not playing.
    bool raiseWanted(const std::string &session, int level, const std::string &label);
    /// Something this player fired exploded here (a hoverbike's rocket). With [combat] witness_reports on and somebody of
    /// the street near enough to see it, it is a crime like the others: [combat.witness] explosion stars, once per cooldown.
    bool explosionSeen(const std::string &session, const std::string &instance, float x, float y, float z);
    /// 0.2.43 fix: the server's police arrested the session's player: its stars end with reason "arrested" (its game
    /// plays the arrest) and resources hear sixm.police.arrested. False when combat is off or it was not wanted.
    bool policeArrest(const std::string &session);
    /// 0.2.43 robbery earnings: a resource claims the session's wallet rises for `ms` (0 releases; msix.combat.claim_cash):
    /// while it holds, a rise is told to resources (sixm.wallet.rise outcome "claimed"), never credited as NPC loot
    /// (combat::routeRise). False when combat is off or the session is not playing.
    bool claimCash(const std::string &session, std::uint64_t ms);
    /// After a respawn: where the character re-enters the shared world (the nearest respawn point or its home to
    /// where it died), until it is admitted there.
    std::optional<Pose> respawnTarget(const std::string &session) const;
    /// The session entered the shared world (server/main.cpp, runtime readiness): drops the respawn target and starts
    /// the spawn protection of a respawn that waited for it. `placed`: it entered somewhere else than it left (the
    /// join, a respawn, a home; not a pause or a body change where it stood): a teleport, so teleport protection starts.
    void respawnAdmitted(const std::string &session, bool placed = false);
    /// Teleport protection (combat_rules.hpp TeleportGuard): until when the session is protected (server ms; 0 none).
    std::uint64_t teleportProtectedUntil(const std::string &session) const { return teleport_.until(session); }
    /// server/main.cpp: players are admitted into the world by runtime readiness (--require-runtime-ready), so a
    /// respawned player is back only when admitted again.
    void setRuntimeAdmission(bool on) { runtimeAdmission_ = on; }
    /// The players' games show this server's health (gameplay.toml [ui] profile "online"): only then do clients take
    /// part in combat, so the server never switches a game's recharge off, regenerates or applies player damage
    /// where the game cannot show it (audit 0.2.40 S1).
    void setHealthShown(bool on) { healthShown_ = on; }
    /// The character's home spawn (online.homes), for the nearest-safe-point choice.
    using HomeLookup = std::function<std::optional<Pose>(const std::string &session)>;
    void setHomeLookup(HomeLookup lookup) { home_ = std::move(lookup); }
    /// The instance a session's character is in ("" when the session is not playing). For a
    /// replication interest rule that keeps players of different instances apart.
    std::string instanceOf(const std::string &session) const;

  private:
    GameplayCapabilities() = default;
    void forward(std::string_view event, const msix::script::Value &payload);
    void send(const std::string &session, const std::string &name, const msix::script::Value &data);
    void streamVehicles();
    void updateDrivenVehicles();
    void streamAppearances();
    void forget(const std::string &session);
    /// Sends a document under `name` with `header`, in parts when it does not fit one notice.
    void sendDocument(const std::string &session, const std::string &name, const msix::script::Value &header, const msix::script::Value &doc);
    void sendOwnAppearance(const std::string &session, const std::string &character);
    // Combat (server/combat.cpp)
    void readCombat(const msix::script::Value &cfg);
    void updateCombat();
    void updateNativeDeaths();
    void combatEvent(std::string_view event, const msix::script::Value &payload);
    void forgetCombat(const std::string &session);
    void sendWanted(const combat::WantedChange &change);
    void flushWanted();
    /// A teleport of the session's player: protection for [combat] teleport_protection_s, full health unless another
    /// player hit it lately, and the "player.protected" notice its game keeps the player safe by.
    void beginTeleportProtection(const std::string &session, const char *why);
    /// The session attacked: spawn and teleport protection end (its game is told).
    void endProtection(const std::string &session);
    /// The server's current vitals to the session's game again (its game lowered health the server did not take).
    void resendVitals(const std::string &session, const std::string &character);
    std::string displayName(const std::string &session) const;

    msix::gameplay::SessionCoordinator *sessions_ = nullptr;
    msix::gameplay::GameplayServices *services_ = nullptr;
    msix::script::ResourceManager *resources_ = nullptr;
    Notify notify_;
    Gameplay::LookupPose pose_;
    bool runtimeRespawn_{};
    bool downedMode_{};
    std::map<std::string, Pose> downedPositions_; // character, independent of session
    bool observeNativeDeaths_{};
    Gameplay::LookupVisible visible_;
    std::unique_ptr<msix::gameplay::VitalsService> vitals_;
    std::unique_ptr<msix::gameplay::WorldStateService> world_;
    std::unique_ptr<weather::Cycle> weatherCycle_;  // [world.dynamic_weather] (server/weather_cycle.hpp)
    Id weatherChecked_ = 0;
    void updateWeather();
    std::unique_ptr<msix::gameplay::VehicleService> vehicles_;
    std::unique_ptr<msix::gameplay::InstanceService> instances_;
#ifdef SIXM_GAMEPLAY_APPEARANCE
    std::unique_ptr<msix::gameplay::AppearanceService> appearance_;
    std::set<std::string> reportableModels_;
    struct ObservedModel { std::string name; Id revision{}, changedAt{}; };
    std::map<std::string, ObservedModel> observedModels_;
    std::set<std::string> creatorModels_;               // looks.people: the creator's people (online.creator)
    std::map<std::string, std::string> expectedLooks_;  // looks.expect: session -> its saved look ("" none / story)
    /// [character_appearance] client_catalogue_etag: the etag game clients are told in player.appearance,
    /// peer.appearance and appearance.preview ("": the catalogue's own). See catalogueTag().
    std::string clientCatalogueEtag_;
    std::string catalogueTag() const;
#endif
    std::int64_t nextCharacterSelection_{};
    std::map<std::string, std::int64_t> characterSelections_;
    std::map<std::string, std::string> playing_;  // session -> character
    // Vehicle streaming: per session, vehicle id -> the last state sent.
    std::map<std::string, std::map<std::string, std::string>> streamed_;
    // Peer appearance: viewer -> peer session -> the appearance text sent; session -> its text.
    struct DeliveredLook { Id entity{}, generation{}; std::string document; Id observedRevision{}; };
    std::map<std::string, std::map<std::string, DeliveredLook>> appearanceSent_;
    std::map<std::string, std::string> appearanceOf_;  // session -> {revision, document} text
    std::set<std::string> deadSessions_;
    struct PendingDeath { Id selection{}, due{}; std::string cause{"game"}; };
    std::map<std::string, PendingDeath> nativeDeaths_;
    std::map<std::string, std::uint64_t> healthReportAt_;  // session -> steady ms of its last accepted report
    bool trackDriverPose_ = false;
    struct VehicleLink { Id entity, generation; };
    std::map<std::string, VehicleLink> vehicleEntities_;   // vehicle_id -> replicated entity (C013)
    std::map<std::string, Id> vehicleSampledAt_;  // vehicle_id -> when a driver's sample was last accepted
    struct ModelReport { std::uint64_t matched = 0, differed = 0; };
    std::map<std::string, ModelReport> modelReports_;  // model id -> runtime readbacks
    // A run of refused driver samples per vehicle (0.2.38: logged per vehicle, with its end).
    struct RefusalRun { std::uint64_t count = 0; Id startedAt = 0, loggedAt = 0; std::string reason; };
    std::map<std::string, RefusalRun> refusals_;  // vehicle_id -> the current run (absent: none)
    mutable std::map<std::string, msix::gameplay::Location> vehicleWorlds_;  // vehicle_id -> location of the spawn this tick (no database read per sample)
    std::map<std::string, Id> damageReportedAt_;                 // vehicle_id -> last accepted damage report
    struct PedGate { bool on{}; std::int64_t revision{}; };
    std::map<std::string, PedGate> pedGate_;  // 0.2.43: sessions whose world.state the server rewrites (pedestrians)
    VehicleLookBook looks_;                                      // 0.2.43: one look per spawned car, its deliveries
    bool driverWrecks_ = false;                                  // [vehicles] driver_wrecks
    combat::Config combat_;
    weapons::Config weapons_;                    // [weapons], [combat] weapon_checks (0.2.43 weapon sync)
    weapons::ShotLedger shotLedger_;             // the hit cross-check's shots by session
    std::uint64_t weaponChecks_{};               // cross-check findings logged (the first 20, then one in 50)
    combat::WantedBook wanted_{&combat_};
    combat::HitBudget hitBudget_;
    combat::PoseHistory poseHistory_;            // lag compensation for hits (Config::rewindMs)
    combat::ItemBook items_;
    HomeLookup home_;
    combat::SpawnShield shield_;                 // spawn protection by session
    std::function<bool(const std::string &, int, const std::string &)> ward_;
    combat::TeleportGuard teleport_;             // teleport protection by session
    combat::PvpBook pvp_;                        // PvP protection by character id (0.2.43)
    std::function<bool(const std::string &)> pvpAllowed_;  // the menu policy's "pvp_protection" feature
    std::function<bool(const std::string &)> flightAllowed_;
    std::uint8_t hoverFlags_{}, hoverSpeed_{};
    int hoverMost_{};
    static constexpr Id hoverFallMs = 12000;  // then a hoverbike nobody saw land is taken away
    struct HoverAir { std::string session; msix::gameplay::Location where; Id leftAt{}; };
    mutable std::map<std::string, HoverAir> hoverAir_;  // vehicle_id -> its last hovering sample
    void sendPvp(const std::string &session, const char *why = nullptr);
    std::map<std::string, Id> lastPlayerHit_;    // character -> when another player's hit last landed on it
    std::set<std::string> combatClients_;        // sessions whose client declared "combat-client 1"
    bool runtimeAdmission_ = false;
    bool healthShown_ = false;
    bool openPlaces_ = false;  // [world] open_places: the same open places in every player's game (adapters/larp/open_places.hpp)
    std::map<std::string, Id> lastDamaged_;      // character -> when it last took damage
    std::map<std::string, Id> deadSince_;        // character -> when it died (respawn fallback)
    std::map<std::string, Pose> deathPose_;      // session -> where it died
    std::map<std::string, Pose> respawnTargets_; // session -> where it re-enters after a respawn
    std::map<std::string, Id> wantedReportAt_, hitReportAt_, struckReportAt_, witnessReportAt_, playerMeleeAt_;
    combat::WitnessBook witnessBook_;  // crime witnesses: one raise per criminal and crime per cooldown
    combat::ViolenceLedger violence_;  // crime witnesses: damage and kills the server accepted, by attacker (a killing)
    combat::LootBook loot_;                      // NPC loot by session (server/combat.cpp, "cash-observed")
    NpcApi *npcApi_ = nullptr;                   // shared world v1: the server's NPCs (npcCommand)
    combat::NpcReportLimits npcLimits_;          // npc-* reports: per session and NPC, bursts allowed (server/npc_rate.hpp)
    combat::CashClaims cashClaims_;              // sessions whose wallet rises a resource claims (a robbery's take)
    /// The next wallet report of the session only sets the baseline, and earlier kills allow nothing: death, respawn,
    /// a new body or model, a character switch, the creator, its client declaring itself again.
    void resetLoot(const std::string &session, const char *why);
    /// Dollars of npc-loot grants to the character's cash in the last hour and the last day, from the ledger. False
    /// when the ledger cannot tell (unreadable, or more than one page of lines within the day).
    bool lootTotals(const std::string &character, const std::string &currency, std::int64_t &hour, std::int64_t &day);
    void sendCombat(const std::string &session);  ///< player.combat: what combat is for that player now
    bool arenaDamage(const std::string &victim, const std::string &by, int damage, const char *cause, std::uint32_t weapon = 0);
    void arenaHealth(const std::string &session, int health, int armour);
    GameplayReply arenaObserved(const std::string &session, int permille);
    void arenaCrossed(const std::string &session, bool in);
    void arenaStrike(const std::string &by, const std::string &whom, std::uint32_t weapon, bool melee);
    GameplayReply arenaHitAi(const std::string &session, const Gameplay::VisiblePlayer &whom, combat::HitKind kind, std::uint32_t weapon, int hits);
    GameplayReply arenaStruckByAi(const std::string &session, const Gameplay::VisiblePlayer &by, int permille, int massKg);
    void lookOfAi(const std::string &viewer, const Gameplay::VisiblePlayer &ai, std::set<std::string> &current);
    arena::Service *arenas_ = nullptr;
    std::int64_t armorShare_ = 100;              // [vitals] armor_absorption_percent
    std::uint64_t hitRefusals_ = 0;
    Id nextWantedPass_ = 0, nextRegen_ = 0;
    double streamRadius_ = 400;
    double airRadius_ = 3000;  ///< [vehicles] air_stream_radius_m: planes and helicopters
    unsigned streamIntervalMs_ = 250;
    Id lastStream_ = 0;
};

} // namespace sixm
