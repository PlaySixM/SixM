#pragma once
// The game's places that have an inside, by location name. Empty: see tools/gamedata/README.md.
#include <array>
#include <cstdint>

namespace sixm::larp::open_places {
/// The game's hash of a location name (joaat of the lower-case name).
constexpr std::uint32_t hash(const char *name) {
    std::uint32_t h = 0;
    for (; *name; ++name) {
        const unsigned char c = static_cast<unsigned char>(*name);
        h += c >= 'A' && c <= 'Z' ? c + 32u : c;
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    return h + (h << 15);
}

/// Kept closed whatever the server says (see open_places.hpp).
inline constexpr const char *storyGated[] = {
    "LOCATION_JASONS_HOUSE_NAME",
    "LOCATION_LA_POLILLA_NEGRA_SAFEHOUSE_NAME",
    "LOCATION_LEONIDA_DEPARTMENT_OF_CORRECTIONS_NAME",
    "LOCATION_STATEPRISON_NAME",
};

/// 0 places.
inline constexpr std::array<const char *, 0> names{
};
inline constexpr std::size_t count = names.size();

/// The places' hashes, worked out once when the module loads.
struct Hashes {
    std::uint32_t value[count + 1]{};
    constexpr Hashes() {
        for (std::size_t i = 0; i < count; ++i) value[i] = hash(names[i]);
    }
};
inline const Hashes hashes{};
}  // namespace sixm::larp::open_places
