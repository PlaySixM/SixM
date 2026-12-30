#pragma once
// SixM Arcade: what the match HUD shows now, from what the server said (arena_wire.hpp Hud). Pure, no clock
// (tests/arena_game_tests.cpp); arena_hud.hpp draws it.
#include "../../shared/text_wrap.hpp"
#include "../../shared/arena_wire.hpp"
#include <cstdio>
#include <string>
#include <vector>

namespace sixm::larp {

/// A text of the HUD in two lines before anything of it is cut: other servers write longer than ours.
template <class Measure> std::vector<std::string> arenaLines(const std::string &text, float room, Measure &&width) {
    if (text.empty()) return {};
    if (width(std::string_view(text)) <= room) return {text};
    return sixm::wrap::lines(text, {.maxWidth = room, .maxLines = 2}, width);
}

class ArenaMatch {
  public:
    using Hud = arena::wire::Hud;
    static constexpr std::uint64_t toastMs = 4500, fadeMs = 250;
    static constexpr std::size_t maxToasts = 3;
    struct Toast { Hud::Toast it; std::uint64_t at{}; };

    void apply(const Hud &h, std::uint64_t now) {
        take(top_, h.top), take(clock_, h.clock), take(board_, h.board), take(goal_, h.goal), take(banner_, h.banner), take(count_, h.count), take(keys_, h.keys);
        if (h.banner) bannerAt_ = now;
        if (h.toast) {
            if (toasts_.size() >= maxToasts) toasts_.erase(toasts_.begin());
            toasts_.push_back({h.toast.value, now});
        } else if (h.toast.is == arena::wire::Part<Hud::Toast>::Is::off) toasts_.clear();
    }
    void frame(std::uint64_t now) {
        std::erase_if(toasts_, [&](const Toast &t) { return now - t.at >= toastMs; });
        if (banner_ && banner_->ms && now - bannerAt_ >= banner_->ms) banner_.reset();
    }
    void clear() { *this = {}; }
    bool any() const { return top_ || clock_ || board_ || goal_ || banner_ || count_ || keys_ || !toasts_.empty(); }

    /// "2:05"; whole seconds left, 0:00 only when it is over.
    static std::string clockText(std::int64_t leftMs) {
        const auto s = std::max<std::int64_t>(0, (leftMs + 999) / 1000);
        char b[32];
        std::snprintf(b, sizeof b, "%lld:%02lld", (long long)(s / 60), (long long)(s % 60));
        return b;
    }
    bool urgent(std::int64_t ms) const { return clock_ && clock_->ends > ms && clock_->ends - ms <= std::int64_t(clock_->urgentS) * 1000; }
    /// "3", "2", "1", "GO", and how much of its second is over (0..1); "" when nothing counts.
    std::pair<std::string, float> counting(std::int64_t ms) const {
        if (!count_) return {};
        const auto left = count_->from - ms;
        if (left <= -900 || left > std::int64_t(count_->n) * 1000) return {};
        if (left <= 0) return {"GO", float(-left) / 900.f};
        return {std::to_string((left + 999) / 1000), 1 - float((left - 1) % 1000 + 1) / 1000.f};
    }
    /// 0..1: comes and goes softly.
    static float shown(std::uint64_t age, std::uint64_t whole) {
        const float in = float(age) / float(fadeMs), out = whole > age ? float(whole - age) / float(fadeMs) : 0;
        return std::clamp(std::min(in, whole ? out : 1.f), 0.f, 1.f);
    }
    float bannerShown(std::uint64_t now) const { return banner_ ? shown(now - bannerAt_, banner_->ms) : 0; }

    const auto &top() const { return top_; }
    const auto &clock() const { return clock_; }
    const auto &board() const { return board_; }
    const auto &goal() const { return goal_; }
    const auto &banner() const { return banner_; }
    const auto &keys() const { return keys_; }
    const std::vector<Toast> &toasts() const { return toasts_; }

  private:
    template <class T> static void take(std::optional<T> &mine, const arena::wire::Part<T> &p) {
        if (p) mine = p.value;
        else if (p.is == arena::wire::Part<T>::Is::off) mine.reset();
    }
    std::optional<std::vector<Hud::Top>> top_;
    std::optional<Hud::Countdown> clock_;
    std::optional<Hud::Board> board_;
    std::optional<Hud::Goal> goal_;
    std::optional<Hud::Banner> banner_;
    std::optional<Hud::Count> count_;
    std::optional<std::vector<Hud::KeyHint>> keys_;
    std::vector<Toast> toasts_;
    std::uint64_t bannerAt_{};
};

}  // namespace sixm::larp
