#pragma once
// Pieces from the kits of the game's own people (0.2.47, SixM Heroes): clothes that are not in the game's clothing
// catalogue (creator_pieces.inc), so the character creator does not list them, but a server may put them on a player with
// online.look / online.outfits like any other piece. Included by creator_pieces.hpp.
//
// The game knows such an item only while the kit of a person who wears it is loaded. `pin` is that person's model key
// (low 64 bits of MurmurHash3 of its name): SixM asks for its first look and keeps asking while somebody wears a piece of
// it (KitPins, piece_looks.hpp). Kerosene's Wardrobe found and tested this ("kit pins", src/wardrobe.cpp ensureKit; MIT,
// third_party/kerosene/LICENSE); the items below were read from the game's kits, names and colours are ours.
//
// tools/creator does not generate this file. A row: the item, slot, body, colour group (0xF000 and up), parts category,
// name, colour, pin. Ids only: no game file is copied.
namespace sixm::larp {

struct KitPiece {
    CreatorPiece piece;
    std::uint64_t pin;  ///< the model key of a person whose kit defines it
};
namespace kit {
inline constexpr std::uint64_t raceMen = 0x0C612B03BF8BDE40ull, sportMen = 0xB690372A3E5EF3DBull, sportWomen = 0xE45ED61B2867C160ull;
inline constexpr std::uint8_t suits = 18, gloves = 31;  ///< creatorSlots: coveralls, gloves
}
inline constexpr KitPiece kitPieces[] = {
    {{0x100A241Eu, kit::suits, 'm', 0xF000, 9, "Race Suit", "Blue"}, kit::raceMen},
    {{0x0CAF03B6u, kit::suits, 'm', 0xF000, 9, "Race Suit", "Sky Blue"}, kit::sportMen},
    {{0x12709313u, kit::suits, 'm', 0xF000, 9, "Race Suit", "Dark Red"}, kit::raceMen},
    {{0x95041196u, kit::suits, 'm', 0xF000, 9, "Race Suit", "Yellow"}, kit::raceMen},
    {{0x92597120u, kit::suits, 'm', 0xF000, 9, "Race Suit", "Coral"}, kit::sportMen},
    {{0x84EB4758u, kit::suits, 'm', 0xF000, 9, "Race Suit", "Green"}, kit::sportMen},
    {{0x5A26B48Bu, kit::suits, 'm', 0xF000, 9, "Race Suit", "Charcoal"}, kit::sportMen},
    {{0x2016B0DBu, kit::suits, 'f', 0xF001, 9, "Race Suit", "Sky Blue"}, kit::sportWomen},
    {{0x48D7DA4Fu, kit::suits, 'f', 0xF001, 9, "Race Suit", "Dark Red"}, kit::sportWomen},
    {{0xA659ECE6u, kit::suits, 'f', 0xF001, 9, "Race Suit", "Yellow"}, kit::sportWomen},
    {{0xC2928429u, kit::suits, 'f', 0xF001, 9, "Race Suit", "Coral"}, kit::sportWomen},
    {{0x4784DBE9u, kit::suits, 'f', 0xF001, 9, "Race Suit", "Green"}, kit::sportWomen},
    {{0xD0E4F9F9u, kit::suits, 'f', 0xF001, 9, "Race Suit", "Charcoal"}, kit::sportWomen},
    {{0x83A395F3u, kit::suits, 'f', 0xF001, 9, "Race Suit", "Off-White"}, kit::sportWomen},
    {{0xC38A5104u, kit::gloves, 'm', 0xF002, 26, "Sports Gloves", ""}, kit::sportMen},
    {{0xCE56A329u, kit::gloves, 'f', 0xF003, 26, "Sports Gloves", ""}, kit::sportWomen},
};
inline const KitPiece *kitPieceByItem(std::uint32_t item) noexcept {
    if (!item) return nullptr;
    for (const auto &k : kitPieces)
        if (k.piece.item == item) return &k;
    return nullptr;
}

}  // namespace sixm::larp
