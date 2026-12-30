#pragma once
// SixM Arcade: what is drawn over the picture for a stage: bright edges, colours and symbols of the pieces near the player
// (all of it without our own models, only warnings with them), the marks, the light trails. The overlay has upright
// rectangles only, so a Pen makes lines and faces of them (arena_host.inl in the game, tools/arena/preview.cpp without).
// The nearest come first and the budget is theirs. Pure rules, no game calls.
//
// Pen: void line(V3 a, V3 b, std::uint32_t rgba, float pixels, int most); void face(V3 a, V3 b, V3 c, V3 d, rgba, int most);
//      bool full() const; V3 eye() const;  World metres.
#include "arena_stands.hpp"
#include "arena_symbols.hpp"
#include "arena_trail.hpp"

namespace sixm::larp {

inline float arenaFar(arena::V3 a, arena::V3 b) {
    const auto d = a - b;
    return std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
}
inline std::uint32_t arenaRgba(std::uint32_t rgb, float alpha) { return rgb << 8 | std::uint32_t(std::clamp(alpha, 0.f, 1.f) * 255.f + .5f); }

/// The symbol lying on (or standing in) a plane: `mid`, and half its size along right and up.
template <class Pen> void arenaSign(Pen &pen, arena::Colour c, arena::V3 mid, arena::V3 right, arena::V3 up, std::uint32_t rgba, float pixels, int most) {
    for (const auto &s : arenaSymbol(c)) pen.line(mid + right * s.x0 + up * s.y0, mid + right * s.x1 + up * s.y1, rgba, pixels, most);
}

struct ArenaDrawn {
    static constexpr float reach = 70, fillReach = 34, signReach = 26;
    static constexpr std::size_t pieces = 44, fills = 16, signs = 8;
};
/// Under our own models only what they cannot say is drawn: warnings, cracks, a colour there is no model for.
template <class Pen, class World> void arenaPieces(Pen &pen, const ArenaStands<World> &stands, const arena::StageModel &model) {
    using arena::Kind;
    using arena::State;
    using arena::V3;
    struct Near { float d; const typename ArenaStands<World>::Stand *s; const arena::Piece *p; };
    std::vector<Near> list;
    const V3 eye = pen.eye();
    for (const auto &[id, s] : stands.stands()) {
        if (!s.placed || !s.shown) continue;
        const bool odd = s.phase.state == State::warn || s.phase.state == State::crack;
        const auto *p = model.find(id);
        if (!p || (s.covered && !odd && arenaOwnColour(p->kind, p->colour))) continue;
        const float d = arenaFar(s.is.at, eye);
        if (p && d < ArenaDrawn::reach + (odd ? 30 : 0)) list.push_back({odd ? d * .6f : d, &s, p});
    }
    const auto n = std::min(list.size(), ArenaDrawn::pieces);
    std::partial_sort(list.begin(), list.begin() + std::ptrdiff_t(n), list.end(), [](const Near &a, const Near &b) { return a.d < b.d; });
    std::size_t fills = 0, signs = 0;
    for (std::size_t i = 0; i < n && !pen.full(); ++i) {
        const auto &[d, s, p] = list[i];
        const bool own = s->covered && arenaOwnColour(p->kind, p->colour);
        const V3 size = arena::shapes[std::size_t(p->kind)].size;
        const float x = size.x / 2 - .06f, y = size.y / 2 - .06f, up = .03f, near01 = std::clamp(1 - d / ArenaDrawn::reach, 0.f, 1.f);
        const bool warn = s->phase.state == State::warn, crack = s->phase.state == State::crack, odd = warn || crack;
        const std::uint32_t rgb = warn ? 0xFFB238 : crack ? 0xFF5A4E : arenaGlow(p->colour);
        const float light = s->phase.light, alpha = (.25f + .65f * near01) * light;
        const auto at = [&](float px, float py, float pz) { return s->is.out({px, py, pz}); };
        const float thick = d < 14 ? 3.f : 2.f;
        const int most = d < 14 ? 40 : d < 30 ? 22 : 10;
        const bool upright = p->kind == Kind::wall || p->kind == Kind::pillar;
        // Lines have no depth: those of plain walls and big floors shine through everything in front of them, and the pieces are
        // solid enough to be seen (12-27, in the game). Plates, beams and glass keep them: there the edge is the game.
        if (p->colour == arena::Colour::base && !odd && (upright || p->kind == Kind::slab || p->kind == Kind::floor || p->kind == Kind::block || p->kind == Kind::ramp)) continue;
        const bool coloured = p->colour != arena::Colour::base, filled = (coloured || warn || crack) && d < ArenaDrawn::fillReach && fills < ArenaDrawn::fills;
        if (upright) {
            // The side that looks at the player.
            const V3 e = s->is.in(eye);
            const float side = e.y < 0 ? -size.y / 2 - .02f : size.y / 2 + .02f;
            const V3 a = at(-x, side, -.05f), b = at(x, side, -.05f), c = at(x, side, -size.z + .05f), f = at(-x, side, -size.z + .05f);
            if (filled) ++fills, pen.face(a, b, c, f, arenaRgba(rgb, .30f * light), 40);
            pen.line(a, b, arenaRgba(rgb, alpha), thick, most), pen.line(b, c, arenaRgba(rgb, alpha), thick, most);
            pen.line(c, f, arenaRgba(rgb, alpha), thick, most), pen.line(f, a, arenaRgba(rgb, alpha), thick, most);
            if (coloured && !own && p->kind == Kind::wall && d < ArenaDrawn::signReach && signs < ArenaDrawn::signs) {
                ++signs;
                arenaSign(pen, p->colour, at(0, side, -size.z / 2), at(1.1f, side, -size.z / 2) - at(0, side, -size.z / 2), at(0, side, -size.z / 2 + 1.1f) - at(0, side, -size.z / 2), arenaRgba(0xFFFFFF, .9f), thick + 1, 12);
            }
            continue;
        }
        const V3 a = at(-x, -y, up), b = at(x, -y, up), c = at(x, y, up), f = at(-x, y, up);
        if (filled) ++fills, pen.face(a, b, c, f, arenaRgba(rgb, (coloured && !warn && !crack ? .38f : .34f) * light), 40);
        pen.line(a, b, arenaRgba(rgb, alpha), thick, most), pen.line(b, c, arenaRgba(rgb, alpha), thick, most);
        pen.line(c, f, arenaRgba(rgb, alpha), thick, most), pen.line(f, a, arenaRgba(rgb, alpha), thick, most);
        if (coloured && !own && d < ArenaDrawn::signReach && signs < ArenaDrawn::signs && p->kind != Kind::beam) {
            // It lies the way the player looks at it, in quarter turns.
            ++signs;
            const V3 e = s->is.in(eye);
            const float k = std::min(size.x, size.y) * .27f;
            V3 right{k, 0, 0}, fore{0, k, 0};
            if (std::abs(e.x) > std::abs(e.y)) right = {0, e.x > 0 ? k : -k, 0}, fore = {e.x > 0 ? -k : k, 0, 0};
            else if (e.y > 0) right = {-k, 0, 0}, fore = {0, -k, 0};
            const V3 mid = at(0, 0, up);
            arenaSign(pen, p->colour, mid, s->is.out(right + V3{0, 0, up}) - mid, s->is.out(fore + V3{0, 0, up}) - mid, arenaRgba(p->colour == arena::Colour::white ? 0x2B2145 : 0xFFFFFF, .92f), thick + 1, 10);
        }
    }
}

/// The marks. `ms`: any clock in milliseconds, for the slow pulse. light(at, rgb, range): the game's own light, or nothing.
template <class Pen, class Light> void arenaMark(Pen &pen, const arena::Frame &frame, const arena::Mark &m, std::int64_t ms, Light &&light, const arena::V3 *feet = nullptr) {
    using arena::V3;
    const std::uint32_t rgb = arenaGlow(m.colour);
    const auto world = [&](V3 p) { return feet ? *feet + (frame.toWorld(p) - frame.origin) : frame.toWorld(p); };
    const V3 at = world(m.at);
    const float d = arenaFar(at, pen.eye());
    if (d > 400) return;
    const float pulse = .5f + .5f * std::sin(float(ms % 1600) / 1600.f * 2 * std::numbers::pi_v<float>), fade = std::clamp(1.2f - d / 400, .25f, 1.f);
    const float r = (frame.heading - m.heading) * std::numbers::pi_v<float> / 180;  // headings are clockwise
    const V3 fore{-std::sin(r), std::cos(r), 0}, right{std::cos(r), std::sin(r), 0}, up{0, 0, 1};
    const float size = std::max(.5f, m.radius);
    const float thick = std::clamp(90 / std::max(d, 1.f), 2.f, 7.f);
    const int most = d < 40 ? 48 : 20;
    const auto ink = [&](float a) { return arenaRgba(rgb, a * fade); };
    switch (m.kind) {
    case arena::MarkKind::ring: {
        constexpr int n = 24;
        for (int i = 0; i < n; ++i) {
            const float a = 2 * std::numbers::pi_v<float> * float(i) / n, b = 2 * std::numbers::pi_v<float> * float(i + 1) / n;
            pen.line(at + V3{std::cos(a) * size, std::sin(a) * size, .06f}, at + V3{std::cos(b) * size, std::sin(b) * size, .06f}, ink(.6f + .35f * pulse), thick, 10);
        }
        light(at + up * 1.2f, rgb, std::hypot(size, 2.5f) * 1.2f);
        break;
    }
    case arena::MarkKind::gate: {
        const float tall = std::max(3.2f, size * .9f);
        const V3 a = at + right * -size, b = at + right * size;
        pen.face(a, b, b + up * tall, a + up * tall, ink(.10f + .06f * pulse), 24);
        pen.line(a, a + up * tall, ink(.95f), thick + 2, most), pen.line(b, b + up * tall, ink(.95f), thick + 2, most);
        pen.line(a + up * tall, b + up * tall, ink(.95f), thick + 2, most), pen.line(a, b, ink(.55f), thick, most);
        light(at + up * (tall * .5f), rgb, size * 1.6f);
        break;
    }
    case arena::MarkKind::beacon: {
        // A shaft of light: broad and faint outside, bright in the middle.
        const float tall = 60;
        pen.line(at, at + up * tall, ink(.16f), std::clamp(size * 420 / std::max(d, 3.f), 6.f, 60.f), 6);
        pen.line(at, at + up * tall, ink(.75f), thick + 1, 6);
        constexpr int n = 12;
        for (int i = 0; i < n; ++i) {
            const float a = 2 * std::numbers::pi_v<float> * float(i) / n, b = 2 * std::numbers::pi_v<float> * float(i + 1) / n;
            pen.line(at + V3{std::cos(a), std::sin(a), 0} * (size * .5f) + up * .06f, at + V3{std::cos(b), std::sin(b), 0} * (size * .5f) + up * .06f, ink(.7f), thick, 8);
        }
        light(at + up * 2, rgb, std::hypot(size, 2.5f) * 1.4f);
        break;
    }
    case arena::MarkKind::arrow: {
        // Three chevrons on the ground, lit one after the other in the direction they point.
        for (int i = 0; i < 3; ++i) {
            const float along = (float(i) - 1) * size * .45f, w = size * .45f, l = size * .3f;
            const float k = std::fmod(float(ms % 900) / 300.f - float(i) + 3, 3.f), a = k < 1 ? .95f : .45f;
            const V3 tip = at + fore * (along + l) + up * .08f;
            pen.line(tip, tip + fore * -l + right * -w, ink(a), thick + 2, most), pen.line(tip, tip + fore * -l + right * w, ink(a), thick + 2, most);
        }
        light(at + up, rgb, size * 1.2f);
        break;
    }
    case arena::MarkKind::wall: {
        const V3 to = world(m.to), tall = up * 3.2f;
        pen.face(at, to, to + tall, at + tall, ink(.22f + .08f * pulse), 60);
        pen.line(at + tall, to + tall, ink(.95f), thick + 1, most), pen.line(at, to, ink(.7f), thick, most);
        pen.line(at, at + tall, ink(.8f), thick, most), pen.line(to, to + tall, ink(.8f), thick, most);
        light((at + to) * .5f + up * 1.6f, rgb, std::min(30.f, arenaFar(at, to) * .7f + 3));
        break;
    }
    default: break;
    }
}

template <class Pen> void arenaTrailWall(Pen &pen, const ArenaTrail &trail, arena::Colour colour, float length, float height) {
    const std::uint32_t rgb = arenaGlow(colour);
    const arena::V3 up{0, 0, std::max(.3f, height)};
    trail.each(length, [&](arena::V3 a, arena::V3 b, float k) {
        const float d = std::min(arenaFar(a, pen.eye()), arenaFar(b, pen.eye()));
        if (d > 250 || pen.full()) return;
        const float solid = .25f + .75f * std::min(1.f, k * 4);
        pen.face(a, b, b + up, a + up, arenaRgba(rgb, .34f * solid), d < 40 ? 16 : 6);
        pen.line(a + up, b + up, arenaRgba(0xFFFFFF, .85f * solid), d < 40 ? 3.f : 2.f, 8);
    });
}

}  // namespace sixm::larp
