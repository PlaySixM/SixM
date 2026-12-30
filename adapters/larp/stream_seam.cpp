// SixM stream seam, live part (stream_seam.hpp). Ported from VISE (MIT, Copyright (c) 2026 letilav0): the
// RegisterStreamingFile hook, its trampoline with unwind data, the RawStreamer / fiCollection / streaming module calls
// (plugins/vise-vfs/src/stream_hook.cpp), near allocation and the patch under suspended threads
// (core/src/hook_memory.cpp, core/src/thread_suspend.cpp). The addresses are VISE's, verified by VISE on 1.0.2.1.
#include "stream_seam.hpp"
#include "../../shared/rage_key.hpp"
#include "../../shared/stream_process.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#include <tlhelp32.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <mutex>
#include <span>
#include <thread>

namespace sixm::larp::stream {
namespace fs = std::filesystem;

const char *installResultName(InstallResult r) {
    switch (r) {
    case InstallResult::installed: return "installed";
    case InstallResult::alreadyInstalled: return "already_installed";
    case InstallResult::gameNotFound: return "game_not_found";
    case InstallResult::streamerNotReady: return "streamer_not_ready";
    case InstallResult::prologueMismatch: return "prologue_mismatch";
    case InstallResult::otherOwner: return "other_owner";
    case InstallResult::allocFailed: return "alloc_failed";
    case InstallResult::protectFailed: return "protect_failed";
    case InstallResult::busy: return "busy";
    case InstallResult::unsupported: return "unsupported";
    }
    return "unknown";
}

fs::path sessionFolder(unsigned long pid) {
    return sixm::stream::processFolder(pid);
}

namespace {

// ---- GTA VI 1.0.2.1 (game_scarlett_master.exe), VISE stream_hook.cpp -------------------------------------------------
constexpr DWORD scarlettImageSize = 0x0B06D000u;
constexpr DWORD scarlettTimestamp = 0x6AF783D4u;
constexpr uintptr_t rvaRawStreamerInstancePtr = 0x07BC7FC0u;
constexpr uintptr_t rvaRawStreamerVtable = 0x0631CDD0u;
constexpr uintptr_t rvaRawIsResource = 0x000F63B0u;
constexpr uintptr_t rvaRawGetResourceInfo = 0x02A89A40u;
constexpr uintptr_t rvaPackIsResource = 0x05523DB0u;
constexpr uintptr_t rvaPackGetResourceInfo = 0x04EFCA60u;
constexpr uintptr_t rvaFiCollectionRegistryPtr = 0x098D4B30u;
constexpr uintptr_t rvaGetCollection = 0x04EFC9F0u;
constexpr uintptr_t rvaRegisterStreamingFile = 0x0258E220u;
constexpr uintptr_t rvaGetStreamingModuleByTypeId = 0x055AEC90u;
constexpr uintptr_t rvaMakeStrIndex = 0x04D9EDB0u;
constexpr uintptr_t rvaIsLoaded = 0x04E51F40u;
constexpr uintptr_t rvaSetObjectHandle = 0x05561790u;
constexpr uintptr_t rvaSetResourceFlag = 0x055AEC40u;
constexpr uintptr_t rvaMapTypesStore = 0x07C21AC8u;
constexpr uintptr_t rvaMapTypesVtable = 0x061D0ED0u;
// The store's constructor writes the one above, and its initializer then this one over it: the live store has this (VISE e8d2627).
constexpr uintptr_t rvaMapTypesVtableLive = 0x061CEEA0u;
constexpr uintptr_t rvaStreamingManagerPtr = 0x0764B240u;
constexpr uintptr_t rvaGetModuleSlot = 0x04DA24A0u;
constexpr uintptr_t rvaRequestPermanentMapTypes = 0x01A24810u;
constexpr uintptr_t rvaGetObjectHandle = 0x04E701F0u, rvaDependencyReadCall = 0x0528F310u, rvaRegisterDependencies = 0x0518C3E0u;  // VISE e8d2627

constexpr std::size_t vtGetEntryIndex = 0x2A8u, vtGetHash32 = 0x2B0u, vtGetHash64 = 0x2B8u, vtGetFileTypeId = 0x2C0u,
                      vtIsResource = 0x308u, vtGetResourceInfo = 0x318u;
constexpr std::size_t rawStreamerProbeSlots = 100u;
constexpr std::size_t modBaseIndex = 0x08u, modPoolId = 0x0Cu, modVtFindSlot = 0x10u, modVtUsesHash64 = 0xC8u;

// push r15; push r14; push r13; push r12; push rsi; push rdi; push rbp; push rbx; sub rsp, 0x48 (no RIP-relative bytes)
constexpr std::array<uint8_t, 16> expectedPrologue = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54,
                                                      0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x48};
constexpr std::size_t jumpSize = 5, movedPrologue = 6;  // three whole push instructions

struct LookupKey {
    uint32_t kind, pad;  // 3 hash32, 4 hash64
    uint64_t hash;
};
static_assert(sizeof(LookupKey) == 16);
struct MapTypesLookup {
    uintptr_t table = 0;
    uint32_t capacity = 0, slot = 0;
    uint8_t inserted = 0xFF;
};
static_assert(offsetof(MapTypesLookup, inserted) == 0x10);

using GetEntryIndexFn = uint16_t (*)(void *self, const char *filename);
using GetHash32Fn = uint32_t (*)(void *self, uint32_t handle);
using GetHash64Fn = uint64_t (*)(void *self, uint32_t handle);
using GetFileTypeIdFn = uint32_t (*)(void *self, uint32_t handle);
using IsResourceFn = uint8_t (*)(void *self, uint32_t handle);
using GetResourceInfoFn = void *(*)(void *self, uint32_t *out, uint32_t handle);
using GetCollectionFn = void *(*)(void *registry, uint32_t handle);
using RegisterFn = uint32_t *(*)(uint32_t *outStrIndex, uint32_t handle);
using GetModuleFn = void *(*)(uint32_t typeId);
using UsesHash64Fn = uint8_t (*)(void *mod);
using FindSlotFn = void (*)(void *mod, uint32_t *outLocal, const LookupKey *key);
using MakeStrIndexFn = uint32_t *(*)(uint32_t baseIndex, uint32_t *out, uint32_t local);
using IsLoadedFn = uint8_t (*)(uint32_t strIndex);
using SetObjectHandleFn = void (*)(uint32_t *strIndex, uint32_t handle);
using SetResourceFlagFn = void (*)(uint32_t strIndex, uint8_t isResource);
using GetModuleSlotFn = uint8_t *(*)(void *mod, uint32_t local);
using RequestPermanentMapTypesFn = void (*)(MapTypesLookup *, const uint32_t *storeIndex, const uint32_t *streamIndex, const uint16_t *flags);

template <class Fn> Fn toFn(uintptr_t a) {
    Fn f = nullptr;
    std::memcpy(&f, &a, sizeof f);
    return f;
}

// ---- guarded reads ---------------------------------------------------------------------------------------------------
bool readable(uintptr_t addr, size_t n) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (!addr || !VirtualQuery(reinterpret_cast<const void *>(addr), &mbi, sizeof mbi)) return false;
    const auto base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
    return mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) && addr + n <= base + mbi.RegionSize;
}
// Remembered readable regions: VirtualQuery per read stalled VISE's first loading screen for minutes (readable_regions.hpp).
struct Region {
    uintptr_t base = 0, end = 0;
    ULONGLONG at = 0;
};
std::mutex regionsMutex;
std::array<Region, 16> regions{};
std::size_t nextRegion = 0;
bool knownReadable(uintptr_t addr, size_t n) {
    const auto now = GetTickCount64();
    {
        std::lock_guard lock(regionsMutex);
        for (const auto &r : regions)
            if (r.end && addr >= r.base && addr + n <= r.end && now - r.at < 1000) return true;
    }
    MEMORY_BASIC_INFORMATION mbi{};
    if (!addr || !VirtualQuery(reinterpret_cast<const void *>(addr), &mbi, sizeof mbi)) return false;
    const auto base = reinterpret_cast<uintptr_t>(mbi.BaseAddress), end = base + mbi.RegionSize;
    if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) || addr < base || addr + n > end) return false;
    std::lock_guard lock(regionsMutex);
    regions[nextRegion] = {base, end, now};
    nextRegion = (nextRegion + 1) % regions.size();
    return true;
}
void forgetRegions() {
    std::lock_guard lock(regionsMutex);
    regions = {};
}
bool safeRead(uintptr_t addr, void *dst, size_t n) {
    if (!knownReadable(addr, n)) return false;
    __try {
        std::memcpy(dst, reinterpret_cast<const void *>(addr), n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        forgetRegions();
        return false;
    }
}
bool safePtr(uintptr_t addr, uintptr_t &out) {
    out = 0;
    return safeRead(addr, &out, sizeof out);
}
template <class Fn> Fn slotFn(uintptr_t vtable, size_t offset) {
    uintptr_t a = 0;
    return safePtr(vtable + offset, a) ? toFn<Fn>(a) : nullptr;
}

bool scarlettAt(uintptr_t base) {
    IMAGE_DOS_HEADER dos{};
    if (!safeRead(base, &dos, sizeof dos) || dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0 || dos.e_lfanew > 0x4000) return false;
    IMAGE_NT_HEADERS64 nt{};
    if (!safeRead(base + static_cast<uintptr_t>(dos.e_lfanew), &nt, sizeof nt)) return false;
    return nt.Signature == IMAGE_NT_SIGNATURE && nt.OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC &&
           nt.OptionalHeader.SizeOfImage >= scarlettImageSize && nt.FileHeader.TimeDateStamp == scarlettTimestamp;
}
uintptr_t gameBase() {
    static std::atomic<uintptr_t> cached{0};
    if (const auto c = cached.load(); c && scarlettAt(c)) return c;
    if (scarlettAt(0x140000000ull)) return cached = 0x140000000ull, 0x140000000ull;
    for (uintptr_t cursor = 0x10000; cursor < 0x00007FFFFFFF0000ull;) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (!VirtualQuery(reinterpret_cast<const void *>(cursor), &mbi, sizeof mbi)) break;
        const auto base = reinterpret_cast<uintptr_t>(mbi.BaseAddress), next = base + mbi.RegionSize;
        if (next <= cursor) break;
        if (mbi.State == MEM_COMMIT && reinterpret_cast<uintptr_t>(mbi.AllocationBase) == base && !(mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) &&
            scarlettAt(base))
            return cached = base, base;
        cursor = next;
    }
    return 0;
}

