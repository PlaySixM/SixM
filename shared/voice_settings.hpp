#pragma once
// SixM Online proximity voice: the player's voice settings and the voice state the client shares
// with the in-game menu (F8) and HUD. Plain data only: no handles, no pointers, bounded text.
//
// Who writes what:
//   * Settings: the F8 menu (or any settings page). It changes a field and bumps `serial`.
//     The network client owns the file (voice.cfg beside its profile) and applies a record
//     with a newer serial; it never trusts the values (sanitize()).
//   * Status: the network client only. The menu shows the device list and the level meter from
//     it; the HUD and the player list show who is talking.
//
// Transport between processes: the existing per-game-process record channels
// (adapters/larp/observation_channel.hpp RecordChannel: "Local\SixM.Larp.<channelName>.v1.<pid>").
// The client creates both mappings for the game it serves; the game-side module opens them
// transiently. In-process callers (the CEF overlay's local methods) use pending()/publish below.
// The server never sees any of this: it relays audio and enforces range and mute on its own.
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>

namespace sixm::voice {

enum class Mode : std::uint8_t {
    off = 0,         ///< no capture; others are still heard (unless outputVolume is 0)
    pushToTalk = 1,  ///< transmit while pttKey is held (default)
    open = 2,        ///< transmit when the microphone level is above openThresholdDb
};

/// Default push-to-talk key: N (Windows virtual-key code 0x4E), as in the base game on PC.
inline constexpr std::uint32_t defaultPttKey = 0x4E;
/// XInput button bits a push-to-talk pad combination may use (d-pad, start, back, sticks, shoulders, A B X Y).
inline constexpr std::uint16_t padButtons = 0xF3FF;
/// Settings::pttExtras bits. The byte was `reserved` (always 0) before 0.2.43, so a record from an older writer (the
/// F8 menu of an older SixM, which zeroes it) has pttExtrasKnown clear: the client then keeps the extras in effect
/// (keepExtras) instead of turning them off.
inline constexpr std::uint8_t pttPsMic = 0x01;        ///< the DualSense / DualSense Edge mic button talks (client/voice/ps_mic.hpp)
inline constexpr std::uint8_t pttExtrasKnown = 0x80;  ///< the writer knows these bits
/// The radio key: speaks into the channel a server's script put the player in (docs/developers/VOICE_CHANNELS.md), and does
/// nothing without one. Default comma. One byte that was reserved2 (always 0) before 0.2.49: 0 is an older writer's record, the
/// client then keeps the key in effect (keepExtras).
inline constexpr std::uint8_t defaultRadioKey = 0xBC, noRadioKey = 0xFF;
inline constexpr std::size_t deviceIdBytes = 160;  ///< a WASAPI endpoint id is about 55 characters

struct Settings {
    Mode mode{Mode::pushToTalk};
    std::uint8_t pttExtras{pttExtrasKnown};  ///< pttPsMic | pttExtrasKnown (was `reserved`, 0)
    /// Push-to-talk on a controller: XInput button bits that must all be held (0: none). The key,
    /// the pad combination and (pttPsMic) the PlayStation mic button each talk.
    std::uint16_t pttPad{};
    std::uint32_t pttKey{defaultPttKey};  ///< Windows virtual-key code 0x01..0xFE
    std::uint8_t inputVolume{100};        ///< microphone gain, percent 0..200
    std::uint8_t outputVolume{100};       ///< everyone else's voices, percent 0..200
    std::int8_t openThresholdDb{-40};     ///< open microphone gate, dBFS -70..-10
    std::uint8_t radioKey{defaultRadioKey};  ///< Windows virtual-key code, noRadioKey: none (was `reserved2`, 0)
    char inputDevice[deviceIdBytes]{};    ///< WASAPI capture endpoint id; empty: the system default
    char outputDevice[deviceIdBytes]{};   ///< WASAPI render endpoint id; empty: the system default

    /// Whether the PlayStation mic button talks (voice.cfg ptt_ps_mic).
    bool psMic() const { return (pttExtras & pttPsMic) != 0; }
    void setPsMic(bool on) { pttExtras = static_cast<std::uint8_t>(pttExtrasKnown | (on ? pttPsMic : 0)); }

