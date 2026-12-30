#pragma once
// SixM Online body shape: Body Fat and Muscle on top of a person's own body, for the player, every other player's
// replica and the creator's preview person. The values come from the server only (online.creator: online.look for the
// player, online.bodies for everyone else, shared/presentation.hpp); this module turns them into the game's own body
// controls.
//
// Credits. The body-control store chain, the setter and its use come from the research of KLVS and Z-ROX (their notice
// asks every work built on that method to credit "KLVS and Z-ROX"), as the Modmee Character Editor by Modmee uses it;
// the control ids are the game's own rig inputs, named by SixNG by holdmysocks. SixM's code here is its own, written
// from Kerosene's Body Shape (src/bodyshape.cpp, MIT, third_party/kerosene/LICENSE), which SixM's F8 menu is built from.
// No GPL code is copied.
//
// How (game build 1.0.2.1 only, no hook, no code patch):
//   A ped's body is shaped by named float controls (fat and muscle per body part) in a parameter store that belongs to
//   the ped: CPed (the script handle resolved by 0x0526E340) -> its ECS id (+0x9C) -> entity (0x04D9FA40) -> component
//   slots picked by three type indices (globals 0x0ABC3B18, 0x099A9FE8, 0x0A95DF30) -> store. The store's controls:
//   +0x20 a list of 12-byte entries {id, type, .., slot u16 at +0xA}, +0x50 their count, +0x68 the values by slot; body
//   controls have type 0x2DEEFADD. The game's setter 0x04F95310 (store, id, value) writes one.
//   Fat has a "more" and a "less" input per part: fat s (-1..1) gives more = base + max(s, 0), less = base + max(-s, 0).
//   Muscle has one: base + m (m -0.4..1). Body Fat moves all 12 fat pairs, Muscle all 14 muscle inputs.
//   The base is the person's own value, read once per model a moment after a ped of it first appears (the look's
//   values arrive late) and kept for the model (model 0, one that could not be read, is never shared: each such ped
//   keeps the base read from it). The game puts its own values back on look and outfit changes, so the
//   keeper reads the controls again every 500 ms and writes only those that differ; a control the game sets back more
//   than 3 times in 10 s (one its animation drives) is left to the game until the ped, the model or the values change.
// What keeps it safe:
//   - the image's PE stamp and size, and the first bytes of the resolver, the entity look-up and the setter, are checked
//     before the first call; on a mismatch nothing is ever called and one line is logged;
//   - every read of game memory and every call into the game is under SEH; one fault switches the module off for the
//     session and says so;
//   - nothing is written to a ped whose fat, muscle and parts are all 0, except putting its own values back once.
// Body types and per-part sliders (0.2.40) use the same controls and rules: a part's value adds to Body Fat or Muscle
// for its controls (wanted()), and the game's own breast, belly, hip and butt shape controls are written the same way.
// 0.2.41: a player with a very high Body Fat could not run or sprint. Static reading of the exe: none of the 43 ids
// SixM writes is a constant anywhere in the game's code (they are only rig and anim-graph data inputs; the store is the
// ped's anim float-parameter store, type 0x2DEEFADD, where locomotion parameters live too). The game's code reads a
// body's weight in one form only: the MetaPed expression gcweightchest (key 0x833288FB'4C36E931, the look's own value,
// in a separate store SixM never writes), at RVA 0x007DF830 (used by a data-driven "ped weight <op> value" condition,
// 0x0314F830) and inlined at 0x04C96780 (a physics push scaled by 1 + weight). So the cause is not pinned statically;
// the run guard (RunGuard, Hold) watches the player's gait and holds parts of the player's own ped at the person's own
// values only while that brings the run back, and logs which level did.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>
#include <vector>
#include "../../shared/body_look.hpp"

