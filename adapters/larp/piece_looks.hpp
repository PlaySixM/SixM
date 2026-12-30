#pragma once
// SixM Online creator pieces, the game side (0.2.42): put catalogue clothing pieces and tattoos (creator_pieces.hpp) on
// a ped over its person's outfit, take a slot's own pieces off, for the player, the creator's preview person and every
// other player's replica. The look's pieces come only from the server (shared/look_pieces.hpp).
//
// Credits. The routines and their order are Kerosene's Wardrobe "clothing on any ped" (src/metaped.cpp, wardrobe.cpp
// wearOnPed; MIT, third_party/kerosene/LICENSE; nvianin's path from Kerosene issue #1), checked there in game on build
// 1.0.2.1 (Lucia, Jason, NPCs). SixM's code here is its own.
//
// How (game build 1.0.2.1 only, no hook, no patch):
//   0x01A67930  BuildItemKey(u8 key[12], u32 item, u32 gender, u32 pack 0): the piece's MetaPed key for a body (an item
//               with no version for that body comes back zeroed); byte 10 is then set to 0x0F (every LOD), as the game's
//               own StreamAndEquipItem does. gender: the ped's model record +0x264 (0 or 0xF6A70676: 0 female, else 1).
//   0x007A0E80  RequestMetaPedAsset / 0x019E4DD0 IsMetaPedAssetResident (model_looks.hpp): asked again every second, up
//               to 6 s.
//   0x00FE83B0  the MetaPed object of the ped's ECS handle (CPed +0x9C): its components at +0x160 (count) / +0x168 (blocks
//               of three 0x28-byte entries); entry +0 the definition: +0x50 item, +0x54 category.
//   0x027AB720  RemoveCategories(CPed *, {u32 *cats, u32 count}, 0, 0x1D): what a piece replaces comes off first.
//   native _0x33E80177B03DA5B6 (Ped, key bytes 0-7, key bytes 8-11, TRUE): puts the loaded piece on (queued; the look
//               record keeps it).
//   0x019E50C0  RemoveMetaPedItem(u32 ecs, u32 item, 0): after the piece went on, the other pieces in the categories it
//               went into (two hair colours do not stack), and a piece SixM put on that is no longer wanted.
// Covering clothes come off only a ped with a body under them (basetops + basebottoms or bodyuppers + bodylowers), else a
// hole would show; accessories, hair and jewellery come off any ped.
//
// What keeps it safe (as model_looks.hpp): the PE stamp and size and the first bytes of every routine are checked before
// the first call (gate); every read and call is under SEH and one fault switches pieces off for the session. The plan of
// each piece (what to take off, what to remove after) is pure and tested headless (tests/model_looks.cpp).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>
#include "creator_pieces.hpp"
#include "model_looks.hpp"
#include "../../shared/look_pieces.hpp"

