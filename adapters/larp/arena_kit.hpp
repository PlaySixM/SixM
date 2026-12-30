#pragma once
// SixM Arcade: which of the game's own objects a piece of a stage (shared/arena.hpp) is made of, and where they stand. The
// sizes were read from the models' own collision on 12-25 (boundprobe): a plain concrete wall panel is one flat box of
// 4.16 x 4.01 x 0.31 m, so laid down it is a tile, and its big sister of 7.95 x 4.01 m makes slabs, floors and ramps. One
// box each: nothing to trip over, no hole between two tiles. Pure (tests/arena_game_tests.cpp).
//
// Part::at and the angles are in the piece's frame (origin: the middle of its top face, x right, y forward, z up); angles
// in radians, in the game's order 2 (house_kit.hpp axesOf).
#include "../../shared/arena.hpp"
#include "../../shared/house_kit.hpp"
#include <array>
#include <string>
#include <cstdint>
#include <numbers>
#include <span>
#include <string_view>

namespace sixm::larp {

struct ArenaPart {
    const char *model;
    arena::V3 at{};
    float pitch{}, roll{}, yaw{};
    bool solid{true}, shown{true};
};

namespace arenakit {
inline constexpr float quarter = std::numbers::pi_v<float> / 2;
inline constexpr const char *panel = "prefab_sqr_concretewall_square", *longPanel = "prefab_sqr_concretewall_wall_04",
                            *mast = "prefab_am_gantry_mono03b_", *column = "mint_pillar_airport_02", *box = "prefab_am_beach_hut_02a",
                            *pane = "glass_frag_ds13_bnk_2m11_2m21";
/// A long panel lying down, its middle at (x, y): along the piece's x, or (`forward`) along its y.
constexpr ArenaPart lying(float x, float y, bool forward = false) {
    return forward ? ArenaPart{longPanel, {x + 2.0025f, y - .045f, -.155f}, 0, -quarter, 0} : ArenaPart{longPanel, {x - .045f, y - 2.0025f, -.155f}, 0, -quarter, -quarter};
}
inline constexpr std::array tile{ArenaPart{panel, {-.05f, -2.0025f, -.155f}, 0, -quarter, -quarter}};
inline constexpr std::array slab{lying(0, -2), lying(0, 2)};
inline constexpr std::array floor{lying(-4, -6), lying(4, -6), lying(-4, -2), lying(4, -2), lying(-4, 2), lying(4, 2), lying(-4, 6), lying(4, 6)};
inline constexpr std::array wall{ArenaPart{panel, {.05f, 0, -4.005f}, 0, 0, quarter}};
inline constexpr std::array beam{ArenaPart{mast, {0, 0, -.42f}}};
inline constexpr std::array pillar{ArenaPart{column, {0, 0, -3.3f}}, ArenaPart{column, {0, 0, -6.55f}}};
inline constexpr std::array block{ArenaPart{box, {0, 0, -2.15f}}};
inline constexpr std::array ramp{lying(0, 0, true)};
/// The pane's own collision is a sheet of 5 mm that shatters: what carries the player is an unseen box under it.
inline constexpr std::array glass{ArenaPart{box, {0, 0, -2.15f}, 0, 0, 0, true, false}, ArenaPart{pane, {0, 1.105f, -.02f}, quarter, 0, 0, false, true}};
}  // namespace arenakit

inline std::span<const ArenaPart> arenaParts(arena::Kind k) {
    using arena::Kind;
    switch (k) {
    case Kind::tile: return arenakit::tile;
    case Kind::slab: return arenakit::slab;
    case Kind::floor: return arenakit::floor;
    case Kind::wall: return arenakit::wall;
    case Kind::beam: return arenakit::beam;
    case Kind::pillar: return arenakit::pillar;
    case Kind::block: return arenakit::block;
    case Kind::ramp: return arenakit::ramp;
    case Kind::glass: return arenakit::glass;
    default: return {};
    }
}

/// Our own model over a piece (tools/arena, content/own-models): every kind but glass in every colour. nullptr: none. A name is
/// one string for good: ArenaSkins compares the pointers.
inline const char *arenaOwnModel(arena::Kind k, arena::Colour c) {
    static const auto names = [] {
        std::array<std::array<std::string, std::size_t(arena::Colour::count)>, std::size_t(arena::Kind::count)> all;
        for (std::size_t i = 0; i < all.size(); ++i)
            for (std::size_t j = 0; j < all[i].size(); ++j) all[i][j] = "sixm_arena_" + std::string(arena::shapes[i].name) + "_" + std::string(arena::colourNames[j]);
        return all;
    }();
    if (k >= arena::Kind::count || c >= arena::Colour::count) return nullptr;
    // Glass has no model of ours: the name is asked for once, and the game's own pane stays.
    return names[std::size_t(k)][k == arena::Kind::glass ? 0 : std::size_t(c)].c_str();
}
/// That model shows this colour by itself.
inline bool arenaOwnColour(arena::Kind k, arena::Colour c) { return c == arena::Colour::base || k != arena::Kind::glass; }

/// Something standing in the world: metres, radians in order 2.
struct ArenaSpot {
    arena::V3 at{};
    float pitch{}, roll{}, yaw{};
};

/// The axes of a piece in the world.
struct ArenaAxes {
    house::Axes a{};
    arena::V3 at{};
    static ArenaAxes of(const arena::Frame &f, const arena::Pose &p) {
        constexpr float rad = std::numbers::pi_v<float> / 180.f;
        return {house::axesOf(p.pitch * rad, p.roll * rad, (p.yaw + f.heading) * rad), f.toWorld(p.at)};
    }
    arena::V3 out(arena::V3 p) const {
        const auto v = house::turned(a, {p.x, p.y, p.z});
        return {at.x + v.x, at.y + v.y, at.z + v.z};
    }
    arena::V3 in(arena::V3 w) const {
        const house::Vec d{w.x - at.x, w.y - at.y, w.z - at.z};
        return {a.x.x * d.x + a.x.y * d.y + a.x.z * d.z, a.y.x * d.x + a.y.y * d.y + a.y.z * d.z, a.z.x * d.x + a.z.y * d.y + a.z.z * d.z};
    }
};
/// Neighbouring panels overlap by a hand; four heights a few millimetres apart keep their tops from flickering.
inline float arenaStep(const arena::Piece &p) {
    if (p.kind != arena::Kind::tile && p.kind != arena::Kind::slab && p.kind != arena::Kind::floor) return 0;
    const float side = arena::shapes[std::size_t(p.kind)].size.x;
    const auto odd = [&](float v) { return int(std::floor(v / side + .25f)) & 1; };
    return -.004f * float(odd(p.at.x) + 2 * odd(p.at.y));
}
inline ArenaSpot arenaSpot(const ArenaAxes &piece, const ArenaPart &part, float step = 0) {
    const auto own = house::axesOf(part.pitch, part.roll, part.yaw);
    const house::Axes all{house::turned(piece.a, own.x), house::turned(piece.a, own.y), house::turned(piece.a, own.z)};
    ArenaSpot s;
    s.at = piece.out(part.at + arena::V3{0, 0, step});
    house::anglesOf(all, s.pitch, s.roll, s.yaw);
    return s;
}

}  // namespace sixm::larp
