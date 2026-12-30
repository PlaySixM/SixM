#pragma once
// Test builds: a whole hero's day through hero::Animator, the way a power state would drive it, on a body that stays where it is.
// Pure. hero::evaluate() shows one movement; this shows what players see: how each goes over into the next.
#include <numbers>
#include "hero_clips.hpp"

namespace sixm::larp::hero_pose {
struct Demo {
    static constexpr float length = 36.f;
    struct Part { float from; const char *name; };
    static constexpr Part parts[] = {{0, "stand"}, {1, "take-off and hover"}, {5, "slow, then cruise"}, {9, "boost"}, {12, "bank left and right"}, {15, "brake"},
                                     {17, "punch right, left in the air"}, {19, "swept cruise"}, {22, "dive and hero landing"}, {25, "lift, hold, throw a car"},
                                     {29, "telekinesis"}, {32, "clap"}, {33.4f, "slam, standing"}};
    static const char *partAt(float t) {
        const char *n = parts[0].name;
        for (const Part &p : parts) if (t >= p.from) n = p.name;
        return n;
    }
    /// The next frame, `t` seconds into the demo (0 to length), `dt` after the last. The body faces north the whole time but for the banks.
    const hero::Pose &step(float t, float dt, const hero::Body &body) {
        using hero::Act;
        const auto in_ = [&](float a, float b) { return t >= a && t < b; };
        const auto at = [&](float a) { return last_ < a && t >= a; };
        if (t < last_) *this = Demo{};
        in.flying = in_(1.2f, 22.9f);
        in.onGround = !in.flying;
        in.elapsedMs = in.flying ? std::uint32_t((t - 1.2f) * 1000) : 0;
        in.style = in_(18.8f, 22.f) ? hero::Style::swept : hero::Style::fist;
        const float speed = in_(5, 6.5f) ? 8.f : in_(6.5f, 9) ? 30.f : in_(9, 15) ? 70.f : in_(19, 22) ? 30.f : 0.f;
        const float up = in_(1.2f, 2.2f) ? 9.f : in_(22, 22.9f) ? -45.f : 0.f;
        const float turn = in_(12, 13.4f) ? -50.f : in_(13.6f, 14.8f) ? 60.f : 0.f;  // degrees a second, clockwise
        in.headingDeg += turn * dt;
        const float gain = 1.f - std::exp(-dt / .35f), a = in.headingDeg * std::numbers::pi_v<float> / 180.f;
        ahead_ += (speed - ahead_) * gain, rise_ += (up - rise_) * gain;
        if (!in.flying) ahead_ = rise_ = 0;
        in.velocity = {std::sin(a) * ahead_, std::cos(a) * ahead_, rise_};
        in.groundM = in_(22, 22.9f) ? (22.9f - t) * 45.f : -1.f;
        in.holding = in_(25.9f, 28.4f), in.held = hero::Held::car;
        in.reaching = in_(29.7f, 31);
        in.aimKnown = true, in.aimYawDeg = in.headingDeg, in.aimPitchDeg = in.reaching ? 10.f : 0.f;
        in.actAge += dt;
        const auto act = [&](float when, Act what, float lands) { if (at(when)) in.act = what, in.actId += 1, in.actAge = 0, in.actLands = lands; };
        act(1.05f, Act::launch, -1), act(17.2f, Act::punch, .2f), act(18, Act::punch, .2f), act(22.9f, Act::slam, 0);
        act(25.2f, Act::lift, .7f), act(28.13f, Act::hurl, .27f), act(29.5f, Act::reach, .2f), act(31, Act::push, .24f), act(32.2f, Act::clap, .35f), act(33.6f, Act::slam, .5f);
        last_ = t;
        return animator_.step(in, std::clamp(dt, 0.f, .1f), body);
    }
    hero::Input in{};
    hero::Move base() const { return animator_.base(); }
    hero::Move over() const { return animator_.over(); }

  private:
    hero::Animator animator_{};
    float last_{-1}, ahead_{}, rise_{};
};
}  // namespace sixm::larp::hero_pose
