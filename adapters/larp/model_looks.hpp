#pragma once
// SixM Online outfits, the game side: dress a ped in one of its own model's looks (creator_outfits.hpp), for the player,
// the creator's preview person and every other player's replica. Research and evidence:
//
// Credits. The routines and their order come from Kerosene's Character Looks (src/looks.cpp, MIT,
// third_party/kerosene/LICENSE; pull request #26 by dschmidt10, after the Protagonist Swap Mod by Sweet-Victory, whose
// GPL code is not used). SixM's code here is its own. Kerosene checked the whole-look dressing in game under Larp on all
// nine looks of cs_mandy (2026-12-08) and uses the same dressing for Wear Their Look (in game under Vodka, 2026-12-11).
//
// How (game build 1.0.2.1 only, no hook, no code patch). A ped model holds a table of looks in the game's outfit data
// (packs.rpf); a ped of it normally gets one at random when it is made.
//   0x000BF810  ModelInfo(u64 key, u32 *number, u8 1): the model's record (must be the ped's own, CPed +0x20); the
//               record's +0x21C is the hash its looks are filed under (0: no looks).
//   0x05B56080  DefaultLook(u8 key[12], u32 number, u32 index): look `index` as a 12-byte MetaPed key: bytes 0-3 the look's
//               id, 4-7 the filed hash; past the last look the id is 0.
//   0x007A0E80  RequestMetaPedAsset(key *out, const key *, 0, float pos[4] (16-aligned), Delegate *, Delegate *): asks for
//               the look's files; taken when the key comes back in *out.
//   0x019E4DD0  IsMetaPedAssetResident(const key *): the files are in.
//   0x02778940  OutfitRecord(const key *): the look's record once its files are in (0 before); +0x3D8 a stamp.
//   0x019E4E60  DirectEquipItem(CPed *, const key *, u8 2 (whole look), u64 stamp, Delegate *, Delegate *): puts the look
//               on; 0 changes nothing while the look is not ready (asked again).
//   0x0526E340  the CPed of a 16-byte script reference (body_shape.hpp uses the same).
// Request missing files once a second. Apply only while resident, retrying a deferred application every 0.25 s.
// A look goes on once: when the game dresses the ped again itself (a respawn, a reload), the keeper sees the change in
// _GET_EQUIPPED_OUTFIT_FOR_PED and dresses it again (at most 5 times a minute per person).
//
// Which look: the outfit is a look hash of the generated catalogue (the game's ped catalogues, OpenRage). The look with
// that id in the model's runtime table is put on; when the runtime ids differ from the catalogue's hashes (not checked
// in game yet), the look at the outfit's place in the catalogue is: every game uses the same catalogue and game build,
// so every game still shows the same look (lookIndex).
//
// What keeps it safe (as body_shape.hpp): the image's PE stamp and size and the first bytes of all seven routines are
// checked before the first call (gate); every read and call is under SEH and one fault switches outfits off for the
// session; nothing is called for a ped without an outfit. Pure parts (gate, lookIndex, Dresser, Wardrobe) are tested
// headless on a stand-in for the game (tests/model_looks.cpp).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <vector>

