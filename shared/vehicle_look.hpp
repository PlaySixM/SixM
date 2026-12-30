#pragma once
// 0.2.43: a vehicle's look (paint, livery, wheels, parts) in one shared text form, so every player's game shows the same
// car. The server keeps one look per spawned car, sends it to the
// players who see the car (vehicle.look, vehicleLookCapability) and takes reports from the games (vehicle-look).
//
// Text: an optional preset (the mod kit's preset, 8 hex digits and ';'), then "SLOT:ITEM" pairs separated by ','
// (8 hex digits each), as _GET_CURRENT_MOD_ITEM_IN_SLOT_ON_VEHICLE reads them:
//     "FDB508CB:00001A2B,96853611:000000FF"            two paint slots
//     "6A3F00C1;FDB508CB:00001A2B"                    a preset and one slot
// parse() takes 1-8 digits of either case (the garage's saved looks, online.garage parse_slots) and gives the canonical
// look: upper-case, 8 digits, slot order kept, a slot named twice keeps its first item, empty items (0) and the tracker
// slot dropped (ViceHook removes trackers from every SixM car), a zero preset dropped. format() writes that form; two
// looks are the same car exactly when their canonical texts are equal. The garage's Lua (parse_slots) gives the same
// text for the same input: tests/core.cpp "vehicle-look" and server/examples/online.garage/test.lua share the strings.
//
// 0.2.43 car colour fix (two-client test 2026-12-18: a car red on its driver's screen, silver on another
// with all 11 slots held): the preset is the car's factory preset, the one the game picks at random for each copy it
// creates and that no native reads back. Every copy, the first reader's included, puts on the look's preset, or for a
// look that names none the one paintSeed picks (vehicle_look_apply.hpp), so every screen builds the car the same way.
//
// Everything a client sends is untrusted: parse() refuses anything else (bad syntax, more than maxSlots slots kept,
// text longer than maxInput) instead of repairing it.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace sixm::vlook {

