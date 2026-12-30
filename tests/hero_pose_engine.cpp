// The pose engine of SixM Heroes (adapters/larp/hero_skeleton.hpp, hero_pose_game.hpp) without the game: a made-up person whose
// bones have axes of their own, held in an A pose, facing either way; and, on Windows, a made-up game image with the real
// routines' first bytes, so that the checks, the three hooks and the jobs' memory are gone through from end to end.
#include "adapters/larp/hero_skeleton.hpp"
#include "adapters/larp/hero_clips.hpp"
#include "adapters/larp/hero_demo.hpp"
#include "adapters/larp/hero_test_poses.hpp"
#ifdef _WIN32
#include "adapters/larp/hero_pose_game.hpp"
#endif
#include <iostream>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

using namespace sixm::larp::hero_pose;
namespace hero = sixm::hero;
using hero::at;

static void check(bool ok, const std::string &what) {
    if (!ok) throw std::runtime_error(what);
}
static bool near3(V3 a, V3 b, float eps = .002f) { return hero::length(a - b) < eps; }

struct Person {
    struct B { std::string name; int parent; Quat model; V3 at; Quat bind; V3 place; Quat live; V3 livePlace; Quat axes; };
    std::vector<B> bones;
    int own{};  ///< the body's; the rest is worn
    std::map<std::string, int> by;
    // the source build() reads
    int prefix() const { return own; }
    int parent(int b) const { return bones[std::size_t(b)].parent; }
    int find(const char *n) { const auto it = by.find(n); return it == by.end() ? -1 : it->second; }
    bool bind(int b, Quat &q, V3 &p) const { q = bones[std::size_t(b)].bind, p = bones[std::size_t(b)].place; return true; }
    bool now(int b, Quat &q) const { q = bones[std::size_t(b)].live; return true; }
    void add(const std::string &name, const std::string &parent, Quat model, V3 where) {
        by[name] = int(bones.size());
        bones.push_back({name, parent.empty() ? -1 : by.at(parent), hero::unit(model), where, {}, {}, {}, {}, {}});
    }
    void finish(int bodyBones) {
        own = bodyBones;
        for (auto &b : bones) {
            const Quat up = b.parent < 0 ? Quat{} : bones[std::size_t(b.parent)].model;
            const V3 from = b.parent < 0 ? V3{} : bones[std::size_t(b.parent)].at;
            b.bind = b.live = hero::unit(hero::inverse(up) * b.model);
            b.place = b.livePlace = hero::rotate(hero::inverse(up), b.at - from);
        }
    }
};
struct Look { bool backwards{true}, gameTurns{true}, shortSpine{}; float size{1.f}, wide{1.f}; unsigned seed{7}; };
static Person person(const Look &l = {}) {
    hero::Body body;
    for (auto &p : body.at) p = {p.x * l.size * l.wide, p.y * l.size, p.z * l.size};
    for (int s = 0; s < 2; ++s)  // legs straight down, so that the pose's T is this rig's too
        for (const Bone b : {Bone::calfL, Bone::footL}) body.at[at(hero::side(b, s))].y = body.at[at(hero::side(Bone::thighL, s))].y;
    hero::Pose a;  // the A pose the rig is made in
    a.local[at(Bone::upperArmL)] = hero::turnY(-48), a.local[at(Bone::upperArmR)] = hero::turnY(48);
    const hero::Joints j = hero::joints(a, body);
    const Quat face = l.backwards ? halfTurn : Quat{};
    std::mt19937 rng(l.seed);
    std::normal_distribution<float> g;
    const auto axes = [&] { return hero::unit(Quat{g(rng), g(rng), g(rng), g(rng)}); };
    Person p;
    std::map<std::string, Quat> own;
    const auto put = [&](const std::string &name, const std::string &parent, Quat turn, V3 where, bool plain = false) {
        const Quat x = plain ? Quat{} : axes();
        own[name] = x;
        p.add(name, parent, face * turn * x, hero::rotate(face, where));
    };
    const auto bone = [&](Bone b, const std::string &parent) { put(hero::boneNames[at(b)], parent, j.turn[at(b)], j.at[at(b)]); };
    put("skel_root", "", {}, {0, 0, .01f}, true);
    put("mover", "skel_root", {}, {0, 0, .02f}, true);
    bone(Bone::pelvis, "mover");
    for (int s = 0; s < 2; ++s) {
        const std::string S = s ? "skel_r_" : "skel_l_";
        bone(hero::side(Bone::thighL, s), "skel_pelvis"), bone(hero::side(Bone::calfL, s), S + "thigh");
        bone(hero::side(Bone::footL, s), S + "calf"), bone(hero::side(Bone::toeL, s), S + "foot");
        put(s ? "rb_r_thighroll" : "rb_l_thighroll", S + "thigh", {}, j.at[at(hero::side(Bone::thighL, s))]);
    }
    put("skel_spine_root", "mover", {}, j.at[at(Bone::pelvis)]);
    bone(Bone::spine0, "skel_spine_root"), bone(Bone::spine1, "skel_spine0"), bone(Bone::spine2, "skel_spine1");
    if (!l.shortSpine) bone(Bone::spine3, "skel_spine2");
    const std::string chest = l.shortSpine ? "skel_spine2" : "skel_spine3";
    put("skel_neck0", chest, {}, (j.at[at(Bone::spine3)] + j.at[at(Bone::neck)]) * .5f);
    bone(Bone::neck, "skel_neck0"), bone(Bone::head, "skel_neck1");
    for (int s = 0; s < 2; ++s) {
        const std::string S = s ? "skel_r_" : "skel_l_";
        bone(hero::side(Bone::clavicleL, s), chest), bone(hero::side(Bone::upperArmL, s), S + "clavicle");
        put(s ? "mh_r_bicep" : "mh_l_bicep", S + "upperarm", j.turn[at(hero::side(Bone::upperArmL, s))], j.at[at(hero::side(Bone::upperArmL, s))]);
        bone(hero::side(Bone::forearmL, s), S + "upperarm"), bone(hero::side(Bone::handL, s), S + "forearm");
        put(s ? "ph_r_hand" : "ph_l_hand", S + "hand", j.turn[at(hero::side(Bone::handL, s))], j.at[at(hero::side(Bone::handL, s))]);
        const Quat hand = j.turn[at(hero::side(Bone::handL, s))];
        const V3 wrist = j.at[at(hero::side(Bone::handL, s))];
        for (int f = 0; f < 5; ++f) {
            std::string prev = S + "hand";
            for (int k = 0; k < (f ? 4 : 3); ++k) {
                const std::string n = S + "finger" + std::to_string(f) + std::to_string(k);
                put(n, prev, hand, wrist + hero::rotate(hand, {(s ? 1.f : -1.f) * (.03f + .03f * float(k)), .05f - .02f * float(f), 0}));
                prev = n;
            }
        }
    }
    const int bodyBones = int(p.bones.size());
    put("worn_hair", "skel_head", {}, j.at[at(Bone::head)] + V3{0, -.05f, .1f});
    p.finish(bodyBones);
    for (auto &b : p.bones) b.axes = own.at(b.name);
    if (l.gameTurns != false && l.backwards) p.bones[0].live = hero::unit(halfTurn * p.bones[0].bind);
    if (!l.gameTurns && l.backwards) {  // this animation turns the hips and the spine's root instead
        for (const char *n : {"skel_pelvis", "skel_spine_root"}) {
            auto &b = p.bones[std::size_t(p.by.at(n))];
            const auto &up = p.bones[std::size_t(b.parent)];
            b.live = hero::unit(hero::inverse(up.model) * halfTurn * up.model * b.bind);
        }
    }
    return p;
}
struct Stand { std::vector<Quat> turn; std::vector<V3> at; };
static Stand stand(const Person &p, const std::vector<Quat> &local, const std::vector<V3> &place) {
    Stand s{std::vector<Quat>(p.bones.size()), std::vector<V3>(p.bones.size())};
    for (std::size_t b = 0; b < p.bones.size(); ++b) {
        const int up = p.bones[b].parent;
        const Quat q = up < 0 ? Quat{} : s.turn[std::size_t(up)];
        s.at[b] = (up < 0 ? V3{} : s.at[std::size_t(up)]) + hero::rotate(q, place[b]);
        s.turn[b] = hero::unit(q * local[b]);
    }
    return s;
}
/// The skeleton's numbers in memory, one slot a bone, and back.
struct Memory {
    std::vector<float> buf;
    std::vector<std::int16_t> slot;
    explicit Memory(const Person &p) : buf(p.bones.size() * 12), slot(p.bones.size()) {
        for (std::size_t b = 0; b < p.bones.size(); ++b) {
            slot[b] = std::int16_t(p.bones.size() - 1 - b);
            float *c = &buf[std::size_t(slot[b]) * 12];
            const auto &x = p.bones[b];
            const float v[12] = {x.live.x, x.live.y, x.live.z, x.live.w, x.livePlace.x, x.livePlace.y, x.livePlace.z, 0, 1, 1, 1, 1};
            std::copy(v, v + 12, c);
        }
    }
    Stand stand(const Person &p) const {
        std::vector<Quat> q;
        std::vector<V3> v;
        for (std::size_t b = 0; b < p.bones.size(); ++b) {
            const float *c = &buf[std::size_t(slot[b]) * 12];
            q.push_back({c[0], c[1], c[2], c[3]}), v.push_back({c[4], c[5], c[6]});
        }
        return ::stand(p, q, v);
    }
};
static std::unique_ptr<Rig> rigOf(Person &p) {
    auto r = std::make_unique<Rig>();
    const char *no = build(p, *r);
    check(!no, std::string("a person is refused: ") + (no ? no : ""));
    r->count = std::uint32_t(p.bones.size());
    return r;
}

