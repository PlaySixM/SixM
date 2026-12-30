#pragma once
// SixM's warm looks (tools/creator/winter.txt: model -> look numbers) and its winter street people (winter_people.txt),
// for server/winter_looks.hpp.
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace sixm::larp {
inline std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> winterLooks() {
    return {
#include "winter_looks.inc"
    };
}
inline std::vector<std::uint64_t> winterPeople() {
    return {
#include "winter_people.inc"
    };
}
}  // namespace sixm::larp
