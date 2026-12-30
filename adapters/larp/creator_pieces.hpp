#pragma once
// SixM Online creator pieces (0.2.42): the game's clothing and cosmetic catalogue pieces a look wears over its person,
// one per slot (T-shirt, trousers, shoes, hat...) plus tattoos. Generated (tools/creator/gen_creator_pieces.py ->
// pieces.txt -> gen_creator_catalogue.py -> creator_pieces.inc) with the server's copy (online.creator config
// [pieces]), which keeps only pieces of the right slot that fit the person's body. Colour variants of one piece are
// separate catalogue items sharing a group; the item id saved is the chosen colour's. C++17: the F8 menu, the game
// module (piece_host.inl), the client and the tests.
//
// The look's wire format (online.creator): pieces
// {slot id: "XXXXXXXX" | "off"} and ink ["XXXXXXXX", ...].
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sixm::larp {

struct CreatorSlot {
    const char *id;     ///< the slot's id in the look ("tshirts")
    const char *tab;    ///< the creator tab it is on: you, tops, legs, shoes, extras, ink
    const char *label;  ///< what the menu shows
    int category;       ///< the catalogue category (Kerosene's wardrobe kCats index)
};
#define SIXM_CREATOR_SLOT(id, tab, label, cat) CreatorSlot{id, tab, label, cat},
inline constexpr CreatorSlot creatorSlots[] = {
#include "creator_pieces.inc"
};
#undef SIXM_CREATOR_SLOT
inline constexpr std::size_t creatorSlotCount = sizeof(creatorSlots) / sizeof(creatorSlots[0]);

struct CreatorPiece {
    std::uint32_t item;   ///< the catalogue item id
    std::uint8_t slot;    ///< index into creatorSlots
    char body;            ///< 'a' either, 'm' men, 'f' women
    std::uint16_t group;  ///< its colour variants share this
    std::uint8_t parts;   ///< the catalogue category whose MetaPed parts it takes off and replaces (its game type)
    const char *name, *colour;
};
#define SIXM_CREATOR_PIECE(item, slot, body, group, parts, name, colour) CreatorPiece{item, slot, body, group, parts, name, colour},
inline constexpr CreatorPiece creatorPieces[] = {
#include "creator_pieces.inc"
};
#undef SIXM_CREATOR_PIECE
inline constexpr std::size_t creatorPieceCount = sizeof(creatorPieces) / sizeof(creatorPieces[0]);

}  // namespace sixm::larp
#include "kit_pieces.hpp"
namespace sixm::larp {

/// The slot of an id, or -1.
inline int creatorSlotIndex(const char *id) noexcept {
    if (!id) return -1;
    for (std::size_t i = 0; i < creatorSlotCount; ++i)
        if (std::strcmp(creatorSlots[i].id, id) == 0) return int(i);
    return -1;
}
/// The ink (tattoo) list's slot: not one piece per slot, a list (CreatorControl::ink, the look's ink).
inline int creatorInkSlot() noexcept { return creatorSlotIndex("ink"); }
inline const CreatorPiece *creatorPieceByItem(std::uint32_t item) noexcept {
    if (!item) return nullptr;
    for (const auto &p : creatorPieces)
        if (p.item == item) return &p;
    const auto *k = kitPieceByItem(item);  // a server's word only: the creator's lists are creatorPieces'
    return k ? &k->piece : nullptr;
}
/// Does a piece fit a body ('m' or 'f')?
inline bool creatorPieceFits(const CreatorPiece &p, char body) noexcept { return p.body == 'a' || p.body == body; }

/// The pieces of a slot that fit a body, as the menu lists them: groups (a piece, all its colours) in catalogue order.
/// groupCount: how many pieces; group(index) the index'th piece's first row; colours(row) its colours.
struct CreatorSlotList {
    std::size_t slot{};
    char body{};
    std::size_t groups() const noexcept {
        std::size_t n = 0;
        std::uint16_t last = 0;
        for (const auto &p : creatorPieces)
            if (p.slot == slot && creatorPieceFits(p, body) && p.group != last) ++n, last = p.group;
        return n;
    }
    /// Every group's first piece, in order, in one pass (for a menu's whole list). F(const CreatorPiece &).
    template <class F> void eachGroup(F &&f) const {
        std::uint16_t last = 0;
        for (const auto &p : creatorPieces)
            if (p.slot == slot && creatorPieceFits(p, body) && p.group != last) {
                last = p.group;
                f(p);
            }
    }
    /// The first piece (colour) of the index'th group, or nullptr past the end.
    const CreatorPiece *group(std::size_t index) const noexcept {
        std::uint16_t last = 0;
        for (const auto &p : creatorPieces)
            if (p.slot == slot && creatorPieceFits(p, body) && p.group != last) {
                last = p.group;
                if (index-- == 0) return &p;
            }
        return nullptr;
    }
    /// Where an item's group sits (0-based) and which of its colours it is; false when it is not in this list.
    bool find(std::uint32_t item, std::size_t &groupIndex, std::size_t &colourIndex) const noexcept {
        const CreatorPiece *want = creatorPieceByItem(item);
        if (!want || want->slot != slot || !creatorPieceFits(*want, body)) return false;
        std::size_t g = 0;
        std::uint16_t last = 0;
        bool started = false;
        for (const auto &p : creatorPieces) {
            if (p.slot != slot || !creatorPieceFits(p, body)) continue;
            if (p.group != last) {
                if (started) ++g;
                started = true;
                last = p.group;
            }
            if (p.group == want->group) {
                groupIndex = g;
                colourIndex = colourOf(item);
                return true;
            }
        }
        return false;
    }
    /// The colours of a group (the pieces sharing it that fit the body).
    std::size_t colours(std::uint16_t g) const noexcept {
        std::size_t n = 0;
        for (const auto &p : creatorPieces) n += p.slot == slot && p.group == g && creatorPieceFits(p, body);
        return n;
    }
    const CreatorPiece *colour(std::uint16_t g, std::size_t index) const noexcept {
        for (const auto &p : creatorPieces)
            if (p.slot == slot && p.group == g && creatorPieceFits(p, body) && index-- == 0) return &p;
        return nullptr;
    }
    std::size_t colourOf(std::uint32_t item) const noexcept {
        const CreatorPiece *want = creatorPieceByItem(item);
        std::size_t i = 0;
        for (const auto &p : creatorPieces)
            if (want && p.slot == slot && p.group == want->group && creatorPieceFits(p, body)) {
                if (p.item == item) return i;
                ++i;
            }
        return 0;
    }
};

/// The MetaPed parts each catalogue category takes off before its piece goes on (Kerosene wardrobe.cpp kParts): the
/// game's category names; each also has an "alt" and a "proxy" form (joaat of the prefixed name). nullptr: nothing.
inline const char *creatorPieceParts(int category) noexcept {
    static constexpr const char *parts[] = {
        "tshirts tanktops", "shirts", "sweatshirts", "hoodies sweatshirts", "jackets coats", "vests gilets", "bras",
        "swimsuit lingerie", "dress", "costume cycling", "pants", "shorts cycling", "skirts", "undies", "pants cycling",
        "shoes boots", "socks", "hats", "helmets", "masks bandanas", "shades goggles", "headphones", "necklaces neckwear",
        "watches", "bracelets", "rings", "gloves", "backpacks handbags dufflebags bagstraps slings",
        "armortorso armorarm armorleg", nullptr, nullptr, "hair hairstrands", nullptr, "beard", nullptr, nullptr, nullptr,
        nullptr, nullptr, "piercings", nullptr, nullptr, nullptr};
    return category >= 0 && category < int(sizeof parts / sizeof parts[0]) ? parts[category] : nullptr;
}
/// Covering clothes (tops, bottoms, shoes, armour...): taken off only a ped with a body under its clothes, else a hole
/// shows where they were (Kerosene metaped.cpp kCovering). Accessories, hair and jewellery come off any ped.
inline bool creatorPieceCovers(int category) noexcept { return category >= 0 && category <= 16 ? true : category == 26 || category == 28; }

}  // namespace sixm::larp
