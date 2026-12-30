// The camera behind a hovering bike: the pure part, on the heroes' BodyCamera and SpeedView (power_flight.hpp). The game's own
// camera does not swing behind a bike that is off its wheels (seen in game 2026-12-25), so its rockets left the picture
// sideways. script_camera_host.inl has the camera itself, hover_host.inl asks the game and draws.
#pragma once
#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>

#include "body_sweep.hpp"
#include "power_flight.hpp"

namespace sixm::larp {

class FollowCamera {
  public:
    static constexpr float backM = 6.2f, upM = .7f;         ///< from the rider's head, along and across the view
    static constexpr float followS = .02f;                  ///< how far it lags, in seconds of the bike's way
    static constexpr float swing = 6.5f, swingFirst = .7f;  ///< a second: how fast it comes behind the bike, and how it sets out
    static constexpr float swingInS = .9f;                  ///< until it swings that fast
    static constexpr float pauseS = 1.5f;                   ///< this long after the player's hand it stays where they turned it
    static constexpr float down = .1f, nosePart = .7f;      ///< radians it looks down; its share of the bike's nose up and down
    static constexpr float stirDeg = .5f;                   ///< a mouse that is only touched is no look round
    static constexpr float wallM = .35f, wallBackMps = 8.f; ///< free of a wall; how fast it goes back out behind one
    static constexpr float thinM = .7f, thinForS = .3f;     ///< what is thinner may stand between them this long
    static constexpr float firstPersonM = .8f;

    struct In {
        Vec3f head{};              ///< the rider's
        float yaw{}, pitch{};      ///< the bike's nose, radians
        float speed{}, turn{};     ///< m/s; radians a second
        bool boosting{};
        float gameYaw{}, gamePitch{};  ///< the game's own camera, which goes on turning with the mouse underneath
        float lookX{}, lookY{};    ///< the look control or the right stick, -1..1; right and down +. 0: the hand is off it
        bool mayLook{true};        ///< the keys and the mouse are the bike's, not a page's
    };
    struct Out { Vec3f eye{}; float yaw{}, pitch{}, roll{}, wide{}; };  ///< radians; `wide`: degrees more than the game's view

    /// From the game's own picture. False: first person, or far away: that stays the game's.
    bool begin(const Vec3f &head, const Vec3f &eye, float yaw, float pitch) {
        if (!body_.begin(head, eye, yaw, pitch)) return false;
        head_ = head;
        yaw_ = shownYaw_ = gameYaw_ = yaw, pitch_ = gamePitch_ = pitch;
        view_.reset();
        joltS_ = 9, thinS_ = thinAt_ = 0, thin_ = false;
        looks_ = {};
        away_ = pauseS, pull_ = stir_ = 0;
        mirrored_ = 0;
        open_ = 1e9f;
        return true;
    }
    template <class Probe> Out step(const In &in, float dt, Probe &&probe) {
        dt = std::clamp(std::isfinite(dt) ? dt : 0.f, 0.f, .1f);
        const Vec3f moved{in.head.x - head_.x, in.head.y - head_.y, in.head.z - head_.z};
        if (std::hypot(moved.x, moved.y, moved.z) > 12.f + in.speed * dt) body_.carry(moved);  // placed somewhere else
        head_ = in.head;
        hand(in, dt);
        if (away_ >= pauseS) {
            pull_ = std::min(1.f, pull_ + dt / swingInS);
            const float s = pull_ * pull_ * (3.f - 2.f * pull_), k = 1.f - std::exp(-(swingFirst + (swing - swingFirst) * s) * dt);
            yaw_ = around(yaw_ + around(in.yaw - yaw_) * k);
            pitch_ += (std::clamp(in.pitch * nosePart - down, -.7f, .5f) - pitch_) * k;
        } else pull_ = 0;
        body_.toward({0, -backM, upM}, 1.f - std::exp(-2.5f * dt));
        const auto v = view_.step(in.speed, in.boosting, in.turn, dt);
        Vec3f eye = body_.at(in.head, yaw_, pitch_, dt, followS, v.back * .5f);
        eye = clear(in.head, eye, dt, probe);
        // The jolt of a boost only: trembling all the time at speed looked like uneven frames (2026-12-25).
        joltS_ = in.boosting && !boosted_ ? 0 : joltS_ + dt, boosted_ = in.boosting;
        const float rad = std::numbers::pi_v<float> / 180.f * std::min(1.f, joltS_ * 10) * std::exp(-3 * joltS_);
        shownYaw_ = yaw_ + v.shakeYaw * rad;
        constexpr float degree = std::numbers::pi_v<float> / 180.f;
        return {eye, shownYaw_, pitch_ + v.shakePitch * rad, v.roll * .6f * degree, v.wide * .7f};
    }
    float yaw() const { return yaw_; }
    /// The game's camera does not turn under this one: the look control itself turns it. Found out once, kept for the session.
    bool turnsItself() const { return itself_; }
    bool free() const { return away_ < pauseS; }