static void fit() {
    for (const Look &l : {Look{}, Look{.gameTurns = false}, Look{.backwards = false}, Look{.shortSpine = true}, Look{.size = .9f, .seed = 3}, Look{.size = 1.05f, .wide = 1.25f, .seed = 11}}) {
        Person p = person(l);
        const auto r = rigOf(p);
        check(r->backwards == l.backwards && r->shortSpine == l.shortSpine, "how the rig was made");
        check(r->hipsTurned == (l.backwards && !l.gameTurns), "who turns the body round");
        check(r->helpers == 2 + 2 * 4, "the muscle bones and the palms, not what the hands hold: " + std::to_string(r->helpers));
        for (const char *name : {"t", "fly", "hover", "crouch"}) {
            hero::Pose pose;
            check(testPose(name, pose), "a test pose");
            pose.root = hero::turnZ(20) * pose.root;
            auto f = std::make_unique<Frame>();
            check(evaluate(*r, pose, 1, *f) && f->n == r->nodes && !f->partial, "the whole body is written");
            Memory m(p);
            check(onSkeleton(*r, *f, m.buf.data(), m.slot.data(), int(p.bones.size()), true), "written");
            const Stand s = m.stand(p);
            const hero::Joints want = hero::joints(pose, r->retarget.body());
            for (std::size_t i = 0; i < hero::bones; ++i) {
                const std::string where = std::string(name) + ": " + hero::boneNames[i];
                if (l.shortSpine && i >= at(Bone::spine0) && i <= at(Bone::spine3)) continue;
                const auto b = std::size_t(p.by.at(hero::boneNames[i]));
                check(hero::degreesBetween(s.turn[b], want.turn[i] * p.bones[b].axes) < .5f, where + " is not turned as the pose says");
                if (!l.shortSpine) check(near3(s.at[b], want.at[i], .003f), where + " is not where the pose puts it");
            }
            // No limb is stretched: every bone but those that carry the body keeps its place in its parent.
            for (std::size_t b = 0; b < p.bones.size(); ++b) {
                const float *c = &m.buf[std::size_t(m.slot[b]) * 12];
                const auto &x = p.bones[b];
                if (x.parent >= 0 && !r->hipsTurned) check(near3({c[4], c[5], c[6]}, x.place, 1e-4f), x.name + " moved in its parent");
                check(std::abs(hero::length(s.at[b] - (x.parent < 0 ? s.at[b] : s.at[std::size_t(x.parent)])) - (x.parent < 0 ? 0 : hero::length(x.place))) < .001f, x.name + " is stretched");
                check(std::abs(c[0] * c[0] + c[1] * c[1] + c[2] * c[2] + c[3] * c[3] - 1) < 1e-3f, x.name + " is no rotation");
            }
        }
    }
    // A fist closes towards the palm (down in the T pose), on both sides.
    Person p = person();
    const auto r = rigOf(p);
    hero::Pose pose;
    testPose("t", pose), pose.curl = {1, 1};
    auto f = std::make_unique<Frame>();
    evaluate(*r, pose, 1, *f);
    Memory m(p);
    onSkeleton(*r, *f, m.buf.data(), m.slot.data(), int(p.bones.size()), false);
    const Stand s = m.stand(p);
    for (const char *side : {"l", "r"}) {
        const auto b = [&](const char *n) { return s.at[std::size_t(p.by.at(std::string("skel_") + side + n))]; };
        check(b("_finger23").z < b("_hand").z - .01f && std::abs(b("_finger23").x) < std::abs(b("_finger22").x) + .001f, "the fist closes downwards");
    }
}
static void blend() {
    Person p = person();
    const auto r = rigOf(p);
    hero::Pose pose;
    testPose("arm", pose);
    auto f = std::make_unique<Frame>();
    check(evaluate(*r, pose, 1, *f) && !f->partial, "one arm, all of it");
    Memory m(p);
    const Memory was = m;
    onSkeleton(*r, *f, m.buf.data(), m.slot.data(), int(p.bones.size()), false);
    for (std::size_t b = 0; b < p.bones.size(); ++b) {
        const bool changed = std::memcmp(&m.buf[std::size_t(m.slot[b]) * 12], &was.buf[std::size_t(m.slot[b]) * 12], 48) != 0;
        const std::string &n = p.bones[b].name;
        const bool arm = n.starts_with("skel_r_c") && n != "skel_r_calf" || n == "skel_r_upperarm" || n == "skel_r_forearm" || n == "skel_r_hand" || n.starts_with("skel_r_finger");
        check(!changed || arm, n + " belongs to the game");
    }
    const Stand s = m.stand(p);
    check(s.at[std::size_t(p.by.at("skel_r_hand"))].z > s.at[std::size_t(p.by.at("skel_head"))].z + .1f, "the right hand is over the head");
    check(s.at[std::size_t(p.by.at("skel_r_hand"))].x > 0, "and it is the right one");

    // Half way in: from the game's turn towards ours, evenly and without a jump.
    const auto hand = std::size_t(p.by.at("skel_r_upperarm"));
    Quat last = p.bones[hand].live;
    float most = 0;
    Fade fade;
    for (int i = 0; i < 40; ++i) {
        evaluate(*r, pose, fade.step(true, 16.7f), *f);
        Memory h(p);
        onSkeleton(*r, *f, h.buf.data(), h.slot.data(), int(p.bones.size()), false);
        const float *c = &h.buf[std::size_t(h.slot[hand]) * 12];
        const Quat q{c[0], c[1], c[2], c[3]};
        most = std::max(most, hero::degreesBetween(last, q)), last = q;
    }
    check(fade.value() == 1.f && most < 25, "eases in: " + std::to_string(most));
    for (int i = 0; i < 40; ++i) fade.step(false, 16.7f);
    check(fade.gone() && fade.value() == 0, "eases out");
    fade.step(true, 100), fade.cut();
    check(fade.gone(), "gone at once");
    fade.step(true, NAN);
    check(fade.value() == 0, "no time, no step");

    // A half-way skeleton that comes from a frame that has it already is left alone.
    evaluate(*r, pose, .5f, *f);
    Memory twice(p);
    check(f->partial && !onSkeleton(*r, *f, twice.buf.data(), twice.slot.data(), int(p.bones.size()), true) && twice.buf == was.buf, "not half way twice");

    // Numbers that are none write nothing.
    for (int k = 0; k < 6; ++k) {
        hero::Pose bad = pose;
        if (k == 0) bad.local[3].x = NAN;
        if (k == 1) bad.weight[8] = INFINITY;
        if (k == 2) bad.root.w = NAN;
        if (k == 3) bad.offset = {0, 0, 50};
        if (k == 4) bad.local[8] = {0, 0, 0, 0};
        if (k == 5) bad.curl[1] = NAN;
        check(!evaluate(*r, bad, 1, *f) && f->n == 0, "a pose that is none, case " + std::to_string(k));
    }
    hero::Pose loud = pose;
    loud.weight[at(Bone::upperArmR)] = 7;
    check(evaluate(*r, loud, 1, *f) && !f->partial, "weights are limited to 1");
}
static void refuse() {
    const auto why = [](Person p) {
        Rig *r = new Rig;
        const char *no = build(p, *r);
        delete r;
        return std::string(no ? no : "");
    };
    check(why(person()).empty(), "a person is taken");
    { Person p = person(); p.by.erase("skel_l_forearm"); check(!why(p).empty(), "a missing bone"); }
    { Person p = person(); p.own = 5; check(!why(p).empty(), "no person's number of bones"); }
    { Person p = person(); p.bones[std::size_t(p.by["skel_l_calf"])].bind.x = NAN; check(!why(p).empty(), "a number that is none"); }
    { Person p = person(); p.bones[std::size_t(p.by["skel_l_calf"])].bind = {3, 1, 0, 2}; check(!why(p).empty(), "no rotation"); }
    { Person p = person(); p.bones[std::size_t(p.by["skel_r_hand"])].place = {0, 0, 2}; check(!why(p).empty(), "an arm of two metres"); }
    { Person p = person(); p.bones[0].parent = 9; check(!why(p).empty(), "bones in a circle"); }
    { Person p = person(); std::swap(p.by["skel_l_toe0"], p.by["skel_l_foot"]); check(!why(p).empty(), "feet the wrong way round"); }
    { Person p = person(); for (auto &b : p.bones) b.bind = {}, b.place = {}; check(!why(p).empty(), "zeros"); }
    std::mt19937 rng(5);
    std::uniform_real_distribution<float> any(-2, 2);
    for (int i = 0; i < 200; ++i) {  // memory that is something else
        Person p = person();
        for (auto &b : p.bones) b.bind = hero::unit(Quat{any(rng), any(rng), any(rng), any(rng)}), b.place = {any(rng), any(rng), any(rng)};
        check(!why(p).empty(), "noise is no person");
    }
    // Fewer fingers and no toes are still a person.
    Person p = person();
    for (const char *n : {"skel_l_finger41", "skel_l_finger42", "skel_l_finger43", "skel_l_toe0", "skel_r_toe0"}) p.by.erase(n);
    check(why(p).empty(), "a simpler person");
}

