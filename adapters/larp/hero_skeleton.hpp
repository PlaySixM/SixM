#pragma once
// SixM Heroes, pose engine, the part without the game: a movement's pose (shared/hero_rig.hpp) on the game's own skeleton.
//
//   Rig      one body's skeleton, read once per model from its BIND pose: which game bone every pose bone is, the bones between
//            them, the fingers, the bones over the hips and the muscle bones of the arms. A skeleton that does not look like a
//            person's in every checked way is refused with the reason, so a wrong address ends as a log line.
//   Frame    what one frame writes: for each bone a local rotation (and a place for the few that move) with its own weight.
//   Tracks   where in the game's animation frame each of those bones has its numbers.
//   Bodies   the fixed table of posed bodies the game's threads look into: no allocation, no waiting beyond a copy, and a body
//            nobody refreshes stops by itself.
//
// Bones keep their lengths: only the topmost bone and the ones right under it are placed, never a limb.
//
// Credits. What a skeleton, an animation frame and a frame's bone map look like in memory comes from the MIT projects
// VI Emotes ((c) 2026 VI Emotes Contributors) and Riptide / Kerosene ((c) ACDevkit): THIRD_PARTY_NOTICES.md. The code is SixM's.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <thread>
#include "../../shared/hero_rig.hpp"

