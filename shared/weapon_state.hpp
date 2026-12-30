#pragma once
// Weapon sync (0.2.43): what a player holds, where it aims and how
// many shots and reloads it has made, as one small state. "Weapon state is state, shots are counters, hits stay events":
// the shooter publishes this state, the server checks it (server/weapon_rules.hpp) and forwards it with poses, and every
// viewer turns it into game actions on the replica (adapters/larp/remote_weapons.hpp). Damage stays server-authoritative
// through "combat-hit". Shots and reloads wrap at 256: a pose the server replaces before it is sent loses nothing, the
// next one carries the count. Pure data and arithmetic, every platform.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace sixm {

struct WeaponState {
    enum Flag : std::uint8_t {
        drawn = 1,        ///< a weapon is in hand (not holstered)
        aiming = 2,       ///< aiming (free aim or lock-on)
        reloading = 4,    ///< reloading now
        inVehicle = 8,    ///< seated in a vehicle (v1 shows no aim from a vehicle)
        melee = 16,       ///< fighting hand to hand
        aimsAtPlayer = 32 ///< the aim target is a player: aimDistDm is 0 on the wire up; the server resolves it
    };
    static constexpr std::uint8_t knownFlags = 63;
    std::uint32_t weapon{};    ///< the game's weapon hash in hand or last drawn; 0 none
    std::uint8_t flags{};      ///< Flag bits; others must be 0
    std::uint8_t shots{};      ///< shots fired, wrapping
    std::uint8_t reloads{};    ///< reloads started, wrapping
    std::uint16_t aimYaw{};    ///< world yaw, 360/65536 degrees: the pose heading's convention and frame (clockwise from +Y)
    std::int16_t aimPitch{};   ///< 180/65536 degrees, -90 .. +90 (every i16 is in range)
    std::uint16_t aimDistDm{}; ///< aim point distance in server-frame decimetres; 0 unknown (viewers use defaultAimM)
    bool operator==(const WeaponState &) const = default;
    bool has(Flag f) const { return (flags & f) != 0; }
    /// What the protocol accepts: known flag bits only, and "aims at a player" only while aiming and without a distance.
    bool valid() const {
        if (flags & ~knownFlags) return false;
        if (has(aimsAtPlayer) && (!has(aiming) || aimDistDm != 0)) return false;
        return true;
    }
    /// The same state for every purpose but the counters (a change worth sending at once).
    bool sameShape(const WeaponState &o) const {
        return weapon == o.weapon && flags == o.flags && aimYaw == o.aimYaw && aimPitch == o.aimPitch && aimDistDm == o.aimDistDm;
    }
};
inline constexpr std::size_t weaponTlvBytes = 13;  ///< u32 weapon, u8 flags, u8 shots, u8 reloads, u16 yaw, i16 pitch, u16 dist
inline constexpr float defaultAimM = 50.f;         ///< where a viewer aims when the distance is unknown

namespace weapon {
/// Degrees (any value) -> the wire's yaw (360/65536 degrees, wrapped).
inline std::uint16_t yawToWire(float degrees) {
    if (!std::isfinite(degrees)) return 0;
    double d = std::fmod(double(degrees), 360.0);
    if (d < 0) d += 360.0;
    return static_cast<std::uint16_t>(std::lround(d * 65536.0 / 360.0) & 0xFFFF);
}
/// The wire's yaw -> degrees in (-180, 180].
inline float yawFromWire(std::uint16_t v) {
    const double d = double(v) * 360.0 / 65536.0;
    return float(d > 180.0 ? d - 360.0 : d);
}
/// Degrees, clamped to -90 .. +90 -> the wire's pitch (180/65536 degrees).
inline std::int16_t pitchToWire(float degrees) {
    if (!std::isfinite(degrees)) return 0;
    const double d = std::clamp(double(degrees), -90.0, 90.0);
    return static_cast<std::int16_t>(std::clamp<long>(std::lround(d * 65536.0 / 180.0), -32768, 32767));
}
inline float pitchFromWire(std::int16_t v) { return float(double(v) * 180.0 / 65536.0); }
/// Metres -> decimetres (1 .. 65535; 0 stays "unknown" only for a distance that is not positive or not finite).
inline std::uint16_t distToWire(float metres) {
    if (!std::isfinite(metres) || metres <= 0) return 0;
    return static_cast<std::uint16_t>(std::clamp(std::llround(std::min(double(metres) * 10.0, 65535.0)), 1ll, 65535ll));
}
inline float distFromWire(std::uint16_t dm) { return dm ? float(dm) / 10.f : defaultAimM; }
/// The shots (or reloads) made from counter value `from` to `to`, wrapping at 256. A step of 128 or more is not shots: it
/// is a reset (a new game module, a story character switch), and counts as none.
inline unsigned counterDelta(std::uint8_t from, std::uint8_t to) {
    const unsigned d = std::uint8_t(to - from);
    return d >= 128 ? 0u : d;
}
/// A direction (yaw clockwise from +Y, pitch up) in degrees -> a unit vector in a frame whose headings are clockwise from
/// +Y (the server frame): forward = (sin yaw, cos yaw).
struct Dir { float x, y, z; };
inline Dir direction(float yawDeg, float pitchDeg) {
    const float y = yawDeg * std::numbers::pi_v<float> / 180.f, p = pitchDeg * std::numbers::pi_v<float> / 180.f;
    return {std::sin(y) * std::cos(p), std::cos(y) * std::cos(p), std::sin(p)};
}
/// The inverse of direction(): yaw (clockwise from +Y) and pitch of a vector; false for a zero vector.
inline bool angles(float dx, float dy, float dz, float &yawDeg, float &pitchDeg) {
    const float flat = std::hypot(dx, dy);
    if (!std::isfinite(flat) || !std::isfinite(dz) || (flat < 1e-6f && std::abs(dz) < 1e-6f)) return false;
    yawDeg = std::atan2(dx, dy) * 180.f / std::numbers::pi_v<float>;
    pitchDeg = std::atan2(dz, flat) * 180.f / std::numbers::pi_v<float>;
    return true;
}
}  // namespace weapon
}  // namespace sixm
