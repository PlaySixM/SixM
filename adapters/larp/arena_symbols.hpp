#pragma once
// SixM Arcade: the seven symbols that go with the colours, drawn as thick strokes in a square of -1..1 (y up): on the
// pieces, beside colours in the match HUD, and in the pictures of tools/arena/build.py, which reads them here. Pure.
#include "../../shared/arena.hpp"
#include <span>

namespace sixm::larp {

struct ArenaStroke { float x0, y0, x1, y1; };

namespace arenasign {
inline constexpr std::array sun{
    ArenaStroke{.38f, 0, .27f, .27f}, ArenaStroke{.27f, .27f, 0, .38f}, ArenaStroke{0, .38f, -.27f, .27f}, ArenaStroke{-.27f, .27f, -.38f, 0},
    ArenaStroke{-.38f, 0, -.27f, -.27f}, ArenaStroke{-.27f, -.27f, 0, -.38f}, ArenaStroke{0, -.38f, .27f, -.27f}, ArenaStroke{.27f, -.27f, .38f, 0},
    ArenaStroke{.62f, 0, .95f, 0}, ArenaStroke{.44f, .44f, .67f, .67f}, ArenaStroke{0, .62f, 0, .95f}, ArenaStroke{-.44f, .44f, -.67f, .67f},
    ArenaStroke{-.62f, 0, -.95f, 0}, ArenaStroke{-.44f, -.44f, -.67f, -.67f}, ArenaStroke{0, -.62f, 0, -.95f}, ArenaStroke{.44f, -.44f, .67f, -.67f}};
inline constexpr std::array bolt{ArenaStroke{.25f, .95f, -.45f, -.05f}, ArenaStroke{-.45f, -.05f, .45f, .05f}, ArenaStroke{.45f, .05f, -.25f, -.95f}};
inline constexpr std::array palm{
    ArenaStroke{-.15f, -.95f, -.05f, -.3f}, ArenaStroke{-.05f, -.3f, .1f, .3f}, ArenaStroke{.1f, .3f, .5f, .65f}, ArenaStroke{.5f, .65f, .9f, .35f},
    ArenaStroke{.1f, .3f, -.3f, .65f}, ArenaStroke{-.3f, .65f, -.75f, .4f}, ArenaStroke{.1f, .3f, .55f, .15f}, ArenaStroke{.55f, .15f, .7f, -.2f},
    ArenaStroke{.1f, .3f, -.35f, .2f}, ArenaStroke{-.35f, .2f, -.55f, -.15f}};
inline constexpr std::array wave{
    ArenaStroke{-.95f, .1f, -.7f, .4f}, ArenaStroke{-.7f, .4f, -.45f, .4f}, ArenaStroke{-.45f, .4f, 0, 0}, ArenaStroke{0, 0, .3f, 0}, ArenaStroke{.3f, 0, .6f, .4f}, ArenaStroke{.6f, .4f, .95f, .4f},
    ArenaStroke{-.95f, -.55f, -.7f, -.25f}, ArenaStroke{-.7f, -.25f, -.45f, -.25f}, ArenaStroke{-.45f, -.25f, 0, -.65f}, ArenaStroke{0, -.65f, .3f, -.65f}, ArenaStroke{.3f, -.65f, .6f, -.25f}, ArenaStroke{.6f, -.25f, .95f, -.25f}};
inline constexpr std::array star{
    ArenaStroke{0, .95f, .22f, .3f}, ArenaStroke{.22f, .3f, .9f, .29f}, ArenaStroke{.9f, .29f, .36f, -.12f}, ArenaStroke{.36f, -.12f, .56f, -.77f}, ArenaStroke{.56f, -.77f, 0, -.38f},
    ArenaStroke{0, -.38f, -.56f, -.77f}, ArenaStroke{-.56f, -.77f, -.36f, -.12f}, ArenaStroke{-.36f, -.12f, -.9f, .29f}, ArenaStroke{-.9f, .29f, -.22f, .3f}, ArenaStroke{-.22f, .3f, 0, .95f}};
inline constexpr std::array ring{
    ArenaStroke{.8f, 0, .57f, .57f}, ArenaStroke{.57f, .57f, 0, .8f}, ArenaStroke{0, .8f, -.57f, .57f}, ArenaStroke{-.57f, .57f, -.8f, 0},
    ArenaStroke{-.8f, 0, -.57f, -.57f}, ArenaStroke{-.57f, -.57f, 0, -.8f}, ArenaStroke{0, -.8f, .57f, -.57f}, ArenaStroke{.57f, -.57f, .8f, 0}};
inline constexpr std::array cross{ArenaStroke{-.75f, -.75f, .75f, .75f}, ArenaStroke{-.75f, .75f, .75f, -.75f}};
}  // namespace arenasign

inline std::span<const ArenaStroke> arenaSymbol(arena::Colour c) {
    using arena::Colour;
    switch (c) {
    case Colour::coral: return arenasign::sun;
    case Colour::amber: return arenasign::bolt;
    case Colour::lime: return arenasign::palm;
    case Colour::cyan: return arenasign::wave;
    case Colour::violet: return arenasign::star;
    case Colour::white: return arenasign::ring;
    case Colour::dark: return arenasign::cross;
    default: return {};
    }
}
/// A colour as light: the dark ones would be no light at all.
inline std::uint32_t arenaGlow(arena::Colour c) {
    if (c == arena::Colour::base) return 0x6FD8FF;
    if (c == arena::Colour::dark) return 0x7C6A9E;
    return arena::colourRgb[std::size_t(c)];
}

}  // namespace sixm::larp