    friend bool operator==(const Settings &a, const Settings &b) {
        return a.mode == b.mode && a.pttKey == b.pttKey && a.pttPad == b.pttPad && a.psMic() == b.psMic() && a.inputVolume == b.inputVolume &&
               a.outputVolume == b.outputVolume && a.openThresholdDb == b.openThresholdDb && a.radioKey == b.radioKey &&
               std::strncmp(a.inputDevice, b.inputDevice, deviceIdBytes) == 0 &&
               std::strncmp(a.outputDevice, b.outputDevice, deviceIdBytes) == 0;
    }
};

// The record layout crosses process boundaries (the game-side menu and the client): keep it fixed.
static_assert(sizeof(Settings) == 12 + 2 * deviceIdBytes, "voice::Settings layout");

/// Brings untrusted values into range: unknown modes become push-to-talk, text is terminated
/// and limited to printable ASCII (endpoint ids are ASCII).
inline Settings sanitize(Settings s) {
    if (s.mode != Mode::off && s.mode != Mode::pushToTalk && s.mode != Mode::open) s.mode = Mode::pushToTalk;
    if (s.pttKey < 0x01 || s.pttKey > 0xFE) s.pttKey = defaultPttKey;
    s.pttPad &= padButtons;
    s.pttExtras &= pttPsMic | pttExtrasKnown;
    if (!(s.pttExtras & pttExtrasKnown)) s.pttExtras = 0;  // an older writer: nothing known (keepExtras)
    if (s.inputVolume > 200) s.inputVolume = 200;
    if (s.outputVolume > 200) s.outputVolume = 200;
    if (s.openThresholdDb < -70) s.openThresholdDb = -70;
    if (s.openThresholdDb > -10) s.openThresholdDb = -10;
    for (auto *text : {s.inputDevice, s.outputDevice}) {
        text[deviceIdBytes - 1] = 0;
        for (std::size_t i = 0; i < deviceIdBytes && text[i]; ++i)
            if (static_cast<unsigned char>(text[i]) < 0x20 || static_cast<unsigned char>(text[i]) > 0x7e) {
                std::memset(text, 0, deviceIdBytes);
                break;
            }
    }
    return s;
}

/// `next` from a writer that may predate pttExtras and radioKey (an older F8 menu): what it doesn't know stays as in `before`.
inline Settings keepExtras(Settings next, const Settings &before) {
    if (!(next.pttExtras & pttExtrasKnown)) next.pttExtras = before.pttExtras;
    if (!next.radioKey) next.radioKey = before.radioKey;
    return next;
}

inline const char *modeName(Mode m) {
    return m == Mode::off ? "off" : m == Mode::open ? "open" : "push_to_talk";
}

/// Menu -> client. Bump `serial` for each change; the client applies a record whose serial is
/// newer than the last one it applied, and only for its own game process (`pid`).
struct SettingsRecord {
    static constexpr auto channelName = L"VoiceSettings";
    static constexpr std::uint32_t currentVersion = 1;
    std::uint32_t version{currentVersion}, pid{};
    std::uint64_t serial{}, stamp{};  ///< stamp: writer's GetTickCount64 when written
    Settings settings{};
};

/// One audio endpoint the menu can offer.
struct Device {
    char id[deviceIdBytes]{};
    char name[64]{};  ///< friendly name, UTF-8, may be cut
};

/// Flags of a player in StatusRecord::players and in the server's voiceState records.
enum PlayerFlag : std::uint8_t {
    talking = 1,         ///< audio from this player is arriving (or, for self, being sent)
    operatorMuted = 2,   ///< a server operator muted this player
    selfMuted = 4,       ///< the player has voice off (Mode::off) or no microphone
    microphone = 8,      ///< the player has a working microphone
    /// StatusRecord only: this client is receiving the player's voice now (heardNow), so it is heard here. The
    /// server's talking flag reaches every listener, also those out of earshot; name tags show a microphone on this.
    heard = 16,
    /// From the server, only about the player themselves and only with voiceChannelCapability: their radio key speaks into a
    /// channel now. In StatusRecord::selfFlags too.
    radio = 32,
};

/// How long a speaker counts as heard after its last voice frame arrived (a gap between packets does not blink).
inline constexpr std::uint64_t heardHoldMs = 300;
/// Whether a remote speaker is heard at `now` (ms): its audio is playing here, or a frame arrived in the last
/// heardHoldMs. lastAudio 0: nothing arrived yet.
inline constexpr bool heardNow(bool playing, std::uint64_t lastAudio, std::uint64_t now) {
    return playing || (lastAudio && now >= lastAudio && now - lastAudio < heardHoldMs);
}

/// Client -> menu, HUD and player list.
struct StatusRecord {
    static constexpr auto channelName = L"VoiceStatus";
    static constexpr std::uint32_t currentVersion = 1;
    static constexpr std::size_t maxDevices = 8, maxPlayers = 32;
    struct Player {
        std::uint64_t player{};  ///< the server's player id (welcome.player / tag 3); 0: empty slot
        std::uint64_t entity{};  ///< its character entity, 0 when out of scope
        std::uint8_t flags{};    ///< PlayerFlag
        std::uint8_t level{};    ///< received audio level 0..100 (0 when not in range)
        std::uint16_t distanceDm{};  ///< distance in decimetres when in range
    };
    std::uint32_t version{currentVersion}, pid{};
    std::uint64_t stamp{}, settingsSerial{};  ///< settingsSerial: the last settings serial applied
    std::uint8_t available{};      ///< 1: codec, devices and a server with voice are all available
    std::uint8_t serverVoice{};    ///< 1: the server negotiated voice
    std::uint8_t selfFlags{};      ///< PlayerFlag for this player
    std::uint8_t inputLevel{};     ///< microphone level 0..100, for the menu's meter
    float rangeM{};                ///< the server's hearing range in metres
    Settings settings{};           ///< the settings in effect
    std::uint32_t inputCount{}, outputCount{};
    std::array<Device, maxDevices> inputs{}, outputs{};
    std::array<Player, maxPlayers> players{};
    Device inputInUse{};           ///< the microphone actually recording (empty id: none)
    std::uint8_t inputFallback{};  ///< 1: the chosen microphone is unplugged or refused, inputInUse is another one
    std::uint8_t reserved[7]{};
};

// ---- the settings file (owned by the client) -------------------------------------------------
// One "key=value" per line; unknown keys and bad values are ignored, so an old client reads a
// newer file and the other way round. ptt_ps_mic=0|1 (0.2.43): the PlayStation mic button talks. radio_key (0.2.49): 0 is none.
inline std::string serialize(const Settings &s) {
    std::string out = "# SixM voice settings\nmode=";
    out += modeName(s.mode);
    out += "\nptt_key=" + std::to_string(s.pttKey) + "\nptt_pad=" + std::to_string(s.pttPad) +
           "\nptt_ps_mic=" + (s.psMic() ? "1" : "0") +
           "\nradio_key=" + std::to_string(s.radioKey == noRadioKey ? 0 : s.radioKey) + "\ninput_volume=" + std::to_string(s.inputVolume) +
           "\noutput_volume=" + std::to_string(s.outputVolume) + "\nopen_threshold_db=" + std::to_string(s.openThresholdDb) +
           "\ninput_device=" + s.inputDevice + "\noutput_device=" + s.outputDevice + "\n";
    return out;
}

inline Settings parse(std::string_view text) {
    Settings s;
    auto number = [](std::string_view v, long lo, long hi, long fallback) {
        long n = 0;
        bool neg = !v.empty() && v.front() == '-';
        if (neg) v.remove_prefix(1);
        if (v.empty() || v.size() > 6) return fallback;
        for (char c : v) {
            if (c < '0' || c > '9') return fallback;
            n = n * 10 + (c - '0');
        }
        if (neg) n = -n;
        return n < lo || n > hi ? fallback : n;
    };
    while (!text.empty()) {
        auto end = text.find('\n');
        auto line = text.substr(0, end);
        text = end == text.npos ? std::string_view{} : text.substr(end + 1);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.remove_suffix(1);
        const auto eq = line.find('=');
        if (line.empty() || line.front() == '#' || eq == line.npos) continue;
        const auto key = line.substr(0, eq), value = line.substr(eq + 1);
        if (key == "mode")
            s.mode = value == "off" ? Mode::off : value == "open" ? Mode::open : Mode::pushToTalk;
        else if (key == "ptt_key") s.pttKey = static_cast<std::uint32_t>(number(value, 1, 254, defaultPttKey));
        else if (key == "ptt_pad") s.pttPad = static_cast<std::uint16_t>(number(value, 0, 65535, 0));
        else if (key == "ptt_ps_mic") s.setPsMic(number(value, 0, 1, 0) == 1);
        else if (key == "radio_key") {
            const auto vk = static_cast<std::uint8_t>(number(value, 0, 254, defaultRadioKey));
            s.radioKey = vk ? vk : noRadioKey;
        }
        else if (key == "input_volume") s.inputVolume = static_cast<std::uint8_t>(number(value, 0, 200, 100));
        else if (key == "output_volume") s.outputVolume = static_cast<std::uint8_t>(number(value, 0, 200, 100));
        else if (key == "open_threshold_db") s.openThresholdDb = static_cast<std::int8_t>(number(value, -70, -10, -40));
        else if ((key == "input_device" || key == "output_device") && value.size() < deviceIdBytes) {
            char *target = key == "input_device" ? s.inputDevice : s.outputDevice;
            std::memset(target, 0, deviceIdBytes);
            std::memcpy(target, value.data(), value.size());
        }
    }
    return sanitize(s);
}

// ---- in-process hand-off (CEF overlay local methods, the native menu adapter) ---------------
// A writer calls propose(); the voice engine takes it on its next pass. Thread safe.
class Inbox {
    std::mutex mutex_;
    Settings pending_{};
    std::uint64_t serial_{};

  public:
    void propose(const Settings &s) {
        std::lock_guard lock(mutex_);
        pending_ = sanitize(s);
        ++serial_;
    }
    /// Copies the newest proposal when its serial is newer than `seen`.
    bool take(std::uint64_t &seen, Settings &out) {
        std::lock_guard lock(mutex_);
        if (serial_ <= seen) return false;
        seen = serial_;
        out = pending_;
        return true;
    }
};
inline Inbox &inbox() {
    static Inbox box;
    return box;
}

}  // namespace sixm::voice
