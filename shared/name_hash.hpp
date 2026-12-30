#pragma once
// The key of a model, a car or a sound by its name. Alone in a header: the Linux build has no SDK for presentation.hpp.
#include <cstdint>
#include <cstring>
#include <string_view>

namespace sixm {
/// The game's 64-bit asset key: the low 64 bits of MurmurHash3_x64_128 (seed 0) of the lower-case name (the same function
/// as tools/creator/gen_creator_catalogue.py murmur64; murmur64("player_story000_00") == 0x6B13B6B43F959856).
constexpr std::uint64_t murmur64(std::string_view name) {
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
}
