#pragma once
// Audio devices for proximity voice (docs/VOICE.md). The voice engine works on 48 kHz float audio:
// mono from the microphone, stereo to the speakers. A backend calls `capture` with microphone
// samples and `render` for samples to play, from whatever thread it uses; the engine is thread
// safe. Two implementations run the same engine:
//   * adapters/mock/audio.hpp: a synthetic tone in, an analyser out, paced by pump() (tests);
//   * adapters/wasapi/audio.hpp: Windows shared-mode WASAPI on its own threads.
#include "shared/types.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace sixm::voice {

inline constexpr int sampleRate = 48000;
inline constexpr int frameSamples = 960;  ///< 20 ms at 48 kHz: one Opus frame

// Apply at every device open, including changes from the in-game menu.
// A server offering only streamed sound never needs microphone capture.
struct AudioDevicePlan {
    bool playback{}, capture{};
};
constexpr AudioDevicePlan devicePlan(bool voiceNegotiated, bool sounds, bool micEnabled) {
    return {voiceNegotiated || sounds, voiceNegotiated && micEnabled};
}

struct AudioDevice {
    std::string id, name;  ///< id: the backend's stable endpoint id; name: for people (UTF-8)
    bool isDefault{};
};

class AudioBackend {
  public:
    using Capture = std::function<void(const float *mono, size_t frames)>;
    using Render = std::function<void(float *stereo, size_t frames)>;  ///< interleaved L, R
    virtual ~AudioBackend() = default;
    virtual std::string name() const = 0;
    virtual std::vector<AudioDevice> inputs() = 0;
    virtual std::vector<AudioDevice> outputs() = 0;
    /// Opens the devices (empty id: the system default). `capture` may be empty (voice off):
    /// then no microphone is opened. Returns false with error() set when nothing could start;
    /// playback without a microphone is a success (hasInput() false).
    virtual bool start(const std::string &inputId, const std::string &outputId, Capture capture, Render render) = 0;
    virtual void stop() = 0;
    virtual bool hasInput() const = 0;
    /// The microphone actually opened (empty id: none, or a backend that can't tell). It differs from the chosen one
    /// when that one is unplugged or refuses: the backend falls back to Windows' default and the voice page says so.
    virtual AudioDevice openedInput() const { return {}; }
    /// Backends without their own threads (the mock) do their work here; called every loop pass.
    virtual void pump(Id /*nowMs*/) {}
    virtual std::string error() const { return {}; }
};

}  // namespace sixm::voice
