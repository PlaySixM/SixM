#pragma once
// Proximity voice in the client loop (docs/VOICE.md): owns the engine and the audio backend,
// reads push-to-talk (key, XInput pad combination, the DualSense mic button) and the radio key, applies settings
// (file, in-process inbox, the game's settings record), sends the engine's records through the
// session and publishes the voice state for the HUD, the menu and the player list. Everything
// here runs on the client loop's thread (the mic button has a reader thread of its own).
#include "shared/service.hpp"
#include "adapters/mock/audio.hpp"
#include "client/session.hpp"
#include "client/voice/engine.hpp"
#include "client/voice/flight_audio.hpp"
#include "client/voice/rocket_audio.hpp"
#include "client/voice/hover_audio.hpp"
#include "shared/hoverbike.hpp"
#include "client/voice/sounds.hpp"
#include "shared/json.hpp"
#include "shared/talk_key.hpp"
#include "shared/voice_settings.hpp"
#ifdef _WIN32
#include "adapters/wasapi/audio.hpp"
#include "client/voice/ps_mic.hpp"
#include <windows.h>
#include <xinput.h>
#endif
#ifdef SIXM_LARP_EXTENSION
#include "adapters/larp/observation_channel.hpp"
#endif

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>

namespace sixm::voice {

struct LinkOptions {
    std::string backend = "wasapi";      ///< wasapi | mock
    double toneHz{};                     ///< mock: the microphone's tone (0: silence)
    std::vector<double> listen;          ///< mock: tones the speakers measure
    std::optional<Mode> mode;            ///< overrides the settings file (tests)
    bool radio{};                        ///< mock: the radio key is held all the time
    std::filesystem::path settingsFile;  ///< empty: %LOCALAPPDATA%\SixM\voice.cfg
    unsigned gamePid{};                  ///< push-to-talk only while this process is in front; records for its menu
};

inline std::filesystem::path defaultSettingsFile() {
#ifdef _WIN32
    if (const char *local = std::getenv("LOCALAPPDATA"); local && *local) return std::filesystem::path(local) / SIXM_SERVICE_FOLDER / "voice.cfg";
#endif
    return "voice.cfg";
}

class Link {
  public:
    explicit Link(LinkOptions options) : options_(std::move(options)) {
        if (options_.settingsFile.empty()) options_.settingsFile = defaultSettingsFile();
        Settings s;
        if (std::ifstream in(options_.settingsFile, std::ios::binary); in) {
            std::stringstream text;
            text << in.rdbuf();
            if (text.str().size() <= 4096) s = parse(text.str());
        }
        if (options_.mode) s.mode = *options_.mode;
        engine_.configure(s);
#ifdef SIXM_LARP_EXTENSION
        if (options_.gamePid) {
            settingsChannel_.open(options_.gamePid, true);
            statusChannel_.open(options_.gamePid, true);
        }
#endif
    }
    ~Link() {
        if (backend_) backend_->stop();
    }
    Engine &engine() { return engine_; }
    /// Server sounds (client/voice/sounds.hpp) mixed into the same output; set before the session starts.
    void setSounds(Sounds *sounds) { sounds_ = sounds; }
    MockAudio *mock() { return mock_; }

    void received(const Message &m, Id now) { engine_.received(m, now); }

    /// The player types text (the chat box, a page, a text box of the F8 menu): their letters are no talk keys.
    void setTyping(bool typing) { typing_ = typing; }

