#include "client/voice/engine.hpp"

#include <opus.h>

#include <algorithm>
#include <cmath>
#include <deque>
#include <stdexcept>

namespace sixm::voice {
namespace {
constexpr int bitrate = 24000;          // wideband speech sweet spot at 20 ms (RFC 7587 3.1.1)
constexpr size_t prebufferFrames = 3;   // 60 ms before a talk spurt starts playing
constexpr size_t maxBufferedFrames = 15;  // 300 ms: beyond this the oldest are dropped
constexpr int maxConcealed = 5;         // 100 ms of loss concealment, then the speaker stops
constexpr int pttTailFrames = 5;        // keep sending 100 ms after push-to-talk is released
constexpr int openHoldFrames = 15;      // open microphone stays open 300 ms below the threshold
constexpr size_t maxOutgoing = 25;      // 500 ms of frames waiting for the client loop

struct EncoderHandle {
    OpusEncoder *p{};
    EncoderHandle() {
        int err = 0;
        p = opus_encoder_create(sampleRate, 1, OPUS_APPLICATION_VOIP, &err);
        if (err != OPUS_OK || !p) throw std::runtime_error("Opus encoder unavailable");
        opus_encoder_ctl(p, OPUS_SET_BITRATE(bitrate));
        opus_encoder_ctl(p, OPUS_SET_VBR(1));
        opus_encoder_ctl(p, OPUS_SET_COMPLEXITY(5));
        opus_encoder_ctl(p, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
        // TCP delivers every frame (late, never lost): no in-band FEC; DTX off so a talk spurt
        // is continuous and its sequence numbers have no holes.
        opus_encoder_ctl(p, OPUS_SET_INBAND_FEC(0));
        opus_encoder_ctl(p, OPUS_SET_DTX(0));
    }
    ~EncoderHandle() { opus_encoder_destroy(p); }
};

struct DecoderHandle {
    OpusDecoder *p{};
    DecoderHandle() {
        int err = 0;
        p = opus_decoder_create(sampleRate, 1, &err);
        if (err != OPUS_OK || !p) throw std::runtime_error("Opus decoder unavailable");
    }
    ~DecoderHandle() { opus_decoder_destroy(p); }
    DecoderHandle(const DecoderHandle &) = delete;
    DecoderHandle &operator=(const DecoderHandle &) = delete;
};

/// The light sound of a radio or a phone: only the middle of the voice (about 400 to 3000 Hz), a little pressed.
struct RadioSound {
    float low{}, body{};
    float operator()(float x) {
        low += 0.051f * (x - low);              // what is under 400 Hz goes
        body += 0.325f * ((x - low) - body);    // and what is over 3 kHz
        return 0.9f * std::tanh(1.6f * body);
    }
};

bool after(std::uint32_t a, std::uint32_t b) { return static_cast<std::int32_t>(a - b) > 0; }

std::uint8_t levelOf(double rms) {
    if (rms <= 1e-6) return 0;
    const double db = 20 * std::log10(rms);
    return static_cast<std::uint8_t>(std::clamp((db + 60) / 60 * 100, 0.0, 100.0));
}
}  // namespace

float distanceGain(float distance, float range) {
    constexpr float nearM = 1.5f;
    if (!(range > nearM)) return distance <= nearM ? 1.f : 0.f;
    if (!(distance > nearM)) return 1.f;
    const float t = std::clamp((distance - nearM) / (range - nearM), 0.f, 1.f);
    return (1 - t) * (1 - t);
}

struct Engine::Impl {
    mutable std::mutex mutex;
    Settings settings;
    bool network{}, microphone{}, ptt{};
    Id selfPlayer{};
    std::uint8_t selfServerFlags{}, reportedSelf{0xff};
    float rangeM{};
    EngineStats stats;

    // capture
    EncoderHandle encoder;
    std::vector<float> pending;
    bool transmitting{};
    int hold{};
    bool radioKey{}, onRadio{};  ///< onRadio: this talk spurt goes into the channel
    int radioHold{};
    std::uint32_t nextSequence{1};
    std::uint8_t inputLevel{};
    struct Frame {
        std::uint32_t sequence{};
        Bytes data;  ///< empty: an end marker without audio
        bool end{};
        bool radio{};
    };
    std::deque<Frame> outgoing;