bool rawStreamer(uintptr_t base, void *&instance, uintptr_t &vtable) {
    instance = nullptr, vtable = 0;
    uintptr_t inst = 0, vt = 0;
    if (!base || !safePtr(base + rvaRawStreamerInstancePtr, inst) || !inst) return false;
    if (!safePtr(inst, vt) || vt != base + rvaRawStreamerVtable) return false;
    std::array<uintptr_t, rawStreamerProbeSlots> probe{};
    if (!safeRead(vt, probe.data(), sizeof probe)) return false;
    instance = reinterpret_cast<void *>(inst), vtable = vt;
    return true;
}

// ---- code patching (VISE hook_memory.cpp, thread_suspend.cpp) --------------------------------------------------------
void *allocNear(uintptr_t target, size_t size) {
    constexpr uintptr_t nearRange = 0x7FF00000u;
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    const uintptr_t gran = std::max<uintptr_t>(si.dwAllocationGranularity, 4096u);
    const auto appMin = reinterpret_cast<uintptr_t>(si.lpMinimumApplicationAddress), appMax = reinterpret_cast<uintptr_t>(si.lpMaximumApplicationAddress);
    const uintptr_t lo = std::max<uintptr_t>(target > nearRange ? target - nearRange : 0, (appMin + gran - 1) / gran * gran);
    const uintptr_t hi = std::min<uintptr_t>(target + nearRange, appMax);
    auto tryAt = [&](uintptr_t a) -> void * {
        MEMORY_BASIC_INFORMATION mbi{};
        if (!VirtualQuery(reinterpret_cast<void *>(a), &mbi, sizeof mbi) || mbi.State != MEM_FREE || mbi.RegionSize < size) return nullptr;
        return VirtualAlloc(reinterpret_cast<void *>(a), size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    };
    for (uintptr_t a = target / gran * gran; a >= lo + gran;) {
        a -= gran;
        if (void *p = tryAt(a)) return p;
    }
    for (uintptr_t a = (target + gran - 1) / gran * gran; a + size <= hi; a += gran)
        if (void *p = tryAt(a)) return p;
    return nullptr;
}

bool rel32(uintptr_t end, uintptr_t target, int32_t &out) {
    const auto delta = static_cast<int64_t>(target) - static_cast<int64_t>(end);
    if (delta < INT32_MIN || delta > INT32_MAX) return false;
    out = static_cast<int32_t>(delta);
    return true;
}
void absJump(uint8_t *dst, uintptr_t to) {  // FF 25 00000000 <u64>: jmp [rip]
    dst[0] = 0xFF, dst[1] = 0x25, dst[2] = dst[3] = dst[4] = dst[5] = 0;
    std::memcpy(dst + 6, &to, 8);
}

// Every other thread of the process suspended, outside the bytes being changed. Shares VISE's lock name, so a VISE
// core patching at the same moment waits its turn.
class Suspended {
  public:
    ~Suspended() { resume(); }
    bool suspend() {
        const DWORD pid = GetCurrentProcessId(), self = GetCurrentThreadId();
        wchar_t name[] = L"Local\\VISE.HookPatch.00000000";
        constexpr wchar_t hex[] = L"0123456789ABCDEF";
        DWORD p = pid;
        for (std::size_t i = std::size(name) - 2; p; --i, p >>= 4) name[i] = hex[p & 0xF];
        lock_ = CreateMutexW(nullptr, FALSE, name);
        if (!lock_) return false;
        const DWORD w = WaitForSingleObject(lock_, 2000);
        if (w != WAIT_OBJECT_0 && w != WAIT_ABANDONED) {
            CloseHandle(lock_);
            lock_ = nullptr;
            return false;
        }
        for (int pass = 0; pass < 8; ++pass) {
            const std::size_t before = count_;
            HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
            if (snap == INVALID_HANDLE_VALUE) break;
            THREADENTRY32 e{};
            e.dwSize = sizeof e;
            bool ok = Thread32First(snap, &e) != FALSE;
            while (ok) {
                if (e.th32OwnerProcessID == pid && e.th32ThreadID != self) {
                    const bool known = std::any_of(threads_.begin(), threads_.begin() + count_, [&](const auto &t) { return t.first == e.th32ThreadID; });
                    if (!known && (count_ == threads_.size() || !suspendOne(pid, e.th32ThreadID))) {
                        ok = false;
                        break;
                    }
                }
                e.dwSize = sizeof e;
                SetLastError(ERROR_SUCCESS);
                if (!Thread32Next(snap, &e)) {
                    ok = GetLastError() == ERROR_NO_MORE_FILES;
                    break;
                }
            }
            CloseHandle(snap);
            if (!ok) break;
            if (count_ == before) return true;
        }
        resume();
        return false;
    }
    bool anyInside(uintptr_t lo, uintptr_t hi) const {
        for (std::size_t i = 0; i < count_; ++i) {
            CONTEXT c{};
            c.ContextFlags = CONTEXT_CONTROL;
            if (!GetThreadContext(threads_[i].second, &c)) {
                if (WaitForSingleObject(threads_[i].second, 0) == WAIT_OBJECT_0) continue;
                return true;
            }
            if (c.Rip > lo && c.Rip < hi) return true;
        }
        return false;
    }
    void resume() {
        for (std::size_t i = 0; i < count_; ++i) ResumeThread(threads_[i].second), CloseHandle(threads_[i].second);
        count_ = 0;
        if (lock_) ReleaseMutex(lock_), CloseHandle(lock_), lock_ = nullptr;
    }

  private:
    bool suspendOne(DWORD pid, DWORD id) {
        HANDLE t = OpenThread(SYNCHRONIZE | THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_LIMITED_INFORMATION, FALSE, id);
        if (!t) return GetLastError() == ERROR_INVALID_PARAMETER;
        const DWORD owner = GetProcessIdOfThread(t);
        if (owner != pid) {
            CloseHandle(t);
            return owner != 0;
        }
        if (SuspendThread(t) != static_cast<DWORD>(-1)) {
            threads_[count_++] = {id, t};
            CONTEXT c{};
            c.ContextFlags = CONTEXT_CONTROL;
            return GetThreadContext(t, &c) != 0 || WaitForSingleObject(t, 0) == WAIT_OBJECT_0;
        }
        const bool exited = WaitForSingleObject(t, 0) == WAIT_OBJECT_0;
        CloseHandle(t);
        return exited;
    }
    std::array<std::pair<DWORD, HANDLE>, 2048> threads_{};
    std::size_t count_ = 0;
    HANDLE lock_ = nullptr;
};

// Writes `replacement` over `expected` at `site` with other threads suspended and none inside. The 5-byte jump lies in
// one aligned 8-byte word or spans two (two compare-exchanges, atomic for the suspended threads).
const char *patch(uint8_t *site, std::span<const uint8_t> expected, std::span<const uint8_t> replacement, std::atomic<void *> *published,
                  void *value) {
    const auto start = reinterpret_cast<uintptr_t>(site), end = start + replacement.size();
    for (int attempt = 0; attempt < 50; ++attempt) {
        Suspended others;
        if (!others.suspend()) return "the game's threads could not be suspended for the patch";
        if (others.anyInside(start, end)) {
            others.resume();
            Sleep(1);
            continue;
        }
        if (std::memcmp(site, expected.data(), expected.size()) != 0) return "the hooked function's first bytes changed";
        void *previous = published ? published->exchange(value) : nullptr;
        DWORD old = 0;
        const uintptr_t word = start & ~uintptr_t(7);
        if (!VirtualProtect(reinterpret_cast<void *>(word), 16, PAGE_EXECUTE_READWRITE, &old)) {
            if (published) published->store(previous);
            return "the hooked function could not be made writable";
        }
        uint64_t w0 = *reinterpret_cast<volatile uint64_t *>(word), w1 = *reinterpret_cast<volatile uint64_t *>(word + 8);
        uint8_t bytes[16];
        std::memcpy(bytes, &w0, 8), std::memcpy(bytes + 8, &w1, 8);
        std::memcpy(bytes + (start - word), replacement.data(), replacement.size());
        uint64_t d0, d1;
        std::memcpy(&d0, bytes, 8), std::memcpy(&d1, bytes + 8, 8);
        bool ok = InterlockedCompareExchange64(reinterpret_cast<volatile LONG64 *>(word), static_cast<LONG64>(d0), static_cast<LONG64>(w0)) ==
                  static_cast<LONG64>(w0);
        if (ok && d1 != w1)
            ok = InterlockedCompareExchange64(reinterpret_cast<volatile LONG64 *>(word + 8), static_cast<LONG64>(d1), static_cast<LONG64>(w1)) ==
                 static_cast<LONG64>(w1);
        DWORD dummy = 0;
        VirtualProtect(reinterpret_cast<void *>(word), 16, old, &dummy);
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void *>(word), 16);
        if (!ok) {
            if (published) published->store(previous);
            return "the hooked function changed while patching";
        }
        return nullptr;
    }
    return "a game thread stayed inside the patched bytes";
}

