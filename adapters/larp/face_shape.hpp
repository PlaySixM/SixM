#pragma once
// SixM Online face shape (0.2.40 creator): jaw, chin, cheekbones, head, eyes, ears and neck, for the player, every other
// player's replica and the creator's preview person. The values come from the server only (online.creator: the look's
// shape.face, shared/body_look.hpp); this module moves the head's own bones by them.
//
// GTA VI has no face-feature natives (REPORT_NATIVE_CHARACTER_CUSTOMISATION.md): a face is drawn by bones of the head,
// posed every frame from the animation. The only way to reshape it is to move those bones after the game posed them.
// What that means for players:
//   - it shows close up. Far away the game draws a simpler head (LOD) that has no such bones, so it looks like the
//     person's own face there;
//   - nose, lips and brows are driven by facial expressions, not by bones this can hold: they are not offered;
//   - head and eye growth are capped (adults only, Kerosene's limits: never widen them).
//
// Credits. The pose routine, the bone look-up and how to move bones after the game posed them come from the research
// of KLVS and Z-ROX (their notice asks every work built on it to credit "KLVS and Z-ROX"), as the Modmee Character
// Editor by Modmee uses it. SixM's code here is its own, written from Kerosene's Body Shape (src/bodyshape.cpp, MIT,
// third_party/kerosene/LICENSE), which SixM's F8 menu is built from. No GPL code is copied.
//
// How (game build 1.0.2.1 only):
//   A ped's skeleton object comes from its vtable (+0xA8, a getter). Its pose buffer (+0) holds 48 bytes per posed slot
//   (rotation, translation, scale), then the root, the object-space transforms and the bone -> slot table; +0x1D0 the
//   rig's bones, +0x1D4 every bone, +0x1D8 the posed slots. A bone is found by the joaat of its name (0x000746E0); its
//   world position (0x04FB4F10) and rotation (0x05129280) steer each control along the head's own directions.
//   The game poses every skeleton in one routine (0x04DA5740, three register arguments, no stack arguments). Its first
//   19 bytes are replaced by a jump to a small stub that runs them, the rest of the routine, then calls SixM with the
//   skeleton. The stub lives in its own page that is never freed (a game thread can never fall into freed memory); the
//   bytes are written while every other thread is suspended and none is inside them. In the callback, the bone offsets
//   of that skeleton go on top of the game's own pose and the object-space transforms are rebuilt (0x04DA4DB0).
// What keeps it safe:
//   - the image's PE stamp and size and every routine's first bytes are checked before anything is called or written;
//     a routine another mod changed is left alone (the face is then off and says why);
//   - every read, write and game call is under SEH; a fault inside the pose switches the face off for the session;
//   - nothing is hooked until a face value other than 0 has to be drawn; a skeleton is looked up in a fixed table
//     (no allocation, no lock on the game's threads).
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include "../../shared/body_look.hpp"

