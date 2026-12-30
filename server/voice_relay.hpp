#pragma once
// Proximity voice relay (docs/VOICE.md). The server never decodes audio: it checks who may hear a
// voice record and forwards the Opus frames with the speaker's distance and direction.
//
// A listener hears a speaker when all of these hold:
//   * both negotiated voiceCapability and both characters are in the world;
//   * the speaker is in the listener's scope (View::visible, the server's interest set) and in
//     the same instance;
//   * the distance is within the speaker's range (server default, or an operator's per-player
//     range);
//   * no operator muted the speaker;
//   * the listener's connection is not behind (queued records and bytes under a limit; voice is
//     dropped for that listener instead of growing the queue).
// A voice record of the radio key (voiceRadio, only from a client with voiceChannelCapability) goes to the members of the
// speaker's channel instead, and in a call the voice key also reaches the other player: both by the server's own lists
// (server/voice_channels.hpp), wherever they are. Mute, the speaker's rate and a listener's backlog count there too.
// Each speaker has a token bucket for frames and for bytes; anything above is dropped and counted.
// Talking state (shared/voice_settings.hpp PlayerFlag) goes to every voice listener whenever it
// changes, whatever the distance, so a player list can show it.
//
// Pure logic: no sockets, no clock of its own (every call takes `now` in milliseconds).
#include "protocol/codec.hpp"
#include "server/voice_channels.hpp"
#include "shared/voice_settings.hpp"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace sixm {

struct VoiceConfig {
    bool enabled{};
    float rangeM{25};               ///< default hearing range
    float maxRangeM{50};            ///< operators may raise one player's range up to this (scope enters at 50 m)
    double framesPerSecond{60};     ///< sustained, per speaker (20 ms frames: 50 per second)
    double burstFrames{30};
    double bytesPerSecond{8000};    ///< sustained, per speaker (64 kbit/s; SixM sends about 24)
    double burstBytes{8000};
    Id talkTimeoutMs{400};          ///< no frames for this long ends "talking"
    size_t listenerMaxRecords{96};  ///< skip a listener with more records queued than this
    size_t listenerMaxBytes{48 * 1024};
};

/// One participant as the server sees it at this moment.
struct VoicePeer {
    Id session{}, player{}, entity{};
    bool voice{};              ///< negotiated voiceCapability
    bool inWorld{};            ///< has a character marker
    Pose pose{};
    std::string instance;
    const std::map<Id, Id> *visible{};  ///< View::visible: entities in this peer's scope
    size_t queuedRecords{}, queuedBytes{};
};

struct VoiceOut {
    Id session{};  ///< the listener's session
    Message message;
};

struct VoiceCounters {
    Id records{}, frames{}, relayed{}, droppedRate{}, droppedMuted{}, droppedOrder{}, droppedBacklog{}, droppedNoWorld{};
    Id radioRelayed{}, droppedRadio{};  ///< of `relayed`: by a channel or a call; radio records that went to nobody
};

class VoiceRelay {
  public:
    explicit VoiceRelay(VoiceConfig config = {}) : config_(config) {}
    const VoiceConfig &config() const { return config_; }
    const VoiceCounters &counters() const { return counters_; }
    /// What scripts decided: channels, calls, and whose client can do them.
    VoiceChannels &channels() { return channels_; }

    /// A voice record from `speaker` (already checked: active, negotiated, right session).
    /// Returns the relay records for every listener who may hear it.
    std::vector<VoiceOut> relay(Id now, const VoicePeer &speaker, const Message &record, const std::vector<VoicePeer> &peers);
    /// The speaker's own state (voiceState from the client): selfMuted and microphone only.
    void selfState(Id session, std::uint8_t flags);
    /// State changes to publish (talking started or ended, mute, a new listener's first view).
    std::vector<VoiceOut> tick(Id now, const std::vector<VoicePeer> &peers);
    /// The session ended.
    void remove(Id session);

    // ---- operator hooks ----
    bool mute(Id session, bool muted);
    bool muted(Id session) const;
    /// 0: back to the server default. Returns false outside 1..maxRangeM.
    bool setRange(Id session, float metres);
    float range(Id session) const;
    /// The server's default range for players without their own (1..maxRangeM). False outside.
    bool setDefaultRange(float metres);
    bool talking(Id session, Id now) const;
    /// Flags as published (PlayerFlag).
    std::uint8_t flags(Id session, Id now) const;
    /// The player list's voice word (online.chat player-list, F8 > Online > Players) for a player's published flags:
    /// "talking", "off" (voice off, no microphone or muted by an operator) or "on"; "" without negotiated voice.
    static const char *listState(bool negotiated, std::uint8_t flags) {
        if (!negotiated) return "";
        if (flags & voice::talking) return "talking";
        if (flags & (voice::selfMuted | voice::operatorMuted)) return "off";
        return "on";
    }

    /// Distance (m) and pan (-1 left .. 1 right) of `speaker` as heard by `listener`.
    /// Server frame: heading in degrees clockwise from +y, forward = (sin h, cos h).
    static void geometry(const Pose &listener, const Pose &speaker, float &distance, float &pan);

  private:
    struct Speaker {
        double frameTokens{}, byteTokens{};
        Id refill{}, lastFrame{};
        std::uint32_t lastSequence{};
        bool sequenced{}, ended{true};
        bool muted{};
        float rangeM{};  ///< 0: default
        std::uint8_t self{};
    };
    struct Listener {
        struct Shown {
            Id player{};
            std::uint8_t flags{};
        };
        std::map<Id, Shown> shown;  ///< speaker session -> what was last sent
    };
    VoiceConfig config_;
    VoiceCounters counters_;
    VoiceChannels channels_;
    std::map<Id, Speaker> speakers_;
    std::map<Id, Listener> listeners_;
    Speaker &speaker(Id session, Id now);
};

}  // namespace sixm
