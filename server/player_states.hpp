#pragma once
// Player states on the server (0.2.44, shared/player_state.hpp): a player's own state arrives on its movement intents
// (tag 19), is checked here and kept on its marker, and goes out with that player's enter and pose records to viewers
// that negotiated playerStateCapability. Pure rules, every platform (tests/player_states.cpp).
//
//   * Checked: the decoder already refused unknown postures, flags and link roles and an offset past 3 m. Here: never a
//     link to the player itself; a new link (another partner, or a link where there was none) only to a player in the
//     same instance within linkStartM of this one; at most maxChangesPerSecond changes (the same state again only
//     refreshes it). A refused state leaves the last one in place.
//   * Forwarded: with every enter while it is not the plain state (late joiners see the dead body, the scenario, the
//     carry); with every pose for changeWindowMs after a change (a pose the network replaces before it goes out loses
//     nothing); and once every refreshMs while not plain. Its age is the sender's plus the server's.
//   * Stale: a state not refreshed for staleMs is forwarded as the plain state, except dead and downed (a player whose
//     game stops reporting during a respawn fade stays down for everyone until it comes back).
#include "shared/player_state.hpp"
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>

namespace sixm::pstates {

struct Config {
    bool enabled = true;               ///< playerStateCapability is granted (--player-states 0 turns it off)
    float linkStartM = 8.f;            ///< a new link needs the partner this close (server positions)
    unsigned maxChangesPerSecond = 20;
};
inline constexpr std::uint64_t changeWindowMs = 1000, refreshMs = 1000, staleMs = 10000;

/// A player's state as the server keeps it (on its marker).
struct Track {
    PlayerState shown{};
    bool seen{};
    std::uint64_t receivedMs{}, changedMs{};
    std::uint64_t windowMs{};
    unsigned windowChanges{};
    std::uint64_t accepted{}, refused{}, limited{};
    bool heldByServer{};
};
// One transition per episode. Keep the original animation start through
// client refreshes, then send an explicit release even on a quiet connection.
inline void holdDowned(Track &t, bool down, std::uint64_t now) {
    if (t.heldByServer == down) return;
    t.heldByServer = down;
    const auto serial = static_cast<std::uint16_t>(t.shown.serial + 1);
    t.shown = {};
    if (down) t.shown.posture = PlayerState::downed;
    t.shown.serial = serial;
    t.seen = true;
    t.receivedMs = t.changedMs = now;
}
/// The other player a link names, as the server sees it.
struct Partner {
    float distanceM{};
    bool sameInstance{};
};
enum class Verdict { accepted, refreshed, refused, limited };

/// A posture refresh during a fade must never kill a respawned character. Only
/// a fresh transition after an earlier live reading can report a native death.
inline bool deathEdge(Verdict verdict, bool first, const PlayerState &before, const PlayerState &in) {
    return verdict == Verdict::accepted && !first && before.posture != PlayerState::dead &&
           in.posture == PlayerState::dead && in.elapsedMs <= 2 * refreshMs;
}

/// One state from the player's client. `self`: its own entity; `partner(entity)`: that player's distance and instance,
/// nullopt when it is not a player in the world.
inline Verdict accept(const Config &c, Track &t, const PlayerState &in, std::uint64_t self,
                      const std::function<std::optional<Partner>(std::uint64_t)> &partner, std::uint64_t nowMs) {
    if (!in.valid() || (in.link && in.link == self)) {
        ++t.refused;
        return Verdict::refused;
    }
    if (t.heldByServer) return Verdict::refreshed;
    const bool newLink = in.linkRole && (!t.seen || in.link != t.shown.link || in.linkRole != t.shown.linkRole);
    if (newLink) {
        const auto other = partner ? partner(in.link) : std::nullopt;
        if (!other || !other->sameInstance || !std::isfinite(other->distanceM) || other->distanceM > c.linkStartM) {
            ++t.refused;
            return Verdict::refused;
        }
    }
    const bool changed = !t.seen || !(in == t.shown);
    if (changed) {
        if (nowMs - t.windowMs >= 1000 || nowMs < t.windowMs) t.windowMs = nowMs, t.windowChanges = 0;
        if (++t.windowChanges > c.maxChangesPerSecond) {
            ++t.limited;
            return Verdict::limited;
        }
        t.changedMs = nowMs;
    }
    t.shown = in;
    t.seen = true;
    t.receivedMs = nowMs;
    ++t.accepted;
    return changed ? Verdict::accepted : Verdict::refreshed;
}
/// The state viewers are sent now, its age included (stale ones as the plain state, but dead and downed).
inline PlayerState forward(const Track &t, std::uint64_t nowMs) {
    PlayerState s = t.shown;
    const std::uint64_t held = nowMs >= t.receivedMs ? nowMs - t.receivedMs : 0;
    if (held > staleMs && s.posture != PlayerState::dead && s.posture != PlayerState::downed) {
        PlayerState plain{};
        plain.serial = s.serial;
        return plain;
    }
    s.elapsedMs = pstate::aged(s.elapsedMs, held);
    return s;
}
/// What one viewer was last sent of one player's state.
struct Sent {
    PlayerState state{};
    std::uint64_t ms{};  ///< 0: never
};
/// Whether a record to one viewer carries the state now: on an enter while it is not plain; on a pose when it differs
/// from what this viewer last got (a change, or gone stale), within changeWindowMs of a change, and every refreshMs
/// while not plain.
inline bool due(const Track &t, bool enter, const Sent &sent, std::uint64_t nowMs) {
    if (!t.seen) return false;
    const PlayerState s = forward(t, nowMs);
    // A state that changed moments ago goes out on a pose even when plain and this viewer has no record of the player (a
    // view made again, an enter its client ignored): its replica may still show the state before (0.2.43 two-client
    // test, a respawn's "normal"). A new replica (enter) starts plain anyway.
    const bool recent = nowMs >= t.changedMs && nowMs - t.changedMs <= changeWindowMs;
    if (enter) return !s.plain();
    if (!sent.ms) return !s.plain() || recent;
    if (!(s == sent.state)) return true;
    if (recent) return true;
    return !s.plain() && nowMs - sent.ms >= refreshMs;
}
}  // namespace sixm::pstates
