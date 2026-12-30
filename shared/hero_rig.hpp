#pragma once
// SixM Heroes: the bones a hero movement turns, a pose, and how a pose goes onto the game's own skeleton.
//
// The frame of a body ("model space"): x to its right, y ahead (its heading), z up, metres, zero at the ped's origin,
// which stands Body::floor above the ground. Rotations are quaternions x y z w acting on column vectors: a bone's
// rotation in model space is its parent's times its own local one.
//
// The rest pose every rotation here is relative to is a plain T: arms straight out, palms down, thumbs ahead, legs straight
// down, feet ahead; in it every bone's axes are the model's axes. The game's bind pose need not look like that and its bones
// have axes of their own: Retarget works the difference out once per model, from the bind pose as it is read in the game.
//
// Pure maths, every platform, no game calls (tests/hero_pose_tests.cpp).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace sixm::hero {

inline constexpr float degree = 0.01745329252f;

struct V3 {
    float x{}, y{}, z{};
    friend V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
    friend V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
    friend V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
};
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float length(V3 a) { return std::sqrt(dot(a, a)); }
inline V3 unit(V3 a, V3 otherwise = {0, 0, 1}) {
    const float l = length(a);
    return l > 1e-6f ? a * (1.f / l) : otherwise;
}

struct Quat {
    float x{}, y{}, z{}, w{1};
    friend Quat operator*(const Quat &a, const Quat &b) {
        return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
    }
};
inline float dot(const Quat &a, const Quat &b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
inline Quat inverse(const Quat &q) { return {-q.x, -q.y, -q.z, q.w}; }
inline Quat unit(const Quat &q) {
    const float l = std::sqrt(dot(q, q));
    return l > 1e-8f ? Quat{q.x / l, q.y / l, q.z / l, q.w / l} : Quat{};
}
inline V3 rotate(const Quat &q, V3 v) {
    const V3 u{q.x, q.y, q.z}, t = cross(u, v) * 2.f;
    return v + t * q.w + cross(u, t);
}
inline Quat turnX(float deg) { const float h = deg * degree * .5f; return {std::sin(h), 0, 0, std::cos(h)}; }
inline Quat turnY(float deg) { const float h = deg * degree * .5f; return {0, std::sin(h), 0, std::cos(h)}; }
inline Quat turnZ(float deg) { const float h = deg * degree * .5f; return {0, 0, std::sin(h), std::cos(h)}; }
/// Shortest way round between two rotations. Close to one another it is a straight line, which is the same thing.
inline Quat slerp(const Quat &a, Quat b, float t) {
    float c = dot(a, b);
    if (c < 0) b = {-b.x, -b.y, -b.z, -b.w}, c = -c;
    float s0 = 1.f - t, s1 = t;
    if (c < .9995f) {
        const float o = std::acos(std::min(c, 1.f)), so = std::sin(o);
        s0 = std::sin(s0 * o) / so, s1 = std::sin(s1 * o) / so;
    }
    return unit(Quat{a.x * s0 + b.x * s1, a.y * s0 + b.y * s1, a.z * s0 + b.z * s1, a.w * s0 + b.w * s1});
}
/// A rotation as axis times angle (radians), and back.
inline V3 toVector(Quat q) {
    if (q.w < 0) q = {-q.x, -q.y, -q.z, -q.w};
    const float s = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z);
    const float k = s > 1e-6f ? 2.f * std::atan2(s, q.w) / s : 2.f;
    return {q.x * k, q.y * k, q.z * k};
}
inline Quat fromVector(V3 v) {
    const float a = length(v);
    if (a < 1e-6f) return unit(Quat{v.x * .5f, v.y * .5f, v.z * .5f, 1.f});
    const float s = std::sin(a * .5f) / a;
    return {v.x * s, v.y * s, v.z * s, std::cos(a * .5f)};
}
inline float degreesBetween(const Quat &a, const Quat &b) { return 2.f * std::acos(std::min(1.f, std::abs(dot(a, b)))) / degree; }
/// The shortest rotation that takes direction a to direction b (both unit). Opposite: half a turn about `about`.
inline Quat arc(V3 a, V3 b, V3 about = {1, 0, 0}) {
    const float c = dot(a, b);
    if (c < -.9999f) return {about.x, about.y, about.z, 0};
    const V3 n = cross(a, b);
    return unit(Quat{n.x, n.y, n.z, 1.f + c});
}
/// The rotation whose columns are these (orthonormal, right-handed).
inline Quat fromAxes(V3 x, V3 y, V3 z) {
    const float t = x.x + y.y + z.z;
    Quat q;
    if (t > 0) {
        const float s = std::sqrt(t + 1.f) * 2.f;
        q = {(y.z - z.y) / s, (z.x - x.z) / s, (x.y - y.x) / s, .25f * s};
    } else if (x.x > y.y && x.x > z.z) {
        const float s = std::sqrt(1.f + x.x - y.y - z.z) * 2.f;
        q = {.25f * s, (y.x + x.y) / s, (z.x + x.z) / s, (y.z - z.y) / s};
    } else if (y.y > z.z) {
        const float s = std::sqrt(1.f + y.y - x.x - z.z) * 2.f;
        q = {(y.x + x.y) / s, .25f * s, (z.y + y.z) / s, (z.x - x.z) / s};
    } else {
        const float s = std::sqrt(1.f + z.z - x.x - y.y) * 2.f;
        q = {(z.x + x.z) / s, (z.y + y.z) / s, .25f * s, (x.y - y.x) / s};
    }
    return unit(q);
}

