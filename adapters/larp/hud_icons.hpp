#pragma once
// SixM Online HUD icons, drawn by code: the microphone (plain, talking, slashed) as anti-aliased RGBA images, encoded
// as PNG for ViceHook's createTexture. Original shapes (rounded capsule, holder arc, stem and base), rendered from
// distance functions at 128 px, so they stay sharp at the large size the panel draws them. Nothing here touches the
// game: core-tests hud-icons checks the PNG bytes and the shapes.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace sixm::larp::hud {

struct Image {
    int w{}, h{};
    std::vector<std::uint8_t> rgba;  // straight alpha, row by row
    std::uint8_t alphaAt(int x, int y) const { return rgba[(std::size_t(y) * w + x) * 4 + 3]; }
    std::array<std::uint8_t, 4> at(int x, int y) const {
        const auto *p = &rgba[(std::size_t(y) * w + x) * 4];
        return {p[0], p[1], p[2], p[3]};
    }
};

namespace icon_detail {
inline float box(float px, float py, float cx, float cy, float hx, float hy, float r) {  // rounded box, signed distance
    const float qx = std::fabs(px - cx) - hx + r, qy = std::fabs(py - cy) - hy + r;
    const float ox = std::max(qx, 0.f), oy = std::max(qy, 0.f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.f) - r;
}
inline float segment(float px, float py, float ax, float ay, float bx, float by) {  // distance to a line segment
    const float vx = bx - ax, vy = by - ay, wx = px - ax, wy = py - ay;
    const float t = std::clamp((wx * vx + wy * vy) / (vx * vx + vy * vy), 0.f, 1.f);
    const float dx = wx - vx * t, dy = wy - vy * t;
    return std::sqrt(dx * dx + dy * dy);
}
inline float coverage(float d) { return std::clamp(0.5f - d, 0.f, 1.f); }  // one pixel of anti-aliasing
}  // namespace icon_detail

enum class MicIcon { plain, slashed };

/// The microphone in `rgb` (0xRRGGBB) with a dark rim so it reads on any scene. `slash`: the colour of the slash
/// (slashed only). Size 128 x 128.
inline Image microphone(MicIcon kind, std::uint32_t rgb, std::uint32_t slash = 0xF2F2F2) {
    using namespace icon_detail;
    constexpr int n = 128;
    constexpr float rim = 5.f;  // the dark edge around every shape
    Image img{n, n, std::vector<std::uint8_t>(std::size_t(n) * n * 4)};
    // The slash: top left to bottom right, cut clear of the microphone by a gap.
    const float sax = 22, say = 16, sbx = 106, sby = 112, slashHalf = 6.5f, gap = 6.f;
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            const float px = x + 0.5f, py = y + 0.5f;
            // Capsule, holder (the lower half of a ring plus its two short arms), stem and base.
            const float capsule = box(px, py, 64, 42, 19, 32, 19);
            const float ringD = std::fabs(std::sqrt((px - 64) * (px - 64) + (py - 58) * (py - 58)) - 33.f) - 5.f;
            const float lowerRing = py >= 58 ? ringD : std::max(ringD, 58.f - py);  // the ring's lower half only
            const float arms = std::min(box(px, py, 31, 52, 5, 6, 2.5f), box(px, py, 97, 52, 5, 6, 2.5f));
            const float holder = std::min(lowerRing, arms);
            const float stem = box(px, py, 64, 100, 5, 9, 0);
            const float base = box(px, py, 64, 112, 22, 5, 3);
            float shape = std::min({capsule, holder, stem, base});
            float slashD = 1e9f;
            if (kind == MicIcon::slashed) {
                slashD = segment(px, py, sax, say, sbx, sby) - slashHalf;
                shape = std::max(shape, -(slashD - gap));  // carve the gap out of the microphone
            }
            const float body = std::min(shape, slashD);
            const float fill = coverage(body), edge = coverage(body - rim);
            if (edge <= 0) continue;
            const bool onSlash = slashD < shape;
            const std::uint32_t c = onSlash ? slash : rgb;
            // Fill over the rim: colour where the shape is, near-black where only the rim is.
            const float a = edge * (0.78f + 0.22f * fill);  // the rim is 78 % opaque, the fill fully
            const float k = a > 0 ? fill / (fill + (1 - fill) * 0.78f) : 0;
            auto *p = &img.rgba[(std::size_t(y) * n + x) * 4];
            p[0] = std::uint8_t(((c >> 16) & 0xFF) * k + 8 * (1 - k));
            p[1] = std::uint8_t(((c >> 8) & 0xFF) * k + 8 * (1 - k));
            p[2] = std::uint8_t((c & 0xFF) * k + 10 * (1 - k));
            p[3] = std::uint8_t(std::lround(a * 255));
        }
    return img;
}

