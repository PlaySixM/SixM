#pragma once
// Proximity voice in the client process (docs/VOICE.md): microphone -> gate (push-to-talk or open
// microphone, or the radio key into a channel) -> Opus -> voice records; voice relay records -> per-speaker jitter buffer -> Opus
// (with loss concealment) -> distance gain and stereo pan, or a radio's sound -> mix -> speakers.
//
// Threads: an audio backend calls captured() and render() from its own threads; the client loop
// calls the rest. Everything takes one internal lock for a short time; Opus runs inside it (a
// 20 ms frame costs well under a millisecond).
#include "client/voice/audio.hpp"
#include "protocol/codec.hpp"
#include "shared/voice_settings.hpp"

#include <map>
#include <memory>
#include <mutex>
#include <vector>

namespace sixm::voice {

/// How loud a speaker at `distance` metres is with hearing range `range`: 1 up close, falling
/// smoothly to 0 at the range.
float distanceGain(float distance, float range);

struct EngineStats {
    Id captured{}, encoded{}, sent{}, droppedOutgoing{};
    Id received{}, decoded{}, concealed{}, late{}, overflow{}, invalid{};
};

struct Heard {
    Id player{}, entity{};
    std::uint8_t flags{};        ///< PlayerFlag (server state, plus talking while audio plays here)
    std::uint8_t level{};        ///< 0..100 of what is played
    float distance{}, range{};   ///< metres, from the last relay record (0 if none yet)
    bool inRange{};              ///< audio arrived in the last second
};

struct EngineSnapshot {
    Settings settings;
    bool network{};              ///< the server negotiated voice
    bool microphone{};           ///< a microphone is open
    bool transmitting{};
    bool onRadio{};              ///< transmitting into the channel (the radio key)
    std::uint8_t inputLevel{};   ///< 0..100
    std::uint8_t selfFlags{};    ///< PlayerFlag as this client reports itself, plus server mute and radio channel
    float rangeM{};
    std::vector<Heard> players;  ///< by player id
    EngineStats stats;
};

class Engine {
  public:
    Engine();
    ~Engine();
    Engine(const Engine &) = delete;
    Engine &operator=(const Engine &) = delete;

    void configure(const Settings &settings);
    Settings settings() const;
    /// The server negotiated voice (records may be sent) and this client's own player id.
    void setNetwork(bool available, Id selfPlayer);
    void setMicrophone(bool open);
    void setPushToTalk(bool held);
    /// The radio key: speaks into the player's channel in every mode but off, and does nothing while they have none.
    void setRadio(bool held);

    // Audio threads.
    void captured(const float *mono, size_t frames);
    void render(float *stereo, size_t frames);

    // Client loop.
    /// Voice records ready to send (sequence, flags and frames filled; the caller sets the session).
    std::vector<Message> takeOutgoing();
    /// A voiceRelay or voiceState record from the server.
    void received(const Message &m, Id now);
    /// The voiceState this client should report about itself; true (and `out` set) when it changed.
    bool selfStateChanged(Message &out);
    EngineSnapshot snapshot(Id now) const;

  private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

}  // namespace sixm::voice