namespace sixm::larp::face_shape {

inline constexpr uint64_t boneIndexRva = 0x000746E0;  // bool (skel, u32 joaat, int *index)
inline constexpr uint64_t skelUpdateRva = 0x04DA4DB0; // void (skel): object-space transforms from the locals
inline constexpr uint64_t skelPoseRva = 0x04DA5740;   // the pose routine (hooked)
inline constexpr uint64_t worldPosRva = 0x04FB4F10;   // void (skel, V4 *out, int bone)
inline constexpr uint64_t worldRotRva = 0x05129280;   // void (skel, V4 *out, int bone)
struct Sig { uint64_t rva; uint8_t n; uint8_t b[24]; };
inline constexpr Sig sigs[] = {
    {boneIndexRva, 16, {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x38}},
    {skelUpdateRva, 16, {0x56, 0x57, 0x48, 0x83, 0xEC, 0x28, 0x8B, 0x81, 0xD4, 0x01, 0x00, 0x00, 0x85, 0xC0, 0x7E, 0x4A}},
    {worldPosRva, 16, {0x56, 0x57, 0x48, 0x83, 0xEC, 0x68, 0xC5, 0xF8, 0x29, 0x74, 0x24, 0x50, 0x41, 0x83, 0xF8, 0xFF}},
    {worldRotRva, 16, {0x56, 0x57, 0x48, 0x81, 0xEC, 0x98, 0x00, 0x00, 0x00, 0xC5, 0x78, 0x29, 0x8C, 0x24, 0x80, 0x00}},
};
/// The pose routine's first whole instructions (eight pushes and sub rsp, 128h): what the stub runs before going on.
inline constexpr Sig poseRoutine = {skelPoseRva, 19, {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53,
                                                      0x48, 0x81, 0xEC, 0x28, 0x01, 0x00, 0x00}};

/// The game's bone name hash (Jenkins one-at-a-time over the lower-case name).
constexpr uint32_t joaat(std::string_view s) noexcept {
    uint32_t h = 0;
    for (char c : s) {
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        h += uint8_t(c);
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    h += h << 15;
    return h;
}

// ---- the controls ----------------------------------------------------------------------------------------------------
// Kinds: scale along the head's side / up / forward / all axes; move sideways (mirrored on the right), up, forward, back.
// lo / hi: the value at -100 / +100, a scale share or metres (Kerosene's ranges: adults only, never widen the head's
// 0.10 and the eyes' 0.12 growth).
enum Kind { side, up, fwd, all, mside, mup, mfwd, mback };
struct Control { look::Face face; const char *bone[2]; Kind kind; float lo, hi; };
inline constexpr Control controls[look::faceCount] = {
    {look::headWidth, {"bm_head", nullptr}, side, -0.15f, 0.10f},
    {look::headHeight, {"bm_head", nullptr}, up, -0.15f, 0.10f},
    {look::headDepth, {"bm_head", nullptr}, fwd, -0.15f, 0.10f},
    {look::headBack, {"bm_occipitalis", nullptr}, mback, -0.010f, 0.012f},
    {look::jawSize, {"fb_jaw", nullptr}, all, -0.12f, 0.12f},
    {look::jawWidth, {"fb_jaw", nullptr}, side, -0.25f, 0.25f},
    {look::jawForward, {"fb_jaw", nullptr}, mfwd, -0.012f, 0.012f},
    {look::jawHeight, {"fb_jaw", nullptr}, mup, -0.012f, 0.012f},
    {look::chinSize, {"bm_chin", nullptr}, all, -0.30f, 0.30f},
    {look::chinWidth, {"bm_chin", nullptr}, side, -0.30f, 0.30f},
    {look::chinForward, {"bm_chin", nullptr}, mfwd, -0.012f, 0.012f},
    {look::chinHeight, {"bm_chin", nullptr}, mup, -0.012f, 0.012f},
    {look::cheekFullness, {"bm_l_cheek", "bm_r_cheek"}, all, -0.30f, 0.30f},
    {look::cheeksOut, {"bm_l_cheek", "bm_r_cheek"}, mside, -0.010f, 0.010f},
    {look::cheekHeight, {"bm_l_cheek", "bm_r_cheek"}, mup, -0.010f, 0.010f},
    {look::eyeSize, {"fb_l_eyeball", "fb_r_eyeball"}, all, -0.12f, 0.12f},
    {look::eyeSpacing, {"fb_l_eyeball", "fb_r_eyeball"}, mside, -0.004f, 0.004f},
    {look::eyeHeight, {"fb_l_eyeball", "fb_r_eyeball"}, mup, -0.004f, 0.004f},
    {look::eyeDepth, {"fb_l_eyeball", "fb_r_eyeball"}, mfwd, -0.004f, 0.004f},
    {look::earSize, {"earrig_l_canal", "earrig_r_canal"}, all, -0.25f, 0.30f},
    {look::earsOut, {"earrig_l_canal", "earrig_r_canal"}, mside, -0.008f, 0.008f},
    {look::earHeight, {"earrig_l_canal", "earrig_r_canal"}, mup, -0.008f, 0.008f},
    {look::throat, {"bm_throat2", nullptr}, mfwd, -0.008f, 0.010f},
    {look::neckSides, {"bm_l_mastoid2", "bm_r_mastoid2"}, mside, -0.008f, 0.010f},
};

/// A slider's value (-100..100) in the control's units.
inline float valueOf(int i, int pct) noexcept {
    if (i < 0 || i >= look::faceCount) return 0.f;
    pct = std::clamp(pct, look::valueMin, look::valueMax);
    const Control &c = controls[i];
    const float v = pct >= 0 ? float(pct) / 100.f * c.hi : float(-pct) / 100.f * c.lo;
    return std::clamp(v, c.lo, c.hi);
}

// ---- vector maths ------------------------------------------------------------------------------------------------------
inline void qrot(const float *q, const float *v, float *o) noexcept {
    const float tx = 2 * (q[1] * v[2] - q[2] * v[1]), ty = 2 * (q[2] * v[0] - q[0] * v[2]), tz = 2 * (q[0] * v[1] - q[1] * v[0]);
    const float x = v[0] + q[3] * tx + (q[1] * tz - q[2] * ty);
    const float y = v[1] + q[3] * ty + (q[2] * tx - q[0] * tz);
    const float z = v[2] + q[3] * tz + (q[0] * ty - q[1] * tx);
    o[0] = x, o[1] = y, o[2] = z;
}
inline float vlen(const float *v) noexcept { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
inline bool normalise(float *v) noexcept {
    const float l = vlen(v);
    if (!(l > 1e-6f)) return false;
    v[0] /= l, v[1] /= l, v[2] /= l;
    return true;
}

/// The head's own directions in the world: side (to the person's left), up, forward.
struct Basis { float side[3], up[3], fwd[3]; };
/// From the eyes (left, right), the head and the neck bone positions. False when they make no basis.
inline bool basisOf(const float *eyeL, const float *eyeR, const float *head, const float *neck, Basis &b) noexcept {
    for (int i = 0; i < 3; ++i) b.side[i] = eyeL[i] - eyeR[i], b.up[i] = head[i] - neck[i];
    if (!normalise(b.side)) return false;
    const float du = b.up[0] * b.side[0] + b.up[1] * b.side[1] + b.up[2] * b.side[2];
    for (int i = 0; i < 3; ++i) b.up[i] -= b.side[i] * du;
    if (!normalise(b.up)) return false;
    b.fwd[0] = b.side[1] * b.up[2] - b.side[2] * b.up[1];
    b.fwd[1] = b.side[2] * b.up[0] - b.side[0] * b.up[2];
    b.fwd[2] = b.side[0] * b.up[1] - b.side[1] * b.up[0];
    const float em[3] = {(eyeL[0] + eyeR[0]) / 2 - head[0], (eyeL[1] + eyeR[1]) / 2 - head[1], (eyeL[2] + eyeR[2]) / 2 - head[2]};
    if (b.fwd[0] * em[0] + b.fwd[1] * em[1] + b.fwd[2] * em[2] < 0)
        for (float &f : b.fwd) f = -f;  // forward is where the eyes are
    return true;
}

// ---- the offsets of one skeleton ------------------------------------------------------------------------------------
/// One bone: its offset (t, added to the game's translation) and scale (s, multiplied), and what the game itself had
/// there (bt, bs: kept so the offset always goes on the game's own value, never on SixM's from the frame before).
struct Edit {
    int slot{-1}, bone{-1};
    float t[3]{0, 0, 0}, s[3]{1, 1, 1};
    float lt[3]{}, bt[3]{}, ls[3]{}, bs[3]{1, 1, 1};
    bool seen{};
};
inline constexpr int maxEdits = 16;  // 13 head bones are used
struct Set {
    uintptr_t skel{};
    int n{}, slots{};
    Edit e[maxEdits];
};

/// Puts a set's offsets on a pose buffer (48 bytes per slot: rotation x y z w, translation x y z w, scale x y z w) of
/// `slots` posed slots. Pure: called by the pose callback on a game thread, tested headless. True when it wrote.
inline bool pose(Set &S, float *buf, int slots) noexcept {
    if (!buf || slots != S.slots) return false;
    bool wrote = false;
    for (int i = 0; i < S.n && i < maxEdits; ++i) {
        Edit &e = S.e[i];
        if (e.slot < 0 || e.slot >= slots) continue;
        float *d = buf + size_t(e.slot) * 12;
        // The game's own value: what is there now, unless it is still what SixM wrote last (the game did not pose it again).
        if (!e.seen || d[4] != e.lt[0] || d[5] != e.lt[1] || d[6] != e.lt[2]) e.bt[0] = d[4], e.bt[1] = d[5], e.bt[2] = d[6];
        if (!e.seen || d[8] != e.ls[0] || d[9] != e.ls[1] || d[10] != e.ls[2]) e.bs[0] = d[8], e.bs[1] = d[9], e.bs[2] = d[10];
        const float nt[3] = {e.bt[0] + e.t[0], e.bt[1] + e.t[1], e.bt[2] + e.t[2]};
        const float ns[3] = {e.bs[0] * e.s[0], e.bs[1] * e.s[1], e.bs[2] * e.s[2]};
        if (!std::isfinite(nt[0] + nt[1] + nt[2] + ns[0] + ns[1] + ns[2])) continue;
        d[4] = nt[0], d[5] = nt[1], d[6] = nt[2];
        d[8] = ns[0], d[9] = ns[1], d[10] = ns[2];
        std::memcpy(e.lt, nt, 12), std::memcpy(e.ls, ns, 12);
        e.seen = wrote = true;
    }
    return wrote;
}

/// Builds the set for one skeleton from the face values. `G` is the game (or a stand-in): bone(name) -> index or -1,
/// slot(bone) -> posed slot or -1, parent(bone), worldPos(bone, float[3]), worldRot(bone, float[4]) (false on failure),
/// skel() and slots(). `live`: the set bound before for this skeleton (what is known of the game's own values carries
/// over, so a rebind never starts from SixM's own offsets). Every head bone of the table gets an entry, so a control
/// that went back to 0 puts the game's own value back. False when the skeleton has no head to steer by.
template <class G> bool build(G &g, const std::int8_t *face, const Set *live, Set &S) {
    S = Set{};
    S.skel = g.skel();
    S.slots = g.slots();
    float el[3], er[3], hd[3], nk[3];
    Basis b;
    if (!g.worldPos(g.bone("fb_l_eyeball"), el) || !g.worldPos(g.bone("fb_r_eyeball"), er) || !g.worldPos(g.bone("skel_head"), hd) ||
        !g.worldPos(g.bone("skel_neck1"), nk) || !basisOf(el, er, hd, nk, b))
        return false;
    const float *dir[3] = {b.side, b.up, b.fwd};
    auto entry = [&](const char *name) -> Edit * {
        const int bone = g.bone(name), slot = bone >= 0 ? g.slot(bone) : -1;
        if (slot < 0) return nullptr;
        for (int i = 0; i < S.n; ++i)
            if (S.e[i].slot == slot) return &S.e[i];
        if (S.n >= maxEdits) return nullptr;
        Edit &e = S.e[S.n++];
        e.slot = slot, e.bone = bone;
        if (live && live->skel == S.skel)
            for (int i = 0; i < live->n && i < maxEdits; ++i)
                if (live->e[i].slot == slot && live->e[i].seen) {
                    std::memcpy(e.lt, live->e[i].lt, 12), std::memcpy(e.bt, live->e[i].bt, 12);
                    std::memcpy(e.ls, live->e[i].ls, 12), std::memcpy(e.bs, live->e[i].bs, 12);
                    e.seen = true;
                }
        return &e;
    };
    for (int c = 0; c < look::faceCount; ++c) {
        const Control &ctl = controls[c];
        const float v = valueOf(c, face ? face[ctl.face] : 0);
        for (int k = 0; k < 2; ++k) {
            if (!ctl.bone[k]) continue;
            Edit *e = entry(ctl.bone[k]);
            if (!e || v == 0) continue;
            if (ctl.kind == all) {
                for (float &x : e->s) x *= 1.f + v;
            } else if (ctl.kind <= fwd) {  // scale along the bone's own axis closest to the head's side / up / forward
                float q[4];
                if (!g.worldRot(e->bone, q)) continue;
                int best = 0;
                float bd = -1;
                for (int a = 0; a < 3; ++a) {
                    const float ax[3] = {a == 0 ? 1.f : 0.f, a == 1 ? 1.f : 0.f, a == 2 ? 1.f : 0.f};
                    float w[3];
                    qrot(q, ax, w);
                    const float d = std::fabs(w[0] * dir[ctl.kind][0] + w[1] * dir[ctl.kind][1] + w[2] * dir[ctl.kind][2]);
                    if (d > bd) bd = d, best = a;
                }
                e->s[best] *= 1.f + v;
            } else {  // move along the head's direction, turned into the parent bone's space
                float q[4];
                if (!g.worldRot(g.parent(e->bone), q)) continue;
                const float *want = dir[ctl.kind == mback ? 2 : ctl.kind - mside];
                const float sg = (ctl.kind == mside && k == 1) || ctl.kind == mback ? -1.f : 1.f;
                const float wv[3] = {want[0] * v * sg, want[1] * v * sg, want[2] * v * sg};
                const float qc[4] = {-q[0], -q[1], -q[2], q[3]};
                float lv[3];
                qrot(qc, wv, lv);
                if (!std::isfinite(lv[0] + lv[1] + lv[2])) continue;
                for (int i = 0; i < 3; ++i) e->t[i] += lv[i];
            }
        }
    }
    return S.n > 0;
}

// ---- every skeleton SixM shapes --------------------------------------------------------------------------------------
/// The player, the preview person, the probe person and up to 32 replicas: a fixed table the pose threads read without
/// a lock. Each slot rotates three sets and is rebound at most every 100 ms, so a set a pose thread may still be reading
/// is never the one being filled.
class Table {
  public:
    static constexpr int size = 40;
    static constexpr uint64_t rebindMs = 100;
    /// The set of a skeleton, for the pose thread (null: not one of SixM's).
    Set *find(uintptr_t skel) noexcept {
        if (!skel) return nullptr;
        for (auto &s : slots_)
            if (s.skel.load(std::memory_order_acquire) == skel) {
                Set *S = s.live.load(std::memory_order_acquire);
                return S && S->skel == skel ? S : nullptr;
            }
        return nullptr;
    }
    /// The set bound for a subject (script fiber only).
    const Set *live(uint64_t key) const noexcept {
        const Slot *s = slotOf(key);
        return s ? s->live.load(std::memory_order_acquire) : nullptr;
    }
    enum class Bound { ok, later, full };
    /// Binds `set` for subject `key` (script fiber only): `later` within 100 ms of its last bind, `full` without a slot.
    Bound bind(uint64_t key, const Set &set, uint64_t now) noexcept {
        Slot *s = slotOf(key);
        if (!s)
            for (auto &f : slots_)
                if (!f.key) { s = &f; break; }
        if (!s) return Bound::full;
        if (s->key == key && s->boundAt && now - s->boundAt < rebindMs) return Bound::later;
        Set *fresh = &s->sets[s->next];
        s->next = (s->next + 1) % 3;
        *fresh = set;
        if (s->skel.load(std::memory_order_relaxed) != set.skel) s->live.store(nullptr, std::memory_order_release);
        s->skel.store(set.skel, std::memory_order_release);
        s->live.store(fresh, std::memory_order_release);
        s->key = key;
        s->boundAt = now ? now : 1;
        return Bound::ok;
    }
    /// The subject's skeleton is no longer shaped (script fiber only).
    void clear(uint64_t key) noexcept {
        if (Slot *s = slotOf(key)) {
            s->live.store(nullptr, std::memory_order_release);
            s->skel.store(0, std::memory_order_release);
            s->key = 0;
            s->boundAt = 0;
        }
    }
    void clearAll() noexcept {
        for (auto &s : slots_) {
            s.live.store(nullptr, std::memory_order_release);
            s.skel.store(0, std::memory_order_release);
            s.key = 0;
            s.boundAt = 0;
        }
    }
    int used() const noexcept {
        int n = 0;
        for (const auto &s : slots_) n += s.key ? 1 : 0;
        return n;
    }

  private:
    struct Slot {
        std::atomic<uintptr_t> skel{0};
        std::atomic<Set *> live{nullptr};
        Set sets[3];
        int next{};
        uint64_t key{}, boundAt{};
    };
    Slot *slotOf(uint64_t key) noexcept {
        if (!key) return nullptr;
        for (auto &s : slots_) if (s.key == key) return &s;
        return nullptr;
    }
    const Slot *slotOf(uint64_t key) const noexcept {
        if (!key) return nullptr;
        for (const auto &s : slots_) if (s.key == key) return &s;
        return nullptr;
    }
    Slot slots_[size];
};

/// The gate on any memory (`read(address, out, n)`), reads only: the four routines and the pose routine's first bytes.
/// `hookedOk`: a pose routine that already starts with an absolute jump passes (the F8 menu asks after the game module
/// may have put its own hook in; whether that hook is SixM's, CreatorStatus::face says).
template <class M> const char *gate(const M &m, uint64_t base, bool hookedOk = false) {
    auto same = [&](const Sig &s) {
        uint8_t now[24]{};
        return m.read(base + s.rva, now, s.n) && std::memcmp(now, s.b, s.n) == 0;
    };
    for (const Sig &s : sigs)
        if (!same(s)) return "the game's skeleton routines aren't where build 1.0.2.1 has them";
    if (same(poseRoutine)) return nullptr;
    uint8_t jmp[6]{};
    if (hookedOk && m.read(base + poseRoutine.rva, jmp, sizeof jmp) && jmp[0] == 0xFF && jmp[1] == 0x25 && !jmp[2] && !jmp[3] && !jmp[4] &&
        !jmp[5])
        return nullptr;
    return "the game's pose routine was changed (another mod may hook it)";
}

}  // namespace sixm::larp::face_shape

#if defined(_WIN32) && defined(_MSC_VER)
#include <windows.h>
#include <tlhelp32.h>
#include <cstdio>
#include <cstdlib>
namespace sixm::larp::face_shape {

// ---- the hook --------------------------------------------------------------------------------------------------------
inline constexpr uint64_t hookMagic = 0x31534F504D584953ull;  // "SIXMPOS1"
inline constexpr char hookEnv[] = "SIXM_FACE_POSE_HOOK";
/// The stub's page: never freed (a game thread inside the routine may return into it at any time).
struct Hook {
    uint64_t magic;
    uint64_t target;
    void *volatile cb;   ///< void (*)(uintptr_t skeleton), or null
    volatile LONG busy;  ///< threads inside the callback
    uint32_t installed;
    uint8_t saved[24];
    uint64_t tramp;      ///< address of trampCode (for the stub's indirect call)
    RUNTIME_FUNCTION rf;
    uint8_t unwind[12];
    uint8_t stub[0x60];
    uint8_t trampCode[0x40];
};

inline void emit(uint8_t *&p, std::initializer_list<uint8_t> b) { for (uint8_t x : b) *p++ = x; }
inline void rel32(uint8_t *&p, const volatile void *target) {
    const int32_t r = int32_t(reinterpret_cast<intptr_t>(const_cast<void *>(target)) - reinterpret_cast<intptr_t>(p + 4));
    std::memcpy(p, &r, 4);
    p += 4;
}
/// The stub: push rbx; push rsi; sub rsp,28h; mov rbx,rcx; call [tramp] (the routine's first bytes, then on into it);
/// mov rsi,rax; lock inc [busy]; mov rax,[cb]; if rax: mov rcx,rbx; call rax; lock dec [busy]; mov rax,rsi; return.
/// rdx, r8 and r9 reach the routine untouched (it takes no stack arguments).
inline void buildHook(Hook *h, uintptr_t target, const uint8_t *firstBytes, size_t patch) {
    std::memset(h, 0, sizeof *h);
    h->magic = hookMagic;
    h->target = target;
    std::memcpy(h->saved, firstBytes, patch);
    uint8_t *t = h->trampCode;
    std::memcpy(t, h->saved, patch);
    t += patch;
    emit(t, {0xFF, 0x25, 0, 0, 0, 0});
    const uint64_t back = target + patch;
    std::memcpy(t, &back, 8);
    h->tramp = reinterpret_cast<uint64_t>(h->trampCode);
    uint8_t *p = h->stub;
    emit(p, {0x53, 0x56, 0x48, 0x83, 0xEC, 0x28, 0x48, 0x89, 0xCB});
    emit(p, {0xFF, 0x15});
    rel32(p, &h->tramp);
    emit(p, {0x48, 0x89, 0xC6, 0xF0, 0xFF, 0x05});
    rel32(p, &h->busy);
    emit(p, {0x48, 0x8B, 0x05});
    rel32(p, &h->cb);
    emit(p, {0x48, 0x85, 0xC0, 0x74, 0x05, 0x48, 0x89, 0xD9, 0xFF, 0xD0});
    emit(p, {0xF0, 0xFF, 0x0D});
    rel32(p, &h->busy);
    emit(p, {0x48, 0x89, 0xF0, 0x48, 0x83, 0xC4, 0x28, 0x5E, 0x5B, 0xC3});
    // unwind data (push rbx, push rsi, sub rsp 28h), so the system can walk through the stub
    const uint8_t uw[12] = {0x01, 0x06, 0x03, 0x00, 0x06, 0x42, 0x02, 0x60, 0x01, 0x30, 0x00, 0x00};
    std::memcpy(h->unwind, uw, sizeof uw);
    const auto base = reinterpret_cast<uintptr_t>(h);
    h->rf.BeginAddress = DWORD(reinterpret_cast<uintptr_t>(h->stub) - base);
    h->rf.EndAddress = DWORD(reinterpret_cast<uintptr_t>(p) - base);
    h->rf.UnwindData = DWORD(reinterpret_cast<uintptr_t>(h->unwind) - base);
}
/// The jump written over the routine: jmp [rip+0] to the stub, the rest nops.
inline void jumpBytes(const Hook *h, uint8_t *out, size_t n) {
    std::memset(out, 0x90, n);
    out[0] = 0xFF, out[1] = 0x25;
    out[2] = out[3] = out[4] = out[5] = 0;
    const uint64_t to = reinterpret_cast<uint64_t>(h->stub);
    std::memcpy(out + 6, &to, 8);
}

inline bool peek(uintptr_t a, void *out, size_t n) noexcept {
    __try { std::memcpy(out, reinterpret_cast<const void *>(a), n); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
inline bool readable(uintptr_t a, size_t n) noexcept {
    if (a < 0x10000 || !n) return false;
    MEMORY_BASIC_INFORMATION mi{};
    if (!VirtualQuery(reinterpret_cast<const void *>(a), &mi, sizeof mi) || mi.State != MEM_COMMIT || (mi.Protect & (PAGE_GUARD | PAGE_NOACCESS)))
        return false;
    return a + n <= reinterpret_cast<uintptr_t>(mi.BaseAddress) + mi.RegionSize;
}

/// Writes n bytes over code while every other thread of the game is held, only if none of them is inside the first
/// `guard` bytes. Nothing in the held part allocates or takes a lock. The threads held, or -1 (no list), -2 (a thread is
/// inside), -3 (not writable).
inline int patchCode(uintptr_t target, const uint8_t *bytes, size_t n, size_t guard) {
    HANDLE th[1024];
    char held[1024] = {};
    int count = 0;
    const DWORD pid = GetCurrentProcessId(), me = GetCurrentThreadId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return -1;
    THREADENTRY32 te{};
    te.dwSize = sizeof te;
    if (Thread32First(snap, &te))
        do {
            if (te.th32OwnerProcessID == pid && te.th32ThreadID != me && count < 1024)
                if (HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, te.th32ThreadID)) th[count++] = h;
        } while (Thread32Next(snap, &te));
    CloseHandle(snap);
    int result = 0;
    for (int i = 0; i < count; ++i) held[i] = SuspendThread(th[i]) != DWORD(-1);
    for (int i = 0; i < count && result == 0; ++i) {
        if (!held[i]) continue;
        CONTEXT c;
        c.ContextFlags = CONTEXT_CONTROL;
        if (GetThreadContext(th[i], &c) && c.Rip >= target && c.Rip < target + guard) result = -2;
    }
    if (result == 0) {
        DWORD old = 0;
        if (VirtualProtect(reinterpret_cast<void *>(target), n, PAGE_EXECUTE_READWRITE, &old)) {
            std::memcpy(reinterpret_cast<void *>(target), bytes, n);
            VirtualProtect(reinterpret_cast<void *>(target), n, old, &old);
            FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void *>(target), n);
            result = 1;
        } else {
            result = -3;
        }
    }
    for (int i = 0; i < count; ++i) {
        if (held[i]) ResumeThread(th[i]);
        CloseHandle(th[i]);
    }
    return result == 1 ? count : result;
}

// ---- the game, under SEH -----------------------------------------------------------------------------------------------
struct alignas(16) V4 { float x, y, z, w; };
/// The face's state for the whole game module: the table of shaped skeletons, the hook and why the face is off.
struct State {
    uintptr_t base{};
    Hook *hook{};
    int on{};             ///< 0 not tried, 1 the hook is in place, -1 off (why)
    int tries{};
    uint64_t retryAt{};
    std::atomic<int> fault{0};  ///< 1: a fault inside the pose switched the face off
    char why[96]{};
    Table table;
    /// Another pose for the same skeleton, put on it before the face (hero_pose_game.hpp); it guards itself.
    std::atomic<void (*)(uintptr_t)> before{nullptr};
};
// A plain global, constant-initialised: the pose callback runs on game threads, and a function-local static's init
// guard reads thread-local storage (larp redirects the game's: Kerosene's note in bodyshape.cpp).
#if defined(__cpp_constinit)
inline constinit State g_faceState{};
#else
inline State g_faceState{};
#endif
inline State &state() { return g_faceState; }

inline bool guardedBoneIndex(uintptr_t base, uintptr_t skel, uint32_t id, int &ix) noexcept {
    __try {
        ix = -1;
        if (!reinterpret_cast<bool (*)(uintptr_t, uint32_t, int *)>(base + boneIndexRva)(skel, id, &ix)) ix = -1;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { ix = -1; return false; }
}
inline bool guardedVec(uintptr_t fn, uintptr_t skel, int bone, V4 &out) noexcept {
    __try { reinterpret_cast<void (*)(uintptr_t, V4 *, int)>(fn)(skel, &out, bone); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
inline uintptr_t guardedGetter(uintptr_t fn, uintptr_t ctx) noexcept {
    __try { return reinterpret_cast<uintptr_t (*)(uintptr_t)>(fn)(ctx); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

/// A ped's skeleton, read for a bind (script fiber).
struct Skeleton {
    uintptr_t base{}, obj{}, buf{};
    int n{};
    uint32_t count{}, n0{};
    bool fault{};
    uintptr_t slotTab() const { return buf + size_t(2 * n + 1) * 48; }
    template <class T> bool rd(uintptr_t a, T &v) const { return a > 0x10000 && peek(a, &v, sizeof(T)); }
    bool inImage(uintptr_t a) const { return a >= base && a < base + 0x0B06D000u; }
    bool open(uintptr_t imageBase, uintptr_t ped) {
        *this = Skeleton{};
        base = imageBase;
        uintptr_t vt = 0, fn = 0;
        if (!ped || !rd(ped, vt) || !inImage(vt) || !rd(vt + 0xA8, fn) || !inImage(fn)) return false;
        const uintptr_t o = guardedGetter(fn, ped);
        int32_t posed = 0;
        uint32_t p = 0;
        if (o < 0x10000 || !rd(o, buf) || !rd(o + 0x14, p) || !rd(o + 0x1D0, n0) || !rd(o + 0x1D4, count) || !rd(o + 0x1D8, posed)) return false;
        if (posed <= 0 || posed > 2048 || count == 0 || count > 4096 || p == 0 || p > 48 || n0 > count) return false;
        n = posed;
        if (!readable(buf, size_t(2 * n + 1) * 48 + size_t(count) * 4)) return false;
        obj = o;
        return true;
    }
    // The game interface build() takes.
    uintptr_t skel() const { return obj; }
    int slots() const { return n; }
    int bone(const char *name) {
        int ix = -1;
        if (!guardedBoneIndex(base, obj, joaat(name), ix)) fault = true;
        return ix;
    }
    int slot(int b) const {
        int16_t s = -1;
        if (b < 0 || b >= int(count) || !rd(slotTab() + size_t(b) * 2, s) || s < 0 || s >= n) return -1;
        return s;
    }
    int parent(int b) const {
        int16_t p = -1;
        if (b < 0) return -1;
        if (b < int(n0)) {
            uintptr_t sd = 0, par0 = 0;
            if (rd(obj + 0x18, sd) && sd > 0x10000 && rd(sd + 0x40, par0) && par0 > 0x10000) rd(par0 + size_t(b) * 2, p);
        } else {
            uintptr_t par1 = 0;
            if (rd(obj + 0x198, par1) && par1 > 0x10000) rd(par1 + size_t(b - n0) * 2, p);
        }
        return p;
    }
    bool worldPos(int b, float *o) {
        V4 v{};
        if (b < 0) return false;
        if (!guardedVec(base + worldPosRva, obj, b, v)) { fault = true; return false; }
        if (!std::isfinite(v.x + v.y + v.z)) return false;
        o[0] = v.x, o[1] = v.y, o[2] = v.z;
        return true;
    }
    bool worldRot(int b, float *q) {
        V4 v{};
        if (b < 0) return false;
        if (!guardedVec(base + worldRotRva, obj, b, v)) { fault = true; return false; }
        if (!std::isfinite(v.x + v.y + v.z + v.w)) return false;
        q[0] = v.x, q[1] = v.y, q[2] = v.z, q[3] = v.w;
        return true;
    }
};

/// The pose callback (a game thread, for every skeleton the game poses): SixM's offsets for that skeleton, if any.
inline void poseSkeleton(uintptr_t skel) {
    State &st = state();
    Set *S = st.table.find(skel);
    if (!S) return;
    float *buf = *reinterpret_cast<float **>(skel);
    const int n = *reinterpret_cast<int32_t *>(skel + 0x1D8);
    if (pose(*S, buf, n)) reinterpret_cast<void (*)(uintptr_t)>(st.base + skelUpdateRva)(skel);
}
inline void poseCallback(uintptr_t skel) {
    if (const auto before = state().before.load(std::memory_order_acquire)) before(skel);
    __try {
        poseSkeleton(skel);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        state().table.clearAll();
        state().fault.store(1);
    }
}

/// The hook in place with SixM's callback attached (script fiber; tried again a few times when a game thread was inside
/// the routine). "" when it is, else why not (st.on -1 once it gave up). `log` gets one line per change.
template <class Log> bool ensureHook(uintptr_t imageBase, uint64_t now, Log &&log) {
    State &st = state();
    if (st.on > 0) return true;
    if (st.on < 0 || now < st.retryAt) return false;
    st.base = imageBase;
    auto off = [&](const char *why) {
        st.on = -1;
        std::snprintf(st.why, sizeof st.why, "%s", why);
        char line[200];
        std::snprintf(line, sizeof line, "SixM face: off: %s (face shape is not drawn)", why);
        log(line);
        return false;
    };
    struct Mem { bool read(uint64_t a, void *o, size_t n) const { return peek(uintptr_t(a), o, n); } } mem;
    const uintptr_t target = imageBase + skelPoseRva;
    // A stub this module put in place before (a reload in the same game): found by its address in the environment.
    if (!st.hook) {
        char v[40] = {};
        if (GetEnvironmentVariableA(hookEnv, v, sizeof v)) {
            const auto a = uintptr_t(_strtoui64(v, nullptr, 16));
            Hook probe{};
            if (a >= 0x10000 && readable(a, sizeof(Hook)) && peek(a, &probe, sizeof probe) && probe.magic == hookMagic && probe.target == target)
                st.hook = reinterpret_cast<Hook *>(a);
        }
    }
    if (st.hook && st.hook->installed) {
        uint8_t want[24], now2[24] = {};
        jumpBytes(st.hook, want, poseRoutine.n);
        if (!peek(target, now2, poseRoutine.n) || std::memcmp(now2, want, poseRoutine.n) != 0)
            return off("the game's pose routine was changed by something else");
    } else {
        for (const Sig &s : sigs) {
            uint8_t b[24]{};
            if (!mem.read(imageBase + s.rva, b, s.n) || std::memcmp(b, s.b, s.n) != 0)
                return off("the game's skeleton routines aren't where build 1.0.2.1 has them");
        }
        uint8_t first[24]{};
        if (!peek(target, first, poseRoutine.n) || std::memcmp(first, poseRoutine.b, poseRoutine.n) != 0)
            return off("the game's pose routine was changed (another mod may hook it)");
        if (!st.hook) {
            auto *h = static_cast<Hook *>(VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
            if (!h) return off("no memory for the hook");
            buildHook(h, target, first, poseRoutine.n);
            FlushInstructionCache(GetCurrentProcess(), h, 0x1000);
            if (!RtlAddFunctionTable(&h->rf, 1, reinterpret_cast<DWORD64>(h))) log("SixM face: hook stub: unwind data not registered (continuing)");
            char v[40];
            std::snprintf(v, sizeof v, "%llx", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(h)));
            SetEnvironmentVariableA(hookEnv, v);
            st.hook = h;
        }
        uint8_t jmp[24];
        jumpBytes(st.hook, jmp, poseRoutine.n);
        int r = -2;
        for (int t = 0; t < 20 && r == -2; ++t) r = patchCode(target, jmp, poseRoutine.n, poseRoutine.n);
        if (r == -2 && ++st.tries < 4) {
            st.retryAt = now + 5000;
            log("SixM face: a game thread was inside the pose routine: trying again in 5 s");
            return false;
        }
        if (r < 0) return off(r == -1 ? "could not list the game's threads" : r == -2 ? "a game thread stayed inside the pose routine"
                                                                               : "the game's code can't be changed");
        st.hook->installed = 1;
        char line[200];
        std::snprintf(line, sizeof line, "SixM face: pose hook in place (%d threads held for the write; face shape by the method of KLVS and Z-ROX)", r);
        log(line);
    }
    InterlockedExchangePointer(&st.hook->cb, reinterpret_cast<void *>(&poseCallback));
    st.on = 1;
    return true;
}
/// The callback goes (the stub stays: it is never freed), once no game thread is inside it. Every skeleton is let go.
inline void detach(bool wait) {
    State &st = state();
    st.table.clearAll();
    st.before.store(nullptr);
    if (!st.hook) return;
    InterlockedExchangePointer(&st.hook->cb, nullptr);
    if (wait)
        for (int i = 0; i < 2000 && st.hook->busy > 0; ++i) Sleep(1);
    if (st.on > 0) st.on = 0;
}
}  // namespace sixm::larp::face_shape
#endif
