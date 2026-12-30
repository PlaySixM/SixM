#pragma once
// SixM game module: does what SixM draws stay on screen? (0.2.42 in-game test: the creator's intro, its left shade,
// the welcome card and the first steps box flashed on and off.)
//
// ViceHook rebuilds its overlay's draw list every game frame from the drawRect/drawText calls made that frame, so a
// card drawn on only some frames flashes. The callback reports, per game frame, whether each layer drew; every
// 10 s one line goes to ViceHook.log ("SixM draw ...") with, per layer, the frames it drew on and how often it
// appeared and went away. A steady card shows "shown 1 hidden 0" once, then "shown 0 hidden 0" with every frame drawn;
// a flashing one shows a count of transitions near the frame count. Nothing is written while nothing is drawn.
#include <cstdint>
#include <cstdio>

namespace sixm::larp {

class DrawTally {
  public:
    enum Layer : unsigned { creator, perFrame, layerCount };
    static constexpr const char *names[layerCount] = {"creator", "per_frame"};

    explicit DrawTally(std::uint64_t windowMs = 10000) : window_(windowMs) {}

    /// Once per game frame the loop runs, after every layer drew (or not).
    void frame(const bool (&drawn)[layerCount]) {
        ++frames_;
        for (unsigned i = 0; i < layerCount; ++i) {
            auto &l = layers_[i];
            if (drawn[i]) ++l.frames;
            if (drawn[i] && !l.was) ++l.shown;
            if (!drawn[i] && l.was) ++l.hidden;
            l.was = drawn[i];
        }
    }
    /// The loop skipped game frames (an idle wait): a layer that was drawn is gone for those frames.
    void idle() {
        for (auto &l : layers_)
            if (l.was) { ++l.hidden; l.was = false; }
    }
    /// Writes the window's line when it is due and anything was drawn or changed; returns its length (0: nothing).
    int report(std::uint64_t now, char *out, std::size_t size) {
        if (!start_) start_ = now;
        if (now - start_ < window_) return 0;
        bool any = false;
        for (auto &l : layers_) any = any || l.frames || l.shown || l.hidden;
        int n = 0;
        if (any && size) {
            n = std::snprintf(out, size, "SixM draw window_ms=%llu frames=%llu", static_cast<unsigned long long>(now - start_),
                              static_cast<unsigned long long>(frames_));
            for (unsigned i = 0; i < layerCount && n > 0 && std::size_t(n) < size; ++i)
                n += std::snprintf(out + n, size - std::size_t(n), " %s_frames=%llu %s_shown=%llu %s_hidden=%llu", names[i],
                                   static_cast<unsigned long long>(layers_[i].frames), names[i],
                                   static_cast<unsigned long long>(layers_[i].shown), names[i],
                                   static_cast<unsigned long long>(layers_[i].hidden));
            if (n < 0) n = 0;
            if (std::size_t(n) >= size) n = int(size) - 1;
        }
        start_ = now;
        frames_ = 0;
        for (auto &l : layers_) l.frames = l.shown = l.hidden = 0;  // `was` carries over: a steady layer is not "shown" again
        return n;
    }
    std::uint64_t transitions(Layer l) const { return layers_[l].shown + layers_[l].hidden; }

  private:
    struct State {
        std::uint64_t frames{}, shown{}, hidden{};
        bool was{};
    };
    std::uint64_t window_, start_{}, frames_{};
    State layers_[layerCount]{};
};

}  // namespace sixm::larp
