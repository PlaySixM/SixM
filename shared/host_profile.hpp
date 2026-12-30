#pragma once
// A014: host-independent compatibility contract.
//
// A client names the compatibility host it runs on (Larp, Whiplash, a headless or synthetic
// test client) in its hello, as optional TLV tag 8. The name is informational: the server
// never trusts it for authority. Gameplay stays validated per record, whatever host a client
// names. Operators can still use it to give clear admission errors (`--allow-hosts`), and
// it is logged per session so mixed-host sessions can be diagnosed.
//
// Capability *requirements* (`--require-caps`) are checked against the capabilities the
// server actually granted in the welcome, never against bare claims: a client that claims a
// capability still has every record it sends checked by the server.
//
// A rejected client receives tag 8 on the reject record, e.g. "missing=vehicles,runtime-ready"
// or "host=whiplash;allowed=larp", so it can show a specific, actionable message.
#include "protocol/codec.hpp"

#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::compat {

inline constexpr std::size_t maxBytes = 256;  // tag 8, either direction

struct CapabilityName {
    std::string_view name;
    Id bit;
};
// Canonical names for the negotiated protocol capability bits.
inline constexpr CapabilityName capabilityNames[] = {
    {"marker", markerCapability},          {"gameplay", gameplayCapability},
    {"spatial", spatialCapability},        {"player-tags", playerTagCapability},
    {"jump", jumpCapability},              {"runtime-ready", runtimeReadyCapability},
    {"vehicles", vehicleCapability},       {"spawn-target", spawnTargetCapability},
    {"sixm-0.2.39", lookCapability},       {"relocation", relocationCapability},
    {"fast-motion", fastMotionCapability}, {"vehicle-look", vehicleLookCapability},
    {"population", populationCapability},
    {"weapons", weaponCapability},          {"traffic", trafficCapability},
    {"spots", spotCapability},
    {"npc-drivers", npcDriverCapability},  // people who drive for a script
    {"robbery-world", robberyWorldCapability},  // 0.2.43 shared robbery world state
    {"starter-weapons", starterWeaponsCapability},
    {"player-samples", playerSampleCapability}, {"pose-batch", poseBatchCapability}, {"adaptive-rates", adaptiveRateCapability},
    {"player-states", playerStateCapability},
    {"npc-combat", npcCombatCapability},   {"npc-handover", npcHandoverCapability},
    {"robbery-clerk", robberyClerkCapability}, {"crew-dispatch", crewDispatchCapability},
    {"stream", streamCapability},          {"stream-sound", streamSoundCapability},
    {"interact", interactCapability},      // 0.2.46 press-E prompts
    {"hoverbike", hoverbikeCapability},    // Skyhook hoverbikes
    {"powers", powersCapability},          // after 0.2.46: flight, super jump
    {"hex", hexCapability},                // the hexlord's powers
    {"arena", arenaCapability},            // SixM Arcade
    {"voice-channels", voiceChannelCapability},  // radio channels and calls for scripts
};

/// Bit for a canonical capability name; 0 if unknown.
inline Id capabilityBit(std::string_view name) {
    for (const auto &c : capabilityNames)
        if (c.name == name) return c.bit;
    return 0;
}

/// Comma-separated canonical names of the bits in `caps` (in table order).
inline std::string describe(Id caps) {
    std::string out;
    for (const auto &c : capabilityNames)
        if (caps & c.bit) out += (out.empty() ? "" : ",") + std::string(c.name);
    return out;
}

/// A host profile or list item: 1..64 bytes of [a-z0-9._/-], starting with a letter or digit.
/// Examples: "larp/1.3.0", "whiplash/2.0-nvidia", "headless", "synthapp".
inline bool validToken(std::string_view s) {
    if (s.empty() || s.size() > 64) return false;
    for (char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '/' || c == '-'))
            return false;
    return s[0] != '.' && s[0] != '/' && s[0] != '-' && s[0] != '_';
}

/// Host family: the part before '/', e.g. "larp" for "larp/1.3.0".
inline std::string_view family(std::string_view profile) {
    return profile.substr(0, profile.find('/'));
}

/// Splits "a,b,c" into validated tokens; throws on an empty or invalid item.
inline std::vector<std::string> splitList(std::string_view list) {
    std::vector<std::string> out;
    if (list.empty() || list.back() == ',') throw std::runtime_error("empty list item");
    while (!list.empty()) {
        auto comma = list.find(',');
        auto item = list.substr(0, comma);
        if (!validToken(item)) throw std::runtime_error("invalid list item '" + std::string(item) + "'");
        out.emplace_back(item);
        list = comma == std::string_view::npos ? std::string_view{} : list.substr(comma + 1);
    }
    return out;
}

/// Parses "--require-caps" names into protocol bits; throws on unknown names.
inline Id parseCapabilities(std::string_view list) {
    Id caps{};
    for (const auto &name : splitList(list)) {
        auto bit = capabilityBit(name);
        if (!bit) throw std::runtime_error("unknown capability '" + name + "' (known: " + describe(~Id{}) + ")");
        caps |= bit;
    }
    return caps;
}

/// True if `profile`'s family is in `allowed` (or `allowed` is empty). A client that names
/// no host is "unspecified", which only an explicit "unspecified" entry admits.
inline bool hostAllowed(std::string_view profile, const std::vector<std::string> &allowed) {
    if (allowed.empty()) return true;
    const auto fam = profile.empty() ? std::string_view("unspecified") : family(profile);
    for (const auto &a : allowed)
        if (a == fam || a == profile) return true;
    return false;
}

/// Human-readable explanation of a tag-8 reject detail, for launcher and CLI output.
inline std::string explain(std::string_view detail) {
    std::string out;
    auto field = [&](std::string_view key) -> std::string_view {
        auto at = detail.find(std::string(key) + "=");
        if (at == std::string_view::npos || (at && detail[at - 1] != ';')) return {};
        auto v = detail.substr(at + key.size() + 1);
        return v.substr(0, v.find(';'));
    };
    if (auto missing = field("missing"); !missing.empty())
        out = "this server requires capabilities your client or game host does not provide: " + std::string(missing);
    if (auto host = field("host"); !host.empty())
        out += (out.empty() ? "" : "; ") + std::string("this server does not admit the '") + std::string(host) +
               "' compatibility host (allowed: " + std::string(field("allowed")) + ")";
    return out.empty() ? std::string(detail) : out;
}

} // namespace sixm::compat
