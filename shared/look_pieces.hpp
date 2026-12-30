#pragma once
// SixM Online creator pieces on the wire (0.2.42): the clothing pieces and tattoos a look wears over its person, as the
// server sends them (online.look, online.outfits, online.creator.get) and the menu saves them (online.creator.set, the
// shared sixm-look.json). Fixed size and trivially copyable: it travels in the process records (PresentationRecord,
// MenuCreator, MenuRequest, CreatorControl). The slots and pieces are adapters/larp/creator_pieces.hpp's; the format is
// the wire format:
//   "pieces": {"tshirts": "1A2B3C4D", "hats": "off"}   one per slot: a catalogue item (8 hex) or "off" (taken off)
//   "ink": ["0C0FFEE1", ...]                           tattoos in the order they go on
// Only pieces of the catalogue in their own slot are kept; anything else is left out (the server checks bodies).
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>
#include "../adapters/larp/creator_pieces.hpp"

namespace sixm::look {

struct Pieces {
    struct Piece {
        std::uint32_t item{};   ///< catalogue item (0 with off: the slot is taken off)
        std::uint8_t slot{};    ///< index into larp::creatorSlots
        std::uint8_t off{};     ///< 1: the person's own pieces of this slot are taken off
        std::uint16_t reserved{};
    };
    static constexpr std::size_t maxPieces = 48, maxInk = 16;
    std::uint8_t count{}, inkCount{};
    std::uint16_t reserved{};
    Piece pieces[maxPieces]{};
    std::uint32_t ink[maxInk]{};