    /// Every loop pass. Returns true when what the HUD shows changed (hudJson()).
    bool tick(Id now, ClientSession &session) {
        if (!session.active()) return false;
        if (!started_) start(session);
        if (options_.gamePid && now >= nextFlight_) {
            nextFlight_ = now + 40;
            updateFlight(session);
        }
        if (lastTick_) maxGap_ = std::max(maxGap_, now - lastTick_);
        if (lastTick_ && now - lastTick_ > 500) std::cout << "{\"event\":\"voice_gap\",\"ms\":" << now - lastTick_ << ",\"since_join_ms\":" << now - session.joined << "}\n";
        lastTick_ = now;
        if (backend_) backend_->pump(now);
        engine_.setPushToTalk(pushToTalkHeld(now));
        engine_.setRadio(radioHeld());
        for (auto &m : engine_.takeOutgoing()) {
            const bool end = (m.voiceFlags & voiceEnd) != 0, radio = (m.voiceFlags & voiceRadio) != 0;
            if (!session.sendVoice(std::move(m))) ++unsent_;
            if (!transmitting_) {
                transmitting_ = true;
                std::cout << "{\"event\":\"voice_tx\",\"talking\":true" << (radio ? ",\"radio\":true" : "") << "}\n";
            }
            if (end) {
                transmitting_ = false;
                std::cout << "{\"event\":\"voice_tx\",\"talking\":false}\n";
            }
        }
        if (Message self; engine_.selfStateChanged(self)) session.sendVoice(self);
        if (now < nextSlow_) return false;
        nextSlow_ = now + 100;
        applySettings(session);
        reportPsMic();
        const auto snap = engine_.snapshot(now);
        publishRecord(snap, now);
        for (const auto &p : snap.players) {
            const bool talking = (p.flags & voice::talking) && p.inRange;
            auto &was = heard_[p.player];
            if (talking != was) {
                was = talking;
                std::cout << "{\"event\":\"voice_rx\",\"player\":" << p.player << ",\"talking\":" << (talking ? "true" : "false")
                          << ",\"distance_m\":" << p.distance << "}\n";
            }
        }
        auto json = makeJson(snap);
        if (json == hud_) return false;
        hud_ = std::move(json);
        return true;
    }
    /// The "voice" member of the session status (client/session_status.hpp) for the HUD.
    const std::string &hudJson() const { return hud_; }
    /// The settings in effect (the push-to-talk key for the key bindings' conflict check).
    voice::Settings settings() const { return engine_.settings(); }

    void report(Id now) const {
        const auto s = engine_.snapshot(now);
        std::cout << "{\"event\":\"voice_stats\",\"backend\":\"" << (backend_ ? backend_->name() : std::string("none"))
                  << "\",\"negotiated\":" << (s.network ? "true" : "false") << ",\"microphone\":" << (s.microphone ? "true" : "false")
                  << ",\"captured\":" << s.stats.captured << ",\"encoded\":" << s.stats.encoded << ",\"sent\":" << s.stats.sent
                  << ",\"unsent\":" << unsent_ << ",\"received\":" << s.stats.received << ",\"decoded\":" << s.stats.decoded
                  << ",\"concealed\":" << s.stats.concealed << ",\"late\":" << s.stats.late << ",\"overflow\":" << s.stats.overflow
                  << ",\"invalid\":" << s.stats.invalid << ",\"dropped_outgoing\":" << s.stats.droppedOutgoing
                  << ",\"max_loop_gap_ms\":" << maxGap_ << "}\n";
        if (mock_) {
            const auto a = mock_->analysis();
            std::cout << "{\"event\":\"voice_audio\",\"seconds\":" << a.seconds << ",\"loud_seconds\":" << a.loudSeconds << ",\"rms\":" << a.rms
                      << ",\"pan\":" << a.pan << ",\"tones\":[";
            for (size_t i = 0; i < a.toneRms.size(); ++i)
                std::cout << (i ? "," : "") << "{\"hz\":" << options_.listen[i] << ",\"rms\":" << a.toneRms[i] << "}";
            std::cout << "]}\n";
        }
    }

    /// A hoverbike rocket left (`blast` false) or went off, `x, y, z` in the world, or the offset from vehicle `on`.
    void rocket(const ClientSession &session, bool blast, Id on, double x, double y, double z) {
        if (!options_.gamePid || !session.haveSelf) return;
        if (on && session.vehicles)
            for (const auto &[id, car] : session.vehicles->visible())
                if (id == on) { x += car.shown.pose.x, y += car.shown.pose.y, z += car.shown.pose.z, on = 0; break; }
        if (on) return;  // a vehicle this client does not have: too far to hear
        const auto s = RocketAudio::heard(blast, x, y, z, session.selfPose(), engine_.settings().outputVolume / 100.f);
        rockets_.play(s);
        if (s.gain > 0) openForSound();
    }
    /// Flares left a hoverbike at `x, y, z`.
    void flares(const ClientSession &session, double x, double y, double z) {
        if (options_.gamePid && session.haveSelf) small(HoverAudio::Kind::flares, session, x, y, z);
    }

