#pragma once
// The tick the client draws remote players at (0.2.41: other players moved in stops and starts).
//
// Before, the render tick was re-anchored on every snapshot: newest tick + (time since it arrived - delay). Each late
// snapshot pulled that estimate back (held: the player froze) and each early one pushed it forward (a jump), and with
// a 100 ms delay against 10 snapshots a second there was no margin at all, so every bit of network jitter showed.
//
// Now:
//   * the server's tick clock is estimated from all arrivals (offset = arrival ms - tick ms): an early arrival lowers it
//     quickly, a late one raises it only slowly, so jitter does not move it;
//   * the delay adapts: one snapshot interval plus twice the measured jitter plus a small margin, never under the
//     configured floor and never over maxDelayMs;
//   * draw at real speed, slewing at most 15% either way in steady play. During an
//     outage stop after the last useful prediction and rejoin at the next buffered tick.
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace sixm {
struct RenderClock {
    static constexpr double maxDelayMs = 350;
    static constexpr double marginMs = 20;
    /// The slowest a moving player or car within 400 m is sent: every second tick (Scheduler::intervalTicks, the 10 Hz
    /// snapshots). Beyond 400 m it is every fourth: those are carried on between samples (smoothReckonS).
    static constexpr double maxIntervalTicks = 2;
    // The longest predictor (vehicles) stops after 500 ms. Keep one more
    // tick so a held car can drop its stale velocity even at 20 Hz.
    static constexpr double predictionLimitMs = 550;
    double offsetMs{};       ///< local ms minus the server tick's ms, as early arrivals show it
    double jitterMs{};       ///< mean lateness of arrivals over offsetMs
    double intervalTicks{};  ///< mean tick distance between snapshots
    double tick{};           ///< the tick drawn now
    std::uint64_t lastNow{}, lastTick{};
    bool started{}, running{}, waiting{};
    unsigned snaps{};

    void observe(std::uint64_t serverTick, std::uint64_t now, unsigned hz) {
        if (!hz) return;
        const double sample = double(now) - double(serverTick) * 1000.0 / hz;
        if (!started) {
            offsetMs = sample;
            started = true;
        } else if (serverTick > lastTick) {
            const double late = sample - offsetMs;
            // A stalled server can resume several seconds behind its old
            // offset. At 1% drift per sample that starved playback for many
            // seconds. Discard the unplayable portion of a delay step.
            offsetMs = std::max(sample - 100., offsetMs + late * (late < 0 ? .5 : .01));
            jitterMs += (std::min(std::abs(late), 100.) - jitterMs) * .1;
            // A gap longer than the slowest rate a moving thing is sent at is silence, not a rate: with nothing else in
            // view, a player standing still is sent once a second, the delay grew to its 350 ms limit, and the moment
            // they set off they were drawn a quarter second late and then hurried along (0.66 m off at a run).
            const double gap = std::min(double(serverTick - lastTick), maxIntervalTicks);
            intervalTicks = intervalTicks ? intervalTicks + (gap - intervalTicks) * .1 : gap;
        }
        lastTick = std::max(lastTick, serverTick);
    }
    /// The local time a pose of `serverTick` is for: when it gets here on the quickest trip seen, not when this one
    /// happened to arrive. The server's people and cars are led from this time (client/npc_entities.hpp): stamped with
    /// their arrival, every late packet drew them that much further back and the next one pulled them forward again.
    /// Never after `now`, never more than stampBackMs before it (a stall: its poses are old, not to be led for all of
    /// it). Before the clock has started: `now`.
    static constexpr double stampBackMs = 150;
    std::uint64_t poseTime(std::uint64_t serverTick, std::uint64_t now, unsigned hz) const {
        if (!started || !hz) return now;
        const double at = offsetMs + double(serverTick) * 1000.0 / hz;
        return std::uint64_t(std::clamp(at, double(now) - std::min(double(now), stampBackMs), double(now)));
    }
    double delayMs(unsigned floorMs, unsigned hz) const {
        const double interval = hz ? (intervalTicks ? intervalTicks : 2.0) * 1000.0 / hz : 100.0;
        return std::clamp(interval + 2 * jitterMs + marginMs, double(floorMs), std::max(maxDelayMs, double(floorMs)));
    }
    double target(std::uint64_t now, unsigned floorMs, unsigned hz) const {
        return (double(now) - offsetMs - delayMs(floorMs, hz)) * hz / 1000.0;
    }
    /// The tick to draw at `now`. Never goes back.
    double advance(std::uint64_t now, unsigned floorMs, unsigned hz) {
        if (!started || !hz) return tick;
        const double newest = double(lastTick) + predictionLimitMs * hz / 1000.;
        const double raw = target(now, floorMs, hz);
        const double want = std::min(newest, raw);
        if (!running || waiting || raw - tick > hz) {
            if (running && raw - tick > hz && want > tick) ++snaps;
            tick = running ? std::max(tick, want) : want;
            running = true;
        } else {
            const double dt = double(now - std::min(now, lastNow)) * hz / 1000.0;
            // The target is for this frame. Comparing it to last frame's
            // tick instead ran one pump interval ahead on slow clients.
            const double rate = std::clamp(1 + (want - (tick + dt)) / (.5 * hz), .85, 1.15);
            tick = std::min(newest, tick + dt * rate);
        }
        waiting = tick >= newest || (waiting && want < tick);
        lastNow = now;
        return tick;
    }
};
}  // namespace sixm
