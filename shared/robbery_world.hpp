#pragma once
// 0.2.43 shared robbery world state (robberyWorldCapability, protocol/codec.hpp; server/robbery_world.hpp,
// adapters/larp/robbery_world_channel.hpp, adapters/larp/robbery_world_host.inl).
//
// GTA VI runs a robbery in the robbing player's own game: its scripts break the jewellery case's glass, loot the rings,
// open the vault door, plant the thermite. Nothing of that is networked by the engine. SixM mirrors it: the robber's
// game reports each change of a robbery "fixture" (a world object of the place, found by its model at its position), the
// server checks it and keeps one state per place, and every other game near the place puts the same object into the same
// state with the game's own natives (the case's glass broken, the loot marked looted and hidden, the door at the same
// open ratio, a copy of the charge, the game's own explosion) and plays the robber's clip on the robber's replica.
//
// This header is the shared vocabulary, pure and every platform (tests/robbery_world.cpp):
//   * kinds and state flags, which flags a kind can have, the action a change shows;
//   * the catalogue: which models are fixtures (the server's config, sent to the games), defaults from the research;
//   * the report command a client sends: "robbery-fixture <site> <kind> <model> <x> <y> <z> <value> <flags> [<dict> <clip>]"
//     (server frame, metres; site 8 hex digits, model 16, flags 2, dict/clip 8: joaat of the robber's anim, 0 none);
//   * the fixture list of a "robbery.site" notice: entries "kind,model,x,y,z,value,flags,actor,age,serial,mine,dict,clip"
//     separated by ';' (actor: the wire entity of the player who made the last change, age: ms since that change);
//   * the catalogue text of a "robbery.world" notice: "kind:model[:after]:reach" separated by ',', and the clips per
//     action "action:dict:clip:ms" separated by ','.
// Everything a client sends is untrusted: the parsers refuse anything else rather than repair it.
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::rworld {

/// The game's 64-bit asset key of a model name (low 64 bits of MurmurHash3_x64_128, seed 0, lower case): the same function
/// as shared/presentation.hpp murmur64 (tests/robbery_world.cpp compares them).
constexpr std::uint64_t modelKey(std::string_view name) {
    constexpr std::uint64_t c1 = 0x87C37B91114253D5ull, c2 = 0x4CF5AD432745937Full;
    auto rotl = [](std::uint64_t x, int r) { return (x << r) | (x >> (64 - r)); };
    auto fmix = [](std::uint64_t k) {
        k ^= k >> 33; k *= 0xFF51AFD7ED558CCDull;
        k ^= k >> 33; k *= 0xC4CEB9FE1A85EC53ull;
        return k ^ (k >> 33);
    };
    auto byte = [&](std::size_t i) -> std::uint64_t {
        const char c = name[i];
        return std::uint8_t(c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c);
    };
    std::uint64_t h1 = 0, h2 = 0;
    const std::size_t n = name.size(), blocks = n / 16;
    for (std::size_t b = 0; b < blocks; ++b) {
        std::uint64_t k1 = 0, k2 = 0;
        for (int i = 7; i >= 0; --i) {
            k1 = (k1 << 8) | byte(b * 16 + std::size_t(i));
            k2 = (k2 << 8) | byte(b * 16 + 8 + std::size_t(i));
        }
        k1 *= c1; k1 = rotl(k1, 31); k1 *= c2; h1 ^= k1;
        h1 = rotl(h1, 27); h1 += h2; h1 = h1 * 5 + 0x52DCE729;
        k2 *= c2; k2 = rotl(k2, 33); k2 *= c1; h2 ^= k2;
        h2 = rotl(h2, 31); h2 += h1; h2 = h2 * 5 + 0x38495AB5;
    }
    const std::size_t tail = blocks * 16, rest = n - tail;
    std::uint64_t k1 = 0, k2 = 0;
    for (std::size_t i = rest; i > 8; --i) k2 ^= byte(tail + i - 1) << ((i - 9) * 8);
    if (rest > 8) { k2 *= c2; k2 = rotl(k2, 33); k2 *= c1; h2 ^= k2; }
    for (std::size_t i = rest < 8 ? rest : 8; i > 0; --i) k1 ^= byte(tail + i - 1) << ((i - 1) * 8);
    if (rest > 0) { k1 *= c1; k1 = rotl(k1, 31); k1 *= c2; h1 ^= k1; }
    h1 ^= n; h2 ^= n;
    h1 += h2; h2 += h1;
    h1 = fmix(h1); h2 = fmix(h2);
    return h1 + h2;
}
static_assert(modelKey("player_story000_00") == 0x6B13B6B43F959856ull);
static_assert(modelKey("mint_door_vault_01a_1m1_r") == 0x6019027016986FC1ull);  // a Bank-Heist-Mod vault door key

/// GTA VI's 32-bit joaat (anim dicts and clips, entity sets, events; lower case).
constexpr std::uint32_t joaat(std::string_view s) {
    std::uint32_t h = 0;
    for (const char ch : s) {
        h += std::uint8_t(ch >= 'A' && ch <= 'Z' ? char(ch - 'A' + 'a') : ch);
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    h += h << 15;
    return h;
}
static_assert(joaat("unlocksafe") == 0x5900E392u && joaat("empty_safe") == 0x11D9C27Fu);

// ---- kinds, flags, actions ------------------------------------------------------------------------------------------
enum Kind : std::uint8_t {
    none = 0,
    glassCase = 1,  ///< a jewellery display: one fragment prop whose glass breaks (no separate broken model)
    loot = 2,       ///< a ring, watch, necklace, cash pile or strap: taken = looted and gone
    till = 3,       ///< a register: broken, emptied
    safe = 4,       ///< a safe: its door open (door ratio when it has one), emptied
    door = 5,       ///< a door of the place (door system: the open ratio)
    vault = 6,      ///< a vault door (door system ratio; broken = blown, e.g. its damaged model)
    keypad = 7,     ///< a keypad or scanner: used (the code entered, hacked); broken
    charge = 8,     ///< a thermite or shaped charge: planted (where), then exploded
    trolley = 9,    ///< a cash trolley: emptied
    shutter = 10,   ///< a shutter or roller door: open ratio, broken
    entitySet = 11, ///< an interior entity set (damaged dressing): model = the set's joaat, value 1 active / 0 inactive
};
inline constexpr std::uint8_t maxKind = entitySet;
inline constexpr std::array<std::string_view, maxKind + 1> kindNames{"",     "case",   "loot",   "till",    "safe",    "door",
                                                                     "vault", "keypad", "charge", "trolley", "shutter", "entityset"};
inline std::uint8_t kindFrom(std::string_view name) {
    for (std::uint8_t k = 1; k <= maxKind; ++k)
        if (kindNames[k] == name) return k;
    return none;
}
inline std::string_view kindName(std::uint8_t k) { return k <= maxKind ? kindNames[k] : std::string_view{}; }

enum Flag : std::uint8_t {
    broken = 1,    ///< glass or fragment broken, a till smashed, a vault door blown
    taken = 2,     ///< looted: the loot gone, the till/safe/trolley emptied
    open = 4,      ///< a door, vault, safe or shutter open (value: the door ratio)
    used = 8,      ///< a keypad used; an entity set changed (value: 1 active, 0 inactive)
    planted = 16,  ///< a charge placed (position and value = heading, degrees)
    exploded = 32, ///< a charge went off
    gone = 64,     ///< server only: a planted charge that will never go off here (its planter left, or it timed out)
};
inline constexpr std::uint8_t reportableFlags = broken | taken | open | used | planted | exploded;
/// The flags a kind can have.
constexpr std::uint8_t allowedFlags(std::uint8_t kind) {
    switch (kind) {
    case glassCase: return broken | taken;
    case loot: return taken;
    case till: return broken | taken | open;
    case safe: return open | taken | broken;
    case door: return open | broken;
    case vault: return open | broken;
    case keypad: return used | broken;
    case charge: return planted | exploded;
    case trolley: return taken;
    case shutter: return open | broken;
    case entitySet: return used;
    default: return 0;
    }
}
/// Kinds whose `value` may change back and forth (a door's ratio, an entity set on/off); every other flag only rises.
constexpr bool valued(std::uint8_t kind) { return kind == door || kind == vault || kind == safe || kind == shutter || kind == entitySet; }
/// Kinds identified by model alone within a site (an entity set has no object position).
constexpr bool sitewide(std::uint8_t kind) { return kind == entitySet; }

enum Action : std::uint8_t { noAction = 0, smash = 1, grab = 2, openUp = 3, useKeypad = 4, plant = 5 };
inline constexpr std::uint8_t maxAction = plant;
inline constexpr std::array<std::string_view, maxAction + 1> actionNames{"", "smash", "grab", "open", "keypad", "plant"};
inline std::uint8_t actionFrom(std::string_view name) {
    for (std::uint8_t a = 1; a <= maxAction; ++a)
        if (actionNames[a] == name) return a;
    return noAction;
}
/// What the robber did when `added` flags appeared on a fixture of `kind` (what viewers play on the robber's replica).
constexpr std::uint8_t actionOf(std::uint8_t kind, std::uint8_t added) {
    if (kind == entitySet || kind == charge) return (added & planted) ? plant : noAction;
    if (added & used) return useKeypad;
    if (added & broken) return smash;
    if (added & taken) return grab;
    if ((added & open) && (kind == till || kind == safe)) return openUp;  // a door opening shows the door, not a clip
    return noAction;
}

// ---- text helpers ---------------------------------------------------------------------------------------------------
namespace detail {
inline bool hex(std::string_view s, std::size_t maxDigits, std::uint64_t &out) {
    if (s.empty() || s.size() > maxDigits) return false;
    std::uint64_t v = 0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v, 16);
    if (r.ec != std::errc{} || r.ptr != s.data() + s.size()) return false;
    out = v;
    return true;
}
inline bool real(std::string_view s, float lo, float hi, float &out) {
    if (s.empty() || s.size() > 16) return false;
    float v = 0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec != std::errc{} || r.ptr != s.data() + s.size() || !std::isfinite(v) || v < lo || v > hi) return false;
    out = v;
    return true;
}
inline bool whole(std::string_view s, std::uint64_t hi, std::uint64_t &out) {
    if (s.empty() || s.size() > 20) return false;
    std::uint64_t v = 0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v, 10);
    if (r.ec != std::errc{} || r.ptr != s.data() + s.size() || v > hi) return false;
    out = v;
    return true;
}
inline std::vector<std::string_view> split(std::string_view s, char sep) {
    std::vector<std::string_view> out;
    if (s.empty()) return out;
    std::size_t at = 0;
    while (true) {
        const auto next = s.find(sep, at);
        out.push_back(s.substr(at, next == std::string_view::npos ? std::string_view::npos : next - at));
        if (next == std::string_view::npos) break;
        at = next + 1;
    }
    return out;
}
/// A value as the wire writes it (2 decimals; -0 written as 0).
inline std::string num(float v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.2f", double(v));
    std::string s = b;
    if (s == "-0.00") s = "0.00";
    return s;
}
}  // namespace detail

