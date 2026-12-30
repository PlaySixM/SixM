#pragma once
// SixM Heroes, pose engine, the game's side (game build 1.0.2.1 only, Windows). hero_skeleton.hpp has the maths.
//
// The game works a person out in three steps, on its own threads:
//   1. the motion job (0x0435EC20) blends every animation into one frame of numbers;
//   2. the cloth job (0x048B0590) works hair, clothes and the muscle bones out from a frame;
//   3. the pose routine (0x04DA5740) puts the frame on the skeleton.
// A pose put only on the skeleton leaves hair and clothes on a body that isn't there: they tear. So it goes into the frame right
// after 1, again before 2 (that one may have a frame of its own) and on the finished skeleton after 3, where it can not be missed.
// 3 is the hook SixM has had since 0.2.40 (face_shape.hpp); 1 and 2 are hooked here the same way: first bytes checked, a stub in
// a page that is never freed, the write done while the other threads are held.
//
// What keeps it safe:
//   - PE stamp and size, the first bytes of every routine and of the ped look-up are checked before anything is called or written;
//   - a skeleton is only used after its whole bind pose was read and looks like a person's (build());
//   - a job is only touched when the skeleton it leads to is one of ours AND the frame's bone map carries the stamp the game
//     itself makes for that skeleton and frame; every index is checked against the frame's size;
//   - all of it is under SEH; one fault switches the engine off for the session, and the host says so once;
//   - the callbacks do not allocate, do not use thread_local or function-local statics (LarpCity redirects the game's thread
//     storage), and do nothing at all while no hero is near.
// Credits: where the jobs keep their frame, the bone map and its stamp, and the two flags of the cloth solver come from VI Emotes
// and Riptide (MIT, THIRD_PARTY_NOTICES.md); each was checked again in the game's code by SixM (docs/TECHNICAL_UNKNOWNS.md).
#ifdef _WIN32
#include "face_shape.hpp"
#include "hero_skeleton.hpp"