/// An animation frame for this person: 12-byte records, four floats a number.
struct Sheet {
    std::vector<std::uint8_t> records;
    std::vector<float> cells;
    explicit Sheet(const Person &p) : records(p.bones.size() * 12) {
        for (std::size_t b = 0; b < p.bones.size(); ++b) {
            const auto put = [&](int which, float x, float y, float z, float w) {
                const auto ix = std::uint16_t(cells.size());
                std::memcpy(&records[b * 12 + std::size_t(which) * 2], &ix, 2);
                for (const float v : {x, y, z, w}) cells.push_back(v);
            };
            const auto &x = p.bones[b];
            put(0, x.livePlace.x, x.livePlace.y, x.livePlace.z, 0), put(1, x.live.x, x.live.y, x.live.z, x.live.w);
            const std::uint16_t none = 0x8000;
            std::memcpy(&records[b * 12 + 4], &none, 2);
        }
    }
    void set(std::size_t bone, int which, std::uint16_t v) { std::memcpy(&records[bone * 12 + std::size_t(which) * 2], &v, 2); }
    std::uint16_t get(std::size_t bone, int which) const { std::uint16_t v; std::memcpy(&v, &records[bone * 12 + std::size_t(which) * 2], 2); return v; }
    float *turn(std::size_t bone) { return &cells[get(bone, 1)]; }
};
static void frame() {
    Person p = person();
    const auto r = rigOf(p);
    Sheet sheet(p);
    const auto n = std::int32_t(p.bones.size());
    const auto bytes = std::uint32_t(sheet.cells.size() * 4);
    auto t = std::make_unique<Tracks>();
    static std::uint8_t users[2][0x2000];
    readTracks(*r, sheet.records.data(), n, bytes, 77, *t, users);
    check(t->found == int(hero::bones), "every bone is found in the frame");
    check(t->is(77, sheet.records.data(), n, bytes) && !t->is(78, sheet.records.data(), n, bytes), "a map is known by its stamp");
    hero::Pose pose;
    testPose("fly", pose);
    auto f = std::make_unique<Frame>();
    evaluate(*r, pose, 1, *f);
    Marks marks;
    check(onFrame(*r, *f, *t, sheet.cells.data(), marks), "the frame takes the pose");
    Memory m(p);
    onSkeleton(*r, *f, m.buf.data(), m.slot.data(), n, false);
    for (int i = 0; i < r->nodes; ++i) {
        const float *a = sheet.turn(std::size_t(r->node[i].bone)), *b = &m.buf[std::size_t(m.slot[std::size_t(r->node[i].bone)]) * 12];
        check(std::memcmp(a, b, 16) == 0, "frame and skeleton agree");
    }
    // Half way: once per frame, however often it is worked on, and again on the next one.
    testPose("arm", pose), evaluate(*r, pose, .5f, *f);
    Sheet fresh(p);
    marks.clear();
    onFrame(*r, *f, *t, fresh.cells.data(), marks);
    const auto once = fresh.cells;
    check(onFrame(*r, *f, *t, fresh.cells.data(), marks) && fresh.cells == once, "not half way twice");
    Sheet next(p);
    onFrame(*r, *f, *t, next.cells.data(), marks);
    check(next.cells == once, "the next frame gets it");
    // "The rig's own" is blended from the bind pose.
    const auto arm = std::size_t(p.by.at("skel_r_upperarm"));
    Sheet own(p);
    std::memset(own.turn(arm), 0xFF, 16);
    marks.clear();
    onFrame(*r, *f, *t, own.cells.data(), marks);
    check(std::isfinite(own.turn(arm)[0]) && std::memcmp(own.turn(arm), &once[own.get(arm, 1)], 16) == 0, "an empty number is the bind pose");
    // Numbers shared with others, outside the frame or marked as absent are never written.
    Sheet odd(p);
    const auto hair = std::size_t(p.by.at("worn_hair")), fore = std::size_t(p.by.at("skel_r_forearm")), hand = std::size_t(p.by.at("skel_r_hand"));
    odd.set(hair, 1, odd.get(arm, 1)), odd.set(fore, 1, 0x7FF0), odd.set(hand, 1, 0x8000 | odd.get(hand, 1));
    readTracks(*r, odd.records.data(), n, bytes, 1, *t, users);
    const auto before = odd.cells;
    evaluate(*r, pose, 1, *f), marks.clear();
    onFrame(*r, *f, *t, odd.cells.data(), marks);
    check(std::memcmp(&odd.cells[odd.get(arm, 1)], &before[odd.get(arm, 1)], 16) == 0, "a shared number is left alone");
    check(t->found == int(hero::bones) - 3, "three bones are not in this frame");
    // A muscle bone thrown far off is held near its place.
    Sheet torn(p);
    readTracks(*r, torn.records.data(), n, bytes, 2, *t, users);
    const auto muscle = std::size_t(p.by.at("mh_r_bicep"));
    const Quat off = p.bones[muscle].bind * hero::turnX(170);
    float *c = torn.turn(muscle), *w = &torn.cells[torn.get(muscle, 0)];
    c[0] = off.x, c[1] = off.y, c[2] = off.z, c[3] = off.w, w[0] += .5f;
    holdHelpers(*r, *f, *t, torn.cells.data());
    check(std::abs(hero::degreesBetween(p.bones[muscle].bind, {c[0], c[1], c[2], c[3]}) - 75) < .5f, "held within 75 degrees");
    check(std::abs(hero::length(V3{w[0], w[1], w[2]} - p.bones[muscle].place) - .08f) < .001f, "and 8 cm");
}
static void bodies() {
    Person p = person();
    const auto r = rigOf(p);
    auto table = std::make_unique<Bodies>();
    auto f = std::make_unique<Frame>();
    hero::Pose pose;
    testPose("arm", pose), evaluate(*r, pose, 1, *f);
    r->skel = 0x1000;
    Body *b = table->bind(5, *r);
    check(b && !table->find(0x1000, 100) && !table->any(100), "bound, but nothing to show yet");
    check(table->publish(*b, *f, {}, 100) && table->find(0x1000, 100) == b && table->any(100), "shown");
    check(!table->find(0x2000, 100) && !table->find(0, 100), "nobody else's");
    check(!table->find(0x1000, 100 + Bodies::staleAfter + 1), "a body nobody refreshes stops by itself");
    f->n = 0;
    table->publish(*b, *f, {}, 200);
    check(!table->find(0x1000, 200), "nothing to write: not looked at");
    evaluate(*r, pose, 1, *f);
    // A skeleton belongs to one body: its last owner loses it.
    Body *other = table->bind(6, *r);
    check(other && !table->of(5) && table->used() == 1, "one skeleton, one body");
    for (std::uint64_t k = 10; k < 10 + Bodies::size - 1; ++k) r->skel = 0x10000 * k, check(table->bind(k, *r), "eight bodies");
    r->skel = 0x99;
    check(!table->bind(99, *r) && table->used() == Bodies::size, "the ninth waits");
    table->release(12);
    check(table->bind(99, *r), "for one to go");
    // Another body for the same person starts afresh.
    r->skel = 0x77;
    b = table->bind(99, *r);
    table->publish(*b, *f, {}, 300);
    check(table->find(0x77, 300) == b && !table->find(0x99, 300), "rebound");
    table->releaseAll();
    check(!table->any(300) && !table->used(), "all let go");
    // The game's threads and the script at the same time.
    r->skel = 0x55;
    b = table->bind(1, *r);
    std::atomic<bool> stop{false};
    std::atomic<int> torn{0}, seen{0};
    std::vector<std::thread> game;
    for (int i = 0; i < 3; ++i)
        game.emplace_back([&] {
            while (!stop) {
                Body *x = table->find(0x55, 1000);
                if (!x || !x->gate.enter()) continue;
                for (int k = 1; k < x->frame.n; ++k) if (x->frame.w[k].turnW != x->frame.w[0].turnW) ++torn;
                x->gate.leave();
                ++seen;
            }
        });
    for (int i = 0; i < 3000 || seen < 1000; ++i) evaluate(*r, pose, .1f + float(i % 80) * .01f, *f), table->publish(*b, *f, {}, 1000);
    stop = true;
    for (auto &t : game) t.join();
    check(!torn, "never half a frame");
}

