#pragma once
// Ogg Opus check (RFC 3533 Ogg, RFC 7845 Ogg Opus, RFC 6716 section 3.1 packet TOC) for server-sent sounds
// (docs/developers/STREAM_CONTENT.md). It walks every page before a decoder sees a byte: capture pattern, version, page
// CRC, one logical stream, consecutive page numbers, the OpusHead and OpusTags headers on pages of their own, granule
// positions that never go back, an end-of-stream page last, every audio packet's TOC and its duration, and the total
// duration against the cap. The packets it returns are what the client's Opus decoder gets, nothing else.
// Written for SixM from the RFCs.
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::stream {

struct OggOpus {
    int channels = 0;               ///< 1 or 2
    std::uint16_t preSkip = 0;      ///< samples at 48 kHz the decoder drops first
    std::int16_t outputGain = 0;    ///< Q7.8 dB
    std::uint64_t samples = 0;      ///< playable length at 48 kHz (end granule minus pre-skip)
    std::vector<std::string> packets;  ///< audio packets in order
};

namespace oggdetail {
inline const std::array<std::uint32_t, 256> &crcTable() {
    static const auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t r = i << 24;
            for (int k = 0; k < 8; ++k)
                r = (r & 0x80000000u) ? (r << 1) ^ 0x04C11DB7u : r << 1;
            t[i] = r;
        }
        return t;
    }();
    return table;
}
inline std::uint32_t le32(const unsigned char *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (std::uint32_t(p[3]) << 24); }
inline std::uint64_t le64(const unsigned char *p) { return le32(p) | (std::uint64_t(le32(p + 4)) << 32); }

/// Samples (48 kHz) one Opus packet holds, or 0 when its TOC is not valid (RFC 6716 3.1, 3.2).
inline std::uint32_t packetSamples(std::string_view packet) {
    if (packet.empty())
        return 0;
    const auto toc = static_cast<unsigned char>(packet[0]);
    const unsigned config = toc >> 3;
    static const std::uint32_t silk[] = {480, 960, 1920, 2880}, hybrid[] = {480, 960}, celt[] = {120, 240, 480, 960};
    const std::uint32_t frame = config < 12 ? silk[config % 4] : config < 16 ? hybrid[(config - 12) % 2] : celt[(config - 16) % 4];
    std::uint32_t frames = 0;
    switch (toc & 3) {
    case 0: frames = 1; break;
    case 1:
        if ((packet.size() - 1) % 2 != 0) return 0;  // two frames of equal size
        frames = 2;
        break;
    case 2:
        if (packet.size() < 2) return 0;
        frames = 2;
        break;
    case 3:
        if (packet.size() < 2) return 0;
        frames = static_cast<unsigned char>(packet[1]) & 0x3F;
        if (frames == 0) return 0;
        break;
    }
    const std::uint32_t total = frames * frame;
    return total <= 5760 ? total : 0;  // at most 120 ms
}
} // namespace oggdetail

inline constexpr std::size_t maxOpusPacket = 8192;