inline constexpr std::size_t maxSlots = 64;
/// Longest canonical text: "PPPPPPPP;" and 64 x "SSSSSSSS:IIIIIIII" with 63 commas.
inline constexpr std::size_t maxText = 9 + maxSlots * 17 + (maxSlots - 1);
/// Longest text parse() reads (unnormalised input may repeat slots or carry empty items).
inline constexpr std::size_t maxInput = 2304;
/// Police & Emergency > Tracker: ViceHook takes it off every SixM car, so a look never carries it.
inline constexpr std::uint32_t trackerSlot = 0x8C570222u;
/// 0.2.43 fix (two-client test 2026-12-18): car state that every screen shows the same, carried as two slots that
/// are no mod item (never fitted with the mod-item natives; no joaat of a modtype name has this form):
///   radioSlot: the radio station the driver listens to, its JOAAT32 hash (radioOff: switched off). The driver's game
///              reports it with the look (only the driver changes a look), passengers' and viewers' games tune the car.
///   sirenSlot: 1 the siren is on (the server's police cars).
inline constexpr std::uint32_t radioSlot = 0x5AD10001u, sirenSlot = 0x5AD10002u;
inline constexpr std::uint32_t radioOff = 0x077E9145u;  ///< joaat32("OFF"), as GET_RADIO_STATION_NAME returns it (VISE)
/// 0.2.43 fix 3 (two-client test 2026-12-18: a car damaged and smoking, fine on the other screen; the same
/// station but another song): the car's condition and the radio's track, more state slots in the same 0x5AD100xx block,
/// read by the driver's game only and set on every other copy with the game's own natives (vehicle_look_host.inl).
/// Items are never 0 (0 drops a slot): flags carry conditionFlag, healths are offset (health()). "Condition slots" travel
/// in vehicle.look's "state" field, apart from "look": an older 0.2.43 client knows radio and siren only and would try to
/// fit the others as mod items (server/vehicle_looks.hpp Notice).
inline constexpr std::uint32_t bodySlot = 0x5AD10010u;      ///< GET_VEHICLE_BODY_HEALTH (health())
inline constexpr std::uint32_t tyresSlot = 0x5AD10011u;     ///< bit i: tyre i burst, bit 8+i: on the rim (i 0..7)
inline constexpr std::uint32_t windowsSlot = 0x5AD10012u;   ///< bit i: window i broken (i 0..7)
inline constexpr std::uint32_t doorsSlot = 0x5AD10013u;     ///< bit d: door d broken off (d 0..5); bit 8+d: hood (4) or trunk (5) open
inline constexpr std::uint32_t engineSlot = 0x5AD10014u;    ///< GET_VEHICLE_ENGINE_HEALTH (smoke below 400, fire below 0: the game's own)
inline constexpr std::uint32_t tankSlot = 0x5AD10015u;      ///< GET_VEHICLE_PETROL_TANK_HEALTH (a leak and fire: the game's own)
inline constexpr std::uint32_t engineOnSlot = 0x5AD10016u;  ///< 1: the engine runs
inline constexpr std::uint32_t lightsSlot = 0x5AD10017u;    ///< the headlight state (0..7)
inline constexpr std::uint32_t roofSlot = 0x5AD10018u;      ///< GET_CONVERTIBLE_ROOF_STATE (0: raised)
inline constexpr std::uint32_t dirtSlot = 0x5AD10019u;      ///< dirt level 0..15, whole units
inline constexpr std::uint32_t sirenOnSlot = 0x5AD1001Au;   ///< 1: the driver has the siren on (sirenSlot can say on, never off)
inline constexpr std::uint32_t radioTrackSlot = 0x5AD10020u;  ///< the station's current track (GET_CURRENT_TRACK_SOUND_NAME)
/// When that track started: the server's clock (ms, low 32 bits) on the wire, the game's GetTickCount64 (low 32 bits) in
/// the client <-> game mailboxes (LiveVehicles converts).
inline constexpr std::uint32_t radioStartSlot = 0x5AD10021u;
inline constexpr std::uint32_t conditionFlag = 0x80000000u;
/// Every slot that is car state, not a mod item: set with natives, never fitted, never counted for the paint.
inline constexpr bool stateSlot(std::uint32_t slot) { return (slot & 0xFFFFFF00u) == 0x5AD10000u; }
/// The state slots an older 0.2.43 client does not know (everything but radio and siren): sent apart ("state").
inline constexpr bool conditionSlot(std::uint32_t slot) { return stateSlot(slot) && slot != radioSlot && slot != sirenSlot; }
/// A health (-4000 .. 1000 in the game) as a condition item, in steps of 10 (a burning engine's slow fall is not news on
/// every read), and back.
inline std::uint32_t health(float h) {
    if (!(h == h)) h = 1000;  // NaN
    const float q = std::clamp(h, -4000.f, 1000.f) + 4000.f;
    return conditionFlag | std::uint32_t(int(q / 10.f + .5f) * 10);
}
inline float healthOf(std::uint32_t item) { return float(item & ~conditionFlag) - 4000.f; }
inline constexpr std::uint32_t flags(std::uint32_t v) { return conditionFlag | (v & ~conditionFlag); }
inline constexpr std::uint32_t flagsOf(std::uint32_t item) { return item & ~conditionFlag; }

struct Slot {
    std::uint32_t slot{}, item{};
    bool operator==(const Slot &) const = default;
};
/// A look as the games exchange it (trivially copyable: it crosses the client <-> game mailboxes).
struct Look {
    std::uint32_t preset{};  ///< the kit preset's hash (0: none)
    std::uint32_t count{};   ///< slots used
    std::array<Slot, maxSlots> slots{};
    bool empty() const { return !preset && !count; }
    bool operator==(const Look &o) const {
        if (preset != o.preset || count != o.count) return false;
        for (std::uint32_t i = 0; i < count && i < maxSlots; ++i)
            if (!(slots[i] == o.slots[i])) return false;
        return true;
    }
    /// The item this look puts in `slot` (0: none).
    std::uint32_t itemIn(std::uint32_t slot) const {
        for (std::uint32_t i = 0; i < count && i < maxSlots; ++i)
            if (slots[i].slot == slot) return slots[i].item;
        return 0;
    }
    /// Whether it says anything about the paint and parts (a preset or a mod-item slot), not only state slots.
    bool hasPaint() const {
        if (preset) return true;
        for (std::uint32_t i = 0; i < count && i < maxSlots; ++i)
            if (!stateSlot(slots[i].slot)) return true;
        return false;
    }
};
static_assert(std::is_trivially_copyable_v<Look>);