namespace sixm::larp::body_shape {
inline constexpr uint32_t gameBuild = 1794606036u;   // Xbox Series 1.0.2.1 (PE timestamp)
inline constexpr uint32_t imageSize = 0x0B06D000u;
inline constexpr uint64_t resolveRva = 0x0526E340;   // CPed* (const 16-byte script reference*)
inline constexpr uint64_t entityRva = 0x04D9FA40;    // entity (u32 ECS id)
inline constexpr uint64_t setterRva = 0x04F95310;    // void (store, u32 id, float value)
inline constexpr uint64_t type3Rva = 0x0ABC3B18, type1Rva = 0x099A9FE8, type2Rva = 0x0A95DF30;  // one byte each
inline constexpr uint32_t bodyControlType = 0x2DEEFADD;
inline constexpr uint32_t ecsOffset = 0x9C;
inline constexpr unsigned char resolvePrologue[6] = {0x56, 0x48, 0x83, 0xEC, 0x20, 0xE8};
inline constexpr unsigned char entityPrologue[16] = {0x48, 0x83, 0xEC, 0x28, 0xE8, 0x17, 0x00, 0x00,
                                                     0x00, 0x48, 0x85, 0xC0, 0x74, 0x09, 0x48, 0x8B};
inline constexpr unsigned char setterPrologue[16] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54,
                                                     0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x58};

// The rig inputs (Modmee creator.inc / SixNG CONTROLS, as Kerosene lists them).
struct FatPair { uint32_t more, less; };
inline constexpr FatPair fatControls[12] = {
    {0x722B3991u, 0xE79422CFu},  // back
    {0xEFC858C0u, 0x74A5940Eu},  // belly
    {0xB65F7951u, 0x1D70BFC2u},  // butt
    {0x4C92B04Au, 0xB3925C52u},  // calves
    {0xFBC18785u, 0x47164EB7u},  // chest
    {0x7E5F130Bu, 0x49C5AC98u},  // forearms
    {0x0978BF99u, 0x596B89F1u},  // hips
    {0xB0C81E7Fu, 0x9FFEC641u},  // love handles
    {0x334633C1u, 0xEFC4DBFFu},  // neck
    {0x6D8264CAu, 0xFB039566u},  // shoulders
    {0x525A6395u, 0x7636CA63u},  // thighs
    {0xC8A41369u, 0x5A7029E5u},  // upper arms
};
inline constexpr uint32_t muscleControls[14] = {
    0x083E8443u, 0x860A629Au, 0x2267FEEBu, 0x798AA11Fu, 0xF8CA1901u, 0x33C4E1EAu, 0xFC1AAED3u,
    0x3F088CD7u, 0x97D111CFu, 0xAB82DA7Bu, 0x9E37DC2Eu, 0x37657A6Bu, 0xC0FD5915u, 0xA981E727u};
inline constexpr float controlMin = -0.5f, controlMax = 1.5f;  // a value is kept inside this (Kerosene's bounds)
inline constexpr int fatMin = -100, fatMax = 100, muscleMin = -40, muscleMax = 100;

