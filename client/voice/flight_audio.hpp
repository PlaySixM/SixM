#pragma once
// Original procedural hover-bike sound, rendered directly into the client's
// stereo output. No game sound bank, streamed samples, microphone or file I/O.
#include "client/voice/audio.hpp"
#include "shared/vehicle.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <numbers>

namespace sixm::voice {

class FlightAudio {
  public:
    static constexpr unsigned capacity = 4;
    static constexpr float range = 80.f;
    static constexpr auto model = 0x036FE6FD0A3959A0ull;  // flight bike donor
    struct Source {
        Id id{}, stamp{};
        float speed{}, power{}, gain{}, pan{};
        bool local{}, boosting{};
    };
    struct Frame {
        std::array<Source, capacity> sources{};
        unsigned count{};
        float volume{};
        // Only displayed vehicles with an accepted flying state enter this mix.
        // Always keep the local pilot, then the nearest audible observers.
        void add(Id id, Id stamp, Id modelKey, const VehicleSample &s, bool local, const Pose *listener) {
            if (!id || modelKey != model || !s.flying || !valid(s)) return;
            Source v{id, stamp};
            v.local = local;
            v.boosting = s.boosting;
            v.speed = std::min(75.f, std::hypot(s.motion.vx, s.motion.vy, s.motion.vz));
            v.gain = 1.f;
            if (local) {
                v.power = s.throttle / 255.f;
            } else {
                if (!listener || !std::isfinite(listener->heading)) return;
                const float dx = s.pose.x - listener->x, dy = s.pose.y - listener->y;
                const float distance = std::hypot(dx, dy, s.pose.z - listener->z);
                if (!(distance < range)) return;
                const float h = listener->heading * std::numbers::pi_v<float> / 180.f;
                if (!std::isfinite(h)) return;
                v.pan = std::clamp((dx * std::cos(h) - dy * std::sin(h)) / std::max(2.f, std::hypot(dx, dy)), -1.f, 1.f);
                const float falloff = 1.f - distance / range;
                v.gain = .8f * falloff * falloff;
                // No extra network field. Estimate demand from speed, lift and
                // changes in speed between samples (see Tone::target).
                v.power = std::min(1.f, v.speed / 55.f + std::abs(s.motion.vz) / 12.f);
            }
            unsigned i = count;
            while (i && sources[i-1].gain < v.gain) {
                if (i < capacity) sources[i] = sources[i-1];
                --i;
            }
            if (i < capacity) {
                sources[i] = v;
                if (count < capacity) ++count;
            }
        }
    };

    // Client loop, at most 25 Hz. Only the tiny snapshot is shared.
    void publish(const Frame &frame) {
        std::lock_guard lock(mutex_);
        next_ = frame;
    }
    // Single output thread. No allocation, waiting or synthesis on the game
    // thread. A stalled client or missing packet fades the effect out.
    void render(float *stereo, std::size_t frames) {
        {
            std::unique_lock lock(mutex_, std::try_to_lock);
            if (lock) current_ = next_;
        }
        if (!(current_.volume > 0.f)) {
            tones_ = {};
            return;
        }
        for (auto &t : tones_) t.gain = 0.f;
        for (unsigned i = 0; i < current_.count; ++i) {
            const auto &s = current_.sources[i];
            auto t = std::find_if(tones_.begin(), tones_.end(), [&](const Tone &v) { return v.id == s.id; });
            if (t == tones_.end()) {
                t = std::find_if(tones_.begin(), tones_.end(), [](const Tone &v) { return !v.id; });
                if (t == tones_.end()) continue;  // previous source still fading
                t->id = s.id;
                t->noise ^= static_cast<std::uint32_t>(s.id);
                t->noise |= 1u;
            }
            t->target(s, std::min(1.f, current_.volume));
        }
        for (auto &t : tones_) {
            if (!t.id) continue;
            if (!t.gain && t.level < .0001f) { t = {}; continue; }
            if (t.age >= sampleRate / 2 && t.level < .0001f) continue;
            for (std::size_t i = 0; i < frames; ++i) {
                const float y = t.sample();
                stereo[2*i] = std::clamp(stereo[2*i] + y * (1.f - t.pan), -1.f, 1.f);
                stereo[2*i+1] = std::clamp(stereo[2*i+1] + y * (1.f + t.pan), -1.f, 1.f);
            }
        }
    }

  private:
    struct Tone {
        Id id{}, stamp{};
        unsigned age{};
        std::uint32_t noise{0xb349d125u};
        float spool{}, power{}, speed{}, thrust{}, boost{}, gain{}, level{}, pan{}, bearing{};
        float shaft{}, blade{}, rumble{}, hiss{};
        bool started{};
        void target(const Source &s, float volume) {
            gain = volume * s.gain;
            bearing = .58f * s.pan;
            boost = s.boosting ? 1.f : 0.f;
            if (started && stamp == s.stamp) return;
            const float accel = started && !s.local && age ?
                std::clamp((s.speed - speed) * sampleRate / float(age) / 18.f, -.4f, .6f) : 0.f;
            power = std::clamp(s.power + accel, 0.f, 1.f);
            speed = s.speed;
            started = true;
            stamp = s.stamp;
            age = 0;
        }
        static float oscillator(float &phase, float hz) {
            phase += hz / sampleRate;
            if (phase >= 1.f) phase -= 1.f;
            // Smooth, cheap sine approximation over a wrapped phase.
            const float x = 2.f * phase - 1.f;
            const float y = 4.f * x * (1.f - std::abs(x));
            return y * (.775f + .225f * std::abs(y));
        }
        float sample() {
            if (age < unsigned(sampleRate / 2)) ++age;
            const bool fresh = age < unsigned(sampleRate / 2);
            level += ((fresh ? gain : 0.f) - level) * .0013f;
            pan += (bearing - pan) * .0014f;
            thrust += (boost - thrust) * (boost > thrust ? .002f : .0003f);
            const float load = .52f * power + .48f * std::min(1.f, speed / 45.f);
            spool += (load - spool) * (load > spool ? .00045f : .00016f);
            // Two free-running shafts and filtered turbulent air. The flame
            // rises quickly; the rotor runs down more slowly after release.
            const float hz = 69.f + 103.f * spool + 43.f * thrust;
            const float rotor = oscillator(shaft, hz);
            const float whine = oscillator(blade, hz * 6.37f + 72.f + rotor * 6.f);
            noise ^= noise << 13; noise ^= noise >> 17; noise ^= noise << 5;
            const float white = float(noise >> 8) / 8388608.f - 1.f;
            rumble += .037f * (white - rumble);
            hiss += (.15f + .15f * thrust) * (white - hiss);
            return level * ((.023f + .024f * spool) * rotor + (.007f + .016f * spool) * whine +
                            (.089f + .23f * thrust) * rumble + (.032f + .061f * spool + .18f * thrust) * (hiss - rumble));
        }
    };
    std::mutex mutex_;
    Frame next_{}, current_{};
    std::array<Tone, capacity> tones_{};
};
}  // namespace sixm::voice