  private:
    static float around(float a) { return std::remainder(a, 2.f * std::numbers::pi_v<float>); }
    void hand(const In &in, float dt) {
        const float across = around(in.gameYaw - gameYaw_), up = in.gamePitch - gamePitch_;
        gameYaw_ = in.gameYaw, gamePitch_ = in.gamePitch;
        // Or the game hands back this very camera when asked for its own: that is nobody's hand.
        if (away_ >= pauseS && std::abs(across) > .001f) mirrored_ = std::abs(around(in.gameYaw - shownYaw_)) < .0004f ? mirrored_ + 1 : 0;
        if (mirrored_ >= 4) itself_ = true;
        away_ = std::min(away_ + dt, pauseS);
        stir_ *= std::exp(-dt / .3f);
        if (!in.mayLook) return;
        bool on = std::abs(in.lookX) > .04f || std::abs(in.lookY) > .04f;
        control_ = control_ || on;
        // A build whose look control reads nothing on a bike: there the game's camera moves by the player's hand alone.
        if (!control_ && !itself_ && !mirrored_) on = std::abs(across) + std::abs(up) > .3f * dt;
        if (!itself_ && looks_.stuck(in.lookX, in.gameYaw, in.gamePitch, dt)) itself_ = true;
        if (!on) return;
        const float x = itself_ ? -in.lookX * 2.6f * dt : across, y = itself_ ? -in.lookY * 1.6f * dt : up;
        yaw_ = around(yaw_ + x);
        pitch_ = std::clamp(pitch_ + y, -1.2f, 1.f);
        stir_ += std::abs(x) + std::abs(y);
        if (stir_ > stirDeg * std::numbers::pi_v<float> / 180.f) away_ = 0;
    }
    /// Not behind a wall and not in the ground. Nearer at once, further away again gently.
    template <class Probe> Vec3f clear(const Vec3f &head, Vec3f eye, float dt, Probe &probe) {
        const Vec3f d{eye.x - head.x, eye.y - head.y, eye.z - head.z};
        const float all = std::hypot(d.x, d.y, d.z);
        if (!(all > .1f)) return eye;
        open_ = std::min(open_ + wallBackMps * dt, 1e9f);
        constexpr float flat = .3f, past_ = wallM / flat;
        const Vec3f past{eye.x + d.x / all * past_, eye.y + d.y / all * past_, eye.z + d.z / all * past_};
        if (const std::optional<ProbeHit> wall = probe(head, past)) {
            // A pole or a wire that goes by between them: with free air behind it, not worth a jump there and back.
            const std::optional<ProbeHit> other = probe(past, head);
            const float whole = all + past_;
            // One that began on the rider's side is let go past the camera too; what the camera backs into is not.
            thin_ = other ? whole - wall->distance - other->distance < thinM && (thin_ || other->distance > .6f + past_) : thin_;
            thinS_ = !thin_ ? thinForS : wall->distance > thinAt_ + 2 * dt ? thinS_ : thinS_ + dt;  // going by: no time counts
            thinAt_ = wall->distance;
            // Along a wall that it nearly runs beside, further back than straight before one.
            const float n = std::abs(d.x * wall->normal.x + d.y * wall->normal.y + d.z * wall->normal.z) / all;
            if (thinS_ >= thinForS) open_ = std::min(open_, std::max(wall->distance - wallM / (n > 0 ? std::clamp(n, flat, 1.f) : 1.f), .3f));
        } else {
            thinS_ = thinAt_ = 0, thin_ = false;
            if (open_ >= all) open_ = 1e9f;
        }
        const float k = std::min(1.f, open_ / all);
        eye = {head.x + d.x * k, head.y + d.y * k, head.z + d.z * k};
        if (const std::optional<ProbeHit> floor = probe(eye, Vec3f{eye.x, eye.y, eye.z - wallM})) eye.z += wallM - floor->distance;
        return eye;
    }

    BodyCamera body_;
    SpeedView view_;
    LookCheck looks_;
    Vec3f head_{};
    float yaw_{}, pitch_{}, gameYaw_{}, gamePitch_{};
    float away_{}, pull_{}, stir_{}, open_{};
    float shownYaw_{}, joltS_{9}, thinS_{}, thinAt_{};
    int mirrored_{};
    bool itself_{}, control_{}, boosted_{}, thin_{};
};

/// How much bigger a flame or a blast is drawn far away, so it is still seen from the bike that fired it.
inline float seenFrom(float metres, float fullM, float most) {
    return std::isfinite(metres) ? std::clamp(metres / fullM, 1.f, most) : 1.f;
}

}  // namespace sixm::larp
