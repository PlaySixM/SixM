#pragma once
// SixM Online multiplayer panel (beside the minimap), session card and key hint: what they show, as plain functions
// of the presentation record's Hud block and the voice status. No game calls and no drawing here (native_hud.hpp
// draws), so the wording and the rules are tested headless (core-tests hud-panel).
#include "../../shared/hud_words.hpp"
#include "../../shared/key_bindings.hpp"
#include "../../shared/presentation_record.hpp"
#include "../../shared/voice_settings.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string>
#include <vector>

namespace sixm::larp::hud {

// ---- ping --------------------------------------------------------------------------------------------------------
/// Signal bars lit for a round trip: 4 under 60 ms, 3 under 100, 2 under 160, 1 above; 0 when unknown.
inline int pingBars(int ms) { return ms < 0 ? 0 : ms < 60 ? 4 : ms < 100 ? 3 : ms < 160 ? 2 : 1; }
enum class Tone { neutral, good, fair, poor, off };
inline Tone pingTone(int ms, std::uint8_t state) {
    if (state == 2) return Tone::poor;  // no reply for a while
    if (ms < 0 || state == 0) return Tone::off;
    return ms < 100 ? Tone::good : ms < 160 ? Tone::fair : Tone::poor;
}
inline std::string pingText(int ms, std::uint8_t state) {
    if (state == 2) return words::word(words::noReply);
    if (ms < 0 || state == 0) return "-- MS";
    return std::to_string(ms > 9999 ? 9999 : ms) + " MS";
}

// ---- cash ----------------------------------------------------------------------------------------------------------
inline std::string money(std::int64_t v) {
    const bool negative = v < 0;
    std::string digits = std::to_string(negative ? -v : v), out;
    for (std::size_t i = 0; i < digits.size(); ++i) {
        if (i && (digits.size() - i) % 3 == 0) out += ',';
        out += digits[i];
    }
    return (negative ? "-$" : "$") + out;
}
/// The cash shown and its "+$X" pop: a rise shows the difference for popMs; rises during a pop add up.
class CashPop {
  public:
    static constexpr std::uint64_t popMs = 3500;
    void update(std::int64_t cash, std::uint64_t now) {
        if (cash < 0) {  // unknown: nothing to compare the next value with
            known_ = false;
            return;
        }
        if (known_ && cash > shown_) {
            amount_ = active(now) ? amount_ + (cash - shown_) : cash - shown_;
            at_ = now;
        }
        known_ = true;
        shown_ = cash;
    }
    bool known() const { return known_; }
    std::int64_t shown() const { return shown_; }
    bool active(std::uint64_t now) const { return at_ && now >= at_ && now - at_ < popMs; }
    std::int64_t amount() const { return amount_; }
    /// 0..1: in over the first 250 ms, out over the last 700 ms.
    float alpha(std::uint64_t now) const {
        if (!active(now)) return 0;
        const float t = float(now - at_);
        if (t < 250) return t / 250.f;
        if (t > popMs - 700) return float(popMs - t) / 700.f;
        return 1;
    }
    /// 0..1 of the way through the pop (the text drifts up as it goes).
    float progress(std::uint64_t now) const { return active(now) ? float(now - at_) / float(popMs) : 0; }

