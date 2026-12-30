#pragma once
// F8 > Online > Leave and Quit Game while the game closes (adapters/larp/quit_plan.hpp): what the row shows, what the
// player is told and when, and that the same row stops it. Pure logic (tests/menu_tests.cpp).
#include "../larp/quit_plan.hpp"

namespace sixm::menu {

class QuitRow {
  public:
    static constexpr std::uint64_t repeatMs = 8000;  ///< the notice goes away after 4.5 s; the wait can be a minute
    static constexpr std::uint64_t silentMs = 6000;  ///< the game module never answered (it takes a request for 5 s)

    /// The request with this serial was sent.
    void asked(std::uint64_t serial, std::uint64_t now) {
        serial_ = serial, askedAt_ = now, saidAt_ = 0;
        hold_ = larp::quit::Hold::none;
        answered_ = false;
    }
    /// The game is closing: the row stops it now.
    [[nodiscard]] bool closing() const { return serial_ != 0; }

    /// A few times a second. `s`: the game module's state, null when there is none. The sentence to show now, or null.
    const char *tick(const larp::quit::QuitState *s, std::uint64_t now) {
        using larp::quit::Phase;
        if (!serial_) return nullptr;
        if (!s || s->serial < serial_ || s->phase == Phase::none) {
            if (answered_ || now - askedAt_ < silentMs) return nullptr;
            serial_ = 0;
            return "The game can't be closed from here: use the pause menu";
        }
        answered_ = true;
        const bool changed = s->hold != hold_;
        hold_ = s->hold;
        if (s->phase == Phase::cancelled) {
            serial_ = 0;
            return "The game stays open";
        }
        if (s->phase == Phase::gaveUp) {
            serial_ = 0;
            return gaveUp(hold_);
        }
        if (s->phase == Phase::closed) return nullptr;
        if (saidAt_ && now - saidAt_ < repeatMs && !(changed && player(hold_))) return nullptr;
        saidAt_ = now ? now : 1;
        return waiting(hold_);
    }

    /// The row's value while it closes.
    [[nodiscard]] const char *value() const {
        using larp::quit::Hold;
        if (!serial_) return "";
        switch (hold_) {
        case Hold::vehicle: return "get out of the vehicle, press to stop";
        case Hold::down: return "waiting until you're up, press to stop";
        case Hold::cutscene: return "waiting for the cutscene, press to stop";
        case Hold::loading: return "waiting for the game to load, press to stop";
        default: return "closing, press to stop";
        }
    }

  private:
    static bool player(larp::quit::Hold h) { return h != larp::quit::Hold::none; }
    static const char *waiting(larp::quit::Hold h) {
        using larp::quit::Hold;
        switch (h) {
        case Hold::vehicle: return "Get out of the vehicle: then your own character comes back and the game closes";
        case Hold::down: return "The game closes once you're back on your feet";
        case Hold::cutscene: return "The game closes after this cutscene";
        case Hold::loading: return "The game closes once it has loaded";
        default: return "The game is closing: your own character and cash come back first. The same row stops it";
        }
    }
    static const char *gaveUp(larp::quit::Hold h) {
        using larp::quit::Hold;
        switch (h) {
        case Hold::vehicle: return "The game stays open: you were in a vehicle. Get out and press Leave and Quit Game again";
        case Hold::down: return "The game stays open: you were down. Press Leave and Quit Game again once you're up";
        case Hold::cutscene: return "The game stays open: a cutscene was playing. Press Leave and Quit Game again after it";
        default: return "The game stays open: not everything of yours is back yet. Try Leave and Quit Game again in a minute";
        }
    }
    std::uint64_t serial_{}, askedAt_{}, saidAt_{};
    larp::quit::Hold hold_{};
    bool answered_{};
};

}  // namespace sixm::menu