// ---- the bones -------------------------------------------------------------------------------------------------------
enum class Bone : std::uint8_t {
    pelvis, spine0, spine1, spine2, spine3, neck, head, clavicleL, clavicleR, upperArmL, upperArmR, forearmL, forearmR,
    handL, handR, thighL, thighR, calfL, calfR, footL, footR, toeL, toeR, count
};
inline constexpr std::size_t bones = std::size_t(Bone::count);
constexpr std::size_t at(Bone b) { return std::size_t(b); }
/// left 0, right 1
constexpr Bone side(Bone left, int s) { return Bone(std::uint8_t(left) + s); }
/// The game's names (its bone hash is the joaat of them, adapters/larp/face_shape.hpp).
inline constexpr std::array<const char *, bones> boneNames{
    "skel_pelvis", "skel_spine0", "skel_spine1", "skel_spine2", "skel_spine3", "skel_neck1", "skel_head", "skel_l_clavicle",
    "skel_r_clavicle", "skel_l_upperarm", "skel_r_upperarm", "skel_l_forearm", "skel_r_forearm", "skel_l_hand", "skel_r_hand",
    "skel_l_thigh", "skel_r_thigh", "skel_l_calf", "skel_r_calf", "skel_l_foot", "skel_r_foot", "skel_l_toe0", "skel_r_toe0"};
/// Its parent among these; -1: the body's root. As in the game, the pelvis and the spine are two branches of the root, so a
/// turned pelvis moves the legs and not the back.
inline constexpr std::array<int, bones> parents{-1, -1, 1, 2, 3, 4, 5, 4, 4, 7, 8, 9, 10, 11, 12, 0, 0, 15, 16, 17, 18, 19, 20};

/// Where the joints are in the T pose. The default is a 1.83 m man; Retarget::body() measures the real one.
struct Body {
    float floor{1.f};         ///< the origin's height above the ground
    std::array<V3, bones> at{};
    float palm{.085f}, knuckles{.095f}, sole{.085f}, toeTip{.075f};  ///< wrist to palm, wrist to fist, ankle to sole
    float scale{1.f};         ///< leg length against the default: places on the ground are scaled by it
    constexpr Body() {
        const float up[bones] = {.98f, 1.05f, 1.14f, 1.25f, 1.36f, 1.545f, 1.635f, 1.475f, 1.475f, 1.47f, 1.47f, 1.47f, 1.47f, 1.47f,
                                 1.47f, .935f, .935f, .505f, .505f, .085f, .085f, .02f, .02f};
        const float out[bones] = {0, 0, 0, 0, 0, 0, 0, .03f, .03f, .19f, .19f, .475f, .475f, .735f, .735f, .095f, .095f, .095f, .095f, .095f, .095f, .095f, .095f};
        const float ahead[bones] = {0, -.01f, -.015f, -.02f, -.025f, -.02f, 0, .01f, .01f, -.025f, -.025f, -.025f, -.025f, -.025f, -.025f, 0, 0, .005f, .005f, -.025f, -.025f, .115f, .115f};
        for (std::size_t i = 0; i < bones; ++i) {
            const bool left = i == 7 || i == 9 || i == 11 || i == 13 || i == 15 || i == 17 || i == 19 || i == 21;
            at[i] = {left ? -out[i] : out[i], ahead[i], up[i] - 1.f};
        }
    }
};

