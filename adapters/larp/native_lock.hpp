#pragma once
// The game's lock around script natives, and what a faulted native leaves of it (freeze of 2026-12-24).
//
// Many native stubs of GTA VI 1.0.2.1 are `lock(global); body(); unlock(global)`, all with the same global (RVA
// 0x0AAD44E0; the lock is 0x4B40, recursive, owned by the game's own thread number at TLS+0x1454; the unlock 0x04D9DAB0).
// GET_CLOSEST_OBJECT_OF_TYPE (stub 0x04C132F0) is one of them. Its body faulted, ViceHook caught the fault and unwound
// past the unlock: the lock stayed with the module's script fiber for good. The game's own script thread then waited for
// it in the next such native (play.log: thread 37108 at 0x03CD91FE, the return of `call 0x4B40` with the same global),
// the main thread waited for the scripts, no frame was begun, and the port's watchdog ended the game 30 s later.
//
// So after a faulted native, and at the end of every pass of the module as a net under that, the levels the module's
// thread took since the start of the pass are given back, with the game's own unlock, so waiters are woken. The lock
// is recursive: what the thread held when the pass began (depth at +0x10) is kept. The module never takes a level of
// its own between two natives, so anything above the pass's start is a leak.
// Bound to the build: PE stamp, image size, the first bytes of lock, unlock and the stub, and the stub's own reference
// to the global. Anything else: nothing is read or called, said once in the log.
// Pure: tests/native_lock_tests.cpp.
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sixm::larp::native_lock {
inline constexpr std::uint32_t gameBuild = 1794606036u, imageSize = 0x0B06D000u;  // Xbox Series 1.0.2.1
inline constexpr std::uint64_t lockRva = 0x0AAD44E0, acquireRva = 0x00004B40, unlockRva = 0x04D9DAB0, stubRva = 0x04C132F0;
inline constexpr std::uint64_t threadNumberTls = 0x1454;  // dword in the game image's TLS block (index 0)
inline constexpr unsigned char acquireHead[16] = {0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x28, 0x8B, 0x69, 0x1C, 0x48};
inline constexpr unsigned char unlockHead[16] = {0x48, 0x8B, 0x01, 0xFF, 0x49, 0x10, 0x75, 0x2A, 0x49, 0xB8, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF};
// push rsi; push rdi; push rbx; sub rsp,50h; cmp dword [rcx+10h],0; mov rsi,rcx; js; lea rdi,[rip+disp32]
inline constexpr unsigned char stubHead[19] = {0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x50, 0x83, 0x79, 0x10, 0x00, 0x48, 0x89, 0xCE, 0x78, 0x5A, 0x48, 0x8D, 0x3D};
inline constexpr std::uint32_t nobody = 0xFFFFFFFFu;

/// The thread that owns the lock (its game thread number), `nobody` when it is free.
constexpr std::uint32_t ownerOf(std::uint64_t word) { return std::uint32_t(word >> 32); }

/// The lock's address in this game, 0 when it is not the build these addresses are from.
/// Memory M: bool read(uint64_t address, void *out, size_t n).
template <class M> std::uint64_t bind(const M &m, std::uint64_t base) {
    std::uint32_t pe = 0, stamp = 0, size = 0;
    std::int32_t disp = 0;
    unsigned char a[sizeof acquireHead]{}, u[sizeof unlockHead]{}, s[sizeof stubHead]{};
    if (!base || !m.read(base + 0x3C, &pe, 4) || pe < 0x40 || pe > 0x1000 || !m.read(base + pe + 8, &stamp, 4) ||
        !m.read(base + pe + 0x18 + 0x38, &size, 4) || stamp != gameBuild || size < imageSize ||
        !m.read(base + acquireRva, a, sizeof a) || std::memcmp(a, acquireHead, sizeof a) != 0 ||
        !m.read(base + unlockRva, u, sizeof u) || std::memcmp(u, unlockHead, sizeof u) != 0 ||
        !m.read(base + stubRva, s, sizeof s) || std::memcmp(s, stubHead, sizeof s) != 0 ||
        !m.read(base + stubRva + sizeof s, &disp, 4))
        return 0;
    // The stub's own `lea rdi, [rip + disp]` must name the same global.
    if (stubRva + sizeof s + 4 + std::int64_t(disp) != std::int64_t(lockRva)) return 0;
    return base + lockRva;
}

inline constexpr std::uint64_t depthOffset = 0x10;  // dword: 1 when the lock is taken, counted up for its owner, down by the unlock

/// The levels `me` holds: the lock's depth when `me` owns it, else 0. -1: the lock cannot be read.
/// Game G: bool word(uint64_t &out) reads the lock's first 8 bytes; bool depth(uint32_t &out) the dword at depthOffset.
template <class G> int held(G &&game, std::uint32_t me) {
    std::uint64_t word = 0;
    std::uint32_t depth = 0;
    if (!game.word(word)) return -1;
    if (me == nobody || ownerOf(word) != me) return 0;
    return game.depth(depth) ? int(depth) : -1;
}

/// After a faulted native: gives back the levels `me` holds above `keep` (what it held before the call, or at the start
/// of the pass), with the game's own unlock (G: bool unlock()). The lock is recursive: a level from outside the call
/// (an outer native, the game above the module's fiber) is never touched. Returns the levels given back (0: nothing
/// above `keep`), -1 when the lock could not be read or an unlock failed. Never more than `most` in one go.
template <class G> int release(G &&game, std::uint32_t me, int keep, int most = 8) {
    if (keep < 0) return 0;  // what it held before is not known: nothing is given back
    int levels = 0;
    for (; levels < most; ++levels) {
        const int now = held(game, me);
        if (now < 0) return -1;
        if (now <= keep) break;
        if (!game.unlock()) return -1;
    }
    return levels;
}
}  // namespace sixm::larp::native_lock