// Body types and per-part sliders (0.2.40, shared/body_look.hpp). Every control of the body belongs to one part: a fat
// pair to its part's *_fat value (added to Body Fat), a muscle input to its *_muscle value (added to Muscle), and the
// game's own shape controls (Kerosene's Breast Size, Belly Roundness, Hip Width, Butt Size) to theirs. A part's value
// moves every control of it by the same share; one value is -100..100 of a control's unit (1.0).
enum class Kind : uint8_t { fat, muscle, shape };
struct PartControl { uint32_t more, less; Kind kind; look::Part part; };
inline constexpr PartControl partControls[] = {
    {0xFBC18785u, 0x47164EB7u, Kind::fat, look::chestFat},       // chest
    {0xEFC858C0u, 0x74A5940Eu, Kind::fat, look::bellyFat},       // belly
    {0xB0C81E7Fu, 0x9FFEC641u, Kind::fat, look::bellyFat},       // love handles
    {0x0978BF99u, 0x596B89F1u, Kind::fat, look::hipsFat},        // hips
    {0xB65F7951u, 0x1D70BFC2u, Kind::fat, look::hipsFat},        // butt
    {0x525A6395u, 0x7636CA63u, Kind::fat, look::legsFat},        // thighs
    {0x4C92B04Au, 0xB3925C52u, Kind::fat, look::legsFat},        // calves
    {0x6D8264CAu, 0xFB039566u, Kind::fat, look::armsFat},        // shoulders
    {0xC8A41369u, 0x5A7029E5u, Kind::fat, look::armsFat},        // upper arms
    {0x7E5F130Bu, 0x49C5AC98u, Kind::fat, look::armsFat},        // forearms
    {0x722B3991u, 0xE79422CFu, Kind::fat, look::backFat},        // back
    {0x334633C1u, 0xEFC4DBFFu, Kind::fat, look::neckFat},        // neck
    {0xF8CA1901u, 0, Kind::muscle, look::chestMuscle},
    {0x860A629Au, 0, Kind::muscle, look::bellyMuscle},
    {0x3F088CD7u, 0, Kind::muscle, look::bellyMuscle},           // love handles
    {0xFC1AAED3u, 0, Kind::muscle, look::hipsMuscle},
    {0x2267FEEBu, 0, Kind::muscle, look::hipsMuscle},            // butt
    {0x9E37DC2Eu, 0, Kind::muscle, look::legsMuscle},            // thighs
    {0x798AA11Fu, 0, Kind::muscle, look::legsMuscle},            // calves
    {0xAB82DA7Bu, 0, Kind::muscle, look::armsMuscle},            // shoulders
    {0x37657A6Bu, 0, Kind::muscle, look::armsMuscle},            // upper arms
    {0x33C4E1EAu, 0, Kind::muscle, look::armsMuscle},            // forearms
    {0xC0FD5915u, 0, Kind::muscle, look::armsMuscle},            // biceps
    {0xA981E727u, 0, Kind::muscle, look::armsMuscle},            // triceps
    {0x083E8443u, 0, Kind::muscle, look::backMuscle},
    {0x97D111CFu, 0, Kind::muscle, look::neckMuscle},
    {0x377B0101u, 0x48F90678u, Kind::shape, look::breasts},      // a woman's body only (a man's has no such control)
    {0xA1AEDE2Au, 0, Kind::shape, look::bellyRound},
    {0x6C83D62Bu, 0, Kind::shape, look::hipWidth},
    {0x5A502AE2u, 0, Kind::shape, look::buttSize},
};
inline constexpr int inputCount = 43;  // every input of partControls (12 fat pairs, 14 muscle, 1 shape pair, 3 shape)

inline bool ours(uint32_t id) noexcept {
    for (const auto &p : partControls)
        if (p.more == id || (p.less && p.less == id)) return true;
    return false;
}

struct Control {
    uint32_t id{};
    float value{};
    bool has{};  ///< the value could be read
};
using Values = std::map<uint32_t, float>;  // control id -> value

/// Which parts of the player's own ped stay at the person's own values so the player can run (0.2.41, RunGuard below).
/// Each level holds the parts of the one before it too. Only the player's own ped is ever held: every other client
/// shapes this player's replica in full, so the body other players see does not change.
///   torso  chest and belly fat and muscle, belly roundness (the game's own code reads a body's weight as its chest
///          weight, the MetaPed expression gcweightchest, see the top of this file)
///   lower  and hips, butt and legs fat and muscle, hip width, butt size
///   all    every control (the player sees their own body; the others still see the shape)
enum class Hold : uint8_t { none, torso, lower, all };
inline const char *holdName(Hold h) noexcept {
    switch (h) {
    case Hold::none: return "nothing";
    case Hold::torso: return "chest and belly";
    case Hold::lower: return "chest, belly, hips and legs";
    case Hold::all: return "every part";
    }
    return "?";
}
inline bool held(look::Part part, Hold h) noexcept {
    if (h == Hold::all) return true;
    const bool torso = part == look::chestFat || part == look::chestMuscle || part == look::bellyFat ||
                       part == look::bellyMuscle || part == look::bellyRound;
    const bool lower = part == look::hipsFat || part == look::hipsMuscle || part == look::legsFat || part == look::legsMuscle ||
                       part == look::hipWidth || part == look::buttSize;
    return (h >= Hold::torso && torso) || (h >= Hold::lower && lower);
}

