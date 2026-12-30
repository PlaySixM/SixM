#pragma once
// 0.2.41.3: a player's avatar relocation (relocationCapability).
//
// The server moves a player's position only by bounded movement: unit intents integrated at 10 m/s (World::step), and
// convergeStationary's 1.5 m/s while the player stands still. A game that moves its player at once (Teleport to Player,
// the F8 menu's waypoint and named places, an apartment door, a fall or a fling faster than 10 m/s) left the server's
// position behind, for minutes after a long jump: everyone else kept seeing the player where they had been, and the
// player's own interest (who they see, 50 m around the server's position) stayed there too, so nobody at the
// destination showed up.
//
// Now a client whose game is far from the server's position asks for its avatar to be taken where it is:
// "relocate <frame> <epoch> <x> <y> <z> <heading>", the server frame, as the game observed it. The server takes it in
// the open world as it takes a car's relocation (C013): not while dead or in a server vehicle (the car's own
// relocation carries its riders), not for a short gap (bounded movement covers it), at most once per cooldownMs.
// Viewers get the next poses flagged as a teleport, so their replica is placed there instead of walking across.
// Pure functions: tested headless (core-tests "avatar-relocation").
#include "shared/heading.hpp"
#include "shared/spawn_pose.hpp"

#include <cmath>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::relocation {

inline constexpr float divergedM = 30.f;          ///< client: asks once its game is this far from the server's position
inline constexpr unsigned long long holdMs = 250; ///< client: ... for this long (two observations: not one stale reading)
inline constexpr unsigned long long retryMs = 1500; ///< client: asks again while still apart (a refusal, a lost reply)
inline constexpr float minJumpM = 20.f;           ///< server: a shorter gap is left to bounded movement
inline constexpr unsigned long long cooldownMs = 3000; ///< server: at most one relocation per player in this time

struct Request {
    unsigned long long frame{}, epoch{};
    Pose to{};
};

inline std::string command(unsigned long long frame, unsigned long long epoch, Pose to) {
    return "relocate " + std::to_string(frame) + " " + std::to_string(epoch) + " " + std::to_string(to.x) + " " +
           std::to_string(to.y) + " " + std::to_string(to.z) + " " + std::to_string(to.heading);
}

inline bool isCommand(std::string_view text) { return text.starts_with("relocate ") || text == "relocate"; }

/// The request in a "relocate ..." command; nothing when it is malformed (numbers out of range included).
inline std::optional<Request> parse(std::string_view text) {
    std::vector<std::string> w;
    std::istringstream in{std::string(text)};
    for (std::string s; in >> s;) {
        if (w.size() >= 8 || s.size() > 32) return std::nullopt;
        w.push_back(s);
    }
    if (w.size() != 7 || w[0] != "relocate") return std::nullopt;
    Request r;
    auto id = [](const std::string &s, unsigned long long &out) {
        if (s.empty() || s.size() > 20 || s.find_first_not_of("0123456789") != std::string::npos) return false;
        try { out = std::stoull(s); } catch (...) { return false; }
        return true;
    };
    if (!id(w[1], r.frame) || !id(w[2], r.epoch) || !parseSpawnNumber(w[3], r.to.x) || !parseSpawnNumber(w[4], r.to.y) ||
        !parseSpawnNumber(w[5], r.to.z) || !parseSpawnNumber(w[6], r.to.heading, 720.f))
        return std::nullopt;
    r.to.heading = normalHeading(r.to.heading);  // 0.2.43: a game heading of 0-360 is the same direction, never a refusal
    return r;
}

enum class Verdict { accepted, invalid, frame, notInWorld, dead, seated, shortGap, tooSoon };

inline const char *reason(Verdict v) {
    switch (v) {
    case Verdict::accepted: return "relocated";
    case Verdict::invalid: return "invalid: relocate <frame> <epoch> <x> <y> <z> <heading>";
    case Verdict::frame: return "frame: not this server's shared frame";
    case Verdict::notInWorld: return "loading: not in the world";
    case Verdict::dead: return "dead: the respawn places the player";
    case Verdict::seated: return "seated: the vehicle's relocation carries its riders";
    case Verdict::shortGap: return "near: ordinary movement covers it";
    case Verdict::tooSoon: return "too-fast: one relocation per 3 s";
    }
    return "refused";
}

/// What the server has to know about the player asking.
struct Subject {
    bool inWorld{}, dead{}, seated{};
    Pose at{};                           ///< the server's position of the player now
    unsigned long long lastAcceptedMs{}; ///< 0: none yet
};

inline Verdict judge(const std::optional<Request> &r, unsigned long long frame, unsigned long long epoch, const Subject &s,
                     unsigned long long nowMs) {
    if (!r) return Verdict::invalid;
    if (!frame || r->frame != frame || r->epoch != epoch) return Verdict::frame;
    if (!s.inWorld) return Verdict::notInWorld;
    if (s.dead) return Verdict::dead;
    if (s.seated) return Verdict::seated;
    const double gap = std::hypot(double(r->to.x) - s.at.x, double(r->to.y) - s.at.y, double(r->to.z) - s.at.z);
    if (!std::isfinite(gap) || gap < minJumpM) return Verdict::shortGap;
    if (s.lastAcceptedMs && nowMs >= s.lastAcceptedMs && nowMs - s.lastAcceptedMs < cooldownMs) return Verdict::tooSoon;
    return Verdict::accepted;
}

/// Client: whether to ask now. Fed with every fresh observation while the server's position (the player's own pose
/// record) is fresh too; idle() when either is not.
struct Watch {
    unsigned long long since{}, askedAt{};
    bool due(Pose observed, Pose server, unsigned long long nowMs) {
        const double gap = std::hypot(double(observed.x) - server.x, double(observed.y) - server.y, double(observed.z) - server.z);
        if (!(gap >= divergedM)) {  // NaN included
            since = 0;
            return false;
        }
        if (!since) since = nowMs ? nowMs : 1;
        if (nowMs < since + holdMs) return false;
        if (askedAt && nowMs < askedAt + retryMs) return false;
        askedAt = nowMs;
        return true;
    }
    void idle() { since = 0; }
};

}  // namespace sixm::relocation