// The trampoline: the first three pushes of the original, then a jump back past them; with unwind data for those
// pushes so an exception unwinding through it finds its frame (VISE StreamTrampoline).
struct Trampoline {
    RUNTIME_FUNCTION function;
    std::array<uint8_t, 12> unwind;
    std::array<uint8_t, 32> original;
    std::array<uint8_t, 16> relay;
};
static_assert(offsetof(Trampoline, unwind) % 4 == 0);

// ---- the hook's shared state (the detour is a plain function) --------------------------------------------------------
struct HookState {
    SRWLOCK admission = SRWLOCK_INIT;
    std::atomic<bool> installed{false};
    std::atomic<uint32_t> inFlight{0};
    std::atomic<void *> trampoline{nullptr};
    uint8_t *patchAddress = nullptr;
    std::array<uint8_t, jumpSize> jump{};
    Router *router = nullptr;
    // P0 probe: the first files the game registers.
    std::atomic<bool> probe{false};
    std::atomic<uint32_t> probeLogged{0};
    std::function<void(const std::string &)> log;
    std::mutex logMutex;
    std::map<uint32_t, uint32_t> typeCounts;
};
HookState hook;

class Call {
  public:
    Call() {
        AcquireSRWLockShared(&hook.admission);
        original_ = hook.trampoline.load(std::memory_order_acquire);
        admitted_ = hook.installed.load(std::memory_order_relaxed) && hook.router;
        if (admitted_) hook.inFlight.fetch_add(1);
        ReleaseSRWLockShared(&hook.admission);
    }
    ~Call() {
        if (admitted_) hook.inFlight.fetch_sub(1);
    }
    explicit operator bool() const { return admitted_; }
    RegisterFn original() const { return toFn<RegisterFn>(reinterpret_cast<uintptr_t>(original_)); }

  private:
    void *original_ = nullptr;
    bool admitted_ = false;
};

