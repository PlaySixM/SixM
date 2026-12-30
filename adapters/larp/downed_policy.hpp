#pragma once
#include <cstdint>

namespace sixm::larp::injury {
// Local callback -> paired adapter. No native handles or authority cross this channel.
enum Cause : std::uint32_t { none, game, fall, vehicle, npc, drowning, fire };
inline const char *name(Cause c) {
    switch (c) {
    case fall: return "fall";
    case vehicle: return "vehicle";
    case npc: return "npc";
    case drowning: return "drowning";
    case fire: return "fire";
    default: return "game";
    }
}
struct Observation {
    static constexpr auto channelName = L"DownedObservationV1";
    std::uint32_t pid{}, interval{}, revision{};
    Cause cause{};
    std::uint64_t session{}, epoch{}, stamp{};
    float previousHealth{};
    bool valid(std::uint32_t process, std::uint64_t current, std::uint64_t world, std::uint32_t generation,
               std::uint32_t healthRevision, float health, std::uint64_t joined, std::uint64_t respawn,
               std::uint64_t now) const {
        // A prior nonfatal hit can arrive while the vehicle attribution is pending.
        // Accept that reduction only in the same life, never after a heal or revive.
        return pid && pid == process && session && session == current && epoch && epoch == world && interval &&
               interval == generation && revision && revision <= healthRevision && stamp && stamp >= joined && stamp > respawn &&
               health > 0 && health <= previousHealth && previousHealth <= 1.f &&
               now >= stamp && now - stamp <= 3000 && cause >= game && cause <= fire;
    }
    bool ready(std::uint64_t now, bool struckPending, std::uint64_t lastReport) const {
        return now >= stamp && (!struckPending || now - stamp >= 2000) &&
               (lastReport < stamp || (now >= lastReport && now - lastReport >= 1000));
    }
};
struct Context {
    std::uint64_t fell{}, drove{}, burned{}, submerged{};
    Cause cause(std::uint64_t now, bool hitByCar, bool hitByPed) const {
        auto recent = [now](std::uint64_t t) { return t && now >= t && now - t <= 900; };
        if (hitByCar) return vehicle;
        if (recent(burned)) return fire;
        if (recent(submerged)) return drowning;
        if (hitByPed) return npc;
        if (recent(drove)) return vehicle;
        return recent(fell) ? fall : game;
    }
};
inline bool down(bool mode, std::uint32_t revision, float fraction) {
    // -1 means uninitialised during admission.
    return mode && revision && fraction == 0.f;
}
// A server injury remains authoritative until revival. A local injury can only
// hold controls briefly while its report is in flight. Never infer a knockout
// from a ragdoll or a low health bar on its own.
struct Hold {
    std::uint64_t pendingUntil{}, graceUntil{}, lastRecovery{};
    bool armed{}, server{};
    bool pending(std::uint64_t now) const { return now < pendingUntil; }
    bool active(std::uint64_t now) const { return server || pending(now); }
    bool sample(std::uint64_t now, bool confirmed, bool valid, bool fatal, bool dead, std::uint64_t respawn) {
        if (respawn && respawn != lastRecovery) {
            lastRecovery = respawn;
            pendingUntil = 0;
            armed = false;
            graceUntil = respawn + 1200;
        }
        if (confirmed) {
            server = true;
            pendingUntil = 0;
            armed = false;
            return false;
        }
        if (server) {
            server = false;
            graceUntil = now + 1200;
        }
        if (!valid || now < graceUntil || pending(now)) return false;
        if (!fatal && !dead) { armed = true; return false; }
        if (!armed) return false;
        armed = false;
        pendingUntil = now + 3000;
        return true;
    }
};
} // namespace sixm::larp::injury
