#pragma once
// The game's 64-bit name key (C008, confirmed by in-game keys): the low half of MurmurHash3 x64-128, seed 0, over the
// ASCII lower-cased name. Server-sent content (docs/developers/STREAM_CONTENT.md) names new models and dictionaries by
// it, so the server can refuse a name whose key is already a stock key or another resource's.
// Written from the public MurmurHash3 algorithm (Austin Appleby, public domain); "banshee" -> 0x4892BE1F9E76DE37.
#include <cstdint>
#include <string>
#include <string_view>

namespace sixm::rage {

namespace detail {
inline std::uint64_t rotl(std::uint64_t x, int r) { return (x << r) | (x >> (64 - r)); }
inline std::uint64_t fmix(std::uint64_t k) {
    k ^= k >> 33;
    k *= 0xFF51AFD7ED558CCDull;
    k ^= k >> 33;
    k *= 0xC4CEB9FE1A85EC53ull;
    return k ^ (k >> 33);
}
inline std::uint64_t word(const unsigned char *p, std::size_t n) {
    std::uint64_t v = 0;
    for (std::size_t i = 0; i < n; ++i)
        v |= std::uint64_t(p[i]) << (8 * i);
    return v;
}
} // namespace detail

/// The 64-bit key of `name` (ASCII letters folded to lower case first).
inline std::uint64_t key64(std::string_view name) {
    using namespace detail;
    constexpr std::uint64_t c1 = 0x87C37B91114253D5ull, c2 = 0x4CF5AD432745937Full;
    const std::size_t len = name.size();
    std::string lower(name);
    for (auto &c : lower)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c + 32);
    const auto *data = reinterpret_cast<const unsigned char *>(lower.data());
    std::uint64_t h1 = 0, h2 = 0;
    const std::size_t blocks = len / 16;
    for (std::size_t i = 0; i < blocks; ++i) {
        std::uint64_t k1 = word(data + 16 * i, 8), k2 = word(data + 16 * i + 8, 8);
        k1 *= c1, k1 = rotl(k1, 31), k1 *= c2, h1 ^= k1;
        h1 = rotl(h1, 27), h1 += h2, h1 = h1 * 5 + 0x52DCE729;
        k2 *= c2, k2 = rotl(k2, 33), k2 *= c1, h2 ^= k2;
        h2 = rotl(h2, 31), h2 += h1, h2 = h2 * 5 + 0x38495AB5;
    }
    const unsigned char *tail = data + 16 * blocks;
    const std::size_t rest = len & 15;
    if (rest > 8) {
        std::uint64_t k2 = word(tail + 8, rest - 8);
        k2 *= c2, k2 = rotl(k2, 33), k2 *= c1, h2 ^= k2;
    }
    if (rest) {
        std::uint64_t k1 = word(tail, rest > 8 ? 8 : rest);
        k1 *= c1, k1 = rotl(k1, 31), k1 *= c2, h1 ^= k1;
    }
    h1 ^= len, h2 ^= len;
    h1 += h2, h2 += h1;
    h1 = fmix(h1), h2 = fmix(h2);
    return h1 + h2;
}

} // namespace sixm::rage