/// Checks an Ogg Opus file; on failure returns false with `error` set. `maxSeconds` caps the playable length.
inline bool checkOggOpus(std::string_view file, OggOpus &out, std::string &error, std::uint32_t maxSeconds = 300) {
    using namespace oggdetail;
    out = {};
    error.clear();
    const auto *d = reinterpret_cast<const unsigned char *>(file.data());
    const std::size_t n = file.size();
    std::size_t pos = 0;
    std::uint32_t serial = 0, expectedSeq = 0;
    std::int64_t lastGranule = 0;
    bool eos = false;
    std::string packet;          // packet being assembled across segments and pages
    std::size_t packetIndex = 0; // 0 OpusHead, 1 OpusTags, then audio
    std::uint64_t audioSamples = 0;
    auto fail = [&](const std::string &why) {
        error = why;
        out = {};
        return false;
    };
    while (pos < n) {
        if (eos)
            return fail("data after the end-of-stream page");
        if (n - pos < 27)
            return fail("a page header is cut off");
        const unsigned char *h = d + pos;
        if (h[0] != 'O' || h[1] != 'g' || h[2] != 'g' || h[3] != 'S')
            return fail("not an Ogg page where one should start (capture pattern)");
        if (h[4] != 0)
            return fail("unknown Ogg version");
        const unsigned flags = h[5];
        if (flags & ~7u)
            return fail("unknown page flags");
        const auto granule = static_cast<std::int64_t>(le64(h + 6));
        const std::uint32_t pageSerial = le32(h + 14), seq = le32(h + 18), crc = le32(h + 22);
        const unsigned segments = h[26];
        if (n - pos - 27 < segments)
            return fail("a page's segment table is cut off");
        std::size_t body = 0;
        for (unsigned i = 0; i < segments; ++i)
            body += h[27 + i];
        const std::size_t pageSize = 27 + segments + body;
        if (n - pos < pageSize)
            return fail("a page is cut off");
        // CRC over the page with its CRC field taken as zero.
        std::uint32_t c = 0;
        const auto &table = crcTable();
        for (std::size_t i = 0; i < pageSize; ++i) {
            const unsigned char b = (i >= 22 && i < 26) ? 0 : h[i];
            c = (c << 8) ^ table[((c >> 24) ^ b) & 0xFF];
        }
        if (c != crc)
            return fail("a page's checksum does not match (page " + std::to_string(seq) + ")");
        const bool first = pos == 0;
        if (first) {
            if (!(flags & 2))
                return fail("the first page does not begin the stream");
            serial = pageSerial;
        } else {
            if (flags & 2)
                return fail("more than one logical stream (chained or multiplexed files are not sent)");
            if (pageSerial != serial)
                return fail("more than one logical stream (chained or multiplexed files are not sent)");
        }
        if (seq != expectedSeq)
            return fail("a page is missing or out of order");
        ++expectedSeq;
        const bool continued = (flags & 1) != 0;
        if (continued != !packet.empty())
            return fail("a page's continuation flag does not match the packet before it");
        eos = (flags & 4) != 0;
        const unsigned char *b = h + 27 + segments;
        bool packetEnded = false;
        for (unsigned i = 0; i < segments; ++i) {
            const unsigned len = h[27 + i];
            packet.append(reinterpret_cast<const char *>(b), len);
            b += len;
            if (packet.size() > (packetIndex < 2 ? 65536 : maxOpusPacket))
                return fail(packetIndex < 2 ? "the Opus headers are larger than 64 KiB" : "an audio packet is larger than 8 KiB");
            if (len == 255)
                continue;  // the packet goes on
            packetEnded = true;
            if (packetIndex == 0) {
                if (packet.size() < 19 || packet.compare(0, 8, "OpusHead") != 0)
                    return fail("the first packet is not OpusHead (not an Opus file)");
                const auto *p = reinterpret_cast<const unsigned char *>(packet.data());
                if ((p[8] & 0xF0) != 0)
                    return fail("unsupported OpusHead version");
                out.channels = p[9];
                out.preSkip = static_cast<std::uint16_t>(p[10] | (p[11] << 8));
                out.outputGain = static_cast<std::int16_t>(p[16] | (p[17] << 8));
                if (out.channels < 1 || out.channels > 2 || p[18] != 0)
                    return fail("sounds are mono or stereo (channel mapping family 0)");
                if (i + 1 != segments || flags & 1 || !first)
                    return fail("OpusHead is not alone on the first page");
                if (granule != 0)
                    return fail("the OpusHead page has a granule position");
            } else if (packetIndex == 1) {
                if (packet.size() < 16 || packet.compare(0, 8, "OpusTags") != 0)
                    return fail("the second packet is not OpusTags");
                if (i + 1 != segments)
                    return fail("OpusTags does not end its page");
                if (granule != 0)
                    return fail("the OpusTags page has a granule position");
            } else {
                const auto s = packetSamples(packet);
                if (s == 0)
                    return fail("an audio packet is not valid Opus (packet " + std::to_string(packetIndex - 1) + ")");
                audioSamples += s;
                if (audioSamples > std::uint64_t(maxSeconds + 1) * 48000)
                    return fail("longer than " + std::to_string(maxSeconds) + " seconds");
                out.packets.push_back(std::move(packet));
            }
            packet.clear();
            ++packetIndex;
        }
        if (packetIndex >= 2 && packetEnded && granule != -1) {
            if (granule < lastGranule)
                return fail("granule positions go back");
            lastGranule = granule;
        }
        pos += pageSize;
    }
    if (!eos)
        return fail("no end-of-stream page (cut off?)");
    if (!packet.empty())
        return fail("the last packet is cut off");
    if (packetIndex < 2)
        return fail("no OpusHead and OpusTags");
    if (out.packets.empty())
        return fail("no audio");
    // The end granule may trim the last packet (RFC 7845 4.5), never more than the audio holds.
    if (static_cast<std::uint64_t>(lastGranule) > audioSamples || static_cast<std::uint64_t>(lastGranule) < out.preSkip)
        return fail("the end granule position does not match the audio");
    out.samples = static_cast<std::uint64_t>(lastGranule) - out.preSkip;
    if (out.samples > std::uint64_t(maxSeconds) * 48000)
        return fail("longer than " + std::to_string(maxSeconds) + " seconds");
    return true;
}

