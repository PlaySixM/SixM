#pragma once
// How many ownedSamples records (the people and cars a game runs, as it reports them) one session may send a second.
//
// The limit was 20, in a one-second window that opens on a record's arrival. A game that runs people and moving cars
// reports each ten times a second: exactly 20. A window therefore held 21 or 22 of them about every second (the 11th of
// a stream lands inside whenever it arrives a little early), and the last one or two were dropped without a counter: one
// record in twenty, one every second, at any frame rate. Each is a 200 ms gap for every car, or every person, that game
// runs, on every other screen.
//
// Now: twice the real cadence, so a burst after a half-second network stall is taken as well; a flood is still cut and
// counted (PopulationWorld::sampleRecordsDropped, the server's population_stats line). Never a reason to act against
// the player: a slow or stalling connection bunches its records.
// Hostile bound per session: sampleRecordsPerSecond records of at most maxOwnedSamples (32) samples.
#include <cstdint>

namespace sixm::world {

inline constexpr unsigned sampleRecordsPerSecond = 40;

/// One more record at `nowMs`: whether it is taken. `windowStart` / `inWindow`: the session's window.
inline bool admitSampleRecord(std::uint64_t &windowStart, unsigned &inWindow, std::uint64_t nowMs,
                              unsigned limit = sampleRecordsPerSecond) {
    if (nowMs - windowStart >= 1000) windowStart = nowMs, inWindow = 0;
    return ++inWindow <= limit;
}

/// Claims (a player takes or hits a server car) and paint reports (the paint a game read from a car it runs), a second.
/// They shared one counter with two thresholds: four paint reports in the second before a player took a car's wheel made
/// that claim the fifth record, over the claims' 4, and it was dropped without a word. One window each now, the same
/// limits; drops are counted (PopulationWorld::claimRecordsDropped / paintRecordsDropped).
inline constexpr unsigned claimRecordsPerSecond = 4, paintRecordsPerSecond = 8;
struct ClaimWindows {
    std::uint64_t claimStart{}, paintStart{};
    unsigned claims{}, paints{};
    bool admitClaim(std::uint64_t nowMs) { return admitSampleRecord(claimStart, claims, nowMs, claimRecordsPerSecond); }
    bool admitPaint(std::uint64_t nowMs) { return admitSampleRecord(paintStart, paints, nowMs, paintRecordsPerSecond); }
};

}  // namespace sixm::world