/// What a movement gives for one frame.
struct Pose {
    V3 offset{};                        ///< of the whole body from the ped's place, model space
    Quat root{};                        ///< the whole body's lean, dive and bank about the origin, over the upright ped at its heading
    std::array<Quat, bones> local{};    ///< see the top of this file
    std::array<float, bones> weight{};  ///< 0: the game's own animation, 1: this
    float rootWeight{};                 ///< of offset and root
    std::array<float, 2> curl{};        ///< fingers, left and right: 0 flat, about .25 relaxed, 1 a fist
};

/// Joint positions and rotations in model space (the weights play no part).
struct Joints {
    std::array<V3, bones> at{};
    std::array<Quat, bones> turn{};
};
inline Joints joints(const Pose &p, const Body &b = {}) {
    Joints j;
    for (std::size_t i = 0; i < bones; ++i) {
        const int up = parents[i];
        const V3 from = up < 0 ? V3{} : b.at[std::size_t(up)];
        const Quat &turn = up < 0 ? p.root : j.turn[std::size_t(up)];
        j.at[i] = (up < 0 ? p.offset : j.at[std::size_t(up)]) + rotate(turn, b.at[i] - from);
        j.turn[i] = unit(turn * p.local[i]);
    }
    return j;
}
/// The lowest point of a foot (heel, ball or toe) in model space; on the ground it is -Body::floor.
inline float lowestOfFoot(const Joints &j, const Body &b, int s) {
    const std::size_t f = at(side(Bone::footL, s)), t = at(side(Bone::toeL, s));
    const float heel = (j.at[f] + rotate(j.turn[f], {0, -.05f, -b.sole})).z, ball = (j.at[t] + rotate(j.turn[f], {0, 0, -.02f})).z;
    return std::min({heel, ball, (j.at[t] + rotate(j.turn[t], {0, b.toeTip, -.02f})).z});
}
/// The middle of a palm (or of the knuckles of a fist), and where it faces.
inline V3 palmAt(const Joints &j, const Body &b, int s) {
    const std::size_t h = at(side(Bone::handL, s));
    return j.at[h] + rotate(j.turn[h], {(s ? 1.f : -1.f) * b.palm, 0, -.02f});
}
inline V3 palmFaces(const Joints &j, int s) { return rotate(j.turn[at(side(Bone::handL, s))], {0, 0, -1}); }

