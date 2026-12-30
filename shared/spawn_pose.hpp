#pragma once
#include "types.hpp"
#include <algorithm>
#include <charconv>
namespace sixm {
// A heading is clockwise degrees in the server frame. Preserve wraparound at north.
inline bool matchesSpawn(Pose observed, Pose expected) {
    return std::hypot(observed.x-expected.x, observed.y-expected.y, observed.z-expected.z) <= 0.25f &&
        std::abs(std::remainder(observed.heading-expected.heading,360.f)) <= 2.f;
}
// C016: re-admission after the game stopped reporting mid-session (pause menu, loading screen, fade,
// death). The shared frame is unchanged within one game session, so the reported position is accepted
// within the on-foot movement budget since the server suspended the character. A long pause must
// not grant kilometres of unobserved movement; larger displacements require an authorised spawn.
inline bool withinResume(Pose observed, Pose last, unsigned long long elapsedMs) {
    const double allowed = std::min(30.0, 10.0 * (static_cast<double>(elapsedMs) / 1000.0));
    const double d = std::hypot(observed.x - last.x, observed.y - last.y, observed.z - last.z);
    return std::isfinite(d) && d <= allowed;
}
// SixM Online far placement (home or respawn point): after the game streamed the area in and placed the
// character, it may settle onto the ground, so height is allowed 1.5 m and position 0.5 m, heading 5 degrees.
inline bool matchesFarSpawn(Pose observed, Pose expected) {
    return std::hypot(observed.x-expected.x, observed.y-expected.y) <= 0.5f && std::abs(observed.z-expected.z) <= 1.5f &&
        std::abs(std::remainder(observed.heading-expected.heading,360.f)) <= 5.f;
}
// The server chooses the placement contract. Whether the client had to stream the area
// is a local execution detail and must not change the acknowledgement criteria.
inline bool matchesOfferedSpawn(Pose observed, Pose expected, bool homePlacement) {
    return homePlacement ? matchesFarSpawn(observed, expected) : matchesSpawn(observed, expected);
}
// SixM Online: current-location admission. A server that enables it ([--admission-radius]) lets a
// character enter the shared world where it stands, within `radius` metres (horizontal) and 300 m of
// height of the server spawn, instead of walking to the spawn point. The area is the part of the
// world where the server's shared frame is trusted; outside it the spawn-point rule still applies.
inline bool withinAdmission(Pose observed, Pose spawn, float radius) {
    const double h = std::hypot(observed.x - spawn.x, observed.y - spawn.y);
    return radius > 0 && std::isfinite(h) && std::isfinite(observed.z) && h <= radius && std::abs(observed.z - spawn.z) <= 300;
}
// Use ordinary bounded movement intent to settle small integration errors after a stop.
inline void convergeStationary(Motion &m, Pose observed, Pose authority) {
    if (std::hypot(m.dx,m.dy,m.dz)>0.005f) return;
    const float x=observed.x-authority.x,y=observed.y-authority.y,z=observed.z-authority.z;
    const float error=std::hypot(x,y,z);
    if (!std::isfinite(error) || error<=0.04f) {m.dx=m.dy=m.dz=0;return;}
    const float gain=std::min(0.2f,0.15f/error); // At 10 m/s full input, correct at most 1.5 m/s.
    m.dx=x*gain; m.dy=y*gain; m.dz=z*gain;
}
inline bool parseSpawnNumber(std::string_view text, float &out, float limit = 1e6f) {
    const auto end=text.data()+text.size();
    auto parsed=std::from_chars(text.data(),end,out);
    return parsed.ec==std::errc{} && parsed.ptr==end && std::isfinite(out) && std::abs(out)<=limit;
}
}
