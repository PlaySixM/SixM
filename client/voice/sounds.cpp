#include "client/voice/sounds.hpp"
#include "client/voice/engine.hpp"  // distanceGain: the same fall-off as voice

#include <opus.h>

#include <algorithm>
#include <cmath>

namespace sixm::voice {

void soundGeometry(const Pose &listener, float x, float y, float z, float range, float &gain, float &pan) {
    const float dx = x - listener.x, dy = y - listener.y, dz = z - listener.z;
    const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
    gain = distanceGain(distance, range);
    const float flat = std::sqrt(dx * dx + dy * dy);
    if (flat < 0.25f) {
        pan = 0;
        return;
    }
    constexpr float rad = 3.14159265f / 180.f;
    const float h = listener.heading * rad;
    pan = std::clamp((dx * std::cos(h) - dy * std::sin(h)) / flat, -1.f, 1.f);
}

namespace {
struct Voice {
    SoundStart start;
    OpusDecoder *decoder{};
    std::size_t packet{};          // next packet to decode
    std::vector<float> pcm;        // decoded stereo not yet played
    std::size_t pcmAt{};
    std::uint64_t skip{};          // pre-skip samples still to drop
    std::uint64_t left{};          // playable samples still to come in this pass
    float gain{}, panShown{};
    bool fresh = true;
    ~Voice() {
        if (decoder) opus_decoder_destroy(decoder);
    }
    Voice() = default;
    Voice(const Voice &) = delete;
    Voice &operator=(const Voice &) = delete;
};
}  // namespace

struct Sounds::Impl {
    mutable std::mutex mutex;
    float volume = 1;
    Pose listener{};
    std::vector<std::unique_ptr<Voice>> voices;
    SoundStats stats;

