#pragma once
// How a script's driver drives (msix.npcs.spawn / msix.npcs.drive, server/npc_drivers.hpp): the named styles, one place for
// the server (names, default speeds) and the game module (what the driving natives get).
//
// What is known of the natives (none of this was seen in the game yet):
// - GTA VI takes the driving style as a hash, not GTA V's flag bits. The game's enum 0xE2D07690 (34 values, vi-natives
//   enums/b930.json) holds the case-sensitive joaat of "DSN_Cruise" (value 0) and "DSN_Race" (value 3). DSN_Cruise is what
//   other tools drive with; what DSN_Race changes on the road is only known from its name.
// - SET_DRIVER_ABILITY and SET_DRIVER_AGGRESSIVENESS are GTA V's natives (hash identity), so 0 to 1 is taken from there.
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace sixm::drive {

enum Style : std::uint8_t { careful, normal, fast, reckless, styleCount };

struct StyleInfo {
    std::string_view name;
    float speed;            ///< m/s when the script names none
    float ability;          ///< SET_DRIVER_ABILITY
    float aggressiveness;   ///< SET_DRIVER_AGGRESSIVENESS
    std::uint32_t hash;     ///< the driving style the tasks get
};
inline constexpr std::uint32_t styleCruise = 0xC7012982u;  // joaat("DSN_Cruise")
inline constexpr std::uint32_t styleRace = 0x828B22D9u;    // joaat("DSN_Race")
inline constexpr std::array<StyleInfo, styleCount> styles{{
    {"careful", 9.f, 1.f, 0.f, styleCruise},
    {"normal", 14.f, .8f, .3f, styleCruise},
    {"fast", 24.f, 1.f, .6f, styleRace},
    {"reckless", 34.f, 1.f, 1.f, styleRace},
}};
inline constexpr float minSpeed = 1.f, maxSpeed = 60.f;  ///< m/s; the server refuses samples over 70 (entity_registry.hpp)

inline const StyleInfo &info(std::uint8_t style) { return styles[style < styleCount ? style : normal]; }
inline std::uint8_t byName(std::string_view name) {  ///< styleCount: no such style
    for (std::uint8_t i = 0; i < styleCount; ++i)
        if (styles[i].name == name) return i;
    return styleCount;
}

/// A car whose driver only reverses under a racing style gets DSN_Cruise instead (one tool saw that with some of the 34
/// styles, without saying which). Fed with the speed along the car's nose.
struct Backwards {
    std::uint64_t sinceMs{};
    bool read(float forwardMps, std::uint64_t nowMs) {
        if (!(forwardMps < -2.f)) sinceMs = 0;
        else if (!sinceMs) sinceMs = nowMs ? nowMs : 1;
        return sinceMs && nowMs - sinceMs >= 4000;
    }
};

/// A stop order: the speed along the nose for the next pass, `dt` seconds on (8 m/s², a firm brake).
inline float braked(float forwardMps, float dt) {
    const float v = forwardMps - 8.f * (dt > 0.f && dt < .5f ? dt : 0.f);
    return v > 0.f ? v : 0.f;
}

}  // namespace sixm::drive