// ---- a model's textures (VISE e8d2627, for the case of a new name) ---------------------------------------------------
// The textures a drawable names are in texture packs, and which ones it needs is written in the game's archive beside the
// drawable, not in it. A loose file has no such entry, so the game loads none of them and draws the model flat, without its
// own picture too. A new model here is made of a stock one (client/stream_donors.hpp): it is marked as having textures,
// and when the game reads which, the answer is the stock one's.
using GetObjectHandleFn = void (*)(uint32_t *out, uint32_t strIndex);
using RegisterDependenciesFn = void (*)(uint32_t strIndex, uint32_t handle, void *collection);
constexpr std::string_view donorModel = "prop_am_camera_action_01a";
constexpr uint32_t drawableFileType = 2, donorHash32 = 0xFC6736B0u;  // joaat of donorModel
constexpr std::array<uint8_t, 5> expectedDependencyCall = {0xE8, 0xDB, 0x0E, 0xBE, 0xFF};
struct Textures {
    std::atomic<GetObjectHandleFn> original{nullptr};
    std::mutex mutex;
    std::vector<std::pair<uint32_t, uint32_t>> waiting;  ///< streaming index, raw handle: the stock file is not mounted yet
    bool tried = false, on = false;
    unsigned asked = 0;
};
Textures textures;
std::array<std::atomic<uint64_t>, 0xFFFF> stockHandles{};  ///< by raw handle: our streaming index << 32 | the stock file's handle

void dependencyHandle(uint32_t *out, uint32_t strIndex) {
    const auto original = textures.original.load(std::memory_order_acquire);
    original(out, strIndex);
    if (!out || *out >= stockHandles.size()) return;
    const uint64_t kept = stockHandles[*out].load(std::memory_order_acquire);
    if (kept && uint32_t(kept >> 32) == strIndex) *out = uint32_t(kept);
}
const char *watchDependencies(uintptr_t base) {
    const uintptr_t site = base + rvaDependencyReadCall;
    std::array<uint8_t, 5> seen{};
    if (!safeRead(site, seen.data(), seen.size()) || seen != expectedDependencyCall) return "the call is not 1.0.2.1's (or another mod has it)";
    auto *relay = static_cast<uint8_t *>(allocNear(site, 4096));
    if (!relay) return "no memory near the game";
    absJump(relay, reinterpret_cast<uintptr_t>(&dependencyHandle));
    DWORD old = 0;
    int32_t displacement = 0;
    if (!VirtualProtect(relay, 4096, PAGE_EXECUTE_READ, &old) || !rel32(site + 5, reinterpret_cast<uintptr_t>(relay), displacement)) return "the relay cannot be used";
    FlushInstructionCache(GetCurrentProcess(), relay, 4096);
    HMODULE self = nullptr;  // the game keeps the relay: this module stays
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(&dependencyHandle), &self);
    textures.original = toFn<GetObjectHandleFn>(base + rvaGetObjectHandle);
    std::array<uint8_t, 5> call{0xE8};
    std::memcpy(call.data() + 1, &displacement, 4);
    return patch(reinterpret_cast<uint8_t *>(site), expectedDependencyCall, call, nullptr, nullptr);
}

// ---- the live backend (VISE seh_* helpers) ---------------------------------------------------------------------------
class LiveBackend final : public Backend {
  public:
    uintptr_t base = 0;
    RegisterFn original = nullptr;  // the trampoline, set when installed

    std::uint16_t bindRawFile(const std::string &path, AssetMeta &meta) override {
        meta = {};
        void *streamer = nullptr;
        uintptr_t vt = 0;
        if (!rawStreamer(base, streamer, vt)) return invalidRawEntry;
        const auto entryIndex = slotFn<GetEntryIndexFn>(vt, vtGetEntryIndex);
        const auto h32 = slotFn<GetHash32Fn>(vt, vtGetHash32);
        const auto h64 = slotFn<GetHash64Fn>(vt, vtGetHash64);
        const auto type = slotFn<GetFileTypeIdFn>(vt, vtGetFileTypeId);
        const auto rsc = slotFn<IsResourceFn>(vt, vtIsResource);
        if (!entryIndex || !h32 || !h64 || !type || !rsc) return invalidRawEntry;
        return bind(streamer, entryIndex, h32, h64, type, rsc, path.c_str(), meta);
    }
    bool queryCollectionAsset(std::uint32_t handle, AssetMeta &meta, bool readVersion) override {
        meta = {};
        uintptr_t registry = 0;
        if (!safePtr(base + rvaFiCollectionRegistryPtr, registry) || !registry) return false;
        return query(registry, handle, meta, readVersion);
    }
    bool registerStreamingFile(std::uint32_t handle, std::uint32_t &strIndex) override {
        strIndex = invalidStrIndex;
        if (!original || !callRegister(original, handle, strIndex)) return false;
        AssetMeta meta;
        if (strIndex != invalidStrIndex && handle < stockHandles.size() && queryCollectionAsset(handle, meta, false) && meta.fileType == drawableFileType) {
            std::lock_guard lock(textures.mutex);
            textures.waiting.emplace_back(strIndex, handle);
        }
        return true;
    }
    /// Gives the models that wait for it the stock one's textures; a line for the log when something was done.
    std::string giveTextures() {
        std::lock_guard lock(textures.mutex);
        if (textures.waiting.empty()) return {};
        const uint64_t key = sixm::rage::key64(donorModel);
        uint32_t local = invalidLocalSlot, stock = invalidStrIndex, handle = invalidStrIndex;
        if (!findSlot(drawableFileType, donorHash32, key, local, stock) || local == invalidLocalSlot || !handleOf(stock, handle) || (handle >> 16) == 0)
            return ++textures.asked == 200 ? "SixM stream: the stock model our models are made of is not in the game yet" : std::string();
        if (!textures.tried) {
            textures.tried = true;
            const char *why = watchDependencies(base);
            textures.on = !why;
            if (why) {
                textures.waiting.clear();
                return std::string("SixM stream: our models stay without their pictures: ") + why;
            }
        }
        std::size_t given = 0;
        const std::size_t all = textures.waiting.size();
        for (const auto &[index, raw] : textures.waiting) {
            if (!textures.on) break;
            stockHandles[raw].store(uint64_t(index) << 32 | handle, std::memory_order_release);
            given += markDependencies(index, handle);
        }
        textures.waiting.clear();
        char line[160];
        std::snprintf(line, sizeof line, "SixM stream: %zu of %zu models have the textures of the stock one (handle 0x%08X)", given, all, handle);
        return line;
    }
    bool findExistingSlot(std::uint32_t fileType, std::uint32_t hash32, std::uint64_t hash64, std::uint32_t &localIndex,
                          std::uint32_t &strIndex) override {
        localIndex = invalidLocalSlot, strIndex = invalidStrIndex;
        return findSlot(fileType, hash32, hash64, localIndex, strIndex);
    }
    bool isLoaded(std::uint32_t strIndex) override {
        bool loaded = true;  // fail closed
        checkLoaded(strIndex, loaded);
        return loaded;
    }
    bool replaceObjectHandle(std::uint32_t strIndex, std::uint32_t rawHandle, bool isResource) override {
        return replaceHandle(strIndex, rawHandle, isResource ? 1 : 0);
    }
    MapTypesResult requestMapTypes(std::uint32_t strIndex) override { return requestTypes(strIndex); }