/// The values the body controls should have for a shape, on top of `base` (the person's own values). Only controls of
/// `base` (those the ped has); a control whose setting adds up to 0 is left out (the game's own value stays), and so is
/// every control of a part `hold` keeps at the person's own value.
///   fat pair    s = (Body Fat + the part's fat) / 100: more = base + max(s, 0), less = base + max(-s, 0)
///   muscle      base + (Muscle + the part's muscle) / 100
///   shape       s = the part's value / 100: a pair as fat, a single input base + s
inline Values wanted(const Values &base, const look::Shape &shape, Hold hold = Hold::none) {
    Values out;
    const int fat = std::clamp(shape.fat, fatMin, fatMax), muscle = std::clamp(shape.muscle, muscleMin, muscleMax);
    const auto put = [&](uint32_t id, float v) { out[id] = std::clamp(v, controlMin, controlMax); };
    for (const auto &c : partControls) {
        if (hold != Hold::none && held(c.part, hold)) continue;
        const int part = std::clamp(int(shape.d.parts[c.part]), look::valueMin, look::valueMax);
        const int total = c.kind == Kind::fat ? fat + part : c.kind == Kind::muscle ? muscle + part : part;
        if (!total) continue;
        const float s = float(total) / 100.f;
        const auto more = base.find(c.more);
        if (more == base.end()) continue;
        const auto less = c.less ? base.find(c.less) : base.end();
        if (c.kind == Kind::muscle || less == base.end()) { put(c.more, more->second + s); continue; }  // one input: both ways
        put(c.more, more->second + std::max(s, 0.f));
        put(c.less, less->second + std::max(-s, 0.f));
    }
    return out;
}
inline Values wanted(const Values &base, int fat, int muscle) {
    look::Shape shape;
    shape.fat = fat;
    shape.muscle = muscle;
    return wanted(base, shape);
}

/// The store chain on any memory: `M` gives read(address, out, size), entity(ecs, &out), set(store, id, value) and
/// resolve(a, b, &out); every member returns false on a fault. Addresses are absolute; `base` is the image.
template <class M> struct Chain {
    M &m;
    uint64_t base;
    template <class T> bool rd(uint64_t a, T &v) const { return a > 0x10000 && m.read(a, &v, sizeof(T)); }
    // A component of an object by its type: six candidate slots at +0x18 + type * 6 (0x1E: none); the slot's pointer
    // is at +0xA0 + slot * 8.
    uint64_t component(uint64_t obj, size_t type) const {
        for (int k = 0; k < 6; ++k) {
            uint8_t s = 0;
            if (!rd(obj + 0x18 + type * 6 + k, s)) return 0;
            if (s != 0x1E) {
                uint64_t v = 0;
                return rd(obj + 0xA0 + uint64_t(s) * 8, v) ? v : 0;
            }
        }
        return 0;
    }
    /// The body-control store of a ped object (CPed*), or 0. `fault` is set when a game call faulted.
    uint64_t storeOf(uint64_t ped, bool &fault) const {
        uint32_t ecs = 0;
        if (!ped || !rd(ped + ecsOffset, ecs) || !ecs) return 0;
        uint64_t ent = 0;
        if (!m.entity(ecs, ent)) { fault = true; return 0; }
        uint8_t t3 = 0, t1 = 0, t2 = 0;
        if (!ent || !rd(base + type3Rva, t3) || !rd(base + type1Rva, t1) || !rd(base + type2Rva, t2)) return 0;
        const uint64_t x = component(ent, t3);
        uint64_t obj = 0, c = 0, s = 0;
        if (!x || !rd(x + 8, obj) || !obj) return 0;
        const uint64_t a = component(obj, t1);
        uint8_t i = 0xFF;
        if (!a || !rd(a + 0x18, c) || !c || !rd(c + 0xC0 + t2, i) || i == 0xFF || !rd(c + 0x10 + uint64_t(i) * 8, s)) return 0;
        return s;
    }
    /// Every body control of a store (type 0x2DEEFADD), with its value when readable.
    void controls(uint64_t s, std::vector<Control> &out) const {
        out.clear();
        uint64_t list = 0, frame = 0;
        uint32_t n = 0;
        if (!s || !rd(s + 0x20, list) || !rd(s + 0x50, n) || n == 0 || n > 50000) return;
        rd(s + 0x68, frame);
        for (uint32_t k = 0; k < n; ++k) {
            uint32_t id = 0, type = 0;
            uint16_t slot = 0;
            if (!rd(list + uint64_t(k) * 12, id) || !rd(list + uint64_t(k) * 12 + 4, type) || !rd(list + uint64_t(k) * 12 + 0xA, slot)) break;
            if (type != bodyControlType) continue;
            Control c{id, 0.f, false};
            if (frame) c.has = rd(frame + uint64_t(slot) * 4, c.value) && std::isfinite(c.value);
            out.push_back(c);
        }
    }
    /// The build gate: PE stamp, image size and the three routines' first bytes. Reads only, nothing is called.
    const char *gate() const {
        uint32_t pe = 0, stamp = 0, size = 0;
        if (!base || !rd(base + 0x3C, pe) || pe < 0x40 || pe > 0x1000 || !rd(base + pe + 8, stamp) || !rd(base + pe + 0x18 + 0x38, size))
            return "the game image can't be read";
        if (stamp != gameBuild || size < imageSize) return "needs game build 1.0.2.1";
        auto same = [&](uint64_t rva, const unsigned char *bytes, size_t n) {
            unsigned char now[16]{};
            return n <= sizeof(now) && m.read(base + rva, now, n) && std::memcmp(now, bytes, n) == 0;
        };
        if (!same(resolveRva, resolvePrologue, sizeof resolvePrologue) || !same(entityRva, entityPrologue, sizeof entityPrologue) ||
            !same(setterRva, setterPrologue, sizeof setterPrologue))
            return "the game's body-shape routines aren't where build 1.0.2.1 has them";
        return nullptr;
    }
};

