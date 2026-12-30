#pragma once
// Generated from the game's vehicle data: the car each factory
// preset belongs to, whatever its kit (a police Stanier's 2CA274DE is stanierg2's). A look may name any preset of its own car;
// the game itself lists only those of the kit a copy happens to have. Sorted by preset.
#include "shared/name_hash.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>

namespace sixm::larp {
inline constexpr const char *presetModels[] = {
    "",
};
struct ModelPreset {
    std::uint32_t preset;
    std::uint16_t model;  ///< in presetModels
};
inline constexpr ModelPreset modelPresets[] = {
    {0u,0},
};
/// Whether `preset` is one of the car with this model key (murmur64 of its name).
inline bool presetOfModel(std::uint64_t model, std::uint32_t preset) {
    const auto *it = std::lower_bound(std::begin(modelPresets), std::end(modelPresets), preset, [](const ModelPreset &p, std::uint32_t v) { return p.preset < v; });
    return it != std::end(modelPresets) && it->preset == preset && murmur64(presetModels[it->model]) == model;
}
}  // namespace sixm::larp
