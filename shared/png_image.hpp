#pragma once
// PNG check and decode for server-sent textures (docs/developers/STREAM_CONTENT.md). Runs in the player's SixM client,
// never in the game: the game only sees texture bytes SixM's own encoder writes from the pixels this returns.
//
// Written for SixM from the PNG specification (ISO/IEC 15948, W3C PNG 2nd edition), RFC 1950 (zlib) and RFC 1951
// (DEFLATE). Every read is bounds checked; the output size is known before inflating and never exceeded; every chunk's
// CRC and the zlib Adler-32 are checked; unknown critical chunks, interlaced images and images larger than the cap are
// refused. Fuzzed by tests/stream_tests.cpp.
#include "shared/inflate.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::stream {

struct Image {
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint8_t> rgba;  ///< width * height * 4, rows top to bottom
};

namespace pngdetail {

struct Fail {
    std::string why;
};

/// Unpacks a zlib stream (RFC 1950) into exactly `expected` bytes.
inline std::vector<std::uint8_t> inflateZlib(const std::uint8_t *data, std::size_t size, std::size_t expected) {
    if (size < 6) throw Fail{"the compressed image data is too short"};
    // Two bytes of header: method 8 (DEFLATE), a window of at most 32 KiB, no preset dictionary, together a multiple of 31.
    if ((data[0] & 15) != 8 || data[0] >> 4 > 7 || (data[1] & 32) || (data[0] * 256 + data[1]) % 31) throw Fail{"the image data is not a plain zlib stream"};
    std::vector<std::uint8_t> out;
    out.reserve(expected);
    Inflater in(data + 2, size - 2);
    if (const char *wrong = in.run(out, expected)) throw Fail{std::string("the compressed image data ") + wrong};
    if (out.size() != expected) throw Fail{"the image data is shorter than the image"};
    const std::size_t at = 2 + in.position();
    if (size - at < 4) throw Fail{"the image data has no checksum"};
    std::uint32_t a = 1, b = 0;  // Adler-32
    for (std::uint8_t c : out) a = (a + c) % 65521, b = (b + a) % 65521;
    std::uint32_t want = 0;
    for (std::size_t i = 0; i < 4; ++i) want = want << 8 | data[at + i];
    if ((b << 16 | a) != want) throw Fail{"the image data has a checksum that does not match"};
    return out;
}

inline std::uint32_t be32(const std::uint8_t *p) { return (std::uint32_t(p[0]) << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }

inline const std::array<std::uint32_t, 256> &crcTable() {
    static const auto t = [] {
        std::array<std::uint32_t, 256> table{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        return table;
    }();
    return t;
}
inline std::uint32_t crc(const std::uint8_t *p, std::size_t n) {
    std::uint32_t c = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < n; ++i) c = crcTable()[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

} // namespace pngdetail

/// Checks and decodes a PNG to RGBA8. On failure returns false with `error` set. `maxSide` caps width and height.
inline bool decodePng(std::string_view file, Image &out, std::string &error, std::uint32_t maxSide = 4096) {
    using namespace pngdetail;
    out = {};
    error.clear();
    const auto *d = reinterpret_cast<const std::uint8_t *>(file.data());
    const std::size_t n = file.size();
    try {
        static const std::uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
        if (n < 8 || std::string_view(file.data(), 8) != std::string_view(reinterpret_cast<const char *>(sig), 8))
            throw Fail{"not a PNG file"};
        std::size_t pos = 8;
        std::uint32_t width = 0, height = 0;
        unsigned depth = 0, colour = 0;
        bool header = false, end = false, idatDone = false, sawIdat = false;
        std::vector<std::uint8_t> idat, palette, trns;
        std::size_t chunks = 0;
        while (pos < n) {
            if (end) throw Fail{"data after the end of the image"};
            if (n - pos < 12) throw Fail{"a chunk is cut off"};
            const std::uint32_t len = be32(d + pos);
            if (len > 0x7FFFFFFFu || len > n - pos - 12) throw Fail{"a chunk is cut off"};
            const std::uint8_t *type = d + pos + 4, *data = d + pos + 8;
            for (int i = 0; i < 4; ++i)
                if (!((type[i] >= 'A' && type[i] <= 'Z') || (type[i] >= 'a' && type[i] <= 'z'))) throw Fail{"a chunk has an invalid name"};
            if (crc(type, len + 4) != be32(data + len)) throw Fail{"a chunk's checksum does not match"};
            if (++chunks > 100000) throw Fail{"too many chunks"};
            const std::string_view name(reinterpret_cast<const char *>(type), 4);
            if (!header && name != "IHDR") throw Fail{"the first chunk is not IHDR"};
            if (sawIdat && name != "IDAT") idatDone = true;
            if (name == "IHDR") {
                if (header || len != 13) throw Fail{"invalid IHDR"};
                header = true;
                width = be32(data), height = be32(data + 4);
                depth = data[8], colour = data[9];
                if (data[10] != 0 || data[11] != 0) throw Fail{"unknown compression or filter method"};
                if (data[12] != 0) throw Fail{"interlaced PNGs are not sent; save it without interlacing"};
                if (width == 0 || height == 0) throw Fail{"the image is empty"};
                if (width > maxSide || height > maxSide) throw Fail{"the image is larger than the cap"};
                const bool ok = (colour == 0 && (depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16)) ||
                                (colour == 3 && (depth == 1 || depth == 2 || depth == 4 || depth == 8)) ||
                                ((colour == 2 || colour == 4 || colour == 6) && (depth == 8 || depth == 16));
                if (!ok) throw Fail{"invalid colour type and bit depth"};
            } else if (name == "PLTE") {
                if (sawIdat || !palette.empty() || len % 3 != 0 || len == 0 || len > 768) throw Fail{"invalid palette"};
                if (colour == 3 && len / 3 > (1u << depth)) throw Fail{"the palette is larger than the bit depth allows"};
                palette.assign(data, data + len);
            } else if (name == "tRNS") {
                if (sawIdat || !trns.empty()) throw Fail{"invalid transparency chunk"};
                if ((colour == 3 && (palette.empty() || len > palette.size() / 3)) || (colour == 0 && len != 2) || (colour == 2 && len != 6) ||
                    colour == 4 || colour == 6)
                    throw Fail{"invalid transparency chunk"};
                trns.assign(data, data + len);
            } else if (name == "IDAT") {
                if (idatDone) throw Fail{"image data is split by other chunks"};
                sawIdat = true;
                if (idat.size() + len > (std::size_t(96) << 20)) throw Fail{"too much image data"};
                idat.insert(idat.end(), data, data + len);
            } else if (name == "IEND") {
                if (len != 0) throw Fail{"invalid IEND"};
                end = true;
            } else if (type[0] >= 'A' && type[0] <= 'Z') {
                throw Fail{"unknown critical chunk"};
            }  // other ancillary chunks (text, gamma, colour profiles) are skipped
            pos += 12 + std::size_t(len);
        }
        if (!end) throw Fail{"no IEND (cut off?)"};
        if (!sawIdat) throw Fail{"no image data"};
        if (colour == 3 && palette.empty()) throw Fail{"a palette image without a palette"};
        const unsigned channels = colour == 0 ? 1 : colour == 2 ? 3 : colour == 3 ? 1 : colour == 4 ? 2 : 4;
        const std::size_t bitsPerPixel = std::size_t(channels) * depth;
        const std::size_t rowBytes = (std::size_t(width) * bitsPerPixel + 7) / 8;
        const std::size_t bpp = bitsPerPixel >= 8 ? bitsPerPixel / 8 : 1;
        auto raw = inflateZlib(idat.data(), idat.size(), std::size_t(height) * (rowBytes + 1));
        // Undo the per-row filters in place (PNG section 9).
        std::vector<std::uint8_t> prev(rowBytes, 0);
        for (std::uint32_t y = 0; y < height; ++y) {
            std::uint8_t *row = raw.data() + std::size_t(y) * (rowBytes + 1);
            const unsigned filter = row[0];
            std::uint8_t *px = row + 1;
            for (std::size_t i = 0; i < rowBytes; ++i) {
                const unsigned a = i >= bpp ? px[i - bpp] : 0, b = prev[i], c = i >= bpp ? prev[i - bpp] : 0;
                unsigned v = px[i];
                switch (filter) {
                case 0: break;
                case 1: v += a; break;
                case 2: v += b; break;
                case 3: v += (a + b) / 2; break;
                case 4: {
                    const int p = int(a) + int(b) - int(c), pa = p > int(a) ? p - int(a) : int(a) - p,
                              pb = p > int(b) ? p - int(b) : int(b) - p, pc = p > int(c) ? p - int(c) : int(c) - p;
                    v += (pa <= pb && pa <= pc) ? a : pb <= pc ? b : c;
                    break;
                }
                default: throw Fail{"invalid row filter"};
                }
                px[i] = static_cast<std::uint8_t>(v);
            }
            std::copy(px, px + rowBytes, prev.begin());
        }
        out.width = width;
        out.height = height;
        out.rgba.resize(std::size_t(width) * height * 4);
        const unsigned maxValue = (1u << (depth < 8 ? depth : 8)) - 1;
        for (std::uint32_t y = 0; y < height; ++y) {
            const std::uint8_t *px = raw.data() + std::size_t(y) * (rowBytes + 1) + 1;
            for (std::uint32_t x = 0; x < width; ++x) {
                std::uint8_t *o = out.rgba.data() + (std::size_t(y) * width + x) * 4;
                auto sample = [&](unsigned ch) -> unsigned {  // one channel value, as stored
                    if (depth == 16) return (px[(std::size_t(x) * channels + ch) * 2] << 8) | px[(std::size_t(x) * channels + ch) * 2 + 1];
                    if (depth == 8) return px[std::size_t(x) * channels + ch];
                    const std::size_t bit = std::size_t(x) * depth;
                    return (px[bit / 8] >> (8 - depth - bit % 8)) & ((1u << depth) - 1);
                };
                auto to8 = [&](unsigned v) -> std::uint8_t {
                    if (depth == 16) return static_cast<std::uint8_t>(v >> 8);
                    return static_cast<std::uint8_t>(v * 255 / maxValue);
                };
                switch (colour) {
                case 0: {
                    const unsigned g = sample(0);
                    o[0] = o[1] = o[2] = to8(g);
                    o[3] = (!trns.empty() && g == ((unsigned(trns[0]) << 8 | trns[1]) & (depth == 16 ? 0xFFFFu : maxValue))) ? 0 : 255;
                    break;
                }
                case 2: {
                    const unsigned r = sample(0), g = sample(1), b = sample(2);
                    o[0] = to8(r), o[1] = to8(g), o[2] = to8(b);
                    o[3] = 255;
                    if (!trns.empty()) {
                        const unsigned tr = trns[0] << 8 | trns[1], tg = trns[2] << 8 | trns[3], tb = trns[4] << 8 | trns[5];
                        if (r == tr && g == tg && b == tb) o[3] = 0;
                    }
                    break;
                }
                case 3: {
                    const unsigned i = sample(0);
                    if (i * 3 + 2 >= palette.size()) throw Fail{"a pixel uses a colour outside the palette"};
                    o[0] = palette[i * 3], o[1] = palette[i * 3 + 1], o[2] = palette[i * 3 + 2];
                    o[3] = i < trns.size() ? trns[i] : 255;
                    break;
                }
                case 4: o[0] = o[1] = o[2] = to8(sample(0)), o[3] = to8(sample(1)); break;
                case 6: o[0] = to8(sample(0)), o[1] = to8(sample(1)), o[2] = to8(sample(2)), o[3] = to8(sample(3)); break;
                }
            }
        }
        return true;
    } catch (const Fail &f) {
        out = {};
        error = f.why;
        return false;
    } catch (const std::bad_alloc &) {
        out = {};
        error = "the image is too large to decode";
        return false;
    }
}

/// Writes an RGBA8 image as a PNG with stored (uncompressed) DEFLATE blocks (tests and tools).
inline std::string writePng(const Image &img) {
    using namespace pngdetail;
    std::string out("\x89PNG\r\n\x1a\n", 8);
    auto chunk = [&](const char *type, const std::string &data) {
        std::string c;
        for (int i = 3; i >= 0; --i) c += static_cast<char>((data.size() >> (8 * i)) & 0xFF);
        std::string body = std::string(type, 4) + data;
        c += body;
        const auto v = crc(reinterpret_cast<const std::uint8_t *>(body.data()), body.size());
        for (int i = 3; i >= 0; --i) c += static_cast<char>((v >> (8 * i)) & 0xFF);
        out += c;
    };
    std::string ihdr;
    for (auto v : {img.width, img.height})
        for (int i = 3; i >= 0; --i) ihdr += static_cast<char>((v >> (8 * i)) & 0xFF);
    ihdr += std::string("\x08\x06\x00\x00\x00", 5);
    chunk("IHDR", ihdr);
    std::string raw;
    for (std::uint32_t y = 0; y < img.height; ++y) {
        raw += '\0';
        raw.append(reinterpret_cast<const char *>(img.rgba.data()) + std::size_t(y) * img.width * 4, std::size_t(img.width) * 4);
    }
    std::string z("\x78\x01", 2);
    for (std::size_t at = 0; at < raw.size() || at == 0;) {
        const std::size_t len = std::min<std::size_t>(65535, raw.size() - at);
        z += static_cast<char>(at + len >= raw.size() ? 1 : 0);
        z += static_cast<char>(len & 0xFF), z += static_cast<char>(len >> 8);
        z += static_cast<char>(~len & 0xFF), z += static_cast<char>((~len >> 8) & 0xFF);
        z += raw.substr(at, len);
        at += len;
        if (len == 0) break;
    }
    std::uint32_t a = 1, b = 0;
    for (unsigned char c : raw) a = (a + c) % 65521, b = (b + a) % 65521;
    const std::uint32_t adler = (b << 16) | a;
    for (int i = 3; i >= 0; --i) z += static_cast<char>((adler >> (8 * i)) & 0xFF);
    chunk("IDAT", z);
    chunk("IEND", "");
    return out;
}

} // namespace sixm::stream