inline constexpr float maxCoord = 100000.f;  ///< metres from the server frame's origin
inline constexpr float maxValue = 360.f;     ///< |value|: a door ratio (-1..1), a heading (degrees), 0/1

struct Anim {
    std::uint32_t dict{}, clip{};  ///< joaat of the anim dict and clip the robber's game played (0: none known)
    bool operator==(const Anim &) const = default;
    bool any() const { return dict && clip; }
};

// ---- the report a client sends --------------------------------------------------------------------------------------
struct Report {
    std::uint32_t site{};   ///< the game's robbery site the reporter is at (_GET_NEAREST_ROBBERY_SITE)
    std::uint8_t kind{};
    std::uint64_t model{};  ///< model key (entity set: its joaat)
    float x{}, y{}, z{};    ///< server frame, metres
    float value{};          ///< door ratio, charge heading (degrees), entity set 1/0; else 0
    std::uint8_t flags{};
    Anim anim{};
};
inline constexpr std::string_view reportCommand = "robbery-fixture";
inline std::string format(const Report &r) {
    char b[200];
    std::snprintf(b, sizeof b, "robbery-fixture %08x %s %016llx %s %s %s %s %02x", unsigned(r.site), std::string(kindName(r.kind)).c_str(),
                  static_cast<unsigned long long>(r.model), detail::num(r.x).c_str(), detail::num(r.y).c_str(), detail::num(r.z).c_str(),
                  detail::num(r.value).c_str(), unsigned(r.flags));
    std::string s = b;
    if (r.anim.any()) {
        std::snprintf(b, sizeof b, " %08x %08x", unsigned(r.anim.dict), unsigned(r.anim.clip));
        s += b;
    }
    return s;
}
/// The words of a "robbery-fixture" command (words[0] the name). Refuses anything but the exact form.
inline std::optional<Report> parseReport(const std::vector<std::string> &w) {
    if ((w.size() != 9 && w.size() != 11) || w[0] != reportCommand) return std::nullopt;
    Report r;
    std::uint64_t v = 0;
    if (!detail::hex(w[1], 8, v) || !v) return std::nullopt;
    r.site = std::uint32_t(v);
    r.kind = kindFrom(w[2]);
    if (!r.kind) return std::nullopt;
    if (!detail::hex(w[3], 16, r.model) || !r.model) return std::nullopt;
    if (!detail::real(w[4], -maxCoord, maxCoord, r.x) || !detail::real(w[5], -maxCoord, maxCoord, r.y) ||
        !detail::real(w[6], -maxCoord, maxCoord, r.z) || !detail::real(w[7], -maxValue, maxValue, r.value))
        return std::nullopt;
    if (!detail::hex(w[8], 2, v) || !v || (v & ~std::uint64_t(reportableFlags)) || (v & ~std::uint64_t(allowedFlags(r.kind))))
        return std::nullopt;
    r.flags = std::uint8_t(v);
    if (w.size() == 11) {
        std::uint64_t d = 0, c = 0;
        if (!detail::hex(w[9], 8, d) || !detail::hex(w[10], 8, c) || !d || !c) return std::nullopt;
        r.anim = {std::uint32_t(d), std::uint32_t(c)};
    }
    return r;
}

