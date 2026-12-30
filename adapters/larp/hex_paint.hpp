#pragma once
// The three pictures the hexlord's light needs besides soft spots, computed here from a colour (hud_icons.hpp writes them as
// PNG): a ball of thin light and the turning spiral of a gate. The overlay can neither tint nor turn a picture, so there is
// one set for each colour and the spiral is a row of pictures: it has three arms, a third of a turn brings it back.
#include "hud_icons.hpp"
#include <cmath>
#include <cstdint>
#include <numbers>

namespace sixm::larp::hexpaint {
inline constexpr int spiralFrames = 12;
namespace detail {
inline void put(hud::Image &img, int x, int y, std::uint32_t a, std::uint32_t b, float t, float alpha) {
    auto *p = &img.rgba[(std::size_t(y) * std::size_t(img.w) + std::size_t(x)) * 4];
    t = std::clamp(t, 0.f, 1.f);
    for (int c = 0; c < 3; ++c) {
        const int s = 16 - 8 * c;
        p[c] = std::uint8_t(std::lround(float(a >> s & 0xFF) * (1 - t) + float(b >> s & 0xFF) * t));
    }
    p[3] = std::uint8_t(std::lround(std::clamp(alpha, 0.f, 1.f) * 255));
}
inline std::uint32_t mixed(std::uint32_t a, std::uint32_t b, float t) {
    std::uint32_t out = 0;
    for (const int s : {16, 8, 0}) out |= std::uint32_t(std::lround(float(a >> s & 0xFF) * (1 - t) + float(b >> s & 0xFF) * t)) << s;
    return out;
}
}  // namespace detail
/// Nearly clear in the middle, bright at the rim, with a faint net of six-sided cells lying on the ball.
inline hud::Image shell(std::uint32_t glow, int n = 256) {
    hud::Image img{n, n, std::vector<std::uint8_t>(std::size_t(n) * std::size_t(n) * 4)};
    const std::uint32_t core = detail::mixed(glow, 0xFFFFFF, .7f);
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            const float u = (float(x) + .5f) / float(n) * 2 - 1, v = (float(y) + .5f) / float(n) * 2 - 1, r = std::sqrt(u * u + v * v);
            if (r >= 1) continue;
            const float edge = std::clamp((1 - r) / .02f, 0.f, 1.f), rim = std::exp(-(1 - r) * (1 - r) / (.05f * .05f)), haze = r * r * r;
            const float bend = r > 1e-4f ? std::asin(r) / r * 4.6f : 4.6f, px = u * bend, py = v * bend;  // cells get narrow toward the rim
            // The distance to the nearest border between two cells of a six-sided net.
            const float a = px, b = px * .5f + py * .8660254f, c = px * .5f - py * .8660254f;
            const auto wrap = [](float t) { return std::abs(t - std::round(t)); };
            const float line = std::min({wrap(a), wrap(b), wrap(c)}), net = std::exp(-line * line / (.045f * .045f));
            detail::put(img, x, y, glow, core, rim * .8f + net * .2f, edge * (.05f + .2f * haze + .75f * rim + .13f * net * (.35f + haze)));
        }
    return img;
}
/// `frame` of spiralFrames. Dark between the arms, so what is behind the gate goes away.
inline hud::Image spiral(std::uint32_t glow, int frame, int n = 160) {
    hud::Image img{n, n, std::vector<std::uint8_t>(std::size_t(n) * std::size_t(n) * 4)};
    const std::uint32_t core = detail::mixed(glow, 0xFFFFFF, .75f), deep = detail::mixed(glow, 0x000000, .88f);
    const float turn = 2 * std::numbers::pi_v<float> / 3 * float(frame) / float(spiralFrames);
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            const float u = (float(x) + .5f) / float(n) * 2 - 1, v = (float(y) + .5f) / float(n) * 2 - 1, r = std::sqrt(u * u + v * v);
            if (r >= 1) continue;
            const float edge = std::clamp((1 - r) / .05f, 0.f, 1.f), a = std::atan2(v, u) - turn;
            const float arm = .5f + .5f * std::cos(3 * a - 6.5f * std::log(r + .06f)), bright = std::pow(arm, 3.f) * (.25f + .75f * r);
            const float rim = std::exp(-(r - .88f) * (r - .88f) / (.055f * .055f)), eye = std::exp(-r * r / .02f);
            const float light = std::clamp(bright * .8f + rim + eye * .9f, 0.f, 1.f);
            detail::put(img, x, y, light < .5f ? deep : glow, light < .5f ? glow : core, light < .5f ? light * 2 : light * 2 - 1, edge * std::clamp(.72f + light * .3f, 0.f, 1.f));
        }
    return img;
}
}  // namespace sixm::larp::hexpaint
