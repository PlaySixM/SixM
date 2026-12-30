#pragma once
#include "shared/types.hpp"
#include "shared/vehicle.hpp"
#include "shared/weapon_state.hpp"
#include "shared/player_state.hpp"
#include "shared/power_beam.hpp"
#include "shared/power_state.hpp"
#include <cstdint>
#include <vector>
namespace sixm {
enum class Kind : unsigned char {
    hello = 1,
    welcome,
    accept,
    enter,
    baselineEnd,
    ack,
    ready,
    intent,
    pose,
    leaveScope,
    destroy,
    bye,
    reject,
    // Minor 2, only after gameplayCapability was negotiated:
    login,    // client: session, credential (text)
    command,  // client: session, request, command line (text)
    result,   // server: session, request, status (0 ok), text
    notice,   // server: session, text
    // Before admission, any minor (A009): a status query that does not join.
    info,     // client: request (nonce)
    status,   // server: request, players, capacity, text (JSON: name, description, version, ...)
    // Proximity voice, only after voiceCapability was negotiated (docs/VOICE.md):
    voice,      // client: session, sequence (u32), flags (u8), 0..3 Opus frames
    voiceRelay, // server: session, speaker player and entity, sequence, flags, distance, pan, range, frames
    voiceState, // both: session, player, entity, flags (u8, shared/voice_settings.hpp PlayerFlag), range (u16 dm)
    // Server content (pages a server sends its players), only after contentCapability was negotiated
    // (docs/developers/CLIENT_CONTENT.md). Content is addressed by SHA-256, so a wrong byte is caught.
    fetch,      // client: session, request, offset (u32), text = 64 lower-case hex digits (SHA-256)
    blob,       // server: session, request, status (0 ok), total (u32), offset (u32), bytes (u32 length)
    // Shared pedestrians (0.2.43), only after populationCapability was negotiated. Explicit values, clear of kinds other
    // 0.2.43 branches may add after blob.
    own = 40,          // server: session, entity, generation + tag 14 (grant, role, intent): the session now runs (role 1)
                       // or no longer runs (role 0) a server entity
    ownedSamples = 41, // client: session, count (u8, 1..maxOwnedSamples), samples (OwnedSample, 44 bytes each)
                       // [+ tag 16: pitch, roll (f32) per sample, vehicles]
    claim = 42,        // client (trafficCapability): session, entity, generation, reason (1 entered, 2 hit): the local
                       // player took a server car; the server makes this session its owner (first claim wins)
    carUpdate = 43,    // both (trafficCapability): session, entity, generation, status (flags), text (look). Client: the
                       // owner's read of its car's paint (first report wins). Server: a car's paint and state changed
                       // (status carJacked: its NPC driver was pulled out and flees)
    // Smooth sync E (poseBatchCapability): every pose of the tick for one viewer in one record: session, tick (u32),
    // count (u16), then BatchPose entries (26 bytes, vehicles 32). Lifecycle records (enter, leaveScope, destroy) and
    // poses that carry more than a pose (a name change, a jump, weapons, entering, a vehicle's control) stay as they were.
    poseBatch = 44,
    spotReport = 45    // client (spotCapability): session, count (u8, 1..maxSpotReports), spots (kind u8, x, y, z, heading
                       // f32, server frame): places near the local player where the game puts people and cars
};
// insecure (A011): the server requires TLS for joining; plain connections may only ask for status.
// closing (0.2.41.1): the server is stopping (a restart or an update); the reject's tag 8 carries the operator's
// sentence for the players ("Server restarting for an update, reconnect in a minute"). Older clients show tag 8 as is.
enum class Reason : Id { version = 1, capability, inventory, phase, malformed, timeout, capacity, kicked, insecure, closing };
constexpr Id majorVersion = 1, minorVersion = 2, markerCapability = 1, gameplayCapability = 2, emptyInventory = 0;
constexpr size_t maxText = 4096;  // bytes of UTF-8 in login, command, result and notice records
inline constexpr Id spatialCapability = 4; // Optional tagged fields in protocol 1.2
inline constexpr Id playerTagCapability = 8;
inline constexpr Id jumpCapability = 16;
inline constexpr Id spawnTargetCapability = 128; // Shared-frame placement and observed pose before admission.
inline constexpr Id runtimeReadyCapability = 32; // Character admission on a shared frame (minor 2).
// C013: networked vehicles as world entities (needs spatialCapability). TLV tag 5 carries a
// vehicle transform (intent: a driver's full sample; enter/pose: orientation and velocity),
// tag 6 a vehicle's identity on enter (model key, spawn generation), tag 7 the control grant
// a driver names in its samples (only to the session that controls the vehicle).
inline constexpr Id vehicleCapability = 64;
// Proximity voice: the client sends Opus frames, the server relays them to players in range
// (scope and distance) with the distance and direction; see docs/VOICE.md.
inline constexpr Id voiceCapability = 256;
inline constexpr size_t maxVoiceFrames = 3;        // Opus frames in one voice record
inline constexpr size_t maxVoiceFrameBytes = 400;  // 20 ms at 160 kbit/s; SixM sends about 60
// Server content: the client asks for content by hash (fetch), the server answers with one piece of
// it (blob). One blob carries at most maxBlobBytes; a file is fetched piece by piece by offset.
inline constexpr Id contentCapability = 512;
// 0.2.39 clients: they read the creator's appearance catalogue (etag 9d40d88f7d11326f) and report the person they
// play. A server using that catalogue requires it (--require-caps sixm-0.2.39) so an older client is refused with a
// clear reason instead of waiting for an appearance report it can never send.
inline constexpr Id lookCapability = 1024;
// 0.2.41.3: the client may ask for its avatar to be taken where its game put it at once (a teleport, a door), with the
// gameplay command "relocate" (shared/relocation.hpp). Needs gameplay and the spatial frame. Older servers never grant
// it, so a newer client never sends the command there.
inline constexpr Id relocationCapability = 2048;
// 0.2.42: movement intents up to fastMotionLimit units (10 m/s each) instead of one, for a player the game moves faster
// than 10 m/s on its own (a car, bike or boat the server does not know about, a long fall). With unit intents the
// server's position fell behind at once and caught up only by a relocation every 3 s: everyone else saw the player
// crawl at 10 m/s and jump 30-85 m (live server 2026-12-16: 1559 relocations in 3 h, one player 729). It grants no
// movement a relocation does not already allow. Needs gameplay and the spatial frame; older servers never grant it, so
// a newer client keeps unit intents there.
inline constexpr Id fastMotionCapability = 4096;
// 0.2.43 weapon sync: TLV tag 12 carries a
// WeaponState (13 bytes) on intent (the shooter's own), enter and pose (another player's, as the server checked it). Needs
// gameplay and the spatial frame. Older servers never grant it (nothing is sent); an older viewer is never sent the tag
// (and would skip it as an unknown tag). Bits 8192, 16384 (smooth sync), 32768 (vehicle appearance) and 65536 (street
// cars) are reserved by parallel work. Tag 11 is reserved for the smooth-sync player sample; a merge may renumber 12.
inline constexpr Id weaponCapability = 131072;
inline constexpr std::uint8_t weaponTag = 12;
inline constexpr float fastMotionLimit = 6.f;  ///< 60 m/s; the server may grant less (--fast-motion-mps)
// 0.2.43 starter weapons (server/starter_weapons.hpp, adapters/larp/starter_weapons.hpp): the server sends the session's
// own client the notice player.starter_weapons {serial, reason, weapons} on activation and after each respawn
// (gameplay.toml [spawn] starter_weapons); the game gives each weapon the player does not own. Nothing else on the wire
// changes. Older servers never grant it (no notice); older clients never ask for it (the server sends them nothing).
// Bit 1<<44, clear of every bit in use or reserved by parallel work (up to 1<<23, 1<<27..1<<30, 1<<40/1<<41, 1<<63, and
// the robbery-sync bit, which is to stay below 1<<44).
inline constexpr Id starterWeaponsCapability = Id(1) << 44;
// 0.2.43: every player sees a SixM car in the same paint (server/vehicle_looks.hpp, shared/vehicle_look.hpp). The server
// sends the notice vehicle.look {vehicle_id, generation, entity, rev, look} when a car with a look enters the session's
// stream and when its look changes, and vehicle.state carries look_rev; the client reports what its game reads with the
// command "vehicle-look <entity> <generation> <look>". Needs gameplay and vehicles. Older servers never grant it (a newer
// client then sends no reports); older clients never ask for it (the server sends them neither notice nor look_rev).
// 8192 and 16384 are reserved for smooth sync (player samples, compact pose batch).
inline constexpr Id vehicleLookCapability = 32768;
// 0.2.43 shared pedestrians: the server decides the
// pedestrians, the nearest player's game runs each (enter + tag 14 role 1, or own), everyone else gets enter (tag 13:
// kind, model, look, generation) / pose / leaveScope / destroy as for players; owners answer with ownedSamples. Needs
// gameplay and the spatial frame. A client without it is never sent NPC records and keeps its own pedestrians.
inline constexpr Id populationCapability = 262144;
inline constexpr size_t maxOwnedSamples = 32;
// 0.2.43 shared traffic and parked cars: with
// populationCapability, the server also sends NPC cars (tag 13 kind 6) and parked cars (kind 7): enter/pose carry tag 5
// (pitch, roll, velocity), enter/own tag 15 (paint look, driver model + outfit); the owner gets tag 14 with intent 2
// (drive_wander: cruise m/s + style, 18 bytes); owners send ownedSamples with tag 16 (pitch, roll) and claim records.
// A client without it is never sent cars and keeps its own traffic.
inline constexpr Id trafficCapability = 524288;
// 0.2.43 fix (empty world): with populationCapability, the client reports where its game puts people and cars near the
// local player (pavement from the game's own safe-coordinate search, road lanes with their direction from the vehicle
// node graph, kerbs from the side of the road), so the server's population appears wherever a player is, not only
// where players walked or drove before (server/population_world.hpp spots()). Older servers never grant it (the client
// then sends no spotReport, which they would refuse as an unknown kind).
inline constexpr Id spotCapability = 2097152;
// 0.2.43 shared robbery world state (shared/robbery_world.hpp, server/robbery_world.hpp): the server sends robbery.world
// (the fixture catalogue) and robbery.site (a place's broken cases, taken loot, open vault doors, charges, by interest)
// notices, and takes "robbery-fixture" reports from the robbing player's game. Needs gameplay and the spatial frame.
// Older servers never grant it (the client then reports nothing and applies nothing); older clients never ask for it (the
// server sends them neither notice and refuses their reports). Bit 1<<24: 1<<23 is the police bit (fix/0243-review),
// 1<<27..1<<30, 1<<40, 1<<41, 1<<44 (starter weapons) and 1<<63 are taken by parallel branches.
inline constexpr Id robberyWorldCapability = Id(1) << 24;
// 0.2.43 teleport prewarm (shared/prewarm.hpp, server/population_world.hpp arrive()): with populationCapability, the client
// sends the gameplay command "prewarm <frame> <epoch> <x> <y> <z> <heading>" the moment its game puts the player
// somewhere new (a teleport, a respawn, a door, the join) and holds the screen dark until the server's people and cars
// there were created (or 6 s); the server fills that area at once and counts the player's own view out meanwhile.
// Older servers never grant it (the client sends nothing and holds no curtain for population); older clients never ask
// (the server still fills an arrival quickly, with every view rule). Bit 1<<25: clear of 1<<22..1<<24, 1<<27..1<<30,
// 1<<40/1<<41 (feature/custom-content), 1<<44 and 1<<63.
inline constexpr Id prewarmCapability = Id(1) << 25;
inline constexpr size_t maxSpotReports = 48;
inline constexpr std::uint8_t spotSidewalk = 1, spotRoad = 2, spotKerb = 3;
/// One spotReport entry: a place near the reporting player (server frame); heading (degrees, the pose convention) is the
/// lane's direction for roads and kerbs, 0 for pavement.
struct SpotReport {
    std::uint8_t kind{};
    float x{}, y{}, z{}, heading{};
};
// ---- Smooth sync ----------------------------------
// B: the client's movement intents carry the game's own position and velocity (tag 11, 28 bytes: x, y, z, heading, vx,
// vy, vz), about 30 a second; the server takes the position when the move fits the speed envelope (World::sample), so
// its position of the player is the game's, not integrated velocity. Enter and pose records of players to a viewer with
// the bit carry tag 11 too (12 bytes: vx, vy, vz), so the viewer draws a curve through the velocities (client/replicas).
// Needs the spatial frame. Older servers never grant it (the client keeps velocity intents); older viewers are never
// sent the tag (and would skip it as an unknown tag).
inline constexpr Id playerSampleCapability = 8192;
inline constexpr std::uint8_t playerSampleTag = 11;
// E: compact pose batches (Kind::poseBatch). Granted only with playerSampleCapability (a batch carries velocities).
inline constexpr Id poseBatchCapability = 16384;
// D: per-viewer send rates from distance and speed within a byte budget (server/entity_registry.hpp Scheduler::pickDue)
// instead of 10 Hz snapshots plus the nearest at the tick rate, and a wider player interest (150/175 m, nearest 31).
// Granted only with playerSampleCapability (a viewer that reckons with velocities between uneven samples).
inline constexpr Id adaptiveRateCapability = 1048576;
inline constexpr Id smoothSyncCapabilities = playerSampleCapability | poseBatchCapability | adaptiveRateCapability;
// 0.2.44 player states (shared/player_state.hpp, server/player_states.hpp): TLV tag 19 carries a PlayerState (34 bytes) on
// intent (the player's own: posture, scenario, carry link) and on enter and pose of a player (as the server checked it, its
// age included). Needs gameplay and the spatial frame. Older servers never grant it (nothing is sent); older viewers are
// never sent the tag (and would skip it as an unknown tag). Bit 1<<22: 1<<27..1<<30 and 1<<63 are reserved by unmerged
// branches (feature/shared-world-v1, feature/chat-money-lights), 65536 by street cars.
inline constexpr Id playerStateCapability = Id(1) << 22;
inline constexpr Id downedCapability = Id(1) << 45; // native injury handling, opt-in roleplay
// 0.2.46 msix.interact (server/interact.hpp): the client's game draws the press-E prompts a server's resources show
// (notices sixm.interact.show / hide / react) and reports a press with the UI method sixm.interact.use. Needs gameplay.
// Older servers never grant it; older clients never ask, and a resource hears that (interact.show answers false).
inline constexpr Id interactCapability = Id(1) << 46;
// Skyhook hoverbikes ([hoverbike] enabled; shared/hoverbike.hpp, docs/developers/HOVERBIKE.md): the client's game flies them
// with the hover model, shows other players' (tag 25), and understands the rocket notices (sixm.hover.*). Never granted
// while the server has them off. An older client keeps the simple flight of tags 20-22 and is sent none of this.
// (1<<47 and tags 23 and 24 belong to the unmerged powers branch.)
inline constexpr Id hoverbikeCapability = Id(1) << 48;
// Powers, after 0.2.46 (shared/power_state.hpp, server/powers.hpp): TLV tag 23 carries a PowerState (8 bytes) on intent (the
// player's own: flying, a super jump) and on enter and pose of a player (as the server checked it, its age included). Granted
// only by a server with [powers] enabled, with gameplay and the spatial frame; nobody else is ever sent the tag.
inline constexpr Id powersCapability = Id(1) << 47;
// The hexlord's powers (shared/hex_power.hpp, server/hex_powers.hpp): bolt, ward, cage, gate, storm, banish. The command "hex-use" and the
// notices sixm.hex.*; no tag. Granted only together with powersCapability. Without it a client is told nothing of them, is
// never granted one, and is not hit by a bolt: its game could not show it.
inline constexpr Id hexCapability = Id(1) << 50;
// SixM Arcade (shared/arena_wire.hpp, server/arena_service.hpp, docs/developers/ARENA.md): the client's game builds and moves
// an arena's stage and carries out what the server says there (notice sixm.arena, commands "arena-use ..."). Granted only
// while [arena] is on, with gameplay and the spatial frame. Without it a player is never sent into an arena and hears nothing.
inline constexpr Id arenaCapability = Id(1) << 49;
// Voice channels and calls (server/voice_channels.hpp, docs/developers/VOICE_CHANNELS.md), with voiceCapability on a server with
// gameplay: the client's radio key sends voice records with voiceRadio, its own voiceState says whether that key speaks into a
// channel (voice::radio), and relayed records with voiceRadio are heard without distance. An older client never asks: it is in
// no channel and no call, is sent none of this, and hears and speaks to people nearby as before. An older server never grants it.
inline constexpr Id voiceChannelCapability = Id(1) << 51;
// 0.2.43 review fix 6: the server runs police of its own ([population.police] enabled; server/police.hpp). Granted only with
// populationCapability. The client tells its game module (WorldEntitiesV1::serverPolice), which then switches the game's
// own random cops and dispatch off while the strict gate is on; without it (police off, an older server) the game's own
// police stay, so a wanted player is never left without police. Nothing on the wire changes.
inline constexpr Id policeCapability = Id(1) << 23;
// People who drive for a server's script (msix.npcs.spawn with vehicle, server/npc_drivers.hpp): cars of the shared traffic's
// kind (tag 13 kind 6) with tag 27, the script's order for the driver. Granted only while [population] drivers is above 0,
// with or without trafficCapability; alone it leaves the game's own traffic as it is. A client without it is never sent
// one of these cars and never runs one. (1 << 51 belongs to other work.)
inline constexpr Id npcDriverCapability = Id(1) << 52;
/// Tag 11: a player's position and velocity (intent), or its velocity (enter, pose). Server frame, metres, m/s.
struct PlayerSample {
    Pose pose{};
    Velocity velocity{};
};
inline bool valid(const Velocity &v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::hypot(v.x, v.y, v.z) <= 1000.f;
}
inline bool valid(const PlayerSample &s) {
    return std::isfinite(s.pose.x) && std::isfinite(s.pose.y) && std::isfinite(s.pose.z) && std::isfinite(s.pose.heading) &&
           std::abs(s.pose.x) < 1e7f && std::abs(s.pose.y) < 1e7f && std::abs(s.pose.z) < 1e7f && std::abs(s.pose.heading) <= 360.f &&
           valid(s.velocity);
}
/// One entry of a pose batch. On the wire: entity (u32), generation (u8: the low byte of the viewer's visibility
/// generation), flags (u8), x, y, z (f32), heading (i16, 360/65536 degrees), velocity (3 x i16, cm/s); with
/// batchVehicle also pitch, roll (i16, 360/65536 degrees) and yaw rate (i16, 1/40 degree per second).
struct BatchPose {
    Id entity{};
    std::uint8_t generation{}, flags{};
    Pose pose{};
    Velocity velocity{};
    float pitch{}, roll{}, yawRate{};
};
inline constexpr std::uint8_t batchTeleport = 1, batchVehicle = 2;
inline constexpr std::size_t maxBatchPoses = 1024;
inline constexpr std::size_t batchPoseBytes = 26, batchVehicleBytes = 32;
/// Whether a pose fits a batch entry (else it goes as a pose record): entity under 2^32, speeds within +-327 m/s.
inline bool batchable(Id entity, const Velocity &v) {
    return entity && entity <= 0xFFFFFFFFull && std::abs(v.x) < 327.f && std::abs(v.y) < 327.f && std::abs(v.z) < 327.f;
}
inline constexpr std::uint8_t entityPed = 5, entityNpcVehicle = 6, entityParkedVehicle = 7;
/// 0.2.43 police (server/police.hpp): an officer on tag 13 (a police car goes as entityNpcVehicle, driver officer in tag 15).
inline constexpr std::uint8_t entityPolicePed = 8;
inline constexpr std::uint8_t intentWander = 1, intentDriveWander = 2;
/// A police car's owner (its wanted player's game): the driver chases the local player (tag 14 of 10 bytes). Peds' intents
/// 3..7 are shared/npc_behaviour.hpp's.
inline constexpr std::uint8_t intentDriveChase = 8;
/// A script's driver (npcDriverCapability): the owner's driver follows tag 27 (tag 14 of 10 bytes).
inline constexpr std::uint8_t intentDriveOrder = 9;
inline constexpr std::uint8_t claimEntered = 1, claimHit = 2;
inline constexpr size_t maxDressLook = 1200;  // vlook::maxText (shared/vehicle_look.hpp)
inline constexpr Id carJacked = 1;  // carUpdate status flag
inline constexpr Id carWrecked = 2; // ...client -> server only (npcDriverCapability): a script's car it runs is wrecked
/// Tag 17 on intent (the player's own, client -> server) and on enter/pose of a player (server -> viewers with
/// trafficCapability): the player is getting into, jacking, sitting in or getting out of a shared car (0.2.43).
struct EnteringState {
    Id car{};                 ///< wire entity of the car (server car or player car); 0: none
    std::int8_t seat{-2};     ///< native seat (-1 driver, 0.. passengers)
    std::uint8_t flags{};     ///< enteringEntering | enteringJacking | enteringExiting | enteringSeated
    bool operator==(const EnteringState &) const = default;
};
inline constexpr std::uint8_t enteringEntering = 1, enteringJacking = 2, enteringExiting = 4, enteringSeated = 8;
// Server-sent game content (docs/developers/STREAM_CONTENT.md): sounds, textures and
// models a server's resources send (resource.toml [client] stream), offered in the content.stream event and fetched with
// the content records, so it needs contentCapability too. Granted only while the server's gameplay.toml [stream] is on.
// Bits 40-41, clear of what other branches use (8192, 16384, 1048576 smooth sync; 1048576 spot; 1<<27..1<<30 shared world;
// 1<<63 vehicle lights). An older client never asks and never sees the event; an older server never grants it.
inline constexpr Id streamCapability = Id(1) << 40;
// Server sounds (stage 1a): the client plays the server's sounds in its own mixer when told by the stream.sound notice
// (Lua msix.sound.*). Needs streamCapability and the client's voice output.
inline constexpr Id streamSoundCapability = Id(1) << 41;
inline constexpr size_t maxBlobBytes = 60000;          // fits one 64 KiB frame with the header
inline constexpr std::uint32_t maxContentFile = 4u << 20; // a single file, and a resource's pages together
// Shared world v1 (feature/shared-world-v1). Bits and the
// tag are taken from the top of the free range (below 2^31, so they stay exact wherever a capability set passes through
// 32-bit or JSON code), clear of the bits parallel work takes from the bottom (1048576 up). Each needs
// populationCapability; a server grants each only while its switch is on, an older client never asks, an older server
// never grants (and an older reader skips tag 254 as an unknown tag).
//   npcCombatCapability   [population.combat]: NPCs a player fights move to that player's game (gameplay command
//                         "npc-engage"), a second attacker's hits go through the server ("npc-hit", forwarded to the
//                         owner as the notice npc.hit), the owner reports ragdoll/down/dead ("npc-body"), bodies stay
//                         for everyone and go together, loot counts once per entity. NPCs are not invincible then.
//   npcHandoverCapability the new owner of an NPC gets tag 254 (the last accepted sample: position, heading, velocity)
//                         on its `own` record, so its game turns the copy it already shows into the owned NPC in place.
//   robberyClerkCapability the robber's game adopts the store's own clerk ("npc-adopt"): every capable game shows that
//                         clerk (tag 13 kind 9, tag 18 arg = the robbery site hash) and hides its own clerk there.
//   crewDispatchCapability the notice police.crew {crew, stars, dispatch_off}: the other players wanted with this one
//                         (several suspects on one wanted episode) and whether the game's own dispatch goes off (the
//                         server's police serve this player).
inline constexpr Id npcCombatCapability = Id(1) << 30;     // 1073741824
inline constexpr Id npcHandoverCapability = Id(1) << 29;   // 536870912
inline constexpr Id robberyClerkCapability = Id(1) << 28;  // 268435456
inline constexpr Id crewDispatchCapability = Id(1) << 27;  // 134217728
inline constexpr std::uint8_t handoverTag = 254;
inline constexpr std::uint16_t handoverBytes = 28;
/// Tag 13 kind of a robbery clerk the robber's game adopted (robberyClerkCapability only).
inline constexpr std::uint8_t entityAdoptedPed = 9;
/// Tag 254 on own (role 1): where the entity is and how it moves, as the server last accepted it (server frame).
struct Handover {
    float x{}, y{}, z{}, heading{};
    float vx{}, vy{}, vz{};
};
/// Tag 13 on enter (and own): what a server entity that is not a player is.
struct EntityIdentity {
    std::uint8_t kind{};        ///< 5: NPC pedestrian (shared/world_entities_channel.hpp WorldEntityV1::kindNpcPed)
    std::uint64_t model{};
    std::uint32_t look{};       ///< outfit index
    std::uint32_t generation{}; ///< spawn generation (a re-created entity has a newer one)
};
/// Tag 14 on enter or own (only to the owner, or to the old owner with role 0): the grant its samples must name.
struct Ownership {
    Id grant{};
    std::uint8_t role{};    ///< 1 owner, 0 released
    std::uint8_t intent{};  ///< 1 wander, 2 drive_wander (cruise, style follow: tag 14 is 18 bytes then)
    float cruise{};         ///< drive_wander: m/s
    std::uint32_t style{};  ///< drive_wander: the game's driving style flags
};
/// Tag 27 on enter or own of a script's driven car (npcDriverCapability): what its driver does now. Everyone who sees the
/// car gets it with the enter; only the owner's game acts on it. Server frame.
inline constexpr std::uint8_t driveOrderTag = 27;
inline constexpr std::uint16_t driveOrderBytes = 18;
struct DriveOrder {
    enum : std::uint8_t { stop, to, wander, count };
    std::uint8_t order{};
    std::uint8_t style{};     ///< drive::Style (shared/drive_style.hpp)
    float speed{};            ///< m/s
    float x{}, y{}, z{};      ///< to: where
    bool operator==(const DriveOrder &) const = default;
};
/// Tag 15 on enter or own of a car (kinds 6, 7): what the server chose besides the model.
struct EntityDress {
    std::uint64_t driverModel{};   ///< 0: no driver
    std::uint32_t driverOutfit{};  ///< outfit index of the driver model
    std::string look;              ///< canonical vehicle look (shared/vehicle_look.hpp), "" = the game's own paint
};
/// Tag 18 on enter, pose or own (0.2.43 police and sites, part of populationCapability; shared/npc_behaviour.hpp): what an
/// NPC does and the state every game applies. Sent with the enter and again (on a pose) when it changes. Older
/// readers skip it (an unknown tag).
inline constexpr std::uint8_t npcBehaviourTag = 18;  // 12 weapons, 13 identity, 14 owner, 15 car dress, 16 attitude, 17 entering
inline constexpr std::uint16_t npcBehaviourBytes = 22;
struct NpcBehaviour {
    std::uint8_t behaviour{};  ///< npcb::Behaviour (the owner's task; 3 chase)
    std::uint8_t state{};      ///< npcb::State (0 normal, 1 hands up, 2 cower, 3 flee, 4 dead)
    std::uint32_t arg{};       ///< scenario hash, wander radius (m)
    Id link{};                 ///< a police officer: the entity of the car it sits in (0: on foot)
    Id target{};               ///< chase: the entity of the player it chases
};
/// One entry of an ownedSamples record: an owned entity's pose in the server frame, naming its grant.
struct OwnedSample {
    Id entity{}, grant{};
    float x{}, y{}, z{}, heading{}, vx{}, vy{}, vz{};
    float pitch{}, roll{};  ///< degrees, only on the wire with tag 16 (Message::ownedAttitude)
};
enum VoiceFlag : std::uint8_t {
    voiceEnd = 1,    // the last record of a talk spurt
    voiceRadio = 2,  // voiceChannelCapability. voice: said with the radio key; voiceRelay: by a channel or a call, no distance
};
struct Message {
    Kind kind{};
    Id major{}, minor{}, minMinor{}, caps{}, inventory{}, world{}, session{}, player{}, entity{},
        grant{}, tick{}, hz{}, generation{}, sequence{}, stamp{}, reason{}, teleport{}, request{}, status{}, players{},
        capacity{};
    Id frameId{}, frameEpoch{}, jump{};
    // C013 vehicle extensions: `vehicle` is meaningful only when hasVehicle.
    bool hasVehicle{};
    VehicleSample vehicle{};
    Id vehicleModel{}, vehicleSpawn{}, vehicleControl{};
    std::uint8_t flightSpeed{};  ///< Optional tag 20, driver only. Zero means no flight assist.
    bool hasFlightState{};       ///< Tag 21. Observer poses without it retain the last state in this generation.
    // Optional empty tag 22 marks active boost on a flying tag 21. A fresh
    // tag 21 without tag 22 clears boost, including updates from older pilots.
    // Skyhook (hoverbikeCapability). Tag 25, one byte with a flying tag 21: vehicle.hover. Tag 26, one byte, driver only:
    // what the server allows this rider (hover::Grant flags), beside the speed of tag 20.
    std::uint8_t hoverGrant{};
    bool vehicleReleased{};      ///< Server routing only. A full pose with no grant releases the previous driver.
    // Weapon sync (weaponCapability, tag 12): `weapon` is meaningful only when hasWeapon.
    bool hasWeapon{};
    WeaponState weapon{};
    std::string text;
    std::string playerName;
    // A014, optional tag 8 on hello (the client's compatibility host profile) and on reject
    // (which requirement failed). Printable ASCII, 1..256 bytes. See shared/host_profile.hpp.
    std::string compat;
    // 0.2.41.1, optional tag 10 on hello: the client's SixM release ("0.2.41.1"; digits and dots, 1..32 bytes).
    // A server with a minimum client version refuses an older or unnamed release (Reason::version) with a
    // sentence in tag 8. Older servers skip the tag.
    std::string release;
    Pose position{};
    Motion motion{};
    // Voice records (voice, voiceRelay, voiceState); `sequence`, `player` and `entity` above
    // carry the frame sequence and the speaker.
    std::vector<Bytes> voiceFrames;
    std::uint8_t voiceFlags{};    // voice/voiceRelay: VoiceFlag; voiceState: PlayerFlag
    std::uint16_t voiceDistance{}; // decimetres from the listener to the speaker
    std::int8_t voicePan{};        // -100 (left) .. 100 (right), relative to the listener's heading
    std::uint16_t voiceRange{};    // decimetres: the speaker's hearing range
    // Content records (fetch, blob): `request` and `status` above; `text` is the hash on fetch.
    std::uint32_t offset{}, total{};
    Bytes blob;
    // Shared pedestrians (populationCapability): tag 13, tag 14, ownedSamples entries.
    bool hasIdentity{};
    EntityIdentity identity{};
    bool hasOwnership{};
    Ownership ownership{};
    std::vector<OwnedSample> owned;
    bool hasBehaviour{};       // tag 18
    NpcBehaviour behaviour{};
    // Shared traffic (trafficCapability): tag 15 on enter/own of a car, tag 16 on ownedSamples.
    bool hasDress{};
    EntityDress dress{};
    bool ownedAttitude{};
    bool hasDriveOrder{};      // tag 27
    DriveOrder driveOrder{};
    bool hasEntering{};
    EnteringState entering{};
    std::vector<SpotReport> spots;  // spotReport (spotCapability)
    // Smooth sync: tag 11 (playerSampleCapability) and pose batches (poseBatchCapability).
    bool hasPlayerSample{};
    PlayerSample playerSample{};
    std::vector<BatchPose> batch;
    // Player states (playerStateCapability, tag 19): `playerState` is meaningful only when hasPlayerState.
    bool hasPlayerState{};
    PlayerState playerState{};
    // Powers (powersCapability, tag 23): `powerState` is meaningful only when hasPowerState.
    bool hasPowerState{};
    PowerState powerState{};
    // Where that player's heat vision goes (powersCapability, tag 24), on every record while it is on.
    bool hasPowerAim{};
    PowerAim powerAim{};
    bool hasHandover{};        // tag 254 on own role 1 (npcHandoverCapability)
    Handover handover{};
};
Bytes encode(Message m);
Message decode(const Bytes &bytes);
Reason incompatibility(const Message &hello);
/// A release as hello tag 10 carries it: 1..32 bytes of digits and dots, starting and ending with a digit.
bool validRelease(const std::string &release);
} // namespace sixm
