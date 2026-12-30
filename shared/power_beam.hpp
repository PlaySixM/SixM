#pragma once
// Heat vision (after 0.2.46): a beam from the eyes while the player holds the key and has energy. What everyone near sees
// is the player's state (PowerState::beam) and, on the same position samples, where it looks (PowerAim, TLV tag 24). The
// server alone decides what the beam hits (server/power_beam.hpp): five times a second, along the aim it sent out.
//
// Yaw and pitch are the wire's: degrees clockwise from north, pitch positive up. Metres, milliseconds.
// Pure data and rules, every platform (tests/power_beam_tests.cpp).
#include "power_moves.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace sixm {

/// Where a beam goes, as its owner's game aims it. `reachM`: how far it got before a wall in that game: it can only make the
/// beam shorter, never longer than power::beamRangeM.
struct PowerAim {
    std::uint16_t yaw{};      ///< 65536ths of a turn
    std::int16_t pitch{};     ///< hundredths of a degree
    std::uint16_t reachCm{};
    static PowerAim of(float yawDeg, float pitchDeg, float reachM) {
        if (!std::isfinite(yawDeg) || !std::isfinite(pitchDeg)) return {};
        PowerAim a;
        a.yaw = std::uint16_t(std::lround(yawDeg / 360.0 * 65536.0) & 0xFFFF);
        a.pitch = std::int16_t(std::lround(std::clamp(pitchDeg, -89.f, 89.f) * 100.f));
        a.reachCm = std::uint16_t(std::lround(std::clamp(std::isfinite(reachM) ? reachM : 60.f, 0.f, 60.f) * 100.f));
        return a;
    }
    float yawDeg() const { return float(yaw) * (360.f / 65536.f); }
    float pitchDeg() const { return float(pitch) / 100.f; }
    float reachM() const { return float(reachCm) / 100.f; }
    bool valid() const { return pitch >= -8900 && pitch <= 8900 && reachCm <= 6000; }
    bool operator==(const PowerAim &) const = default;
};
inline constexpr std::uint8_t powerAimTag = 24;
inline constexpr std::size_t powerAimBytes = 6;

namespace power {
inline constexpr float beamRangeM = 60.f;
inline constexpr float eyesM = .65f;               ///< the eyes above the body's origin, standing
inline constexpr std::uint32_t beamGlowMs = 250;   ///< the eyes glow first: nothing is hit before it
inline constexpr std::uint32_t beamTickMs = 200;
inline constexpr std::uint32_t beamFullMs = 3000, beamRefillMs = 5000, beamLeastMs = 600;
inline constexpr std::uint32_t beamBurnMs = 1500;  ///< on one car, before it catches fire

/// How long the beam still lasts. The player's game and the server count alike; the server's word ends it.
class BeamEnergy {
  public:
    BeamEnergy() : BeamEnergy(beamFullMs, beamRefillMs, beamLeastMs) {}
    BeamEnergy(std::uint32_t fullMs, std::uint32_t refillMs, std::uint32_t leastMs)
        : full_(float(fullMs)), refill_(float(refillMs)), least_(float(leastMs)), left_(full_) {}
    /// Whether the beam is on now. An empty one starts again at beamLeastMs, so it does not stutter at the end.
    bool step(std::uint64_t now, bool wanted) {
        const std::uint64_t dt = at_ && now > at_ ? std::min<std::uint64_t>(now - at_, 60000) : 0;
        at_ = now;
        if (on_) left_ = std::max(0.f, left_ - float(dt));
        else left_ = std::min(full_, left_ + float(dt) * full_ / refill_);
        if (on_) on_ = wanted && left_ > 0.f;
        else on_ = wanted && ready();
        return on_;
    }
    bool on() const { return on_; }
    bool ready() const { return left_ >= least_; }
    float share() const { return left_ / full_; }

  private:
    float full_, refill_, least_, left_;
    std::uint64_t at_{};
    bool on_{};
};

/// The aim a viewer draws, eased over the 10 to 20 samples a second it comes with. The first one counts at once.
class BeamView {
  public:
    void step(const PowerAim &want, float dtS) {
        const float dt = std::clamp(std::isfinite(dtS) ? dtS : 0.f, 0.f, .25f), k = known_ ? 1.f - std::exp(-dt / .06f) : 1.f;
        yaw_ = std::remainder(yaw_ + std::remainder(want.yawDeg() - yaw_, 360.f) * k, 360.f);
        pitch_ += (want.pitchDeg() - pitch_) * k;
        known_ = true;
    }
    float yaw() const { return yaw_; }
    float pitch() const { return pitch_; }
    bool known() const { return known_; }

  private:
    float yaw_{}, pitch_{};
    bool known_{};
};

/// A body the beam may meet: a person as an upright line with a thickness, a car as a ball over its middle.
struct BeamBody {
    std::uint64_t entity{};
    BodyKind kind{};
    float x{}, y{}, z{};
};
inline constexpr float beamPersonM = .45f, beamCarM = 1.5f;
/// How far along the beam it meets that body; nullopt: it does not. `slack`: how far the shooter may have seen it elsewhere.
inline std::optional<float> beamMeets(Vec from, Vec dir, float reach, const BeamBody &b, float slack = 0.f) {
    const bool car = b.kind == BodyKind::car;
    const float wide = (car ? beamCarM : beamPersonM) + std::clamp(std::isfinite(slack) ? slack : 0.f, 0.f, 1.5f);
    const float half = car ? 0.f : .85f;
    float best = 1e9f, at = 0;
    for (int i = -2; i <= 2; ++i) {  // points up the body, closer together than it is wide
        const Vec d{b.x - from.x, b.y - from.y, b.z + half * float(i) / 2.f - from.z};
        const float t = std::clamp(d.x * dir.x + d.y * dir.y + d.z * dir.z, 0.f, reach);
        const float off = std::hypot(d.x - dir.x * t, d.y - dir.y * t, d.z - dir.z * t);
        if (off < best) best = off, at = t;
    }
    if (best > wide || at <= .3f) return std::nullopt;
    return at;
}
}  // namespace power
}  // namespace sixm