namespace sixm::larp::hero_pose {
using hero::Bone;
using hero::Quat;
using hero::V3;

inline constexpr int maxNodes = 96, maxHelpers = 64, maxDepth = 48;
inline constexpr float unseen = .002f, whole = .999f;  ///< a weight below the first writes nothing, from the second on it replaces

inline bool finite(const Quat &q) { return std::isfinite(q.x + q.y + q.z + q.w); }
inline bool finite(V3 v) { return std::isfinite(v.x + v.y + v.z); }
inline Quat negated(const Quat &q) { return {-q.x, -q.y, -q.z, -q.w}; }
/// The same rotation, written on the side of `like`: helper bones read the sign.
inline Quat sided(const Quat &q, const Quat &like) { return hero::dot(q, like) < 0 ? negated(q) : q; }

// ---- the rig ---------------------------------------------------------------------------------------------------------
enum class Kind : std::uint8_t {
    mapped,   ///< a pose bone
    between,  ///< a game bone between two pose bones (the spine's root, the lower neck): as in the bind pose
    finger,
    above,    ///< between the hips and the topmost bone
    top,      ///< the topmost bone: carries the whole body
};
struct Node {
    std::int16_t bone{-1};
    Kind kind{};
    std::uint8_t src{};    ///< mapped, between: the pose bone whose weight counts; finger: the side
    std::uint8_t joint{};  ///< finger: 0..2
    bool thumb{};
    bool hung{};           ///< its parent is one of the bones over the hips
    Quat bind{};           ///< local, as the rig holds it
    V3 bindAt{};
    Quat turn{}, parentTurn{};  ///< in model space (x right, y ahead, z up)
    V3 at{}, parentAt{};
};
struct Helper {
    std::int16_t bone{-1};
    Quat bind{};
    V3 at{};
};
struct Rig {
    std::uintptr_t skel{};
    std::uint32_t count{};
    std::uint64_t layout{};
    int nodes{}, helpers{};
    Node node[maxNodes]{};
    Helper helper[maxHelpers]{};
    hero::Retarget retarget{};
    Quat round{};            ///< how the game turns the topmost bone
    Quat hips{};             ///< the turn still missing to face ahead
    bool hipsTurned{}, backwards{}, shortSpine{};
};

inline constexpr Quat halfTurn{0, 0, 1, 0};

/// Reads the rig through `s`: int prefix() (the body's own bones), int parent(int), bool bind(int, Quat &, V3 &),
/// int find(const char *) (-1: none), bool now(int, Quat &) (the bone's local rotation at this moment).
/// Null when it is a person's skeleton, else why not. Script fiber only.
template <class S> const char *build(S &s, Rig &r) {
    r = Rig{};
    const int n = s.prefix();
    if (n < 24 || n > 4096) return "the number of bones is not a person's";
    struct Model { Quat turn{}, parentTurn{}, local{}; V3 at{}, parentAt{}, place{}; };
    // A bone's bind pose in the rig's own axes, from the topmost bone down.
    const auto model = [&](int bone, Model &m) {
        int chain[maxDepth], k = 0;
        for (int b = bone; b >= 0; b = s.parent(b)) {
            if (k == maxDepth || b >= n || (k && b >= chain[k - 1])) return false;
            chain[k++] = b;
        }
        m = Model{};
        while (k--) {
            Quat q;
            V3 p;
            if (!s.bind(chain[k], q, p) || !finite(q) || !finite(p) || std::abs(hero::dot(q, q) - 1.f) > .03f || hero::length(p) > 3.f) return false;
            m.parentTurn = m.turn, m.parentAt = m.at;
            m.at = m.at + hero::rotate(m.turn, p);
            m.turn = hero::unit(m.turn * hero::unit(q));
            m.local = hero::unit(q), m.place = p;
        }
        return true;
    };
    int bone[hero::bones];
    for (std::size_t i = 0; i < hero::bones; ++i) {
        bone[i] = s.find(hero::boneNames[i]);
        if (bone[i] >= n) bone[i] = -1;
    }
    if (bone[hero::at(Bone::neck)] < 0) bone[hero::at(Bone::neck)] = s.find("skel_neck0");
    if (bone[hero::at(Bone::spine3)] < 0) {  // three spine bones: the pose's four turns still all count (evaluate)
        r.shortSpine = true;
        bone[hero::at(Bone::spine3)] = bone[hero::at(Bone::spine2)];
        bone[hero::at(Bone::spine2)] = bone[hero::at(Bone::spine1)];
        bone[hero::at(Bone::spine1)] = -1;
    }
    Model m[hero::bones];
    for (std::size_t i = 0; i < hero::bones; ++i) {
        if (bone[i] < 0) {
            if ((i == hero::at(Bone::spine1) && r.shortSpine) || i == hero::at(Bone::toeL) || i == hero::at(Bone::toeR)) continue;
            return "a bone of the body is missing";
        }
        if (!model(bone[i], m[i])) return "the bind pose can't be read";
    }
    const auto at = [&](Bone b) { return m[hero::at(b)].at; };

    // The bones over the hips, and that everything hangs off the same topmost one.
    int above[16], overs = 0;
    for (int b = s.parent(bone[hero::at(Bone::pelvis)]); b >= 0; b = s.parent(b)) {
        if (overs == 16) return "too many bones over the hips";
        above[overs++] = b;
    }
    if (!overs) return "the hips are the topmost bone";
    const auto isAbove = [&](int b) { return std::find(above, above + overs, b) != above + overs; };

    // Which way the rig was made: upright along z, its right arm on +x (facing ahead) or on -x (facing backwards).
    const V3 up = at(Bone::head) - at(Bone::pelvis), right = at(Bone::upperArmR) - at(Bone::upperArmL);
    if (hero::length(up) < .3f || hero::length(up) > 1.2f || up.z < .93f * hero::length(up)) return "the bind pose is not upright";
    if (hero::length(right) < .15f || hero::length(right) > .8f || std::abs(right.x) < .95f * hero::length(right)) return "the shoulders are not level";
    r.backwards = right.x < 0;
    const Quat facing = r.backwards ? halfTurn : Quat{}, back = hero::inverse(facing);
    const auto toBody = [&](Model &b) {
        b.turn = hero::unit(back * b.turn), b.parentTurn = hero::unit(back * b.parentTurn);
        b.at = hero::rotate(back, b.at), b.parentAt = hero::rotate(back, b.parentAt);
    };
    for (std::size_t i = 0; i < hero::bones; ++i) if (bone[i] >= 0) toBody(m[i]);
    for (int side = 0; side < 2; ++side) {
        const auto span = [&](Bone a, Bone b) { return hero::length(at(hero::side(b, side)) - at(hero::side(a, side))); };
        const float arm = span(Bone::upperArmL, Bone::forearmL), fore = span(Bone::forearmL, Bone::handL), thigh = span(Bone::thighL, Bone::calfL),
                    calf = span(Bone::calfL, Bone::footL);
        if (!(arm > .12f && arm < .5f && fore > .12f && fore < .5f && thigh > .2f && thigh < .7f && calf > .2f && calf < .7f)) return "a limb has no person's length";
        if (at(hero::side(Bone::footL, side)).z > at(hero::side(Bone::thighL, side)).z - .4f) return "the legs do not hang down";
        if (bone[hero::at(hero::side(Bone::toeL, side))] >= 0 &&
            at(hero::side(Bone::toeL, side)).y - at(hero::side(Bone::footL, side)).y < .02f) return "the feet do not point ahead";
    }

    std::array<hero::BindBone, hero::bones> binds{};
    for (std::size_t i = 0; i < hero::bones; ++i)
        if (bone[i] >= 0) binds[i] = {true, m[i].at, m[i].turn, m[i].parentTurn};
    hero::BindKnuckles knuckles;  // how the palms are turned in the bind pose, when the hands have the fingers for it
    bool palms = true;
    for (int side = 0; side < 2; ++side)
        for (int little = 0; little < 2; ++little) {
            const int b = s.find(little ? (side ? "skel_r_finger41" : "skel_l_finger41") : (side ? "skel_r_finger11" : "skel_l_finger11"));
            Model k;
            if (b < 0 || !model(b, k)) { palms = false; continue; }
            toBody(k);
            (little ? knuckles.little : knuckles.fore)[std::size_t(side)] = k.at;
        }
    if (!r.retarget.setup(binds, palms ? &knuckles : nullptr)) return "the pose can't be fitted to it";

    const auto has = [&](int b) {
        for (int i = 0; i < r.nodes; ++i) if (r.node[i].bone == b) return true;
        return false;
    };
    const auto add = [&](int b, Kind kind, std::uint8_t src, const Model &from, std::uint8_t joint = 0, bool thumb = false) {
        if (r.nodes == maxNodes) return false;
        Node &d = r.node[r.nodes++];
        d.bone = std::int16_t(b), d.kind = kind, d.src = src, d.joint = joint, d.thumb = thumb;
        d.hung = kind != Kind::above && kind != Kind::top && isAbove(s.parent(b));
        d.bind = from.local, d.bindAt = from.place, d.turn = from.turn, d.parentTurn = from.parentTurn, d.at = from.at, d.parentAt = from.parentAt;
        return true;
    };
    constexpr const char *tooMany = "too many bones";
    for (std::size_t i = 0; i < hero::bones; ++i)
        if (bone[i] >= 0 && !add(bone[i], Kind::mapped, std::uint8_t(i), m[i])) return tooMany;
    for (std::size_t i = 0; i < hero::bones; ++i) {
        if (bone[i] < 0) continue;
        int b = s.parent(bone[i]);
        for (; b >= 0 && !isAbove(b) && !has(b); b = s.parent(b)) {
            Model mid;
            if (!model(b, mid)) return "the bind pose can't be read";
            toBody(mid);
            if (!add(b, Kind::between, std::uint8_t(i), mid)) return tooMany;
        }
        if (b < 0) return "the body does not hang off one bone";
    }
    for (int side = 0; side < 2; ++side)
        for (int f = 0; f < 5; ++f)
            for (int j = 0; j < 3; ++j) {
                char name[24];
                std::snprintf(name, sizeof name, "skel_%c_finger%d%d", side ? 'r' : 'l', f, f ? j + 1 : j);
                const int b = s.find(name);
                Model fm;
                if (b < 0 || b >= n || has(b) || !model(b, fm)) continue;  // simpler hands have fewer
                toBody(fm);
                if (!add(b, Kind::finger, std::uint8_t(side), fm, std::uint8_t(j), f == 0)) return tooMany;
            }
    for (int i = 0; i < overs; ++i) {
        Model o;
        if (!model(above[i], o)) return "the bind pose can't be read";  // in the rig's own axes: they carry its facing
        if (!add(above[i], i + 1 == overs ? Kind::top : Kind::above, 0, o)) return tooMany;
    }
    // The muscle and roll bones of the arms (not what is carried or worn).
    const int held[] = {s.find("ph_l_hand"), s.find("ph_r_hand"), s.find("ik_l_hand"), s.find("ik_r_hand")};
    for (int b = 0; b < n && r.helpers < maxHelpers; ++b) {
        if (has(b) || std::find(std::begin(held), std::end(held), b) != std::end(held)) continue;
        const int p = s.parent(b);
        bool arm = false;
        for (const Bone a : {Bone::clavicleL, Bone::clavicleR, Bone::upperArmL, Bone::upperArmR, Bone::forearmL, Bone::forearmR, Bone::handL, Bone::handR})
            arm |= p == bone[hero::at(a)];
        for (int i = 0; i < r.helpers && !arm; ++i) arm = r.helper[i].bone == p;
        Quat q;
        V3 at2;
        if (arm && s.bind(b, q, at2) && finite(q) && finite(at2) && std::abs(hero::dot(q, q) - 1.f) < .03f)
            r.helper[r.helpers++] = {std::int16_t(b), hero::unit(q), at2};
    }
    // The game's animation may turn the topmost bone round to face ahead; the pose has to leave that turn there, else easing
    // in and out would spin the body, and whatever else hangs off that bone would be behind it.
    const Node &top = r.node[r.nodes - 1];
    Quat live;
    if (s.now(top.bone, live) && finite(live) && std::abs(hero::dot(live, live) - 1.f) < .05f) {
        const Quat by = hero::unit(live) * hero::inverse(top.bind);
        if (std::abs(by.z) > std::abs(by.w)) r.round = halfTurn;
    }
    r.hipsTurned = (r.round.w < .5f) != r.backwards;
    r.hips = r.hipsTurned ? halfTurn : Quat{};
    return nullptr;
}

// ---- one frame -------------------------------------------------------------------------------------------------------
struct Write {
    std::int16_t node{-1};
    Quat turn{};
    float turnW{};
    V3 at{};
    float atW{};
};
struct Frame {
    int n{};
    bool partial{};  ///< something is only half ours: must not go on top of itself twice
    Write w[maxNodes]{};
};
/// `pose` at `master` (0..1 over all its weights) for this rig. False, and nothing to write, when a number in it is not one.
inline bool evaluate(const Rig &r, const hero::Pose &pose, float master, Frame &f) {
    f.n = 0, f.partial = false;
    hero::Pose p = pose;
    if (!std::isfinite(master) || !finite(p.root) || !finite(p.offset) || !std::isfinite(p.rootWeight + p.curl[0] + p.curl[1])) return false;
    for (std::size_t i = 0; i < hero::bones; ++i) {
        if (!finite(p.local[i]) || !std::isfinite(p.weight[i])) return false;
        if (hero::dot(p.local[i], p.local[i]) < .25f) return false;
        p.local[i] = hero::unit(p.local[i]);
        p.weight[i] = std::clamp(p.weight[i], 0.f, 1.f) * std::clamp(master, 0.f, 1.f);
    }
    if (hero::dot(p.root, p.root) < .25f) return false;
    p.root = hero::unit(p.root);
    const float whole1 = std::clamp(p.rootWeight, 0.f, 1.f) * std::clamp(master, 0.f, 1.f);
    if (hero::length(p.offset) > 4.f) return false;
    if (r.shortSpine)  // the second of the four has no bone: its turn goes into the next
        p.local[hero::at(Bone::spine2)] = p.local[hero::at(Bone::spine1)] * p.local[hero::at(Bone::spine2)];
    for (int i = 0; i < r.nodes; ++i) {
        const Node &d = r.node[i];
        Write w;
        w.node = std::int16_t(i), w.turn = d.bind, w.at = d.bindAt;
        switch (d.kind) {
        case Kind::mapped: w.turn = r.retarget.local(Bone(d.src), p), w.turnW = p.weight[d.src]; break;
        case Kind::between: w.turnW = p.weight[d.src]; break;
        case Kind::finger:
            w.turn = r.retarget.finger(d.src, d.thumb, d.joint, p.curl[d.src], d.turn, d.parentTurn);
            w.turnW = p.weight[hero::at(hero::side(Bone::handL, d.src))];
            break;
        case Kind::above: w.turnW = w.atW = whole1; break;
        case Kind::top:
            w.turn = p.root * r.round * d.bind;
            w.at = p.offset + hero::rotate(p.root, hero::rotate(r.round, d.bindAt));
            w.turnW = w.atW = whole1;
            break;
        }
        if (d.hung) {
            w.atW = whole1;
            if (r.hipsTurned && whole1 > unseen) {
                const Quat out = hero::inverse(d.parentTurn);
                w.turn = out * r.hips * d.parentTurn * w.turn;
                w.at = hero::rotate(out, hero::rotate(r.hips, d.at) - d.parentAt);
            }
        }
        if (w.turnW <= unseen && w.atW <= unseen) continue;
        w.turn = sided(hero::unit(w.turn), d.bind);
        if (!finite(w.turn) || !finite(w.at)) return f.n = 0, false;
        f.partial |= (w.turnW > unseen && w.turnW < whole) || (w.atW > unseen && w.atW < whole);
        f.w[f.n++] = w;
    }
    return true;
}

// ---- into the game's numbers -------------------------------------------------------------------------------------------
/// Four numbers that say "the rig's own" in an animation frame.
inline bool rigsOwn(const float *c) {
    std::uint32_t b[4];
    std::memcpy(b, c, 16);
    return (b[0] & b[1] & b[2] & b[3]) == 0xFFFFFFFFu;
}
inline void putTurn(float *c, const Quat &bind, Quat to, float w) {
    if (w <= unseen) return;
    if (w < whole) {
        const Quat is = rigsOwn(c) ? bind : Quat{c[0], c[1], c[2], c[3]};
        if (!finite(is)) return;
        to = hero::slerp(hero::unit(is), to, w);
    }
    to = sided(to, bind);
    if (finite(to)) c[0] = to.x, c[1] = to.y, c[2] = to.z, c[3] = to.w;
}
inline void putPlace(float *c, V3 bind, V3 to, float w) {
    if (w <= unseen) return;
    const bool own = rigsOwn(c);
    if (w < whole) {
        const V3 is = own ? bind : V3{c[0], c[1], c[2]};
        to = is + (to - is) * w;
    }
    if (!finite(to)) return;
    c[0] = to.x, c[1] = to.y, c[2] = to.z;
    if (own) c[3] = 0.f;
}

/// The finished skeleton: 48 bytes a slot (rotation, place, scale) and each bone's slot. `skipPartial`: this skeleton came from
/// a frame that has the half-way part already. True: something was written (the object space has to be worked out again).
inline bool onSkeleton(const Rig &r, const Frame &f, float *buf, const std::int16_t *slotOf, int slots, bool skipPartial) {
    bool wrote = false;
    for (int i = 0; i < f.n; ++i) {
        const Write &w = f.w[i];
        const Node &d = r.node[w.node];
        const int slot = d.bone >= 0 && std::uint32_t(d.bone) < r.count ? slotOf[d.bone] : -1;
        if (slot < 0 || slot >= slots) continue;
        float *c = buf + std::size_t(slot) * 12;
        if (w.turnW > unseen && (w.turnW >= whole || !skipPartial)) putTurn(c, d.bind, w.turn, w.turnW), wrote = true;
        if (w.atW > unseen && (w.atW >= whole || !skipPartial)) putPlace(c + 4, d.bindAt, w.at, w.atW), wrote = true;
    }
    return wrote;
}

/// Where each bone's numbers are in a frame of one layout. -1: nowhere, or shared with a bone that is not ours.
struct Tracks {
    std::uint64_t stamp{};
    const std::uint8_t *records{};
    std::int32_t bones{};
    std::uint32_t bytes{};
    std::int32_t turn[maxNodes]{}, at[maxNodes]{}, helperTurn[maxHelpers]{}, helperAt[maxHelpers]{};
    int found{};  ///< pose bones with a turn of their own
    bool is(std::uint64_t s, const std::uint8_t *rec, std::int32_t n, std::uint32_t size) const { return records && records == rec && stamp == s && bones == n && bytes == size; }
};
/// A frame's bone map: 12 bytes a bone, the first two its place's index and the next two its rotation's, in floats; bit 15:
/// not in the frame.
inline void readTracks(const Rig &r, const std::uint8_t *records, std::int32_t bones, std::uint32_t bytes, std::uint64_t stamp, Tracks &t,
                       std::uint8_t (&users)[2][0x2000]) {
    t.stamp = stamp, t.records = records, t.bones = bones, t.bytes = bytes, t.found = 0;
    std::memset(users, 0, sizeof users);
    const auto record = [&](int b, int which) {
        std::uint16_t v;
        std::memcpy(&v, records + 12 * std::size_t(b) + which, 2);
        return int(v);
    };
    for (int b = 0; b < bones; ++b)
        for (int which = 0; which < 2; ++which) {
            std::uint8_t &u = users[which][(record(b, which * 2) & 0x7FFF) >> 2];
            if (u < 255) ++u;
        }
    const auto cell = [&](int b, int which, bool alone) {
        if (b < 0 || b >= bones) return -1;
        const int v = record(b, which * 2);
        if ((v & 0x8000) || (v & 3) || (std::size_t(v) + 4) * 4 > bytes) return -1;
        return !alone || users[which][v >> 2] == 1 ? v : -1;
    };
    for (int i = 0; i < r.nodes; ++i) {
        const Node &d = r.node[i];
        const bool carrier = d.kind == Kind::above || d.kind == Kind::top;
        t.turn[i] = cell(d.bone, 1, !carrier);
        t.at[i] = carrier || d.hung ? cell(d.bone, 0, false) : -1;
        t.found += d.kind == Kind::mapped && t.turn[i] >= 0;
    }
    for (int i = 0; i < r.helpers; ++i) t.helperTurn[i] = cell(r.helper[i].bone, 1, true), t.helperAt[i] = cell(r.helper[i].bone, 0, true);
}
/// What the last half-way frames held at one bone: a frame that is worked on twice (or copied) is known by it.
struct Marks {
    std::uint32_t bits[16][4]{};
    int next{};
    bool holds(const float *c) const {
        for (const auto &m : bits) if (std::memcmp(m, c, 16) == 0) return true;
        return false;
    }
    void add(const float *c) {
        std::memcpy(bits[next], c, 16);
        next = (next + 1) % 16;
    }
    void clear() { *this = Marks{}; }
};
/// Into an animation frame. True: the frame has the pose now (the half-way part too, or it had it before).
inline bool onFrame(const Rig &r, const Frame &f, const Tracks &t, float *cells, Marks &marks) {
    const float *mark = nullptr;
    if (f.partial)
        for (int i = 0; i < f.n && !mark; ++i)
            if (const Write &w = f.w[i]; w.turnW > unseen && w.turnW < whole && t.turn[w.node] >= 0) mark = cells + t.turn[w.node];
    const bool half = f.partial && mark && !marks.holds(mark);
    int wrote = 0;
    for (int i = 0; i < f.n; ++i) {
        const Write &w = f.w[i];
        const Node &d = r.node[w.node];
        if (t.turn[w.node] >= 0 && w.turnW > unseen && (w.turnW >= whole || half)) putTurn(cells + t.turn[w.node], d.bind, w.turn, w.turnW), ++wrote;
        if (t.at[w.node] >= 0 && w.atW > unseen && (w.atW >= whole || half)) putPlace(cells + t.at[w.node], d.bindAt, w.at, w.atW), ++wrote;
    }
    if (half) marks.add(mark);
    return f.partial ? mark != nullptr : wrote > 0;
}
/// After hair and clothes: a muscle or roll bone far from its place tears the skin, so it stays within 75 degrees and 8 cm.
inline void holdHelpers(const Rig &r, const Frame &f, const Tracks &t, float *cells) {
    float most = 0;  // the arms' own weight
    for (int i = 0; i < f.n; ++i) {
        const Node &d = r.node[f.w[i].node];
        if (d.kind == Kind::mapped && (d.src == std::uint8_t(Bone::upperArmL) || d.src == std::uint8_t(Bone::upperArmR))) most = std::max(most, f.w[i].turnW);
    }
    if (most <= unseen) return;
    for (int i = 0; i < r.helpers; ++i) {
        const Helper &h = r.helper[i];
        if (t.helperTurn[i] >= 0) {
            float *c = cells + t.helperTurn[i];
            const Quat is{c[0], c[1], c[2], c[3]};
            if (!rigsOwn(c) && finite(is)) {
                const float off = hero::degreesBetween(h.bind, hero::unit(is));
                if (off > 75.f) putTurn(c, h.bind, hero::slerp(h.bind, hero::unit(is), 75.f / off), 1.f);
            }
        }
        if (t.helperAt[i] >= 0) {
            float *c = cells + t.helperAt[i];
            const V3 off = V3{c[0], c[1], c[2]} - h.at;
            const float d = hero::length(off);
            if (!rigsOwn(c) && d > .08f) putPlace(c, h.at, h.at + off * (.08f / d), 1.f);
        }
    }
}

// ---- the bodies --------------------------------------------------------------------------------------------------------
/// Held for the time of a copy or of one skeleton. A thread that can't get in goes on without: one frame of the old pose.
class Gate {
  public:
    bool enter() noexcept {
        for (int i = 0; i < 4000; ++i) {
            if (!taken_.exchange(true, std::memory_order_acquire)) return true;
            if (i > 200) std::this_thread::yield();
        }
        return false;
    }
    void leave() noexcept { taken_.store(false, std::memory_order_release); }