namespace sixm::larp::piece_looks {
inline constexpr uint64_t keyRva = 0x01A67930, metaRva = 0x00FE83B0, removeCatsRva = 0x027AB720, removeItemRva = 0x019E50C0;
inline constexpr uint64_t wearNative = 0x33E80177B03DA5B6ull;
inline constexpr uint32_t ecsOffset = 0x9C, genderOffset = 0x264, genderFemale = 0xF6A70676u;
inline constexpr uint32_t countOffset = 0x160, blocksOffset = 0x168, entrySize = 0x28, itemOffset = 0x50, catOffset = 0x54;
inline constexpr uint32_t mostComponents = 512;
inline constexpr uint8_t removeFlags = 0x1D;
inline constexpr unsigned char keyPrologue[] = {0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x28, 0x44, 0x89, 0xC0, 0x44,
                                                0x89, 0xC5, 0x89, 0x11, 0x44, 0x89, 0x49, 0x04, 0x66, 0xC7, 0x41, 0x09};
inline constexpr unsigned char metaPrologue[] = {0x89, 0xC8, 0x25, 0x00, 0x00, 0x3E, 0x00, 0x3D, 0x00, 0x00, 0x06, 0x00};
inline constexpr unsigned char removeCatsPrologue[] = {0x41, 0x56, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x30,
                                                       0x48, 0x85, 0xC9, 0x74, 0x48, 0x83, 0x7A, 0x08, 0x00, 0x48,
                                                       0x89, 0xD7, 0x74, 0x3F, 0x8B, 0xA9, 0x9C, 0x00, 0x00, 0x00};
inline constexpr unsigned char removeItemPrologue[] = {0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x28,
                                                       0x44, 0x89, 0xC3, 0x89, 0xD6, 0x89, 0xCD, 0xE8};
inline constexpr model_looks::Prologue prologues[] = {
    {keyRva, keyPrologue, sizeof keyPrologue},
    {metaRva, metaPrologue, sizeof metaPrologue},
    {removeCatsRva, removeCatsPrologue, sizeof removeCatsPrologue},
    {removeItemRva, removeItemPrologue, sizeof removeItemPrologue},
};
/// model_looks' gate (build, image size, its routines) and the piece routines' first bytes. nullptr when pieces may go on.
template <class M> const char *gate(const M &m, uint64_t base) {
    if (const char *why = model_looks::gate(m, base)) return why;
    for (const auto &p : prologues) {
        unsigned char now[32]{};
        if (p.size > sizeof now || !m.read(base + p.rva, now, p.size) || std::memcmp(now, p.bytes, p.size) != 0)
            return "the game's piece routines aren't where build 1.0.2.1 has them";
    }
    return nullptr;
}

inline constexpr uint32_t joaat(const char *s) noexcept {
    uint32_t h = 0;
    for (; *s; ++s) {
        const char c = *s >= 'A' && *s <= 'Z' ? char(*s + 32) : *s;
        h += uint8_t(c);
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    h += h << 15;
    return h;
}
static_assert(joaat("basetops") == 0x34596CE1u && joaat("hats") == 0x9925C067u, "joaat as the game hashes names");
inline constexpr uint32_t baseTops = 0x34596CE1u, baseBottoms = 0x4E347DC1u, bodyUppers = 0x3817131Du, bodyLowers = 0x44925BFDu;

/// The MetaPed categories a catalogue category takes off (creatorPieceParts), each with its alt and proxy form.
inline std::vector<uint32_t> categoriesOf(int category) {
    std::vector<uint32_t> out;
    const char *names = creatorPieceParts(category);
    if (!names) return out;
    std::string all(names), word;
    all += ' ';
    for (const char c : all) {
        if (c != ' ') { word += c; continue; }
        if (word.empty()) continue;
        for (const char *pre : {"", "alt", "proxy"}) out.push_back(joaat((std::string(pre) + word).c_str()));
        word.clear();
    }
    return out;
}

struct Worn {
    uint32_t item{}, category{};
};
/// A body under the clothes: covering clothes may come off.
inline bool hasBody(const std::vector<Worn> &worn) {
    bool tops = false, bottoms = false, uppers = false, lowers = false;
    for (const auto &w : worn) {
        tops |= w.category == baseTops;
        bottoms |= w.category == baseBottoms;
        uppers |= w.category == bodyUppers;
        lowers |= w.category == bodyLowers;
    }
    return (tops && bottoms) || (uppers && lowers);
}
/// What comes off before a piece of catalogue category `category` goes on (or when its slot is taken off): the
/// categories of its parts that the ped wears, covering ones only over a body.
inline std::vector<uint32_t> takeOffFirst(int category, const std::vector<Worn> &worn) {
    std::vector<uint32_t> out;
    if (creatorPieceCovers(category) && !hasBody(worn)) return out;
    for (const uint32_t c : categoriesOf(category))
        for (const auto &w : worn)
            if (w.category == c && std::find(out.begin(), out.end(), c) == out.end()) out.push_back(c);
    return out;
}
/// After `item` went on: the other items in the categories it went into (two colours of hair do not stack), except
/// pieces SixM keeps on (`keep`: the look's other pieces and tattoos) and the body's own layers.
inline std::vector<uint32_t> replacedBy(uint32_t item, const std::vector<Worn> &worn, const std::set<uint32_t> &keep) {
    std::set<uint32_t> into;
    for (const auto &w : worn)
        if (w.item == item) into.insert(w.category);
    std::vector<uint32_t> out;
    for (const auto &w : worn)
        if (w.item != item && into.count(w.category) && !keep.count(w.item) && w.category != baseTops && w.category != baseBottoms &&
            w.category != bodyUppers && w.category != bodyLowers && std::find(out.begin(), out.end(), w.item) == out.end())
            out.push_back(w.item);
    return out;
}

/// One subject's wanted pieces in the order they go on: slots taken off first, then pieces by slot, then tattoos.
/// With clothes of a kit those go on first and only then the slots come off: a kit can fail to load or be made for the
/// other body, and then the person keeps their own clothes (baresBody) instead of standing there with none.
struct Step {
    uint32_t item{};    ///< 0: take the slot off
    int category{-1};   ///< the catalogue category of its parts (what it takes off)
};
inline std::vector<Step> stepsOf(const look::Pieces &p) {
    std::vector<Step> out;
    for (std::size_t i = 0; i < p.count; ++i)
        if (const auto *k = p.pieces[i].off ? nullptr : kitPieceByItem(p.pieces[i].item)) out.push_back({k->piece.item, k->piece.parts});
    for (std::size_t i = 0; i < p.count; ++i)
        if (p.pieces[i].off && p.pieces[i].slot < creatorSlotCount) out.push_back({0, creatorSlots[p.pieces[i].slot].category});
    for (std::size_t i = 0; i < p.count; ++i)
        if (!p.pieces[i].off && !kitPieceByItem(p.pieces[i].item))
            if (const auto *c = creatorPieceByItem(p.pieces[i].item)) out.push_back({c->item, c->parts});
    for (std::size_t i = 0; i < p.inkCount; ++i)
        if (const auto *c = creatorPieceByItem(p.ink[i])) out.push_back({c->item, c->parts});
    return out;
}
/// Taking a covering slot off would leave the person without clothes: a kit's suit of this look did not go on.
inline bool baresBody(const Step &step, const look::Pieces &want, const std::set<uint32_t> &failed) {
    if (step.item || !creatorPieceCovers(step.category)) return false;
    for (std::size_t i = 0; i < want.count; ++i) {
        const auto *k = want.pieces[i].item ? kitPieceByItem(want.pieces[i].item) : nullptr;
        if (k && k->piece.slot == kit::suits && failed.count(k->piece.item)) return true;
    }
    return false;
}
/// The same piece made for the other body: same slot, name and colour. nullptr: there is none.
inline const CreatorPiece *twinOf(const CreatorPiece &p, char body) {
    for (const auto &k : kitPieces)
        if (k.piece.slot == p.slot && creatorPieceFits(k.piece, body) && !std::strcmp(k.piece.name, p.name) && !std::strcmp(k.piece.colour, p.colour)) return &k.piece;
    for (const auto &c : creatorPieces)
        if (c.slot == p.slot && creatorPieceFits(c, body) && !std::strcmp(c.name, p.name) && !std::strcmp(c.colour, p.colour)) return &c;
    return nullptr;
}
/// What a look becomes on this body ('m' or 'f'): a piece made for the other body is its twin, or left out. A suit with no
/// twin takes the whole costume with it: gloves and boots without it, and their own clothes off, would be worse than none.
inline look::Pieces fittedTo(const look::Pieces &p, char body) {
    look::Pieces out;
    for (std::size_t i = 0; i < p.count; ++i) {
        auto q = p.pieces[i];
        const auto *was = q.item ? creatorPieceByItem(q.item) : nullptr;
        if (was && !creatorPieceFits(*was, body)) {
            const auto *twin = twinOf(*was, body);
            if (!twin && was->slot == kit::suits) return {};
            if (!twin) continue;
            q.item = twin->item;
        }
        out.pieces[out.count++] = q;
    }
    for (std::size_t i = 0; i < p.inkCount; ++i) out.ink[out.inkCount++] = p.ink[i];
    return out;
}
/// Clothes over the body that the look wants and that were on before this piece went on (`before`), but are not any more:
/// the game does not wear both. The clothes win.
inline std::vector<uint32_t> knockedOff(uint32_t item, const look::Pieces &want, const std::vector<Worn> &before, const std::vector<Worn> &after) {
    std::vector<uint32_t> out;
    const auto in = [](const std::vector<Worn> &w, uint32_t i) { return std::any_of(w.begin(), w.end(), [i](const Worn &c) { return c.item == i; }); };
    for (std::size_t i = 0; i < want.count; ++i) {
        const auto *p = want.pieces[i].item && want.pieces[i].item != item ? creatorPieceByItem(want.pieces[i].item) : nullptr;
        if (p && p->parts <= 14 && in(before, p->item) && !in(after, p->item)) out.push_back(p->item);
    }
    return out;
}
/// A piece no longer wanted stays until the kit piece that takes its slot is on (it replaces it then).
inline bool staysUntilReplaced(uint32_t item, const look::Pieces &now) {
    const auto *was = creatorPieceByItem(item);
    const auto *next = was ? now.in(was->slot) : nullptr;
    return next && next->item && kitPieceByItem(next->item);
}
/// Every item a look keeps on (its pieces and tattoos).
inline std::set<uint32_t> itemsOf(const look::Pieces &p) {
    std::set<uint32_t> out;
    for (std::size_t i = 0; i < p.count; ++i)
        if (p.pieces[i].item) out.insert(p.pieces[i].item);
    for (std::size_t i = 0; i < p.inkCount; ++i) out.insert(p.ink[i]);
    return out;
}
/// Going from `was` to `now` needs the person's own clothes back (a slot that had a piece, or was taken off, is their
/// own again): the whole look goes on again first. Anything else is done piece by piece: another piece in a slot replaces
/// the one there, a tattoo taken away comes off by item.
inline bool ownBack(const look::Pieces &was, const look::Pieces &now) {
    for (std::size_t i = 0; i < was.count; ++i)
        if (!now.in(was.pieces[i].slot)) return true;
    return false;
}

/// The person's own clothes (12-28: a hero costume taken off Lucia, or left on when the player left the server, left her with
/// nothing on). A person OutfitHost dresses gets their look again; the story character, or anyone without outfits, has none,
/// so what they wear is written down before SixM's first piece goes on and put back when a slot is their own again.
/// Only what SixM's pieces can take off (the parts of the creator's slots); never the body under the clothes.
inline std::vector<Worn> ownClothes(const std::vector<Worn> &worn) {
    static const std::set<uint32_t> ours = [] {
        std::set<uint32_t> out;
        for (const auto &slot : creatorSlots)
            for (const uint32_t c : categoriesOf(slot.category)) out.insert(c);
        for (const auto &k : kitPieces)
            for (const uint32_t c : categoriesOf(k.piece.parts)) out.insert(c);
        return out;
    }();
    std::vector<Worn> out;
    for (const auto &w : worn)
        if (w.item && ours.count(w.category)) out.push_back(w);
    return out;
}
/// What of their own (`own`) is missing now and goes on again with the look `want`: nothing in a slot the look fills or takes
/// off, and with a whole suit of a kit no clothes under it.
inline std::vector<uint32_t> ownToPutBack(const std::vector<Worn> &own, const std::vector<Worn> &worn, const look::Pieces &want) {
    std::set<uint32_t> taken, on;
    bool suit = false;
    for (const auto &w : worn) on.insert(w.item);
    for (std::size_t i = 0; i < want.count; ++i) {
        const auto &p = want.pieces[i];
        const auto *c = p.item ? creatorPieceByItem(p.item) : nullptr;
        if (c && c->slot == kit::suits) suit = true;
        const int category = c ? c->parts : p.off && p.slot < creatorSlotCount ? creatorSlots[p.slot].category : -1;
        for (const uint32_t part : categoriesOf(category)) taken.insert(part);
    }
    if (suit)
        for (int category = 0; category <= 14; ++category)
            for (const uint32_t part : categoriesOf(category)) taken.insert(part);
    std::vector<uint32_t> out;
    for (const auto &w : own)
        if (!on.count(w.item) && !taken.count(w.category) && std::find(out.begin(), out.end(), w.item) == out.end()) out.push_back(w.item);
    return out;
}

/// The kits to keep loaded for what is worn (kit_pieces.hpp): each wanted person's first look is asked for every second
/// while a piece waits for it and every 3 s while its pieces are worn, as Kerosene's pins; one no longer wanted is not
/// asked for again and the game may drop it. G: model_looks' game (model, look, request). A fault switches kits off.
template <class G> class KitPins {
    std::map<uint64_t, uint64_t> next_;  // model key -> when it is asked for again
    std::set<uint64_t> gone_;            // people this game does not have
    bool off_{};
public:
    static constexpr uint64_t waitMs = 1000, keepMs = 3000;
    bool off() const { return off_; }
    /// False when the game has no such person (or kits are off): the piece cannot come.
    bool possible(uint64_t model) const { return !off_ && !gone_.count(model); }
    std::size_t size() const { return next_.size(); }
    void tick(G &game, const std::set<uint64_t> &wanted, uint64_t waiting, uint64_t now) {
        if (off_) return;
        for (auto it = next_.begin(); it != next_.end();) it = wanted.count(it->first) ? std::next(it) : next_.erase(it);
        for (const uint64_t model : wanted) {
            if (gone_.count(model)) continue;
            auto &at = next_[model];
            if (model == waiting && at > now + waitMs) at = now + waitMs;
            if (now < at) continue;
            at = now + (model == waiting ? waitMs : keepMs);
            uint32_t number = 0;
            uint64_t record = 0;
            alignas(16) uint8_t k[16]{};
            const int has = game.model(model, number, record);
            if (has == 0) { gone_.insert(model); next_.erase(model); continue; }
            if (has < 0 || game.look(number, 0, k) < 0 || game.request(k) < 0) { off_ = true; next_.clear(); return; }
        }
    }
};
/// The people whose kits a look's pieces need.
inline void kitsOf(const look::Pieces &p, std::set<uint64_t> &out) {
    for (std::size_t i = 0; i < p.count; ++i)
        if (const auto *k = p.pieces[i].item ? kitPieceByItem(p.pieces[i].item) : nullptr) out.insert(k->pin);
}

}  // namespace sixm::larp::piece_looks

#if defined(_WIN32) && defined(_MSC_VER)
#include <windows.h>
namespace sixm::larp::piece_looks {
/// The running game's piece routines: every read and call under SEH (no C++ objects with destructors in these frames).
struct ImagePieces {
    uint64_t base{};
    struct Slice { const uint32_t *categories; uint32_t count; uint32_t reserved; };
    static_assert(sizeof(Slice) == 16, "MetaPed category slice layout");

