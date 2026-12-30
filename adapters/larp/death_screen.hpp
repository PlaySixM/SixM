#pragma once
// After a death (0.2.46): Wasted, black, then the place the server gives, as in GTA Online. In between the game shows its
// own restart, a skyline and then a hospital, for about 4 s (12-24). Pure rules; vicehook_callback.cpp draws,
// tests/npc_roles.cpp (suite "death") runs them.
//
// What says that a placement follows: the server's spawn offer with "placement":"any", newer than the death and not taken
// yet. It reaches the client while the screen is still black (8 s after the death, gameplay.lifecycle); the client tells the
// game module with PresentationRecord::respawnPlaced. No such offer (the game's own respawn, a walk-in spawn, a medic's
// revive): no curtain.
#include <algorithm>
#include <cstdint>

namespace sixm::larp::death {

/// Client: the offer in hand places this player after their last death. `anywhere`: "placement":"any"; `taken`: they were
/// seen at the target.
constexpr bool offerPlaces(bool anywhere, bool taken, std::uint64_t offerAt, std::uint64_t deathStamp) noexcept {
    return anywhere && !taken && deathStamp && offerAt >= deathStamp;
}
/// The "You died" card under the game's Wasted, until the server's respawn (at most 30 s). Not for roleplay's downed state.
constexpr bool cardShows(bool downedMode, std::uint32_t serial, std::uint64_t deathStamp, std::uint64_t respawnedAt, std::uint64_t now) noexcept {
    return !downedMode && serial && deathStamp && now >= deathStamp && now - deathStamp <= 30000 &&
           !(respawnedAt && respawnedAt >= deathStamp);
}
/// The objective, the clock, the cash and the server's bar leave the red picture. Whoever waits for a medic keeps them.
constexpr bool clearsHud(bool downedMode, bool card, bool dead) noexcept { return !downedMode && (card || dead); }

struct Input {
    std::uint64_t now{};
    bool live{};                 ///< a session's record is there
    bool downedMode{};
    std::uint64_t deathStamp{};  ///< the server's word of the last death (0: none)
    bool places{};               ///< a placement by the server follows (offerPlaces, or it runs already)
    bool dead{};                 ///< the game's player is dead
    bool black{};                ///< the game's own screen is faded out
    std::uint64_t placedAt{};    ///< the last time SixM put the player somewhere
    bool teleport{};             ///< the teleport curtain is dark: it takes over
};

/// One hold per death, and one for a second death inside it. The limit counts from the first moment the game would show a
/// picture: while its own screen is black this adds nothing. So nobody sits on a black screen, whatever fails.
class Curtain {
  public:
    static constexpr std::uint64_t maxHoldMs = 8000, armedMs = 60000;
    static constexpr std::uint64_t handOverMs = 400;  ///< a placement close by raises no teleport curtain
    static constexpr std::uint64_t fadeMs = 450;

    enum class End : std::uint8_t { none, placed, near_, timeout, session };
    /// How dark the screen is (0..1).
    float step(const Input &in) {
        began_ = false;
        ended_ = End::none;
        if (in.live && in.deathStamp && in.deathStamp != death_) {  // a new death
            death_ = in.deathStamp;
            armed_ = !in.downedMode && in.now >= death_ && in.now - death_ < armedMs;
            died_ = false;
            if (holding_ && armed_) {  // killed again before the server placed them: the same black until the next place
                again_ = true;
                armed_ = counts_ = false;
                from_ = in.now;
                shownMs_ = 0;
            }
        }
        if (armed_ && (!in.live || in.downedMode || in.now - death_ >= armedMs) && !holding_) armed_ = false;
        if (armed_ && !holding_) {
            died_ = died_ || in.dead || in.black;
            if (in.places && died_ && (in.black || !in.dead)) {  // never over the Wasted picture
                holding_ = began_ = true;
                armed_ = false;
                from_ = beganAt_ = lastAt_ = in.now;
                shownMs_ = 0;
                shown_ = again_ = counts_ = false;
            }
        }
        if (holding_) {
            // Lying dead a second time is no wait for a picture: the game shows Wasted and its own black first.
            if (counts_) shownMs_ += in.now - lastAt_;
            shown_ = shown_ || !in.black;
            counts_ = again_ ? !in.black && !in.dead : shown_;
            lastAt_ = in.now;
            const bool placed = in.placedAt >= from_;
            if (!in.live || in.downedMode) end(in.now, End::session);
            else if (placed && in.teleport) { end(in.now, End::placed); fadeFrom_ = 0; }  // no gap: that one is dark already
            else if (placed && !in.black && in.now >= in.placedAt + handOverMs) end(in.now, End::near_);
            else if (shownMs_ >= maxHoldMs || in.now - from_ >= armedMs) end(in.now, End::timeout);
        }
        if (holding_) return 1.f;
        if (!fadeFrom_) return 0.f;
        const float left = 1.f - float(in.now - fadeFrom_) / float(fadeMs);
        if (left <= 0.f) fadeFrom_ = 0;
        return std::clamp(left, 0.f, 1.f);
    }
    bool held() const { return holding_ || fadeFrom_; }
    bool began() const { return began_; }
    End ended() const { return ended_; }
    std::uint64_t heldMs() const { return heldMs_; }
    bool again() const { return again_; }  ///< a second death came inside the hold

  private:
    void end(std::uint64_t now, End why) {
        holding_ = false;
        ended_ = why;
        heldMs_ = now - beganAt_;
        fadeFrom_ = now ? now : 1;
    }
    std::uint64_t death_{}, from_{}, beganAt_{}, lastAt_{}, shownMs_{}, fadeFrom_{}, heldMs_{};
    bool armed_{}, died_{}, holding_{}, began_{}, again_{}, shown_{}, counts_{};
    End ended_{};
};
inline const char *text(Curtain::End e) {
    switch (e) {
    case Curtain::End::placed: return "placed";
    case Curtain::End::near_: return "placed close by";
    case Curtain::End::timeout: return "timeout";
    case Curtain::End::session: return "the session ended";
    default: return "-";
    }
}

}  // namespace sixm::larp::death
