#pragma once
// SixM Heroes, the way without bone poses: which of the game's own clips stands in for a movement when the pose engine is off
// (another game build, another mod's hook) or a body was refused. Every kind of movement still looks different from the others.
// Flight itself keeps the sky dive body powers_host.inl gives it. Pure; played with ClipPlayer (scripted_anim.hpp).
#include <optional>
// windows.h makes `near` and `far` macros, which the movements use as names; its own later headers still need them.
#pragma push_macro("near")
#pragma push_macro("far")
#undef near
#undef far
#include "../../shared/hero_pose.hpp"
#pragma pop_macro("far")
#pragma pop_macro("near")
#include "scripted_anim.hpp"

namespace sixm::larp::hero_pose {
/// The clip for `m`; none: that movement keeps what the body does already. `lasting`: held until the movement ends.
struct StandIn { anim::Clip clip{}; bool lasting{}; };
inline std::optional<StandIn> standIn(hero::Move m) {
    using hero::Move;
    const auto of = [](const char *dict, const char *clip, float rate, bool lasting) {
        StandIn s;
        s.clip.dict = anim::joaat(dict), s.clip.clip = anim::joaat(clip);
        s.clip.flags = anim::flag::upperBody | anim::flag::secondary | (lasting ? anim::flag::holdLastFrame : 0);
        s.clip.rate = rate, s.clip.blendIn = .12f, s.clip.blendOut = .25f;
        s.clip.clearTasks = false;  // whatever moves the body goes on
        s.lasting = lasting;
        return s;
    };
    switch (m) {
    case Move::lift: case Move::hold: case Move::holdFly:  // seen in game: both arms over the head
        return of("ambient@scenarios@shared@lying@ground@onfront@armsup@male_a@average@base", "base", 1.f, true);
    case Move::punch: case Move::airPunch:  // seen in game: the right arm shoots ahead
        return of("gameplay@gestures@amb@wyman@standing", "wyman_neutr_reach_out_frontmid_r_001", 2.4f, false);
    case Move::chargedPunch: return of("scripted@businesses@strip_club@delights@big_stage@player_interaction@rev2_placemoney", "jason_standard_placemoney_1_jason", 1.8f, false);
    case Move::hurlCar: case Move::hurlPerson: return of("gameplay@gestures@amb@jason@standing", "j_neutr_punct_frontlow_r_001", 1.6f, false);
    case Move::slam: case Move::landHero: return of("gameplay@gestures@amb@jason@standing", "j_neutr_punct_frontlow_r_002", 1.6f, false);
    case Move::clap: case Move::pose: return of("gameplay@gestures@amb@jason@standing", "j_neutr_openarms_frontlow_lr_001", 1.4f, false);
    case Move::reach: case Move::reachHold: return of("gameplay@gestures@scripted@wyman@generic@standing", "wyman_neutr_reach_out_frontmid_l_001", 1.2f, m == Move::reachHold);
    case Move::cast: return of("gameplay@gestures@amb@wyman@standing", "wyman_neutr_reach_out_frontmid_r_001", 1.8f, false);  // the hexlord's: the nearest of the same clips
    case Move::ward: case Move::cage: case Move::storm: return of("gameplay@gestures@amb@jason@standing", "j_neutr_openarms_frontlow_lr_001", 1.2f, false);
    case Move::gate: return of("gameplay@gestures@scripted@wyman@generic@standing", "wyman_neutr_reach_out_frontmid_l_001", 1.4f, false);
    case Move::push: return of("gameplay@gestures@amb@jason@standing", "j_def_appease_frontmid_r_001", 1.8f, false);
    default: return std::nullopt;
    }
}
inline std::optional<hero::Move> moveOf(std::string_view name) {
    for (std::size_t i = 0; i < hero::moves; ++i) if (name == hero::moveNames[i]) return hero::Move(i);
    return std::nullopt;
}
}  // namespace sixm::larp::hero_pose
