#pragma once
// The hexlord's powers (shared/hex_power.hpp), the local channels between the game module and the networking client, shared
// memory as power_move_records.hpp. Everything is in the game's own frame: units, headings in its radians.
//
//   HexAsksV1 (game module -> client): the last things the local player asked for; each goes to the server once.
//   HexEventsV1 (client -> game module): what happened: bolts, wards struck and ended things, a refusal. A ring; each once.
//   HexShownV1 (client -> game module): what is there now (auras, wards, cages, gates, storms, banishings) and the local
//     player's own energy and cooldowns. The whole of it every time, so a module that starts late draws it as it is.
//     Old after 2 s: a client that went away leaves nothing standing.
//
// Pure data and rules (tests/hex_power_tests.cpp).
#include "../../shared/hex_power.hpp"
#include "power_move_records.hpp"
#include <array>
#include <cstdint>
#include <type_traits>

namespace sixm::larp {

struct HexAsk {
    std::uint32_t serial{};
    std::uint8_t spell{};                     ///< hex::Spell
    std::uint8_t reserved[3]{};
    float x{}, y{}, z{}, heading{}, pitch{};  ///< where the player stands and aims; pitch in radians up
    float tx{}, ty{}, tz{};                   ///< what the middle of the screen is on
    float amount{};                           ///< struck: points of damage
    std::uint32_t reserved2{};
};
struct HexAsksV1 {
    static constexpr auto channelName = L"HexAsksV1";
    std::uint32_t layout{sizeof(HexAsksV1)}, last{};
    std::uint64_t epoch{};
    std::array<HexAsk, 8> asks{};
    void add(HexAsk a) {
        a.serial = ++last ? last : ++last;
        asks[a.serial % asks.size()] = a;
    }
};
static_assert(std::is_trivially_copyable_v<HexAsksV1> && sizeof(HexAsk) == 48);

struct HexHit {
    std::uint64_t entity{};
    std::uint8_t kind{};     ///< power::BodyKind
    std::uint8_t mine{};     ///< this game runs that body: it pushes it and takes the damage off it
    std::uint16_t ms{};      ///< how long it lies; 0: it keeps standing
    std::uint32_t damage{};
    float x{}, y{}, z{};     ///< where the server had it; draw the arc to the body itself when it is on the screen
    float vx{}, vy{}, vz{};  ///< metres a second
};
struct HexEvent {
    enum Type : std::uint8_t { none, bolt, struck, ended, refused };
    std::uint32_t serial{};
    std::uint8_t type{};
    std::uint8_t kind{};       ///< ended: hex::Shown::Kind
    std::uint8_t how{};        ///< ended: hex::Ended::How
    std::uint8_t count{};      ///< bolt: hits, in the order of the arcs
    std::uint64_t id{}, actor{};
    std::uint64_t storm{};     ///< bolt: a stroke of that storm out of the sky; 0: from the actor's hand
    std::uint64_t received{};  ///< GetTickCount64 when the client had it
    std::uint32_t ask{};       ///< the local player's own request (0: another player's)
    std::uint32_t glow{}, seed{};
    float x{}, y{}, z{};       ///< bolt: where the first arc ends without a hit; struck: where the blow came from
    float share{};             ///< struck: what the ward can still take, 0-1
    std::uint32_t leftMs{};    ///< refused: until it can be asked again
    std::uint8_t mine{};       ///< the local player's own
    char why[23]{};            ///< refused: hex::Refused::why
    std::array<HexHit, hex::boltHits> hits{};
};
struct HexEventsV1 {
    static constexpr auto channelName = L"HexEventsV1";
    std::uint32_t layout{sizeof(HexEventsV1)}, last{};
    std::uint64_t epoch{}, stamp{};
    std::array<HexEvent, 24> events{};
    void add(HexEvent e) {
        e.serial = ++last ? last : ++last;
        events[e.serial % events.size()] = e;
    }
};
static_assert(std::is_trivially_copyable_v<HexEventsV1> && sizeof(HexHit) == 40 && sizeof(HexEvent) == 216);

struct HexThing {
    std::uint64_t id{}, actor{};
    std::uint64_t since{}, until{};  ///< GetTickCount64; until 0: until it is ended (an aura)
    std::uint32_t glow{}, ask{};     ///< ask: the local player's own request (0: another player's)
    float x{}, y{}, z{}, heading{}, tx{}, ty{}, tz{};
    float radius{}, share{};
    std::uint8_t kind{};             ///< hex::Shown::Kind
    std::uint8_t mine{};
    std::uint8_t members{};          ///< a cage, a banishing: how many of HexShownV1::members, from `first` on
    std::uint8_t reserved{};
    std::uint32_t first{}, reserved2{};
};
struct HexShownV1 {
    static constexpr auto channelName = L"HexShownV1";
    std::uint32_t layout{sizeof(HexShownV1)}, count{};
    std::uint64_t epoch{}, stamp{};
    std::uint32_t powers{};          ///< the local player's hex powers now (power::hexPowers); 0: none
    std::uint32_t glow{};            ///< the local player's
    float energy{};                  ///< points at energyAt (hex::Energy goes on from there)
    std::uint32_t memberCount{};
    std::uint64_t energyAt{};
    std::array<std::uint64_t, hex::spells> readyAt{};  ///< GetTickCount64, by hex::slotOf; 0: ready
    std::array<HexThing, 64> things{};
    std::array<std::uint64_t, 128> members{};
    bool validFor(std::uint64_t e, std::uint64_t now) const {
        return layout == sizeof(HexShownV1) && count <= things.size() && memberCount <= members.size() && e && epoch == e && stamp && stamp <= now &&
               now - stamp <= 2000;
    }
};
static_assert(std::is_trivially_copyable_v<HexShownV1> && sizeof(HexThing) == 88);

using HexAskReader = RingReader<HexAsksV1, HexAsk>;
using HexEventReader = RingReader<HexEventsV1, HexEvent>;

}  // namespace sixm::larp
