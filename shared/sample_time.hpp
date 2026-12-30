#pragma once
// Player sync timing: a local sample says where the player WAS when the game read it. The client reads the game's
// mailbox on its own loop (0 to ~50 ms later: one game frame plus one client pass), then the record waits for the
// server's tick. None of that age was carried: the server drew the sample as if it had just been taken, so every pose
// was older than its tick said by an amount that changed from sample to sample, and viewers saw a steady walk speed up
// and slow down (the same jitter in time is metres at a run). The age the client knows is taken out here, where the
// sample is sent: the pose is carried on at its own velocity to the moment it goes out. The server does the same for
// the wait until its tick (World::step). Pure: tests/sync_chain.cpp.
#include "shared/types.hpp"

#include <algorithm>
#include <cstdint>

namespace sixm::synctime {

/// Never further than this: a reading older than that is a stall, not an age to make up.
inline constexpr std::uint64_t maxProjectUs = 100000;

/// A speed worked out from two readings is no speed when the game moved the player between them (a warp of a few metres
/// reads as 150 m/s): carried on by that, the server took it for a jump and held the player in place for 3 s. Nobody on
/// foot is faster than this; the game's own velocity (falling) is always believed.
inline constexpr float maxWorkedOutMps = 20.f;
inline bool believable(Velocity v, bool workedOut) {
    return !workedOut || v.x * v.x + v.y * v.y + v.z * v.z <= maxWorkedOutMps * maxWorkedOutMps;
}

/// `pose` read `ageUs` ago while moving at `velocity` (per second, in the pose's frame): where that puts it now.
inline Pose projectSample(Pose pose, Velocity velocity, std::uint64_t ageUs) {
    const float s = float(std::min(ageUs, maxProjectUs)) / 1e6f;
    pose.x += velocity.x * s;
    pose.y += velocity.y * s;
    pose.z += velocity.z * s;
    return pose;
}

}  // namespace sixm::synctime
