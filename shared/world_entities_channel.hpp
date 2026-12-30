#pragma once
// Shared pedestrians (0.2.43): the two game channels between
// the client (network side, piece B) and the game module (piece C). Both mappings are created by the client
// (RecordChannel::openReceiver) and opened by the game (HeldChannel); the names follow the RecordChannel pattern:
// `Local\SixM.Larp.<channelName>.v1.<pid>` plus `.Lock`. `layout` must equal sizeof the record on both sides, or
// the reader ignores the record (a client and a game module of different releases never misread each other).
#include <array>
#include <cstdint>
#include <type_traits>

namespace sixm {

/// One server-decided entity the game must show (role replica) or run (role owner).
struct WorldEntityV1 {
    static constexpr std::uint8_t kindNpcPed = 5;
    /// 0.2.43 police (server/police.hpp): officers (the wire's entityPolicePed). Police cars travel in SixMWorldVehiclesV1
    /// as NPC cars (traffic's path); an officer riding in one names it in `link`.
    static constexpr std::uint8_t kindPolicePed = 8;
    static constexpr std::uint8_t roleReplica = 0, roleOwner = 1;
    /// shared/npc_behaviour.hpp npcb::Behaviour (1 wander, 3 chase, 4 stand, 5 scenario, 6 guard, 7 wander in arg metres;
    /// 2 is traffic's drive-wander, never an NPC ped's).
    static constexpr std::uint8_t intentNone = 0, intentWander = 1, intentChase = 3, intentStand = 4, intentScenario = 5,
                                  intentGuard = 6, intentWanderArea = 7;
    std::uint64_t entity{};      ///< server entity id (World::allocate space, shared with players)
    std::uint32_t generation{};  ///< bumps when the server re-creates the entity under the same id
    std::uint8_t kind{};         ///< kindNpcPed
    std::uint8_t role{};         ///< roleReplica / roleOwner (v0: a change is delete + re-create in the game)
    std::uint8_t intent{};       ///< owner: intentWander -> TASK_WANDER_STANDARD (others: see intent*). A copy: 0, or what
                                 ///< a person with a post is there for (0.2.48; no task comes from it)
    std::uint8_t state{};        ///< 0.2.43 (was padding): npcb::State every game applies (0 normal, 1 hands up, 2 cower,
                                 ///< 3 flee, 4 dead); an older game module ignores it
    std::uint64_t model{};       ///< the 64-bit model key player replicas use (creator_catalogue.hpp)
    std::uint32_t look{};        ///< outfit index for model_looks.hpp
    std::uint32_t arg{};         ///< 0.2.43 (was padding): scenario hash / wander radius (m) of the intent
    std::uint64_t grant{};       ///< owner grant; the game echoes it in OwnedReportV1 (old grants are refused)
    float x{}, y{}, z{}, heading{};  ///< the game's native frame (PlacementConfig::native); heading = native radians in degrees
    float vx{}, vy{}, vz{};          ///< native units per second (PlacementConfig::nativeMotion)
    std::uint32_t link{};        ///< 0.2.43 (was padding): a police officer's car (low 32 bits of its entity; 0: on foot)
    std::uint64_t poseUs{};      ///< when the client presented this pose (QPC microseconds); 0: not known
};
static_assert(std::is_trivially_copyable_v<WorldEntityV1> && std::is_standard_layout_v<WorldEntityV1>);
static_assert(sizeof(WorldEntityV1) == 80, "explicit padding only");

/// Client -> game, rewritten on every presentation pass while the client is in a session.
struct WorldEntitiesV1 {
    static constexpr auto channelName = L"SixMWorldEntitiesV1";
    static constexpr std::uint32_t capacity = 64;
    std::uint32_t layout{sizeof(WorldEntitiesV1)};
    std::uint32_t count{};       ///< valid entries
    std::uint64_t epoch{};       ///< session epoch; a new value means "a new session, drop everything"
    std::uint8_t suppressPeds{}; ///< population gate: ped + scenario ped density 0 every frame, one CLEAR_AREA 120 m on rise
    /// 0.2.43 review fix 6 (was padding): 1 while the server runs police of its own ([population.police] on: policeCapability
    /// granted). 0 (an older client, or police off): the game's own random cops and dispatch stay on, and the sweep keeps
    /// the game's own cops, so a wanted player still meets police. An older game module ignores it.
    std::uint8_t serverPolice{};
    std::uint8_t pad[6]{};
    std::uint64_t writtenUs{};   ///< QPC microseconds of this write (a stale record means the client stopped)
    std::array<WorldEntityV1, capacity> entries{};
    bool valid() const { return layout == sizeof(WorldEntitiesV1) && count <= capacity; }
};
static_assert(std::is_trivially_copyable_v<WorldEntitiesV1> && std::is_standard_layout_v<WorldEntitiesV1>);
static_assert(sizeof(WorldEntitiesV1) == 32 + 64 * 80);

/// One owned entity's state as the game reads it (every 50 ms) and reports it (5 Hz), in the game's native frame (as
/// WorldEntityV1); the client turns it back with PlacementConfig::server(x, y, z, -heading).
struct OwnedEntityReportV1 {
    std::uint64_t entity{};
    std::uint64_t grant{};       ///< the grant the game was given for this entity
    float x{}, y{}, z{}, heading{};
    float vx{}, vy{}, vz{};
    std::uint8_t created{};      ///< 1: the game created the ped and it is running
    std::uint8_t failed{};       ///< 1: creation failed (the server may re-order elsewhere)
    std::uint8_t pad[2]{};
};
static_assert(std::is_trivially_copyable_v<OwnedEntityReportV1> && sizeof(OwnedEntityReportV1) == 48);

/// Game -> client: the owned entities' poses. The game bumps `sequence` on each write; the client sends a new
/// ownedSamples record when it changes (at most 5 Hz).
struct OwnedReportV1 {
    static constexpr auto channelName = L"SixMOwnedReportV1";
    static constexpr std::uint32_t capacity = 32;
    std::uint32_t layout{sizeof(OwnedReportV1)};
    std::uint32_t count{};
    std::uint64_t sequence{};
    std::array<OwnedEntityReportV1, capacity> entries{};
    bool valid() const { return layout == sizeof(OwnedReportV1) && count <= capacity; }
};
static_assert(std::is_trivially_copyable_v<OwnedReportV1> && sizeof(OwnedReportV1) == 16 + 32 * 48);

/// 0.2.43 fix (empty world): one place near the local player where the game puts people or cars, in the game's native
/// frame (as OwnedEntityReportV1): kind 1 pavement (heading 0), 2 a road lane, 3 a kerb (heading: the lane's direction,
/// native heading in degrees). The client turns it back with PlacementConfig::server(x, y, z, -heading).
struct SpotV1 {
    std::uint8_t kind{};
    std::uint8_t pad[3]{};
    float x{}, y{}, z{}, heading{};
};
static_assert(std::is_trivially_copyable_v<SpotV1> && sizeof(SpotV1) == 20);

/// Game -> client (the client creates it only once the server granted spotCapability): the places the game found since
/// the last write. The game bumps `sequence` on each write (about once a second); the client sends a spotReport.
struct SpotReportV1 {
    static constexpr auto channelName = L"SixMSpotReportV1";
    static constexpr std::uint32_t capacity = 48;
    std::uint32_t layout{sizeof(SpotReportV1)};
    std::uint32_t count{};
    std::uint64_t sequence{};
    std::array<SpotV1, capacity> entries{};
    bool valid() const { return layout == sizeof(SpotReportV1) && count <= capacity; }
};
static_assert(std::is_trivially_copyable_v<SpotReportV1> && sizeof(SpotReportV1) == 16 + 48 * 20);

} // namespace sixm