// ---- a site's fixtures as the server sends them ---------------------------------------------------------------------
struct Fixture {
    std::uint8_t kind{}, flags{};
    bool mine{};            ///< the viewer's own change (its game already shows it: no copy, FX or replica clip)
    std::uint64_t model{};
    float x{}, y{}, z{}, value{};
    std::uint64_t actor{};  ///< wire entity of the player who made the last change (0: the server, or unknown)
    std::uint32_t ageMs{};  ///< since that change, when the server sent it
    std::uint32_t serial{}; ///< the fixture's change serial (server-wide, rises with every change)
    Anim anim{};
    bool operator==(const Fixture &) const = default;
};
inline constexpr std::size_t maxFixtures = 96;   ///< per site
inline constexpr std::size_t partFixtures = 24;  ///< per notice (a notice must stay under 4096 bytes)
inline std::string formatFixtures(const Fixture *f, std::size_t n) {
    std::string s;
    char b[240];
    for (std::size_t i = 0; i < n; ++i) {
        const auto &x = f[i];
        std::snprintf(b, sizeof b, "%s%u,%016llx,%s,%s,%s,%s,%02x,%llu,%u,%u,%u,%08x,%08x", i ? ";" : "", unsigned(x.kind),
                      static_cast<unsigned long long>(x.model), detail::num(x.x).c_str(), detail::num(x.y).c_str(), detail::num(x.z).c_str(),
                      detail::num(x.value).c_str(), unsigned(x.flags), static_cast<unsigned long long>(x.actor), unsigned(x.ageMs),
                      unsigned(x.serial), x.mine ? 1u : 0u, unsigned(x.anim.dict), unsigned(x.anim.clip));
        s += b;
    }
    return s;
}
inline std::optional<std::vector<Fixture>> parseFixtures(std::string_view text) {
    std::vector<Fixture> out;
    if (text.empty()) return out;
    if (text.size() > 8192) return std::nullopt;
    for (const auto entry : detail::split(text, ';')) {
        const auto p = detail::split(entry, ',');
        if (p.size() != 13 || out.size() >= partFixtures) return std::nullopt;
        Fixture f;
        std::uint64_t v = 0;
        if (!detail::whole(p[0], maxKind, v) || !v) return std::nullopt;
        f.kind = std::uint8_t(v);
        if (!detail::hex(p[1], 16, f.model) || !f.model) return std::nullopt;
        if (!detail::real(p[2], -maxCoord, maxCoord, f.x) || !detail::real(p[3], -maxCoord, maxCoord, f.y) ||
            !detail::real(p[4], -maxCoord, maxCoord, f.z) || !detail::real(p[5], -maxValue, maxValue, f.value))
            return std::nullopt;
        if (!detail::hex(p[6], 2, v) || (v & ~std::uint64_t(reportableFlags | gone))) return std::nullopt;
        f.flags = std::uint8_t(v);
        if (!detail::whole(p[7], ~std::uint64_t(0), f.actor)) return std::nullopt;
        if (!detail::whole(p[8], 0xFFFFFFFFull, v)) return std::nullopt;
        f.ageMs = std::uint32_t(v);
        if (!detail::whole(p[9], 0xFFFFFFFFull, v)) return std::nullopt;
        f.serial = std::uint32_t(v);
        if (!detail::whole(p[10], 1, v)) return std::nullopt;
        f.mine = v != 0;
        std::uint64_t d = 0, c = 0;
        if (!detail::hex(p[11], 8, d) || !detail::hex(p[12], 8, c)) return std::nullopt;
        f.anim = {std::uint32_t(d), std::uint32_t(c)};
        out.push_back(f);
    }
    return out;
}