/// Adds a slot read from a game the canonical way: an empty item, the tracker, a slot already present or a full look
/// is skipped. False when the look is full and the slot was not added.
inline bool add(Look &look, std::uint32_t slot, std::uint32_t item) {
    if (!slot || !item || slot == trackerSlot) return true;
    for (std::uint32_t i = 0; i < look.count; ++i)
        if (look.slots[i].slot == slot) return true;
    if (look.count >= maxSlots) return false;
    look.slots[look.count++] = {slot, item};
    return true;
}

/// Puts `item` in `slot`, replacing what the look had there (0: the slot taken out). False when the look is full.
inline bool put(Look &look, std::uint32_t slot, std::uint32_t item) {
    for (std::uint32_t i = 0; i < look.count && i < maxSlots; ++i) {
        if (look.slots[i].slot != slot) continue;
        if (item) {
            look.slots[i].item = item;
        } else {
            for (std::uint32_t j = i + 1; j < look.count && j < maxSlots; ++j) look.slots[j - 1] = look.slots[j];
            look.slots[--look.count] = {};
        }
        return true;
    }
    return !item || add(look, slot, item);
}

namespace detail {
inline bool hex(std::string_view s, std::uint32_t &out) {
    if (s.empty() || s.size() > 8) return false;
    std::uint32_t v = 0;
    for (char c : s) {
        unsigned d;
        if (c >= '0' && c <= '9') d = unsigned(c - '0');
        else if (c >= 'a' && c <= 'f') d = unsigned(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = unsigned(c - 'A' + 10);
        else return false;
        v = v << 4 | d;
    }
    out = v;
    return true;
}
inline void put(std::string &out, std::uint32_t v) {
    static constexpr char digits[] = "0123456789ABCDEF";
    for (int shift = 28; shift >= 0; shift -= 4) out += digits[(v >> shift) & 0xF];
}
} // namespace detail

/// The canonical look of `text`, or nothing when the text is not a valid look. "" is the empty look.
inline std::optional<Look> parse(std::string_view text) {
    Look look{};
    if (text.size() > maxInput) return std::nullopt;
    if (const auto semi = text.find(';'); semi != std::string_view::npos) {
        if (!detail::hex(text.substr(0, semi), look.preset)) return std::nullopt;
        text.remove_prefix(semi + 1);
    }
    if (text.empty()) return look;
    while (true) {
        const auto comma = text.find(',');
        const auto pair = text.substr(0, comma);
        const auto colon = pair.find(':');
        std::uint32_t slot{}, item{};
        if (colon == std::string_view::npos || !detail::hex(pair.substr(0, colon), slot) || !detail::hex(pair.substr(colon + 1), item))
            return std::nullopt;  // also an empty pair: ",,", a leading or trailing ','
        if (!add(look, slot, item)) return std::nullopt;  // more than maxSlots slots kept
        if (comma == std::string_view::npos) break;
        text.remove_prefix(comma + 1);
    }
    return look;
}

/// The canonical text of a look (at most maxText characters).
inline std::string format(const Look &look) {
    std::string out;
    out.reserve(maxText);
    if (look.preset) {
        detail::put(out, look.preset);
        out += ';';
    }
    for (std::uint32_t i = 0; i < look.count && i < maxSlots; ++i) {
        if (i) out += ',';
        detail::put(out, look.slots[i].slot);
        out += ':';
        detail::put(out, look.slots[i].item);
    }
    return out;
}

/// `text` in canonical form, or nothing when it is not a valid look.
inline std::optional<std::string> canonical(std::string_view text) {
    const auto look = parse(text);
    return look ? std::optional<std::string>(format(*look)) : std::nullopt;
}

/// A look in two: what every 0.2.43 client knows (paint, parts, radio, siren) and the condition slots (conditionSlot).
inline std::pair<Look, Look> split(const Look &look) {
    std::pair<Look, Look> out{};
    out.first.preset = look.preset;
    for (std::uint32_t i = 0; i < look.count && i < maxSlots; ++i)
        add(conditionSlot(look.slots[i].slot) ? out.second : out.first, look.slots[i].slot, look.slots[i].item);
    return out;
}
/// `look` with the condition slots of `state` (vehicle.look "look" and "state" together again). Other slots in `state`
/// are ignored; a full look keeps what fits.
inline Look merge(Look look, const Look &state) {
    for (std::uint32_t i = 0; i < state.count && i < maxSlots; ++i)
        if (conditionSlot(state.slots[i].slot)) add(look, state.slots[i].slot, state.slots[i].item);
    return look;
}
/// 0.2.43 car colour fix: the paint and parts of a look alone (no preset, no state slot), the part every copy of the car
/// must show the same.
inline Look paintPart(const Look &look) {
    Look out{};
    for (std::uint32_t i = 0; i < look.count && i < maxSlots; ++i)
        if (!stateSlot(look.slots[i].slot)) add(out, look.slots[i].slot, look.slots[i].item);
    return out;
}
/// A number every game computes the same from the same look (FNV-1a 64 over paintPart's canonical text): it picks the
/// factory preset of a look that names none (adapters/larp/vehicle_look_apply.hpp pickPreset). Radio, condition and the
/// preset itself never change it, so a driver's later reports keep the car on the same preset.
inline std::uint64_t paintSeed(const Look &look) {
    std::uint64_t h = 0xCBF29CE484222325ull;
    for (const char c : format(paintPart(look))) h = (h ^ std::uint8_t(c)) * 0x100000001B3ull;
    return h;
}
/// The radio track's start is read anew each time (a few ms off) and converted between clocks: two looks the same but for
/// a start less than this apart are the same car.
inline constexpr std::uint32_t radioStartSlackMs = 1500;
inline bool sameCar(const Look &a, const Look &b) {
    if (a.preset != b.preset || a.count != b.count) return false;
    for (std::uint32_t i = 0; i < a.count && i < maxSlots; ++i) {
        const auto &x = a.slots[i], &y = b.slots[i];
        if (x.slot != y.slot) return false;
        if (x.item == y.item) continue;
        if (x.slot != radioStartSlot) return false;
        const auto d = std::int32_t(x.item - y.item);
        if (d > std::int32_t(radioStartSlackMs) || d < -std::int32_t(radioStartSlackMs)) return false;
    }
    return true;
}

/// The slots a game reads to capture a car's look (paint first, so a full look never cuts it off), as the SixM Menu's
/// part list names them (Kerosene data/vehicle_parts.txt, slot = joaat of its name in _common/modtypes). Only what
/// other players see: no performance parts, no tracker.
inline constexpr std::uint32_t lookSlots[] = {
    0xFDB508CBu, 0x96853611u, 0x5A3D8325u, 0x32A87BF6u,  // Primary, Secondary, Pearlescent / Third paint, secondary paint
    0xE2A9482Fu, 0xCA4430C4u,                            // Fourth, Fifth Paint
    0x6111A819u, 0x0EE0D415u, 0xAF7C31ECu, 0x6B7CD98Du, 0xFCC27E2Bu,  // Primary .. Fifth Premix
    0x45080836u, 0x1B060A0Cu,                            // Factory Paint, Paint Type
    0x805D8F10u, 0x46268FEEu, 0xD2D6ADDCu,               // Livery / Wrap, Livery Layer 2, Trim
    0x129C95B7u,                                         // Bike Colorway
    0x975AC445u, 0xE3BFB1ACu, 0x9377C44Bu, 0x69916BD7u, 0x607F6345u,  // Rims, Rim Colorway, Factory Rims, Rim Paint Type, Rim Livery
    0x90C4FF07u, 0xE2F7859Bu,                            // Tires, Calipers
    0x659DA09Bu, 0xB55E9119u, 0xE7A4B1F5u, 0x8D48FD33u, 0xA0E3AB7Fu, 0x8CB81681u,  // Hood, Trunk, Bumpers, Side Skirts, Spoiler
    0xEF9F3DC2u, 0xBC96A7E5u, 0xF6A0EA1Cu, 0x7057084Cu, 0x80116E55u,  // Fenders, Roof, Aero, Bull Bars, Exhaust
    0x63E56DDFu, 0x11AF89BAu,                            // Bodywork, Styling
    0x1E614435u, 0x1EAD7C99u, 0x95786AEBu, 0x253270ABu,  // Headlights, Headlight / Tail Light Tint, Roof Lights
    0x75139CD6u, 0x1466F110u, 0x312AAB15u, 0x40C38113u, 0x8FA5BFC6u,  // Window tints, Factory Window Tint
    0x290F4879u, 0x3DF45510u,                            // Sirens, Light Bar
    0x5F2AC772u,                                         // Plate Style
};
static_assert(std::size(lookSlots) <= maxSlots);

} // namespace sixm::vlook