/// A soft glowing ring on the ground (race start areas and checkpoints, 0.2.43):
/// a ring of light at 84% of the radius fading off on both
/// sides, with a faint wash inside, in `rgb`. No hard edge anywhere: the outer corners are fully clear. The presenter
/// stretches it over the circle's on-screen ellipse (presenter_text.hpp groundRing). Size 256 x 256.
inline Image softRing(std::uint32_t rgb) {
    constexpr int n = 256;
    Image img{n, n, std::vector<std::uint8_t>(std::size_t(n) * n * 4)};
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            const float u = (x + 0.5f) / n * 2 - 1, v = (y + 0.5f) / n * 2 - 1;
            const float r = std::sqrt(u * u + v * v);
            const float band = (r - 0.84f) / 0.075f;
            const float ring = std::exp(-band * band);                                // the bright band
            const float wash = r < 0.84f ? 0.16f * (0.4f + 0.6f * r / 0.84f) : 0.f;  // fainter toward the middle
            const float edge = std::clamp((1.f - r) / 0.06f, 0.f, 1.f);              // nothing reaches the image's edge
            const float a = std::clamp(std::max(ring, wash) * edge, 0.f, 1.f);
            auto *p = &img.rgba[(std::size_t(y) * n + x) * 4];
            p[0] = std::uint8_t((rgb >> 16) & 0xFF);
            p[1] = std::uint8_t((rgb >> 8) & 0xFF);
            p[2] = std::uint8_t(rgb & 0xFF);
            p[3] = std::uint8_t(std::lround(a * 255));
        }
    return img;
}

/// A round spot of light that fades to nothing at its edge, from `inner` in the middle to `outer` (heat vision's beam,
/// power_beam_host.inl). `soft`: the share of the radius over which it fades by a third. 64 x 64.
inline Image softSpot(std::uint32_t inner, std::uint32_t outer, float soft) {
    constexpr int n = 64;
    Image img{n, n, std::vector<std::uint8_t>(std::size_t(n) * n * 4)};
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            const float u = (x + 0.5f) / n * 2 - 1, v = (y + 0.5f) / n * 2 - 1, r = std::sqrt(u * u + v * v), k = r / soft;
            const float a = std::exp(-k * k) * std::clamp((1.f - r) / .25f, 0.f, 1.f), mix = std::clamp(r / soft, 0.f, 1.f);
            auto *p = &img.rgba[(std::size_t(y) * n + x) * 4];
            for (int c = 0; c < 3; ++c) {
                const int shift = 16 - 8 * c;
                p[c] = std::uint8_t(std::lround(float((inner >> shift) & 0xFF) * (1.f - mix) + float((outer >> shift) & 0xFF) * mix));
            }
            p[3] = std::uint8_t(std::lround(a * 255));
        }
    return img;
}

// ---- PNG (stored deflate blocks: no compression library, a few kB for 128 x 128) ------------------------------------
namespace png_detail {
inline std::uint32_t crc(const std::uint8_t *data, std::size_t n, std::uint32_t c = 0xFFFFFFFFu) {
    static const auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t v = i;
            for (int k = 0; k < 8; ++k) v = (v & 1) ? 0xEDB88320u ^ (v >> 1) : v >> 1;
            t[i] = v;
        }
        return t;
    }();
    for (std::size_t i = 0; i < n; ++i) c = table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
    return c;
}
inline void be32(std::vector<std::uint8_t> &out, std::uint32_t v) {
    for (int s = 24; s >= 0; s -= 8) out.push_back(std::uint8_t(v >> s));
}
inline void chunk(std::vector<std::uint8_t> &out, const char *type, const std::vector<std::uint8_t> &data) {
    be32(out, std::uint32_t(data.size()));
    const std::size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    be32(out, crc(out.data() + start, out.size() - start) ^ 0xFFFFFFFFu);
}
}  // namespace png_detail

inline std::vector<std::uint8_t> encodePng(const Image &img) {
    using namespace png_detail;
    std::vector<std::uint8_t> out{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    std::vector<std::uint8_t> ihdr;
    be32(ihdr, std::uint32_t(img.w));
    be32(ihdr, std::uint32_t(img.h));
    ihdr.insert(ihdr.end(), {8, 6, 0, 0, 0});  // 8-bit RGBA, no interlace
    chunk(out, "IHDR", ihdr);
    std::vector<std::uint8_t> raw;  // filter byte 0 per row
    raw.reserve(std::size_t(img.h) * (img.w * 4 + 1));
    for (int y = 0; y < img.h; ++y) {
        raw.push_back(0);
        const auto *row = &img.rgba[std::size_t(y) * img.w * 4];
        raw.insert(raw.end(), row, row + std::size_t(img.w) * 4);
    }
    std::vector<std::uint8_t> z{0x78, 0x01};
    std::uint32_t a = 1, b = 0;
    for (std::uint8_t v : raw) {
        a = (a + v) % 65521;
        b = (b + a) % 65521;
    }
    for (std::size_t at = 0; at < raw.size() || at == 0; at += 65535) {
        const std::size_t len = std::min<std::size_t>(65535, raw.size() - at);
        z.push_back(at + len >= raw.size() ? 1 : 0);
        z.push_back(std::uint8_t(len));
        z.push_back(std::uint8_t(len >> 8));
        z.push_back(std::uint8_t(~len));
        z.push_back(std::uint8_t(~len >> 8));
        z.insert(z.end(), raw.begin() + std::ptrdiff_t(at), raw.begin() + std::ptrdiff_t(at + len));
        if (raw.empty()) break;
    }
    be32(z, (b << 16) | a);
    chunk(out, "IDAT", z);
    chunk(out, "IEND", {});
    return out;
}

}  // namespace sixm::larp::hud