namespace sixm::larp::model_looks {
inline constexpr uint32_t gameBuild = 1794606036u;  // Xbox Series 1.0.2.1 (PE timestamp)
inline constexpr uint32_t imageSize = 0x0B06D000u;
inline constexpr uint64_t resolveRva = 0x0526E340, modelRva = 0x000BF810, lookRva = 0x05B56080, recordRva = 0x02778940,
                          dressRva = 0x019E4E60, residentRva = 0x019E4DD0, requestRva = 0x007A0E80;
inline constexpr uint32_t modelInfoOffset = 0x20;  // CPed -> its model's record
inline constexpr uint32_t filedOffset = 0x21C;     // record -> the hash its looks are filed under (0: no looks)
inline constexpr uint32_t stampOffset = 0x3D8;     // outfit record -> the stamp DirectEquipItem checks
inline constexpr uint32_t noModel = 0x3FFFFF;
inline constexpr uint8_t wholeLook = 2;            // DirectEquipItem mode
inline constexpr int mostLooks = 128;

inline constexpr unsigned char resolvePrologue[] = {0x56, 0x48, 0x83, 0xEC, 0x20, 0xE8};
inline constexpr unsigned char modelPrologue[] = {0x56, 0x57, 0x55, 0x53, 0x48, 0x85, 0xC9, 0x74, 0x4B, 0x44, 0x8B, 0x15};
inline constexpr unsigned char lookPrologue[] = {0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x28, 0x48,
                                                 0x89, 0xCE, 0xC7, 0x41, 0x08, 0x00, 0x00, 0x03, 0xFF};
inline constexpr unsigned char recordPrologue[] = {0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x30, 0x48,
                                                   0x8D, 0x74, 0x24, 0x28, 0x48, 0x89, 0xCA};
inline constexpr unsigned char dressPrologue[] = {0x56, 0x57, 0x53, 0x48, 0x81, 0xEC, 0x90, 0x00, 0x00,
                                                  0x00, 0x48, 0x8B, 0xB4, 0x24, 0xD8, 0x00, 0x00, 0x00};
inline constexpr unsigned char residentPrologue[] = {0x56, 0x57, 0x48, 0x83, 0xEC, 0x28, 0x48, 0x89, 0xCE, 0x48, 0x8D,
                                                     0x7C, 0x24, 0x20, 0x48, 0x89, 0xF9, 0x48, 0x89, 0xF2, 0xE8};
inline constexpr unsigned char requestPrologue[] = {0x56, 0x57, 0x48, 0x83, 0xEC, 0x78, 0x4C, 0x89, 0xC8, 0x4C,
                                                    0x8B, 0x8C, 0x24, 0xB8, 0x00, 0x00, 0x00, 0x48, 0x89, 0xCF,
                                                    0x48, 0x8B, 0x8C, 0x24, 0xB0, 0x00, 0x00, 0x00};
struct Prologue {
    uint64_t rva;
    const unsigned char *bytes;
    size_t size;
};
inline constexpr Prologue prologues[] = {
    {resolveRva, resolvePrologue, sizeof resolvePrologue},    {modelRva, modelPrologue, sizeof modelPrologue},
    {lookRva, lookPrologue, sizeof lookPrologue},             {recordRva, recordPrologue, sizeof recordPrologue},
    {dressRva, dressPrologue, sizeof dressPrologue},          {residentRva, residentPrologue, sizeof residentPrologue},
    {requestRva, requestPrologue, sizeof requestPrologue},
};

/// The build gate on memory M (bool read(address, out, size)): PE stamp, image size and every routine's first bytes.
/// Reads only, nothing is called. nullptr when outfits may be put on; else why not.
template <class M> const char *gate(const M &m, uint64_t base) {
    uint32_t pe = 0, stamp = 0, size = 0;
    if (!base || !m.read(base + 0x3C, &pe, 4) || pe < 0x40 || pe > 0x1000 || !m.read(base + pe + 8, &stamp, 4) ||
        !m.read(base + pe + 0x18 + 0x38, &size, 4))
        return "the game image can't be read";
    if (stamp != gameBuild || size < imageSize) return "needs game build 1.0.2.1";
    for (const auto &p : prologues) {
        unsigned char now[32]{};
        if (p.size > sizeof now || !m.read(base + p.rva, now, p.size) || std::memcmp(now, p.bytes, p.size) != 0)
            return "the game's look routines aren't where build 1.0.2.1 has them";
    }
    return nullptr;
}

/// Which of a model's looks (`ids`: the runtime table, in the game's order) wears `outfit` (a hash of the person's
/// catalogue list, `catalogue`/`count`): the look with that id, else the outfit's place in the catalogue when the table
/// is as long; -1 when the outfit is not the person's or the model has no such look.
inline int lookIndex(const std::vector<uint32_t> &ids, const uint32_t *catalogue, size_t count, uint32_t outfit) {
    if (!outfit) return -1;
    for (size_t i = 0; i < ids.size(); ++i)
        if (ids[i] == outfit) return int(i);
    for (size_t i = 0; catalogue && i < count; ++i)
        if (catalogue[i] == outfit) return i < ids.size() ? int(i) : -1;
    return -1;
}

/// A ped as the game routines see it: its object and the model it was resolved for.
struct Target {
    uint64_t ped{};      ///< the CPed object
    uint64_t record{};   ///< its model's record
    uint32_t number{};   ///< the model's number
    uint32_t filed{};    ///< the hash its looks are filed under (0: no looks)
};

enum class Result { running, done, noPed, noLooks, noSuchLook, notLoaded, refused, faulted };
inline const char *text(Result r) {
    switch (r) {
    case Result::running: return "running";
    case Result::done: return "done";
    case Result::noPed: return "the ped is gone or changed model";
    case Result::noLooks: return "its model has no looks of its own";
    case Result::noSuchLook: return "the model has no such look";
    case Result::notLoaded: return "its files didn't load";
    case Result::refused: return "the game didn't take it";
    case Result::faulted: return "a game routine faulted";
    }
    return "?";
}

/// One dressing at a time, a step per frame (the script fiber never waits). G is the game (outfit_host.inl) or a
/// stand-in (tests), H its ped handle:
///   int target(const H &, Target &)                  1 resolved, 0 no ped / no looks of its own, -1 fault
///   int key(const Target &, int index, uint8_t k[16]) 1 read (id 0: past the last look), -1 fault (asked again)
///   int request(const uint8_t k[16])                 1 taken, 0 turned away, -1 fault
///   int resident(const uint8_t k[16])                1 in, 0 not yet, -1 fault
///   int same(const H &, const Target &, uint64_t &)  1 the same ped and model (its object out), 0 gone, -1 fault
///   int dress(uint64_t ped, const uint8_t k[16])     1 on, 0 not yet, 2 no outfit record yet, -1 fault
template <class G, class H> class Dresser {
  public:
    static constexpr uint64_t retryMs = 250, giveUpMs = 10000, askEveryMs = 1000, keyAgainMs = 200;
    static constexpr int mostRefusals = 3, keyReads = 3;

    explicit Dresser(G &game) : g_(game) {}
    bool busy() const { return busy_; }

    /// The ids of a model's looks in the game's order (read once per model), or false on a fault.
    bool ids(const Target &t, std::vector<uint32_t> &out) {
        const auto it = known_.find(t.record);
        if (it != known_.end() && it->second.number == t.number && it->second.filed == t.filed) {
            out = it->second.ids;
            return true;
        }
        out.clear();
        alignas(16) uint8_t k[16];
        for (int i = 0; t.filed && i < mostLooks; ++i) {
            if (g_.key(t, i, k) < 0) { out.clear(); return false; }
            uint32_t id = 0, under = 0;
            std::memcpy(&id, k, 4);
            std::memcpy(&under, k + 4, 4);
            if (!id || under != t.filed || (i > 0 && id == out.front())) break;
            out.push_back(id);
        }
        known_[t.record] = Known{t.number, t.filed, out};
        return true;
    }

    /// Starts dressing `ped` in `outfit` (a hash of `catalogue`). The result comes from step(); a start while busy
    /// replaces the running one (its ped stays as the game left it).
    Result start(const H &ped, uint32_t outfit, const uint32_t *catalogue, size_t count, uint64_t now) {
        busy_ = false;
        j_ = Job{};
        j_.ped = ped;
        Target t;
        const int r = g_.target(ped, t);
        if (r < 0) return Result::faulted;
        if (r == 0) return Result::noPed;
        if (!t.filed) return Result::noLooks;
        std::vector<uint32_t> list;
        if (!ids(t, list)) return Result::notLoaded;
        if (list.empty()) return Result::noLooks;
        const int index = lookIndex(list, catalogue, count, outfit);
        if (index < 0) return Result::noSuchLook;
        j_.t = t;
        j_.index = index;
        j_.id = list[size_t(index)];
        j_.started = now;
        j_.keyAt = now;
        busy_ = true;
        return Result::running;
    }

    /// One step of the running dressing (running until done or given up).
    Result step(uint64_t now) {
        if (!busy_) return Result::refused;
        const Result r = advance(now);
        if (r != Result::running) busy_ = false;
        return r;
    }
    int index() const { return j_.index; }
    uint32_t lookId() const { return j_.id; }
    uint64_t elapsed(uint64_t now) const { return now - j_.started; }
    int calls() const { return j_.calls; }
    int asks() const { return j_.asks; }
    void cancel() { busy_ = false; }

  private:
    struct Known { uint32_t number{}, filed{}; std::vector<uint32_t> ids; };
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)  // the key is 16-aligned on purpose (the game reads it with aligned loads)
#endif
    struct Job {
        H ped{};
        Target t{};
        int index{-1};
        uint32_t id{};
        alignas(16) uint8_t key[16]{};
        bool haveKey{};
        int keyTries{}, calls{}, asks{}, refusals{}, last{2};
        uint64_t started{}, keyAt{}, nextAsk{}, nextTry{};
    };
#ifdef _MSC_VER
#pragma warning(pop)
#endif
    Result advance(uint64_t now) {
        if (now - j_.started >= giveUpMs) return j_.last == 2 ? Result::notLoaded : Result::refused;
        // The look's key: reading it can fault the first time after a model change and work a moment later.
        if (!j_.haveKey) {
            if (now < j_.keyAt) return Result::running;
            if (g_.key(j_.t, j_.index, j_.key) < 0) {
                if (++j_.keyTries >= keyReads) return Result::notLoaded;
                j_.keyAt = now + keyAgainMs;
                return Result::running;
            }
            uint32_t got = 0, under = 0;
            std::memcpy(&got, j_.key, 4);
            std::memcpy(&under, j_.key + 4, 4);
            if (got != j_.id || under != j_.t.filed) {
                known_.erase(j_.t.record);
                return Result::noSuchLook;
            }
            j_.haveKey = true;
            j_.nextAsk = now;
            j_.nextTry = now;
        }
        const int in = g_.resident(j_.key);
        if (in < 0) return Result::faulted;
        if (in == 0 && now >= j_.nextAsk) {
            const int r = g_.request(j_.key);
            ++j_.asks;
            j_.nextAsk = now + askEveryMs;
            if (r < 0) return Result::faulted;
            j_.refusals = r ? 0 : j_.refusals + 1;
            if (j_.refusals >= mostRefusals) return Result::notLoaded;
        }
        if (in == 1 && now >= j_.nextTry) {
            uint64_t ped = 0;
            const int same = g_.same(j_.ped, j_.t, ped);
            if (same < 0) return Result::faulted;
            // A recycled handle can resolve to another ped of the same model.
            if (!same || !ped || ped != j_.t.ped) return Result::noPed;
            j_.last = g_.dress(ped, j_.key);
            ++j_.calls;
            if (j_.last < 0) return Result::faulted;
            if (j_.last == 1) return Result::done;
            j_.nextTry = now + retryMs;
        }
        return Result::running;
    }