/// The keeper's memory of one person (the player, a replica, the creator's preview person).
struct Subject {
    uint64_t ped{}, model{};      ///< the ped object and model it was armed for (a change re-arms)
    uint64_t seen{};              ///< when this ped was first seen (ms)
    look::Shape shape{};          ///< the values last applied
    bool touched{};               ///< something was written to this ped
    Values written;               ///< what was written last, by control
    std::map<uint32_t, std::pair<int, uint64_t>> fights;  ///< control -> {times the game set it back, window start}
    std::map<uint32_t, bool> letGo;                       ///< controls left to the game
    Values base;                  ///< model 0 only: this ped's own values (never shared between peds)
};

/// What one apply did (for the probe log and the tests).
struct Applied {
    enum State { idle, noStore, settling, kept, wrote, restored } state{idle};
    int writes{}, present{}, givenUp{};
};

/// The keeper: written for any memory (`M`, see Chain), so the rules are tested headless.
template <class M> class Keeper {
  public:
    static constexpr uint64_t settleMs = 2000;   ///< a new model's base is read this long after its first ped appears
    static constexpr int fightLimit = 3;         ///< more set-backs than this in fightWindowMs: the control is the game's
    static constexpr uint64_t fightWindowMs = 10000;

    Keeper(M &m, uint64_t base) : chain_{m, base} {}
    /// Writes (fat, muscle) on the ped object `ped` of model `model`, kept as subject `key`. `log` gets a line when a
    /// control is given up. False only on a game fault (the caller switches the module off).
    template <class Log> bool apply(uint64_t key, uint64_t ped, uint64_t model, int fat, int muscle, uint64_t now, Applied &out, Log &&log) {
        look::Shape shape;
        shape.fat = fat;
        shape.muscle = muscle;
        return apply(key, ped, model, shape, now, out, log);
    }
    /// The same for a whole shape (Body Fat, Muscle and the per-part values; the face is face_shape.hpp's). `hold`
    /// keeps some parts at the person's own values (the player's run guard); a part held now that was written before
    /// gets its own value back once, as a setting that went to 0 does.
    template <class Log>
    bool apply(uint64_t key, uint64_t ped, uint64_t model, const look::Shape &shape, uint64_t now, Applied &out, Log &&log,
               Hold hold = Hold::none) {
        out = {};
        Subject &s = subjects_[key];
        if (s.ped != ped || s.model != model) s = Subject{ped, model, now};
        if (shape.fat != s.shape.fat || shape.muscle != s.shape.muscle ||
            std::memcmp(shape.d.parts, s.shape.d.parts, sizeof shape.d.parts) != 0) {  // new values: the game gets another chance
            s.fights.clear();
            s.letGo.clear();
            s.shape.fat = shape.fat;
            s.shape.muscle = shape.muscle;
            std::memcpy(s.shape.d.parts, shape.d.parts, sizeof shape.d.parts);
        }
        if (!shape.bodyAny() && !s.touched) return true;  // the person's own body: nothing to do
        bool fault = false;
        const uint64_t store = chain_.storeOf(ped, fault);
        if (fault) return false;
        if (!store) { out.state = Applied::noStore; return true; }
        chain_.controls(store, buf_);
        // The own body: kept per model; model 0 (unreadable) per subject only, so two unknown people never share one.
        const Values *known = nullptr;
        if (model) {
            const auto found = bases_.find(model);
            if (found != bases_.end()) known = &found->second;
        } else if (!s.base.empty()) {
            known = &s.base;
        }
        if (!known) {
            if (s.touched || now - s.seen < settleMs) { out.state = Applied::settling; return true; }
            Values read;
            for (const auto &c : buf_)
                if (c.has && ours(c.id)) read[c.id] = std::clamp(c.value, controlMin, controlMax);
            if (read.empty()) { out.state = Applied::noStore; return true; }
            const std::size_t n = read.size();
            known = model ? &bases_.emplace(model, std::move(read)).first->second : &(s.base = std::move(read));
            char line[160];
            std::snprintf(line, sizeof line, "SixM body: the own body of %016llX read (%zu of %d controls)", (unsigned long long)model, n,
                          inputCount);
            log(line);
        }
        const Values &base = *known;
        const Values want = wanted(base, shape, hold);
        auto current = [&](uint32_t id) -> const Control * {
            for (const auto &c : buf_) if (c.id == id) return &c;
            return nullptr;
        };
        out.state = Applied::kept;
        // A control written before that is no longer wanted (its setting went to 0): its own value goes back once.
        for (auto it = s.written.begin(); it != s.written.end();) {
            if (want.count(it->first)) { ++it; continue; }
            const auto b = base.find(it->first);
            if (b != base.end() && current(it->first)) {
                if (!chain_.m.set(store, it->first, b->second)) return false;
                ++out.writes;
                out.state = Applied::restored;
            }
            it = s.written.erase(it);
        }
        if (want.empty()) { s.touched = !s.written.empty(); return true; }
        for (const auto &[id, value] : want) {
            const Control *c = current(id);
            if (!c) continue;
            ++out.present;
            if (s.letGo.count(id)) { ++out.givenUp; continue; }
            if (c->has && std::fabs(c->value - value) <= 1e-4f) {
                // Already SixM's value (a subject armed again on a ped written before, audit 0.2.40 S13): counted as
                // written when it differs from the own body, so a later 0, 0 gives the own value back.
                const auto b = base.find(id);
                if (!s.written.count(id) && b != base.end() && std::fabs(b->second - value) > 1e-4f) {
                    s.written[id] = value;
                    s.touched = true;
                }
                continue;
            }
            const auto w = s.written.find(id);
            if (w != s.written.end() && std::fabs(w->second - value) <= 1e-4f) {
                // It held our value before: the game set it back. Counted; past the limit it is the game's.
                auto &f = s.fights[id];
                if (now - f.second > fightWindowMs) f = {0, now};
                if (++f.first > fightLimit) {
                    s.letGo[id] = true;
                    ++out.givenUp;
                    char line[160];
                    std::snprintf(line, sizeof line, "SixM body: the game keeps setting control %08X back (%d times in %llu ms): left to the game",
                                  id, f.first, (unsigned long long)(now - f.second));
                    log(line);
                    continue;
                }
            }
            if (!chain_.m.set(store, id, value)) return false;
            s.written[id] = value;
            s.touched = true;
            ++out.writes;
            out.state = Applied::wrote;
        }
        return true;
    }
    /// The subject is gone (a replica removed, the preview closed): forgotten, nothing is written.
    void forget(uint64_t key) { subjects_.erase(key); }
    /// Every subject whose key `keep` says false is forgotten.
    template <class Keep> void forgetUnless(Keep &&keep) {
        for (auto it = subjects_.begin(); it != subjects_.end();) it = keep(it->first) ? std::next(it) : subjects_.erase(it);
    }
    const Subject *subject(uint64_t key) const {
        const auto it = subjects_.find(key);
        return it == subjects_.end() ? nullptr : &it->second;
    }
    const Values *base(uint64_t model) const {
        const auto it = bases_.find(model);
        return it == bases_.end() ? nullptr : &it->second;
    }
    Chain<M> &chain() { return chain_; }

  private:
    Chain<M> chain_;
    std::map<uint64_t, Subject> subjects_;
    std::map<uint64_t, Values> bases_;
    std::vector<Control> buf_;
};