/// Builds an Ogg Opus file from packets (tests and tools): one packet per page after the headers, granule positions
/// counted from each packet's TOC, end-of-stream on the last page.
inline std::string writeOggOpus(const std::vector<std::string> &packets, int channels, std::uint16_t preSkip = 312,
                                std::uint32_t serial = 0x51C3A1u) {
    using namespace oggdetail;
    std::string out;
    std::uint32_t seq = 0;
    auto page = [&](const std::string &packet, unsigned flags, std::int64_t granule) {
        std::string h(27, '\0');
        h[0] = 'O', h[1] = 'g', h[2] = 'g', h[3] = 'S';
        h[5] = static_cast<char>(flags);
        for (int i = 0; i < 8; ++i) h[6 + i] = static_cast<char>((static_cast<std::uint64_t>(granule) >> (8 * i)) & 0xFF);
        for (int i = 0; i < 4; ++i) h[14 + i] = static_cast<char>((serial >> (8 * i)) & 0xFF);
        for (int i = 0; i < 4; ++i) h[18 + i] = static_cast<char>((seq >> (8 * i)) & 0xFF);
        ++seq;
        std::string lacing;
        std::size_t left = packet.size();
        while (left >= 255) lacing += static_cast<char>(255), left -= 255;
        lacing += static_cast<char>(left);
        h[26] = static_cast<char>(lacing.size());
        std::string pg = h + lacing + packet;
        std::uint32_t c = 0;
        for (unsigned char b : pg) c = (c << 8) ^ crcTable()[((c >> 24) ^ b) & 0xFF];
        for (int i = 0; i < 4; ++i) pg[22 + i] = static_cast<char>((c >> (8 * i)) & 0xFF);
        out += pg;
    };
    std::string head = "OpusHead";
    head += static_cast<char>(1);
    head += static_cast<char>(channels);
    head += static_cast<char>(preSkip & 0xFF);
    head += static_cast<char>(preSkip >> 8);
    head += std::string("\x80\xBB\x00\x00", 4);  // 48000 Hz input
    head += std::string(2, '\0');                // output gain
    head += '\0';                                // mapping family 0
    page(head, 2, 0);
    page(std::string("OpusTags") + std::string("\x04\x00\x00\x00SixM\x00\x00\x00\x00", 12), 0, 0);
    std::int64_t granule = 0;  // decoded samples so far, pre-skip included (RFC 7845 4)
    for (std::size_t i = 0; i < packets.size(); ++i) {
        granule += packetSamples(packets[i]);
        page(packets[i], i + 1 == packets.size() ? 4 : 0, granule);
    }
    return out;
}

} // namespace sixm::stream
