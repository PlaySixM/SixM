#pragma once
// Shared world v1 (feature/shared-world-v1): the game channels of NPC combat, adopted robbery clerks and crew dispatch,
// siblings of SixMWorldEntitiesV1 / SixMOwnedReportV1 (shared/world_entities_channel.hpp, which stay as they are, so a
// client and a game module of 0.2.43 keep working with either side of this one). Created by the client
// (RecordChannel::openReceiver), opened by the game (HeldChannel); `layout` must equal sizeof the record on both sides,
// or the reader ignores it.
//   SixMNpcCombatV1  client -> game, every presentation pass: what the server granted (flags), the hits other players
//                    landed on NPCs this game runs (npc.hit, a ring of the newest 16 by serial), the local player's
//                    entity (a killer the game names), and the crew dispatch view (police.crew).
//   SixMNpcEventsV1  game -> client: a ring of the newest 32 events by serial: engage (the local player aims at, shoots
//                    or swings at an NPC copy), hit (its hits on a copy), body (what the engine did to an NPC this game
//                    runs), adopt / release (the robbery clerk the robber's game took). The client turns each into a
//                    gameplay command (npc-engage, npc-hit, npc-body, npc-adopt, npc-release).
// Positions are in the game's native frame, headings in degrees (as WorldEntityV1).
#include <array>
#include <cstdint>
#include <type_traits>

namespace sixm {

struct NpcHitV1 {
    std::uint64_t entity{};    ///< the NPC (server entity) this game runs
    std::uint64_t attacker{};  ///< the attacker's player entity
    std::uint32_t serial{};    ///< 1, 2, ... per client session
    std::uint32_t weapon{};
    std::int32_t damage{};     ///< server damage points
    std::uint8_t melee{};      ///< 1: a swing, 0: a firearm
    std::uint8_t pad[3]{};
};
static_assert(std::is_trivially_copyable_v<NpcHitV1> && sizeof(NpcHitV1) == 32);

struct NpcCombatV1 {
    static constexpr auto channelName = L"SixMNpcCombatV1";
    static constexpr std::uint32_t hitCapacity = 16, crewCapacity = 8;
    /// flags: what this session was granted (protocol/codec.hpp) and the dispatch switch.
    static constexpr std::uint32_t flagCombat = 1, flagHandover = 2, flagClerks = 4, flagDispatchOff = 8, flagCrew = 16;
    std::uint32_t layout{sizeof(NpcCombatV1)};
    std::uint32_t flags{};
    std::uint64_t epoch{};       ///< session epoch (a new value: a new session)
    std::uint64_t writtenUs{};   ///< QPC microseconds of this write
    std::uint64_t self{};        ///< the local player's entity
    std::uint32_t hitSerial{};   ///< serial of the newest hit in `hits` (0: none yet)
    std::uint32_t hitCount{};    ///< valid entries in `hits`
    std::array<NpcHitV1, hitCapacity> hits{};
    std::int32_t stars{};        ///< police.crew: the stars of the crew's episode (0: not wanted)
    std::uint32_t crewCount{};
    std::array<std::uint64_t, crewCapacity> crew{};  ///< the other crew members' player entities, nearest first
    bool valid() const { return layout == sizeof(NpcCombatV1) && hitCount <= hitCapacity && crewCount <= crewCapacity; }
};
static_assert(std::is_trivially_copyable_v<NpcCombatV1> && sizeof(NpcCombatV1) == 40 + 16 * 32 + 8 + 8 * 8);

struct NpcEventV1 {
    static constexpr std::uint8_t engage = 1, hit = 2, body = 3, adopt = 4, release = 5;
    /// witness (2026-12-18 follow-up): an NPC this game runs (`entity`) saw another player (`other`: its player
    /// entity) commit a crime (`reason`: 1 shooting, 2 assault, 3 car theft, 4 killing; server/combat_rules.hpp Crime). The
    /// client sends "crime-witnessed" while the server takes it (PresentationRecord::witnessReports); an older client skips
    /// a type it does not know.
    static constexpr std::uint8_t witness = 6;
    /// zone (0.2.43 world-sync, 2026-12-18: the people and cars the real game puts there): the game saw one of its
    /// own population near the player: `model` (64-bit key), `reason` 1 a person, 2 a car, at x, y, z (native frame).
    /// The client sends "npc-zone" (the server learns the area's models); an older client skips it.
    static constexpr std::uint8_t zone = 7;
    static constexpr std::uint8_t zonePerson = 1, zoneCar = 2;
    static constexpr std::uint8_t reasonAim = 1, reasonShot = 2, reasonMelee = 3;
    std::uint32_t serial{};      ///< 1, 2, ... per game module run
    std::uint8_t type{};
    std::uint8_t reason{};       ///< engage: reasonAim / reasonShot / reasonMelee
    std::uint8_t state{};        ///< body: npcb::State (0 normal, 4 dead, 5 down, 6 ragdoll; a clerk also 1-3)
    std::uint8_t melee{};        ///< hit: 1 a swing, 0 a firearm
    std::uint32_t weapon{};      ///< hit
    std::uint32_t hits{};        ///< hit: how many
    std::uint64_t entity{};      ///< the NPC (0 for adopt: the server answers with one)
    std::uint64_t grant{};       ///< body: the grant the game runs it under
    std::uint64_t other{};       ///< body: the killer's player entity (0: unknown); adopt: the robbery site hash
    std::uint64_t model{};       ///< adopt: the clerk's model key
    float x{}, y{}, z{}, heading{};  ///< body / adopt: native frame, heading degrees
};
static_assert(std::is_trivially_copyable_v<NpcEventV1> && sizeof(NpcEventV1) == 64);

struct NpcEventsV1 {
    static constexpr auto channelName = L"SixMNpcEventsV1";
    static constexpr std::uint32_t capacity = 32;
    std::uint32_t layout{sizeof(NpcEventsV1)};
    std::uint32_t newest{};      ///< serial of the newest event (events[newest % capacity])
    std::uint64_t run{};         ///< the game module run (a new value: serials start again)
    std::array<NpcEventV1, capacity> events{};
    bool valid() const { return layout == sizeof(NpcEventsV1); }
};
static_assert(std::is_trivially_copyable_v<NpcEventsV1> && sizeof(NpcEventsV1) == 16 + 32 * 64);

/// The events of `r` newer than `seen` (oldest first), at most one ring's worth; `seen` moves to the newest. A new run
/// (`run` changed) starts again from its first event still in the ring.
template <class F> void forNewEvents(const NpcEventsV1 &r, std::uint64_t &run, std::uint32_t &seen, F &&f) {
    if (!r.valid()) return;
    if (r.run != run) run = r.run, seen = 0;
    if (r.newest <= seen) {
        if (r.newest < seen) seen = r.newest;  // a writer that went back: follow it
        return;
    }
    const std::uint32_t first = r.newest - seen > NpcEventsV1::capacity ? r.newest - NpcEventsV1::capacity + 1 : seen + 1;
    for (std::uint32_t s = first; s <= r.newest; ++s) {
        const auto &e = r.events[s % NpcEventsV1::capacity];
        if (e.serial == s) f(e);
    }
    seen = r.newest;
}

/// The game side's ring writer.
struct NpcEventRing {
    NpcEventsV1 record{};
    bool push(NpcEventV1 e) {
        e.serial = ++record.newest;
        record.events[e.serial % NpcEventsV1::capacity] = e;
        return true;
    }
};

}  // namespace sixm