  private:
    std::atomic<bool> taken_{false};
};
struct Wind { bool on{}; float v[3]{}; };
struct Body {
    static constexpr int solvers = 12;
    Gate gate;
    std::atomic<std::uintptr_t> skel{0};    ///< looked up by the game's threads
    std::atomic<std::uint64_t> until{0};    ///< after this moment the pose is no longer shown: nobody refreshed it
    std::uint64_t key{};                    ///< script fiber only
    // under the gate
    Rig rig{};
    Frame frame{};
    Tracks motion{}, cloth{};
    Marks marks{};
    std::uint64_t framedAt{};
    int settle{};                           ///< cloth jobs left that start hair and clothes from rest
    std::uint8_t *rested[solvers]{};
    Wind wind{};
    struct Blown { std::uint8_t *solver{}; float was[12]{}; } blown[solvers]{};
    std::uint8_t users[2][0x2000]{};
    // counted for the log
    std::atomic<std::uint32_t> posed{0}, built{0}, dressed{0}, stale{0};
};
class Bodies {
  public:
    static constexpr int size = 8;                     ///< the player and seven others
    static constexpr std::uint64_t staleAfter = 400;   ///< ms without a new frame from the script
    static constexpr std::uint64_t framed = 100;       ///< ms a skeleton is taken to come from a frame with the pose