/// The player's gait, read every keeper pass (500 ms) from the game's own natives.
struct Gait {
    bool onFoot{};    ///< on foot, on the ground, not ragdolled, not in a vehicle
    bool wantsRun{};  ///< the player asks for a run or sprint (GET_PED_DESIRED_MOVE_BLEND_RATIO >= runIntent)
    bool running{};   ///< IS_PED_RUNNING or IS_PED_SPRINTING
};
inline constexpr float runIntent = 1.5f;  // move blend ratio: 1 walk, 2 run, 3 sprint

/// The run guard (0.2.41): a player whose shaped body walks while they ask to run gets parts of their OWN ped put back
/// to the person's own values, one level every 2 s (Hold: torso, lower, all) until they run; the level that brought
/// the run back is kept (and logged) until the ped, the model or the values change. If they still only walk with every
/// part held, it is not the body shape (the person itself, or a place where the game makes everyone walk): the shape
/// goes back on and the guard rests for a minute. Other players' replicas are never held, so the body everyone else
/// sees is unchanged. Pure rules, no game calls: the host feeds it the gait and applies hold().
class RunGuard {
  public:
    static constexpr uint64_t stuckMs = 2000;    ///< asking to run and walking this long: one level more
    static constexpr uint64_t restMs = 60000;    ///< after "not the body shape"
    /// A new ped, model or shape: everything starts again from no hold.
    void reset() { *this = RunGuard{}; }
    Hold hold() const { return hold_; }
    bool settled() const { return settled_; }
    /// One pass. `shaped`: SixM writes a body on the player now (a shape with any body value). `log` gets one line on
    /// each change. Returns true when hold() changed.
    template <class Log> bool update(uint64_t now, bool shaped, const Gait &g, Log &&log) {
        if (!shaped) {
            const bool changed = hold_ != Hold::none;
            reset();
            return changed;
        }
        if (settled_ || now < restUntil_) return false;
        if (!g.onFoot || !g.wantsRun) { stuckSince_ = 0; return false; }  // nothing asked of the legs: no evidence
        if (g.running) {
            stuckSince_ = 0;
            if (hold_ != Hold::none) {
                settled_ = true;
                say(log, "SixM body: run guard: the player runs again with %s at the person's own values (kept until the look changes)",
                    holdName(hold_));
            }
            return false;
        }
        if (!stuckSince_) { stuckSince_ = now; return false; }
        if (now - stuckSince_ < stuckMs) return false;
        stuckSince_ = now;
        if (hold_ != Hold::all) {
            hold_ = Hold(uint8_t(hold_) + 1);
            say(log, "SixM body: run guard: the player asks to run but walks: %s now at the person's own values on the player's own ped",
                holdName(hold_));
            return true;
        }
        say(log, "SixM body: run guard: still walking with the person's own body: not the body shape (the person or the place); "
                 "the shape goes back on");
        hold_ = Hold::none;
        stuckSince_ = 0;
        restUntil_ = now + restMs;
        return true;
    }

