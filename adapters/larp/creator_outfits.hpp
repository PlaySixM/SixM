#pragma once
// SixM Online creator outfits: each creator person's own looks.
//
// A creator person is an ambient ped model; the game's ped catalogues give each model a list of "characters", whole
// looks (a head, hair and clothes each), and a ped of the model is dressed in one of them at random when it is made. A
// SixM outfit is one of those looks, by its 32-bit hash, chosen in the creator and kept with the character, so every game
// dresses the player alike. The lists are generated from the game's data (tools/creator/gen_creator_outfits.py ->
// outfits.txt -> gen_creator_catalogue.py -> creator_outfits.inc) with the server's copy (online.creator config faces
// `outfits`), which accepts only an outfit of the chosen person. C++17: the F8 menu, the game module and the tests.
#include <cstddef>
#include <cstdint>

namespace sixm::larp {

struct CreatorOutfitList {
    std::uint64_t key;    ///< the person's 64-bit model key (creator_catalogue.hpp)
    std::uint32_t first;  ///< index of its first outfit in creatorOutfitHashes
    std::uint32_t count;  ///< how many outfits it has
};
#include "creator_outfits.inc"

/// The outfits of a person (its model key): count and the first hash, or 0 and nullptr when it has none listed.
inline std::size_t creatorOutfits(std::uint64_t key, const std::uint32_t **first = nullptr) noexcept {
    if (first) *first = nullptr;
    if (!key) return 0;
    for (const auto &l : creatorOutfitLists)
        if (l.key == key && l.count) {
            if (first) *first = creatorOutfitHashes + l.first;
            return l.count;
        }
    return 0;
}
/// The index'th outfit (0-based) of a person, 0 past the end.
inline std::uint32_t creatorOutfitAt(std::uint64_t key, std::size_t index) noexcept {
    const std::uint32_t *first = nullptr;
    const std::size_t n = creatorOutfits(key, &first);
    return index < n ? first[index] : 0u;
}
/// Where an outfit sits in a person's list (0-based), or -1 when it is not one of theirs (0 is never an outfit).
inline int creatorOutfitIndex(std::uint64_t key, std::uint32_t outfit) noexcept {
    if (!outfit) return -1;
    const std::uint32_t *first = nullptr;
    const std::size_t n = creatorOutfits(key, &first);
    for (std::size_t i = 0; i < n; ++i)
        if (first[i] == outfit) return int(i);
    return -1;
}

}  // namespace sixm::larp
