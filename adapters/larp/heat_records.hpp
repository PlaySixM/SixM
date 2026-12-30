#pragma once
// SixM Online F8 menu > Player: Clear Heat and Clear Identification.
//
// A port of Kerosene's heat.cpp (MIT, Copyright (c) 2026 ACDevkit and the Kerosene contributors,
// https://github.com/ACDevkit/Kerosene; the research and record layout are Gamen0ut's, Kerosene pull request #62).
// No native ends GTA VI's police heat: it lives in police records in the game's memory. A record is recognised by
// its head, count pair, heat tier and tier tag; the tier set to 0 clears the heat, and the appearance, clothing
// and vehicle parts set to 0 clear what the police know about the player. Game build 1.0.2.1 only.
//
// Safety, as in Kerosene: only writable private memory below 8 GB is searched, in 64 KB guarded reads; a record is
// re-validated before each write, and every write is a compare-and-swap of the value just read, so memory the game
// has reused is never written. The search runs a few milliseconds per frame (Scanner::step).
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <utility>

namespace sixm::larp::heat {

constexpr std::uint32_t kTiers[6] = {0xDCE6E966u, 0xB846A9F9u, 0x79899614u, 0x622EEB4Eu, 0x5D81EFFBu, 0x9326A70Cu};
constexpr std::uint32_t kTierTag = 0x6B1418B5u;
constexpr std::size_t kPairOff = 0xC0, kTierOff = 0xD0, kRecordSize = 0xD8;
constexpr std::size_t kFaceFrom = 0x10, kFaceTo = 0x30, kOutfitFrom = 0x30, kOutfitTo = 0x3C, kCarFrom = 0x70, kCarTo = 0x78;
constexpr std::uintptr_t kScanFrom = 0x10000, kScanTo = 0x200000000ull;
constexpr std::size_t kChunk = 0x10000;
constexpr int kMaxHits = 64;

inline bool isTier(std::uint32_t v) {
    for (std::uint32_t t : kTiers) if (t == v) return true;
    return false;
}

// Guarded memory access (no C++ objects in these functions: SEH rules).
inline bool peek(std::uintptr_t src, void* dst, std::size_t n) {
    __try { std::memcpy(dst, reinterpret_cast<const void*>(src), n); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
inline bool swap32(std::uintptr_t at, std::uint32_t want, std::uint32_t put) {
    __try {
        return std::uint32_t(InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(at), LONG(put), LONG(want))) == want;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
inline int scanChunk(std::uintptr_t p, std::size_t len, std::uint32_t* hits, int maxHits) {
    int n = 0;
    __try {
        const std::uint32_t* d = reinterpret_cast<const std::uint32_t*>(p);
        for (std::size_t i = 0; i + 1 < len / 4 && n < maxHits; i += 2)
            if (d[i + 1] == kTierTag && isTier(d[i])) hits[n++] = std::uint32_t(i * 4);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    return n;
}
inline bool region(std::uintptr_t at, std::uintptr_t* end, bool* search) {
    MEMORY_BASIC_INFORMATION mi{};
    if (!VirtualQuery(reinterpret_cast<const void*>(at), &mi, sizeof mi)) return false;
    *end = reinterpret_cast<std::uintptr_t>(mi.BaseAddress) + mi.RegionSize;
    *search = mi.State == MEM_COMMIT && mi.Type == MEM_PRIVATE && (mi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)) &&
              !(mi.Protect & (PAGE_GUARD | PAGE_NOACCESS));
    return *end > at;
}
inline bool isRecord(std::uintptr_t r, std::uint32_t* tier = nullptr) {
    std::uint8_t b[kRecordSize];
    if (r < kScanFrom || !peek(r, b, sizeof b)) return false;
    std::uint32_t head[2], pair[2], t = 0, tag = 0;
    std::memcpy(head, b, 8);
    std::memcpy(pair, b + kPairOff, 8);
    std::memcpy(&t, b + kTierOff, 4);
    std::memcpy(&tag, b + kTierOff + 4, 4);
    if (head[1] != 1 || head[0] == 0 || head[0] > 255 || pair[1] == 0 || pair[1] > pair[0] || pair[0] > 255 ||
        tag != kTierTag || !isTier(t))
        return false;
    if (tier) *tier = t;
    return true;
}

enum class Mode { clearHeat, clearIdentification };

// One search at a time, resumed every frame until the memory below 8 GB has been covered.
class Scanner {
public:
    bool active() const { return active_; }
    void start(Mode mode) { active_ = true; mode_ = mode; at_ = kScanFrom; end_ = cur_ = 0; changed_ = 0; }
    int changed() const { return changed_; }
    // Searches for up to budgetMs; returns true once the search has finished. The budget is measured with
    // QueryPerformanceCounter: GetTickCount64 advances in 15.6 ms steps, so a "4 ms" budget on it ran up to 16 ms.
    bool step(double budgetMs) {
        if (!active_) return false;
        LARGE_INTEGER t0{}, f{}, t{};
        QueryPerformanceCounter(&t0);
        QueryPerformanceFrequency(&f);
        const LONGLONG limit = t0.QuadPart + LONGLONG(budgetMs * double(f.QuadPart) / 1000.0);
        std::uint32_t hits[kMaxHits];
        while (at_ < kScanTo) {
            if (cur_ < at_ || cur_ >= end_) {
                bool search = false;
                if (!region(at_, &end_, &search)) break;
                cur_ = search ? at_ : end_;
            }
            for (; cur_ < end_ && cur_ < kScanTo; cur_ += kChunk) {
                const std::size_t len = std::size_t((end_ - cur_) < kChunk ? (end_ - cur_) : kChunk);
                const int h = scanChunk(cur_, len, hits, kMaxHits);
                for (int k = 0; k < h; ++k) {
                    if (cur_ + hits[k] < kTierOff) continue;
                    apply(cur_ + hits[k] - kTierOff);
                }
                QueryPerformanceCounter(&t);
                if (t.QuadPart >= limit) { cur_ += kChunk; return false; }
            }
            at_ = end_;
        }
        active_ = false;
        return true;
    }
private:
    void apply(std::uintptr_t r) {
        std::uint32_t tier = 0;
        if (!isRecord(r, &tier)) return;
        if (mode_ == Mode::clearHeat) {
            if (swap32(r + kTierOff, tier, 0)) ++changed_;
            return;
        }
        bool any = false;
        for (auto [from, to] : {std::pair{kFaceFrom, kFaceTo}, std::pair{kOutfitFrom, kOutfitTo}, std::pair{kCarFrom, kCarTo}})
            for (std::size_t off = from; off < to; off += 4) {
                std::uint32_t cur = 0;
                if (peek(r + off, &cur, 4) && cur && swap32(r + off, cur, 0)) any = true;
            }
        if (any) ++changed_;
    }
    bool active_{};
    Mode mode_{};
    std::uintptr_t at_{}, end_{}, cur_{};
    int changed_{};
};

}  // namespace sixm::larp::heat