    // playback
    struct Remote {
        Id player{}, entity{};
        std::uint8_t serverFlags{};
        std::unique_ptr<DecoderHandle> decoder;
        std::map<std::uint32_t, Bytes> buffer;
        bool playing{}, endSeen{};
        std::uint32_t next{}, endSequence{};
        int missing{};
        float distance{}, range{}, pan{}, gain{}, panShown{};
        Id lastAudio{};
        double rms{};
        bool byRadio{};  ///< the latest record came by a channel or a call
        RadioSound radioSound;
    };
    std::map<Id, Remote> remotes;
    std::vector<float> mixed;  ///< rendered stereo samples not yet handed out
    size_t mixedAt{};

    void processBlock(float *block) {
        ++stats.captured;
        const float gain = settings.inputVolume / 100.f;
        double sq = 0;
        for (int i = 0; i < frameSamples; ++i) {
            block[i] = std::clamp(block[i] * gain, -1.f, 1.f);
            sq += static_cast<double>(block[i]) * block[i];
        }
        const double rms = std::sqrt(sq / frameSamples);
        inputLevel = levelOf(rms);
        bool want = false, toRadio = false;
        if (network && microphone && settings.mode != Mode::off) {
            if (radioKey) radioHold = pttTailFrames;
            toRadio = (selfServerFlags & radio) && (radioKey || radioHold > 0);
            if (!radioKey && radioHold > 0) --radioHold;
            if (toRadio) {
                want = true;
                hold = 0;
            } else if (settings.mode == Mode::pushToTalk) {
                if (ptt) hold = pttTailFrames;
                want = ptt || hold-- > 0;
            } else {
                const double db = rms > 1e-9 ? 20 * std::log10(rms) : -200;
                if (db > settings.openThresholdDb) hold = openHoldFrames;
                want = hold-- > 0;
            }
            if (hold < 0) hold = 0;
        }
        if (transmitting && (!want || toRadio != onRadio)) finish();
        if (want) {
            unsigned char packet[maxVoiceFrameBytes];
            const int n = opus_encode_float(encoder.p, block, frameSamples, packet, static_cast<opus_int32>(sizeof packet));
            if (n > 0) {
                ++stats.encoded;
                push({nextSequence++, Bytes(packet, packet + n), false, toRadio});
                transmitting = true;
                onRadio = toRadio;
            } else if (transmitting) {
                finish();
            }
        }
    }
    /// The end of a talk spurt, told to those who heard it.
    void finish() {
        transmitting = false;
        if (!outgoing.empty() && !outgoing.back().end && !outgoing.back().data.empty() && outgoing.back().sequence + 1 == nextSequence)
            outgoing.back().end = true;
        else
            push({nextSequence, {}, true, onRadio});
        opus_encoder_ctl(encoder.p, OPUS_RESET_STATE);
    }
    void push(Frame f) {
        if (outgoing.size() >= maxOutgoing) {
            outgoing.pop_front();
            ++stats.droppedOutgoing;
        }
        outgoing.push_back(std::move(f));
    }

    /// One 20 ms block of `r`, decoded or concealed; false when it is silent.
    bool produce(Remote &r, float *pcm) {
        if (!r.playing) {
            if (r.buffer.empty() || (r.buffer.size() < prebufferFrames && !r.endSeen)) return false;
            r.playing = true;
            r.next = r.buffer.begin()->first;
            r.missing = 0;
        }
        if (!r.decoder) r.decoder = std::make_unique<DecoderHandle>();
        auto it = r.buffer.find(r.next);
        if (it != r.buffer.end()) {
            const int n = opus_decode_float(r.decoder->p, it->second.data(), static_cast<opus_int32>(it->second.size()), pcm, frameSamples, 0);
            r.buffer.erase(it);
            ++r.next;
            r.missing = 0;
            if (n == frameSamples) {
                ++stats.decoded;
                return true;
            }
            ++stats.invalid;  // not a 20 ms frame or not Opus: conceal instead
            return conceal(r, pcm, false);
        }
        if (r.buffer.empty()) {
            if (r.endSeen && !after(r.endSequence + 1, r.next)) {  // played up to the end
                stop(r);
                return false;
            }
            // Underrun: over TCP the next frame is late, not lost. Conceal without moving on, so the
            // frame still plays when it comes (the delay grows by the time concealed); give up after 100 ms.
            if (r.missing >= maxConcealed) {
                stop(r);
                return false;
            }
            return conceal(r, pcm, false);
        }
        // A hole with later frames waiting: the server dropped a record (rate or backlog).
        if (r.missing >= maxConcealed) {
            r.next = r.buffer.begin()->first;
            r.missing = 0;
            return produce(r, pcm);
        }
        return conceal(r, pcm, true);
    }
    bool conceal(Remote &r, float *pcm, bool advance) {
        const int n = opus_decode_float(r.decoder->p, nullptr, 0, pcm, frameSamples, 0);
        ++stats.concealed;
        ++r.missing;
        if (advance) ++r.next;
        if (n != frameSamples) std::fill(pcm, pcm + frameSamples, 0.f);
        return true;
    }
    void stop(Remote &r) {
        r.playing = false;
        r.endSeen = false;
        r.missing = 0;
        if (r.decoder) opus_decoder_ctl(r.decoder->p, OPUS_RESET_STATE);
    }