    bool empty() const noexcept { return !count && !inkCount; }
    /// The piece in a slot, or nullptr (the person's own clothes there).
    const Piece *in(std::size_t slot) const noexcept {
        for (std::size_t i = 0; i < count; ++i)
            if (pieces[i].slot == slot) return &pieces[i];
        return nullptr;
    }
    /// Puts `item` (0 with off: taken off) in a slot; item 0 and off 0 clears the slot. False when the item is not of the
    /// slot or the list is full.
    bool set(std::size_t slot, std::uint32_t item, bool off = false) noexcept {
        if (slot >= larp::creatorSlotCount || int(slot) == larp::creatorInkSlot()) return false;
        if (item) {
            const auto *p = larp::creatorPieceByItem(item);
            if (!p || p->slot != slot) return false;
            off = false;
        }
        for (std::size_t i = 0; i < count; ++i)
            if (pieces[i].slot == slot) {
                if (!item && !off) {
                    for (std::size_t j = i + 1; j < count; ++j) pieces[j - 1] = pieces[j];
                    pieces[--count] = Piece{};
                } else {
                    pieces[i].item = item;
                    pieces[i].off = off ? 1 : 0;
                }
                return true;
            }
        if (!item && !off) return true;
        if (count >= maxPieces) return false;
        pieces[count++] = Piece{item, std::uint8_t(slot), std::uint8_t(off ? 1 : 0), 0};
        return true;
    }
    bool hasInk(std::uint32_t item) const noexcept {
        for (std::size_t i = 0; i < inkCount; ++i)
            if (ink[i] == item) return true;
        return false;
    }
    /// Adds a tattoo (once); false when it is not a tattoo or the list is full.
    bool addInk(std::uint32_t item) noexcept {
        const auto *p = larp::creatorPieceByItem(item);
        if (!p || int(p->slot) != larp::creatorInkSlot()) return false;
        if (hasInk(item)) return true;
        if (inkCount >= maxInk) return false;
        ink[inkCount++] = item;
        return true;
    }
    void removeInk(std::uint32_t item) noexcept {
        for (std::size_t i = 0; i < inkCount; ++i)
            if (ink[i] == item) {
                for (std::size_t j = i + 1; j < inkCount; ++j) ink[j - 1] = ink[j];
                ink[--inkCount] = 0;
                return;
            }
    }
    /// Keeps only what fits a body ('m' or 'f'): a person change keeps the pieces that still fit.
    void fitTo(char body) noexcept {
        Pieces out;
        for (std::size_t i = 0; i < count; ++i) {
            const auto *p = pieces[i].item ? larp::creatorPieceByItem(pieces[i].item) : nullptr;
            if (pieces[i].off || (p && larp::creatorPieceFits(*p, body))) out.pieces[out.count++] = pieces[i];
        }
        for (std::size_t i = 0; i < inkCount; ++i) {
            const auto *p = larp::creatorPieceByItem(ink[i]);
            if (p && larp::creatorPieceFits(*p, body)) out.ink[out.inkCount++] = ink[i];
        }
        *this = out;
    }
    friend bool operator==(const Pieces &a, const Pieces &b) noexcept {
        if (a.count != b.count || a.inkCount != b.inkCount) return false;
        for (std::size_t i = 0; i < a.count; ++i) {
            const Piece *o = b.in(a.pieces[i].slot);
            if (!o || o->item != a.pieces[i].item || o->off != a.pieces[i].off) return false;
        }
        for (std::size_t i = 0; i < a.inkCount; ++i)
            if (a.ink[i] != b.ink[i]) return false;
        return true;
    }
    friend bool operator!=(const Pieces &a, const Pieces &b) noexcept { return !(a == b); }
};
static_assert(std::is_trivially_copyable_v<Pieces>);

inline bool hex8(std::string_view s, std::uint32_t &out) noexcept {
    if (s.size() != 8) return false;
    std::uint32_t v = 0;
    for (const char c : s) {
        const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (d < 0) return false;
        v = (v << 4) | std::uint32_t(d);
    }
    out = v;
    return v != 0;
}

/// "pieces":{...} and "ink":[...] of a JSON object (msix json Value or a stand-in: is_object, object, find, is_string,
/// string, is_array, array). Unknown slots, bad ids and pieces of another slot are left out.
template <class V> void readPieces(const V &data, Pieces &out) {
    out = Pieces{};
    if (!data.is_object()) return;
    if (const V *map = data.find("pieces"); map && map->is_object()) {
        for (const auto &[k, v] : map->object()) {
            const std::string key(k);
            const int slot = larp::creatorSlotIndex(key.c_str());
            if (slot < 0 || !v.is_string()) continue;
            const std::string_view s = v.string();
            std::uint32_t item = 0;
            if (s == "off") out.set(std::size_t(slot), 0, true);
            else if (hex8(s, item)) out.set(std::size_t(slot), item);
        }
    }
    if (const V *list = data.find("ink"); list && list->is_array())
        for (const auto &v : list->array()) {
            std::uint32_t item = 0;
            if (v.is_string() && hex8(v.string(), item)) out.addInk(item);
        }
}

/// "\"pieces\":{...},\"ink\":[...]" (no braces round it), for the request and the look file. False when it does not fit.
inline bool writePiecesJson(const Pieces &p, char *out, std::size_t size) noexcept {
    if (!out || !size) return false;
    std::size_t at = 0;
    const auto add = [&](int n) {
        if (n < 0 || std::size_t(n) >= size - at) return false;
        at += std::size_t(n);
        return true;
    };
    if (!add(std::snprintf(out, size, "\"pieces\":{"))) return false;
    bool first = true;
    for (std::size_t i = 0; i < p.count; ++i) {
        if (p.pieces[i].slot >= larp::creatorSlotCount) continue;
        const char *slot = larp::creatorSlots[p.pieces[i].slot].id, *comma = first ? "" : ",";
        first = false;
        const int n = p.pieces[i].off ? std::snprintf(out + at, size - at, "%s\"%s\":\"off\"", comma, slot)
                                      : std::snprintf(out + at, size - at, "%s\"%s\":\"%08X\"", comma, slot, unsigned(p.pieces[i].item));
        if (!add(n)) return false;
    }
    if (!add(std::snprintf(out + at, size - at, "},\"ink\":["))) return false;
    for (std::size_t i = 0; i < p.inkCount; ++i)
        if (!add(std::snprintf(out + at, size - at, i ? ",\"%08X\"" : "\"%08X\"", unsigned(p.ink[i])))) return false;
    return add(std::snprintf(out + at, size - at, "]"));
}

/// The same from text ("pieces":{"slot":"ID",...} and "ink":["ID",...] anywhere in it), for sixm-look.json.
inline bool readPiecesText(std::string_view text, Pieces &out) {
    out = Pieces{};
    bool any = false;
    if (const auto at = text.find("\"pieces\":{"); at != std::string_view::npos) {
        const auto close = text.find('}', at);
        std::string_view body = text.substr(at + 10, close == std::string_view::npos ? 0 : close - at - 10);
        any = true;
        while (!body.empty()) {
            const auto q1 = body.find('"');
            if (q1 == std::string_view::npos) break;
            const auto q2 = body.find('"', q1 + 1);
            const auto q3 = q2 == std::string_view::npos ? q2 : body.find('"', q2 + 1);
            const auto q4 = q3 == std::string_view::npos ? q3 : body.find('"', q3 + 1);
            if (q4 == std::string_view::npos) break;
            const std::string key(body.substr(q1 + 1, q2 - q1 - 1));
            const std::string_view value = body.substr(q3 + 1, q4 - q3 - 1);
            const int slot = larp::creatorSlotIndex(key.c_str());
            std::uint32_t item = 0;
            if (slot >= 0 && value == "off") out.set(std::size_t(slot), 0, true);
            else if (slot >= 0 && hex8(value, item)) out.set(std::size_t(slot), item);
            body.remove_prefix(q4 + 1);
        }
    }
    if (const auto at = text.find("\"ink\":["); at != std::string_view::npos) {
        const auto close = text.find(']', at);
        std::string_view body = text.substr(at + 7, close == std::string_view::npos ? 0 : close - at - 7);
        any = true;
        while (!body.empty()) {
            const auto q1 = body.find('"');
            if (q1 == std::string_view::npos) break;
            const auto q2 = body.find('"', q1 + 1);
            if (q2 == std::string_view::npos) break;
            std::uint32_t item = 0;
            if (hex8(body.substr(q1 + 1, q2 - q1 - 1), item)) out.addInk(item);
            body.remove_prefix(q2 + 1);
        }
    }
    return any;
}

}  // namespace sixm::look