  private:
    // The SEH frames hold no C++ objects with destructors (MSVC __try).
    bool handleOf(uint32_t strIndex, uint32_t &handle) {
        __try {
            uint32_t h = invalidStrIndex;
            toFn<GetObjectHandleFn>(base + rvaGetObjectHandle)(&h, strIndex);
            handle = h;
            return h != invalidStrIndex;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }
    bool markDependencies(uint32_t strIndex, uint32_t handle) {
        __try {
            uintptr_t registry = 0;
            if (!safePtr(base + rvaFiCollectionRegistryPtr, registry) || !registry) return false;
            void *col = toFn<GetCollectionFn>(base + rvaGetCollection)(reinterpret_cast<void *>(registry), handle);
            if (!col) return false;
            toFn<RegisterDependenciesFn>(base + rvaRegisterDependencies)(strIndex, handle, col);
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }
    static std::uint16_t bind(void *streamer, GetEntryIndexFn entryIndex, GetHash32Fn h32, GetHash64Fn h64, GetFileTypeIdFn type,
                              IsResourceFn rsc, const char *path, AssetMeta &meta) {
        __try {
            const uint16_t raw = entryIndex(streamer, path);
            if (raw == invalidRawEntry) return raw;
            meta.fileType = type(streamer, raw);
            if (meta.fileType >= invalidFileType) return raw;
            meta.hash32 = h32(streamer, raw);
            meta.hash64 = h64(streamer, raw);
            meta.isResource = rsc(streamer, raw) != 0;
            return raw;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            meta = {};
            return invalidRawEntry;
        }
    }
    bool query(uintptr_t registry, uint32_t handle, AssetMeta &meta, bool readVersion) {
        __try {
            void *col = toFn<GetCollectionFn>(base + rvaGetCollection)(reinterpret_cast<void *>(registry), handle);
            uintptr_t vt = 0;
            if (!col || !safePtr(reinterpret_cast<uintptr_t>(col), vt) || !vt) return false;
            const auto type = slotFn<GetFileTypeIdFn>(vt, vtGetFileTypeId);
            const auto h32 = slotFn<GetHash32Fn>(vt, vtGetHash32);
            const auto h64 = slotFn<GetHash64Fn>(vt, vtGetHash64);
            if (!type || !h32 || !h64) return false;
            const uint32_t t = type(col, handle);
            if (t >= invalidFileType) return false;
            meta.fileType = t, meta.hash32 = h32(col, handle), meta.hash64 = h64(col, handle);
            if (readVersion) {
                const bool packfile = (handle >> 16) != 0;
                const auto rsc = slotFn<IsResourceFn>(vt, vtIsResource);
                const auto info = slotFn<GetResourceInfoFn>(vt, vtGetResourceInfo);
                if (rsc != toFn<IsResourceFn>(base + (packfile ? rvaPackIsResource : rvaRawIsResource)) ||
                    info != toFn<GetResourceInfoFn>(base + (packfile ? rvaPackGetResourceInfo : rvaRawGetResourceInfo)))
                    return false;
                if (rsc(col, handle)) {
                    uint32_t words[2]{};
                    info(col, words, handle);
                    meta.isResource = (words[0] & 0x7FFFFFF0u) != 0;
                    meta.resourceVersion = ((words[0] & 0xF) << 4) | (words[1] & 0xF);
                }
            }
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            meta = {};
            return false;
        }
    }
    static bool callRegister(RegisterFn fn, uint32_t handle, uint32_t &strIndex) {
        __try {
            uint32_t idx = invalidStrIndex;
            (void)fn(&idx, handle);
            strIndex = idx;
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            strIndex = invalidStrIndex;
            return false;
        }
    }
    bool findSlot(uint32_t fileType, uint32_t hash32, uint64_t hash64, uint32_t &localIndex, uint32_t &strIndex) {
        __try {
            void *mod = toFn<GetModuleFn>(base + rvaGetStreamingModuleByTypeId)(fileType);
            if (!mod) return false;
            uintptr_t vt = 0;
            uint32_t baseIndex = 0;
            if (!safePtr(reinterpret_cast<uintptr_t>(mod), vt) || !vt || !safeRead(reinterpret_cast<uintptr_t>(mod) + modBaseIndex, &baseIndex, 4))
                return false;
            const auto uses64 = slotFn<UsesHash64Fn>(vt, modVtUsesHash64);
            const auto find = slotFn<FindSlotFn>(vt, modVtFindSlot);
            if (!uses64 || !find) return false;
            LookupKey key{};
            if (uses64(mod)) key.kind = 4, key.hash = hash64;
            else key.kind = 3, key.hash = hash32;
            uint32_t local = invalidLocalSlot;
            find(mod, &local, &key);
            localIndex = local;
            if (local != invalidLocalSlot) {
                uint32_t str = invalidStrIndex;
                (void)toFn<MakeStrIndexFn>(base + rvaMakeStrIndex)(baseIndex, &str, local);
                strIndex = str;
            }
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            localIndex = invalidLocalSlot, strIndex = invalidStrIndex;
            return false;
        }
    }
    void checkLoaded(uint32_t strIndex, bool &loaded) {
        __try {
            loaded = toFn<IsLoadedFn>(base + rvaIsLoaded)(strIndex) != 0;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            loaded = true;
        }
    }
    bool replaceHandle(uint32_t strIndex, uint32_t raw, uint8_t isResource) {
        __try {
            uint32_t copy = strIndex;
            toFn<SetObjectHandleFn>(base + rvaSetObjectHandle)(&copy, raw);
            toFn<SetResourceFlagFn>(base + rvaSetResourceFlag)(strIndex, isResource);
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }
    MapTypesResult requestTypes(uint32_t strIndex) {
        __try {
            uintptr_t manager = 0;
            if (!safePtr(base + rvaStreamingManagerPtr, manager) || !manager) return MapTypesResult::notReady;
            void *mod = toFn<GetModuleFn>(base + rvaGetStreamingModuleByTypeId)(mapTypesFileType);
            if (!mod) return MapTypesResult::notReady;
            const auto m = reinterpret_cast<uintptr_t>(mod);
            uintptr_t vt = 0;
            uint32_t baseIndex = 0, poolId = 0;
            if (m != base + rvaMapTypesStore || !safePtr(m, vt) || (vt != base + rvaMapTypesVtableLive && vt != base + rvaMapTypesVtable) || !safeRead(m + modBaseIndex, &baseIndex, 4) ||
                !safeRead(m + modPoolId, &poolId, 4) || strIndex < baseIndex)
                return MapTypesResult::failed;
            const uint32_t local = strIndex - baseIndex;
            if (local >= invalidLocalSlot) return MapTypesResult::failed;
            const uint32_t storeIndex = (poolId & 0x3F) << 22 | local;
            uint8_t *slot = toFn<GetModuleSlotFn>(base + rvaGetModuleSlot)(mod, storeIndex);
            if (!slot) return MapTypesResult::failed;
            // The stock data-file loader marks the slot and takes a permanent request keyed by its local index (VISE).
            slot[0xC] |= 1;
            const uint16_t flags = 2;
            MapTypesLookup lookup{};
            toFn<RequestPermanentMapTypesFn>(base + rvaRequestPermanentMapTypes)(&lookup, &storeIndex, &strIndex, &flags);
            return lookup.inserted <= 1 ? MapTypesResult::requested : MapTypesResult::failed;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return MapTypesResult::failed;
        }
    }
};

LiveBackend live;

void probeLog(uint32_t handle) {
    AssetMeta meta;
    if (!live.queryCollectionAsset(handle, meta, false)) return;
    std::lock_guard lock(hook.logMutex);
    ++hook.typeCounts[meta.fileType];
    if (hook.probeLogged.fetch_add(1) < 200 && hook.log) {
        char line[160];
        std::snprintf(line, sizeof line, "SixM stream probe: register #%u handle 0x%08X type %u key 0x%016llX", hook.probeLogged.load(), handle,
                      meta.fileType, static_cast<unsigned long long>(meta.hash64));
        hook.log(line);
    }
}

uint32_t *registerDetour(uint32_t *outStrIndex, uint32_t handle) {
    const Call call;
    const auto original = call.original();
    if (!call) return original(outStrIndex, handle);
    if (hook.probe.load(std::memory_order_relaxed) && (handle >> 16) != 0) probeLog(handle);
    std::size_t matched = SIZE_MAX;
    std::uint64_t generation = 0;
    uint32_t effective = handle;
    try {
        effective = hook.router->onRegister(handle, matched, generation);
    } catch (...) {
        effective = handle, matched = SIZE_MAX;
    }
    uint32_t *result = original(outStrIndex, effective);
    if (matched != SIZE_MAX) {
        const uint32_t *idx = outStrIndex ? outStrIndex : result;
        try {
            hook.router->afterRegister(matched, generation, idx ? *idx : invalidStrIndex);
        } catch (...) {
        }
    }
    return result;
}

// ---- V1 probe: which files the game opens (VISE fidevice_hook.cpp's GetDevice thunk, log only) ------------------------
// rage::fiDevice::GetDevice(path, readOnly) is reached through a 16-byte thunk (jmp +0x0B to the body, then int3s): the
// thunk's jump is pointed at a relay to filesOpened(), which notes the path and calls the body. Nothing is redirected.
constexpr uintptr_t rvaGetDeviceThunk = 0x00968480u, rvaGetDeviceBody = 0x00968490u;
constexpr std::array<uint8_t, 16> expectedThunk = {0xE9, 0x0B, 0x00, 0x00, 0x00, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC};
using GetDeviceFn = void *(*)(const char *path, uint8_t readOnly);
struct FileProbe {
    std::atomic<bool> on{false};
    GetDeviceFn body = nullptr;
    ULONGLONG until = 0;
    std::mutex mutex;
    std::vector<std::string> seen;  // unique paths, in order, at most 4000
    std::atomic<uint32_t> calls{0};
};
FileProbe files;
std::size_t copyPath(const char *path, char *copy, std::size_t size) {  // SEH frame with no C++ objects
    std::size_t n = 0;
    __try {
        while (n + 1 < size && path[n]) copy[n] = path[n], ++n;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        n = 0;
    }
    copy[n] = 0;
    return n;
}
void *filesOpened(const char *path, uint8_t readOnly) {
    if (files.on.load(std::memory_order_relaxed) && path) {
        files.calls.fetch_add(1, std::memory_order_relaxed);
        if (GetTickCount64() < files.until) {
            char copy[260];
            const std::size_t n = copyPath(path, copy, sizeof copy);
            if (n) {
                std::lock_guard lock(files.mutex);
                if (files.seen.size() < 4000 && std::find(files.seen.begin(), files.seen.end(), copy) == files.seen.end())
                    files.seen.emplace_back(copy);
            }
        }
    }
    return files.body(path, readOnly);
}
const char *installFileProbe() {
    const uintptr_t base = gameBase();
    if (!base) return "game not found";
    const uintptr_t thunk = base + rvaGetDeviceThunk;
    std::array<uint8_t, 16> seen{};
    if (!safeRead(thunk, seen.data(), seen.size()) || seen != expectedThunk) return "the GetDevice thunk is not 1.0.2.1's (or another mod hooked it)";
    auto *relay = static_cast<uint8_t *>(allocNear(thunk, 4096));
    if (!relay) return "no memory near the game";
    absJump(relay, reinterpret_cast<uintptr_t>(&filesOpened));
    DWORD old = 0;
    if (!VirtualProtect(relay, 4096, PAGE_EXECUTE_READ, &old)) return "the relay could not be made executable";
    FlushInstructionCache(GetCurrentProcess(), relay, 4096);
    int32_t displacement = 0;
    if (!rel32(thunk + 5, reinterpret_cast<uintptr_t>(relay), displacement)) return "the relay is out of reach";
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(&filesOpened), &self);
    files.body = toFn<GetDeviceFn>(base + rvaGetDeviceBody);
    files.until = GetTickCount64() + 180000;
    files.on = true;
    std::array<uint8_t, 5> jump{0xE9};
    std::memcpy(jump.data() + 1, &displacement, 4);
    if (const char *why = patch(reinterpret_cast<uint8_t *>(thunk), std::span(expectedThunk).first<5>(), jump, nullptr, nullptr)) {
        files.on = false;
        return why;
    }
    return nullptr;
}

std::string sha256File(const fs::path &p, std::uint64_t &size) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return {};
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return {};
    std::string out;
    if (BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0) == 0) {
        std::vector<char> buf(1 << 16);
        size = 0;
        while (in) {
            in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
            const auto n = in.gcount();
            if (n > 0) BCryptHashData(h, reinterpret_cast<PUCHAR>(buf.data()), static_cast<ULONG>(n), 0), size += static_cast<std::uint64_t>(n);
        }
        unsigned char digest[32];
        if (BCryptFinishHash(h, digest, sizeof digest, 0) == 0) {
            static const char hex[] = "0123456789abcdef";
            for (unsigned char c : digest) out += hex[c >> 4], out += hex[c & 15];
        }
        BCryptDestroyHash(h);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return out;
}

} // namespace