  private:
    template <class Log> static void say(Log &log, const char *fmt, const char *what = "") {
        char line[220];
        std::snprintf(line, sizeof line, fmt, what);
        log(line);
    }
    Hold hold_{Hold::none};
    bool settled_{};
    uint64_t stuckSince_{}, restUntil_{};
};

/// The run assist (0.2.41 hotfix): ANY player in a SixM session, shaped or not, who asks to run and only walks for 2 s.
/// The run guard above arms only for a SixM body shape; the owner's creator look (Online A, ag_beu_player01_m_00, Body
/// Fat "Own") had no shape, so it never armed, and the look still could not run. A ped made of an ambient model starts
/// with that NPC's stamina and movement limits, so the host puts the player's movement back to the game's normal
/// (_RESTORE_PED_STAMINA 100, SET_PED_MAX_MOVE_BLEND_RATIO 3 = sprint allowed, SET_PED_MOVE_RATE_OVERRIDE 1) every 2 s
/// while it lasts. Logged on the first assist, every 10th, and when the player runs again. Pure rules, no game calls.
class RunAssist {
  public:
    static constexpr uint64_t stuckMs = 2000;
    void reset() { *this = RunAssist{}; }
    unsigned assists() const { return assists_; }
    /// One pass; true when the host should apply the assist now. `log` gets a line on the first, every 10th, and the
    /// first run after an assist.
    template <class Log> bool update(uint64_t now, const Gait &g, Log &&log) {
        if (!g.onFoot || !g.wantsRun) { stuckSince_ = 0; return false; }
        if (g.running) {
            stuckSince_ = 0;
            if (assists_ && !ranSaid_) {
                ranSaid_ = true;
                char line[160];
                std::snprintf(line, sizeof line, "SixM body: run assist: the player runs again (after %u assist(s))", assists_);
                log(line);
            }
            return false;
        }
        if (!stuckSince_) { stuckSince_ = now; return false; }
        if (now - stuckSince_ < stuckMs) return false;
        stuckSince_ = now;
        ++assists_;
        ranSaid_ = false;
        return true;
    }
    /// Whether this assist is one to log (the first, then every 10th).
    bool logThis() const { return assists_ == 1 || assists_ % 10 == 0; }

