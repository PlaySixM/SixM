#pragma once
// Server-sent game content ("stream" content, docs/developers/STREAM_CONTENT.md): the rules the server applies before it
// offers a file and the client applies again before it keeps one. Shared so both sides refuse the same things.
//
// What travels is never a game file: sounds as Ogg Opus (played by SixM's own mixer), textures as PNG and models as
// SixM meshes (.sxm). The player's client turns textures and models into game files itself, from the player's own game
// data, so the game never parses a byte a server wrote.
#include "shared/content_rules.hpp"
#include "shared/rage_key.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>

namespace sixm::stream {

enum class Kind : std::uint8_t { sound = 1, texture = 2, model = 3 };
enum class Mode : std::uint8_t { add = 1, replace = 2 };

inline std::string_view kindName(Kind k) {
    switch (k) {
    case Kind::sound: return "sound";
    case Kind::texture: return "texture";
    case Kind::model: return "model";
    }
    return "?";
}
inline bool parseKind(std::string_view s, Kind &out) {
    if (s == "sound") return out = Kind::sound, true;
    if (s == "texture") return out = Kind::texture, true;
    if (s == "model") return out = Kind::model, true;
    return false;
}
inline std::string_view modeName(Mode m) { return m == Mode::replace ? "replace" : "add"; }
inline bool parseMode(std::string_view s, Mode &out) {
    if (s == "add") return out = Mode::add, true;
    if (s == "replace") return out = Mode::replace, true;
    return false;
}

/// Caps (DESIGN.md 2.2). The server operator may raise `perServer` (up to `maxPerServer`); the rest are fixed.
struct Limits {
    std::uint64_t perServer = 512ull << 20;   ///< all stream files of the server together
    std::uint64_t maxPerServer = 2048ull << 20;
    std::size_t filesPerServer = 2048;
    std::size_t filesPerResource = 512;
    std::uint64_t perResource = 128ull << 20;
    std::uint32_t sound = 8u << 20;           ///< one Ogg Opus file
    std::uint32_t soundSeconds = 300;
    std::uint32_t texture = 16u << 20;        ///< one PNG
    std::uint32_t textureSide = 4096;
    std::uint32_t model = 8u << 20;           ///< one .sxm
};
inline constexpr std::uint32_t maxStreamFile = 16u << 20;  ///< the largest file of any kind (the client's fetch cap)
inline constexpr std::size_t maxManifest = 1u << 20;       ///< the manifest text itself

/// The kind a file in a resource's stream folder is, by its extension; false for anything SixM does not send.
inline bool kindOfPath(std::string_view path, Kind &out) {
    const auto dot = path.rfind('.');
    if (dot == std::string_view::npos)
        return false;
    std::string ext(path.substr(dot));
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (ext == ".opus" || ext == ".ogg") return out = Kind::sound, true;
    if (ext == ".png") return out = Kind::texture, true;
    if (ext == ".sxm") return out = Kind::model, true;
    return false;
}

/// Why a file is not sent, for files whose extension is a game format or a program: the author learns what to send
/// instead. Empty for other unknown extensions (generic refusal).
inline std::string refusalHint(std::string_view path) {
    const auto dot = path.rfind('.');
    if (dot == std::string_view::npos)
        return {};
    std::string ext(path.substr(dot));
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    static const char *game[] = {".ztd", ".zdr", ".zft", ".zdd", ".ztyp", ".zmap", ".zbn", ".zcd", ".zmt", ".zbft", ".awc",
                                 ".rpf", ".ttpf", ".ytd", ".ydr", ".yft", ".ydd", ".ytyp", ".ymap", ".ybn", ".meta", ".ymt"};
    static const char *programs[] = {".dll", ".asi", ".exe", ".lua", ".luau", ".ysc", ".gfx", ".bat", ".cmd", ".ps1", ".js", ".sys"};
    for (const char *e : game)
        if (ext == e)
            return "game files are never sent to players; send the source instead (PNG for textures, .sxm for models, "
                   "Ogg Opus for sounds) and each player's SixM builds the game file from their own game";
    for (const char *e : programs)
        if (ext == e)
            return "programs and scripts are never sent to players";
    if (ext == ".wav" || ext == ".mp3" || ext == ".flac")
        return "sounds are sent as Ogg Opus (.opus); convert it, e.g. ffmpeg -i in" + ext + " -c:a libopus out.opus";
    if (ext == ".jpg" || ext == ".jpeg" || ext == ".dds" || ext == ".tga" || ext == ".webp")
        return "textures are sent as PNG; convert it";
    if (ext == ".obj" || ext == ".glb" || ext == ".gltf" || ext == ".fbx")
        return "models are sent as SixM meshes (.sxm); make one with sixm-server --make-sxm <model.obj> <out.sxm>";
    return {};
}

/// The prefix a resource's new names start with: its id with every character outside a-z 0-9 as '_' ("acme.shop" ->
/// "acme_shop"). Upper case folds to lower case.
inline std::string namePrefix(std::string_view resource) {
    std::string out;
    for (char c : resource) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
        out += (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ? c : '_';
    }
    return out;
}

/// A game name SixM writes: 3-63 of a-z 0-9 _, starting with a letter.
inline bool validGameName(std::string_view n) {
    return n.size() >= 3 && n.size() <= 63 && n.front() >= 'a' && n.front() <= 'z' &&
           std::all_of(n.begin(), n.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; });
}

/// A new name a resource adds: a valid game name that starts with "<prefix>_" and has something after it.
inline bool validAddName(std::string_view n, std::string_view resource) {
    const auto prefix = namePrefix(resource) + "_";
    return validGameName(n) && n.size() > prefix.size() && n.substr(0, prefix.size()) == prefix;
}

/// Field text in the manifest: 0-200 of a-z A-Z 0-9 . _ - / (no spaces, tabs or line breaks).
inline bool validField(std::string_view s) {
    return s.size() <= 200 && std::all_of(s.begin(), s.end(), [](char c) {
               return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' ||
                      c == '-' || c == '/';
           });
}

} // namespace sixm::stream