namespace sixm::larp::hero_pose {
inline constexpr std::uint32_t peStamp = 1794606036u, imageSize = 0x0B06D000u;
inline constexpr std::uint64_t pedResolveRva = 0x0526E340, skeletonTypeRva = 0x0AB7F600;
using face_shape::Sig;
/// The jobs' first whole instructions (one argument each, returning a bool; nothing in them depends on where they stand).
inline constexpr Sig motionJob = {0x0435EC20, 19, {0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x78,
                                                   0xC5, 0xF8, 0x29, 0x74, 0x24, 0x60}};
inline constexpr Sig clothJob = {0x048B0590, 17, {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53,
                                                  0xB8, 0x38, 0x84, 0x00, 0x00}};
inline constexpr Sig pedResolve = {pedResolveRva, 6, {0x56, 0x48, 0x83, 0xEC, 0x20, 0xE8}};
inline constexpr char motionEnv[] = "SIXM_HERO_MOTION_HOOK", clothEnv[] = "SIXM_HERO_CLOTH_HOOK";
inline constexpr std::uint64_t jobMagic = 0x31424F4A4D584953ull;  // "SIXMJOB1"

struct JobHook {
    std::uint64_t magic, target;
    void *volatile before, *volatile after;  ///< void (*)(uintptr_t job), or null
    volatile LONG busy;                      ///< threads inside a callback
    std::uint32_t installed;
    std::uint8_t saved[24];
    std::uint64_t tramp;
    RUNTIME_FUNCTION rf;
    std::uint8_t unwind[12];
    std::uint8_t stub[0x90];
    std::uint8_t trampCode[0x40];
};
/// push rbx; push rsi; sub rsp,28h; mov rbx,rcx; [before](rbx); routine(rbx); mov rsi,rax; [after](rbx); return rsi.
inline void buildJobHook(JobHook *h, std::uintptr_t target, const std::uint8_t *first, std::size_t patch) {
    using face_shape::emit;
    using face_shape::rel32;
    std::memset(h, 0, sizeof *h);
    h->magic = jobMagic, h->target = target;
    std::memcpy(h->saved, first, patch);
    std::uint8_t *t = h->trampCode;
    std::memcpy(t, first, patch);
    t += patch;
    emit(t, {0xFF, 0x25, 0, 0, 0, 0});
    const std::uint64_t back = target + patch;
    std::memcpy(t, &back, 8);
    h->tramp = reinterpret_cast<std::uint64_t>(h->trampCode);
    std::uint8_t *p = h->stub;
    const auto callback = [&](void *volatile *cb) {
        emit(p, {0xF0, 0xFF, 0x05}), rel32(p, &h->busy);
        emit(p, {0x48, 0x8B, 0x05}), rel32(p, cb);
        emit(p, {0x48, 0x85, 0xC0, 0x74, 0x05, 0x48, 0x89, 0xD9, 0xFF, 0xD0});
        emit(p, {0xF0, 0xFF, 0x0D}), rel32(p, &h->busy);
    };
    emit(p, {0x53, 0x56, 0x48, 0x83, 0xEC, 0x28, 0x48, 0x89, 0xCB});
    callback(&h->before);
    emit(p, {0x48, 0x89, 0xD9, 0xFF, 0x15}), rel32(p, &h->tramp);
    emit(p, {0x48, 0x89, 0xC6});
    callback(&h->after);
    emit(p, {0x48, 0x89, 0xF0, 0x48, 0x83, 0xC4, 0x28, 0x5E, 0x5B, 0xC3});
    const std::uint8_t uw[12] = {0x01, 0x06, 0x03, 0x00, 0x06, 0x42, 0x02, 0x60, 0x01, 0x30, 0x00, 0x00};
    std::memcpy(h->unwind, uw, sizeof uw);
    const auto base = reinterpret_cast<std::uintptr_t>(h);
    h->rf.BeginAddress = DWORD(reinterpret_cast<std::uintptr_t>(h->stub) - base);
    h->rf.EndAddress = DWORD(reinterpret_cast<std::uintptr_t>(p) - base);
    h->rf.UnwindData = DWORD(reinterpret_cast<std::uintptr_t>(h->unwind) - base);
}
inline void jobJump(const JobHook *h, std::uint8_t *out, std::size_t n) {
    std::memset(out, 0x90, n);
    out[0] = 0xFF, out[1] = 0x25, out[2] = out[3] = out[4] = out[5] = 0;
    const std::uint64_t to = reinterpret_cast<std::uint64_t>(h->stub);
    std::memcpy(out + 6, &to, 8);
}

struct Engine {
    std::uintptr_t base{};
    int on{};                    ///< 0 not tried, 1 in place, -1 off for the session (why)
    bool frames{};               ///< the two jobs are hooked: hair and clothes follow
    std::uint64_t retryAt{};
    int tries{};
    JobHook *motion{}, *cloth{};
    std::atomic<int> lent{0};    ///< cloth solvers with our numbers in them, until their job is done
    std::atomic<int> last{64};   ///< cloth jobs after a fault that may still give numbers back: a gate can be stuck by then
    std::atomic<int> fault{0};   ///< 1 on the skeleton, 2 in the motion job, 3 in the cloth job
    char why[128]{};
    Bodies bodies{};
};
// Constant-initialised, as the face's state: the callbacks run on the game's threads.
#if defined(__cpp_constinit)
inline constinit Engine g_heroPose{};
#else
inline Engine g_heroPose{};
#endif
inline Engine &engine() { return g_heroPose; }

// ---- on the game's threads ---------------------------------------------------------------------------------------------
template <class T> T load(std::uintptr_t a) { return *reinterpret_cast<const T *>(a); }

inline void poseBody(std::uintptr_t skel) {
    Engine &e = engine();
    if (e.fault.load(std::memory_order_relaxed)) return;
    const std::uint64_t now = GetTickCount64();
    Body *b = e.bodies.find(skel, now);
    if (!b || !b->gate.enter()) return;
    bool wrote = false;
    // The place in memory may be another person's by now: only the skeleton that was checked.
    if (b->rig.skel == skel && load<std::uint32_t>(skel + 0x1D4) == b->rig.count && load<std::uint64_t>(skel + 0x1B8) == b->rig.layout) {
        const auto buf = load<std::uintptr_t>(skel);
        const auto slots = load<std::int32_t>(skel + 0x1D8);
        if (buf > 0x10000 && slots > 0 && slots <= 2048)
            wrote = onSkeleton(b->rig, b->frame, reinterpret_cast<float *>(buf), reinterpret_cast<const std::int16_t *>(buf + std::size_t(2 * slots + 1) * 48),
                               slots, now - b->framedAt < Bodies::framed);
    }
    b->gate.leave();
    b->posed.fetch_add(1, std::memory_order_relaxed);
    if (wrote) reinterpret_cast<void (*)(std::uintptr_t)>(e.base + face_shape::skelUpdateRva)(skel);
}

struct Job {
    Body *body{};
    float *cells{};
    const std::uint8_t *records{};
    std::uint64_t stamp{};
    std::int32_t bones{};
    std::uint32_t bytes{};
    std::uint8_t *solver{};
};
/// The stamp the game gives a bone map: made from the frame's layout and the skeleton's.
inline std::uint64_t mapStamp(std::uint64_t frame, std::uint64_t skeleton) {
    constexpr std::uint64_t k = 0x9DDFEA08EB382D69ull;
    std::uint64_t h = ((frame + 0x651E95C4D06FBFB1ull) ^ skeleton) * k;
    h = ((h >> 47) ^ skeleton ^ h) * k;
    return ((h >> 47) ^ h) * k;
}
/// Whose job it is, and its frame. False for everybody else's.
inline bool openJob(std::uintptr_t job, bool cloth, std::uint64_t now, Job &j) {
    Engine &e = engine();
    const auto ok = [](std::uintptr_t p) { return p >= 0x10000 && p < 0x00007FFFFFFFFFFFull && (p & 7) == 0; };
    if (!ok(job)) return false;
    const auto cells = load<std::uintptr_t>(job + 0x28), owner = load<std::uintptr_t>(job + (cloth ? 0x38 : 0x30));
    if (!ok(cells) || !ok(owner)) return false;
    const auto parts = load<std::uintptr_t>(owner + 0x98);
    if (!ok(parts)) return false;
    const auto slot = load<std::uint8_t>(parts + 0xC0 + load<std::uint8_t>(e.base + skeletonTypeRva));
    if (slot == 0xFF) return false;
    const auto comp = load<std::uintptr_t>(parts + 0x10 + std::size_t(slot) * 8);
    if (!ok(comp)) return false;
    const auto skel = load<std::uintptr_t>(comp + 0x60);
    j.body = e.bodies.find(skel, now);
    if (!j.body) return false;
    const std::uintptr_t desc = cloth ? load<std::uintptr_t>(job + 0x30) : owner + 8, map = load<std::uintptr_t>(owner + 0x88);
    if (!ok(desc) || !ok(map)) return false;
    j.bytes = cloth ? load<std::uint32_t>(desc + 0x34) : load<std::uint16_t>(desc + 0x34);
    if (j.bytes < 16 || j.bytes > 0x100000) return false;
    j.stamp = load<std::uint64_t>(map);
    if (j.stamp != mapStamp(load<std::uint64_t>(desc + 0x28), load<std::uint64_t>(skel + 0x1B8))) {
        j.body->stale.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    j.bones = std::int32_t(load<std::uint32_t>(map + 0x18) / 12);
    if (j.bones <= 0 || j.bones > 4096) return false;
    j.cells = reinterpret_cast<float *>(cells), j.records = reinterpret_cast<const std::uint8_t *>(map + 0x20);
    if (cloth)
        if (const auto s = load<std::uintptr_t>(job + 0x40); ok(s) && ok(load<std::uintptr_t>(s + 0x60))) j.solver = reinterpret_cast<std::uint8_t *>(s);
    return true;
}
/// The solver works from how far the body came since its last frame. At flying speed the steps are too long and too uneven for
/// the springs; told a speed instead (its own flag for a body that was moved), it goes by that and clears the flag.
inline constexpr std::size_t solverSpeed = 0x178, solverMoved = 0x205, solverRest = 0x207;
inline void prepareCloth(Body &b, std::uint8_t *solver) {
    if (b.wind.on)
        for (auto &s : b.blown)
            if (!s.solver || s.solver == solver) {
                if (!s.solver) std::memcpy(s.was, solver + solverSpeed, sizeof s.was), engine().lent.fetch_add(1);
                s.solver = solver;
                std::memset(solver + solverSpeed, 0, sizeof s.was);
                std::memcpy(solver + solverSpeed, b.wind.v, sizeof b.wind.v);
                solver[solverMoved] |= 2;
                break;
            }
    if (b.settle > 0) {  // a new pose: the springs start where the body is now, not with a swing into it
        --b.settle;
        if (!(solver[solverRest] & 0x10))
            for (auto *&s : b.rested)
                if (!s) { s = solver, solver[solverRest] |= 0x10, engine().lent.fetch_add(1); break; }
    }
}
inline void finishCloth(Body &b, std::uint8_t *solver) {
    for (auto *&s : b.rested) if (s && s == solver) solver[solverRest] &= std::uint8_t(~0x10), s = nullptr, engine().lent.fetch_sub(1);
    for (auto &s : b.blown)
        if (s.solver && s.solver == solver) std::memcpy(solver + solverSpeed, s.was, sizeof s.was), s.solver = nullptr, engine().lent.fetch_sub(1);
}
/// Also for a body that was let go while its cloth was being worked out.
inline void giveBack(std::uintptr_t job) {
    Engine &e = engine();
    if (e.lent.load(std::memory_order_relaxed) <= 0) return;
    auto *solver = reinterpret_cast<std::uint8_t *>(load<std::uintptr_t>(job + 0x40));
    if (!solver) return;
    for (Body &b : e.bodies)
        if (b.gate.enter()) finishCloth(b, solver), b.gate.leave();
}
enum class Stage { motionDone, clothNext, clothDone };
inline void onJob(std::uintptr_t job, Stage stage) {
    Engine &e = engine();
    const std::uint64_t now = GetTickCount64();
    const bool faulted = e.fault.load(std::memory_order_relaxed) != 0;
    if (stage == Stage::clothDone && (!faulted || (e.lent.load() > 0 && e.last.fetch_sub(1) > 0))) giveBack(job);
    if (faulted) return;
    if (!e.bodies.any(now)) return;
    const bool cloth = stage != Stage::motionDone;
    Job j;
    if (!openJob(job, cloth, now, j)) return;
    Body &b = *j.body;
    if (!b.gate.enter()) return;
    Tracks &t = cloth ? b.cloth : b.motion;
    if (stage == Stage::clothDone) {
        if (t.is(j.stamp, j.records, j.bones, j.bytes)) holdHelpers(b.rig, b.frame, t, j.cells);
    } else {
        if (!t.is(j.stamp, j.records, j.bones, j.bytes)) readTracks(b.rig, j.records, j.bones, j.bytes, j.stamp, t, b.users);
        if (cloth && j.solver) prepareCloth(b, j.solver);
        if (onFrame(b.rig, b.frame, t, j.cells, b.marks)) b.framedAt = now;
        (cloth ? b.dressed : b.built).fetch_add(1, std::memory_order_relaxed);
    }
    b.gate.leave();
}
inline void broken(int where) noexcept {
    int none = 0;
    engine().fault.compare_exchange_strong(none, where);  // a gate held here stays shut: nobody asks for it any more
}
inline void poseStage(std::uintptr_t skel) {
    __try { poseBody(skel); } __except (EXCEPTION_EXECUTE_HANDLER) { broken(1); }
}
inline void motionStage(std::uintptr_t job) {
    __try { onJob(job, Stage::motionDone); } __except (EXCEPTION_EXECUTE_HANDLER) { broken(2); }
}
inline void clothStage(std::uintptr_t job) {
    __try { onJob(job, Stage::clothNext); } __except (EXCEPTION_EXECUTE_HANDLER) { broken(3); }
}
inline void clothDoneStage(std::uintptr_t job) {
    __try { onJob(job, Stage::clothDone); } __except (EXCEPTION_EXECUTE_HANDLER) { broken(3); }
}

// ---- on the script fiber -------------------------------------------------------------------------------------------------
/// The body's skeleton object, or 0.
inline std::uintptr_t resolvePed(std::uintptr_t base, std::uint64_t a, std::uint64_t b) noexcept {
    alignas(16) std::uint64_t ref[2] = {a, b};
    __try { return reinterpret_cast<std::uintptr_t (*)(const void *)>(base + pedResolveRva)(ref); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
/// What build() reads, every value by a guarded copy.
struct GameSkeleton : face_shape::Skeleton {
    std::uintptr_t defs{};
    std::uint16_t own{};
    std::uint64_t layout{};
    bool openFor(std::uintptr_t imageBase, std::uintptr_t ped) {
        std::uintptr_t group = 0;
        return open(imageBase, ped) && rd(obj + 0x18, group) && rd(group + 0x6C, own) && rd(group + 0x28, defs) && rd(obj + 0x1B8, layout) && defs > 0x10000 &&
               own && own <= n0;
    }
    int prefix() const { return own; }
    int parent(int b) const { return b < own ? face_shape::Skeleton::parent(b) : -1; }
    int find(const char *name) { return bone(name); }
    bool bind(int b, Quat &q, V3 &at) const {
        float v[7];
        if (b < 0 || b >= own || !face_shape::peek(defs + 0x50 * std::uintptr_t(b), v, sizeof v)) return false;
        q = {v[0], v[1], v[2], v[3]}, at = {v[4], v[5], v[6]};
        return true;
    }
    bool now(int b, Quat &q) const {
        const int s = slot(b);
        return s >= 0 && rd(buf + std::size_t(s) * 48, q);
    }
};

/// One job's hook in place. Null, or why not; `again`: a game thread was inside, worth another try.
inline const char *hookJob(std::uintptr_t base, const Sig &sig, const char *env, JobHook *&hook, void *before, void *after, bool &again) {
    using face_shape::peek;
    const std::uintptr_t target = base + sig.rva;
    if (!hook) {  // one this module put there before a reload
        char v[40] = {};
        if (GetEnvironmentVariableA(env, v, sizeof v)) {
            const auto a = std::uintptr_t(_strtoui64(v, nullptr, 16));
            std::uint64_t probe[2] = {};
            if (a >= 0x10000 && face_shape::readable(a, sizeof(JobHook)) && peek(a, probe, sizeof probe) && probe[0] == jobMagic && probe[1] == target)
                hook = reinterpret_cast<JobHook *>(a);
        }
    }
    std::uint8_t first[24] = {}, jump[24];
    if (!peek(target, first, sig.n)) return "the game's code can't be read";
    if (hook && hook->installed) {
        jobJump(hook, jump, sig.n);
        if (std::memcmp(first, jump, sig.n) != 0) return "the game's code was changed by something else";
    } else {
        if (std::memcmp(first, sig.b, sig.n) != 0) return "the game's code is not that of build 1.0.2.1";
        if (!hook) {
            auto *h = static_cast<JobHook *>(VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
            if (!h) return "no memory for the hook";
            buildJobHook(h, target, first, sig.n);
            FlushInstructionCache(GetCurrentProcess(), h, 0x1000);
            (void)RtlAddFunctionTable(&h->rf, 1, reinterpret_cast<DWORD64>(h));
            char v[40];
            std::snprintf(v, sizeof v, "%llx", static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(h)));
            SetEnvironmentVariableA(env, v);
            hook = h;
        }
        jobJump(hook, jump, sig.n);
        int r = -2;
        for (int i = 0; i < 20 && r == -2; ++i) r = face_shape::patchCode(target, jump, sig.n, sig.n);
        again = r == -2;
        if (r < 0) return r == -1 ? "the game's threads can't be listed" : r == -2 ? "a game thread was inside" : "the game's code can't be changed";
        hook->installed = 1;
    }
    InterlockedExchangePointer(&hook->before, before);
    InterlockedExchangePointer(&hook->after, after);
    return nullptr;
}

/// The engine in place (script fiber). False: off (why) or not yet. One line in the log for each change.
template <class Log> bool ensure(std::uintptr_t imageBase, std::uint64_t now, Log &&log) {
    Engine &e = engine();
    if (e.on > 0) return !e.fault.load();
    if (e.on < 0 || now < e.retryAt) return false;
    e.base = imageBase;
    char line[256];
    const auto off = [&](const char *what, const char *why) {
        e.on = -1;
        std::snprintf(e.why, sizeof e.why, "%s%s", what, why);
        std::snprintf(line, sizeof line, "SixM hero: bone poses off: %s; the game's own clips are used", e.why);
        log(line);
        return false;
    };
    std::uint32_t pe = 0, stamp = 0, size = 0;
    std::uint8_t first[24] = {};
    using face_shape::peek;
    if (!peek(imageBase + 0x3C, &pe, 4) || pe > 0x1000 || !peek(imageBase + pe + 8, &stamp, 4) || !peek(imageBase + pe + 0x50, &size, 4) || stamp != peStamp ||
        size < imageSize)
        return off("", "not game build 1.0.2.1");
    if (!peek(imageBase + pedResolveRva, first, pedResolve.n) || std::memcmp(first, pedResolve.b, pedResolve.n) != 0)
        return off("", "the ped look-up is not where build 1.0.2.1 has it");
    if (!face_shape::ensureHook(imageBase, now, log)) {
        if (face_shape::state().on < 0) return off("pose routine: ", face_shape::state().why);
        e.retryAt = now + 1000;
        return false;
    }
    bool again = false;
    const char *no = hookJob(imageBase, motionJob, motionEnv, e.motion, nullptr, reinterpret_cast<void *>(&motionStage), again);
    if (!no) no = hookJob(imageBase, clothJob, clothEnv, e.cloth, reinterpret_cast<void *>(&clothStage), reinterpret_cast<void *>(&clothDoneStage), again);
    if (no && again && ++e.tries < 4) {
        e.retryAt = now + 2000;
        return false;
    }
    e.frames = !no;
    face_shape::state().before.store(&poseStage, std::memory_order_release);
    e.on = 1;
    if (no) std::snprintf(e.why, sizeof e.why, "%s", no);
    std::snprintf(line, sizeof line, "SixM hero: bone poses ready: skeleton stage in place, hair and clothes %s%s", no ? "NOT followed: " : "follow (motion and cloth stages in place)",
                  no ? no : "");
    log(line);
    return true;
}
/// Lets every body go and takes the callbacks out (the stubs stay). Before the module goes.
inline void detach(bool wait) {
    Engine &e = engine();
    e.bodies.releaseAll();
    face_shape::state().before.store(nullptr);
    for (JobHook *h : {e.motion, e.cloth}) {
        if (!h) continue;
        InterlockedExchangePointer(&h->before, nullptr);
        if (wait) for (int i = 0; i < 100 && e.lent.load() > 0; ++i) Sleep(1);
        InterlockedExchangePointer(&h->after, nullptr);
        if (wait) for (int i = 0; i < 2000 && h->busy > 0; ++i) Sleep(1);
    }
    if (e.on > 0) e.on = 0;
}
}  // namespace sixm::larp::hero_pose
#endif
