#pragma once
// Same open places for every player (SixM Online, [world] open_places): the story decides which places of the map are
// open (shops, apartments, offices with interiors), so two players at different points of the story would see a
// different world. While the server asks for it, the game module clears the game's "unavailable" flag on the same list
// of places in every player's game (open_places_table.hpp) and gives back, when the player leaves, the flag on each
// place it opened, so the single-player story finds its own state again.
//
// The game sets a place's flag again as the story moves on, so the list is gone through again every 20 s. Each frame
// does at most 40 places (two calls each), so a pass spreads over about a second of play. The first pass waits until
// the player has been in the world for 5 s (the game is still streaming the spawn area before that).
//
// When to give places back is decided here, from what the game module sees each frame (Input):
//   * the server's setting is off in a live session (world.places {open:false}, or a new session that has not said
//     yes): give back at once;
//   * the session's record is gone (the client stalled, the permit lapsed, the player left): wait; give back only after
//     45 s without it, so a stall does not close a shop around a player standing in it;
//   * the player's character is out of reach (a loading screen, a death): wait, give nothing back.
//
// The idea (clear the content-location flag on every listed place, leave four story places alone, repeat) comes from
// the GPL mod Open All Interiors (AvixWinner), used as a design reference only: no code was taken. The natives are
// documented by rage.tools vi-natives: _IS_UNAVAILABLE_CONTENT_LOCATION 0x29517EB3D1233D86 and
// _SET_UNAVAILABLE_CONTENT_LOCATION 0x4FE6BB85FEA33ED6 (MISC).
#include "open_places_table.hpp"
#include <cstddef>
#include <cstdint>
#include <unordered_set>

namespace sixm::larp {
class OpenPlaces {
  public:
    static constexpr std::size_t perFrame = 40;
    static constexpr std::uint64_t passEveryMs = 20'000;
    static constexpr std::uint64_t settleMs = 5'000;     ///< in the world this long before the first pass
    static constexpr std::uint64_t lostGraceMs = 45'000; ///< no live record this long: the player has left

    struct Input {
        bool live = false;     ///< a live session record (the client is presenting a session)
        bool open = false;     ///< that record says the server wants open places
        bool inWorld = false;  ///< the player's character is in reach
    };

    /// One frame. `isClosed(hash)` returns 1 (closed), 0 (open) or -1 (the call failed); `setClosed(hash, closed)`
    /// returns whether the call went through. Returns true while there is work left (a pass or a give-back).
    template <class IsClosed, class SetClosed>
    bool update(const Input &in, std::uint64_t now, IsClosed &&isClosed, SetClosed &&setClosed) {
        if (in.live) lostSince_ = 0;
        else if (!lostSince_) lostSince_ = now ? now : 1;
        const bool giveBack = in.live ? !in.open : now - lostSince_ >= lostGraceMs;
        if (giveBack) {
            next_ = 0;
            passStart_ = inWorldSince_ = 0;
            return restore(setClosed);
        }
        if (!in.live || !in.inWorld) {  // wait: a stall, a loading screen, a death
            inWorldSince_ = 0;
            return false;
        }
        if (!inWorldSince_) inWorldSince_ = now ? now : 1;
        if (failed_) return false;
        if (next_ == 0) {
            if (now - inWorldSince_ < settleMs && !passStart_) return false;
            if (passStart_ && now - passStart_ < passEveryMs) return false;
            passStart_ = now ? now : 1;
            next_ = 1;
        }
        std::size_t done = 0;
        for (; next_ <= open_places::count && done < perFrame; ++next_, ++done) {
            const std::uint32_t h = open_places::hashes.value[next_ - 1];
            const int closed = isClosed(h);
            if (closed < 0) return fail();
            if (!closed) continue;
            if (!setClosed(h, false)) return fail();
            opened_.insert(h);
            ++openedTotal_;
        }
        if (next_ > open_places::count) {
            next_ = 0;
            ++passes_;
        }
        return next_ != 0;
    }

    /// Places this module opened and has not given back yet.
    std::size_t holding() const { return opened_.size(); }
    /// Times a closed place was opened, over the session (a place the story closes again counts again).
    std::size_t openedTotal() const { return openedTotal_; }
    /// Finished passes over the list.
    std::size_t passes() const { return passes_; }
    /// A call failed: the game does not take these natives, and nothing more is tried until places are given back
    /// (the player leaves or the server turns it off); a later session tries again.
    bool failed() const { return failed_; }

  private:
    template <class SetClosed> bool restore(SetClosed &setClosed) {
        failed_ = false;
        std::size_t done = 0;
        for (auto it = opened_.begin(); it != opened_.end() && done < perFrame; ++done) {
            (void)setClosed(*it, true);  // a failed call is not retried: the place stays as the game has it
            it = opened_.erase(it);
        }
        if (opened_.empty()) openedTotal_ = passes_ = 0;
        return !opened_.empty();
    }
    bool fail() {
        failed_ = true;
        next_ = 0;
        return false;
    }

    std::unordered_set<std::uint32_t> opened_;
    std::size_t next_{}, openedTotal_{}, passes_{};
    std::uint64_t passStart_{}, inWorldSince_{}, lostSince_{};
    bool failed_{};
};
}  // namespace sixm::larp