// ---- the catalogue: which models are fixtures -----------------------------------------------------------------------
struct Entry {
    std::uint8_t kind{};
    std::uint64_t model{};
    std::uint64_t after{};  ///< the model the object becomes when its fixture is done (a model swap, e.g. a blown vault door); 0 none
    float reach{2.5f};      ///< metres: how far from the object the robber stands (the server's range check, the game's scan)
    bool operator==(const Entry &) const = default;
};
inline constexpr std::size_t maxCatalogue = 96;
inline constexpr float maxReach = 8.f;
inline std::string formatCatalogue(const std::vector<Entry> &c) {
    std::string s;
    char b[96];
    for (std::size_t i = 0; i < c.size(); ++i) {
        if (c[i].after)
            std::snprintf(b, sizeof b, "%s%u:%016llx:%016llx:%.1f", i ? "," : "", unsigned(c[i].kind),
                          static_cast<unsigned long long>(c[i].model), static_cast<unsigned long long>(c[i].after), double(c[i].reach));
        else
            std::snprintf(b, sizeof b, "%s%u:%016llx:%.1f", i ? "," : "", unsigned(c[i].kind), static_cast<unsigned long long>(c[i].model),
                          double(c[i].reach));
        s += b;
    }
    return s;
}
inline std::optional<std::vector<Entry>> parseCatalogue(std::string_view text) {
    std::vector<Entry> out;
    if (text.empty()) return out;
    for (const auto entry : detail::split(text, ',')) {
        const auto p = detail::split(entry, ':');
        if ((p.size() != 3 && p.size() != 4) || out.size() >= maxCatalogue) return std::nullopt;
        Entry e;
        std::uint64_t v = 0;
        if (!detail::whole(p[0], maxKind, v) || !v) return std::nullopt;
        e.kind = std::uint8_t(v);
        if (!detail::hex(p[1], 16, e.model) || !e.model) return std::nullopt;
        if (p.size() == 4 && (!detail::hex(p[2], 16, e.after) || !e.after)) return std::nullopt;
        if (!detail::real(p.back(), 0.5f, maxReach, e.reach)) return std::nullopt;
        out.push_back(e);
    }
    return out;
}

