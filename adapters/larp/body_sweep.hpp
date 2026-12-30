#pragma once
// Moving a body that the game itself does not stop (a flyer, a jumper, a hoverbike placed every frame): it goes only as far
// as probes find free, slides along what they meet, and is brought back when it is under the map all the same. Pure, in the
// game's frame; the probes are the caller's. Tested in tests/power_tests.cpp, suite walls.
#include "native_pose.hpp"
#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace sixm::larp {

/// What a probe along a line met.
struct ProbeHit {
    float distance{};  ///< from the line's start
    Vec3f normal{};    ///< of the surface; zero: unknown
};
/// What is kept free around the middle of a body: ahead of it, and how far it reaches across its way.
struct BodySize { float lead{}, up{}, down{}, side{}; };

inline Vec3f plus(const Vec3f &a, const Vec3f &b, float k = 1) { return {a.x + b.x * k, a.y + b.y * k, a.z + b.z * k}; }
inline float dot(const Vec3f &a, const Vec3f &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
/// `v` without the part that goes into a surface.
inline Vec3f along(const Vec3f &v, const Vec3f &m) { return plus(v, m, -std::min(dot(v, m), 0.f)); }

/// Where `at` comes to with the step `left`. `probe(from, to)`: what the line meets. `met(normal)`: for each surface it was
/// stopped by, its normal towards the body; nullptr: unknown, and it stops there. The middle never crosses anything a probe
/// can see, whatever the length of the step: every bit of its way is looked along first.
template <class Probe, class Met> Vec3f sweep(Vec3f at, Vec3f left, const BodySize &body, Probe &probe, Met met) {
    for (int pass = 0; pass < 3; ++pass) {
        const float d = std::sqrt(dot(left, left));
        if (!(d >= 1e-5f)) break;
        const Vec3f dir{left.x / d, left.y / d, left.z / d};
        const float reach = d + body.lead, flat = std::hypot(dir.x, dir.y);
        std::optional<ProbeHit> hit = probe(at, plus(at, dir, reach));
        // Head, feet and both sides, across the way. Each starts on this side of whatever is next to the body.
        const Vec3f side = flat > .05f ? Vec3f{dir.y / flat, -dir.x / flat, 0} : Vec3f{1, 0, 0};
        const Vec3f over{side.y * dir.z, -side.x * dir.z, side.x * dir.y - side.y * dir.x};
        const auto high = [&](float v) { return body.side + (v - body.side) * flat; };
        const std::pair<Vec3f, float> parts[]{{over, high(body.up)}, {over, -high(body.down)}, {side, body.side}, {side, -body.side}};
        for (const auto &[way, off] : parts) {
            const std::optional<ProbeHit> beside = probe(at, plus(at, way, off));
            const float room = beside ? std::min(std::abs(off), beside->distance - .1f) : std::abs(off);
            if (room < .1f) continue;
            const Vec3f from = plus(at, way, std::copysign(room, off));
            const std::optional<ProbeHit> h = probe(from, plus(from, dir, reach));
            if (h && (!hit || h->distance < hit->distance)) hit = h;
        }
        if (!hit || !(hit->distance < reach)) return plus(at, left);
        const float go = std::clamp(hit->distance - body.lead, 0.f, d);
        at = plus(at, dir, go);
        const float len = std::sqrt(dot(hit->normal, hit->normal));
        if (!(len >= .5f)) { met(static_cast<const Vec3f *>(nullptr)); break; }
        const float k = (dot(hit->normal, dir) > 0 ? -1.f : 1.f) / len;  // met from behind: it pushes back all the same
        const Vec3f m{hit->normal.x * k, hit->normal.y * k, hit->normal.z * k};
        met(&m);
        left = along({left.x * (1 - go / d), left.y * (1 - go / d), left.z * (1 - go / d)}, m);
    }
    return at;
}

/// The last place that was surely on the map, and whether the body has left the map since.
class SafePlace {
  public:
    static constexpr float outS = .5f;     ///< this long under the map: bring it back
    static constexpr float farM = 300.f;   ///< how far down the ground is looked for
    static constexpr float nearM = 60.f;   ///< a floor further down than this counts for little while something is overhead
    static constexpr float overM = 200.f;  ///< how far up something overhead is looked for
    static constexpr float clearM = .7f;   ///< above its floor, or the place is not kept
    bool known() const { return known_; }
    const Vec3f &at() const { return at_; }
    float floor() const { return floor_; }  ///< under it
    /// One frame. `floor`: the height of the ground below, nullopt: none found. `covered()`: ground overhead, asked only when
    /// it matters. True: under the map for outS.
    template <class Covered> bool lost(float dt, const Vec3f &at, const std::optional<float> &floor, Covered covered) {
        const bool deep = floor && at.z - *floor > nearM && at.z < floor_ + clearM;
        const bool out = known_ && ((!floor && at.z < std::min(floor_, 0.f) - 20.f) || ((!floor || deep) && covered()));
        out_ = out ? out_ + dt : 0.f;
        if (!out && floor && at.z - *floor > clearM) at_ = at, floor_ = *floor, known_ = true;
        return out_ >= outS;
    }

  private:
    Vec3f at_{};
    float floor_{}, out_{};
    bool known_{};
};

}  // namespace sixm::larp
