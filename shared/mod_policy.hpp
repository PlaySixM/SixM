#pragma once
// C016/C017: the server's modification policy, sixm.mod-policy.v1, advertised as the "mods" block of the
// status reply (gameplay.toml [mods]). The launcher reads it before Join (mods.cpp
// parse_policy). Without a [mods] section the server advertises nothing, which the launcher treats as
// standard: no client extensions.
//
// The block only describes the server. What a player may actually do is decided by the server: sandbox
// actions are commands of a server resource (server/examples/sandbox.freeroam) with their own permission
// list, and a client extension can never grant itself anything.
#include "shared/json.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <vector>

namespace sixm::modpolicy {

/// 1..40 of [a-z0-9._-] (the launcher's token rule).
inline bool token(const std::string &s, std::size_t max = 40) {
    if (s.empty() || s.size() > max) return false;
    for (char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return false;
    return true;
}
inline bool hex64(const std::string &s) {
    if (s.size() != 64) return false;
    for (char c : s)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

struct Allowed {
    std::string id;
    std::vector<std::string> versions, sha256;
};
struct Policy {
    std::string mode; ///< empty: no [mods] section, nothing advertised
    bool extensions = false;
    std::vector<Allowed> allowed;
    std::vector<std::string> categories, gameplay, restricted;
    std::string note;
};

/// Throws std::invalid_argument naming the bad entry (the server refuses to start with it).
inline void validate(Policy &p) {
    if (p.mode.empty()) return;
    if (p.mode != "vanilla" && p.mode != "approved" && p.mode != "freeroam" && p.mode != "custom" && p.mode != "developer")
        throw std::invalid_argument("[mods] mode must be vanilla, approved, freeroam, custom or developer");
    if (p.mode == "vanilla") p.extensions = false;
    if (p.allowed.size() > 24) throw std::invalid_argument("[mods] allowed lists at most 24 packages");
    std::vector<std::string> ids;
    for (const auto &a : p.allowed) {
        if (std::find(ids.begin(), ids.end(), a.id) != ids.end()) throw std::invalid_argument("[mods] duplicate approved package id");
        ids.push_back(a.id);
        if (a.sha256.empty() || a.versions.empty()) throw std::invalid_argument("[mods] approved packages require explicit versions and SHA-256 hashes");
        if (!token(a.id, 64)) throw std::invalid_argument("[mods] allowed: \"" + a.id.substr(0, 64) + "\" is not a package id");
        if (a.versions.size() > 8 || a.sha256.size() > 8) throw std::invalid_argument("[mods] allowed: at most 8 versions and 8 hashes per package");
        for (const auto &v : a.versions)
            if (!token(v, 32)) throw std::invalid_argument("[mods] allowed " + a.id + ": invalid version");
        for (const auto &h : a.sha256)
            if (!hex64(h)) throw std::invalid_argument("[mods] allowed " + a.id + ": sha256 must be 64 lower-case hex digits");
    }
    for (auto *list : {&p.categories, &p.gameplay, &p.restricted}) {
        if (list->size() > 16) throw std::invalid_argument("[mods] categories, gameplay and restricted list at most 16 names each");
        for (const auto &n : *list)
            if (!token(n)) throw std::invalid_argument("[mods] \"" + n.substr(0, 40) + "\" is not a valid name");
    }
    for (const auto &g : p.gameplay)
        for (const auto &r : p.restricted)
            if (g == r) throw std::invalid_argument("[mods] \"" + g + "\" is both offered and restricted");
    if (p.note.size() > 200) {
        size_t end = 200;
        while (end && (static_cast<unsigned char>(p.note[end]) & 0xc0) == 0x80) --end;
        p.note.resize(end);
    }
    for (char &c : p.note)
        if (static_cast<unsigned char>(c) < 0x20) c = ' ';
}

inline std::string strings(const std::vector<std::string> &v) {
    std::string out = "[";
    for (std::size_t i = 0; i < v.size(); ++i) out += (i ? ",\"" : "\"") + jsonEscape(v[i]) + "\"";
    return out + "]";
}

/// The "mods" block (JSON object), or "" when nothing is advertised.
inline std::string json(const Policy &p) {
    if (p.mode.empty()) return {};
    std::string allowed = "[";
    for (std::size_t i = 0; i < p.allowed.size(); ++i) {
        const auto &a = p.allowed[i];
        allowed += (i ? "," : "") + std::string("{\"id\":\"") + jsonEscape(a.id) + "\",\"versions\":" + strings(a.versions) +
                   ",\"sha256\":" + strings(a.sha256) + "}";
    }
    allowed += "]";
    return "{\"schema\":\"sixm.mod-policy.v1\",\"mode\":\"" + p.mode + "\",\"extensions\":" + (p.extensions ? "true" : "false") +
           ",\"allowed\":" + allowed + ",\"categories\":" + strings(p.categories) + ",\"gameplay\":" + strings(p.gameplay) +
           ",\"restricted\":" + strings(p.restricted) + ",\"note\":\"" + jsonEscape(p.note) + "\"}";
}

} // namespace sixm::modpolicy
