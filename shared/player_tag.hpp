#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace sixm {
// The first wire format accepts printable ASCII display names up to 32 bytes.
inline constexpr size_t maxTagBytes = 32;
inline bool usablePlayerName(std::string_view name) {
    return !name.empty() && name.size() <= maxTagBytes && name.front() != ' ' && name.back() != ' ' &&
        std::all_of(name.begin(), name.end(), [](unsigned char ch) { return ch >= 32 && ch <= 126; });
}
inline float playerTagOpacity(float x, float y, double metres, unsigned range = 30) {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(metres) || metres < 0 || range == 0 || range > 100) return 0;
    const auto fade = [](double value) { return std::clamp(value, 0.0, 1.0); };
    return static_cast<float>(fade((range - metres) / std::min(8.0, range * 0.3)) * fade((0.42 - std::abs(x - 0.5)) / 0.10) *
                              fade((0.46 - std::abs(y - 0.5)) / 0.08));
}

// ---- where a name tag sits (0.2.41: the tag floated metres off its player and jumped) -------------------
// The tag was drawn 1.15 m above the replica's root, so it stayed up in the air when the player crouched, climbed, lay
// on a car or ragdolled, and it vanished and came back with every flicker of the 20 Hz on-screen/occlusion check. Now
// it is anchored to the head bone read from the game each frame, a little above it, smoothed over a few frames (a
// jump of more than snapM, or a tag shown again after a while, starts at the new point), and an occlusion or
// off-screen reading has to last tagHoldMs before the tag hides.
inline constexpr float tagAboveHeadM = .32f;   ///< the chip's bottom above the head bone
inline constexpr float tagAboveRootM = 1.15f;  ///< without a usable head bone: above the root, as before
inline constexpr std::uint64_t tagHoldMs = 400;
/// A head bone reading that can be trusted: finite, and between 0.25 and 1.3 m from the root (a missing bone reads as
/// the root itself; a wrong one far away).
inline bool usableHead(float rx, float ry, float rz, float hx, float hy, float hz) {
    if (!std::isfinite(hx) || !std::isfinite(hy) || !std::isfinite(hz)) return false;
    const float d = std::hypot(hx - rx, hy - ry, hz - rz);
    return d >= .25f && d <= 1.3f;
}
// The origin is the vehicle's frame, not the occupant's sitting pose.
inline float vehicleTagHeight(float modelTop) {
    return (std::isfinite(modelTop) && modelTop >= .3f && modelTop <= 5.f ? modelTop : 1.55f) + .32f;
}
// Bridge short seat-read gaps using a body-relative offset. Never query a
// previously seen vehicle handle or leave the tag behind as the car moves.
struct RideAnchor {
    float dx{}, dy{}, dz{};
    std::uint64_t verifiedUs{};
    void remember(float x, float y, float z, float cx, float cy, float roof, std::uint64_t now) {
        dx = cx - x; dy = cy - y; dz = roof - z;
        verifiedUs = std::hypot(dx,dy) < 5.f && dz > 0.f && dz < 6.f ? now : 0;
    }
    bool hold(bool seated, std::uint64_t now) const {
        return seated && verifiedUs && now >= verifiedUs && now - verifiedUs <= 120000;
    }
};
// Smooth map/minimap movement between client observations without projecting
// ahead of the server or moving through the city on a teleport.
struct PlayerBlipTween {
    struct Point { float x{}, y{}, z{}; };
    Point from{}, to{};
    std::uint64_t started{}, duration{}, drawn{};
    Point at(std::uint64_t now) const {
        if (!duration || now < started || now - started >= duration) return to;
        const float f = float(now - started) / float(duration);
        return {std::lerp(from.x, to.x, f), std::lerp(from.y, to.y, f), std::lerp(from.z, to.z, f)};
    }
    void retarget(Point current, Point goal, std::uint64_t now) {
        const auto elapsed = started && now > started ? now - started : 40000;
        from = duration ? at(now) : current;
        to = goal;
        duration = std::hypot(to.x-from.x, to.y-from.y, to.z-from.z) > 15.f || elapsed > 1500000 ?
                   1 : std::clamp<std::uint64_t>(elapsed, 16000, 85000);
        started = now;
    }
    bool step(std::uint64_t now, Point &out) {
        if (!duration) return false;
        const bool done = now < started || now - started >= duration;
        // syncBlips and draw can share a clock reading every frame. The
        // previous segment still advanced even at the new segment's start.
        if (!done && drawn && now >= drawn && now-drawn < 12000) return false;
        out = at(now);
        if (done) duration = 0;
        drawn = now;
        return true;
    }
};
struct TagAnchor {
    static constexpr float snapM = 2.f;
    static constexpr float timeConstantMs = 45.f;
    float x{}, y{}, z{};
    std::uint64_t at{};
    bool set{};
    /// The smoothed world point for the tag at `now`, from this frame's anchor point.
    void follow(float tx, float ty, float tz, std::uint64_t now) {
        if (!set || now < at || now - at > 500 || std::hypot(tx - x, ty - y, tz - z) > snapM) {
            x = tx; y = ty; z = tz;
        } else {
            const float k = 1.f - std::exp(-float(now - at) / timeConstantMs);
            x += (tx - x) * k; y += (ty - y) * k; z += (tz - z) * k;
        }
        at = now;
        set = true;
    }
    /// 0.2.44: the tag on a moving body. Only the head's offset from
    /// the body's root is smoothed (bone jitter); the root is taken as it is this frame, so a tag never trails a running,
    /// driving or falling player (the world point smoothed with 45 ms trailed a car at 30 m/s by 1.35 m). The result is
    /// in x, y, z.
    float ox{}, oy{}, oz{};
    std::uint64_t headAt{};
    void followBody(float rx, float ry, float rz, float ax, float ay, float az, std::uint64_t now, bool head = true) {
        const float dx = ax - rx, dy = ay - ry, dz = az - rz;
        const float change = std::hypot(dx - ox, dy - oy, dz - oz);
        if (!set || now < at || now - at > 150 || std::hypot(rx - (x - ox), ry - (y - oy), rz - (z - oz)) > snapM) {
            ox = dx; oy = dy; oz = dz;
            headAt = 0;
        } else if (head || !headAt || now < headAt || now - headAt > 100) {
            // Briefly keep the last offset through a missed bone read. Damp stride
            // oscillation more than posture changes. Keep the current frame's root.
            const float gait = dz > .75f ? std::clamp(1.f - change / .28f, 0.f, 1.f) : 0.f;
            const float tau = timeConstantMs + 50.f * gait;
            const float k = change > snapM ? 1.f : 1.f - std::exp(-float(now - at) / tau);
            ox += (dx - ox) * k; oy += (dy - oy) * k; oz += (dz - oz) * k;
        }
        if (head) headAt = now;
        x = rx + ox; y = ry + oy; z = rz + oz;
        at = now;
        set = true;
    }
};
// Project every frame. Only attenuate tiny changes on each axis so camera shake
// is damped even while the other axis moves quickly. Never draw a cached point.
struct TagProjection {
    float x{}, y{}, rawX{}, rawY{};
    std::uint64_t atUs{};
    void update(float u, float v, std::uint64_t nowUs, float pixelW, float pixelH) {
        if (atUs && nowUs > atUs && nowUs - atUs <= 100000) {
            const float keep = std::exp(-float(nowUs - atUs) / 42000.f);
            const auto axis = [keep](float previous, float raw, float actual, float limit) {
                // Use raw motion for the release rate. Using filtered motion here
                // makes the correction alternate even at a constant running pace.
                const float weight = std::clamp(2.f - std::abs(raw - actual) / limit, 0.f, 1.f);
                return actual + std::clamp(previous - actual, -limit, limit) * keep * weight;
            };
            // At most 3 px horizontally and 4 px vertically at 1080p.
            const float scale = std::clamp(1.f / (1080.f * pixelH), .67f, 2.f);
            x = axis(x, rawX, u, 3.f * scale * pixelW);
            y = axis(y, rawY, v, 4.f * scale * pixelH);
        } else { x = u; y = v; }
        rawX = u; rawY = v; atUs = nowUs;
    }
};
/// Whether a tag shows: confirmed on screen and unoccluded at `lastConfirmed`, no longer than tagHoldMs ago.
inline bool tagShown(std::uint64_t lastConfirmed, std::uint64_t now) {
    return lastConfirmed && now >= lastConfirmed && now - lastConfirmed <= tagHoldMs;
}
}