/// Every movement of the moves file fits the engine, and without it the moves still differ from each other.
static void moves() {
    Person p = person();
    const auto r = rigOf(p);
    auto f = std::make_unique<Frame>();
    for (std::size_t i = 1; i < hero::moves; ++i) {
        const auto m = hero::Move(i);
        check(moveOf(hero::moveNames[i]) == m, "a move by its name");
        for (float t = 0; t < 3; t += .05f) {
            const hero::Pose pose = hero::evaluate(m, t, {}, r->retarget.body());
            check(evaluate(*r, pose, 1, *f), std::string("refused: ") + hero::moveNames[i]);
            Memory mem(p);
            onSkeleton(*r, *f, mem.buf.data(), mem.slot.data(), int(p.bones.size()), false);
            const Stand s = mem.stand(p);
            const hero::Joints want = hero::joints(pose, r->retarget.body());
            for (const Bone b : {Bone::head, Bone::handL, Bone::handR, Bone::footL, Bone::footR})
                check(near3(s.at[std::size_t(p.by.at(hero::boneNames[at(b)]))], want.at[at(b)], .004f), std::string(hero::moveNames[i]) + ": " + hero::boneNames[at(b)]);
        }
    }
    // The demo, twice round at an uneven frame rate: every frame fits, nothing jumps, and it does move.
    auto demo = std::make_unique<Demo>();
    hero::Pose was;
    bool first = true;
    float most = 0, highest = 0;
    std::set<std::string> seen;
    std::set<hero::Move> made;
    float t = 0;
    for (int i = 0; i < 4400; ++i) {
        const float dt = i % 3 ? .0125f : .022f;
        const float before = t;
        t = std::fmod(t + dt, Demo::length);
        const hero::Pose &p1 = demo->step(t, dt, r->retarget.body());
        check(evaluate(*r, p1, 1, *f), std::string("demo refused in: ") + Demo::partAt(t));
        if (t > 27 && t < 28) {
            const hero::Joints j = hero::joints(p1, r->retarget.body());
            check(j.at[at(Bone::handL)].z > j.at[at(Bone::head)].z && j.at[at(Bone::handR)].z > j.at[at(Bone::head)].z, "the held car is over the head");
        }
        seen.insert(Demo::partAt(t)), made.insert(demo->base()), made.insert(demo->over());
        if (!first && t > before)
            for (const Bone b : {Bone::spine3, Bone::upperArmL, Bone::upperArmR, Bone::forearmR, Bone::thighL, Bone::calfR, Bone::head}) {
                const float turn = hero::degreesBetween(was.local[at(b)], p1.local[at(b)]);
                most = std::max(most, turn / dt), highest = std::max(highest, turn);
            }
        was = p1, first = false;
    }
    std::cout << "demo: fastest joint " << most << " deg/s, " << highest << " deg in one frame\n";
    check(seen.size() == std::size(Demo::parts) && most > 200 && most < 2600, "the demo moves and does not jump");
    for (const auto m : {hero::Move::hover, hero::Move::slow, hero::Move::cruise, hero::Move::boost, hero::Move::brake, hero::Move::airPunch, hero::Move::cruiseSwept, hero::Move::dive,
                         hero::Move::landHero, hero::Move::slam, hero::Move::lift, hero::Move::hurlCar, hero::Move::reach, hero::Move::push, hero::Move::clap})
        check(made.contains(m), std::string("the demo never shows: ") + hero::moveNames[std::size_t(m)]);
    std::set<std::pair<std::uint32_t, std::uint32_t>> kinds;
    for (const hero::Move m : {hero::Move::hold, hero::Move::punch, hero::Move::chargedPunch, hero::Move::hurlCar, hero::Move::slam, hero::Move::clap, hero::Move::reach, hero::Move::push}) {
        const auto c = standIn(m);
        check(c && kinds.insert({c->clip.dict, c->clip.clip}).second && !c->clip.clearTasks, std::string("a clip of its own: ") + hero::moveNames[std::size_t(m)]);
    }
    for (const hero::Move m : {hero::Move::cast, hero::Move::ward, hero::Move::cage, hero::Move::gate, hero::Move::storm})
        check(standIn(m) && !standIn(m)->lasting, std::string("a spell without bones still moves the arms: ") + hero::moveNames[std::size_t(m)]);
    check(!standIn(hero::Move::upright) && !standIn(hero::Move::cruise) && !standIn(hero::Move::none), "flight keeps the sky dive");
}

