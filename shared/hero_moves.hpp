#pragma once
// SixM Heroes: the movements themselves, all our own work, as key poses of a small set of controls (as on an animator's rig):
// the body's lean, the bends of hips, back and head, each arm and leg by its direction, hands and feet that can be nailed to
// a place. Controls are eased between the keys, the outer parts a little after the inner ones; solve() turns them into bones.
// The state machine that plays them is shared/hero_pose.hpp. Pictures of all of them: tools/hero-preview.
//
// Directions are written as (out, ahead, up): `out` is away from the body's middle, so left and right read the same.
// Arms are given in the chest's frame and legs in the pelvis's. Degrees and metres.
#include "hero_rig.hpp"
#include <cstring>
#include <initializer_list>
#include <vector>

namespace sixm::hero {

enum class Move : std::uint8_t {
    none, stand,
    launch, takeoff, hover, slow, cruise, cruiseSwept, boost, boostSwept, climb, descend, glide, brake, dive,
    landHero, landSoft, jumpUp, jumpFall,
    lift, hold, holdFly, hurlCar, hurlPerson, drop,
    punch, chargedPunch, airPunch, slam, clap, heat, reach, reachHold, push, hit, pose,
    cast, ward, cage, gate, storm, upright, count
};
inline constexpr std::size_t moves = std::size_t(Move::count);
inline constexpr std::array<const char *, moves> moveNames{
    "none", "stand", "launch", "takeoff", "hover", "slow", "cruise", "cruise-swept", "boost", "boost-swept", "climb", "descend", "glide",
    "brake", "dive", "land-hero", "land-soft", "jump-up", "jump-fall", "lift", "hold", "hold-fly", "hurl-car", "hurl-person", "drop",
    "punch", "charged-punch", "air-punch", "slam", "clap", "heat", "reach", "reach-hold", "push", "hit", "pose", "cast", "ward", "cage", "gate", "storm", "upright"};

/// The controls of one key pose. Nothing but floats, so keys are mixed number by number (quaternions are then made whole).
struct Ctl {
    Quat root{};
    std::array<Quat, 2> arm{}, palm{}, leg{};
    V3 offset{};
    V3 hips{}, spine{}, head{};  ///< degrees: x bends ahead, y leans to the right, z turns to the left
    std::array<V3, 2> hand{};    ///< where a nailed hand's palm is: model space, or from the shoulder for an aimed one
    std::array<V3, 2> foot{};    ///< where a nailed foot's ball is: out and ahead of the origin, up from the ground
    float look{};                ///< how much the head follows the aim
    std::array<float, 2> clavUp{}, clavAhead{}, elbow{}, roll{}, flex{}, dev{}, nailed{}, aimed{}, curl{};
    std::array<float, 2> knee{}, ankle{}, toe{}, planted{}, footYaw{}, footPitch{};
};
inline constexpr std::size_t ctlFloats = sizeof(Ctl) / sizeof(float), ctlQuats = 7;
using Numbers = std::array<float, ctlFloats>;
static_assert(std::is_trivially_copyable_v<Ctl> && sizeof(Ctl) == sizeof(Numbers));
inline Numbers numbers(const Ctl &c) { Numbers n; std::memcpy(&n, &c, sizeof n); return n; }
inline Ctl control(Numbers n) {
    for (std::size_t q = 0; q < ctlQuats; ++q) {
        float *v = &n[q * 4];
        const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2] + v[3] * v[3]);
        if (l > 1e-6f) for (int i = 0; i < 4; ++i) v[i] /= l;
        else v[0] = v[1] = v[2] = 0, v[3] = 1;
    }
    Ctl c;
    std::memcpy(&c, &n, sizeof c);
    return c;
}
/// The quaternions of `n` on the same side as those of `to`, so mixing goes the short way.
inline void sameSide(Numbers &n, const Numbers &to) {
    for (std::size_t q = 0; q < ctlQuats; ++q) {
        float d = 0;
        for (std::size_t i = 0; i < 4; ++i) d += n[q * 4 + i] * to[q * 4 + i];
        if (d < 0) for (std::size_t i = 0; i < 4; ++i) n[q * 4 + i] = -n[q * 4 + i];
    }
}

/// Parts of the body that a movement can take over on its own.
enum Part : std::uint8_t { bodyPart = 1, spinePart = 2, headPart = 4, armLPart = 8, armRPart = 16, legsPart = 32, upperPart = 30, allParts = 63 };

/// How a key is reached from the one before.
enum class Ease : std::uint8_t {
    smooth,  ///< through it, in one line with its neighbours
    inOut,   ///< slow, fast, slow
    in,      ///< faster and faster: into a blow
    out,     ///< fast first, then settling
};
struct Key { float t{}; Ease ease{}; Numbers n{}; };
struct Clip {
    std::vector<Key> keys;
    float contact{};         ///< when the blow lands, the thing is up or the feet leave; 0: no such moment
    float drag{.025f};       ///< how much later the outer parts move than the body, seconds
    std::uint8_t parts{allParts};
    float length() const { return keys.empty() ? 0.f : keys.back().t; }
};

// ---- writing a key pose -----------------------------------------------------------------------------------------------
inline constexpr int L = 0, R = 1;
inline float sideOf(int s) { return s ? 1.f : -1.f; }
/// The upper arm's rotation: it points along d, and the elbow closes toward `crease`.
inline Quat armFrame(int s, V3 d, V3 crease) {
    d = unit(d);
    V3 y = crease - d * dot(crease, d);
    y = unit(y, unit(cross(d, V3{0, 0, 1}), {0, 1, 0}));
    const V3 x = d * sideOf(s);
    return fromAxes(x, y, cross(x, y));
}
inline Quat legFrame(V3 d, V3 kneecap) {
    const V3 z = unit(d) * -1.f;
    const V3 y = unit(kneecap - z * dot(kneecap, z), {0, 1, 0});
    return fromAxes(cross(y, z), y, z);
}
/// A hand whose fingers point along f and whose palm faces p.
inline Quat palmFrame(int s, V3 f, V3 p) {
    const V3 x = unit(f) * sideOf(s);
    const V3 z = unit((p - x * dot(p, x)) * -1.f);
    return fromAxes(x, cross(z, x), z);
}