    /// For the game's threads: the body with this skeleton, if it is shown now.
    Body *find(std::uintptr_t skel, std::uint64_t now) noexcept {
        if (!skel) return nullptr;
        for (Body &b : body_)
            if (b.skel.load(std::memory_order_acquire) == skel) return now <= b.until.load(std::memory_order_acquire) ? &b : nullptr;
        return nullptr;
    }
    bool any(std::uint64_t now) const noexcept {
        for (const Body &b : body_) if (b.skel.load(std::memory_order_relaxed) && now <= b.until.load(std::memory_order_relaxed)) return true;
        return false;
    }
    // Script fiber only from here on.
    Body *of(std::uint64_t key) noexcept {
        if (key) for (Body &b : body_) if (b.key == key) return &b;
        return nullptr;
    }
    /// A place for `key` with this rig; null: all are taken. Nothing is shown until the first publish().
    Body *bind(std::uint64_t key, const Rig &rig) noexcept {
        Body *b = of(key);
        for (int i = 0; i < size && !b && key; ++i) if (!body_[i].key) b = &body_[i];
        if (!b) return nullptr;
        for (Body &o : body_) if (&o != b && o.key && o.skel.load() == rig.skel) release(o.key);  // one skeleton, one owner
        b->until.store(0), b->skel.store(0);
        if (!b->gate.enter()) return nullptr;
        b->rig = rig;
        b->frame.n = 0;
        b->motion = Tracks{}, b->cloth = Tracks{};
        b->marks.clear();
        b->framedAt = 0, b->settle = 8, b->wind = Wind{};
        // rested and blown stay: their cloth jobs may still be running and give the solver its own numbers back.
        b->posed = b->built = b->dressed = b->stale = 0;
        b->gate.leave();
        b->key = key;
        b->skel.store(rig.skel, std::memory_order_release);
        return b;
    }
    bool publish(Body &b, const Frame &f, const Wind &wind, std::uint64_t now) noexcept {
        if (!b.gate.enter()) return false;
        if (!b.frame.n && f.n) b.settle = 8;
        b.frame.n = f.n, b.frame.partial = f.partial;
        std::copy(f.w, f.w + f.n, b.frame.w);
        b.wind = wind;
        b.gate.leave();
        b.until.store(f.n ? now + staleAfter : 0, std::memory_order_release);
        return true;
    }
    void release(std::uint64_t key) noexcept {
        if (Body *b = of(key)) b->until.store(0, std::memory_order_release), b->skel.store(0, std::memory_order_release), b->key = 0;
    }
    void releaseAll() noexcept {
        for (Body &b : body_) b.until.store(0), b.skel.store(0), b.key = 0;
    }
    /// For the game's threads: every body, shown or not.
    Body *begin() noexcept { return body_; }
    Body *end() noexcept { return body_ + size; }
    int used() const noexcept { return int(std::count_if(std::begin(body_), std::end(body_), [](const Body &b) { return b.key != 0; })); }