    void mixBlock() {
        mixed.assign(frameSamples * 2, 0.f);
        mixedAt = 0;
        float pcm[frameSamples];
        const float master = settings.outputVolume / 100.f;
        for (auto &[_, r] : remotes) {
            if (!produce(r, pcm)) {
                r.rms *= 0.5;
                continue;
            }
            const float target = (r.byRadio ? 1.f : distanceGain(r.distance, r.range)) * master;
            const float pan = std::clamp(r.pan, -1.f, 1.f) * 0.6f;  // never fully into one ear
            if (r.byRadio)
                for (float &s : pcm) s = r.radioSound(s);
            double sq = 0;
            for (int i = 0; i < frameSamples; ++i) {
                const float f = static_cast<float>(i) / frameSamples;
                const float g = r.gain + (target - r.gain) * f;    // ramp: no clicks when distance changes
                const float p = r.panShown + (pan - r.panShown) * f;
                const float theta = (p + 1) * 0.78539816f;        // constant power, centre = 1 in each ear
                const float s = pcm[i] * g;
                mixed[2 * i] += s * std::cos(theta) * 1.41421356f;
                mixed[2 * i + 1] += s * std::sin(theta) * 1.41421356f;
                sq += static_cast<double>(s) * s;
            }
            r.gain = target;
            r.panShown = pan;
            r.rms = std::sqrt(sq / frameSamples);
        }
        for (auto &s : mixed)  // soft limiter: many voices at once never wrap around
            s = std::abs(s) < 0.8f ? s : std::copysign(0.8f + 0.2f * std::tanh((std::abs(s) - 0.8f) / 0.2f), s);
    }
};

Engine::Engine() : d_(std::make_unique<Impl>()) {}
Engine::~Engine() = default;

void Engine::configure(const Settings &settings) {
    std::lock_guard lock(d_->mutex);
    d_->settings = sanitize(settings);
}
Settings Engine::settings() const {
    std::lock_guard lock(d_->mutex);
    return d_->settings;
}
void Engine::setNetwork(bool available, Id selfPlayer) {
    std::lock_guard lock(d_->mutex);
    d_->network = available;
    d_->selfPlayer = selfPlayer;
}
void Engine::setMicrophone(bool open) {
    std::lock_guard lock(d_->mutex);
    d_->microphone = open;
}
void Engine::setPushToTalk(bool held) {
    std::lock_guard lock(d_->mutex);
    d_->ptt = held;
}

void Engine::setRadio(bool held) {
    std::lock_guard lock(d_->mutex);
    d_->radioKey = held;
}

void Engine::captured(const float *mono, size_t frames) {
    std::lock_guard lock(d_->mutex);
    auto &p = d_->pending;
    p.insert(p.end(), mono, mono + frames);
    size_t at = 0;
    for (; p.size() - at >= static_cast<size_t>(frameSamples); at += frameSamples) d_->processBlock(p.data() + at);
    p.erase(p.begin(), p.begin() + static_cast<std::ptrdiff_t>(at));
}

void Engine::render(float *stereo, size_t frames) {
    std::lock_guard lock(d_->mutex);
    size_t done = 0;
    while (done < frames) {
        if (d_->mixedAt >= d_->mixed.size()) d_->mixBlock();
        const size_t n = std::min(frames - done, (d_->mixed.size() - d_->mixedAt) / 2);
        std::copy_n(d_->mixed.data() + d_->mixedAt, n * 2, stereo + done * 2);
        d_->mixedAt += n * 2;
        done += n;
    }
}

std::vector<Message> Engine::takeOutgoing() {
    std::lock_guard lock(d_->mutex);
    std::vector<Message> out;
    auto &q = d_->outgoing;
    while (!q.empty()) {
        Message m{Kind::voice};
        m.sequence = q.front().sequence;
        const bool toRadio = q.front().radio;
        if (toRadio) m.voiceFlags |= voiceRadio;
        while (!q.empty() && m.voiceFrames.size() < maxVoiceFrames) {
            auto &f = q.front();
            if (!m.voiceFrames.empty() && (f.sequence != m.sequence + m.voiceFrames.size() || f.radio != toRadio)) break;
            if (!f.data.empty()) m.voiceFrames.push_back(std::move(f.data));
            const bool end = f.end;
            q.pop_front();
            if (end) {
                m.voiceFlags |= voiceEnd;
                break;
            }
        }
        d_->stats.sent += m.voiceFrames.size();
        out.push_back(std::move(m));
    }
    return out;
}

void Engine::received(const Message &m, Id now) {
    std::lock_guard lock(d_->mutex);
    if (m.kind == Kind::voiceState) {
        if (m.player == d_->selfPlayer) {
            d_->selfServerFlags = m.voiceFlags;
            if (m.voiceRange) d_->rangeM = m.voiceRange / 10.f;
            return;
        }
        if (!m.voiceFlags && !m.entity) {  // the player left
            d_->remotes.erase(m.player);
            return;
        }
        auto &r = d_->remotes[m.player];
        r.player = m.player;
        r.entity = m.entity;
        r.serverFlags = m.voiceFlags;
        return;
    }
    if (m.kind != Kind::voiceRelay || !m.player || m.player == d_->selfPlayer) return;
    auto &r = d_->remotes[m.player];
    r.player = m.player;
    r.entity = m.entity;
    r.distance = m.voiceDistance / 10.f;
    r.range = m.voiceRange / 10.f;
    r.pan = m.voicePan / 100.f;
    r.byRadio = (m.voiceFlags & voiceRadio) != 0;
    if (!m.voiceFrames.empty()) r.lastAudio = now;
    auto sequence = static_cast<std::uint32_t>(m.sequence);
    for (const auto &f : m.voiceFrames) {
        ++d_->stats.received;
        if (r.playing && !after(sequence, r.next - 1)) ++d_->stats.late;  // already concealed or played
        else r.buffer[sequence] = f;
        ++sequence;
    }
    if (m.voiceFlags & voiceEnd) {
        r.endSeen = true;
        r.endSequence = sequence - 1;
    }
    while (r.buffer.size() > maxBufferedFrames) {  // far behind: drop the oldest, keep latency bounded
        r.buffer.erase(r.buffer.begin());
        ++d_->stats.overflow;
        if (r.playing) r.next = r.buffer.begin()->first;
    }
}

bool Engine::selfStateChanged(Message &out) {
    std::lock_guard lock(d_->mutex);
    std::uint8_t f = d_->microphone ? microphone : 0;
    if (d_->settings.mode == Mode::off || !d_->microphone) f |= selfMuted;
    if (!d_->network || f == d_->reportedSelf) return false;
    d_->reportedSelf = f;
    out = Message{Kind::voiceState};
    out.voiceFlags = f;
    return true;
}

EngineSnapshot Engine::snapshot(Id now) const {
    std::lock_guard lock(d_->mutex);
    EngineSnapshot s;
    s.settings = d_->settings;
    s.network = d_->network;
    s.microphone = d_->microphone;
    s.transmitting = d_->transmitting;
    s.onRadio = d_->transmitting && d_->onRadio;
    s.inputLevel = d_->inputLevel;
    s.rangeM = d_->rangeM;
    s.selfFlags = static_cast<std::uint8_t>((d_->microphone ? microphone : 0) |
                                            ((d_->settings.mode == Mode::off || !d_->microphone) ? selfMuted : 0) |
                                            (d_->selfServerFlags & (operatorMuted | radio)) | (d_->transmitting ? talking : 0));
    for (const auto &[id, r] : d_->remotes) {
        Heard h{id, r.entity, r.serverFlags, levelOf(r.rms), r.distance, r.range, r.lastAudio && now - r.lastAudio < 1000};
        if (heardNow(r.playing, r.lastAudio, now)) h.flags |= talking | heard;
        s.players.push_back(h);
    }
    s.stats = d_->stats;
    return s;
}

}  // namespace sixm::voice
