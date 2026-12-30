#pragma once
// 0.2.47: a placement is done when the player was read at the place, not when the setter returned.
//
// Twelve joins in the saved module logs up to 12-24: on the first load of a game run the setter returned and the player was
// still at the story's opening spot, in the opening's action, when it came 0 to 680 ms after the body could be read (7 of
// 7). It took from 1.4 s on (5 of 5), also with the gameplay camera still off. The module answered "done" all the same, the
// client asked again 5 to 6 s later. Now the module looks, sets again after retryMs, and answers when it is true.
//
// Pure rules, and the order of a far placement's steps (FarSteps); SharedSpawn (vicehook_callback.cpp) makes the calls.
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace sixm::larp {

/// A player, metres from the place.
struct FromPlace {
    double x{}, y{}, z{};
    double flat() const { return std::hypot(x, y); }
    bool there() const { return flat() <= 2 && std::abs(z) <= 3; }
};
/// Away from the place, and yet put there: nearer to it than to where they stood before the setter. Somebody standing eight
/// metres from their door has not come home, however near that is.
inline bool leftFor(FromPlace at, FromPlace stood) {
    return stood.there() || std::hypot(at.x, at.y, at.z) < std::hypot(at.x - stood.x, at.y - stood.y, at.z - stood.z);
}

class PlaceReadback {
  public:
    static constexpr std::uint64_t retryMs = 250, slowRetryMs = 1000, slowAfterMs = 4000;
    static constexpr std::uint64_t confirmMs = 100;  ///< there in two readings this far apart: what puts the player back does it by the next one
    /// A player who runs on from the place, first read some time after the setter (3 pictures a second: a third of a second
    /// or two), was put there all the same (leftFor). Only the first look after a setter, and the one that confirms it.
    static constexpr double nearM = 2, nearUpM = 3, runMps = 10, fallMps = 5, farthestM = 12, farthestUpM = 8;
    enum class Step { set, wait, done };

    /// The setter returned. `sequence`, `stood`: the newest reading, taken before it.
    void submitted(std::uint64_t now, std::uint64_t sequence, FromPlace stood) {
        if (!tries_++) firstAt_ = now;
        stood_ = stood;
        setAt_ = now, seen_ = sequence, nearFrom_ = 0, looked_ = due_ = false;
    }
    /// The player was moved by something else (the hold over a place that loads): it needs a setter again.
    void again() { due_ = true, nearFrom_ = 0; }
    /// The newest reading of the player.
    Step step(std::uint64_t now, std::uint64_t sequence, FromPlace at) {
        missed_ = putBack_ = false;
        if (!tries_ || due_) return Step::set;
        if (sequence > seen_) {
            seen_ = sequence;
            off_ = at.flat();
            const double seconds = double(now - setAt_) / 1000;
            const bool ranOn = (!looked_ || nearFrom_) && off_ <= std::min(farthestM, nearM + runMps * seconds) &&
                               std::abs(at.z) <= std::min(farthestUpM, nearUpM + fallMps * seconds) && leftFor(at, stood_);
            if (at.there() || ranOn) {
                if (!nearFrom_) nearFrom_ = now;
                else if (now - nearFrom_ >= confirmMs) return Step::done;
                return Step::wait;
            }
            putBack_ = nearFrom_ != 0;
            missed_ = !looked_ || putBack_;
            looked_ = true, nearFrom_ = 0;
        }
        if (nearFrom_ || !looked_) return Step::wait;  // not read since the setter: nothing to go by
        return now - setAt_ >= (now - firstAt_ < slowAfterMs ? retryMs : slowRetryMs) ? Step::set : Step::wait;
    }
    unsigned tries() const { return tries_; }
    bool missed() const { return missed_; }    ///< this reading says that the last try did not take
    bool putBack() const { return putBack_; }  ///< ...and the player had been at the place
    double off() const { return off_; }
    std::uint64_t sinceFirst(std::uint64_t now) const { return tries_ ? now - firstAt_ : 0; }

  private:
    unsigned tries_{};
    bool looked_{}, missed_{}, putBack_{}, due_{};
    std::uint64_t firstAt_{}, setAt_{}, seen_{}, nearFrom_{};
    double off_{};
    FromPlace stood_{};
};

/// From the first setter until the client has taken the answer, the keys that move or turn the player do nothing. Only in
/// the dark, or for the first `openMs`: whom the game never lets go of keeps their keys once the picture is back. Asked
/// for each frame anew, so there is nothing to undo, and over `lapseMs` after the last step whatever happened.
class StillKeys {
  public:
    static constexpr std::uint64_t lapseMs = 1000, openMs = 2000;
    void step(std::uint64_t now) {
        if (!until_) from_ = now;
        until_ = now + lapseMs;
    }
    void stop() { until_ = 0; }
    /// `wanted()`: the placement runs, or the client still waits for its answer.
    template <class Wanted> bool hold(std::uint64_t now, bool player, bool dark, Wanted &&wanted) {
        if (!until_) return false;
        if (now >= until_ || !player || !wanted()) return stop(), false;
        return dark || now - from_ < openMs;
    }

  private:
    std::uint64_t from_{}, until_{};
};

enum class Collision { unavailable, waiting, ready };

/// A far placement's order of calls, one step for each reading of the game (SharedSpawn::stepFar, once nothing blocks it).
/// The ground comes first every time: no setter, no "done" and no letting go of the player while it is not loaded.
///
/// `Game`: bool focus(); Collision ground(); bool hold(); void release(); bool place(); bool turn(); void tried(); void missed();
class FarSteps {
  public:
    static constexpr std::uint64_t holdAfterMs = 4000;
    enum class Out { running, done, noCollision, setterFailed, headingFailed };

    template <class Game> Out step(Game &g, std::uint64_t now, std::uint64_t sequence, FromPlace at) {
        // The game streams around the player, so a destination kilometres away never loads on its own.
        // First move the streaming focus there; if that is not enough within 4 s, move the player there
        // frozen in place until its collision loads (report 2026-12-13: save 7 km from the marina).
        if (!focused_) focused_ = g.focus(), started_ = now;
        const auto ground = g.ground();
        loading_ = ground == Collision::waiting;
        if (ground == Collision::unavailable) return Out::noCollision;
        if (ground == Collision::waiting) {
            if (!held_ && now - started_ > holdAfterMs && g.hold()) held_ = true, read_.again();
            return Out::running;
        }
        if (held_) g.release(), held_ = false;
        const auto next = read_.step(now, sequence, at);
        if (read_.missed()) g.missed();
        if (next == PlaceReadback::Step::wait) return Out::running;
        if (next == PlaceReadback::Step::done) return Out::done;
        if (!g.place()) return Out::setterFailed;
        if (!g.turn()) return Out::headingFailed;
        read_.submitted(now, sequence, at);
        g.tried();
        return Out::running;
    }
    /// A cutscene, a car or a death came between: whatever was set before it counts no more.
    void interrupted() { read_ = {}; }
    const PlaceReadback &read() const { return read_; }
    bool focused() const { return focused_; }  ///< the streaming focus is ours to clear
    bool held() const { return held_; }        ///< the player is frozen over the place, ours to let go
    bool loading() const { return loading_; }  ///< the ground there is not loaded

  private:
    PlaceReadback read_{};
    bool focused_{}, held_{}, loading_{true};
    std::uint64_t started_{};
};

}  // namespace sixm::larp