struct Draw : Ctl {
    Draw() { *static_cast<Ctl *>(this) = plain(); }
    static Ctl plain() {
        Ctl c;
        for (int s = 0; s < 2; ++s) {
            const std::size_t i = std::size_t(s);
            c.arm[i] = armFrame(s, {sideOf(s) * .2f, .02f, -1}, {sideOf(s) * -.35f, 1, 0});
            c.palm[i] = palmFrame(s, {sideOf(s) * .1f, .1f, -1}, {-sideOf(s), 0, 0});
            c.leg[i] = legFrame({sideOf(s) * .03f, 0, -1}, {sideOf(s) * .1f, 1, 0});
            c.elbow[i] = 14, c.curl[i] = .3f, c.knee[i] = 3;
            c.foot[i] = {sideOf(s) * .13f, .1f, 0};
            c.footYaw[i] = 10;
        }
        return c;
    }
    Draw &body(float ahead, float right = 0, float left = 0) { root = turnZ(left) * turnX(-ahead) * turnY(right); return *this; }
    Draw &move(float out, float ahead, float up) { offset = {out, ahead, up}; return *this; }
    Draw &hip(float ahead, float right = 0, float left = 0) { hips = {ahead, right, left}; return *this; }
    Draw &back(float ahead, float right = 0, float left = 0) { spine = {ahead, right, left}; return *this; }
    Draw &face(float ahead, float right = 0, float left = 0, float follow = -1) { head = {ahead, right, left}; if (follow >= 0) look = follow; return *this; }
    Draw &follow(float w) { look = w; return *this; }
    /// An arm by its direction, elbow bend, which way the elbow closes, and how the palm is turned (+ toward the elbow's crease).
    Draw &armTo(int s, V3 d, float bend, V3 crease, float turn = 0, float wrist = 0, float thumb = 0) {
        const std::size_t i = std::size_t(s);
        const float m = sideOf(s);
        arm[i] = armFrame(s, {d.x * m, d.y, d.z}, {crease.x * m, crease.y, crease.z});
        elbow[i] = bend, roll[i] = turn, flex[i] = wrist, dev[i] = thumb;
        return *this;
    }
    Draw &arms(V3 d, float bend, V3 crease, float turn = 0, float wrist = 0, float thumb = 0) {
        return armTo(L, d, bend, crease, turn, wrist, thumb).armTo(R, d, bend, crease, turn, wrist, thumb);
    }
    Draw &shrug(int s, float up, float ahead) { clavUp[std::size_t(s)] = up, clavAhead[std::size_t(s)] = ahead; return *this; }
    Draw &shrugs(float up, float ahead) { return shrug(L, up, ahead).shrug(R, up, ahead); }
    /// A hand nailed to a place (its elbow still points as the arm above says), with fingers along f and the palm facing p.
    Draw &nail(int s, V3 place, V3 f, V3 p, float w = 1, bool byAim = false) {
        const std::size_t i = std::size_t(s);
        const float m = sideOf(s);
        hand[i] = {place.x * m, place.y, place.z};
        palm[i] = palmFrame(s, {f.x * m, f.y, f.z}, {p.x * m, p.y, p.z});
        nailed[i] = w, aimed[i] = byAim ? 1.f : 0.f;
        return *this;
    }
    Draw &nails(V3 place, V3 f, V3 p, float w = 1) { return nail(L, place, f, p, w).nail(R, place, f, p, w); }
    Draw &legTo(int s, V3 d, float bend, float point, float turnout = .1f) {
        const std::size_t i = std::size_t(s);
        const float m = sideOf(s);
        leg[i] = legFrame({d.x * m, d.y, d.z}, {turnout * m, 1, d.y > .6f ? .8f : 0.f});
        knee[i] = bend, ankle[i] = point, toe[i] = point > 30 ? -8.f : 0.f, planted[i] = 0;
        return *this;
    }
    /// A foot on the ground: its ball there, the heel lifted by `heel` degrees.
    Draw &step(int s, float out, float ahead, float heel = 0, float turnedOut = 10, float high = 0) {
        const std::size_t i = std::size_t(s);
        foot[i] = {out * sideOf(s), ahead, high};
        footYaw[i] = turnedOut, footPitch[i] = heel, planted[i] = 1;
        return *this;
    }
    Draw &kneeOut(int s, float out) { leg[std::size_t(s)] = legFrame({sideOf(s) * .1f, .3f, -1}, {out * sideOf(s), 1, 0}); return *this; }
    Draw &fists() { curl = {1, 1}; return *this; }
    Draw &fingers(float l, float r) { curl = {l, r}; return *this; }
};
/// Left and right changed over.
inline Ctl mirrored(const Ctl &c) {
    const auto q = [](Quat a) { return Quat{a.x, -a.y, -a.z, a.w}; };
    const auto turned = [](V3 v) { return V3{v.x, -v.y, -v.z}; };
    const auto place = [](V3 v) { return V3{-v.x, v.y, v.z}; };
    Ctl m = c;
    m.root = q(c.root), m.offset = place(c.offset), m.hips = turned(c.hips), m.spine = turned(c.spine), m.head = turned(c.head);
    for (std::size_t i = 0; i < 2; ++i) {
        const std::size_t o = 1 - i;
        m.arm[i] = q(c.arm[o]), m.palm[i] = q(c.palm[o]), m.leg[i] = q(c.leg[o]);
        m.hand[i] = place(c.hand[o]), m.foot[i] = place(c.foot[o]);
    }
    for (auto a : {&Ctl::clavUp, &Ctl::clavAhead, &Ctl::elbow, &Ctl::roll, &Ctl::flex, &Ctl::dev, &Ctl::nailed, &Ctl::aimed, &Ctl::curl, &Ctl::knee,
                   &Ctl::ankle, &Ctl::toe, &Ctl::planted, &Ctl::footYaw, &Ctl::footPitch})
        std::swap((m.*a)[0], (m.*a)[1]);
    return m;
}

// ---- playing ---------------------------------------------------------------------------------------------------------
inline Numbers keyed(const Clip &c, float t) {
    const auto &k = c.keys;
    if (k.empty()) return numbers(Draw{});
    if (t <= k.front().t || k.size() == 1) return k.front().n;
    if (t >= k.back().t) return k.back().n;
    std::size_t i = 1;
    while (k[i].t < t) ++i;
    const Key &a = k[i - 1], &b = k[i];
    const float h = b.t - a.t;
    float u = (t - a.t) / h;
    Numbers out, nb = b.n;
    sameSide(nb, a.n);
    if (b.ease == Ease::smooth) {
        // A Hermite curve; a key's own slope is that of its neighbours, none at the ends and next to a key reached otherwise.
        const bool runIn = i >= 2 && a.ease == Ease::smooth, runOut = i + 1 < k.size() && k[i + 1].ease == Ease::smooth;
        Numbers before = runIn ? k[i - 2].n : a.n, after = runOut ? k[i + 1].n : b.n;
        sameSide(before, a.n), sameSide(after, nb);
        const float ha = runIn ? h / (b.t - k[i - 2].t) : 0.f, hb = runOut ? h / (k[i + 1].t - a.t) : 0.f;
        const float u2 = u * u, u3 = u2 * u, h1 = 2 * u3 - 3 * u2 + 1, h2 = u3 - 2 * u2 + u, h3 = -2 * u3 + 3 * u2, h4 = u3 - u2;
        for (std::size_t n = 0; n < ctlFloats; ++n)
            out[n] = a.n[n] * h1 + (nb[n] - before[n]) * ha * h2 + nb[n] * h3 + (after[n] - a.n[n]) * hb * h4;
        return out;
    }
    if (b.ease == Ease::inOut) u = u * u * (3 - 2 * u);
    else if (b.ease == Ease::in) u = u * u * (1.6f - .6f * u);
    else u = 1 - (1 - u) * (1 - u) * (1 + .6f * u);
    for (std::size_t n = 0; n < ctlFloats; ++n) out[n] = a.n[n] + (nb[n] - a.n[n]) * u;
    return out;
}
/// A clip at a time, each part with its own delay: hips lead, then back, upper arms and head, and the hands come last.
inline Ctl play(const Clip &c, float t) {
    Ctl m = control(keyed(c, t));
    if (c.keys.size() < 2 || c.drag <= 0 || t <= 0 || t > c.length() + 3 * c.drag) return m;
    const Ctl one = control(keyed(c, t - c.drag)), two = control(keyed(c, t - 2 * c.drag)), three = control(keyed(c, t - 3 * c.drag));
    m.spine = one.spine, m.head = two.head, m.look = one.look;
    m.clavUp = one.clavUp, m.clavAhead = one.clavAhead;
    m.arm = one.arm, m.elbow = two.elbow, m.roll = two.roll, m.flex = three.flex, m.dev = three.dev, m.curl = two.curl;
    m.knee = one.knee, m.ankle = two.ankle, m.toe = two.toe;
    return m;
}
/// `over` in place of `c` for some parts of the body, by w.
inline Ctl mixed(const Ctl &c, const Ctl &over, std::uint8_t parts, float w = 1) {
    Numbers a = numbers(c), b = numbers(over);
    sameSide(b, a);
    for (std::size_t i = 0; i < ctlFloats; ++i) b[i] = a[i] + (b[i] - a[i]) * w;
    const Ctl m = control(b);
    if (parts == allParts) return m;
    Ctl o = c;
    if (parts & bodyPart) o.root = m.root, o.offset = m.offset, o.hips = m.hips;
    if (parts & spinePart) o.spine = m.spine;
    if (parts & headPart) o.head = m.head, o.look = m.look;
    for (std::size_t i = 0; i < 2; ++i) {
        if (parts & (i ? armRPart : armLPart)) {
            o.arm[i] = m.arm[i], o.palm[i] = m.palm[i], o.hand[i] = m.hand[i];
            for (auto f : {&Ctl::clavUp, &Ctl::clavAhead, &Ctl::elbow, &Ctl::roll, &Ctl::flex, &Ctl::dev, &Ctl::nailed, &Ctl::aimed, &Ctl::curl}) (o.*f)[i] = (m.*f)[i];
        }
        if (parts & legsPart) {
            o.leg[i] = m.leg[i], o.foot[i] = m.foot[i];
            for (auto f : {&Ctl::knee, &Ctl::ankle, &Ctl::toe, &Ctl::planted, &Ctl::footYaw, &Ctl::footPitch}) (o.*f)[i] = (m.*f)[i];
        }
    }
    return o;
}

// ---- from controls to bones ------------------------------------------------------------------------------------------
/// Where the player looks and aims, as a direction in model space.
struct Aim { V3 dir{0, 1, 0}; };
/// How far the joints may go (degrees); solve() keeps to it whatever the keys say.
namespace limit {
inline constexpr float elbow = 150, knee = 150, headTurn = 78, wrist = 88, wristSide = 35, ankleDown = 65, ankleUp = 42, rollIn = 100, rollOut = 110;
}

struct Bend { V3 mid; bool reached{}; };
/// The middle joint of a limb from a to b, bent toward `pole`.
inline Bend bendTo(V3 a, V3 b, float l1, float l2, V3 pole) {
    const V3 d = b - a;
    const float full = length(d), n = std::clamp(full, std::abs(l1 - l2) + .02f, (l1 + l2) * .998f);
    const V3 dir = unit(d, {0, 0, -1});
    const float along = (l1 * l1 - l2 * l2 + n * n) / (2 * n), off = std::sqrt(std::max(0.f, l1 * l1 - along * along));
    const V3 side = unit(pole - dir * dot(pole, dir), unit(cross(dir, V3{1, 0, 0}), {0, 1, 0}));
    return {a + dir * along + side * off, full <= (l1 + l2) * .998f};
}