  private:
    uint64_t stuckSince_{};
    unsigned assists_{};
    bool ranSaid_{};
};

/// The gait log (0.2.42, "heavy characters can't run"): in the first minutes in a body, what the player's legs do, as
/// evidence a log can carry. A sample every everyMs while the player moves on foot faster than a stroll, then one
/// summary with the top speed and how many samples ran or sprinted. Reset on a new ped or model. Pure rules.
class GaitLog {
  public:
    static constexpr uint64_t spanMs = 180000;  ///< samples for this long after the body was first seen
    static constexpr uint64_t everyMs = 5000;
    static constexpr float movingSpeed = 0.5f;  ///< m/s: below this the player stands
    enum class Act { none, sample, summary };
    void reset() { *this = GaitLog{}; }
    /// One pass with the player's state. sample: log a line now; summary: the span is over, log the summary.
    Act update(uint64_t now, bool onFoot, float speed, bool running, bool sprinting) {
        if (!start_) start_ = now;
        if (now - start_ >= spanMs) {
            if (summarized_) return Act::none;
            summarized_ = true;
            return samples_ ? Act::summary : Act::none;
        }
        if (onFoot && speed > top_ && speed < 100.f) top_ = speed;  // every pass, so a short sprint counts
        if (!onFoot || !(speed > movingSpeed) || now < next_) return Act::none;
        next_ = now + everyMs;
        ++samples_;
        ran_ += running;
        sprinted_ += sprinting;
        return Act::sample;
    }
    float top() const { return top_; }
    unsigned samples() const { return samples_; }
    unsigned ran() const { return ran_; }
    unsigned sprinted() const { return sprinted_; }

  private:
    uint64_t start_{}, next_{};
    float top_{};
    unsigned samples_{}, ran_{}, sprinted_{};
    bool summarized_{};
};

}  // namespace sixm::larp::body_shape

#if defined(_WIN32) && defined(_MSC_VER)
#include <windows.h>
namespace sixm::larp::body_shape {
/// The running game: every read and call under SEH (no C++ objects with destructors in these frames).
struct ImageMemory {
    uint64_t base{};
    bool read(uint64_t a, void *out, size_t n) const noexcept {
        __try { std::memcpy(out, reinterpret_cast<const void *>(a), n); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    bool entity(uint32_t ecs, uint64_t &out) const noexcept {
        __try { out = reinterpret_cast<uint64_t (*)(uint32_t)>(base + entityRva)(ecs); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { out = 0; return false; }
    }
    bool set(uint64_t store, uint32_t id, float v) const noexcept {
        __try { reinterpret_cast<void (*)(uint64_t, uint32_t, float)>(base + setterRva)(store, id, v); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    // The ped natives' own resolver: a 16-byte script reference {a, b} -> CPed*.
    bool resolve(uint64_t a, uint64_t b, uint64_t &out) const noexcept {
        alignas(16) uint64_t ref[2] = {a, b};
        __try { out = reinterpret_cast<uint64_t(__fastcall *)(const void *)>(base + resolveRva)(ref); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { out = 0; return false; }
    }
};
}  // namespace sixm::larp::body_shape
#endif