    G &g_;
    Job j_{};
    bool busy_{};
    std::map<uint64_t, Known> known_;  // by model record
};

/// Who wears what: the player, the creator's preview person and each replica, by a key the host chooses (lower keys
/// are dressed first). Each wants one outfit on one ped of one model; the wardrobe dresses them one at a time, keeps
/// them dressed (the game's readback, G::equipped(H) -> the outfit hash it reports, 0 unknown) and gives up on a ped
/// after 3 failed tries until what it wants changes. G as Dresser's, plus uint32_t equipped(const H &).
template <class G, class H> class Wardrobe {
  public:
    static constexpr uint64_t checkEveryMs = 1000, againAfterMs = 10000, redressWindowMs = 60000;
    static constexpr int mostTries = 3, mostRedresses = 5;

    struct Want {
        H ped{};
        uint64_t model{};
        uint32_t outfit{};
        const uint32_t *catalogue{};
        size_t count{};
    };
    struct State {
        Want want{};
        enum Phase { pending, dressing, done, failed } phase{pending};
        int tries{};
        uint64_t nextTry{}, nextCheck{};
        uint32_t after{};               ///< the game's readback right after the look went on (0: unknown)
        uint32_t lookId{};              ///< the id of the look put on (Dresser::lookId; 0: unknown)
        std::deque<uint64_t> redresses; ///< when the game dressed it again itself, recently
        Result last{Result::running};
        uint32_t dressings{};           ///< how many times the look went on (piece_host.inl puts its pieces on again after)
    };

    explicit Wardrobe(G &game) : g_(game), dresser_(game) {}

    /// What `key` should wear now. An outfit of 0 (or no ped) forgets it: the ped keeps what it has.
    void want(uint64_t key, const Want &w) {
        if (!w.outfit || !w.model || !w.ped.valid()) { forget(key); return; }
        auto it = subjects_.find(key);
        if (it != subjects_.end() && it->second.want.ped == w.ped && it->second.want.model == w.model &&
            it->second.want.outfit == w.outfit) {
            it->second.want.catalogue = w.catalogue;
            it->second.want.count = w.count;
            return;
        }
        if (it != subjects_.end() && current_ == key) { dresser_.cancel(); current_ = 0; }
        State s;
        s.want = w;
        subjects_[key] = s;
    }
    void forget(uint64_t key) {
        if (current_ == key) { dresser_.cancel(); current_ = 0; }
        subjects_.erase(key);
    }
    template <class Keep> void forgetUnless(Keep &&keep) {
        for (auto it = subjects_.begin(); it != subjects_.end();) {
            if (keep(it->first)) { ++it; continue; }
            if (current_ == it->first) { dresser_.cancel(); current_ = 0; }
            it = subjects_.erase(it);
        }
    }
    /// Puts the whole look on again (piece_host.inl: a piece taken away, the person's own clothes back). False when
    /// `key` wears no look here.
    bool redress(uint64_t key) {
        auto it = subjects_.find(key);
        if (it == subjects_.end()) return false;
        if (it->second.phase == State::done || it->second.phase == State::failed) {
            it->second.phase = State::pending;
            it->second.tries = 0;
        }
        return true;
    }
    const State *subject(uint64_t key) const {
        const auto it = subjects_.find(key);
        return it == subjects_.end() ? nullptr : &it->second;
    }

    /// One frame. Log(const char *) gets a line per outcome. False when a game routine faulted: the host switches
    /// outfits off for the session.
    template <class Log> bool step(uint64_t now, Log &&log) {
        // Someone dressed first (a lower key: the player, the preview person) waiting: the running one steps aside and
        // starts again later, without counting a try.
        if (current_) {
            for (auto &[key, s] : subjects_) {
                if (key >= current_) break;
                if (s.phase != State::pending) continue;
                dresser_.cancel();
                if (auto it = subjects_.find(current_); it != subjects_.end()) it->second.phase = State::pending;
                current_ = 0;
                break;
            }
        }
        if (current_) {
            auto it = subjects_.find(current_);
            if (it == subjects_.end()) { dresser_.cancel(); current_ = 0; return true; }
            const Result r = dresser_.step(now);
            if (r == Result::running) return true;
            return finish(it->first, it->second, r, now, log);
        }
        // Keep what is on, on: a look the game changed itself is put back.
        for (auto &[key, s] : subjects_) {
            if (s.phase != State::done || now < s.nextCheck) continue;
            s.nextCheck = now + checkEveryMs;
            const uint32_t seen = g_.equipped(s.want.ped);
            if (!s.after || !seen || seen == s.after) continue;
            // 0.2.43 churn fix (2026-12-18):
            // the
            // read right after the look can still be the outfit before it. The look itself showing up is the look
            // settling, not the game changing it: kept, not put on a second time.
            if (s.lookId && seen == s.lookId) {
                s.after = seen;
                continue;
            }
            while (!s.redresses.empty() && now - s.redresses.front() > redressWindowMs) s.redresses.pop_front();
            if (int(s.redresses.size()) >= mostRedresses) continue;
            s.redresses.push_back(now);
            s.phase = State::pending;
            s.tries = 0;
            char line[160];
            std::snprintf(line, sizeof line, "SixM outfit: %s: the game changed the outfit (%08X, was %08X): dressing again",
                          name(key), seen, s.after);
            log(line);
        }
        // The next one to dress (lowest key first: the player, then the preview person, then replicas).
        for (auto &[key, s] : subjects_) {
            if (!(s.phase == State::pending || (s.phase == State::failed && s.tries < mostTries && now >= s.nextTry))) continue;
            const Result r = dresser_.start(s.want.ped, s.want.outfit, s.want.catalogue, s.want.count, now);
            if (r == Result::running) {
                s.phase = State::dressing;
                current_ = key;
                return true;
            }
            return finish(key, s, r, now, log);
        }
        return true;
    }

    /// Readable name for a key in log lines (the host's: player, preview, replica).
    void names(const char *(*fn)(uint64_t)) { name_ = fn; }

  private:
    const char *name(uint64_t key) const { return name_ ? name_(key) : "ped"; }
    template <class Log> bool finish(uint64_t key, State &s, Result r, uint64_t now, Log &log) {
        if (current_ == key) current_ = 0;
        s.last = r;
        char line[200];
        if (r == Result::done) {
            s.phase = State::done;
            s.tries = 0;
            ++s.dressings;
            s.after = g_.equipped(s.want.ped);
            s.lookId = dresser_.lookId();
            s.nextCheck = now + checkEveryMs;
            std::snprintf(line, sizeof line,
                          "SixM outfit: %s in look %d (id %08X) for outfit %08X of %016llX after %llu ms, %d call(s), %d ask(s); "
                          "the game reports %08X",
                          name(key), dresser_.index(), dresser_.lookId(), s.want.outfit, (unsigned long long)s.want.model,
                          (unsigned long long)dresser_.elapsed(now), dresser_.calls(), dresser_.asks(), s.after);
            log(line);
            return true;
        }
        s.phase = State::failed;
        s.nextTry = now + againAfterMs;
        ++s.tries;
        std::snprintf(line, sizeof line, "SixM outfit: %s: outfit %08X of %016llX not put on: %s (try %d of %d)", name(key),
                      s.want.outfit, (unsigned long long)s.want.model, text(r), s.tries, mostTries);
        log(line);
        // Not worth asking again: the person has no such look, or no looks at all. A ped the game would not change (it
        // may be too far away) is asked again every 10 s for as long as it is wanted.
        if (r == Result::noLooks || r == Result::noSuchLook) s.tries = mostTries;
        if (r == Result::refused) s.tries = std::min(s.tries, mostTries - 1);
        return r != Result::faulted;
    }

    G &g_;
    Dresser<G, H> dresser_;
    std::map<uint64_t, State> subjects_;
    uint64_t current_{};
    const char *(*name_)(uint64_t){};
};

}  // namespace sixm::larp::model_looks

