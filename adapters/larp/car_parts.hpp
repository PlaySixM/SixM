#pragma once
// 0.2.47: no crash after a car's parts were changed while nobody saw it (crashes 2026-12-20 and 2026-12-25,
// both 0xc0000005 at 0x11622F on a draw worker).
//
// The game (build 1.0.2.1): taking a part off a car marks its record and asks the car's draw data to drop what it drew
// with it. That is done at the car's next draw only. The record itself is freed some updates later whether the car was
// drawn or not. The draw data then finds its parts again by slot and item alone (0x38A4150): when the same item went back
// on in between (a preset takes it off, the look puts it back), the old entry is kept, with its pointer into freed memory.
//
// So: every frame, each car SixM knows whose draw data still waits to drop a part, and that missed its draw, is told to
// build its draw data anew: the same value the game's own notice stores (0x35A884A). The rebuild throws every old entry
// away without reading its record (0x5365C90) and happens inside the car's next draw, so nothing flickers and no car is
// shown later. A car that is drawn drops the part by itself and is never touched. Waiting between taking off and putting
// on would not help (only a draw in between does), and holding a look back until the car is seen would show it change.
//
// Pure logic over a memory interface M, tested without the game (tests/car_parts.cpp):
//   bool read(uint64_t from, void *to, size_t n); bool resolve(uint64_t a, uint64_t b, uint64_t &entity);
//   bool swap16(uint64_t at, uint16_t was, uint16_t to)  (false: a fault; a value that changed meanwhile is left alone)
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace sixm::larp::car_parts {
inline constexpr uint32_t gameBuild = 1794606036u;  // 1.0.2.1 (PE timestamp)
inline constexpr uint32_t imageSize = 0x0B06D000u;
inline constexpr uint64_t resolveRva = 0x004372D0;    // the entity of a 16-byte script reference (any entity)
inline constexpr uint64_t vehicleVt = 0x06510AC0;     // CVehicle
inline constexpr uint64_t drawVt = 0x0646F010;        // its draw data
inline constexpr uint64_t drawFrameRva = 0x077AE494;  // the frame the draw jobs stamp (getter 0x4EE1290)
// CVehicle
inline constexpr uint32_t drawOffset = 0x28, kindOffset = 0x30;
inline constexpr uint8_t vehicleKind = 2;
// Draw data
inline constexpr uint32_t drawnOffset = 0x1D0;    // the frame of its last draw (0x7A049 / 0x7A058)
inline constexpr uint32_t tableOffset = 0x840, ownerOffset = 0x848, groupsOffset = 0x854, stateOffset = 0xB14, pendingOffset = 0xB19;
inline constexpr uint16_t notBuilt = 0x000F;      // to be built, or a rebuild already asked for
inline constexpr uint16_t built = 0x0010, dropAsked = 0x0020, rebuild = 0x0008;
inline constexpr uint8_t dropPending = 0x02;      // asked while the draw data could not take it yet

struct Bytes {
    uint64_t rva;
    unsigned char is[20];
    size_t size;
};
inline constexpr Bytes routines[] = {
    {resolveRva, {0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x38, 0x48, 0x83, 0x39}, 16},
    // the notice: state 4 (not built yet) and state 8 (rebuild)
    {0x035A883F, {0x66, 0xC7, 0x86, 0x14, 0x0B, 0, 0, 0x04, 0, 0xEB, 0x09, 0x66, 0xC7, 0x86, 0x14, 0x0B, 0, 0, 0x08, 0}, 20},
    // the draw's first step, the rebuild, the frame's advance
    {0x035AA740, {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x28, 0x4C, 0x89, 0x81, 0x40}, 20},
    {0x05365C90, {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x58, 0x48, 0x89, 0xCE, 0x89}, 20},
    {0x026786C0, {0x48, 0x83, 0xEC, 0x28, 0xE8, 0xE7, 0xFD, 0xFF, 0xFF, 0xFF, 0x05, 0xC5, 0x5D, 0x13, 0x05}, 15},
};
/// nullptr when this is the game the guard was made for; else why it stays off. Reads only.
template <class M> const char *gate(const M &m, uint64_t base) {
    uint32_t pe = 0, stamp = 0, size = 0;
    if (!base || !m.read(base + 0x3C, &pe, 4) || pe < 0x40 || pe > 0x1000 || !m.read(base + pe + 8, &stamp, 4) ||
        !m.read(base + pe + 0x18 + 0x38, &size, 4))
        return "the game image can't be read";
    if (stamp != gameBuild || size < imageSize) return "needs game build 1.0.2.1";
    for (const auto &r : routines) {
        unsigned char now[20]{};
        if (!m.read(base + r.rva, now, r.size) || std::memcmp(now, r.is, r.size) != 0)
            return "the game's car drawing isn't where build 1.0.2.1 has it";
    }
    return nullptr;
}

/// What SixM knows of a car's draw data when it steps in, for the log.
struct Found {
    uint64_t a{}, b{};       ///< the car's reference
    uint32_t missed{};       ///< frames since its last draw
    uint16_t state{};
    unsigned stale{}, of{};  ///< Case::saved: drawn parts that point at a freed record, of all its drawn parts
};
enum class Case { rebuilt, saved };  ///< a rebuild was asked for; without it this car would have crashed the game

template <class M> class Guard {
public:
    explicit Guard(M m = {}) : m_(m) {}
    M &memory() { return m_; }
    /// Once per tick, before the cars. A frame number that stands still (no draw at all) counts as every car missing its.
    void frame(uint64_t base) {
        uint32_t now = 0;
        base_ = base;
        ready_ = !off_ && m_.read(base + drawFrameRva, &now, 4);
        still_ = now == frame_ ? std::min(still_ + 1, 1000u) : 0u;
        frame_ = now;
    }
    /// One car this tick; `tell(Case, const Found &)` for the log.
    template <class F> void car(uint64_t a, uint64_t b, F &&tell) {
        if (!ready_ || off_) return;
        uint64_t draw = 0;
        if (!drawData(a, b, draw)) return;
        uint32_t drawn = 0;
        uint16_t state = 0;
        uint8_t pending = 0;
        if (!m_.read(draw + stateOffset, &state, 2) || !m_.read(draw + drawnOffset, &drawn, 4) || !m_.read(draw + pendingOffset, &pending, 1))
            return;
        const uint32_t missed = frame_ - drawn;
        const auto it = std::find_if(waiting_.begin(), waiting_.end(), [&](const Waiting &w) { return w.a == a && w.b == b; });
        if (it != waiting_.end()) {  // rebuilt on its next draw: until then, look whether it would have crashed
            if (it->draw != draw || state != rebuild) waiting_.erase(it);
            else if (!it->told && ++it->ticks % 30 == 0) {
                Found f{a, b, missed, state};
                if (stale(draw, f)) it->told = true, tell(Case::saved, f);
            }
            if (state == rebuild) return;
        }
        if (!(state & built) || (state & notBuilt) || !((state & dropAsked) || (pending & dropPending))) return;
        if (missed < 2 && still_ < 3) return;  // drawn: it drops the part by itself
        if (!m_.swap16(draw + stateOffset, state, rebuild)) { off_ = true; return; }
        if (waiting_.size() >= mostWaiting) waiting_.erase(waiting_.begin());
        waiting_.push_back({a, b, draw});
        ++rebuilds_;
        tell(Case::rebuilt, Found{a, b, missed, state});
    }
    unsigned rebuilds() const { return rebuilds_; }
    bool off() const { return off_; }  ///< a write faulted: the guard leaves the game alone from then on

private:
    static constexpr size_t mostWaiting = 128;
    struct Waiting {
        uint64_t a{}, b{}, draw{};
        unsigned ticks{};
        bool told{};
    };
    /// The draw data of a car reference: only when every link says so (a car, its draw data, and that data's own car).
    bool drawData(uint64_t a, uint64_t b, uint64_t &draw) {
        uint64_t entity = 0, vt = 0, owner = 0;
        uint8_t kind = 0;
        return a && m_.resolve(a, b, entity) && entity && m_.read(entity, &vt, 8) && vt == base_ + vehicleVt &&
               m_.read(entity + kindOffset, &kind, 1) && kind == vehicleKind && m_.read(entity + drawOffset, &draw, 8) && draw &&
               !(draw & 7) && m_.read(draw, &vt, 8) && vt == base_ + drawVt && m_.read(draw + ownerOffset, &owner, 8) && owner == entity;
    }
    /// The drawn parts whose slot and item are on the car again while their record is another one: what the game would have
    /// kept and followed. For the log only, nothing is decided by it.
    bool stale(uint64_t draw, Found &f) {
        uint64_t table = 0, entries = 0, groups = 0;
        uint32_t count = 0, groupCount = 0;
        if (!m_.read(draw + tableOffset, &table, 8) || !table || !m_.read(table + 0x0C, &count, 4) || count > 256 ||
            !m_.read(table + 0x10, &entries, 8) || !m_.read(draw + groupsOffset, &groupCount, 4) || groupCount > 64 ||
            !m_.read(draw + groupsOffset + 4, &groups, 8))
            return false;
        struct Part { uint32_t slot, item; uint64_t record; };
        std::vector<Part> on;
        for (uint32_t i = 0; i < count; ++i) {
            uint64_t entry = 0;
            Part p{};
            uint8_t flags = 0;
            if (!m_.read(entries + 8ull * i, &entry, 8) || !entry || !m_.read(entry + 0x80, &p.slot, 4) || !m_.read(entry + 0x84, &p.item, 4) ||
                !m_.read(entry + 0x98, &flags, 1) || (flags & 4) || !m_.read(entry, &p.record, 8))
                continue;
            on.push_back(p);
        }
        for (uint32_t g = 0; g < groupCount; ++g) {
            uint64_t group = 0;
            uint32_t items = 0;
            if (!m_.read(groups + 8ull * g, &group, 8) || !group || !m_.read(group + 0x14, &items, 4) || items > 16) continue;
            for (uint32_t i = 0; i < items; ++i) {
                uint64_t item = 0, record = 0;
                uint32_t slot = 0, id = 0;
                if (!m_.read(group + 0x18 + 8ull * i, &item, 8) || !item || !m_.read(item + 0x48, &slot, 4) || !m_.read(item + 0x4C, &id, 4) ||
                    !m_.read(item + 0x70, &record, 8) || !record)
                    continue;
                ++f.of;
                bool same = false, other = false;
                for (const auto &p : on)
                    if (p.slot == slot && p.item == id) (p.record + 8 == record ? same : other) = true;
                if (other && !same) ++f.stale;
            }
        }
        return f.stale != 0;
    }
    M m_;
    uint64_t base_{};
    uint32_t frame_{};
    unsigned still_{}, rebuilds_{};
    bool ready_{}, off_{};
    std::vector<Waiting> waiting_;
};
}  // namespace sixm::larp::car_parts

#if defined(_WIN32) && defined(_MSC_VER)
#include <intrin.h>
#include <windows.h>
namespace sixm::larp::car_parts {
/// The running game: every read, call and write under SEH (no C++ objects with destructors in these frames).
struct Image {
    uint64_t base{};
    bool read(uint64_t from, void *to, size_t n) const noexcept {
        if (from < 0x10000) return false;
        __try { std::memcpy(to, reinterpret_cast<const void *>(from), n); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    bool resolve(uint64_t a, uint64_t b, uint64_t &entity) const noexcept {
        alignas(16) uint64_t ref[2] = {a, b};
        __try { entity = reinterpret_cast<uint64_t(__fastcall *)(const void *)>(base + resolveRva)(ref); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { entity = 0; return false; }
    }
    bool swap16(uint64_t at, uint16_t was, uint16_t to) const noexcept {
        __try { _InterlockedCompareExchange16(reinterpret_cast<volatile short *>(at), short(to), short(was)); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
};
}  // namespace sixm::larp::car_parts
#endif