/// What goes wrong without a check saying so: a reason after a moment, one line for each, and ever longer waits.
static void trouble() {
    Trouble t;
    check(!t.step(1000, true, true, 900, 0) && !t.step(2399, true, true, 900, 0), "the stage has a moment to come by");
    const char *no = t.step(2400, true, true, 900, 0);
    check(no && t.refuse(no, 2400), "the stage never came: said");
    check(!t.retry(4399) && t.retry(4400), "again after two seconds");
    no = t.step(6000, true, true, 4400, 0);
    check(no && !t.refuse(no, 6000), "the same again: not said twice");
    check(!t.retry(9999) && t.retry(10000), "then four");
    for (int i = 0; i < 10; ++i) t.refuse(no, 20000);
    check(!t.retry(79999) && t.retry(80000), "a minute at most");
    check(!t.step(80100, true, true, 80000, 3) && t.step(80200, false, true, 0, 0) == nullptr, "it works; the body is gone for a frame");
    check(!t.step(80300, true, true, 80000, 4) && !t.step(80400, false, true, 0, 0) && !t.step(81399, false, true, 0, 0), "counted from the last time it was there");
    no = t.step(81400, false, true, 0, 0);
    check(no && t.refuse(no, 81400) && t.retry(83400), "no body: another reason is said, and the wait is short again");
    check(!t.step(90000, true, false, 80000, 5) && t.step(91000, true, false, 80000, 5), "a pose without numbers");
}

