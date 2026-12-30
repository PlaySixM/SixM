#pragma once
// The stream manifest (docs/developers/STREAM_CONTENT.md): every stream file a server offers, one line each, in a fixed
// order. The server sends its SHA-256 (the digest) in the content.stream event; the client fetches the text by that
// hash like any file, so a manifest that changed on the way is refused. No JSON: every field is a plain word of
// a-z A-Z 0-9 . _ - /, so parsing is a split on spaces and cannot be confused.
//
//   sixm.stream.v1
//   <kind> <mode> <resource> <target> <name> <donor> <path> <sha256> <size> <required>
//
// kind sound|texture|model; mode add|replace; "-" for an empty field; required 0|1. Lines sorted by resource, then path.
#include "shared/stream_rules.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace sixm::stream {

struct Entry {
    Kind kind{};
    Mode mode = Mode::add;
    std::string resource;  ///< the resource that sends it
    std::string target;    ///< texture: dictionary; model: model name; sound: empty
    std::string name;      ///< texture: texture name in the dictionary; sound: what Lua calls it; model: empty
    std::string donor;     ///< model: the stock model the client builds on; else empty
    std::string path;      ///< relative to the resource's stream folder
    std::string hash;      ///< SHA-256 of the file, 64 lower-case hex digits
    std::uint32_t size = 0;
    bool required = false; ///< the player cannot join without it
    bool operator==(const Entry &) const = default;
};

inline constexpr std::string_view manifestMagic = "sixm.stream.v1";

inline std::string field(const std::string &s) { return s.empty() ? std::string("-") : s; }

/// The manifest text of `entries` (sorted here).
inline std::string writeManifest(std::vector<Entry> entries) {
    std::sort(entries.begin(), entries.end(),
              [](const Entry &a, const Entry &b) { return std::tie(a.resource, a.path) < std::tie(b.resource, b.path); });
    std::string out(manifestMagic);
    out += '\n';
    for (const auto &e : entries) {
        out += std::string(kindName(e.kind)) + ' ' + std::string(modeName(e.mode)) + ' ' + field(e.resource) + ' ' + field(e.target) +
               ' ' + field(e.name) + ' ' + field(e.donor) + ' ' + field(e.path) + ' ' + e.hash + ' ' + std::to_string(e.size) + ' ' +
               (e.required ? "1" : "0") + '\n';
    }
    return out;
}

/// Parses a manifest; on failure returns nullopt and sets `error`. Checks every field's shape and the caps that do not
/// depend on the server's settings (file sizes, counts, duplicate paths and names).
inline std::optional<std::vector<Entry>> parseManifest(std::string_view text, std::string &error, const Limits &limits = {}) {
    error.clear();
    if (text.size() > maxManifest) {
        error = "the manifest is larger than 1 MiB";
        return std::nullopt;
    }
    std::vector<Entry> out;
    std::size_t pos = 0, lineNo = 0;
    std::uint64_t total = 0;
    struct Usage { std::size_t files{}; std::uint64_t bytes{}; };
    std::map<std::string, Usage> usage;
    auto bad = [&](const std::string &why) {
        error = "manifest line " + std::to_string(lineNo) + ": " + why;
        return std::nullopt;
    };
    while (pos < text.size()) {
        const auto end = text.find('\n', pos);
        if (end == std::string_view::npos) {
            ++lineNo;
            return bad("does not end with a line break");
        }
        const auto line = text.substr(pos, end - pos);
        pos = end + 1;
        if (++lineNo == 1) {
            if (line != manifestMagic)
                return bad("not a SixM stream manifest (sixm.stream.v1)");
            continue;
        }
        std::vector<std::string_view> f;
        std::size_t s = 0;
        while (s <= line.size()) {
            const auto e = std::min(line.find(' ', s), line.size());
            f.push_back(line.substr(s, e - s));
            s = e + 1;
        }
        if (f.size() != 10)
            return bad("has " + std::to_string(f.size()) + " fields, not 10");
        for (const auto &x : f)
            if (x.empty() || !validField(x))
                return bad("a field is empty or has characters outside a-z A-Z 0-9 . _ - /");
        auto word = [](std::string_view x) { return x == "-" ? std::string() : std::string(x); };
        Entry e;
        if (!parseKind(f[0], e.kind)) return bad("unknown kind");
        if (!parseMode(f[1], e.mode)) return bad("unknown mode");
        e.resource = word(f[2]);
        e.target = word(f[3]);
        e.name = word(f[4]);
        e.donor = word(f[5]);
        e.path = word(f[6]);
        e.hash = std::string(f[7]);
        if (e.resource.empty() || e.resource.size() > 64) return bad("no resource");
        if (!content::validRelative(e.path)) return bad("invalid path");
        if (!content::validHash(e.hash)) return bad("invalid SHA-256");
        std::uint64_t size = 0;
        if (f[8].size() > 10) return bad("invalid size");
        for (char c : f[8]) {
            if (c < '0' || c > '9') return bad("invalid size");
            size = size * 10 + static_cast<unsigned>(c - '0');
        }
        if (f[9] != "0" && f[9] != "1") return bad("required is 0 or 1");
        e.required = f[9] == "1";
        const std::uint32_t cap = e.kind == Kind::sound ? limits.sound : e.kind == Kind::texture ? limits.texture : limits.model;
        if (size == 0 || size > cap) return bad("size outside 1.." + std::to_string(cap));
        e.size = static_cast<std::uint32_t>(size);
        auto &used = usage[e.resource];
        if (++used.files > limits.filesPerResource || (used.bytes += size) > limits.perResource)
            return bad("stream resource over file or byte limit: " + e.resource);
        switch (e.kind) {
        case Kind::sound:
            if (e.mode != Mode::add || !e.target.empty() || e.name.empty() || !e.donor.empty())
                return bad("a sound is mode add with a name, no target or donor");
            break;
        case Kind::texture:
            if (!validGameName(e.target) || !validGameName(e.name) || !e.donor.empty())
                return bad("a texture names its dictionary and itself (a-z 0-9 _), no donor");
            if (e.mode == Mode::add && !validAddName(e.target, e.resource))
                return bad("a new dictionary's name starts with the resource's prefix (" + namePrefix(e.resource) + "_)");
            break;
        case Kind::model:
            if (!validGameName(e.target) || !e.name.empty() || !validGameName(e.donor))
                return bad("a model names itself and its donor (a-z 0-9 _)");
            if (e.mode == Mode::add && !validAddName(e.target, e.resource))
                return bad("a new model's name starts with the resource's prefix (" + namePrefix(e.resource) + "_)");
            break;
        }
        for (const auto &o : out) {
            if (o.resource == e.resource && o.path == e.path) return bad("the same file twice");
            if (e.kind == Kind::sound && o.kind == Kind::sound && o.resource == e.resource && o.name == e.name)
                return bad("two sounds with one name");
            if (e.kind != Kind::sound && o.kind == e.kind && o.target == e.target && o.name == e.name)
                return bad("two files for one game name (" + e.target + (e.name.empty() ? "" : "/" + e.name) + ")");
        }
        if (out.size() >= limits.filesPerServer) return bad("more than " + std::to_string(limits.filesPerServer) + " files");
        total += e.size;
        if (total > limits.maxPerServer) return bad("files larger than " + std::to_string(limits.maxPerServer >> 20) + " MiB together");
        out.push_back(std::move(e));
    }
    if (lineNo == 0) {
        error = "the manifest is empty";
        return std::nullopt;
    }
    return out;
}

} // namespace sixm::stream