struct Seam::Impl {
    // Lines from any thread (the watcher, the game's mount thread inside the detour) wait here; the script fiber
    // writes them to the log in tick().
    Log sink;
    std::mutex queueMutex;
    std::vector<std::string> queue;
    void log(const std::string &line) {
        std::lock_guard lock(queueMutex);
        if (queue.size() < 2000) queue.push_back(line);
    }
    void flush() {
        std::vector<std::string> lines;
        {
            std::lock_guard lock(queueMutex);
            lines.swap(queue);
        }
        for (const auto &l : lines)
            if (sink) sink(l);
    }
    Router router{live, [](const char *event, const std::string &path, const char *detail, void *user) {
                      auto *self = static_cast<Impl *>(user);
                      self->log("SixM stream: [" + std::string(event) + "] " + fs::path(path).filename().string() + ": " + detail);
                      self->stateDirty = true;
                  },
                  this};
    fs::path folder;  // this game process's session folder
    fs::file_time_type listTime{};
    std::uintmax_t listSize = 0;
    bool haveList = false, failedForGood = false, stateDirty = false;
    unsigned ticks = 0;
    std::thread watcher;
    std::atomic<bool> stopWatcher{false};
    std::mutex installMutex;
    std::mutex listMutex;  // readList and writeState: the watcher thread and the script thread
    std::atomic<bool> ownClaimed{false};
    OwnFate own;  // set before ownClaimed
    std::size_t filesLogged = 0;
    bool filesDone = false;

