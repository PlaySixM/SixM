#pragma once
// The list of game files SixM built for one server session (docs/developers/STREAM_CONTENT.md): the client writes it
// into the session folder, the game module reads it (stream_seam.cpp) and gives each file to the game's streamer.
//
//   %LOCALAPPDATA%\SixM\Launcher\stream\<game process id>\session.txt
//
//   sixm.stream-session.v1
//   <sha256> <replace 0|1> <file name>
//
// File names are plain (a-z 0-9 _, one dot, a known game extension) and live in the same folder; nothing outside it is
// ever named. The module checks each file's SHA-256 and RSC8 header before the game sees it. `replace` 1 lets the file
// stand in for a stock file of the same name (the server's [stream] replace); 0 only adds new names.
#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::larp::stream {

struct SessionFile {
    std::string hash;  ///< SHA-256, 64 lower-case hex digits
    bool replace = false;
    std::string name;  ///< e.g. "acme_shop_signs.ztd"
    bool operator==(const SessionFile &) const = default;
};

inline constexpr std::string_view sessionMagic = "sixm.stream-session.v1";
inline constexpr std::size_t maxSessionFiles = 2048;
/// GTA VI 1.0.2.1 copies a local path into a 256-byte buffer (VISE): longer paths are refused.
inline constexpr std::size_t maxGamePath = 250;

inline bool sessionExtension(std::string_view ext) {
    return ext == "ztd" || ext == "zdr" || ext == "ztyp" || ext == "zft" || ext == "zbn";
}

inline bool validSessionName(std::string_view n) {
    const auto dot = n.find('.');
    if (dot == std::string_view::npos || dot == 0 || n.find('.', dot + 1) != std::string_view::npos || n.size() > 80) return false;
    const auto stem = n.substr(0, dot);
    return std::all_of(stem.begin(), stem.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; }) &&
           sessionExtension(n.substr(dot + 1));
}

inline std::string writeSession(const std::vector<SessionFile> &files) {
    std::string out(sessionMagic);
    out += '\n';
    for (const auto &f : files) out += f.hash + (f.replace ? " 1 " : " 0 ") + f.name + '\n';
    return out;
}

/// Parses a session list; nullopt (and `error`) when any line breaks a rule: the whole list is then ignored.
inline std::optional<std::vector<SessionFile>> parseSession(std::string_view text, std::string &error) {
    std::vector<SessionFile> out;
    std::size_t pos = 0, line = 0;
    auto bad = [&](const char *why) {
        error = "session list line " + std::to_string(line) + ": " + why;
        return std::nullopt;
    };
    if (text.size() > (1u << 20)) return bad("larger than 1 MiB");
    while (pos < text.size()) {
        const auto end = text.find('\n', pos);
        if (end == std::string_view::npos) return ++line, bad("no final line break");
        const auto l = text.substr(pos, end - pos);
        pos = end + 1;
        if (++line == 1) {
            if (l != sessionMagic) return bad("not a SixM session list");
            continue;
        }
        if (l.size() < 68 || l[64] != ' ' || (l[65] != '0' && l[65] != '1') || l[66] != ' ') return bad("malformed");
        SessionFile f{std::string(l.substr(0, 64)), l[65] == '1', std::string(l.substr(67))};
        if (!std::all_of(f.hash.begin(), f.hash.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }))
            return bad("invalid SHA-256");
        if (!validSessionName(f.name)) return bad("invalid file name");
        if (std::any_of(out.begin(), out.end(), [&](const SessionFile &o) { return o.name == f.name; })) return bad("a file twice");
        if (out.size() >= maxSessionFiles) return bad("too many files");
        out.push_back(std::move(f));
    }
    if (line == 0) return bad("empty");
    // Drawables before archetype files: an archetype names drawables that must already be registered.
    std::stable_sort(out.begin(), out.end(), [](const SessionFile &a, const SessionFile &b) {
        return (a.name.ends_with(".ztyp") ? 1 : 0) < (b.name.ends_with(".ztyp") ? 1 : 0);
    });
    return out;
}

/// The RSC8 header a built file starts with: "RSC8", then sizes that fit the file (VISE rsc8.py layout).
inline bool plausibleRsc8(std::string_view head16, std::uint64_t fileSize) {
    if (head16.size() < 16 || head16.substr(0, 4) != "RSC8") return false;
    auto u32 = [&](std::size_t at) {
        return std::uint32_t(static_cast<unsigned char>(head16[at])) | std::uint32_t(static_cast<unsigned char>(head16[at + 1])) << 8 |
               std::uint32_t(static_cast<unsigned char>(head16[at + 2])) << 16 | std::uint32_t(static_cast<unsigned char>(head16[at + 3])) << 24;
    };
    const std::uint64_t sys = u32(8) & 0x7FFFFFF0u, gfx = u32(12) & 0xFFFFFFF0u;
    return sys >= 16 && 16 + sys + gfx == fileSize;
}

} // namespace sixm::larp::stream