// ---- onto the game's skeleton ----------------------------------------------------------------------------------------
/// One bone of the game's bind pose, in model space.
struct BindBone {
    bool there{};
    V3 at{};
    Quat turn{};        ///< its own rotation
    Quat parentTurn{};  ///< that of its direct parent in the game's skeleton, whatever bone that is
};
/// Where the first joints of the fore finger and the little finger are in the bind pose, left and right: they tell how the palms
/// are turned in it, which the wrist alone does not. Without them the palms are taken to face down once the arms are out.
struct BindKnuckles {
    std::array<V3, 2> fore{}, little{};
};
/// Turns a pose's local rotations into the game's local rotations. Between a bone and the next one up in `parents` the game may
/// have others (twist and roll bones, the spine's root): they are taken to stay as they are in the bind pose.
class Retarget {
  public:
    /// False: a bone that everything hangs on is missing, or the numbers are no skeleton.
    bool setup(const std::array<BindBone, bones> &bind, const BindKnuckles *knuckles = nullptr) {
        ready_ = false;
        const auto has = [&](Bone b) { return bind[at(b)].there; };
        for (const Bone b : {Bone::pelvis, Bone::spine3, Bone::head, Bone::upperArmL, Bone::upperArmR, Bone::forearmL, Bone::forearmR, Bone::handL,
                             Bone::handR, Bone::thighL, Bone::thighR, Bone::calfL, Bone::calfR, Bone::footL, Bone::footR})
            if (!has(b)) return false;
        std::array<Quat, bones> straight{};  // takes a limb from where the bind pose holds it to the T pose
        const auto aim = [&](Bone from, Bone to, V3 rest) {
            const V3 d = bind[at(to)].at - bind[at(from)].at;
            if (length(d) > 1e-4f) straight[at(from)] = arc(unit(d), rest, {0, 1, 0});
        };
        for (int s = 0; s < 2; ++s) {
            const V3 out{s ? 1.f : -1.f, 0, 0}, down{0, 0, -1};
            aim(side(Bone::upperArmL, s), side(Bone::forearmL, s), out);
            aim(side(Bone::forearmL, s), side(Bone::handL, s), out);
            Quat &fore = straight[at(side(Bone::forearmL, s))], hand = fore;
            if (knuckles) {
                const std::size_t i = std::size_t(s);
                const V3 wrist = bind[at(side(Bone::handL, s))].at, along = unit((knuckles->fore[i] + knuckles->little[i]) * .5f - wrist, out);
                V3 across = knuckles->fore[i] - knuckles->little[i];  // ahead in the T pose
                across = unit(across - along * dot(across, along), {0, 1, 0});
                const V3 x = along * (s ? 1.f : -1.f);
                hand = inverse(fromAxes(x, across, cross(x, across)));
                // Half of a turned palm sits in the forearm already.
                const Quat turned = hand * inverse(fore);
                const float twist = std::remainder(2.f * std::atan2(turned.x, turned.w), 6.2831853f);
                fore = turnX(twist * .5f / degree) * fore;
            }
            straight[at(side(Bone::handL, s))] = hand_[std::size_t(s)] = hand;
            aim(side(Bone::thighL, s), side(Bone::calfL, s), down);
            aim(side(Bone::calfL, s), side(Bone::footL, s), down);
        }
        for (std::size_t i = 0; i < bones; ++i) {
            there_[i] = bind[i].there;
            const Quat above = parents[i] < 0 ? Quat{} : straight[std::size_t(parents[i])];
            before_[i] = unit(inverse(above * unit(bind[i].parentTurn)));
            after_[i] = unit(straight[i] * unit(bind[i].turn));
        }
        // The proportions: the same lengths, in the T pose.
        const Body plain;
        for (std::size_t i = 0; i < bones; ++i) {
            const int up = parents[i];
            if (!bind[i].there) { body_.at[i] = up < 0 ? plain.at[i] : body_.at[std::size_t(up)] + (plain.at[i] - plain.at[std::size_t(up)]); continue; }
            body_.at[i] = up < 0 || !bind[std::size_t(up)].there ? bind[i].at
                                                                : body_.at[std::size_t(up)] + rotate(straight[std::size_t(up)], bind[i].at - bind[std::size_t(up)].at);
        }
        const auto leg = [](const Body &b) { return b.at[at(Bone::thighR)].z - b.at[at(Bone::footR)].z; };
        body_.scale = leg(body_) / leg(plain);
        body_.floor = body_.sole - body_.at[at(Bone::footR)].z;
        if (!(body_.scale > .4f && body_.scale < 2.f) || !std::isfinite(body_.floor)) return false;
        return ready_ = true;
    }
    bool ready() const { return ready_; }
    bool has(Bone b) const { return there_[at(b)]; }
    const Body &body() const { return body_; }  ///< give it to the Animator: hands and feet then reach where they should
    /// The bone's local rotation in the game's own axes, to be written (or blended by its weight) over the game's.
    Quat local(Bone b, const Pose &p) const { return unit(before_[at(b)] * p.local[at(b)] * after_[at(b)]); }
    /// The other way round: what the game holds now, as a rotation of this file's.
    Quat fromGame(Bone b, const Quat &gameLocal) const { return unit(inverse(before_[at(b)]) * gameLocal * inverse(after_[at(b)])); }

    /// The game's local rotation of a finger bone at `curl` (Pose::curl): joint 0 is the knuckle, 2 the tip; its bind rotation and
    /// that of its direct parent, model space. The thumb folds over the closed fingers.
    Quat finger(int s, bool thumb, int joint, float curl, const Quat &bindTurn, const Quat &bindParentTurn) const {
        static constexpr float bends[2][3] = {{70, 90, 45}, {10, 31, 65}};
        const float m = s ? 1.f : -1.f, a = std::clamp(curl, 0.f, 1.f) * bends[thumb][std::clamp(joint, 0, 2)];
        // In the T pose fingers point out and close downwards.
        const Quat bend = thumb ? fromVector(unit(V3{-.55f, -.45f * m, -.70f * m}) * (a * degree)) : turnY(m * a), &c = hand_[std::size_t(s)];
        return unit(inverse(bindParentTurn) * inverse(c) * bend * c * bindTurn);
    }

  private:
    bool ready_{};
    Body body_{};
    std::array<bool, bones> there_{};
    std::array<Quat, bones> before_{}, after_{};
    std::array<Quat, 2> hand_{};
};
}  // namespace sixm::hero
