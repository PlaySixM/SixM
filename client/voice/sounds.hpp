#pragma once
// Server sounds in the client's own mixer (docs/developers/STREAM_CONTENT.md "Sounds"). A sound is an Ogg Opus file the
// server sent, checked twice and kept in the content cache; the client decodes it with libopus (already here for voice)
// and adds it to the voice output: a positional sound fades with distance up to its range and pans with the listener's
// heading, the same curves voice uses. The game is not involved. At most 8 sounds play at once.
//
// Threads: the audio backend calls render() from its thread; the client loop calls the rest. One short lock.
#include "shared/ogg_opus.hpp"
#include "shared/types.hpp"

#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace sixm::voice {

struct SoundStart {
    Id id{};                                       ///< the server's id for it (move and stop name it)
    std::shared_ptr<const stream::OggOpus> clip;   ///< checked packets
    bool positional{};
    float x{}, y{}, z{};
    float range = 30, volume = 1;
    bool loop{};
};

struct SoundStats {
    Id started{}, finished{}, stopped{}, refused{}, decodeErrors{}, framesMixed{};
    unsigned playing{};
    float lastGain{}, lastPan{};  ///< of the sound mixed last (tests)
};

class Sounds {
  public:
    static constexpr unsigned maxPlaying = 8;
    Sounds();
    ~Sounds();
    Sounds(const Sounds &) = delete;
    Sounds &operator=(const Sounds &) = delete;

    /// 0..1, the player's own setting for server sounds; 0 mutes them.
    void setVolume(float volume);
    /// Where the player is (the server's frame, heading in degrees as voice uses it).
    void setListener(Pose listener);
    /// Starts a sound; false when 8 already play or the clip cannot be decoded.
    bool play(const SoundStart &start);
    void move(Id id, float x, float y, float z);
    void stop(Id id);
    void stopAll();
    SoundStats stats() const;

    /// Audio thread: adds the playing sounds to `stereo` (interleaved, 48 kHz).
    void render(float *stereo, size_t frames);

  private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

/// Gain and pan of a positional sound for a listener (shared with tests): gain 1 up close, 0 at the range; pan -1 left
/// .. 1 right relative to the listener's heading (forward = (sin h, cos h)).
void soundGeometry(const Pose &listener, float x, float y, float z, float range, float &gain, float &pan);

}  // namespace sixm::voice