    InstallResult install() {
        std::lock_guard lock(installMutex);
        if (hook.installed) return InstallResult::alreadyInstalled;
        if (GetModuleHandleW(L"vise-vfs.asi")) return InstallResult::otherOwner;  // one owner of the hook
        const uintptr_t base = gameBase();
        if (!base) return InstallResult::gameNotFound;
        void *streamer = nullptr;
        uintptr_t vt = 0;
        if (!rawStreamer(base, streamer, vt)) return InstallResult::streamerNotReady;
        const uintptr_t target = base + rvaRegisterStreamingFile;
        std::array<uint8_t, 16> seen{};
        if (!safeRead(target, seen.data(), seen.size()) || seen != expectedPrologue) return InstallResult::prologueMismatch;
        AcquireSRWLockExclusive(&hook.admission);
        struct Release {
            ~Release() { ReleaseSRWLockExclusive(&hook.admission); }
        } release;
        if (hook.patchAddress || hook.inFlight.load()) return InstallResult::busy;
        auto *block = static_cast<uint8_t *>(allocNear(target, 4096));
        if (!block) return InstallResult::allocFailed;
        auto *code = ::new (block) Trampoline{};
        // UNWIND_INFO v1, three UWOP_PUSH_NONVOL in descending offset (VISE).
        code->function.BeginAddress = offsetof(Trampoline, original);
        code->function.EndAddress = code->function.BeginAddress + static_cast<DWORD>(movedPrologue + 2 + 8 + 3);
        code->function.UnwindData = offsetof(Trampoline, unwind);
        code->unwind = {1, 6, 3, 0, 6, 0xD0, 4, 0xE0, 2, 0xF0, 0, 0};
        std::memcpy(code->original.data(), expectedPrologue.data(), movedPrologue);
        uint8_t *resume = code->original.data() + movedPrologue;
        const uintptr_t back = target + movedPrologue;
        resume[0] = 0x49, resume[1] = 0xBB;  // mov r11, back; jmp r11 (volatile, unused by the pushes)
        std::memcpy(resume + 2, &back, 8);
        resume[10] = 0x41, resume[11] = 0xFF, resume[12] = 0xE3;
        absJump(code->relay.data(), reinterpret_cast<uintptr_t>(&registerDetour));
        int32_t displacement = 0;
        if (!rel32(target + jumpSize, reinterpret_cast<uintptr_t>(code->relay.data()), displacement) ||
            !RtlAddFunctionTable(&code->function, 1, reinterpret_cast<DWORD64>(code))) {
            VirtualFree(block, 0, MEM_RELEASE);
            return InstallResult::allocFailed;
        }
        DWORD old = 0;
        if (!VirtualProtect(block, 4096, PAGE_EXECUTE_READ, &old) || !FlushInstructionCache(GetCurrentProcess(), block, 4096)) {
            RtlDeleteFunctionTable(&code->function);
            VirtualFree(block, 0, MEM_RELEASE);
            return InstallResult::protectFailed;
        }
        // A caller can be on its way into the detour after an uninstall: keep this module and the block mapped.
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(&registerDetour), &self);
        std::array<uint8_t, jumpSize> jump{0xE9};
        std::memcpy(jump.data() + 1, &displacement, 4);
        live.base = base;
        live.original = toFn<RegisterFn>(reinterpret_cast<uintptr_t>(code->original.data()));
        hook.router = &router;
        if (const char *why = patch(reinterpret_cast<uint8_t *>(target), std::span(expectedPrologue).first<jumpSize>(), jump, &hook.trampoline,
                                    code->original.data())) {
            RtlDeleteFunctionTable(&code->function);
            log(std::string("SixM stream: hook not installed: ") + why);
            return InstallResult::prologueMismatch;
        }
        hook.patchAddress = reinterpret_cast<uint8_t *>(target);
        hook.jump = jump;
        hook.installed = true;
        return InstallResult::installed;
    }

    void uninstall() {
        AcquireSRWLockExclusive(&hook.admission);
        hook.installed = false;
        if (hook.patchAddress && !patch(hook.patchAddress, hook.jump, std::span(expectedPrologue).first<jumpSize>(), nullptr, nullptr))
            hook.patchAddress = nullptr;
        ReleaseSRWLockExclusive(&hook.admission);
        for (int i = 0; i < 200 && hook.inFlight.load(); ++i) Sleep(1);
    }

    void tryInstall(bool loud) {
        if (failedForGood || hook.installed) return;
        const auto r = install();
        if (r == InstallResult::installed) {
            log("SixM stream: hooked RegisterStreamingFile (1.0.2.1), " + std::to_string(router.size()) + " file(s) listed");
        } else if (r == InstallResult::prologueMismatch || r == InstallResult::otherOwner || r == InstallResult::allocFailed ||
                   r == InstallResult::protectFailed) {
            failedForGood = true;
            log(std::string("SixM stream: off (") + installResultName(r) + "); the server's game files are not used this run");
        } else if (loud) {
            log(std::string("SixM stream: deferred (") + installResultName(r) + "), retrying");
        }
    }

    // Reads this session's list when it appeared or changed; checks every file before the router may see it.
    void readList() {
        std::error_code ec;
        const auto list = folder / L"session.txt";
        const auto time = fs::last_write_time(list, ec);
        if (ec) return;
        const auto size = fs::file_size(list, ec);
        if (ec || (haveList && time == listTime && size == listSize)) return;
        listTime = time, listSize = size, haveList = true;
        std::ifstream in(list, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::string error;
        auto files = parseSession(text, error);
        if (!files) {
            log("SixM stream: session list refused: " + error);
            return;
        }
        std::vector<Entry> entries;
        for (const auto &f : *files) {
            const auto p = folder / fs::path(f.name);
            const auto utf8 = p.u8string();
            std::string path(utf8.begin(), utf8.end());
            std::uint64_t got = 0;
            if (path.size() > maxGamePath) {
                log("SixM stream: " + f.name + ": the path is longer than the game takes (250 bytes)");
                continue;
            }
            if (sha256File(p, got) != f.hash) {
                log("SixM stream: " + f.name + ": does not match its SHA-256; not used");
                continue;
            }
            char head[16]{};
            std::ifstream(p, std::ios::binary).read(head, 16);
            if (!plausibleRsc8(std::string_view(head, 16), got)) {
                log("SixM stream: " + f.name + ": not a whole RSC8 resource; not used");
                continue;
            }
            Entry e;
            e.path = path;
            e.replace = f.replace;
            entries.push_back(std::move(e));
        }
        log("SixM stream: session list: " + std::to_string(entries.size()) + " of " + std::to_string(files->size()) + " file(s) checked");
        router.setEntries(std::move(entries));
        stateDirty = true;
    }

    // <folder>\state.txt: each file's state, for the client (what is sticky until a restart) and for probes.
    void writeState() {
        if (!stateDirty) return;
        stateDirty = false;
        std::string out = "sixm.stream-state.v1\n";
        for (const auto &e : router.entries())
            out += fs::path(e.path).filename().string() + " " + stateName(e.state) + " " + std::to_string(e.fileType) + "\n";
        const auto tmp = folder / L"state.txt.part";
        {
            std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
            f << out;
        }
        std::error_code ec;
        fs::rename(tmp, folder / L"state.txt", ec);
    }
};

