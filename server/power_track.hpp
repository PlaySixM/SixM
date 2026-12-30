#pragma once
// One player's shown power state on the server, on its marker (World::markers): checked, aged and forwarded as
// server/player_states.hpp does with postures. Who may show what is server/powers.hpp's. Pure rules, every platform
// (tests/power_tests.cpp).
#include "shared/power_beam.hpp"
#include "shared/power_state.hpp"
#include <cstdint>
#include <optional>

namespace sixm::powers {
inline constexpr std::uint64_t changeWindowMs = 1000, refreshMs = 1000, staleMs = 10000;
inline constexpr unsigned maxChangesPerSecond = 10;

struct Track {
    PowerState shown{};
    bool seen{};
    std::uint64_t receivedMs{}, changedMs{};
    std::uint64_t windowMs{};
    unsigned windowChanges{};
    std::uint64_t refused{}, limited{};
    std::optional<PowerAim> aim{};  ///< of heat vision, the last one its player sent
    std::uint64_t aimedMs{};
    bool lit{};                     ///< BeamBook has something of this player to step
};
enum class Verdict { accepted, refreshed, refused, limited };

/// One state from the player's client. `allowed`: the PowerState::Active bits the player may show now; `look`: the trail.
inline Verdict accept(Track &t, PowerState in, std::uint8_t allowed, std::uint8_t look, std::uint64_t nowMs) {
    const std::uint8_t claimed = in.active;
    in.active &= allowed;
    in.look = in.active ? look : 0;
    const bool cut = in.active != claimed;
    if (cut) ++t.refused;
    // The first plain reading says nothing new, and so does a refused claim while nothing is shown.
    if (in.plain() && (!t.seen || t.shown.plain())) return cut ? Verdict::refused : Verdict::refreshed;
    const bool changed = !t.seen || !(in == t.shown);
    if (changed) {
        if (nowMs - t.windowMs >= 1000 || nowMs < t.windowMs) t.windowMs = nowMs, t.windowChanges = 0;
        // Ending is always taken: a limit may never leave somebody flying on other screens.
        if (++t.windowChanges > maxChangesPerSecond && !in.plain()) {
            ++t.limited;
            return Verdict::limited;
        }
        t.changedMs = nowMs;
    }
    t.shown = in;
    t.seen = true;
    t.receivedMs = nowMs;
    return cut ? Verdict::refused : changed ? Verdict::accepted : Verdict::refreshed;
}
/// Ends at once what the player may no longer show (death, a car, a revoked power). True when something ended.
inline bool enforce(Track &t, std::uint8_t allowed, std::uint64_t nowMs) {
    const std::uint8_t left = t.shown.active & allowed;
    if (left == t.shown.active) return false;
    t.shown.active = left;
    if (!left) t.shown.look = 0;
    ++t.shown.serial;
    t.shown.elapsedMs = 0;
    t.receivedMs = t.changedMs = nowMs;
    return true;
}
inline PowerState forward(const Track &t, std::uint64_t nowMs) {
    PowerState s = t.shown;
    const std::uint64_t held = nowMs >= t.receivedMs ? nowMs - t.receivedMs : 0;
    if (held > staleMs) {
        PowerState plain{};
        plain.serial = s.serial;
        return plain;
    }
    s.elapsedMs = power::aged(s.elapsedMs, held);
    return s;
}
struct Sent {
    PowerState state{};
    std::uint64_t ms{};  ///< 0: never
};
/// Whether a record to one viewer carries the state now (the rules of pstates::due).
inline bool due(const Track &t, bool enter, const Sent &sent, std::uint64_t nowMs) {
    if (!t.seen) return false;
    const PowerState s = forward(t, nowMs);
    const bool recent = nowMs >= t.changedMs && nowMs - t.changedMs <= changeWindowMs;
    if (enter) return !s.plain();
    if (!sent.ms) return !s.plain() || recent;
    if (!(s == sent.state) || recent) return true;
    return !s.plain() && nowMs - sent.ms >= refreshMs;
}
}  // namespace sixm::powers
