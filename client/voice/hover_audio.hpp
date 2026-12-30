#pragma once
// The Skyhook's small sounds: its four blades swinging out or in, and flares leaving it. Synthesised here as FlightAudio
// (the turbine and the boost) and RocketAudio are: no game sound and no file.
#include "client/voice/rocket_audio.hpp"

namespace sixm::voice {

class HoverAudio {
  public:
    enum class Kind : std::uint8_t { bladesOut, bladesIn, flares };
    static constexpr std::size_t capacity = 8;
    struct Shot { Kind kind{}; float gain{}, pan{}; unsigned wait{}; };
    static constexpr float reach(Kind k) { return k == Kind::flares ? 160.f : 45.f; }  ///< metres

    /// How it sounds from `listener`; gain 0: not at all.
    static Shot heard(Kind kind, double x, double y, double z, const Pose &listener, float volume) {
        Shot s{kind};
        const float dx = float(x - listener.x), dy = float(y - listener.y), d = std::hypot(dx, dy, float(z - listener.z)), h = listener.heading * std::numbers::pi_v<float> / 180.f;
        if (!(d < reach(kind)) || !std::isfinite(h) || !(volume > 0)) return s;
        const float fall = 1.f - d / reach(kind);
        s.gain = std::min(1.f, volume) * fall * fall * (kind == Kind::flares ? .30f : .16f);
        s.pan = .6f * std::clamp((dx * std::cos(h) - dy * std::sin(h)) / std::max(3.f, std::hypot(dx, dy)), -1.f, 1.f);
        s.wait = unsigned(d / 343.f * float(sampleRate));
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
        std::uint32_t noise{0x2545f491u};
        float low{}, high{}, motor{}, gear{}, ring{};
        static float wave(float &phase, float hz) {
            phase += hz / float(sampleRate), phase -= std::floor(phase);
            return std::sin(phase * 2.f * std::numbers::pi_v<float>);
        }
        float sample() {
            if (shot.wait) return --shot.wait, 0.f;
            const float t = float(age++) / float(sampleRate);
            noise ^= noise << 13, noise ^= noise >> 17, noise ^= noise << 5;
            const float white = float(noise >> 8) / 8388608.f - 1.f;
            low += .05f * (white - low), high += .45f * (white - high);
            return shot.gain * (shot.kind == Kind::flares ? flares(t, white) : blades(t));
        }
        /// Six leave 40 ms apart, each with a dull cough; then they burn, hissing and spitting, further and further away.
        float flares(float t, float white) {
            if (t > 2.4f) return on = false, 0.f;
            float y = 0.f;
            for (int i = 0; i < 6; ++i)
                if (const float u = t - .04f * float(i); u > 0.f && u < .25f) y += (3.2f * low + .5f * (high - low)) * std::min(1.f, u * 900.f) * std::exp(-u * 34.f);
            const float burn = std::min(1.f, t * 9.f) * std::exp(-t * 1.7f), spit = (noise >> 8) % 997u < 3u ? white * 1.6f : 0.f;
            return y + burn * (.34f * (white - high) + .30f * (high - low) + spit) * std::min(1.f, (2.4f - t) * 8.f);
        }
        /// An electric drive runs up and is caught by its stop: .45 s, as the blades take (hover::Tuning::bladeS).
        float blades(float t) {
            if (t > .75f) return on = false, 0.f;
            const bool out = shot.kind == Kind::bladesOut;
            const float run = std::clamp(t / .43f, 0.f, 1.f), pull = std::max(0.f, std::sin(run * std::numbers::pi_v<float>));
            const float hz = out ? 210.f + 250.f * std::sqrt(pull) + 60.f * run : 190.f + 210.f * std::sqrt(pull) - 40.f * run;
            const float whine = wave(motor, hz), teeth = wave(gear, hz * 5.03f + 40.f * whine);
            float y = std::sqrt(pull) * (.34f * whine + .20f * teeth * (.6f + .4f * whine) + .9f * low);
            if (const float u = t - .43f; u > 0.f) y += std::exp(-u * 60.f) * (4.f * low + .7f * high) + .30f * std::exp(-u * 26.f) * wave(ring, out ? 780.f : 610.f);
            return y;
        }
    };
    std::mutex mutex_;
    std::vector<Shot> next_;
    std::array<Voice, capacity> voices_{};
};

}  // namespace sixm::voice