Seam::Seam(Log log) : d_(std::make_unique<Impl>()) {
    d_->sink = std::move(log);
    hook.log = [d = d_.get()](const std::string &line) { d->log(line); };
}
Seam::~Seam() { stop(); }

void Seam::start() {
    // Runs inside the module's DllMain: only two file attribute checks here. The work (claiming a pre-launch list,
    // hashing its files, attaching the hook) runs on a thread that starts once the loader lets go.
    const auto pid = GetCurrentProcessId();
    d_->folder = sessionFolder(pid);
    if (d_->folder.empty()) return;
    const auto root = d_->folder.parent_path();
    const bool prelaunch = GetFileAttributesW((root / L"prelaunch" / L"session.txt").c_str()) != INVALID_FILE_ATTRIBUTES;
    const bool probe = GetFileAttributesW((root / L"probe.txt").c_str()) != INVALID_FILE_ATTRIBUTES;
    const bool probeFiles = GetFileAttributesW((root / L"probe-files.txt").c_str()) != INVALID_FILE_ATTRIBUTES;
    if (!prelaunch && !probe && !probeFiles) return;  // no pre-launch content: nothing until a list appears (tick)
    d_->watcher = std::thread([d = d_.get(), root, probe, probeFiles] {
        std::error_code ec;
        if (probeFiles) {  // V1: the game's file opens for 3 minutes, as early as the game lets us
            const char *why = "game not found";
            for (int i = 0; i < 60000 && why && std::string_view(why) == "game not found" && !d->stopWatcher; ++i) {
                why = installFileProbe();
                if (why && std::string_view(why) == "game not found") Sleep(1);
            }
            d->log(why ? std::string("SixM stream probe: file opens not watched: ") + why : std::string("SixM stream probe: watching file opens for 3 minutes"));
        }
        if (probe) {
            hook.probe = true;
            d->log("SixM stream: probe on (stream\\probe.txt)");
        }
        // Pre-launch content: the launcher left a list for the next game; this is that game if it is fresh (15 minutes).
        const auto pre = root / L"prelaunch";
        if (fs::exists(pre / L"session.txt", ec)) {
            const auto age = fs::file_time_type::clock::now() - fs::last_write_time(pre / L"session.txt", ec);
            if (!ec && age < std::chrono::minutes(15)) {
                fs::remove_all(d->folder, ec);
                fs::rename(pre, d->folder, ec);
                if (!ec) {
                    d->own.claim(d->folder, d->folder.parent_path() / L"own");
                    d->ownClaimed = d->own.any();
                }
                d->log(ec ? "SixM stream: pre-launch list not claimed: " + ec.message() : std::string("SixM stream: pre-launch list claimed"));
            } else {
                fs::remove_all(pre, ec);
            }
        }
        {
            std::lock_guard lock(d->listMutex);
            d->readList();
        }
        if (d->router.size() == 0 && !hook.probe) return;
        d->router.armMountPass();
        // The game registers its archives early; attach as soon as its streamer exists (VISE's early-attach watcher).
        const auto started = std::chrono::steady_clock::now();
        while (!d->stopWatcher && !hook.installed && !d->failedForGood && std::chrono::steady_clock::now() - started < std::chrono::minutes(10)) {
            d->tryInstall(false);
            Sleep(1);
        }
    });
}

void Seam::tick() {
    auto &d = *d_;
    d.flush();
    if (d.folder.empty()) return;
    ++d.ticks;
    if (d.ownClaimed) d.own.tick(GetTickCount64());
    if (d.ticks % 30 == 0) {
        std::lock_guard lock(d.listMutex);
        // Probes of late registration (T2b, N2): a list left in stream\late\ becomes this game's list once the game
        // runs, as if the client had written it at join.
        std::error_code ec;
        const auto late = d.folder.parent_path() / L"late";
        if (!d.haveList && fs::exists(late / L"session.txt", ec)) {
            fs::remove_all(d.folder, ec);
            fs::rename(late, d.folder, ec);
            d.log(ec ? "SixM stream: late list not claimed: " + ec.message() : std::string("SixM stream: late list claimed"));
        }
        d.readList();
    }
    const bool wanted = d.router.size() > 0 || hook.probe;
    if (wanted && !hook.installed && !d.failedForGood && d.ticks % 30 == 0) d.tryInstall(d.ticks % 300 == 0);
    if (hook.installed && (d.ticks % 10 == 0) && d.router.work()) {
        const auto s = d.router.sync();
        if (s.addons || s.replacedLate || s.skippedLoaded || s.failures || s.mapTypes || s.bound)
            d.log("SixM stream: sync: " + std::to_string(s.bound) + " bound, " + std::to_string(s.addons) + " new, " + std::to_string(s.replacedLate) +
                  " replaced, " + std::to_string(s.skippedLoaded) + " already loaded, " + std::to_string(s.mapTypes) + " archetype files, " +
                  std::to_string(s.failures) + " failed, " + std::to_string(s.notReady) + " not ready");
    }
    if (hook.installed && d.ticks % 30 == 0)
        if (const auto line = live.giveTextures(); !line.empty()) d.log(line);
    if (files.on && d.ticks % 300 == 0) {  // V1: new paths since the last time, at most 200 lines a pass
        std::vector<std::string> batch;
        {
            std::lock_guard lock(files.mutex);
            const std::size_t from = d.filesLogged;
            for (std::size_t i = from; i < files.seen.size() && batch.size() < 200; ++i) batch.push_back(files.seen[i]);
            d.filesLogged += batch.size();
        }
        for (const auto &path : batch) d.log("SixM stream probe: open " + path);
        if (GetTickCount64() >= files.until && batch.empty() && !d.filesDone) {
            d.filesDone = true;
            d.log("SixM stream probe: file opens done: " + std::to_string(files.calls.load()) + " calls, " + std::to_string(d.filesLogged) + " paths");
        }
    }
    if (hook.probe && d.ticks % 600 == 0) {
        std::string line = "SixM stream probe: " + std::to_string(d.router.registerCalls.load()) + " registrations; by type:";
        {
            std::lock_guard lock(hook.logMutex);
            for (const auto &[type, n] : hook.typeCounts) line += " " + std::to_string(type) + "=" + std::to_string(n);
        }
        d.log(line);
    }
    std::lock_guard lock(d.listMutex);
    d.writeState();
}

void Seam::watch(unsigned ms, std::string_view list) {
    auto &d = *d_;
    if (d.ownClaimed) d.own.watch(GetTickCount64(), ms, list);
}

void Seam::stop() {
    if (!d_) return;
    d_->stopWatcher = true;
    if (d_->watcher.joinable()) d_->watcher.join();
    if (hook.installed) d_->uninstall();
}

} // namespace sixm::larp::stream