    bool read(uint64_t a, void *out, size_t n) const noexcept {
        if (a < 0x10000) return false;
        __try { std::memcpy(out, reinterpret_cast<const void *>(a), n); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    /// The ped's body as the key builder takes it: 'm', 'f', or 0 when it cannot be read.
    char body(uint64_t ped) const noexcept {
        uint64_t info = 0;
        uint32_t h = 0;
        if (!read(ped + model_looks::modelInfoOffset, &info, 8) || !info || !read(info + genderOffset, &h, 4)) return 0;
        return h != 0 && h != genderFemale ? 'm' : 'f';
    }
    /// 1 the key (16 bytes, aligned) for this ped's body, 0 the piece has no version for it, -1 a fault.
    int key(uint64_t ped, uint32_t item, uint8_t *key16) const noexcept {
        uint64_t info = 0;
        uint32_t h = 0;
        if (!read(ped + model_looks::modelInfoOffset, &info, 8) || !info || !read(info + genderOffset, &h, 4)) return 0;
        const uint32_t gender = h != 0 && h != genderFemale ? 1u : 0u;
        __try {
            std::memset(key16, 0, 16);
            reinterpret_cast<uint8_t *(__fastcall *)(uint8_t *, uint32_t, uint32_t, uint32_t)>(base + keyRva)(key16, item, gender, 0);
        } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
        uint32_t got = 0;
        std::memcpy(&got, key16, 4);
        if (got != item) return 0;
        key16[10] = 0x0F;  // every LOD, as StreamAndEquipItem
        return 1;
    }
    /// The components a ped wears; false on a fault (or an unreadable list).
    bool worn(uint64_t ped, Worn *out, uint32_t max, uint32_t &count) const noexcept {
        count = 0;
        uint32_t ecs = 0;
        if (!read(ped + ecsOffset, &ecs, 4)) return false;
        uint64_t meta = 0;
        __try { meta = reinterpret_cast<uint64_t(__fastcall *)(uint32_t)>(base + metaRva)(ecs); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        if (!meta) return true;
        uint32_t n = 0;
        if (!read(meta + countOffset, &n, 4) || n > mostComponents) return false;
        n = n < max ? n : max;
        for (uint32_t i = 0; i < n; ++i) {
            uint64_t block = 0, def = 0;
            if (!read(meta + blocksOffset + uint64_t(i / 3) * 8, &block, 8) || !read(block + uint64_t(i % 3) * entrySize, &def, 8) ||
                !read(def + itemOffset, &out[i].item, 4) || !read(def + catOffset, &out[i].category, 4))
                return false;
        }
        count = n;
        return true;
    }
    bool removeCategories(uint64_t ped, const uint32_t *cats, uint32_t n) const noexcept {
        const Slice s{cats, n, 0};
        __try { reinterpret_cast<void(__fastcall *)(uint64_t, const Slice *, void *, uint8_t)>(base + removeCatsRva)(ped, &s, nullptr, removeFlags); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    bool removeItem(uint64_t ped, uint32_t item) const noexcept {
        uint32_t ecs = 0;
        if (!read(ped + ecsOffset, &ecs, 4)) return false;
        __try { reinterpret_cast<void(__fastcall *)(uint32_t, uint32_t, uint32_t)>(base + removeItemRva)(ecs, item, 0); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
};
}  // namespace sixm::larp::piece_looks
#endif