inline Pose solve(const Ctl &c, const Body &b, const Aim &aim) {
    Pose p;
    p.root = c.root, p.offset = c.offset;
    p.offset.z *= b.scale;
    auto &l = p.local;
    const auto bent = [](V3 v) { return turnZ(v.z) * turnX(-v.x) * turnY(v.y); };
    l[at(Bone::pelvis)] = bent(c.hips);
    const Quat pelvis = p.root * l[at(Bone::pelvis)];
    // The back: least at the waist, most at the chest.
    static constexpr float share[4] = {.16f, .26f, .30f, .28f};
    Quat chest = p.root;
    V3 place = p.offset;
    V3 last{};
    for (int i = 0; i < 4; ++i) {
        const std::size_t n = at(Bone::spine0) + std::size_t(i);
        l[n] = bent(c.spine * share[i]);
        place = place + rotate(chest, b.at[n] - last);
        last = b.at[n];
        chest = chest * l[n];
    }
    const V3 chestAt = place;
    // Neck and head: what the key says, drawn toward where the player looks.
    {
        const V3 to = rotate(inverse(chest), aim.dir);
        V3 look = toVector(arc({0, 1, 0}, to, {0, 0, 1}));
        const float most = limit::headTurn * degree, whole = length(look);
        if (whole > most) look = look * (most / whole);
        Quat turn = slerp(bent(c.head), bent(c.head * .25f) * fromVector(look), std::clamp(c.look, 0.f, 1.f));
        V3 all = toVector(turn);
        if (length(all) > most) turn = fromVector(all * (most / length(all)));
        l[at(Bone::neck)] = slerp(Quat{}, turn, .45f);
        l[at(Bone::head)] = inverse(l[at(Bone::neck)]) * turn;
    }
    const Quat byAim = [&] {
        const float yaw = std::clamp(std::atan2(-aim.dir.x, aim.dir.y) / degree, -80.f, 80.f);
        const float pitch = std::clamp(std::asin(std::clamp(aim.dir.z, -1.f, 1.f)) / degree, -70.f, 75.f);
        return turnZ(yaw) * turnX(pitch);
    }();
    for (int s = 0; s < 2; ++s) {
        const std::size_t i = std::size_t(s), clav = at(side(Bone::clavicleL, s)), up = at(side(Bone::upperArmL, s)), fore = at(side(Bone::forearmL, s)),
                          hand = at(side(Bone::handL, s));
        const float m = sideOf(s);
        // The shoulder goes along with a raised arm, or the arm looks stuck on.
        const auto shoulder = [&](const Quat &armInChest) {
            const V3 d = rotate(armInChest, {m, 0, 0});
            const float e = std::clamp((d.z + .15f) / 1.15f, 0.f, 1.f);
            const float lifted = c.clavUp[i] + 30.f * e * e * (3 - 2 * e), ahead = c.clavAhead[i] + 14.f * std::max(0.f, d.y) * (1 - .5f * e) - 10.f * std::max(0.f, -d.y);
            return turnZ(m * ahead) * turnY(-m * lifted);
        };
        Quat inChest = c.arm[i];
        float elbow = std::clamp(c.elbow[i], 0.f, limit::elbow);
        float roll = c.roll[i];
        Quat wrist = turnY(m * c.flex[i]) * turnZ(m * c.dev[i]);
        const float w = std::clamp(c.nailed[i], 0.f, 1.f);
        if (w > .001f) {
            const Quat collar = shoulder(inChest);
            const V3 base = chestAt + rotate(chest, b.at[clav] - b.at[at(Bone::spine3)]), from = base + rotate(chest * collar, b.at[up] - b.at[clav]);
            // An aimed hand is given from the shoulder of a man standing straight and turned with the aim.
            const float by = c.aimed[i];
            const Quat turned = slerp(Quat{}, byAim, by);
            V3 to = c.hand[i];
            if (by > .001f) to = to * (1 - by) + (from + rotate(turned, to)) * by;
            const Quat palm = unit(turned * c.palm[i]);
            to = to - rotate(palm, {m * b.palm, 0, -.02f});
            const float l1 = length(b.at[fore] - b.at[up]), l2 = length(b.at[hand] - b.at[fore]);
            const V3 crease = rotate(chest * inChest, {0, 1, 0});
            const V3 mid = bendTo(from, to, l1, l2, crease * -1.f).mid;
            const V3 d1 = unit(mid - from), reach = to - mid, d2 = unit(reach);
            const Quat frame = armFrame(s, d1, dot(d1, d2) > .9995f ? crease : d2);
            const float bend = std::min(std::acos(std::clamp(dot(d1, d2), -1.f, 1.f)) / degree, limit::elbow);
            const Quat held = inverse(frame * turnZ(m * bend)) * palm;
            const float twist = std::remainder(2.f * std::atan2(held.x, held.w) / degree, 360.f);
            const float kept = std::clamp(twist, -limit::rollIn, limit::rollOut);
            const Quat rest = turnX(-twist) * held;
            inChest = slerp(inChest, inverse(chest) * frame, w);
            elbow += (bend - elbow) * w;
            roll += (kept - roll) * w;
            wrist = slerp(wrist, rest, w);
        }
        const V3 off = toVector(wrist);
        const float most = limit::wrist * degree, whole = length(off);
        if (whole > most) wrist = fromVector(off * (most / whole));
        roll = std::clamp(roll, -limit::rollIn, limit::rollOut);
        l[clav] = shoulder(inChest);
        l[up] = unit(inverse(l[clav]) * inChest);
        l[fore] = turnZ(m * elbow) * turnX(roll * .5f);
        l[hand] = turnX(roll * .5f) * wrist;
        p.curl[i] = std::clamp(c.curl[i], 0.f, 1.f);
    }
    for (int s = 0; s < 2; ++s) {
        const std::size_t i = std::size_t(s), thigh = at(side(Bone::thighL, s)), calf = at(side(Bone::calfL, s)), foot = at(side(Bone::footL, s)),
                          toe = at(side(Bone::toeL, s));
        const float m = sideOf(s);
        Quat up = c.leg[i];
        float knee = std::clamp(c.knee[i], 0.f, limit::knee), toes = c.toe[i];
        Quat ankle = turnX(-std::clamp(c.ankle[i], -limit::ankleUp, limit::ankleDown));
        const float w = std::clamp(c.planted[i], 0.f, 1.f);
        if (w > .001f) {
            const float heel = c.footPitch[i];
            const Quat sole = turnZ(-m * c.footYaw[i]) * turnX(-heel);
            const V3 ball{c.foot[i].x * b.scale, c.foot[i].y * b.scale, c.foot[i].z * b.scale - b.floor + .02f};
            const V3 to = ball - rotate(sole, b.at[toe] - b.at[foot]);
            const V3 hip = p.offset + rotate(p.root, b.at[at(Bone::pelvis)]) + rotate(pelvis, b.at[thigh] - b.at[at(Bone::pelvis)]);
            const float l1 = length(b.at[calf] - b.at[thigh]), l2 = length(b.at[foot] - b.at[calf]);
            const V3 cap = rotate(turnZ(-m * c.footYaw[i] * .6f) * c.leg[i], {0, 1, 0});
            const V3 mid = bendTo(hip, to, l1, l2, cap).mid;
            const V3 d1 = unit(mid - hip), d2 = unit(to - mid);
            const float straight = dot(d1, d2);
            const Quat frame = legFrame(d1, straight > .9995f ? cap : d2 * -1.f);
            const float bend = std::min(std::acos(std::clamp(straight, -1.f, 1.f)) / degree, limit::knee);
            up = slerp(up, inverse(pelvis) * frame, w);
            V3 turn = toVector(inverse(frame * turnX(-bend)) * sole);
            turn.x = std::clamp(turn.x, -limit::ankleDown * degree, limit::ankleUp * degree);
            turn.y = std::clamp(turn.y, -25.f * degree, 25.f * degree), turn.z = std::clamp(turn.z, -30.f * degree, 30.f * degree);
            ankle = slerp(ankle, fromVector(turn), w);
            knee += (bend - knee) * w;
            toes += (std::clamp(heel, 0.f, 55.f) - toes) * w;
        }
        l[thigh] = up;
        l[calf] = turnX(-knee);
        l[foot] = ankle;
        l[toe] = turnX(std::clamp(toes, -30.f, 60.f));
    }
    for (Quat &q : l) q = unit(q);
    return p;
}