  private:
    void openForSound() {
        if (flightOutput_ || negotiated_ || soundsOn_) return;
        flightOutput_ = true;
        openDevices();
    }
    void small(HoverAudio::Kind kind, const ClientSession &session, double x, double y, double z) {
        const auto s = HoverAudio::heard(kind, x, y, z, session.selfPose(), engine_.settings().outputVolume / 100.f);
        hover_.play(s);
        if (s.gain > 0) openForSound();
    }
    /// The blades of every Skyhook in sight: heard when they start to move, never for one that just came into sight.
    void updateBlades(const ClientSession &session) {
        std::map<Id, bool> now;
        if (session.vehicles && session.haveSelf && options_.gamePid)
            for (const auto &[id, car] : session.vehicles->visible()) {
                if (!car.handle || car.samples.empty() || (!car.hoverGrant && !car.shown.hasHover)) continue;
                const bool out = car.shown.hasHover && (hover::State::unpack(car.shown.hover).flags & hover::State::blades);
                now[id] = out;
                if (const auto was = blades_.find(id); was != blades_.end() && was->second != out)
                    small(out ? HoverAudio::Kind::bladesOut : HoverAudio::Kind::bladesIn, session, car.shown.pose.x, car.shown.pose.y, car.shown.pose.z);
            }
        blades_ = std::move(now);
    }
    void updateFlight(const ClientSession &session) {
        updateBlades(session);
        FlightAudio::Frame frame;
        frame.volume = engine_.settings().outputVolume / 100.f;
        if (session.vehicles && frame.volume > 0) {
            const auto listener = session.selfPose();
            for (const auto &[id, car] : session.vehicles->visible()) {
                if (!car.handle || !car.shown.flying || car.samples.empty()) continue;
                if (car.controlling && (!car.flightSpeed || !car.sent)) continue;
                frame.add(id, car.controlling ? car.sentAt : car.samples.back().tick, car.modelKey,
                          car.shown, car.controlling, session.haveSelf ? &listener : nullptr);
            }
        }
        flight_.publish(frame);
        // A server without voice or streamed audio has no device yet. Open
        // output only on first audible flight, never in order to capture.
        if (frame.count) openForSound();
    }
    void start(ClientSession &session) {
        started_ = true;
        engine_.setNetwork(session.voice(), session.welcome.player);
        negotiated_ = session.voice();
        soundsOn_ = sounds_ && (session.welcome.caps & streamSoundCapability);
        openDevices();
        updatePsMic();
    }
    // The DualSense mic button is read (a HID reader thread) only while it can talk: voice on a server with voice,
    // push-to-talk, ptt_ps_mic on. Otherwise no thread and no device open.
    void updatePsMic() {
#ifdef _WIN32
        const auto s = engine_.settings();
        const bool want = started_ && negotiated_ && options_.backend != "mock" && s.mode == Mode::pushToTalk && s.psMic();
        if (want) psMic_.start();
        else if (psMic_.running()) psMic_.stop();
#endif
    }
    // Says when the mic button's pads change (how many are read, hidden or held by another program, or Bluetooth pads
    // sending the simple report that has no mic bit yet).
    void reportPsMic() {
#ifdef _WIN32
        const auto st = psMic_.status();
        if (st.pads == psMicSeen_.pads && st.blocked == psMicSeen_.blocked && st.simple == psMicSeen_.simple) return;
        psMicSeen_ = st;
        std::cout << "{\"event\":\"voice_ps_mic\",\"pads\":" << st.pads << ",\"blocked\":" << st.blocked
                  << ",\"simple\":" << (st.simple ? "true" : "false") << "}\n";
#endif
    }
    void openDevices() {
        if (backend_) backend_->stop();
        const auto s = engine_.settings();
        const auto plan = devicePlan(negotiated_, soundsOn_ || flightOutput_, s.mode != Mode::off);
        if (!plan.playback) {
            std::cout << "{\"event\":\"voice_ready\",\"negotiated\":false}\n";
            return;
        }
        const auto negotiated = negotiated_ ? "true" : "false";
        if (options_.backend == "mock") {
            auto m = std::make_unique<MockAudio>(options_.toneHz, 0.3f, options_.listen);
            mock_ = m.get();
            backend_ = std::move(m);
        }
#ifdef _WIN32
        else if (!backend_ || backend_->name() != "wasapi")
            backend_ = makeWasapiAudio();
#endif
        if (!backend_) {
            std::cout << "{\"event\":\"voice_ready\",\"negotiated\":" << negotiated << ",\"ok\":false,\"error\":\"no audio backend\"}\n";
            return;
        }
        const bool ok = backend_->start(s.inputDevice, s.outputDevice,
                                        plan.capture ? AudioBackend::Capture([this](const float *p, size_t n) { engine_.captured(p, n); }) : AudioBackend::Capture{},
                                        [this](float *p, size_t n) {
                                            engine_.render(p, n);
                                            if (soundsOn_) sounds_->render(p, n);
                                            if (options_.gamePid) flight_.render(p, n), rockets_.render(p, n), hover_.render(p, n);
                                        });
        engine_.setMicrophone(ok && backend_->hasInput());
        inputs_ = backend_->inputs();
        outputs_ = backend_->outputs();
        // The chosen microphone is unplugged or refused: the backend recorded from another one. Said in the log and on
        // the voice page (StatusRecord inputInUse / inputFallback), never silently.
        inputInUse_ = ok && backend_->hasInput() ? backend_->openedInput() : AudioDevice{};
        inputFallback_ = s.inputDevice[0] && !inputInUse_.id.empty() && inputInUse_.id != s.inputDevice;
        std::cout << "{\"event\":\"voice_ready\",\"negotiated\":" << negotiated << ",\"ok\":" << (ok ? "true" : "false") << ",\"backend\":\"" << backend_->name()
                  << "\",\"microphone\":" << (ok && backend_->hasInput() ? "true" : "false") << ",\"mode\":\"" << modeName(s.mode)
                  << "\",\"input\":\"" << jsonEscape(inputInUse_.name) << "\",\"input_fallback\":" << (inputFallback_ ? "true" : "false")
                  << ",\"error\":\"" << jsonEscape(backend_->error()) << "\"}\n";
    }

#ifdef _WIN32
    /// Only while the game (or this overlay above it) has the keyboard.
    bool keyboardOurs() const {
        if (!options_.gamePid) return true;
        DWORD pid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        return pid == options_.gamePid || pid == GetCurrentProcessId();
    }
#endif
    bool radioHeld() {
        if (options_.backend == "mock") return options_.radio;
#ifdef _WIN32
        const auto settings = engine_.settings();
        return settings.radioKey && settings.radioKey != noRadioKey && settings.radioKey != settings.pttKey &&
               radioTalk_.update(keyboardOurs() && (GetAsyncKeyState(settings.radioKey) & 0x8000), typing_, settings.radioKey);
#else
        return false;
#endif
    }
    bool pushToTalkHeld(Id now) {
#ifdef _WIN32
        if (options_.backend == "mock") return false;
        const auto settings = engine_.settings();
        const bool ours = keyboardOurs();
        if (keyTalk_.update(ours && (GetAsyncKeyState(static_cast<int>(settings.pttKey)) & 0x8000), typing_, settings.pttKey)) return true;
        if (!ours) return false;
        if (settings.psMic() && psMic_.held()) return true;
        if (!settings.pttPad) return false;
        if (now >= nextPadPoll_) {  // controllers every 20 ms: polling an absent one is slow
            nextPadPoll_ = now + 20;
            padHeld_ = false;
            for (DWORD pad = 0; pad < XUSER_MAX_COUNT && !padHeld_; ++pad) {  // a combination: all its buttons held
                XINPUT_STATE state{};
                padHeld_ = XInputGetState(pad, &state) == ERROR_SUCCESS && (state.Gamepad.wButtons & settings.pttPad) == settings.pttPad;
            }
        }
        return padHeld_;
#else
        (void)now;
        return false;
#endif
    }

