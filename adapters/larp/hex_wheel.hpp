#pragma once
// The hexlord's power wheel and its keys: which power is chosen, by the mouse or a number. Pure rules
// (tests/hex_view_tests.cpp); hex_host.inl reads the keys and draws it.
//   Q held     the wheel: the mouse points at a power, letting go takes it. A short tap: the one before.
//   Q + 1..6   that power at once, without the mouse and without R
//   R          the chosen power
// A push-to-talk key on Q or R moves that key to its spare (L, U); the screen always names the key in effect.
#include "../../shared/hex_power.hpp"
#include "key_taps.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace sixm::larp {
/// Sampled while the player has one of these powers.
struct HexKeys : larp_input::TracedKeys<'Q', 'L', 'R', 'U', '1', '2', '3', '4', '5', '6'> {
    enum Name : unsigned { wheel, wheelSpare, use, useSpare, digit };
    static constexpr unsigned digits = 6;
    unsigned wheelNow{wheel}, useNow{use};
    /// Keys the player has given to something else: push to talk, the chat, the player list (0: none).
    void avoid(std::initializer_list<std::uint32_t> taken) {
        wheelNow = wheel, useNow = use;
        for (const auto vk : taken) {
            if (vk == std::uint32_t(codes[wheel])) wheelNow = wheelSpare;
            if (vk == std::uint32_t(codes[use])) useNow = useSpare;
        }
    }
};

class HexWheel {
  public:
    static constexpr std::uint64_t tapMs = 180;
    static constexpr float deadZone = .28f, reach = 1.f;
    /// What the player may choose from, a grant's bits. Kept in the order of hex::Spell.
    void powers(std::uint32_t bits) {
        if (bits == bits_) return;
        bits_ = bits, count_ = 0;
        for (std::size_t i = 1; i <= hex::spells; ++i)
            if (bits & hex::bitOf(hex::Spell(i))) has_[count_++] = hex::Spell(i);
        if (!holds(chosen_)) chosen_ = count_ ? has_[0] : hex::Spell::none;
        if (!holds(before_)) before_ = chosen_;
        if (!count_) shut();
    }
    int count() const { return count_; }
    hex::Spell at(int i) const { return has_[std::size_t(i)]; }
    hex::Spell chosen() const { return chosen_; }
    hex::Spell pointed() const { return open_ ? point_ : chosen_; }
    bool open() const { return open_; }
    std::uint64_t openMs(std::uint64_t now) const { return open_ && now > since_ ? now - since_ : 0; }
    /// The first at the top, then clockwise. Radians from the top.
    float angleOf(int i) const { return count_ ? 2 * std::numbers::pi_v<float> * float(i) / float(count_) : 0.f; }

    void press(std::uint64_t now) {
        if (count_ < 1 || open_) return;
        open_ = true, moved_ = false, since_ = now, x_ = y_ = 0, point_ = chosen_;
    }
    /// The mouse: right and down +, in shares of the way to a tile.
    void move(float dx, float dy) {
        if (!open_ || !std::isfinite(dx) || !std::isfinite(dy)) return;
        x_ += dx, y_ += dy;
        const float l = std::hypot(x_, y_);
        if (l > reach) x_ *= reach / l, y_ *= reach / l;
        if (l < deadZone) return;
        moved_ = true;
        const float step = 2 * std::numbers::pi_v<float> / float(count_), a = std::atan2(x_, -y_);
        point_ = has_[std::size_t((int(std::lround(a / step)) % count_ + count_) % count_)];
    }
    /// The key was let go. True: the choice is another one now.
    bool release(std::uint64_t now) {
        if (!open_) return false;
        const auto was = chosen_;
        if (moved_) take(point_);
        else if (now - since_ < tapMs) take(before_);
        open_ = false;
        return chosen_ != was;
    }
    /// A number while it is open: that power, to be used at once. `none`: there is no such one.
    hex::Spell number(int n) {
        if (!open_ || n < 1 || n > count_) return hex::Spell::none;
        take(has_[std::size_t(n - 1)]);
        open_ = false;
        return chosen_;
    }
    /// A page, the chat, a menu, death: it closes and nothing is chosen.
    void shut() { open_ = false; }
    float x() const { return x_; }
    float y() const { return y_; }

  private:
    std::uint32_t bits_{};
    std::array<hex::Spell, hex::spells> has_{};
    int count_{};
    hex::Spell chosen_{}, before_{}, point_{};
    bool open_{}, moved_{};
    std::uint64_t since_{};
    float x_{}, y_{};
    bool holds(hex::Spell s) const {
        for (int i = 0; i < count_; ++i) if (has_[std::size_t(i)] == s) return true;
        return false;
    }
    void take(hex::Spell s) { if (s != chosen_) before_ = chosen_, chosen_ = s; }
};
}  // namespace sixm::larp