#ifdef _WIN32
// ---- a made-up game image: the real first bytes at the real places, SixM's own code behind them ----
namespace img {
std::uint8_t *base;
Person *who;
alignas(16) std::uint8_t skeleton[0x200], group[0x80], ped[0x40];
std::vector<std::uint8_t> defs;
std::vector<std::int16_t> parents;
std::vector<float> buf;
int updates, motions, cloths, slotOrder;
std::uint64_t oddSolver;
Sheet *sheet;      ///< what the motion job makes
void *seenSolver;
std::uint8_t solverFlags[2];
float solverSpeed0;

bool boneIndex(std::uintptr_t, std::uint32_t id, int *ix) {
    for (const auto &[name, b] : who->by) if (sixm::larp::face_shape::joaat(name) == id) return *ix = b, true;
    return false;
}
void update(std::uintptr_t) { ++updates; }
std::uintptr_t resolve(const void *ref) { std::uint64_t a; std::memcpy(&a, ref, 8); return a == 42 ? reinterpret_cast<std::uintptr_t>(ped) : 0; }
void pose(std::uintptr_t skel, const float *cells, const std::uint8_t *) {
    if (skel != reinterpret_cast<std::uintptr_t>(skeleton)) return;
    for (std::size_t b = 0; b < who->bones.size(); ++b) {
        std::memcpy(&buf[b * 12], cells + sheet->get(b, 1), 16);
        std::memcpy(&buf[b * 12 + 4], cells + sheet->get(b, 0), 12);
    }
}
bool motion(std::uintptr_t job) { ++motions; float *to; std::memcpy(&to, reinterpret_cast<void *>(job + 0x28), 8); std::copy(sheet->cells.begin(), sheet->cells.end(), to); return true; }
void (*during)();
bool cloth(std::uintptr_t job) {
    ++cloths;
    if (during) during();
    std::uint8_t *s;
    std::memcpy(&s, reinterpret_cast<void *>(job + 0x40), 8);
    solverFlags[0] = s[0x205], solverFlags[1] = s[0x207];
    std::memcpy(&solverSpeed0, s + 0x178, 4);
    return true;
}
void *page(std::uint64_t rva) { return VirtualAlloc(base + (rva & ~0xFFFull), 0x2000, MEM_COMMIT, PAGE_EXECUTE_READWRITE); }
/// The real first bytes, then what undoes them and goes on in `to`.
void routine(std::uint64_t rva, std::initializer_list<std::uint8_t> first, std::initializer_list<std::uint8_t> undo, void *to) {
    page(rva);
    std::uint8_t *p = base + rva;
    for (const std::uint8_t b : first) *p++ = b;
    for (const std::uint8_t b : undo) *p++ = b;
    *p++ = 0xFF, *p++ = 0x25;
    std::memset(p, 0, 4), p += 4;
    std::memcpy(p, &to, 8);
}
void makeImage() {
    base = static_cast<std::uint8_t *>(VirtualAlloc(nullptr, imageSize, MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    page(0);
    const std::uint32_t pe = 0x100, stamp = peStamp, size = imageSize;
    std::memcpy(base + 0x3C, &pe, 4), std::memcpy(base + pe + 8, &stamp, 4), std::memcpy(base + pe + 0x50, &size, 4);
    const std::initializer_list<std::uint8_t> pops = {0x5B, 0x5D, 0x5F, 0x5E, 0x41, 0x5C, 0x41, 0x5D, 0x41, 0x5E, 0x41, 0x5F};
    const auto with = [](std::initializer_list<std::uint8_t> a, std::initializer_list<std::uint8_t> b) { std::vector<std::uint8_t> v(a); v.insert(v.end(), b); return v; };
    const auto put = [&](std::uint64_t rva, std::vector<std::uint8_t> code, void *to) {
        routine(rva, {}, {}, to);
        std::uint8_t *p = base + rva;
        for (const std::uint8_t b : code) *p++ = b;
        *p++ = 0xFF, *p++ = 0x25;
        std::memset(p, 0, 4), p += 4;
        std::memcpy(p, &to, 8);
    };
    namespace fs = sixm::larp::face_shape;
    const auto first = [](const fs::Sig &s) { return std::vector<std::uint8_t>(s.b, s.b + s.n); };
    const auto join = [](std::vector<std::uint8_t> a, const std::vector<std::uint8_t> &b) { a.insert(a.end(), b.begin(), b.end()); return a; };
    put(fs::boneIndexRva, join(first(fs::sigs[0]), with({0x48, 0x83, 0xC4, 0x38}, pops)), reinterpret_cast<void *>(&boneIndex));
    put(fs::skelUpdateRva, join(first(fs::sigs[1]), {0x48, 0x83, 0xC4, 0x28, 0x5F, 0x5E}), reinterpret_cast<void *>(&update));
    put(fs::worldPosRva, first(fs::sigs[2]), nullptr);
    put(fs::worldRotRva, first(fs::sigs[3]), nullptr);
    put(fs::skelPoseRva, join(first(fs::poseRoutine), with({0x48, 0x81, 0xC4, 0x28, 0x01, 0x00, 0x00}, pops)), reinterpret_cast<void *>(&pose));
    // vmovaps xmm6,[rsp+60h]; add rsp,78h; pop rbx rdi rsi r12 r14 r15
    put(motionJob.rva, join(first(motionJob), {0xC5, 0xF8, 0x28, 0x74, 0x24, 0x60, 0x48, 0x83, 0xC4, 0x78, 0x5B, 0x5F, 0x5E, 0x41, 0x5C, 0x41, 0x5E, 0x41, 0x5F}),
        reinterpret_cast<void *>(&motion));
    put(clothJob.rva, join(first(clothJob), std::vector<std::uint8_t>(pops)), reinterpret_cast<void *>(&cloth));
    // the call of the look-up lands right behind itself; its return address goes, then the frame
    put(pedResolve.rva, join(first(pedResolve), {0, 0, 0, 0, 0x48, 0x83, 0xC4, 0x28, 0x5E}), reinterpret_cast<void *>(&resolve));
    page(skeletonTypeRva);
    base[skeletonTypeRva] = 3;
    // a ped's table: the getter at +0xA8 is mov rax,[rcx+8]; ret
    page(0x01000000);
    const std::uint8_t getter[] = {0x48, 0x8B, 0x41, 0x08, 0xC3};
    std::memcpy(base + 0x01000400, getter, sizeof getter);
    const std::uint8_t *fn = base + 0x01000400, *table = base + 0x01000000;
    std::memcpy(base + 0x010000A8, &fn, 8);
    const void *sk = skeleton;
    std::memcpy(ped, &table, 8), std::memcpy(ped + 8, &sk, 8);
}
template <class T> void set(std::uint8_t *to, std::size_t offset, T v) { std::memcpy(to + offset, &v, sizeof v); }
void makeSkeleton(Person &p) {
    who = &p;
    const std::size_t n = p.bones.size();
    defs.assign(n * 0x50, 0), parents.resize(n), buf.assign((2 * n + 1) * 12 + n, 0);
    for (std::size_t b = 0; b < n; ++b) {
        std::memcpy(&defs[b * 0x50], &p.bones[b].bind, 16), std::memcpy(&defs[b * 0x50 + 16], &p.bones[b].place, 12);
        parents[b] = std::int16_t(p.bones[b].parent);
        std::memcpy(&buf[b * 12], &p.bones[b].live, 16), std::memcpy(&buf[b * 12 + 4], &p.bones[b].livePlace, 12);
        const auto slot = std::int16_t(b);
        std::memcpy(reinterpret_cast<std::uint8_t *>(&buf[(2 * n + 1) * 12]) + b * 2, &slot, 2);
    }
    std::memset(skeleton, 0, sizeof skeleton);
    set(skeleton, 0, buf.data()), set(skeleton, 0x14, std::uint32_t(1)), set(skeleton, 0x18, static_cast<void *>(group));
    set(skeleton, 0x1B8, std::uint64_t(0x1234567)), set(skeleton, 0x1D0, std::uint32_t(p.own)), set(skeleton, 0x1D4, std::uint32_t(n)), set(skeleton, 0x1D8, std::int32_t(n));
    set(skeleton, 0x198, static_cast<void *>(parents.data() + p.own));
    set(group, 0x28, static_cast<void *>(defs.data())), set(group, 0x40, static_cast<void *>(parents.data())), set(group, 0x6C, std::uint16_t(p.own));
}
}  // namespace img

static void game() {
    using img::set;
    img::makeImage();
    Person p = person();
    img::makeSkeleton(p);
    Sheet sheet(p);
    img::sheet = &sheet;
    const auto base = reinterpret_cast<std::uintptr_t>(img::base), skel = reinterpret_cast<std::uintptr_t>(img::skeleton);
    std::vector<std::string> log;
    const auto say = [&](const char *l) { log.push_back(l); };
    Engine &e = engine();

    // Another build is left alone.
    set(img::base, 0x108, std::uint32_t(1));
    check(!ensure(base, 1, say) && e.on < 0 && log.size() == 1 && log[0].find("not game build") != std::string::npos, "another build");
    check(img::base[sixm::larp::face_shape::skelPoseRva] == 0x41 && img::base[motionJob.rva] == 0x41, "nothing written");
    set(img::base, 0x108, peStamp);
    e.on = 0;
    // A job another mod has changed: the skeleton stage alone, and it says so.
    img::base[clothJob.rva] = 0xE9;
    check(ensure(base, 2, say) && !e.frames && log.back().find("NOT followed") != std::string::npos, "somebody else's cloth hook: " + log.back());
    img::base[clothJob.rva] = 0x41;
    detach(true);
    check(ensure(base, 3, say) && e.frames, "all three in place: " + log.back());

    // The memory of the two jobs, as the game lays it out.
    const std::size_t cells = sheet.cells.size();
    alignas(16) static float frameA[0x2000], frameB[0x2000];
    alignas(16) std::uint8_t motionJobMem[0x60]{}, clothJobMem[0x60]{}, owner[0x100]{}, parts[0x100]{}, comp[0x80]{}, desc[0x40]{}, solver[0x240]{};
    std::vector<std::uint64_t> map(4 + (p.bones.size() * 12 + 7) / 8);
    auto *m = reinterpret_cast<std::uint8_t *>(map.data());
    const std::uint64_t layout = 0xABCDEF0123ull;
    set(m, 0, mapStamp(layout, 0x1234567)), set(m, 0x18, std::uint32_t(p.bones.size() * 12));
    std::copy(sheet.records.begin(), sheet.records.end(), m + 0x20);
    set(owner, 8 + 0x28, layout), set(owner, 8 + 0x34, std::uint16_t(cells * 4)), set(owner, 0x88, static_cast<void *>(m)), set(owner, 0x98, static_cast<void *>(parts));
    set(desc, 0x28, layout), set(desc, 0x34, std::uint32_t(cells * 4));
    std::memset(parts + 0xC0, 0xFF, 8), parts[0xC0 + 3] = 2;
    set(parts, 0x10 + 2 * 8, static_cast<void *>(comp)), set(comp, 0x60, skel);
    set(solver, 0x60, static_cast<void *>(solver)), set(solver, 0x178, 3.5f);
    set(motionJobMem, 0x28, static_cast<void *>(frameA)), set(motionJobMem, 0x30, static_cast<void *>(owner));
    set(clothJobMem, 0x28, static_cast<void *>(frameB)), set(clothJobMem, 0x30, static_cast<void *>(desc)), set(clothJobMem, 0x38, static_cast<void *>(owner)), set(clothJobMem, 0x40, static_cast<void *>(solver));
    const auto runMotion = [&] { return reinterpret_cast<bool (*)(void *)>(base + motionJob.rva)(motionJobMem); };
    const auto runCloth = [&] { std::copy(frameA, frameA + cells, frameB); return reinterpret_cast<bool (*)(void *)>(base + clothJob.rva)(clothJobMem); };
    const auto runPose = [&] { reinterpret_cast<void (*)(std::uintptr_t, const float *, const void *)>(base + sixm::larp::face_shape::skelPoseRva)(skel, frameB, m + 0x20); };
    const auto pass = [&] { const bool ok = runMotion() && runCloth(); runPose(); return ok; };

    // Nobody posed: the game's own frame, untouched.
    check(pass() && img::motions == 1 && img::cloths == 1 && !img::updates && std::equal(sheet.cells.begin(), sheet.cells.end(), frameB), "the hooks change nothing without a hero");

    // The ped, its skeleton, its rig: through the game's own look-ups.
    check(!resolvePed(base, 41, 0), "no such ped");
    const auto cped = resolvePed(base, 42, 0);
    GameSkeleton g;
    check(cped && g.openFor(base, cped) && g.obj == skel && g.prefix() == p.own, "the ped's skeleton");
    auto r = std::make_unique<Rig>();
    const char *no = build(g, *r);
    check(!no && !g.fault, std::string("read from memory: ") + (no ? no : ""));
    r->skel = g.obj, r->count = g.count, r->layout = g.layout;
    Body *b = e.bodies.bind(1, *r);
    hero::Pose pose;
    testPose("fly", pose);
    auto f = std::make_unique<Frame>();
    evaluate(*r, pose, 1, *f);
    Wind wind{true, {0, 9, 0}};
    e.bodies.publish(*b, *f, wind, GetTickCount64());
    check(pass(), "a frame with a hero");
    check(!e.fault && b->built == 1 && b->dressed == 1 && b->posed == 1 && !b->stale && img::updates == 1, "all three stages");
    check(img::solverFlags[0] == 2 && img::solverFlags[1] == 0x10 && img::solverSpeed0 == 0.f, "the cloth is told the speed and starts from rest");
    float back;
    std::memcpy(&back, solver + 0x178, 4);
    check(back == 3.5f && !(solver[0x207] & 0x10), "and has its own numbers back afterwards");
    // Let go while its cloth is being worked out: the solver still gets its own numbers back.
    e.bodies.bind(1, *r), e.bodies.publish(*b, *f, wind, GetTickCount64());
    img::during = [] { engine().bodies.releaseAll(); };
    pass();
    img::during = nullptr;
    std::memcpy(&back, solver + 0x178, 4);
    check(img::solverFlags[1] == 0x10 && back == 3.5f && !(solver[0x207] & 0x10) && !e.lent, "given back though the body is gone");
    // And when another stage faulted meanwhile; from then on nothing is written.
    b = e.bodies.bind(1, *r), e.bodies.publish(*b, *f, wind, GetTickCount64());
    img::during = [] { engine().fault = 1; };
    pass();
    img::during = nullptr;
    std::memcpy(&back, solver + 0x178, 4);
    check(back == 3.5f && !(solver[0x207] & 0x10) && !e.lent, "given back after a fault");
    img::solverFlags[1] = 0, pass();
    check(!(img::solverFlags[1] & 0x10) && !e.lent, "nothing is written after a fault");
    e.fault = 0;
    b = e.bodies.bind(1, *r), e.bodies.publish(*b, *f, wind, GetTickCount64()), pass();
    const auto held = [&](const char *bone) { return &img::buf[std::size_t(p.by.at(bone)) * 12]; };
    for (int i = 0; i < f->n; ++i) {
        const Node &d = r->node[f->w[i].node];
        const Quat &q = f->w[i].turn;
        const float *c = &img::buf[std::size_t(d.bone) * 12], *in = frameB + sheet.get(std::size_t(d.bone), 1);
        check(c[0] == q.x && c[3] == q.w && in[0] == q.x && in[3] == q.w, "skeleton and frame hold the pose");
    }
    // Half way in: once, though three stages work on it.
    testPose("arm", pose), evaluate(*r, pose, .5f, *f);
    for (int i = 0; i < 3; ++i) {
        e.bodies.publish(*b, *f, {}, GetTickCount64());
        pass();
        const auto arm = std::size_t(p.by.at("skel_r_upperarm"));
        const float *c = held("skel_r_upperarm");
        const Quat want = hero::slerp(p.bones[arm].live, r->retarget.local(Bone::upperArmR, pose), .5f), is{c[0], c[1], c[2], c[3]};
        check(hero::degreesBetween(want, is) < .3f, "half way, not three quarters: " + std::to_string(hero::degreesBetween(want, is)));
    }
    // A map that is not this frame's, and a skeleton that became somebody else's: not touched.
    set(m, 0, std::uint64_t(1));
    evaluate(*r, pose, 1, *f), e.bodies.publish(*b, *f, {}, GetTickCount64());
    runMotion();
    check(b->stale > 0 && std::equal(sheet.cells.begin(), sheet.cells.end(), frameA), "another frame's map");
    set(m, 0, mapStamp(layout, 0x1234567));
    set(img::skeleton, 0x1D4, std::uint32_t(3));
    const auto was = img::updates;
    runPose();
    check(img::updates == was, "another skeleton at the same place");
    set(img::skeleton, 0x1D4, std::uint32_t(p.bones.size()));
    // A pointer into nothing: one fault, engine off, the game goes on.
    set(img::skeleton, 0, std::uintptr_t(0x7FFFFFF00000));
    e.bodies.publish(*b, *f, {}, GetTickCount64());
    poseStage(skel);
    check(e.fault == 1 && !ensure(base, 9, say), "a fault switches the engine off");
    img::makeSkeleton(p);
    check(pass() && std::equal(sheet.cells.begin(), sheet.cells.end(), frameB), "and the game's own animation goes on");
    detach(true);
    e.fault = 0;
    // The module again in the same game: it finds its own hooks.
    e.on = 0, e.motion = e.cloth = nullptr;
    check(ensure(base, 10, say) && e.frames, "taken over after a reload");
    check(pass(), "and they still work");
    detach(true);
    check(pass(), "nothing of SixM is called after it is gone");
}

/// Every check failing by itself, and a wrong pointer in every stage: the game's own animation goes on, one line says why.
static void failsafe() {
    using img::set;
    namespace fs = sixm::larp::face_shape;
    img::makeImage();
    Person p = person();
    img::makeSkeleton(p);
    Sheet sheet(p);
    img::sheet = &sheet;
    const auto base = reinterpret_cast<std::uintptr_t>(img::base), skel = reinterpret_cast<std::uintptr_t>(img::skeleton);
    const std::size_t cells = sheet.cells.size();
    std::vector<std::string> log;
    const auto say = [&](const char *l) { log.push_back(l); };
    Engine &e = engine();
    const auto heroLines = [&] { return std::count_if(log.begin(), log.end(), [](const std::string &l) { return l.starts_with("SixM hero"); }); };

    // Code that is not what it should be.
    img::base[pedResolveRva] ^= 1;
    for (int i = 1; i < 50; ++i) check(!ensure(base, std::uint64_t(i) * 1000, say), "another ped look-up");
    check(e.on < 0 && heroLines() == 1 && img::base[motionJob.rva] == motionJob.b[0] && img::base[clothJob.rva] == clothJob.b[0] && img::base[fs::skelPoseRva] == fs::poseRoutine.b[0],
          "one line, nothing hooked");
    img::base[pedResolveRva] ^= 1;
    e.on = 0, e.retryAt = 0, log.clear();
    check(!ensure(0x10000, 1, say) && heroLines() == 1, "no game there at all");
    e.on = 0, e.retryAt = 0, log.clear();
    img::base[motionJob.rva + 5] ^= 1;
    for (int i = 1; i < 50; ++i) ensure(base, std::uint64_t(i) * 1000, say);
    check(e.on > 0 && !e.frames && !e.cloth && heroLines() == 1 && log.back().find("NOT followed") != std::string::npos, "another motion job: the skeleton alone, one line");
    img::base[motionJob.rva + 5] ^= 1;
    detach(true);
    e.retryAt = 0, e.on = 0, log.clear();
    check(ensure(base, 1, say) && e.frames && heroLines() == 1, "all of it is right again");

    // A ped that is something else.
    GameSkeleton g;
    check(!g.openFor(base, 0x7FFFFFF00000) && !g.openFor(base, reinterpret_cast<std::uintptr_t>(img::defs.data())), "no ped, no skeleton");
    const auto keep = std::vector<std::uint8_t>(std::begin(img::skeleton), std::end(img::skeleton));
    const auto wreck = [&](std::size_t offset, auto v) {
        set(img::skeleton, offset, v);
        GameSkeleton w;
        auto rig = std::make_unique<Rig>();
        const bool taken = w.openFor(base, resolvePed(base, 42, 0)) && !build(w, *rig) && !w.fault;
        std::copy(keep.begin(), keep.end(), img::skeleton);
        return !taken;
    };
    check(wreck(0x18, std::uintptr_t(0x7FFFFFF00000)) && wreck(0, std::uintptr_t(0)) && wreck(0x1D4, std::uint32_t(0)) && wreck(0x1D0, std::uint32_t(60000)), "a skeleton that is none");
    set(img::group, 0x28, std::uintptr_t(0x7FFFFFF00000));
    {
        GameSkeleton w;
        auto rig = std::make_unique<Rig>();
        check(!w.openFor(base, resolvePed(base, 42, 0)) || build(w, *rig), "a bind pose that can't be read");
    }
    img::makeSkeleton(p);

    // A wrong pointer in every stage. The addresses look like ones, so only the reading itself can tell.
    alignas(16) static float frameA[0x2000], frameB[0x2000];
    alignas(16) std::uint8_t motionMem[0x60]{}, clothMem[0x60]{}, owner[0x100]{}, parts[0x100]{}, comp[0x80]{}, desc[0x40]{}, solver[0x240]{};
    std::vector<std::uint64_t> map(4 + (p.bones.size() * 12 + 7) / 8);
    auto *m = reinterpret_cast<std::uint8_t *>(map.data());
    const std::uint64_t layout = 0xABCDEF0123ull, nowhere = 0x7FFFFFF00000ull;
    const auto lay = [&] {
        set(m, 0, mapStamp(layout, 0x1234567)), set(m, 0x18, std::uint32_t(p.bones.size() * 12)), std::copy(sheet.records.begin(), sheet.records.end(), m + 0x20);
        set(owner, 8 + 0x28, layout), set(owner, 8 + 0x34, std::uint16_t(cells * 4)), set(owner, 0x88, static_cast<void *>(m)), set(owner, 0x98, static_cast<void *>(parts));
        set(desc, 0x28, layout), set(desc, 0x34, std::uint32_t(cells * 4));
        std::memset(parts + 0xC0, 0xFF, 8), parts[0xC0 + 3] = 2;
        set(parts, 0x10 + 2 * 8, static_cast<void *>(comp)), set(comp, 0x60, skel), set(solver, 0x60, static_cast<void *>(solver));
        set(motionMem, 0x28, static_cast<void *>(frameA)), set(motionMem, 0x30, static_cast<void *>(owner));
        set(clothMem, 0x28, static_cast<void *>(frameB)), set(clothMem, 0x30, static_cast<void *>(desc)), set(clothMem, 0x38, static_cast<void *>(owner)), set(clothMem, 0x40, static_cast<void *>(solver));
    };
    const auto runMotion = [&] { return reinterpret_cast<bool (*)(void *)>(base + motionJob.rva)(motionMem); };
    const auto runCloth = [&] { std::copy(frameA, frameA + cells, frameB); return reinterpret_cast<bool (*)(void *)>(base + clothJob.rva)(clothMem); };
    const auto untouched = [&](const float *f) { return std::equal(sheet.cells.begin(), sheet.cells.end(), f); };
    GameSkeleton good;
    auto r = std::make_unique<Rig>();
    check(good.openFor(base, resolvePed(base, 42, 0)) && !build(good, *r), "the right one is taken again");
    r->skel = good.obj, r->count = good.count, r->layout = good.layout;
    hero::Pose pose;
    testPose("fly", pose);
    auto f = std::make_unique<Frame>();
    evaluate(*r, pose, 1, *f);
    const auto hero = [&] { e.fault = 0; Body *b = e.bodies.bind(1, *r); e.bodies.publish(*b, *f, {}, GetTickCount64()); };
    struct Wrong { const char *what; std::uint8_t *in; std::size_t offset; };
    for (const Wrong &w : {Wrong{"the job's owner", motionMem, 0x30}, Wrong{"its parts", owner, 0x98}, Wrong{"its component", parts, 0x10 + 2 * 8}, Wrong{"the bone map", owner, 0x88}}) {
        lay(), hero(), set(w.in, w.offset, nowhere);
        const int before = img::motions;
        check(runMotion() && img::motions == before + 1 && untouched(frameA), std::string("the game's frame as it was: ") + w.what);
        check(e.fault == 2, std::string("one fault in the motion stage: ") + w.what);
        lay();
        check(runMotion() && untouched(frameA) && !ensure(base, 1, say), std::string("off from then on: ") + w.what);
    }
    lay(), hero(), set(clothMem, 0x30, nowhere);
    e.bodies.publish(*e.bodies.of(1), *f, {}, GetTickCount64() - 10000);  // the motion stage does nothing this time
    runMotion(), hero();
    const int before = img::cloths;
    check(runCloth() && img::cloths == before + 1 && untouched(frameB) && e.fault == 3, "a wrong pointer in the cloth stage");
    // Numbers instead of pointers are not even followed.
    for (const std::uint64_t odd : {std::uint64_t(0), std::uint64_t(7), std::uint64_t(0x100000001), ~std::uint64_t(0)}) {
        lay(), hero(), set(motionMem, 0x30, odd);
        check(runMotion() && !e.fault && untouched(frameA), "no pointer at all");
    }
    lay(), hero();
    check(runMotion() && !e.fault && !untouched(frameA), "and with the right ones the pose is there");
    detach(true);
    check(runMotion() && untouched(frameA), "gone with the module");
}
#endif

int main(int argc, char **argv) {
    const std::string suite = argc > 1 ? argv[1] : "";
    try {
        if (suite == "fit") fit();
        else if (suite == "blend") blend();
        else if (suite == "refuse") refuse();
        else if (suite == "frame") frame();
        else if (suite == "bodies") bodies();
        else if (suite == "moves") moves();
        else if (suite == "trouble") trouble();
#ifdef _WIN32
        else if (suite == "game") game();
        else if (suite == "failsafe") failsafe();
#endif
        else throw std::runtime_error("which suite?");
    } catch (const std::exception &e) {
        std::cerr << suite << ": " << e.what() << "\n";
        return 1;
    }
    std::cout << suite << " ok\n";
}