    void applySettings(ClientSession &) {
        Settings next;
        bool changed = inbox().take(inboxSeen_, next);
#ifdef SIXM_LARP_EXTENSION
        SettingsRecord record;
        if (settingsChannel_.transfer(record, false) && record.version == SettingsRecord::currentVersion &&
            record.pid == options_.gamePid && record.serial > recordSeen_) {
            recordSeen_ = record.serial;
            next = sanitize(record.settings);
            changed = true;
        }
#endif
        if (!changed) return;
        const auto before = engine_.settings();
        next = keepExtras(next, before);  // an older F8 menu doesn't know ptt_ps_mic and radio_key: they stay as they are
        if (next == before) return;
        engine_.configure(next);
        std::error_code ec;
        std::filesystem::create_directories(options_.settingsFile.parent_path(), ec);
        std::ofstream(options_.settingsFile, std::ios::binary | std::ios::trunc) << serialize(next);
        std::cout << "{\"event\":\"voice_settings\",\"mode\":\"" << modeName(next.mode) << "\",\"ptt_key\":" << next.pttKey << ",\"ptt_pad\":" << next.pttPad
                  << ",\"ptt_ps_mic\":" << (next.psMic() ? "true" : "false") << ",\"radio_key\":" << (next.radioKey == noRadioKey ? 0 : next.radioKey) << "}\n";
        // A new device or turning the microphone on or off reopens the devices.
        if (std::string_view(next.inputDevice) != before.inputDevice || std::string_view(next.outputDevice) != before.outputDevice ||
            (next.mode == Mode::off) != (before.mode == Mode::off))
            openDevices();
        updatePsMic();
    }

