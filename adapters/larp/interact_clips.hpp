#pragma once
// The clips of msix.interact.react (interact_host.inl), played with ClipPlayer (scripted_anim.hpp):
//   handover     the player reaches out with the right arm, the person the same 250 ms later; both cut softly after 1.8 s
//   greet, nod   the person nods
// The player's on their own character, the person's in the game that runs them. Nothing waits for a clip, and every
// failure is only a clip that is not seen. Pure: tests/scripted_anim.cpp runs it against a made-up game.
#include "interact_records.hpp"
#include "scripted_anim.hpp"
#include <array>
#include <cstdint>
#include <optional>
#include <utility>

namespace sixm::larp {

/// N as for ClipPlayer. `Free`: bool(ped): on foot, alive, standing, hands free, no other clip.
template <class N> class InteractClips {
  public:
    using Ped = typename N::Ped;
    static constexpr std::uint64_t personAfterMs = 250, cutMs = 1800;
    static constexpr std::uint64_t lateMs = 1500;  ///< not playing by then: dropped, a late arm looks wrong
    static constexpr std::size_t maxPeople = 4;

    /// Seen playing on the player in game: flags upper body + secondary (they can go on walking).
    static constexpr anim::Clip reach(bool player) {
        anim::Clip c;
        c.dict = anim::joaat("gameplay@gestures@amb@wyman@standing");
        c.clip = anim::joaat("wyman_neutr_reach_out_frontmid_r_001");
        c.flags = anim::flag::upperBody | anim::flag::secondary;
        c.blendIn = .2f;
        c.blendOut = .35f;
        c.clearTasks = player;  // as it was seen playing; a person would lose the turn to the player
        return c;
    }
    static constexpr anim::Clip nod() {
        anim::Clip c = reach(false);
        c.dict = anim::joaat("gameplay@gestures@amb@jason@standing");
        c.clip = anim::joaat("j_greet_nod_001");
        return c;
    }

    /// A prompt at a person shows (open) or not: their dictionaries are loaded while it does.
    void warm(N &n, bool open) {
        if (open == warm_ || (!open && busy())) return;
        warm_ = open;
        for (std::size_t i = 0; i < held_.size(); ++i) {
            const std::uint32_t dict = i ? nod().dict : reach(true).dict;
            if (open) held_[i] = n.exists(dict) == anim::Reply::yes && n.request(dict);
            else if (std::exchange(held_[i], false)) n.release(dict);
        }
    }
    /// A reaction arrived. `me`: the player, when it is about them; `person`: when this game runs that person.
    void react(std::uint32_t kind, const std::optional<Ped> &me, const std::optional<Ped> &person, std::uint64_t now) {
        const bool hand = kind == InteractReact::handover;
        if (!hand && kind != InteractReact::greet && kind != InteractReact::nod) return;
        if (hand && me && !me_.used) me_ = Slot{true, *me, false, now, 0, reach(true), {}};
        if (!person) return;
        Slot *to = nullptr;
        for (auto &s : people_) {
            if (s.used && s.ped == *person) {
                if (!hand || s.clip.clip != nod().clip) return;
                // Bought right after the greeting: the nod goes on until the arm is due, then makes way.
                s.due = now + personAfterMs;
                s.playing = 0;
                s.clip = reach(false);
                s.replace = true;
                return;
            }
            if (!s.used && !to) to = &s;
        }
        if (to) *to = Slot{true, *person, false, hand ? now + personAfterMs : now, 0, hand ? reach(false) : nod(), {}};
    }
    /// Every frame. `free(ped, isMe)`: see above; it is asked before the clip and while it plays.
    /// `said(isMe, step, ms since due)`: what came of a clip, for the log.
    template <class Free, class Said> void frame(N &n, const Ped &me, std::uint64_t now, Free &&free, Said &&said) {
        run(n, me_, me, true, now, free, said);
        for (auto &s : people_) run(n, s, s.ped, false, now, free, said);
    }
    /// Left the session: nothing goes on and nothing stays loaded.
    void clear(N &n) {
        drop(n, me_);
        for (auto &s : people_) drop(n, s);
        warm(n, false);
    }
    bool busy() const {
        for (const auto &s : people_) if (s.used) return true;
        return me_.used;
    }

  private:
    struct Slot {
        bool used{};
        Ped ped{};
        bool replace{};  ///< the player still runs the clip before `clip`
        std::uint64_t due{}, playing{};
        anim::Clip clip{};
        anim::ClipPlayer<N> player;
    };
    Slot me_;
    std::array<Slot, maxPeople> people_{};
    std::array<bool, 2> held_{};
    bool warm_{};

    static void drop(N &n, Slot &s) {
        if (!s.used) return;
        s.player.stop(n, s.ped);
        s.used = false;
    }
    template <class Free, class Said>
    static void run(N &n, Slot &s, const Ped &ped, bool isMe, std::uint64_t now, Free &free, Said &said) {
        if (!s.used || (now < s.due && !s.replace)) return;
        if (!(ped == s.ped) || !n.alive(s.ped) || !free(s.ped, isMe)) return drop(n, s);
        if (now < s.due) return void(s.player.step(n, s.ped, now));
        anim::Step step;
        if (!s.player.busy() || std::exchange(s.replace, false)) {  // begin() ends a clip that still runs
            step = s.player.begin(n, s.ped, s.clip, now);
        } else {
            step = s.player.step(n, s.ped, now);
            if (step == anim::Step::started) s.playing = now;
        }
        if (step != anim::Step::none) said(isMe, step, now - s.due);
        if (!s.player.busy()) {
            s.used = false;
        } else if (s.playing ? now - s.playing >= cutMs : now - s.due >= lateMs) {
            if (!s.playing) said(isMe, anim::Step::loadTimeout, now - s.due);
            drop(n, s);
        }
    }
};

}  // namespace sixm::larp