// ---- the movements ---------------------------------------------------------------------------------------------------
using Library = std::array<Clip, moves>;
inline Library makeLibrary() {
    Library all;
    const auto put = [&](Move m, std::initializer_list<Key> keys, float contact = 0, float drag = .025f, std::uint8_t parts = allParts) {
        all[std::size_t(m)] = {keys, contact, drag, parts};
    };
    const auto k = [](float t, const Ctl &c, Ease e = Ease::smooth) { return Key{t, e, numbers(c)}; };
    using enum Ease;
    const V3 inAhead{-.35f, 1, 0};  // an elbow that closes forwards and a little inwards: a hanging arm

    // -- on the ground ----------------------------------------------------------------------------------------------------
    // Proud: weight on both feet, chest up, arms held off the body as if there were too much muscle in the way.
    Draw proud = Draw{}.move(0, -.005f, -.012f).hip(-4).back(-7).face(3, 0, 0, .55f).step(L, .16f, .13f, 0, 14).step(R, .16f, .06f, 0, 16)
                     .arms({.36f, -.08f, -1}, 26, {-.45f, 1, 0}, 8, 6).shrugs(-2, -8).fingers(.62f, .62f);
    put(Move::stand, {k(0, proud)});

    // Feet still down: everything folds up, arms swing back, eyes already where it goes.
    Draw folded = Draw{}.move(0, -.06f, -.34f).body(16).hip(14).back(20).face(-22, 0, 0, .5f).step(L, .15f, .12f, 14).step(R, .15f, .02f, 22)
                      .arms({.38f, -.85f, -.7f}, 22, {-.2f, .6f, -1}, 10).shrugs(4, -12).fists();
    Draw tall = Draw{}.move(0, .03f, .07f).body(-4).back(-14).face(-14, 0, 0, .4f).step(L, .13f, .1f, 48).step(R, .13f, .05f, 52)
                    .armTo(R, {.12f, .25f, 1}, 12, {-.7f, .7f, 0}, 40).armTo(L, {.3f, -.25f, -1}, 16, inAhead).fists();
    put(Move::launch, {k(0, proud), k(.13f, folded, inOut), k(.17f, folded), k(.24f, tall, in)}, .15f, .008f);

    // -- in the air: these are the body's own shape; which way it lies and banks is added by the Animator ------------------------
    Draw shot = Draw{}.back(-15).hip(-6).face(-16, 0, 0, .5f).armTo(R, {.06f, .16f, 1}, 3, {-.7f, .7f, 0}, 45).shrug(R, 8, 0)
                    .armTo(L, {.24f, -.24f, -1}, 14, inAhead).legTo(L, {.02f, -.06f, -1}, 5, 58).legTo(R, {.02f, -.1f, -1}, 4, 58).fists();
    Draw kneeUp = Draw{}.back(-9).hip(-2).face(-12, 0, 0, .6f).armTo(R, {.10f, .22f, 1}, 8, {-.7f, .7f, 0}, 45).shrug(R, 5, 0)
                      .armTo(L, {.34f, -.2f, -1}, 24, inAhead).legTo(L, {.06f, .72f, -.75f}, 88, 40).legTo(R, {.03f, -.05f, -1}, 8, 55).fists();
    Draw crushed = Draw{}.body(6).move(0, 0, -.12f).back(18).hip(8).face(-20, 0, 0, .4f).arms({.4f, -.7f, -.8f}, 40, {-.2f, .7f, -1}).fists()
                       .legTo(L, {.1f, .7f, -.8f}, 88, 0).legTo(R, {.1f, .62f, -.85f}, 84, 5);
    put(Move::takeoff, {k(0, crushed), k(.12f, shot, out), k(.26f, shot), k(.52f, kneeUp)}, 0, .02f);

    // Standing on nothing: chest open, one leg long, the other hanging from a soft knee.
    Draw hover = Draw{}.back(-9).hip(-3).face(2, 0, 0, .75f).arms({.42f, -.12f, -1}, 24, {-.45f, 1, 0}, 14, 8).shrugs(0, -8).fingers(.3f, .3f)
                     .legTo(R, {.03f, -.02f, -1}, 7, 46).legTo(L, {.05f, .30f, -1}, 42, 40);
    put(Move::hover, {k(0, hover)});

    // Leaning into it, arms and legs left a little behind.
    Draw slow = Draw{}.back(-11).hip(-2).face(0, 0, 0, .85f).arms({.44f, -.42f, -1}, 20, {-.4f, 1, -.2f}, 16, 4).shrugs(0, -10).fingers(.45f, .45f)
                    .legTo(R, {.03f, -.14f, -1}, 10, 52).legTo(L, {.05f, .10f, -1}, 34, 46);
    Draw slowIn = Draw(slow).back(6).arms({.46f, .05f, -1}, 34, inAhead, 10);
    put(Move::slow, {k(0, slowIn), k(.22f, Draw(slow).back(-15), out), k(.5f, slow)});

    // One fist ahead, the other arm back along the body, one knee soft.
    Draw cruise = Draw{}.back(-17, -7, 9).hip(-6, 0, -4).face(-8, 0, 0, .9f)
                      .armTo(R, {.02f, .30f, 1}, 3, {-.7f, .7f, 0}, 45).shrug(R, 10, 6)
                      .armTo(L, {.30f, -.30f, -1}, 24, {-.5f, .9f, 0}, 0, 6).shrug(L, -4, -12).fists()
                      .legTo(L, {.02f, -.13f, -1}, 5, 58).legTo(R, {.05f, .10f, -1}, 36, 54);
    Draw cocked = Draw{}.back(2, 6, -22).hip(2, 0, 4).face(-14, 0, 0, .8f)
                      .armTo(R, {.55f, -.55f, -.6f}, 118, {-.3f, 1, .5f}, 10).shrug(R, 2, -14)
                      .armTo(L, {.2f, .75f, -.2f}, 60, {-.8f, .3f, .5f}, -20).fists()
                      .legTo(L, {.05f, .32f, -1}, 52, 40).legTo(R, {.05f, .02f, -1}, 26, 50);
    Draw thrust = Draw(cruise).back(-24, -10, 14).armTo(L, {.24f, -.46f, -1}, 10, {-.5f, .9f, 0}).legTo(R, {.04f, -.10f, -1}, 12, 60);
    thrust.armTo(R, {-.02f, .22f, 1}, 0, {-.7f, .7f, 0}, 45).shrug(R, 16, 6);
    put(Move::cruise, {k(0, slow), k(.13f, cocked), k(.29f, thrust, in), k(.62f, cruise)});

    // The other way to do it: arms swept back like wings, palms in, chest first.
    Draw swept = Draw{}.back(-20).hip(-7).face(-10, 0, 0, .9f).arms({.40f, -.42f, -1}, 6, {-.4f, 1, 0}, 20, -6).shrugs(-2, -16).fingers(.08f, .08f)
                     .legTo(L, {-.02f, -.15f, -1}, 5, 60).legTo(R, {.0f, -.02f, -1}, 20, 58);
    put(Move::cruiseSwept, {k(0, slow), k(.12f, Draw(slow).back(8).arms({.7f, .35f, -.6f}, 40, inAhead, 20)), k(.30f, Draw(swept).back(-26).arms({.24f, -.5f, -1}, 2, inAhead, 20), in), k(.6f, swept)});

    // Both fists ahead, legs shut: an arrow.
    Draw boost = Draw{}.back(-14).hip(-6).face(-10, 0, 0, .8f).arms({-.17f, .28f, 1}, 4, {-.7f, .7f, 0}, 45).shrugs(12, 6).fists()
                     .legTo(L, {-.05f, -.14f, -1}, 4, 62).legTo(R, {-.05f, -.10f, -1}, 8, 62);
    Draw gather = Draw{}.back(14).hip(8).face(-20, 0, 0, .7f).arms({.42f, .10f, -.7f}, 132, {-.5f, .8f, .4f}, 30).shrugs(4, 4).fists()
                      .legTo(L, {.04f, .55f, -1}, 78, 40).legTo(R, {.04f, .42f, -1}, 66, 44);
    put(Move::boost, {k(0, cruise), k(.14f, gather, inOut), k(.27f, Draw(boost).back(-22).legTo(L, {-.05f, -.22f, -1}, 0, 64).legTo(R, {-.05f, -.2f, -1}, 0, 64), in), k(.6f, boost)});
    Draw needle = Draw{}.back(-13).hip(-5).face(-12, 0, 0, .8f).arms({.17f, -.30f, -1}, 3, {-.4f, 1, 0}, 10).shrugs(-6, -18).fists()
                      .legTo(L, {-.05f, -.13f, -1}, 3, 62).legTo(R, {-.05f, -.10f, -1}, 6, 62);
    put(Move::boostSwept, {k(0, swept), k(.14f, gather, inOut), k(.28f, Draw(needle).back(-21), in), k(.6f, needle)});

    // Straight up: the fist leads, one knee drawn up.
    Draw climb = Draw{}.back(-12, -5, 6).hip(-4).face(-18, 0, 0, .7f).armTo(R, {.05f, .16f, 1}, 4, {-.7f, .7f, 0}, 45).shrug(R, 9, 2)
                     .armTo(L, {.32f, -.22f, -1}, 20, inAhead).fists().legTo(L, {.04f, .40f, -1}, 58, 48).legTo(R, {.02f, -.09f, -1}, 6, 58);
    put(Move::climb, {k(0, Draw(hover).back(8).armTo(R, {.5f, -.3f, -.7f}, 110, {-.3f, 1, .4f}).legTo(L, {.05f, .5f, -1}, 70, 30)), k(.18f, Draw(climb).back(-14, -6, 7), in), k(.5f, climb)});

    // Down on its feet: arms out for balance, legs looking for the ground.
    Draw descend = Draw{}.back(4).hip(-2).face(16, 0, 0, .45f).arms({.80f, -.10f, -.62f}, 32, {-.2f, 1, -.2f}, -10, -14).shrugs(4, -4).fingers(.2f, .2f)
                       .legTo(R, {.07f, .03f, -1}, 14, 30).legTo(L, {.08f, .42f, -1}, 56, 22);
    put(Move::descend, {k(0, Draw(descend).back(-6).arms({.6f, .1f, -.8f}, 40, inAhead)), k(.35f, descend)});

    // Arms wide, coasting.
    Draw glide = Draw{}.back(-14).hip(-4).face(-6, 0, 0, .85f).arms({1, -.22f, -.42f}, 10, {-.1f, 1, 0}, 0, -6).shrugs(2, -8).fingers(.06f, .06f)
                     .legTo(L, {.05f, -.10f, -1}, 8, 56).legTo(R, {.05f, .0f, -1}, 20, 52);
    put(Move::glide, {k(0, Draw(glide).arms({.7f, .2f, -.7f}, 34, inAhead)), k(.4f, glide)});

    // Reins pulled: the legs swing through under it, the hands push the air away, then it rocks back up straight.
    Draw stop = Draw{}.body(-42).back(18).hip(16).face(10, 0, 0, .8f).arms({.62f, .75f, -.30f}, 40, {-.2f, .4f, 1}, -40, -62).shrugs(6, 8).fingers(.05f, .05f)
                    .legTo(L, {.10f, .85f, -1}, 30, 8).legTo(R, {.10f, .50f, -1}, 52, 14);
    Draw rock = Draw{}.body(-5).back(-11).hip(-4).face(4, 0, 0, .8f).arms({.60f, .05f, -.85f}, 34, inAhead, 0, -20).fingers(.25f, .25f)
                    .legTo(L, {.05f, .16f, -1}, 40, 40).legTo(R, {.03f, -.14f, -1}, 16, 46);
    put(Move::brake, {k(0, Draw(stop).body(0).back(-4).legTo(L, {.05f, -.05f, -1}, 20, 40).legTo(R, {.05f, .05f, -1}, 40, 40)), k(.20f, stop, out), k(.42f, Draw(stop).body(-27)), k(.74f, rock), k(1.05f, hover)}, 0, .035f);

    // Head first, one fist through whatever comes, the other ready at the ribs.
    Draw dive = Draw{}.back(-9, 5, -10).hip(-4).face(-10, 0, 0, .6f).armTo(R, {.0f, .12f, 1}, 2, {-.7f, .7f, 0}, 45).shrug(R, 12, 4)
                    .armTo(L, {.62f, -.45f, -.7f}, 104, {-.3f, 1, .5f}, 10).fists().legTo(L, {.0f, -.12f, -1}, 6, 60).legTo(R, {.0f, .02f, -1}, 26, 58);
    put(Move::dive, {k(0, Draw(gather)), k(.2f, dive, in), k(.5f, dive)});

    // -- coming down --------------------------------------------------------------------------------------------------------
    // One fist, one knee, one foot. Then nothing moves for a beat; the head comes up first, then the man.
    Draw struck = Draw{}.move(0, -.02f, -.58f).body(28, 3).hip(24).back(27, 13, 12).face(24, 0, 0, 0).step(L, .20f, .30f, 0, 14).kneeOut(L, .45f)
                      .step(R, .24f, -.46f, 58, 14).kneeOut(R, .35f)
                      .armTo(R, {.35f, .6f, -.9f}, 20, {-.8f, .5f, 0}).nail(R, {.11f, .44f, -.93f}, {-.1f, .25f, -1}, {-1, 0, -.1f}).shrug(R, -10, 16)
                      .armTo(L, {.85f, -.75f, .28f}, 14, {0, .3f, -1}, -20).shrug(L, 0, -14).fists();
    Draw deep = Draw(struck).move(0, .0f, -.63f).body(31, 4).back(33, 14, 13).face(34).armTo(L, {.8f, -.85f, .55f}, 8, {0, .3f, -1}, -20).shrug(L, 4, -16);
    Draw raisedEyes = Draw(struck).body(28, 3).back(23, 13, 11).face(-34, 0, 0, .25f);
    Draw rising = Draw{}.move(0, .02f, -.24f).body(14).hip(12).back(16, 0, 4).face(-14, 0, 0, .5f).step(L, .19f, .29f, 0, 14).kneeOut(L, .3f).step(R, .20f, -.18f, 38, 14)
                      .armTo(R, {.35f, .15f, -1}, 38, inAhead).armTo(L, {.45f, -.25f, -1}, 34, inAhead).fists();
    Draw risen = Draw(proud).step(L, .17f, .22f, 0, 14).step(R, .17f, -.02f, 0, 18).move(0, .06f, -.03f);
    Draw reaching = Draw{}.body(14).back(8).hip(6).face(8, 0, 0, .3f).step(L, .20f, .30f, 0, 14).step(R, .22f, -.36f, 40, 14).move(0, -.04f, -.30f)
                        .armTo(R, {.45f, .4f, -.2f}, 95, {-.4f, .6f, .6f}).armTo(L, {.9f, -.35f, .1f}, 24, {0, .6f, -1}).fists();
    put(Move::landHero, {k(0, reaching), k(.07f, struck, in), k(.15f, deep, out), k(.34f, struck), k(.62f, Draw(struck).back(26, 13, 12)), k(.88f, raisedEyes), k(1.02f, raisedEyes),
                         k(1.38f, rising), k(1.80f, Draw(risen).back(-11)), k(2.15f, risen)}, 0, .02f);

    Draw soak = Draw{}.move(0, -.03f, -.20f).body(10).hip(10).back(12).face(2, 0, 0, .5f).step(L, .17f, .17f, 0, 14).step(R, .17f, -.05f, 18, 16)
                    .arms({.75f, -.15f, -.75f}, 34, inAhead, -10, -14).fingers(.25f, .25f);
    put(Move::landSoft, {k(0, Draw(soak).move(0, 0, -.02f).body(1).hip(0).back(0).step(L, .16f, .16f, 26).step(R, .16f, -.02f, 34)), k(.14f, soak, out),
                         k(.42f, Draw(proud).move(0, 0, .0f).step(L, .16f, .16f).step(R, .16f, -.02f, 6)), k(.72f, Draw(proud).step(L, .16f, .16f, 0, 14).step(R, .16f, -.02f, 0, 16))});

    // -- the great jump ----------------------------------------------------------------------------------------------------
    // Up like a thrown spear: chest first, arms torn down and back, one knee driving.
    Draw spring = Draw{}.body(12).back(-20).hip(-8).face(-16, 0, 0, .5f).arms({.36f, -.62f, -1}, 10, {-.3f, 1, -.3f}, 10).shrugs(-2, -16).fists()
                      .legTo(L, {.06f, -.12f, -1}, 6, 58).legTo(R, {.06f, -.2f, -1}, 4, 58);
    Draw drive = Draw{}.body(16).back(-9).hip(4).face(-12, 0, 0, .6f).arms({.55f, -.45f, -.85f}, 30, {-.3f, 1, -.3f}, 10).shrugs(0, -12).fists()
                     .legTo(L, {.08f, .85f, -.55f}, 98, 34).legTo(R, {.05f, -.24f, -1}, 24, 54);
    put(Move::jumpUp, {k(0, Draw(spring).back(-6)), k(.1f, spring, out), k(.34f, drive), k(1.1f, Draw(drive).body(6).back(2).arms({.85f, -.1f, -.45f}, 42, {-.2f, 1, 0}, 0, -10))});
    // Over the top and down: arms up like a hawk's wings, then one fist cocked for the ground.
    Draw open = Draw{}.body(4).back(6).hip(8).face(14, 0, 0, .4f).arms({.95f, -.12f, .30f}, 34, {-.1f, 1, -.2f}, -10, -10).fingers(.4f, .4f)
                    .legTo(L, {.12f, .82f, -.7f}, 96, 16).legTo(R, {.10f, .30f, -1}, 66, 34);
    Draw ready = Draw{}.body(12).back(10, 0, -14).hip(6).face(16, 0, 0, .3f).armTo(R, {.55f, -.45f, .5f}, 96, {-.2f, .7f, .8f}, 20).armTo(L, {.85f, .35f, -.1f}, 26, {-.4f, 1, 0}, -10).fists()
                     .legTo(L, {.12f, .62f, -1}, 62, 0).legTo(R, {.14f, .05f, -1}, 52, 18);
    put(Move::jumpFall, {k(0, Draw(drive).body(6).back(2).arms({.85f, -.1f, -.45f}, 42, {-.2f, 1, 0}, 0, -10)), k(.32f, open), k(.95f, ready)});

    // -- strength ------------------------------------------------------------------------------------------------------------
    const V3 over{.42f, .04f, .985f};  // the palms under what is held overhead, from the ped's origin
    const V3 back_{.35f, -1, .1f}, up_{0, 0, 1};
    Draw held = Draw{}.move(0, .0f, -.075f).back(-10).hip(-4).face(-4, 0, 0, .55f).step(L, .27f, .20f, 0, 20).step(R, .27f, -.10f, 0, 26).kneeOut(L, .3f).kneeOut(R, .3f)
                    .arms({.5f, .15f, 1}, 22, {-1, .3f, .2f}, 30).shrugs(6, 0).fingers(.12f, .12f).nails(over, back_, up_);
    Draw squat = Draw{}.move(0, -.17f, -.50f).body(36).hip(24).back(18).face(-22, 0, 0, .3f).step(L, .25f, .12f, 0, 20).step(R, .25f, .02f, 6, 22).kneeOut(L, .5f).kneeOut(R, .5f)
                     .arms({.35f, .6f, -1}, 14, {-.4f, .8f, .6f}, 60).shrugs(-10, 18).fingers(.45f, .45f).nails({.36f, .47f, -.64f}, {0, 1, -.1f}, {0, -.15f, 1});
    Draw heave = Draw(squat).move(0, -.13f, -.44f).body(30).back(6).face(-26).nails({.37f, .45f, -.50f}, {0, 1, .1f}, {0, -.1f, 1});
    Draw under = Draw{}.move(0, .02f, -.20f).body(2).hip(4).back(-14).face(-24, 0, 0, .2f).step(L, .25f, .18f, 0, 18).step(R, .25f, -.08f, 10, 20).kneeOut(L, .4f).kneeOut(R, .4f)
                     .arms({.7f, .5f, -.4f}, 125, {-.4f, .6f, 1}, 40).shrugs(8, 6).fingers(.12f, .12f).nails({.42f, .34f, .42f}, {.5f, -.5f, .5f}, up_);
    put(Move::lift, {k(0, proud), k(.19f, squat, inOut), k(.32f, heave), k(.52f, under, in), k(.72f, Draw(held).move(0, .01f, .0f).back(-10).nails({over.x, over.y, over.z + .02f}, back_, up_), out),
                     k(1.0f, held)}, .70f, .0f);
    put(Move::hold, {k(0, held)}, 0, 0);
    Draw heldFly = Draw(held).move(0, 0, 0).back(-9).legTo(R, {.05f, -.05f, -1}, 10, 48).legTo(L, {.07f, .28f, -1}, 44, 40);
    put(Move::holdFly, {k(0, heldFly)}, 0, 0);

    Draw wound = Draw{}.move(0, -.10f, -.12f).body(-13).hip(-8).back(-24).face(4, 0, 0, .4f).step(L, .22f, .24f, 0, 12).step(R, .24f, -.16f, 0, 28).kneeOut(R, .4f)
                     .arms({.5f, -.2f, 1}, 40, {-1, .1f, .3f}, 30).shrugs(8, -6).fingers(.12f, .12f).nails({.42f, -.18f, .85f}, {.3f, -1, .3f}, {0, .35f, 1});
    Draw letGo = Draw{}.move(0, .16f, -.08f).body(16).hip(10).back(20).face(-14, 0, 0, .7f).step(L, .20f, .40f, 0, 10).step(R, .20f, -.24f, 44, 16)
                     .arms({.2f, .8f, .6f}, 14, {-1, .2f, .3f}, 10).shrugs(6, 16).fingers(.05f, .05f).nails({.36f, .60f, .60f}, {.1f, .3f, 1}, {0, 1, .15f});
    Draw through = Draw{}.move(0, .22f, -.20f).body(28).hip(16).back(34).face(-26, 0, 0, .7f).step(L, .20f, .40f, 0, 10).step(R, .20f, -.24f, 56, 16).kneeOut(L, .3f)
                       .arms({.35f, .75f, -.75f}, 18, {-.6f, .6f, .4f}, -10).shrugs(-4, 16).fingers(.2f, .2f);
    Draw after = Draw(proud).step(L, .18f, .34f, 0, 12).step(R, .19f, -.12f, 14, 18).move(0, .10f, -.06f).body(4).back(2);
    put(Move::hurlCar, {k(0, held), k(.17f, wound, inOut), k(.27f, letGo, in), k(.42f, through, out), k(.62f, through), k(1.05f, after)}, .27f, .008f);
    // A man is lighter: swung round from the right, the whole back turning, and out over the left side.
    Draw slingBack = Draw(wound).back(-17, 9, -30).hip(-6, 0, -10).nail(R, {.36f, -.34f, .88f}, {.3f, -1, .3f}, {0, .35f, 1}).nail(L, {.18f, .08f, .88f}, {.1f, -1, .2f}, {0, .1f, 1});
    Draw sling = Draw(letGo).back(12, -8, 26).hip(8, 0, 12).nail(R, {.06f, .70f, .62f}, {-.1f, .5f, 1}, {0, 1, 0}).nail(L, {.43f, .38f, .55f}, {.2f, .3f, 1}, {0, 1, .1f});
    Draw slung = Draw(through).back(24, -6, 44).armTo(R, {-.55f, .7f, -.6f}, 24, {-.8f, .3f, .3f}).armTo(L, {.6f, -.8f, -.5f}, 50, {-.3f, 1, .3f});
    put(Move::hurlPerson, {k(0, held), k(.16f, slingBack, inOut), k(.26f, sling, in), k(.40f, slung, out), k(.55f, slung), k(.95f, after)}, .26f, .012f);
    put(Move::drop, {k(0, held), k(.22f, Draw(under).nails({.42f, .42f, .25f}, {.3f, .8f, .2f}, up_)), k(.42f, squat), k(.55f, squat), k(.95f, proud)}, .42f, 0);

    // The fist lands with the hips already past it.
    Draw guard = Draw{}.move(0, 0, -.06f).body(4).back(6, 0, -12).hip(4, 0, -10).face(2, 0, 8, .8f).step(L, .15f, .24f, 0, 4).step(R, .19f, -.16f, 12, 26)
                     .armTo(R, {.35f, -.15f, -.95f}, 98, {-.35f, 1, .2f}, 10).armTo(L, {.25f, .45f, -.85f}, 104, {-.5f, .5f, 1}, 10).fists();
    Draw drawn = Draw{}.move(.02f, -.08f, -.10f).body(2, 3).back(2, 5, -40).hip(2, 0, -18).face(2, 0, 40, .7f).step(L, .15f, .26f, 6, 4).step(R, .20f, -.18f, 0, 34)
                     .armTo(R, {.62f, -.85f, -.3f}, 112, {-.2f, .9f, .5f}, 0).shrug(R, 6, -12).armTo(L, {.1f, .95f, -.15f}, 50, {-.7f, .2f, .5f}, -20).fists();
    Draw landed = Draw{}.move(-.02f, .14f, -.11f).body(12, -2).back(8, -3, 40).hip(4, 0, 20).face(4, 0, -34, .8f).step(L, .15f, .28f, 0, 4).step(R, .17f, -.16f, 46, 10)
                      .armTo(R, {.3f, .95f, 0}, 5, {-.7f, .1f, -.7f}, -30).shrug(R, 4, 22).nail(R, {-.05f, .74f, .46f}, {-.02f, 1, 0}, {0, 0, -1}, 1, true)
                      .armTo(L, {.45f, -.75f, -.6f}, 112, {-.3f, 1, .4f}, 10).shrug(L, 0, -12).fists();
    Draw past = Draw(landed).move(-.03f, .17f, -.13f).body(15, -3).back(10, -4, 52).nail(R, {-.18f, .68f, .38f}, {-.3f, 1, -.12f}, {0, -.1f, -1}, 1, true);
    // An aimed hand is measured from the shoulder.
    landed.hand[1] = {-.12f, .66f, .02f}, past.hand[1] = {-.26f, .60f, -.06f};
    Draw settled = Draw(proud).step(L, .16f, .24f, 0, 10).step(R, .18f, -.10f, 0, 20).move(0, .05f, -.03f);
    put(Move::punch, {k(0, guard), k(.085f, drawn, out), k(.185f, landed, in), k(.27f, past, out), k(.36f, past), k(.70f, settled)}, .20f, 0);
    Draw coil = Draw(drawn).move(.05f, -.16f, -.24f).body(6, 5).back(8, 8, -54).hip(6, 0, -24).step(L, .17f, .28f, 4, 4).step(R, .22f, -.24f, 0, 40).kneeOut(R, .5f)
                    .armTo(R, {.7f, -1, -.1f}, 122, {-.1f, .9f, .5f}, 0).shrug(R, 8, -18);
    Draw smash = Draw(landed).move(-.04f, .30f, -.22f).body(20, -4).back(10, -4, 50).step(L, .16f, .50f, 0, 4).step(R, .17f, -.26f, 58, 8).kneeOut(L, .15f);
    Draw smashed = Draw(smash).move(-.05f, .34f, -.25f).body(24, -5).back(14, -5, 60);
    smashed.hand[1] = {-.24f, .62f, -.05f};
    Draw smashedUp = Draw(settled).step(L, .17f, .46f, 0, 10).step(R, .18f, .0f, 20, 20).move(0, .22f, -.07f);
    put(Move::chargedPunch, {k(0, guard), k(.30f, coil), k(.45f, Draw(coil).move(.05f, -.17f, -.25f)), k(.66f, Draw(coil).move(.06f, -.19f, -.27f).back(8, 8, -58)), k(.80f, smash, in),
                             k(.90f, smashed, out), k(1.12f, smashed), k(1.65f, smashedUp)}, .80f, 0);
    // In the air there is nothing to stand on: the legs scissor against the shoulders.
    Draw airDrawn = Draw(drawn).body(-8, 6).move(0, -.05f, 0).legTo(L, {.06f, .55f, -1}, 70, 34).legTo(R, {.06f, -.25f, -1}, 40, 48);
    Draw airLanded = Draw(landed).body(26, -8).move(0, .12f, 0).legTo(L, {.05f, -.42f, -1}, 34, 54).legTo(R, {.05f, .30f, -1}, 62, 40);
    Draw airPast = Draw(past).body(32, -10).move(0, .16f, 0).legTo(L, {.05f, -.5f, -1}, 28, 56).legTo(R, {.05f, .24f, -1}, 66, 42);
    put(Move::airPunch, {k(0, Draw(hover).fists()), k(.085f, airDrawn, out), k(.185f, airLanded, in), k(.28f, airPast, out), k(.40f, airPast), k(.80f, hover)}, .20f, 0);

    // Both fists, from as high as they go.
    Draw reared = Draw{}.move(0, -.03f, .05f).body(-7).hip(-8).back(-26).face(-6, 0, 0, .1f).step(L, .20f, .12f, 34, 12).step(R, .20f, .02f, 38, 14)
                      .arms({-.05f, -.15f, 1}, 46, {-.6f, -.6f, .3f}, 30).shrugs(14, -6).fists();
    Draw pounded = Draw{}.move(0, -.10f, -.52f).body(38).hip(26).back(33).face(6, 0, 0, 0).step(L, .26f, .16f, 0, 24).step(R, .26f, -.02f, 14, 28).kneeOut(L, .7f).kneeOut(R, .7f)
                       .arms({.1f, .8f, -.8f}, 10, {-.8f, .5f, .1f}, 0).shrugs(-6, 18).fists().nails({.10f, .52f, -.92f}, {-.05f, .15f, -1}, {-1, 0, 0});
    Draw poundedDeep = Draw(pounded).move(0, -.09f, -.54f).body(39).back(35).face(14);
    Draw dip = Draw(folded).step(L, .20f, .12f, 6, 14).step(R, .20f, .02f, 10, 16).move(0, -.05f, -.24f);
    Draw slamUp = Draw(risen).step(L, .24f, .14f, 0, 18).step(R, .24f, -.02f, 0, 20).move(0, 0, -.03f);
    put(Move::slam, {k(0, proud), k(.15f, dip, inOut), k(.36f, reared, out), k(.50f, pounded, in), k(.57f, poundedDeep, out), k(.80f, poundedDeep), k(.98f, Draw(pounded).move(0, -.09f, -.53f).face(-26).back(30)),
                     k(1.45f, slamUp)}, .50f, .0f);

    Draw wide = Draw{}.move(0, -.06f, -.06f).body(-4).hip(-4).back(-22).face(4, 0, 0, .7f).step(L, .20f, .22f, 0, 12).step(R, .21f, -.14f, 8, 24)
                    .arms({1, -.45f, .12f}, 22, {-.1f, 1, .2f}, 0, -20).shrugs(4, -20).fingers(.04f, .04f);
    Draw clapped = Draw{}.move(0, .10f, -.12f).body(12).hip(8).back(14).face(-6, 0, 0, .8f).step(L, .20f, .26f, 0, 12).step(R, .20f, -.16f, 34, 20)
                       .arms({.2f, .95f, .05f}, 12, {-1, .2f, 0}, 0).shrugs(2, 26).fingers(.02f, .02f).nails({.015f, .56f, .02f}, {-.02f, 1, .25f}, {-1, 0, 0});
    for (auto *a : {&clapped}) a->aimed = {1, 1}, a->hand = {V3{.175f, .52f, -.02f}, V3{-.175f, .52f, -.02f}};
    Draw rebound = Draw(clapped).body(6).back(4).move(0, .05f, -.08f).nails({.0f, 0, 0}, {.25f, 1, .1f}, {-1, .5f, 0});
    rebound.aimed = {1, 1}, rebound.hand = {V3{.0f, .52f, .02f}, V3{.0f, .52f, .02f}};
    put(Move::clap, {k(0, proud), k(.20f, wide, out), k(.35f, clapped, in), k(.44f, rebound, out), k(.60f, rebound), k(1.0f, settled)}, .35f, 0);

    // Everything braced behind the eyes.
    Draw braced = Draw{}.move(0, .03f, -.07f).body(7).hip(4).back(3).face(6, 0, 0, 1).step(L, .19f, .24f, 0, 10).step(R, .21f, -.16f, 6, 26)
                      .arms({.50f, -.62f, -1}, 24, {-.3f, 1, -.2f}, 14, 14).shrugs(4, -16).fists();
    put(Move::heat, {k(0, Draw(braced).back(-8).body(0).arms({.4f, -.3f, -1}, 40, inAhead)), k(.22f, braced, out)});

    // -- telekinesis ---------------------------------------------------------------------------------------------------------
    Draw calling = Draw{}.move(0, .03f, -.05f).body(5).hip(3, 0, 8).back(1, 0, 16).face(2, 0, -14, .9f).step(L, .17f, .14f, 0, 14).step(R, .18f, .10f, 0, 6)
                       .armTo(R, {.35f, 1, .1f}, 16, {-.6f, .1f, 1}, -20).shrug(R, 6, 18).nail(R, {.02f, .60f, .06f}, {.05f, 1, .75f}, {0, 1, -.3f}, 1, true)
                       .armTo(L, {.55f, -.32f, -1}, 34, {-.4f, 1, 0}, 0, -24).fingers(.16f, .10f);
    Draw callingFar = Draw(calling).back(4, 0, 26).body(8);
    callingFar.hand[1] = {.0f, .66f, .05f};
    put(Move::reach, {k(0, Draw(calling).back(-4, 0, -10).nail(R, {.10f, .25f, -.12f}, {.1f, 1, .9f}, {0, 1, -.2f}, 1, true).fingers(.3f, .5f)), k(.20f, callingFar, out), k(.42f, calling)}, .2f, .012f);
    Draw gripping = Draw(calling).back(-2, 0, 12).fingers(.22f, .42f);
    gripping.hand[1] = {.12f, .52f, -.02f}, gripping.palm[1] = palmFrame(R, {-.05f, .9f, .9f}, {0, .9f, -.5f});
    put(Move::reachHold, {k(0, gripping)}, 0, 0);
    Draw pullIn = Draw(calling).move(0, -.06f, -.08f).body(-3).back(-6, 0, -26).fingers(.3f, .55f);
    pullIn.hand[1] = {.14f, .20f, -.02f};
    Draw shove = Draw(calling).move(0, .16f, -.10f).body(14).hip(6, 0, 16).back(8, 0, 34).step(L, .17f, -.12f, 36, 14).step(R, .17f, .34f, 0, 6).fingers(.3f, .0f)
                     .armTo(L, {.6f, -.75f, -.7f}, 40, {-.4f, 1, 0}, 0, -20);
    shove.hand[1] = {-.05f, .68f, .02f}, shove.palm[1] = palmFrame(R, {.05f, .35f, 1}, {0, 1, -.15f});
    put(Move::push, {k(0, gripping), k(.13f, pullIn, inOut), k(.24f, shove, in), k(.33f, Draw(shove).move(0, .18f, -.12f).body(17), out), k(.50f, shove), k(.95f, settled)}, .24f, .0f);

    // -- struck in the air, and showing off ------------------------------------------------------------------------------------
    Draw jolted = Draw{}.body(-30, 10, 12).move(0, -.12f, 0).back(26, -10, 18).hip(10).face(22, 14, 10, 0).armTo(L, {.8f, .75f, .05f}, 40, {-.3f, .6f, .6f}).armTo(R, {.95f, .35f, .3f}, 54, {-.3f, .8f, .3f})
                      .fingers(.3f, .3f).legTo(L, {.12f, .72f, -.9f}, 60, 20).legTo(R, {.15f, .38f, -1}, 84, 30);
    Draw reeling = Draw{}.body(-16, -6, 6).move(0, -.08f, 0).back(-12, 6, -8).face(-10, -6, 0, .2f).arms({.8f, -.2f, -.5f}, 44, {-.2f, 1, 0}, -10).fingers(.4f, .4f)
                       .legTo(L, {.10f, .15f, -1}, 60, 36).legTo(R, {.10f, .35f, -1}, 40, 40);
    put(Move::hit, {k(0, hover), k(.08f, jolted, out), k(.17f, jolted), k(.40f, reeling), k(.80f, hover)}, .06f, .02f);

    // Fists on the hips, chin up, the wind in a cape that may not even be there.
    Draw heroic = Draw{}.move(0, .0f, -.015f).hip(-5).back(-11).face(-5, 0, 0, .15f).step(L, .23f, .12f, 0, 18).step(R, .23f, .06f, 0, 20)
                      .arms({.95f, -.55f, -.95f}, 88, {-.9f, .75f, -.45f}, 30).shrugs(0, -12).fists().nails({.185f, .05f, .03f}, {-.55f, .75f, -.35f}, {-.2f, -.55f, -.9f});
    put(Move::pose, {k(0, proud), k(.16f, Draw(proud).move(0, 0, -.06f).back(4).face(10)), k(.46f, Draw(heroic).back(-15).face(-9)), k(.8f, heroic)}, 0, .02f);

    // -- spells (adapters/larp/hex_host.inl) -----------------------------------------------------------------------------------
    // Standing on nothing, straight as a pillar: the legs hang together, the arms low and a little open, palms to the ground.
    Draw upright = Draw{}.back(-8).hip(-2).face(3, 0, 0, .8f).arms({.40f, .10f, -1}, 20, {-.3f, 1, 0}, -52, -46).shrugs(-2, -8).fingers(.14f, .14f)
                       .legTo(R, {-.01f, -.03f, -1}, 5, 54).legTo(L, {.0f, .05f, -1}, 15, 50);
    put(Move::upright, {k(0, upright)});

    // Lightning: gathered at the hip, then the open hand goes out and the shoulder after it; the other arm is thrown back.
    Draw gathered = Draw{}.move(.01f, -.06f, -.07f).body(1, 2).back(1, 4, -30).hip(2, 0, -14).face(1, 0, 32, .8f).step(L, .16f, .22f, 0, 6).step(R, .20f, -.16f, 0, 30)
                        .armTo(R, {.60f, -.62f, -.62f}, 104, {-.2f, .9f, .5f}, -30, -30).shrug(R, 4, -12).armTo(L, {.32f, .62f, -.62f}, 62, {-.6f, .5f, .6f}, -20, -20).fingers(.3f, .45f);
    Draw cast = Draw{}.move(-.01f, .10f, -.09f).body(8, -1).back(3, -2, 26).hip(3, 0, 12).face(3, 0, -24, .9f).step(L, .16f, .28f, 0, 4).step(R, .18f, -.18f, 30, 14)
                    .armTo(R, {.12f, 1, .05f}, 8, {-.6f, .1f, -.6f}).shrug(R, 6, 20).nail(R, {.01f, .66f, .04f}, {.02f, .45f, 1}, {0, 1, -.35f}, 1, true)
                    .armTo(L, {.62f, -.66f, -.62f}, 30, {-.3f, 1, 0}, -20, -34).shrug(L, 0, -14).fingers(.22f, .04f);
    Draw castKick = Draw(cast).back(-1, 1, 16).body(4).move(0, .05f, -.08f);  // the bolt pushes back
    castKick.hand[1] = {.05f, .56f, .09f};
    put(Move::cast, {k(0, guard), k(.075f, gathered, out), k(.16f, cast, in), k(.24f, castKick, out), k(.44f, cast), k(.85f, settled)}, .16f, 0);

    // The ward: arms crossed before the chest, then torn open, and it stands.
    Draw crossed = Draw{}.move(0, -.04f, -.12f).body(6).hip(6).back(13).face(8, 0, 0, .5f).step(L, .19f, .18f, 0, 14).step(R, .20f, -.10f, 6, 22).kneeOut(L, .2f).kneeOut(R, .2f)
                       .arms({.30f, .62f, -.62f}, 112, {-1, .3f, .5f}, 20).shrugs(2, 18).fists().nails({-.13f, .30f, .36f}, {-.62f, .1f, .78f}, {-.1f, -1, 0});
    crossed.hand[0].y = .37f;  // one wrist before the other
    Draw opened = Draw{}.move(0, .04f, -.09f).body(1).hip(-3).back(-15).face(-3, 0, 0, .8f).step(L, .23f, .22f, 0, 14).step(R, .24f, -.12f, 0, 24).kneeOut(L, .2f).kneeOut(R, .2f)
                      .arms({.95f, .46f, -.10f}, 34, {-.2f, .4f, 1}, -30, -52).shrugs(2, -10).fingers(.05f, .05f);
    put(Move::ward, {k(0, proud), k(.15f, crossed, out), k(.21f, crossed), k(.32f, opened, in), k(.42f, Draw(opened).back(-18).arms({.98f, .30f, -.04f}, 26, {-.2f, .4f, 1}, -30, -52), out),
                     k(.78f, opened), k(1.2f, settled)}, .30f, .008f);

    // The cage is drawn up out of the ground: both hands low before the body, claws up, then lifted as if it were heavy, and shut.
    Draw scoop = Draw{}.move(0, -.08f, -.24f).body(20).hip(14).back(16).face(-16, 0, 0, .6f).step(L, .22f, .22f, 0, 16).step(R, .23f, -.10f, 8, 24).kneeOut(L, .3f).kneeOut(R, .3f)
                     .arms({.42f, .62f, -.9f}, 26, {-.5f, .6f, .6f}, 60, 10).shrugs(-6, 14).fingers(.38f, .38f);
    Draw raised = Draw{}.move(0, .04f, -.05f).body(-1).hip(-4).back(-14).face(2, 0, 0, .8f).step(L, .20f, .24f, 0, 14).step(R, .21f, -.12f, 4, 22)
                      .arms({.52f, .62f, .22f}, 74, {-.3f, -.1f, 1}, 30, 6).shrugs(8, 6).fingers(.40f, .40f);
    Draw shut = Draw(raised).fists().back(-9).arms({.44f, .60f, .05f}, 84, {-.3f, -.1f, 1}, 30);
    put(Move::cage, {k(0, proud), k(.16f, scoop, out), k(.22f, scoop), k(.42f, raised, inOut), k(.60f, raised), k(.70f, shut, in), k(.86f, shut), k(1.25f, settled)}, .40f, .012f);

    // The gate: one hand cuts it open from top to bottom, then the whole man goes in, shoulder first.
    Draw high = Draw{}.move(0, -.02f, -.03f).body(-2).back(-10, -4, -14).hip(-3, 0, -6).face(-4, 0, 14, .8f).step(L, .16f, .16f, 0, 8).step(R, .19f, -.12f, 6, 26)
                    .armTo(R, {.22f, .50f, .95f}, 22, {-.6f, .6f, .3f}, 0, -20).shrug(R, 8, 4).armTo(L, {.42f, -.12f, -1}, 34, inAhead, -20, -30).fingers(.2f, .10f);
    Draw cut = Draw(high).move(0, .06f, -.08f).body(9).back(12, 5, 20).face(-4, 0, -12, .8f).armTo(R, {.52f, .86f, -.50f}, 14, {-.6f, .3f, .4f}, 0, -10).shrug(R, -2, 16);
    Draw entering = Draw{}.move(0, .30f, -.12f).body(17).hip(8).back(6, 0, 16).face(-10, 0, -8, .6f).step(L, .14f, .52f, 0, 6).step(R, .15f, -.20f, 48, 10)
                        .armTo(R, {.30f, .95f, -.12f}, 30, {-.6f, .2f, .5f}, 0, -30).armTo(L, {.45f, -.70f, -.8f}, 28, inAhead).fingers(.2f, .1f);
    Draw arrived = Draw(settled).move(0, .06f, -.05f).back(-10);
    put(Move::gate, {k(0, proud), k(.11f, high, out), k(.22f, cut, in), k(.35f, entering, inOut), k(.50f, arrived, out), k(.90f, settled)}, .35f, .006f);

    // The storm is called down: a hand to the sky, held, then torn down at the ground.
    Draw called = Draw{}.move(0, 0, .0f).body(-4).hip(-4).back(-18, 3, -6).face(-22, 0, 0, .35f).step(L, .20f, .18f, 0, 14).step(R, .21f, -.10f, 0, 22)
                      .armTo(R, {.18f, .06f, 1}, 8, {-.6f, .6f, 0}, 10, -58).shrug(R, 14, 0).armTo(L, {.55f, .10f, -.9f}, 30, {-.3f, 1, 0}, 40, -10).fingers(.10f, .06f);
    Draw torn = Draw{}.move(0, .12f, -.16f).body(14).hip(8).back(20, -4, 20).face(-12, 0, -10, .8f).step(L, .20f, .30f, 0, 10).step(R, .21f, -.18f, 30, 18)
                    .armTo(R, {.36f, .85f, -.62f}, 12, {-.6f, .3f, .4f}, 0, -20).shrug(R, -4, 16).armTo(L, {.62f, -.60f, -.7f}, 34, inAhead).fingers(.3f, .7f);
    put(Move::storm, {k(0, proud), k(.24f, called, out), k(.42f, Draw(called).back(-21, 3, -8)), k(.56f, torn, in), k(.66f, Draw(torn).body(17), out), k(.86f, torn), k(1.3f, settled)}, .55f, .008f);
    return all;
}
inline const Clip &clip(Move m) {
    static const Library all = makeLibrary();
    return all[std::size_t(m) < moves ? std::size_t(m) : 0];
}
}  // namespace sixm::hero
