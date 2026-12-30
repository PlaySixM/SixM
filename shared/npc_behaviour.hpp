#pragma once
// Shared NPC behaviour (0.2.43 police, military zones and sites): what a server NPC does and which state it is in, decided by the server and the same on every screen.
//   behaviour: what the owner's game tasks the NPC with (wander, chase the wanted player, stand, a scenario, guard,
//              wander inside a radius). Replicas follow the owner's poses.
//   state:     an override every game applies (hands up, cower, flee, dead), set by the server (resources through the
//              npcs.* Lua API: a bank robbery puts the tellers' hands up for everyone).
// Wire: TLV tag 18 on enter / pose / own (protocol/codec.hpp NpcBehaviour). Game channel: WorldEntityV1 intent, state,
// arg and link (shared/world_entities_channel.hpp). Pure: no game or Windows headers.
#include <charconv>
#include <cstdio>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace sixm::npcb {

enum Behaviour : std::uint8_t {
    none = 0,       ///< the owner's default (pedestrians: wander)
    wander = 1,     ///< TASK_WANDER_STANDARD (the shared pedestrians' intentWander)
    driveWander = 2,///< traffic's cars (protocol/codec.hpp intentDriveWander, tag 14 with cruise and style): not an NPC's
    chase = 3,      ///< police: chase and fight the target (the owner's own player: police are owned by the wanted player)
    stand = 4,      ///< stays where placed, facing its heading
    scenario = 5,   ///< plays a scenario (arg: the scenario hash) where placed
    guard = 6,      ///< guards its position (TASK_GUARD_CURRENT_POSITION)
    wanderArea = 7, ///< wanders within arg metres of where it was placed
    behaviourCount
};

enum State : std::uint8_t {
    normal = 0,
    handsUp = 1,
    cower = 2,
    flee = 3,
    dead = 4,
    /// Shared NPC combat (feature/shared-world-v1, server/npc_combat.hpp): body states the owner's engine reports. Older
    /// game modules treat them as a held pose (npc_roles.hpp follows() is false for them).
    down = 5,     ///< wounded on the ground, alive
    ragdoll = 6,  ///< knocked over for a moment
    stateCount
};

inline constexpr const char *behaviourNames[] = {"none", "wander", "drive", "chase", "stand", "scenario", "guard", "wander"};
inline constexpr const char *stateNames[] = {"normal", "hands_up", "cower", "flee", "dead", "down", "ragdoll"};

inline const char *stateName(std::uint8_t s) { return s < stateCount ? stateNames[s] : "normal"; }

inline std::optional<State> parseState(std::string_view s) {
    for (std::uint8_t i = 0; i < stateCount; ++i)
        if (s == stateNames[i]) return State(i);
    return std::nullopt;
}

struct Parsed {
    Behaviour behaviour{none};
    std::uint32_t arg{};
};

/// "stand" | "guard" | "wander" | "chase" | "scenario:<hash>" (0x1234ABCD or decimal) | "wander:<radius m 1..500>".
inline std::optional<Parsed> parseBehaviour(std::string_view s) {
    const auto number = [](std::string_view t, std::uint32_t &out) {
        int base = 10;
        if (t.starts_with("0x") || t.starts_with("0X")) t.remove_prefix(2), base = 16;
        if (t.empty()) return false;
        const auto r = std::from_chars(t.data(), t.data() + t.size(), out, base);
        return r.ec == std::errc{} && r.ptr == t.data() + t.size();
    };
    if (s == "stand") return Parsed{stand, 0};
    if (s == "guard") return Parsed{guard, 0};
    if (s == "wander") return Parsed{wander, 0};
    if (s == "chase") return Parsed{chase, 0};
    if (s.starts_with("scenario:")) {
        std::uint32_t h{};
        if (!number(s.substr(9), h) || !h) return std::nullopt;
        return Parsed{scenario, h};
    }
    if (s.starts_with("wander:")) {
        std::uint32_t r{};
        if (!number(s.substr(7), r) || r < 1 || r > 500) return std::nullopt;
        return Parsed{wanderArea, r};
    }
    return std::nullopt;
}

inline std::string behaviourText(std::uint8_t b, std::uint32_t arg) {
    if (b == scenario) {
        char buf[24];
        std::snprintf(buf, sizeof buf, "scenario:0x%08X", unsigned(arg));
        return buf;
    }
    if (b == wanderArea) return "wander:" + std::to_string(arg);
    return b < behaviourCount ? behaviourNames[b] : "none";
}

}  // namespace sixm::npcb
