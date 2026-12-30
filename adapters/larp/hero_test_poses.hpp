#pragma once
// Still poses to look at the pose engine with (test builds and unit tests; the movements are shared/hero_pose.hpp).
#include <string_view>
#include "../../shared/hero_rig.hpp"

namespace sixm::larp::hero_pose {
/// False: no such pose. `arm` takes one arm only, over whatever the body does.
inline bool testPose(std::string_view name, hero::Pose &p) {
    using hero::at;
    using hero::Bone;
    using hero::turnX;
    using hero::turnY;
    using hero::turnZ;
    p = hero::Pose{};
    const auto on = [&](Bone b, const hero::Quat &q) { p.local[at(b)] = q, p.weight[at(b)] = 1.f; };
    const auto everything = [&] {
        p.weight.fill(1.f);
        p.rootWeight = 1.f;
        on(Bone::upperArmL, turnY(-76)), on(Bone::upperArmR, turnY(76));  // arms down
        p.curl = {.25f, .25f};
    };
    if (name == "arm") {
        on(Bone::clavicleR, turnY(-18)), on(Bone::upperArmR, turnY(-70)), on(Bone::forearmR, hero::Quat{}), on(Bone::handR, hero::Quat{});
        p.curl[1] = 1.f;
        return true;
    }
    if (name == "t") return p.weight.fill(1.f), p.rootWeight = 1.f, true;
    if (name == "fly") {
        everything();
        p.root = turnX(-80), p.offset = {0, 0, .35f};
        on(Bone::clavicleR, turnY(-18)), on(Bone::upperArmR, turnY(-66));
        on(Bone::spine2, turnX(6)), on(Bone::spine3, turnX(6)), on(Bone::neck, turnX(24)), on(Bone::head, turnX(26));
        on(Bone::calfL, turnX(-22)), on(Bone::footL, turnX(-45)), on(Bone::footR, turnX(-50));
        p.curl = {.35f, 1.f};
        return true;
    }
    if (name == "hover") {
        everything();
        p.offset = {0, 0, .3f};
        on(Bone::upperArmL, turnY(-52)), on(Bone::upperArmR, turnY(52));
        on(Bone::thighL, turnX(28)), on(Bone::calfL, turnX(-52)), on(Bone::footL, turnX(-30)), on(Bone::footR, turnX(-35));
        return true;
    }
    if (name == "punch") {  // the upper body only: the legs go on
        on(Bone::spine1, turnZ(12)), on(Bone::spine2, turnZ(12)), on(Bone::spine3, turnZ(10));
        on(Bone::clavicleR, turnZ(14)), on(Bone::upperArmR, turnZ(48)), on(Bone::forearmR, hero::Quat{}), on(Bone::handR, hero::Quat{});
        on(Bone::upperArmL, turnZ(-30) * turnY(-60)), on(Bone::forearmL, turnZ(-110)), on(Bone::handL, hero::Quat{});
        p.curl = {1.f, 1.f};
        return true;
    }
    if (name == "crouch") {
        everything();
        p.offset = {0, 0, -.42f};
        for (const auto &[thigh, calf, foot] : {std::array{Bone::thighL, Bone::calfL, Bone::footL}, std::array{Bone::thighR, Bone::calfR, Bone::footR}})
            on(thigh, turnX(78)), on(calf, turnX(-118)), on(foot, turnX(40));
        on(Bone::spine0, turnX(-22)), on(Bone::spine1, turnX(-10)), on(Bone::head, turnX(25));
        return true;
    }
    if (name == "carry") {  // both arms up, over a body that walks
        for (const Bone c : {Bone::clavicleL, Bone::clavicleR}) on(c, turnY(c == Bone::clavicleL ? 18.f : -18.f));
        on(Bone::upperArmL, turnY(66)), on(Bone::upperArmR, turnY(-66));
        on(Bone::forearmL, hero::Quat{}), on(Bone::forearmR, hero::Quat{}), on(Bone::handL, turnY(60)), on(Bone::handR, turnY(-60));
        return true;
    }
    return false;
}
}  // namespace sixm::larp::hero_pose
