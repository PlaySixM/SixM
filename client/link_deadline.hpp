#pragma once
// How long the client waits for the server (0.2.43 test: two games at 6 fps, the second game unfocused and
// paused). The session's deadline used to start at the connect with 5 s, and the welcome and baseline records did not
// move it: a client whose start (game adapter, voice, CEF) took longer than 5 s read the server's welcome after the
// deadline and stopped with "connection closed or timed out" although the server had answered (the UI only said
// "world lost": the paused game rendered no frames). Now:
//   * joining (before the server's ready): every server record moves the deadline joinMs (60 s) ahead, and the main
//     loop's start (restart) does too, so the client's own slow start never counts against the server;
//   * joined: each record that proves the session alive moves it liveMs ahead: 60 s, as the server waits for a client
//     (real-PC audit: a Wi-Fi blip of 5 s ended the session). The client keeps the server's clock going with its
//     intents (every input interval) and a gameplay client pings every 2 s, whose results count as records.
//   * 0.2.43 r3 review fix 5: 60 s of silence with nothing on screen. Joined and nothing heard for problemMs (5 s): the
//     player is told "connection problem, reconnecting" (troubled(): the HUD card, client/hud_link.hpp) until a record
//     comes; the session itself still ends only at liveMs, and nothing else (gameplay, the leave routine) changes.
// Pure: tests in core-tests (link-deadline).
#include "shared/types.hpp"
#include <algorithm>

namespace sixm::client {

class LinkDeadline {
  public:
    static constexpr Id joinMs = 60000, liveMs = 60000;  // the server's own idle limit is 60 s (server/main.cpp)
    static constexpr Id problemMs = 5000;  ///< joined and silent this long: shown as a connection problem
    explicit LinkDeadline(Id started) : at_(started + joinMs) {}
    /// The main loop starts (after the client's slow start): the join's wait begins now.
    void restart(Id now, bool joined) {
        at_ = (std::max)(at_, now + (joined ? liveMs : joinMs));
        if (joined) heardAt_ = (std::max)(heardAt_, now), heardJoined_ = true;  // the client's own pause is not the server's
    }
    /// A server record arrived. `alive`: one of the records that keep a joined session alive (always true while joining).
    void heard(Id now, bool joined, bool alive = true) {
        if (!joined) at_ = (std::max)(at_, now + joinMs);
        else if (alive) at_ = now + liveMs, heardAt_ = now, heardJoined_ = true;
    }
    bool passed(Id now) const { return now >= at_; }
    /// Joined, nothing heard for problemMs and not ended yet: a connection problem to show (r3 review fix 5).
    bool troubled(Id now) const { return heardJoined_ && now >= heardAt_ + problemMs && !passed(now); }
    /// How long a joined session has heard nothing (0 before the first record of the joined session).
    Id silentMs(Id now) const { return heardJoined_ && now > heardAt_ ? now - heardAt_ : 0; }
    Id at() const { return at_; }

  private:
    Id at_;
    Id heardAt_{};
    bool heardJoined_{};
};

}  // namespace sixm::client
