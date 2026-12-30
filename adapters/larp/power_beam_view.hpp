#pragma once
// Heat vision, how it looks: where the eyes are, and which part of the beam the player's own body stands before.
// Metres and radians, the game's frame. No native here: tests/power_tests.cpp.
#include "../../shared/player_tag.hpp"
#include "../../shared/power_beam.hpp"
#include "native_pose.hpp"
#include <algorithm>
#include <cmath>
#include <optional>

namespace sixm::larp {

struct BodyAxes { Vec3f at{}, forward{0, 1, 0}, up{0, 0, 1}; };
/// From an entity's place and its rotation as the game gives it (order 2: turned, then pitched, then rolled).
inline BodyAxes axesOf(Vec3f at, float pitch, float roll, float yaw) {
    const float sp = std::sin(pitch), cp = std::cos(pitch), sr = std::sin(roll), cr = std::cos(roll), sy = std::sin(yaw), cy = std::cos(yaw);
    return {at, {-sy * cp, cy * cp, sp}, {cy * sr + sy * sp * cr, sy * sr - cy * sp * cr, cp * cr}};
}
/// The head bone counts only when it is away from the body's own place (a bone the game does not find reads as that place:
/// the beam came out of the lower back, 2026-12-24). Else the body's axes say it, standing or lying in the air.
inline Vec3f eyesOf(const BodyAxes &b, const std::optional<Vec3f> &head) {
    if (head && usableHead(b.at.x, b.at.y, b.at.z, head->x, head->y, head->z))
        return {head->x + b.up.x * .06f + b.forward.x * .1f, head->y + b.up.y * .06f + b.forward.y * .1f, head->z + b.up.z * .06f + b.forward.z * .1f};
    return {b.at.x + b.up.x * power::eyesM + b.forward.x * .12f, b.at.y + b.up.y * power::eyesM + b.forward.y * .12f, b.at.z + b.up.z * power::eyesM + b.forward.z * .12f};
}
/// Whether the body stands between the camera and that point. The overlay draws over everything, so what it would draw on the
/// player's back has to be left out. A camera inside the body (first person) sees everything.
inline bool bodyHides(const BodyAxes &b, Vec3f cam, Vec3f point) {
    constexpr float shoulders = .2f, head = .11f, neck = 1.42f, feet = .95f, crown = .8f, behind = .06f;
    const auto dot = [](Vec3f l, Vec3f r) { return l.x * r.x + l.y * r.y + l.z * r.z; };
    const auto from = [](Vec3f l, Vec3f r) { return Vec3f{l.x - r.x, l.y - r.y, l.z - r.z}; };
    const Vec3f foot{b.at.x - b.up.x * feet, b.at.y - b.up.y * feet, b.at.z - b.up.z * feet};
    const Vec3f ray = from(point, cam), w = from(cam, foot);
    const float len = std::sqrt(dot(ray, ray)), tall = feet + crown;
    if (len < .01f) return false;
    const Vec3f d{ray.x / len, ray.y / len, ray.z / len};
    const float own = std::clamp(dot(w, b.up), 0.f, tall);
    const Vec3f beside = from(w, {b.up.x * own, b.up.y * own, b.up.z * own});
    if (dot(beside, beside) < .4f * .4f) return false;
    // The nearest points of the two lines, then of the body's own length.
    const float k = dot(d, b.up), across = 1.f - k * k;
    float along = across > 1e-4f ? (dot(w, b.up) - k * dot(w, d)) / across : 0.f;
    along = std::clamp(along, 0.f, tall);
    const Vec3f on{foot.x + b.up.x * along, foot.y + b.up.y * along, foot.z + b.up.z * along};
    const float s = std::clamp(dot(from(on, cam), d), 0.f, len);
    const Vec3f gap = from(on, {cam.x + d.x * s, cam.y + d.y * s, cam.z + d.z * s});
    const float thick = along > neck ? head : shoulders;  // else the beam starts beside the face, not at it
    return dot(gap, gap) < thick * thick && len - s > behind;
}

/// How a beam `lengthPx` long on the screen is laid out of soft round spots: a thin bright core over a wide red glow. A spot
/// is wider than the step to the next, so it reads as one line however long it is, and the number of spots is bounded.
struct BeamStroke {
    static constexpr int maxCore = 300, maxGlow = 110;
    float coreStep{}, coreWide{}, glowStep{}, glowWide{};
    static BeamStroke of(float lengthPx, float thickPx) {
        BeamStroke s;
        const float t = std::max(thickPx, 1.f), l = std::max(lengthPx, 0.f);
        s.coreStep = std::max(t * .6f, l / float(maxCore));
        s.coreWide = std::max(t * 1.7f, s.coreStep * 1.9f);
        s.glowStep = std::max(t * 1.6f, l / float(maxGlow));
        s.glowWide = std::max(t * 6.f, s.glowStep * 1.9f);
        return s;
    }
};

}  // namespace sixm::larp