/// The interior entity sets of robbery places (heist-research.md section 4: every jewellery and pawn interior, the banks,
/// the stores, gas stations and liquor stores; the names are unknown). The game module watches these in the interior the
/// robber stands in; the server takes reports of these only (IN-GAME CHECK H10 tells which one is the robbed dressing).
inline constexpr std::array<std::uint32_t, 19> robberyEntitySets{
    0xC5A40B64u, 0x63F3F5D2u, 0xDEEA72E1u, 0x4EE6EF8Au, 0xCCEFFE1Fu,                                      // jewellery, pawn
    0x2F0A6F59u, 0x76457DD2u, 0x5F9A507Cu, 0x8EF9AF3Au, 0x79288398u, 0xC2E09703u, 0xB19EF484u, 0xE36B5818u,  // banks
    0x84969650u, 0xD178B3C1u,                                                                               // banks (ground floor)
    0x7C82524Du, 0x1728AC69u, 0x17D04B4Bu, 0xBA85A1C5u};                                                   // stores, gas, liquor
inline bool robberyEntitySet(std::uint64_t set) {
    for (const auto s : robberyEntitySets)
        if (s == set) return true;
    return false;
}

/// The clip viewers play on the robber's replica for an action when the robber's game reported none (config; empty by
/// default: the robbery scripts mostly use anim scenes, whose clips are not known yet, heist-research.md).
struct ActionAnim {
    std::uint8_t action{};
    Anim anim{};
    std::uint32_t ms{1500};
    bool operator==(const ActionAnim &) const = default;
};
inline constexpr std::size_t maxActionAnims = 16;
inline std::string formatActionAnims(const std::vector<ActionAnim> &a) {
    std::string s;
    char b[64];
    for (std::size_t i = 0; i < a.size(); ++i) {
        std::snprintf(b, sizeof b, "%s%u:%08x:%08x:%u", i ? "," : "", unsigned(a[i].action), unsigned(a[i].anim.dict), unsigned(a[i].anim.clip),
                      unsigned(a[i].ms));
        s += b;
    }
    return s;
}
inline std::optional<std::vector<ActionAnim>> parseActionAnims(std::string_view text) {
    std::vector<ActionAnim> out;
    if (text.empty()) return out;
    for (const auto entry : detail::split(text, ',')) {
        const auto p = detail::split(entry, ':');
        if (p.size() != 4 || out.size() >= maxActionAnims) return std::nullopt;
        ActionAnim a;
        std::uint64_t v = 0, d = 0, c = 0;
        if (!detail::whole(p[0], maxAction, v) || !v) return std::nullopt;
        a.action = std::uint8_t(v);
        if (!detail::hex(p[1], 8, d) || !detail::hex(p[2], 8, c) || !d || !c) return std::nullopt;
        a.anim = {std::uint32_t(d), std::uint32_t(c)};
        if (!detail::whole(p[3], 20000, v) || v < 100) return std::nullopt;
        a.ms = std::uint32_t(v);
        out.push_back(a);
    }
    return out;
}

/// The built-in catalogue (gameplay.toml [robbery_world] fixtures replaces it): the robbery props named in
/// Object names seen in the game and the Bank-Heist-Mod's vault
/// door and vault cash keys (that mod opens all eight bank vaults on 1.0.2.1). Which of them the free-roam robberies
/// really use is IN-GAME CHECK H2 (heist-sync-probes.md): a model no robbery touches costs one lookup and nothing else.
inline const std::vector<Entry> &defaultCatalogue() {
    static const std::vector<Entry> c = [] {
        std::vector<Entry> v;
        [[maybe_unused]] auto add = [&](std::uint8_t kind, std::string_view name, float reach) { v.push_back({kind, modelKey(name), 0, reach}); };
        [[maybe_unused]] auto key = [&](std::uint8_t kind, std::uint64_t k, float reach) { v.push_back({kind, k, 0, reach}); };
#include "robbery_models.inc"
        return v;
    }();
    return c;
}

}  // namespace sixm::rworld