  private:
    bool known_{};
    std::int64_t shown_{}, amount_{};
    std::uint64_t at_{};
};

// ---- clock ---------------------------------------------------------------------------------------------------------
inline std::string clockText(const std::tm &t) {
    char out[8];
    std::snprintf(out, sizeof(out), "%02d:%02d", t.tm_hour % 24, t.tm_min % 60);
    return out;
}
inline std::string dateText(const std::tm &t) {
    static const char *const days[] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
    static const char *const months[] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
    char out[24];
    std::snprintf(out, sizeof(out), "%s %d %s", days[(t.tm_wday % 7 + 7) % 7], t.tm_mday, months[(t.tm_mon % 12 + 12) % 12]);
    return out;
}

// ---- microphone ----------------------------------------------------------------------------------------------------
enum class Mic { hidden, idle, talking, off, muted };
/// From the client's voice status (fresh: written within the last 2 s for this game). Hidden while the server has no
/// voice; slashed when voice is off or there is no microphone; red-slashed when an operator muted this player.
inline Mic micState(const voice::StatusRecord *s) {
    if (!s || !s->serverVoice) return Mic::hidden;
    if (s->selfFlags & voice::operatorMuted) return Mic::muted;
    if (!s->available || s->settings.mode == voice::Mode::off || (s->selfFlags & voice::selfMuted) || !(s->selfFlags & voice::microphone))
        return Mic::off;
    return (s->selfFlags & voice::talking) ? Mic::talking : Mic::idle;
}
/// The words under the microphone: how this player talks now.
inline std::string micCaption(Mic m, const voice::StatusRecord *s) {
    switch (m) {
    case Mic::talking: return words::word(words::micTalking);
    case Mic::muted: return words::word(words::micMuted);
    case Mic::off: return s && !s->available ? words::word(words::micNone) : words::word(words::micOff);
    case Mic::idle:
        if (s && s->settings.mode == voice::Mode::open) return words::word(words::micOpen);
        return s ? words::word(words::micHold, "{key}", keys::name(s->settings.pttKey)) : std::string(words::word(words::micVoice));
    default: return {};
    }
}

// ---- lobby status (above the panel) --------------------------------------------------------------------------------------
// link = client::Link + 1 (presentation_record.hpp Hud::link).
enum Link : std::uint8_t { none = 0, connecting, authenticating, loadingCharacter, synchronisingWorld, spawning, connected, reconnecting, disconnected, failed };
struct Card {
    bool shown{};
    Tone tone{Tone::neutral};  ///< fair: on the way in; good: in; poor: failed; off: left
    bool busy{};               ///< draw the progress pulse
    bool live{};               ///< connected: the player count shows
    bool explain{};            ///< the detail line shows while busy too (r3 review fix 5: a connection problem)
    std::string server;        ///< the server's name ("SixM Online" when it gave none)
    std::string title, detail; ///< the state; why it failed or ended
};
inline std::string text(const char *field, std::size_t size) {
    std::size_t n = 0;
    while (n < size && field[n]) ++n;
    return std::string(field, n);
}
/// The lobby status for a state: shown from connecting to a failure or the end, and all the while connected.
/// The clock, cash and the bar of a live session go together: with the player in the world and the screen not black or
/// fading out. What a bar says while joining, reconnecting or after a loss stays, on a black screen too.
constexpr bool onScreen(bool live, bool inWorld, bool dark) noexcept { return !live || (inWorld && !dark); }
inline Card card(const PresentationRecord::Hud &h) {
    Card c;
    const std::string server = text(h.server, sizeof(h.server));
    c.server = server.empty() ? std::string("SixM Online") : server;
    const std::string message = words::said(text(h.message, sizeof(h.message)));
    switch (h.link) {
    case connecting: c.title = words::word(words::linkConnecting); break;
    case authenticating: c.title = words::word(words::linkSignIn); break;
    case loadingCharacter:
        c.title = words::word(words::linkCharacter);
        c.detail = message;
        c.explain = !message.empty();
        break;
    case synchronisingWorld: c.title = words::word(words::linkJoining); c.detail = message; c.explain = !message.empty(); break;
    case spawning: c.title = words::word(words::linkEntering); c.detail = message; c.explain = !message.empty(); break;
    case reconnecting:  // r3 review fix 5: connected, but nothing heard from the server for a few seconds
        c.title = words::word(words::linkAgain);
        c.detail = message.empty() ? std::string(words::word(words::linkAgainWhy)) : message;
        c.explain = true;
        break;
    case connected:
        c.shown = true;
        c.live = true;
        c.tone = Tone::good;
        c.title = words::word(words::linkConnected);
        return c;
    case failed:
        c.shown = true;
        c.tone = Tone::poor;
        c.title = h.wasConnected ? words::word(words::linkLost) : words::word(words::linkFailed);
        c.detail = message.empty() ? std::string(words::word(words::linkLostWhy)) : message;
        return c;
    case disconnected:
        c.shown = true;
        c.tone = Tone::off;
        c.title = words::word(words::linkLeft);
        c.detail = message;
        return c;
    default: return c;
    }
    c.shown = true;
    c.tone = Tone::fair;
    c.busy = true;
    return c;
}

// ---- key hint ------------------------------------------------------------------------------------------------------
inline constexpr std::uint64_t hintMs = 12000;
struct Hint { std::string key, label; };
/// "x / y" players, or "--" before the server says.
inline std::string playersText(std::int32_t players, std::int32_t capacity) {
    if (players < 0) return "--";
    return capacity > 0 ? std::to_string(players) + "/" + std::to_string(capacity) : std::to_string(players);
}
/// "F8 SixM Menu · Y Chat · PgUp Players · N Push to talk", with the bindings in effect. Push to talk shows while
/// voice is on in push-to-talk mode.
inline std::vector<Hint> hints(const PresentationRecord::Hud &h, const voice::StatusRecord *v) {
    std::vector<Hint> out{{keys::name(keys::menuKey), words::word(words::hintMenu)}};
    if (h.chatKey) out.push_back({keys::name(h.chatKey), words::word(words::hintChat)});
    if (h.playersKey) out.push_back({keys::name(h.playersKey), words::word(words::hintPlayers)});
    if (v && v->serverVoice && v->settings.mode == voice::Mode::pushToTalk && v->settings.pttKey)
        out.push_back({keys::name(v->settings.pttKey), words::word(words::hintTalk)});
    return out;
}
inline bool hintShown(const PresentationRecord::Hud &h, std::uint64_t now) {
    return h.link == connected && h.hintAt && now >= h.hintAt && now - h.hintAt < hintMs;
}

// ---- player name tags ----------------------------------------------------------------------------------------------
/// Whether this player is heard talking here now (voice::heard: their audio arrived in the last 300 ms), from the voice
/// status's player list, found by the server's player id or else by the character entity (either may be 0: unknown).
/// Someone talking out of earshot is not shown.
inline bool speaking(const voice::StatusRecord *s, std::uint64_t player, std::uint64_t entity) {
    if (!s || (!player && !entity)) return false;
    for (const auto &p : s->players)
        if (p.player && ((player && p.player == player) || (entity && p.entity == entity))) return (p.flags & voice::heard) != 0;
    return false;
}
/// A name tag's text size (fraction of the window height): 0.021 up close, smaller with distance, never under 0.013
/// nor under 10 pixels (pixelH: one pixel as a fraction of the height).
inline float tagTextSize(double metres, float pixelH) {
    const float bySize = metres >= 0 ? 0.022f - float(metres) * 0.0003f : 0.021f;
    return std::max({0.013f, 10.f * pixelH, std::min(0.021f, bySize)});
}

}  // namespace sixm::larp::hud