    static void rewind(Voice &v) {
        v.packet = 0;
        v.pcm.clear();
        v.pcmAt = 0;
        v.skip = v.start.clip->preSkip;
        v.left = v.start.clip->samples;
        opus_decoder_ctl(v.decoder, OPUS_RESET_STATE);
    }
    // Decodes the next packet into v.pcm (stereo). False at the end of the clip.
    bool decodeNext(Voice &v) {
        const auto &clip = *v.start.clip;
        if (v.packet >= clip.packets.size()) return false;
        const auto &p = clip.packets[v.packet++];
        float out[5760 * 2];
        const int n = opus_decode_float(v.decoder, reinterpret_cast<const unsigned char *>(p.data()), static_cast<opus_int32>(p.size()), out,
                                        5760, 0);
        v.pcm.erase(v.pcm.begin(), v.pcm.begin() + static_cast<std::ptrdiff_t>(v.pcmAt));
        v.pcmAt = 0;
        if (n < 0) {  // a packet libopus refuses: silence for it, the sound goes on
            ++stats.decodeErrors;
            return true;
        }
        for (int i = 0; i < n; ++i) {
            const float l = out[i * clip.channels], r = clip.channels == 2 ? out[i * 2 + 1] : l;
            if (v.skip) {
                --v.skip;
                continue;
            }
            if (!v.left) break;
            --v.left;
            v.pcm.push_back(l);
            v.pcm.push_back(r);
        }
        return true;
    }
};

Sounds::Sounds() : d_(std::make_unique<Impl>()) {}
Sounds::~Sounds() = default;

void Sounds::setVolume(float volume) {
    std::lock_guard lock(d_->mutex);
    d_->volume = std::clamp(volume, 0.f, 1.f);
}
void Sounds::setListener(Pose listener) {
    std::lock_guard lock(d_->mutex);
    d_->listener = listener;
}

bool Sounds::play(const SoundStart &start) {
    if (!start.clip || start.clip->packets.empty() || (start.clip->channels != 1 && start.clip->channels != 2)) return false;
    auto v = std::make_unique<Voice>();
    v->start = start;
    int err = 0;
    v->decoder = opus_decoder_create(48000, start.clip->channels, &err);
    if (err != OPUS_OK || !v->decoder) return false;
    Impl::rewind(*v);
    std::lock_guard lock(d_->mutex);
    // A new sound with the id of one still playing replaces it (the server restarted it).
    d_->voices.erase(std::remove_if(d_->voices.begin(), d_->voices.end(), [&](const auto &x) { return x->start.id == start.id; }),
                     d_->voices.end());
    if (d_->voices.size() >= maxPlaying) {
        ++d_->stats.refused;
        return false;
    }
    d_->voices.push_back(std::move(v));
    ++d_->stats.started;
    return true;
}

void Sounds::move(Id id, float x, float y, float z) {
    std::lock_guard lock(d_->mutex);
    for (auto &v : d_->voices)
        if (v->start.id == id) v->start.x = x, v->start.y = y, v->start.z = z;
}

void Sounds::stop(Id id) {
    std::lock_guard lock(d_->mutex);
    const auto before = d_->voices.size();
    d_->voices.erase(std::remove_if(d_->voices.begin(), d_->voices.end(), [&](const auto &x) { return x->start.id == id; }), d_->voices.end());
    d_->stats.stopped += before - d_->voices.size();
}

void Sounds::stopAll() {
    std::lock_guard lock(d_->mutex);
    d_->stats.stopped += d_->voices.size();
    d_->voices.clear();
}

SoundStats Sounds::stats() const {
    std::lock_guard lock(d_->mutex);
    auto s = d_->stats;
    s.playing = static_cast<unsigned>(d_->voices.size());
    return s;
}

void Sounds::render(float *stereo, size_t frames) {
    std::lock_guard lock(d_->mutex);
    auto &m = *d_;
    for (auto it = m.voices.begin(); it != m.voices.end();) {
        Voice &v = **it;
        float target = v.start.volume * m.volume, pan = 0;
        if (v.start.positional) {
            float g = 0;
            soundGeometry(m.listener, v.start.x, v.start.y, v.start.z, v.start.range, g, pan);
            target *= g;
            pan *= 0.6f;  // never fully into one ear, as voice
        }
        if (v.fresh) v.gain = target, v.panShown = pan, v.fresh = false;
        bool ended = false;
        int rewinds = 0;  // a looping clip that yields no samples at all must not spin here
        for (size_t i = 0; i < frames; ++i) {
            while (v.pcmAt + 2 > v.pcm.size()) {
                if (!m.decodeNext(v) || (v.left == 0 && v.pcmAt + 2 > v.pcm.size())) {
                    if (v.start.loop && v.start.clip->samples && ++rewinds <= 2) {
                        Impl::rewind(v);
                        continue;
                    }
                    ended = true;
                    break;
                }
            }
            if (ended) break;
            const float f = static_cast<float>(i) / static_cast<float>(frames);
            const float g = v.gain + (target - v.gain) * f;  // ramp: no clicks when it moves
            const float p = v.panShown + (pan - v.panShown) * f;
            const float theta = (p + 1) * 0.78539816f;
            stereo[2 * i] += v.pcm[v.pcmAt] * g * std::cos(theta) * 1.41421356f;
            stereo[2 * i + 1] += v.pcm[v.pcmAt + 1] * g * std::sin(theta) * 1.41421356f;
            v.pcmAt += 2;
        }
        v.gain = target;
        v.panShown = pan;
        m.stats.lastGain = target;
        m.stats.lastPan = pan;
        m.stats.framesMixed += frames;
        if (ended) {
            ++m.stats.finished;
            it = m.voices.erase(it);
        } else
            ++it;
    }
    if (!m.voices.empty())  // the voice engine's soft limiter, again over voice and sounds together
        for (size_t i = 0; i < frames * 2; ++i) {
            const float s = stereo[i];
            stereo[i] = std::abs(s) < 0.8f ? s : std::copysign(0.8f + 0.2f * std::tanh((std::abs(s) - 0.8f) / 0.2f), s);
        }
}

}  // namespace sixm::voice
