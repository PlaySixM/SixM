#pragma once
// SixM Online on the pause map (request 2026-12-15): every blip kind SixM Online puts on the map, as the
// game draws it and as the map's left-hand list (the map index) can file it.
//
// How the game builds that list: the code data provider
// UiMapDataProvider reads platform:/data/ui/loose/map/controllers/mapcontroller.zmt. Its legend trees, one per game
// mode ("Story000"), hold pages named by text labels; each page lists filter groups, a group being a filter key
// (a list of blip styles and modifiers) and optionally the blip name labels it is limited to. A blip is filed by
// its style, and within a style by the name label it carries. So SixM's blips keep the game's own styles (icons,
// categories) and carry one name label per kind, and tools/freeroam/map-legend.json adds an Online section whose
// groups match exactly those style and label pairs (built by tools/freeroam/New-MapLegend.ps1).
//
// This table is the one place a kind's style and name label are chosen: shared/presentation.hpp (blipStyle) and the
// Larp presenter (the label it applies) read it, and tests/map-legend.ps1 checks map-legend.json against it.
#include <array>
#include <cstdint>
#include <string_view>

namespace sixm::map_legend {

/// RAGE's one-at-a-time hash of a name, lowercased (text labels, blip styles, filter keys).
constexpr std::uint32_t joaat(std::string_view s) {
    std::uint32_t h = 0;
    for (char c : s) {
        const auto u = static_cast<unsigned char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
        h += u;
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    h += h << 15;
    return h;
}

struct Kind {
    std::string_view kind;    ///< the "kind" of an online.blips entry
    std::uint32_t style;      ///< the game's blip style (icon, category, colour)
    std::uint32_t nameLabel;  ///< the game text label the blip is named with; 0: the style's own name stays
    bool sixmColour;          ///< SixM's lavender (BLIP_MODIFIER_MISSION_SIDE); false: the game's look. The modifier also
                              ///< sets the range to "Always" (blip_data), so a place with it sits on the minimap's edge
                              ///< from anywhere: places meant for the big map only must not have it
    std::string_view entry;   ///< the Online entry of the map index that lists it; "": not listed there
};

// Name labels are the game's own (global text table) so they always resolve: "Races", "Apartment", "Pool",
// "Mini Golf", "Work" (co-op mission starts), "Player" and "Personal Vehicle". The pause map shows a blip's name when
// the cursor rests on it; a blip with no name shows nothing.
// The game has no "Mission", "Missions" or "Online" text
// (none of the 1,115 American tables), so missions use "Work" (0x2A3D5DC9). Race checkpoints keep the game's objective
// look, unnamed as the game makes them.
//
// 0.2.47: every place that pays has a kind of its own, on the whole map. The places from "home_sale" to "robbery" use the
// game's shop styles: their range in blip_data is BR_IN_ZOOM_LEVEL, so the big map shows them all and the minimap only
// those nearby, as the game's own shops. The style is only the range, colour and category; icon and name are set after.
// None of them is named by a filter of the stock map controller, and no two kinds share one, so the map's list and the
// Online switch (adapters/larp/map_filter.hpp) can tell them apart. The game has no text for "Business", a drug dealer's
// or a supplier's place, or "Chop Shop": the names are the nearest texts of its global table.
inline constexpr std::array<Kind, 26> kinds{{
    {"race", 0xF6D28198u, 0xB12B5F7Au, true, "races"},            // BLIP_STYLE_ACTIVITY_RACING_STREET, "Races"
    {"pool", 0xC277C3A0u, 0x0EBCF185u, true, "pool"},             // BLIP_STYLE_ACTIVITY (no pool style exists), "Pool"
    {"golf", 0x1418C1FFu, 0xA499347Du, true, "minigolf"},         // BLIP_STYLE_ACTIVITY_GOLF, "Mini Golf"
    {"mission", 0x7D01D3FBu, 0x2A3D5DC9u, true, "missions"},      // BLIP_STYLE_MISSION_SIDE (co-op mission starts), "Work"
    {"player", 0xFAAB68A9u, 0x448D4E37u, false, "players"},       // BLIP_STYLE_FRIENDLY: the game's friend blue, "Player"
    {"home", 0xFA79D23Fu, 0x166E0173u, true, "apartments"},       // BLIP_STYLE_SAFEHOUSE, "Apartment"
    {"vehicle", 0xD5287ECCu, 0xD5287ECCu, true, ""},              // BLIP_STYLE_PERSONAL_VEHICLE: the game's Personal list, "Personal Vehicle"
    {"objective", 0x1857A152u, 0, false, ""},                     // BLIP_STYLE_OBJECTIVE: the next race checkpoint
    {"objective_minor", 0x0C19DA63u, 0, false, ""},               // BLIP_STYLE_OBJECTIVE_MINOR: the one after it
    {"race_finish", 0xEF260B80u, 0, false, ""},                   // the race finish
    {"home_sale", 0x4DA9EC54u, 0x71A6013Eu, false, "homes_sale"},      // BLIP_STYLE_LOCK_UP, "For Sale"
    {"car_meet", 0xF4F40F9Bu, 0xF44D1F78u, false, "car_meets"},        // BLIP_STYLE_STORE_MOD_CAR_STREET, "Car Meet"
    {"mission_start", 0x557C9000u, 0x2A3D5DC9u, false, "missions"},    // BLIP_STYLE_STORE_BAR_TANKARD, "Work"
    {"business", 0x7CB769ABu, 0x09605DCCu, false, "businesses"},       // BLIP_STYLE_STORE_FINANCE_LOANS, "Investments": your own
    {"business_sale", 0x98867DCFu, 0x71A6013Eu, false, "businesses"},  // BLIP_STYLE_STORE_FOOD_TAKEAWAY, "For Sale"
    {"supplier", 0xF722E126u, 0x1E9157F6u, false, "suppliers"},        // BLIP_STYLE_STORE_ELECTRONICS, "Stash House"
    {"dealer", 0x39BF93ABu, 0x746143C9u, false, "dealers"},            // BLIP_STYLE_STORE_BAR, "Narcotics"
    {"pawn", 0xD71E648Fu, 0x6A1DF6ABu, false, "pawn_shops"},           // BLIP_STYLE_STORE_FINANCE_PAWN, "Pawn Shop"
    {"yard", 0xBB9C3CC6u, 0x5C5E6D89u, false, "yards"},                // BLIP_STYLE_STORE_MOD_VEHICLE, "Scrapyard"
    {"robbery", 0xFEAACDFBu, 0x617A44DFu, false, "robberies"},         // BLIP_STYLE_STORE_FINANCE_JEWELRY, "Robbery"
    {"courier", 0x2FB7127Bu, 0xA06DEB4Du, true, "work"},               // BLIP_STYLE_FENCE_VEHICLE, "Courier": where to drive now
    {"taxi", 0xAD487746u, 0xB937A2EFu, true, "work"},                  // BLIP_STYLE_TAXI, "Taxi": where to drive now
    // Areas (0.2.49): a circle of the entry's radius in the colour. [untested in game: how each looks]
    {"area_red", 0x11E99D5Eu, 0, false, ""},     // COLOR_ENEMY, a child of BLIP_STYLE_OBJECTIVE
    {"area_yellow", 0x50A12A3Au, 0, false, ""},  // COLOR_AREA_RESTRICTED: the game's restricted areas
    {"area_green", 0x5185E4B4u, 0, false, ""},   // COLOR_AREA_SAFE, a child of BLIP_STYLE_AREA
    {"area_blue", 0x10A213F3u, 0, false, ""},    // COLOR_RADAR_POLICE_BLUE
}};

constexpr const Kind *find(std::string_view kind) {
    for (const auto &k : kinds)
        if (k.kind == kind) return &k;
    return nullptr;
}
constexpr const Kind *byStyle(std::uint32_t style) {
    for (const auto &k : kinds)
        if (k.style == style) return &k;
    return nullptr;
}
/// The game's blip style for a SixM kind; 0: unknown kind (not shown).
constexpr std::uint32_t style(std::string_view kind) {
    const auto *k = find(kind);
    return k ? k->style : 0;
}
/// The text label a blip of this style is named with (0: none). The Online entries match on it.
constexpr std::uint32_t nameLabel(std::uint32_t style) {
    const auto *k = byStyle(style);
    return k ? k->nameLabel : 0;
}
/// Whether a blip of this style gets SixM's colour (race checkpoints keep the game's objective look, players the
/// game's friend blue). The name label is applied either way.
constexpr bool sixmColour(std::uint32_t style) {
    const auto *k = byStyle(style);
    return !k || k->sixmColour;
}

// The icon each SixM place shows, set with SET_BLIP_SPRITE after the blip is made (report 0.2.40: every SixM
// blip was a plain dark circle on the minimap, compass and pause map). The game's own scripts never rely on the style
// for these: activities.cs makes its race-start blip with BLIP_ADD_FOR_COORDS(BLIP_STYLE_ACTIVITY), its modifiers,
// then SET_BLIP_SPRITE(blip_activity_racing) and _BLIP_SET_TEXT_BY_HASH; activityhub.cs does the same for activity
// points, and leaflinkscountryclub.cs sets blip_car on a personal vehicle. BLIP_STYLE_ACTIVITY (pool) has no icon of
// its own, and its child styles and BLIP_MODIFIER_MISSION_SIDE carry a parameter component (blip_data 222638AC) the
// script fills. Icons are the game's linkage names from blip_data.zmt (vi-data/blips.json, joaat of the name).
// Players and race checkpoints keep their style's look: the game makes those without a sprite.
//
// An icon is a glyph and, for most, a background of its own (blip_data "backgroundLinkage"). The blip's colour is the
// background's and the glyph is drawn black on it; without a background the glyph itself is drawn in the style's colour.
// Seen 12-24: blip_robbery_safe (none) on a shop style was a plain black square. So an icon without a background is
// only for a style whose own icon it is (blip_car, blip_taxi): `bare` below, tests/core.cpp.
struct Icon {
    std::uint32_t style;
    std::uint32_t icon;  ///< blip_data linkage (texture and its background)
};
inline constexpr std::array<Icon, 18> icons{{
    {0xF6D28198u, 0xF2324A95u},  // race: blip_activity_racing (the game's race-start icon)
    {0xC277C3A0u, 0xFE35452Au},  // pool: blip_activity_pool
    {0x1418C1FFu, 0x2466D4D8u},  // golf: blip_activity_golf
    // mission: blip_mission_partner (drawn on blip_mission_bg). 0.2.43 test: blip_mission_cash_generic, a "$",
    // read as random cash on the map and on the ground. IN-GAME CHECK: the partner icon on the map and in the world.
    {0x7D01D3FBu, 0x4DB780E3u},
    {0xFA79D23Fu, 0x9386A142u},  // home: blip_house
    {0xD5287ECCu, 0x682549AAu},  // vehicle: blip_car
    // 0.2.47. Each has a texture in blip_data; IN-GAME CHECK: how they look.
    {0x4DA9EC54u, 0x9386A142u},  // home_sale: blip_house
    {0xF4F40F9Bu, 0xB74E5B88u},  // car_meet: blip_activity_racing_street
    {0x557C9000u, 0x4DB780E3u},  // mission_start: blip_mission_partner
    {0x7CB769ABu, 0xAE62CE46u},  // business: blip_store_kiosk
    {0x98867DCFu, 0xAE62CE46u},  // business_sale: blip_store_kiosk
    {0xF722E126u, 0xE33231C4u},  // supplier: blip_drugs_pack
    {0x39BF93ABu, 0x746143C9u},  // dealer: blip_location_drugs
    {0xD71E648Fu, 0x6A1DF6ABu},  // pawn: blip_store_pawn
    {0xBB9C3CC6u, 0x5C5E6D89u},  // yard: blip_store_scrapyard
    {0xFEAACDFBu, 0x8A7166BCu},  // robbery: blip_location_bank (banks and jewellers; the style's own background)
    {0x2FB7127Bu, 0x62BCCD78u},  // courier: blip_tips_security_van (a van on a background; blip_van has none)
    {0xAD487746u, 0xB937A2EFu},  // taxi: blip_taxi
}};
/// The icons above that have no background in blip_data: each is its style's own.
inline constexpr std::array<Icon, 2> bare{{{0xD5287ECCu, 0x682549AAu}, {0xAD487746u, 0xB937A2EFu}}};
/// The icon a blip of this style is given (0: the style's own look).
constexpr std::uint32_t icon(std::uint32_t style) {
    for (const auto &i : icons)
        if (i.style == style) return i.icon;
    return 0;
}

/// What the Online switch's parts show (F8 > Online > Map; adapters/larp/map_filter.hpp).
enum class Group : std::uint8_t { always, players, homes, money, activities };
/// The part a blip of this style belongs to. always: where to go now (race checkpoints, objectives, a job's next stop) and any style
/// this build does not list, shown whichever part is chosen.
constexpr Group group(std::uint32_t style) {
    const auto *k = byStyle(style);
    if (!k) return Group::always;
    const auto is = [k](std::string_view name) { return k->kind == name; };
    if (is("player")) return Group::players;
    if (is("home") || is("home_sale") || is("vehicle")) return Group::homes;
    if (is("race") || is("pool") || is("golf") || is("car_meet")) return Group::activities;
    if (k->kind.substr(0, 5) == "area_") return Group::always;
    if (is("objective") || is("objective_minor") || is("race_finish") || is("courier") || is("taxi")) return Group::always;
    return Group::money;
}

}  // namespace sixm::map_legend