  private:
    Body body_[size]{};
};

// ---- when a body can't be posed after all ----------------------------------------------------------------------------------
/// One body's troubles: what goes wrong without any check saying so ends in a reason too, each reason is logged once, and the
/// time until it is tried again grows, so that the game's own clip stands in quietly.
class Trouble {
  public:
    static constexpr std::uint64_t patience = 1000, stagePatience = 1500, firstWait = 2000, longestWait = 60000;
    /// Every frame it is to be posed. `object`: the game has the body; `numbers`: its pose could be worked out; `boundAt`: when its
    /// skeleton was read (0: not yet) and `posed`: how often the skeleton stage came by since. Null: go on.
    const char *step(std::uint64_t now, bool object, bool numbers, std::uint64_t boundAt, std::uint32_t posed) {
        if (object) noObject_ = 0;
        else if (!noObject_) noObject_ = now;
        if (numbers) noNumbers_ = 0;
        else if (!noNumbers_) noNumbers_ = now;
        if (noObject_ && now - noObject_ >= patience) return "the game has no body for it";
        if (noNumbers_ && now - noNumbers_ >= patience) return "its pose holds numbers that are none";
        if (object && boundAt && posed) wait_ = firstWait;
        if (object && boundAt && !posed && now - boundAt >= stagePatience) return "the game's pose routine never comes by for it";
        return nullptr;
    }
    /// It is refused now. True: this reason is new, log it.
    bool refuse(const char *why, std::uint64_t now) {
        noObject_ = noNumbers_ = 0;
        retryAt_ = now + wait_, wait_ = std::min(wait_ * 2, longestWait);
        const bool fresh = !said_ || std::strcmp(said_, why) != 0;
        said_ = why;
        return fresh;
    }
    bool retry(std::uint64_t now) const { return now >= retryAt_; }

  private:
    std::uint64_t noObject_{}, noNumbers_{}, retryAt_{}, wait_{firstWait};
    const char *said_{};
};

// ---- how a pose comes and goes --------------------------------------------------------------------------------------------
/// The share of the body the pose has: in over `in` ms, out over `out` ms, gone at once with cut().
class Fade {
  public:
    static constexpr float in = 180.f, out = 260.f;
    float step(bool shown, float ms) {
        ms = std::isfinite(ms) ? std::clamp(ms, 0.f, 100.f) : 0.f;
        at_ = std::clamp(at_ + (shown ? ms / in : -ms / out), 0.f, 1.f);
        return value();
    }
    void cut() { at_ = 0; }
    float value() const { return at_ * at_ * (3.f - 2.f * at_); }
    bool gone() const { return at_ <= 0; }

  private:
    float at_{};
};
}  // namespace sixm::larp::hero_pose