#if defined(_WIN32) && defined(_MSC_VER)
#include <windows.h>
namespace sixm::larp::model_looks {
/// The running game's look routines: every read and call under SEH (no C++ objects with destructors in these frames).
struct ImageLooks {
    uint64_t base{};
    struct Delegate { const void *ctx; uint64_t invoke, copy, destroy; };
    static_assert(sizeof(Delegate) == 32, "DirectEquipItem copies a delegate as 32 bytes");

    bool read(uint64_t a, void *out, size_t n) const noexcept {
        if (a < 0x10000) return false;
        __try { std::memcpy(out, reinterpret_cast<const void *>(a), n); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    /// The CPed of a 16-byte script reference; false on a fault.
    bool resolve(uint64_t a, uint64_t b, uint64_t &out) const noexcept {
        alignas(16) uint64_t ref[2] = {a, b};
        __try { out = reinterpret_cast<uint64_t(__fastcall *)(const void *)>(base + resolveRva)(ref); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { out = 0; return false; }
    }
    /// 1 the model is in the game's list (number and record out), 0 not, -1 a fault.
    int model(uint64_t key, uint32_t &number, uint64_t &record) const noexcept {
        __try {
            uint32_t n = noModel;
            const uint64_t r = reinterpret_cast<uint64_t(__fastcall *)(uint64_t, uint32_t *, uint8_t)>(base + modelRva)(key, &n, 1);
            number = n & noModel;
            record = r;
            return r && number != noModel ? 1 : 0;
        } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }
    int look(uint32_t number, uint32_t index, uint8_t *key16) const noexcept {
        __try {
            std::memset(key16, 0, 16);
            reinterpret_cast<uint8_t *(__fastcall *)(uint8_t *, uint32_t, uint32_t)>(base + lookRva)(key16, number, index);
            return 1;
        } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }
    int resident(const uint8_t *key16) const noexcept {
        __try { return reinterpret_cast<uint8_t(__fastcall *)(const uint8_t *)>(base + residentRva)(key16) ? 1 : 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }
    int request(const uint8_t *key16) const noexcept {
        alignas(16) uint8_t out[16] = {};
        alignas(16) float pos[4] = {};  // read with an aligned load
        alignas(16) Delegate none[2] = {};
        __try {
            reinterpret_cast<void(__fastcall *)(uint8_t *, const uint8_t *, uint64_t, float *, const Delegate *, const Delegate *)>(
                base + requestRva)(out, key16, 0, pos, &none[0], &none[1]);
            return std::memcmp(out, key16, 12) == 0 ? 1 : 0;
        } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }
    /// 1 on, 0 not yet (asked again), 2 no outfit record yet (its files are not in), -1 a fault.
    int dress(uint64_t ped, const uint8_t *key16) const noexcept {
        alignas(16) Delegate none[2] = {};
        uint64_t record = 0, stamp = 0;
        __try { record = reinterpret_cast<uint64_t(__fastcall *)(const uint8_t *)>(base + recordRva)(key16); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
        if (!record || !read(record + stampOffset, &stamp, 8)) return 2;
        __try {
            return reinterpret_cast<uint8_t(__fastcall *)(uint64_t, const uint8_t *, uint8_t, uint64_t, const Delegate *, const Delegate *)>(
                       base + dressRva)(ped, key16, wholeLook, stamp, &none[0], &none[1])
                       ? 1
                       : 0;
        } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }
};
}  // namespace sixm::larp::model_looks
#endif
