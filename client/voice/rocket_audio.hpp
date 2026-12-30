#pragma once
// Hoverbike rockets leaving and going off, rendered into the client's stereo output as FlightAudio is: synthesised here,
// no game sound and no file.
#include "client/voice/audio.hpp"
#include "shared/types.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <numbers>
#include <vector>

namespace sixm::voice {

class RocketAudio {
  public:
    static constexpr float launchReach = 140.f, blastReach = 380.f;  ///< metres
    static constexpr std::size_t capacity = 12;
    struct Shot { bool blast{}; float gain{}, pan{}; unsigned wait{}; };  ///< wait: samples, the sound's way here

    /// How it sounds from `listener`; gain 0: not at all.
    static Shot heard(bool blast, double x, double y, double z, const Pose &listener, float volume) {
        Shot s{blast};
        const float dx = float(x - listener.x), dy = float(y - listener.y), d = std::hypot(dx, dy, float(z - listener.z));
        const float reach = blast ? blastReach : launchReach, h = listener.heading * std::numbers::pi_v<float> / 180.f;
        if (!(d < reach) || !std::isfinite(h) || !(volume > 0)) return s;
        const float fall = 1.f - d / reach;
        s.gain = std::min(1.f, volume) * fall * fall * (blast ? .75f : .35f);
        s.pan = .6f * std::clamp((dx * std::cos(h) - dy * std::sin(h)) / std::max(3.f, std::hypot(dx, dy)), -1.f, 1.f);
        s.wait = unsigned(std::min(d / 343.f, .8f) * float(sampleRate));
        return s;
    }
    void play(const Shot &s) {  // client loop
        if (!(s.gain > 0)) return;
        std::lock_guard lock(mutex_);
        if (next_.size() < capacity) next_.push_back(s);
    }
    void render(float *stereo, std::size_t frames) {  // output thread: never waits
        if (std::unique_lock lock(mutex_, std::try_to_lock); lock) {
            for (const auto &s : next_) {
                auto v = std::find_if(voices_.begin(), voices_.end(), [](const Voice &w) { return !w.on; });
                if (v == voices_.end()) v = std::max_element(voices_.begin(), voices_.end(), [](const Voice &a, const Voice &b) { return a.age < b.age; });
                const auto noise = v->noise;
                *v = {};
                v->on = true, v->shot = s, v->noise = (noise * 1664525u + 1013904223u) | 1u;
            }
            next_.clear();
        }
        for (auto &v : voices_)
            for (std::size_t i = 0; v.on && i < frames; ++i) {
                const float y = v.sample();
                stereo[2 * i] = std::clamp(stereo[2 * i] + y * (1.f - v.shot.pan), -1.f, 1.f);
                stereo[2 * i + 1] = std::clamp(stereo[2 * i + 1] + y * (1.f + v.shot.pan), -1.f, 1.f);
            }
    }

  private:
    struct Voice {
        bool on{};
        Shot shot{};
        unsigned age{};
        std::uint32_t noise{0x6d2b79f5u};
        float low{}, mid{}, phase{};
        float sample() {
            if (shot.wait) return --shot.wait, 0.f;
            const float t = float(age++) / float(sampleRate);
            if (t > (shot.blast ? 2.2f : 1.1f)) return on = false, 0.f;
            noise ^= noise << 13, noise ^= noise >> 17, noise ^= noise << 5;
            const float white = float(noise >> 8) / 8388608.f - 1.f;
            low += .02f * (white - low);
            mid += .16f * (white - mid);
            const float rise = std::min(1.f, t * (shot.blast ? 400.f : 60.f));
            if (!shot.blast) return shot.gain * rise * std::exp(-t * 4.5f) * (.8f * (mid - low) + .9f * low);
            phase += (34.f + 70.f * std::exp(-t * 9.f)) / float(sampleRate);
            phase -= std::floor(phase);
            const float thump = std::sin(phase * 2.f * std::numbers::pi_v<float>) * std::exp(-t * 4.f);
            return shot.gain * rise * (.6f * thump + 2.6f * low * std::exp(-t * 2.4f) + .5f * mid * std::exp(-t * 11.f));
        }
    };
    std::mutex mutex_;
    std::vector<Shot> next_;
    std::array<Voice, capacity> voices_{};
};

}  // namespace sixm::voice