    void publishRecord([[maybe_unused]] const EngineSnapshot &s, [[maybe_unused]] Id now) {
#ifdef SIXM_LARP_EXTENSION
        if (!options_.gamePid) return;
        StatusRecord r;
        r.pid = options_.gamePid;
        r.stamp = GetTickCount64();
        r.settingsSerial = recordSeen_;
        r.serverVoice = s.network;
        r.available = s.network && backend_ != nullptr;
        r.selfFlags = s.selfFlags;
        r.inputLevel = s.inputLevel;
        r.rangeM = s.rangeM;
        r.settings = s.settings;
        auto copy = [](char *to, size_t n, const std::string &from) { std::memcpy(to, from.data(), std::min(n - 1, from.size())); };
        for (const auto &d : inputs_) {
            if (r.inputCount == StatusRecord::maxDevices) break;
            copy(r.inputs[r.inputCount].id, deviceIdBytes, d.id);
            copy(r.inputs[r.inputCount++].name, 64, d.name);
        }
        for (const auto &d : outputs_) {
            if (r.outputCount == StatusRecord::maxDevices) break;
            copy(r.outputs[r.outputCount].id, deviceIdBytes, d.id);
            copy(r.outputs[r.outputCount++].name, 64, d.name);
        }
        copy(r.inputInUse.id, deviceIdBytes, inputInUse_.id);
        copy(r.inputInUse.name, 64, inputInUse_.name);
        r.inputFallback = inputFallback_ ? 1 : 0;
        size_t i = 0;
        for (const auto &p : s.players) {
            if (i == StatusRecord::maxPlayers) break;
            r.players[i++] = {p.player, p.entity, p.flags, p.level, static_cast<std::uint16_t>(std::min(6553.f, p.distance) * 10)};
        }
        statusChannel_.transfer(r, true);
#endif
    }

    static std::string makeJson(const EngineSnapshot &s) {
        std::string speaking;
        for (const auto &p : s.players)
            if ((p.flags & talking) && p.inRange) speaking += (speaking.empty() ? "" : ",") + std::string("\"") + std::to_string(p.player) + "\"";
        std::string muted;
        for (const auto &p : s.players)
            if (p.flags & operatorMuted) muted += (muted.empty() ? "" : ",") + std::string("\"") + std::to_string(p.player) + "\"";
        return std::string("{\"available\":") + (s.network ? "true" : "false") + ",\"mode\":\"" + modeName(s.settings.mode) +
               "\",\"ptt_key\":" + std::to_string(s.settings.pttKey) + ",\"ptt_pad\":" + std::to_string(s.settings.pttPad) +
               ",\"ptt_ps_mic\":" + (s.settings.psMic() ? "true" : "false") + ",\"microphone\":" + (s.microphone ? "true" : "false") +
               ",\"talking\":" + (s.transmitting ? "true" : "false") + ",\"muted\":" + ((s.selfFlags & operatorMuted) ? "true" : "false") +
               ",\"radio_key\":" + std::to_string(s.settings.radioKey == noRadioKey ? 0 : s.settings.radioKey) +
               ",\"radio\":" + ((s.selfFlags & radio) ? "true" : "false") + ",\"radio_talking\":" + (s.onRadio ? "true" : "false") +
               ",\"range_m\":" + std::to_string(static_cast<int>(s.rangeM)) + ",\"speaking\":[" + speaking + "],\"muted_players\":[" + muted + "]}";
    }

    LinkOptions options_;
    Engine engine_;
    FlightAudio flight_;
    RocketAudio rockets_;
    HoverAudio hover_;
    std::map<Id, bool> blades_;  ///< each Skyhook in sight: out
    Id nextFlight_{};
    bool flightOutput_{};
    std::unique_ptr<AudioBackend> backend_;
    MockAudio *mock_{};
    std::vector<AudioDevice> inputs_, outputs_;
    AudioDevice inputInUse_;
    bool inputFallback_{};
    bool started_{}, transmitting_{}, negotiated_{};
    Sounds *sounds_{};             // server sounds mixed into the output (stream content)
    bool soundsOn_{};
    Id nextSlow_{}, unsent_{}, lastTick_{}, maxGap_{}, nextPadPoll_{};
    bool padHeld_{}, typing_{};
    TalkKey keyTalk_, radioTalk_;
    std::uint64_t inboxSeen_{}, recordSeen_{};
    std::map<Id, bool> heard_;
    std::string hud_;
#ifdef _WIN32
    ps_mic::Reader psMic_;  // its thread touches nothing else of the link
    ps_mic::Status psMicSeen_{};
#endif
#ifdef SIXM_LARP_EXTENSION
    larp::RecordChannel<SettingsRecord> settingsChannel_;
    larp::RecordChannel<StatusRecord> statusChannel_;
#endif
};

}  // namespace sixm::voice
