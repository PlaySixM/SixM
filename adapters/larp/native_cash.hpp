#pragma once
// The local character's pocket cash as the game itself counts it. Ported from Kerosene's wallet.cpp (MIT,
// third_party/kerosene/LICENSE): build 1.0.2.1's own cash getter, checked against the image size, PE stamp and the
// getter's first bytes, every call under SEH; one fault turns it off for the session.
// Why: GTA VI redraws its own cash counter only on a real purchase, so looted cash never showed; SixM's HUD shows it.
//
// lower() (0.2.42 NPC loot fix, wallet_float.hpp): the one write. It lowers the wallet to a small float through the same
// steps as Kerosene's wallet "set" (the player's inventory walked with the game's own functions, the cash item checked,
// one int64 written, read back with the game's getter, the HUD's "wallet updated" message posted), with every function's
// first bytes checked before anything is called. It only ever lowers, never empties a stack, and refuses when the
// inventory walked is not the one the game's getter counts (another body's wallet).
#include <windows.h>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "pocket_limit.hpp"

namespace sixm::larp::native_cash {
inline constexpr uint32_t gameBuild = 1794606036u;   // Xbox Series 1.0.2.1 (PE timestamp)
inline constexpr uint32_t imageSize = 0x0B06D000u;
inline constexpr uint64_t cashRva = 0x00B7C9E0;      // int64 (): the wallet's cash
inline constexpr unsigned char cashPrologue[12] = {0x48, 0x83, 0xEC, 0x28, 0x48, 0x8B, 0x05, 0x4D, 0xA4, 0xFD, 0x09, 0x48};

inline bool peek(uint64_t address, void *out, size_t size) noexcept {
    __try { std::memcpy(out, reinterpret_cast<const void *>(address), size); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
inline bool call(uint64_t fn, int64_t *out) noexcept {
    __try { *out = reinterpret_cast<int64_t (*)()>(fn)(); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
/// The game image of build 1.0.2.1 (its PE stamp and size), else 0.
inline uint64_t buildBase(void *base) noexcept {
    const auto b = reinterpret_cast<uint64_t>(base);
    uint32_t pe = 0, stamp = 0, size = 0;
    if (!b || !peek(b + 0x3C, &pe, 4) || pe < 0x40 || pe > 0x1000 || !peek(b + pe + 8, &stamp, 4) ||
        !peek(b + pe + 0x18 + 0x38, &size, 4) || stamp != gameBuild || size < imageSize) return 0;
    return b;
}
// base: the game image (ViceHook's getGameBase()). State: 0 unchecked, 1 usable, -1 off.
inline bool read(void *base, int64_t *cash) noexcept {
    static int state = 0;
    static uint64_t fn = 0;
    if (state < 0) return false;
    if (!state) {
        state = -1;
        const uint64_t b = buildBase(base);
        unsigned char head[sizeof(cashPrologue)]{};
        if (!b || !peek(b + cashRva, head, sizeof(head)) || std::memcmp(head, cashPrologue, sizeof(head)) != 0) return false;
        fn = b + cashRva;
        state = 1;
    }
    int64_t v = 0;
    if (!call(fn, &v)) { state = -1; return false; }
    if (v < 0 || v > 2000000000) return false;
    *cash = v;
    return true;
}

// ---- lower(): Kerosene wallet.cpp (MIT), the wallet's "set", downwards only ---------------------------------------
namespace walk {
inline constexpr uint32_t kMoneyItem = 0x7C407083u;     // joaat("currency_cash"): the item's type
inline constexpr uint32_t kWalletBucket = 0x96F2DE61u;  // PATHSET_PLAYER_CURRENCY (the wallet)
inline constexpr uint64_t kQtyOff = 0x18, kDefOff = 0x38, kDefHashOff = 0x08;  // item: int64 quantity, -> definition (+8 type)
inline constexpr uint64_t kInfoRva = 0x0AB56E38;        // the local player's physical entity; +0x9C its ped handle
inline constexpr uint64_t kPedHandleOff = 0x9C;
inline constexpr uint64_t kEntityFromHandleRva = 0x050AB0D0;
inline constexpr uint64_t kBankRva = 0x00B7C910, kStashRva = 0x00B7C990, kTotalRva = 0x00B7CA30;  // int64 ()
inline constexpr uint64_t kReadyRva = 0x00129270;       // uint32 (uint32 ped[+0x0C], uint64 ped[+0x10])
inline constexpr uint64_t kCurrencyDefRva = 0x03338D40; // void* (uint32 currency hash)
inline constexpr uint64_t kForEachRva = 0x02EB7360;     // void (ped, currency definition, callback*)
inline constexpr uint64_t kItemLookupRva = 0x02EB6CA0;  // item* (items, uint16 count, uint32 type, uint32 variant)
inline constexpr uint64_t kCopy16Rva = 0x008D04C0, kNoopRva = 0x00004380;
inline constexpr uint64_t kHudRva = 0x00B7CA60;         // void (int64 total, cash, stash, bank): "wallet updated"
struct Sig { uint32_t rva; unsigned char b[12]; };
inline constexpr Sig kSigs[] = {
    {uint32_t(kHudRva), {0x48, 0x83, 0xEC, 0x48, 0x48, 0x8D, 0x44, 0x24, 0x40, 0x4C, 0x8D, 0x5C}},
    {uint32_t(kBankRva), {0x48, 0x83, 0xEC, 0x28, 0x48, 0x8B, 0x05, 0x1D, 0xA5, 0xFD, 0x09, 0x48}},
    {uint32_t(kStashRva), {0x48, 0x83, 0xEC, 0x28, 0x48, 0x8B, 0x05, 0x9D, 0xA4, 0xFD, 0x09, 0x48}},
    {uint32_t(cashRva), {0x48, 0x83, 0xEC, 0x28, 0x48, 0x8B, 0x05, 0x4D, 0xA4, 0xFD, 0x09, 0x48}},
    {uint32_t(kTotalRva), {0x48, 0x83, 0xEC, 0x28, 0x48, 0x8B, 0x05, 0xFD, 0xA3, 0xFD, 0x09, 0x48}},
    {uint32_t(kReadyRva), {0x48, 0x89, 0xD0, 0x48, 0x85, 0xD2, 0x74, 0x0A, 0x89, 0xCA, 0x48, 0x89}},
    {uint32_t(kCurrencyDefRva), {0x56, 0x48, 0x8B, 0x05, 0x58, 0xE8, 0x87, 0x07, 0x48, 0x85, 0xC0, 0x74}},
    {uint32_t(kForEachRva), {0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x81, 0xEC, 0xF8, 0x00, 0x00, 0x00}},
    {uint32_t(kItemLookupRva), {0x56, 0x57, 0x66, 0x85, 0xD2, 0x74, 0x6D, 0x0F, 0xB7, 0xD2, 0xC1, 0xE2}},
    {uint32_t(kCopy16Rva), {0x48, 0x85, 0xC9, 0x74, 0x08, 0xC5, 0xF8, 0x10, 0x02, 0xC5, 0xF8, 0x11}},
    {uint32_t(kNoopRva), {0xC3, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC}},
    {uint32_t(kEntityFromHandleRva), {0x48, 0x83, 0xEC, 0x28, 0xE8, 0x17, 0x00, 0x00, 0x00, 0x48, 0x85, 0xC0}},
};
using ReadyFn = uint32_t(__fastcall *)(uint32_t id, uint64_t storage);
using CurrencyDefFn = void *(__fastcall *)(uint32_t hash);
using ForEachFn = void(__fastcall *)(uint64_t owner, void *definition, void *callback);
using ItemLookupFn = uint64_t(__fastcall *)(uint64_t items, uint16_t count, uint32_t type, uint32_t variant);
using HudFn = void(__fastcall *)(int64_t total, int64_t cash, int64_t stash, int64_t bank);
using EntityFn = uint64_t(__fastcall *)(uint32_t handle);
// The game's in-place callback object: a 0x50-byte buffer whose payload starts at the first 16-byte boundary, then
// invoke / copy / destroy pointers. invoke(payload, element, variant) returns nonzero to keep going.
struct alignas(16) Callback {
    void *payload[10];
    void *invoke;
    void *copy;
    void *destroy;
};
static_assert(offsetof(Callback, invoke) == 0x50 && offsetof(Callback, destroy) == 0x60, "callback layout");
struct Scan {
    ItemLookupFn lookup;
    uint32_t count;
    uint64_t items[8];
};
inline bool allowed(uint64_t p, size_t n, DWORD want) noexcept {
    if (p < 0x10000 || p + n < p) return false;
    MEMORY_BASIC_INFORMATION mi{};
    for (uint64_t q = p & ~0xFFFull; q < p + n; q += 0x1000)
        if (!VirtualQuery(reinterpret_cast<void *>(q), &mi, sizeof(mi)) || mi.State != MEM_COMMIT ||
            (mi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) || !(mi.Protect & want))
            return false;
    return true;
}
inline bool readable(uint64_t p, size_t n) noexcept { return allowed(p, n, 0xEE); }
inline bool writable(uint64_t p, size_t n) noexcept {
    return allowed(p, n, PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY);
}
inline bool look(uint64_t p, void *out, size_t n) noexcept { return readable(p, n) && peek(p, out, n); }
inline uint32_t __fastcall collectItem(void *payload, uint64_t element, uint32_t variant) {
    Scan *scan = *static_cast<Scan **>(payload);
    const uint64_t list = *reinterpret_cast<const uint64_t *>(element + 0x08);
    const uint16_t count = *reinterpret_cast<const uint16_t *>(element + 0x10);
    const uint64_t item = scan->lookup(list, count, kMoneyItem, variant);
    if (item && scan->count < 8) scan->items[scan->count++] = item;
    return 1;
}
// No C++ objects with destructors in these (SEH).
inline bool guardedPed(uint64_t base, uint64_t *out) noexcept {
    *out = 0;
    __try {
        const uint64_t info = *reinterpret_cast<const uint64_t *>(base + kInfoRva);
        if (!info) return false;
        const uint32_t handle = *reinterpret_cast<const uint32_t *>(info + kPedHandleOff);
        if (!handle) return false;
        *out = reinterpret_cast<EntityFn>(base + kEntityFromHandleRva)(handle);
        return *out != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *out = 0;
        return false;
    }
}
// 0 ok, 1 inventory not ready, 2 currency unknown, 3 fault.
inline int guardedCollect(uint64_t base, uint64_t ped, Scan *scan) noexcept {
    __try {
        const uint32_t id = *reinterpret_cast<const uint32_t *>(ped + 0x0C);
        const uint64_t storage = *reinterpret_cast<const uint64_t *>(ped + 0x10);
        if (!reinterpret_cast<ReadyFn>(base + kReadyRva)(id, storage)) return 1;
        void *def = reinterpret_cast<CurrencyDefFn>(base + kCurrencyDefRva)(kWalletBucket);
        if (!def) return 2;
        Callback cb{};
        cb.payload[0] = scan;
        cb.invoke = reinterpret_cast<void *>(&collectItem);
        cb.copy = reinterpret_cast<void *>(base + kCopy16Rva);
        cb.destroy = reinterpret_cast<void *>(base + kNoopRva);
        reinterpret_cast<ForEachFn>(base + kForEachRva)(ped, def, &cb);
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 3;
    }
}
inline bool guardedWrite64(uint64_t address, int64_t value) noexcept {
    __try {
        *reinterpret_cast<volatile int64_t *>(address) = value;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
inline bool guardedHud(uint64_t base, int64_t total, int64_t cash, int64_t stash, int64_t bank) noexcept {
    __try {
        reinterpret_cast<HudFn>(base + kHudRva)(total, cash, stash, bank);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
}  // namespace walk

enum class Lowered { ok, unsupported, faulted, noPlayer, notReady, noCashItem, badItem, otherWallet, nothingToTake };
inline const char *text(Lowered r) {
    switch (r) {
        case Lowered::ok: return "lowered";
        case Lowered::unsupported: return "not this game build, or its code is not the expected one";
        case Lowered::faulted: return "the game's code faulted; the float is off for this run";
        case Lowered::noPlayer: return "no player character";
        case Lowered::notReady: return "the inventory is not ready";
        case Lowered::noCashItem: return "no cash item in the wallet";
        case Lowered::badItem: return "a cash item failed its checks";
        case Lowered::otherWallet: return "the inventory walked is not the wallet the game counts (another body)";
        case Lowered::nothingToTake: return "nothing above the float";
    }
    return "?";
}
/// Sets the local player's wallet to `target` dollars (1 .. cap; never 0: the game may delete an emptied cash item,
/// and then there is nothing left to change). `raise`: may go up too ([economy] game_wallet = "mirror",
/// wallet_mirror.hpp); else only down (the loot float). `cap`: kWalletCap, or up to kRaisedWalletCap while SixM has
/// raised the game's own pocket limit (limit::raise, pocket_limit.hpp). before/after: the game's own getter before the
/// write and after it. Off for the run after a fault or when the build or a function's first bytes are not the expected ones.
inline constexpr int64_t kWalletCap = 20000;  // GTA VI's pocket: at most $20,000 (Kerosene's kWalletCap)
inline constexpr int64_t kRaisedWalletCap = 1000000000;  // PocketLimit::kRaised: the most a caller may pass as `cap`
inline Lowered change(void *base, int64_t target, bool raise, int64_t *beforeOut, int64_t *afterOut,
                      int64_t cap = kWalletCap) noexcept {
    using namespace walk;
    static int state = 0;  // 0 unchecked, 1 usable, -1 off
    static uint64_t b = 0;
    *beforeOut = *afterOut = -1;
    if (state < 0) return Lowered::unsupported;
    if (!state) {
        state = -1;
        b = buildBase(base);
        if (!b) return Lowered::unsupported;
        for (const Sig &s : kSigs) {
            unsigned char now[12]{};
            if (!look(b + s.rva, now, 12) || std::memcmp(now, s.b, 12) != 0) return Lowered::unsupported;
        }
        state = 1;
    }
    if (cap < 1 || cap > kRaisedWalletCap) cap = kWalletCap;
    if (target < 1 || target > cap) return Lowered::nothingToTake;  // never 0: the game may delete an emptied item
    uint64_t ped = 0;
    if (!guardedPed(b, &ped)) return Lowered::noPlayer;
    Scan scan{};
    scan.lookup = reinterpret_cast<ItemLookupFn>(b + kItemLookupRva);
    const int walked = guardedCollect(b, ped, &scan);
    if (walked == 3) { state = -1; return Lowered::faulted; }
    if (walked != 0) return Lowered::notReady;
    if (scan.count == 0) return Lowered::noCashItem;
    // Every stack must be the cash item, with a plausible balance, before a byte is written.
    int64_t q[8] = {}, sum = 0;
    for (uint32_t k = 0; k < scan.count; ++k) {
        uint64_t def = 0;
        uint32_t type = 0;
        if (!look(scan.items[k] + kDefOff, &def, 8) || !def || !look(def + kDefHashOff, &type, 4) || type != kMoneyItem ||
            !look(scan.items[k] + kQtyOff, &q[k], 8) || q[k] < 0 || q[k] > 1000000000000LL)
            return Lowered::badItem;
        sum += q[k];
    }
    int64_t now = 0;
    if (!call(b + cashRva, &now)) { state = -1; return Lowered::faulted; }
    *beforeOut = *afterOut = now;
    // The walked inventory must be the one the game counts (Kerosene's "set" trusts it; here a mismatch, as in another
    // body, writes nothing).
    if (now != sum) return Lowered::otherWallet;
    if (now == target || (!raise && now < target)) return Lowered::nothingToTake;
    // Only the first stack changes, as Kerosene's wallet "set" does; it keeps at least $1.
    const int64_t cut = (now - target) < (q[0] - 1) ? (now - target) : (q[0] - 1);  // negative: a raise
    if (cut == 0 || (cut < 0 && !raise)) return Lowered::nothingToTake;
    if (!writable(scan.items[0] + kQtyOff, 8) || !guardedWrite64(scan.items[0] + kQtyOff, q[0] - cut)) {
        state = -1;
        return Lowered::faulted;
    }
    int64_t cash = -1, bank = 0, stash = 0, total = 0;
    if (call(b + cashRva, &cash)) *afterOut = cash;
    // The game's own "wallet updated" message, as after Kerosene's set: its HUD shows the new amount.
    if (cash >= 0 && call(b + kBankRva, &bank) && call(b + kStashRva, &stash) && call(b + kTotalRva, &total))
        (void)guardedHud(b, total, cash, stash, bank);
    return Lowered::ok;
}
/// Lowers the local player's wallet to `target` dollars (the loot float, wallet_float.hpp): change() downwards only.
inline Lowered lower(void *base, int64_t target, int64_t *beforeOut, int64_t *afterOut) noexcept {
    return change(base, target, false, beforeOut, afterOut);
}
// ---- seed(): a wallet for a SixM body (0.2.43, wallet_seed.hpp) ------------------------------------------------------
// The game's own cash credit into the inventory of the ped the player controls; the game creates the cash item when there
// is none. Ported from Kerosene's wallet.cpp credit() ("Add Cash from $0", 0.10.1, MIT; the method is worldsmith's and the
// 1.0.2.1 addresses woxa99's, Kerosene pull request #20). Its own first-bytes check besides the wallet's (kSigs above).
namespace pay {
inline constexpr uint64_t kPedEntityRva = 0x0526E340;      // entity* (const 16-byte ped reference*)
inline constexpr uint64_t kInventoryCashRva = 0x00B7CA10;  // int64 (inventory*): the cash it holds, 0 without a cash item
inline constexpr uint64_t kPayRva = 0x011FC930;            // void (query*, uint32* transaction, uint32 item, int64, uint32 reason, const uint8* flags)
inline constexpr uint64_t kNoTransactionRva = 0x0AB3CD80;  // uint32: the transaction id the game uses for "none"
inline constexpr uint64_t kQueryOff = 0x198;               // inventory -> its transaction query
inline constexpr uint32_t kPayReason = 0xBC9403C8u;        // the reason the game files a cash credit under
inline constexpr walk::Sig kSigs[] = {
    {uint32_t(kPedEntityRva), {0x56, 0x48, 0x83, 0xEC, 0x20, 0xE8, 0x86, 0x8F, 0x1C, 0xFB, 0x48, 0x85}},
    {uint32_t(kInventoryCashRva), {0x48, 0x85, 0xC9, 0x74, 0x10, 0xBA, 0x83, 0x70, 0x40, 0x7C, 0x41, 0xB8}},
    {uint32_t(kPayRva), {0x4D, 0x85, 0xC9, 0x0F, 0x8F, 0xA7, 0x7E, 0xCC, 0x01, 0x8B, 0x05, 0x41}},
};
struct PedRef { uint64_t a, b; };  // ViceHook's Ped (types.h Entity): two 64-bit words
using PedEntityFn = uint64_t(__fastcall *)(const PedRef *ref);
using InventoryCashFn = int64_t(__fastcall *)(uint64_t inventory);
using PayFn = void(__fastcall *)(uint64_t query, uint32_t *transaction, uint32_t item, int64_t amount, uint32_t reason, const uint8_t *flags);
struct Purse {
    uint64_t inventory = 0, storage = 0, query = 0;
    uint32_t id = 0;
    bool same(const Purse &o) const { return inventory == o.inventory || (query && query == o.query) || (id == o.id && storage == o.storage); }
};
// The inventory filed under a ped: the game's entity for the reference, its handle, the inventory owner for that handle.
// False on a fault; an empty purse (inventory 0) when the ped has none.
inline bool guardedPurse(uint64_t base, uint64_t a, uint64_t b, Purse *out) noexcept {
    *out = Purse{};
    alignas(16) PedRef ref{a, b};
    __try {
        const uint64_t entity = reinterpret_cast<PedEntityFn>(base + kPedEntityRva)(&ref);
        if (!entity) return true;
        const uint32_t handle = *reinterpret_cast<const uint32_t *>(entity + walk::kPedHandleOff);
        if (!handle) return true;
        const uint64_t inv = reinterpret_cast<walk::EntityFn>(base + walk::kEntityFromHandleRva)(handle);
        if (!inv) return true;
        out->inventory = inv;
        out->id = *reinterpret_cast<const uint32_t *>(inv + 0x0C);
        out->storage = *reinterpret_cast<const uint64_t *>(inv + 0x10);
        out->query = *reinterpret_cast<const uint64_t *>(inv + kQueryOff);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *out = Purse{};
        return false;
    }
}
inline bool guardedInventoryCash(uint64_t base, uint64_t inventory, int64_t *out) noexcept {
    __try {
        *out = reinterpret_cast<InventoryCashFn>(base + kInventoryCashRva)(inventory);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// 0 taken, 1 inventory not ready, 2 refused (no transaction made), 3 fault.
inline int guardedPay(uint64_t base, const Purse &p, int64_t amount) noexcept {
    __try {
        if (!reinterpret_cast<walk::ReadyFn>(base + walk::kReadyRva)(p.id, p.storage)) return 1;
        const uint32_t none = *reinterpret_cast<const uint32_t *>(base + kNoTransactionRva);
        uint32_t transaction = none;
        const uint8_t flags = 0;
        reinterpret_cast<PayFn>(base + kPayRva)(p.query, &transaction, walk::kMoneyItem, amount, kPayReason, &flags);
        return transaction != none ? 0 : 2;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 3;
    }
}
}  // namespace pay

enum class Seeded { paid, unsupported, faulted, noPurse, storyWallet, notEmpty, notReady, refused };
inline const char *text(Seeded r) {
    switch (r) {
        case Seeded::paid: return "paid (the game books it on its own time)";
        case Seeded::unsupported: return "not this game build, or its payment code is not the expected one";
        case Seeded::faulted: return "the game's code faulted; the seed is off for this run";
        case Seeded::noPurse: return "the body has no inventory of its own";
        case Seeded::storyWallet: return "the body's inventory is the story character's";
        case Seeded::notEmpty: return "the body's wallet is not empty";
        case Seeded::notReady: return "the inventory is not ready";
        case Seeded::refused: return "the game did not take the payment";
    }
    return "?";
}
/// Pays `amount` dollars (1 .. cap) into the wallet of `body`, the ped the player controls, through the game's own
/// cash credit; only when that ped has an inventory of its own (not the story character's, `story`) whose cash is $0.
/// `cap` as change()'s (the game's own credit only takes more than $20,000 while the pocket limit is raised).
/// The game books the credit later: the caller checks that the wallet rose (WalletSeed). Off for the run after a fault or
/// when the build or a function's first bytes are not the expected ones.
inline Seeded seed(void *base, uint64_t bodyA, uint64_t bodyB, uint64_t storyA, uint64_t storyB, int64_t amount,
                   int64_t cap = kWalletCap) noexcept {
    using namespace walk;
    static int state = 0;  // 0 unchecked, 1 usable, -1 off
    static uint64_t b = 0;
    if (state < 0) return Seeded::unsupported;
    if (!state) {
        state = -1;
        b = buildBase(base);
        if (!b) return Seeded::unsupported;
        for (const Sig &s : walk::kSigs) {
            unsigned char now[12]{};
            if (!look(b + s.rva, now, 12) || std::memcmp(now, s.b, 12) != 0) return Seeded::unsupported;
        }
        for (const Sig &s : pay::kSigs) {
            unsigned char now[12]{};
            if (!look(b + s.rva, now, 12) || std::memcmp(now, s.b, 12) != 0) return Seeded::unsupported;
        }
        state = 1;
    }
    if (cap < 1 || cap > kRaisedWalletCap) cap = kWalletCap;
    if (amount < 1 || amount > cap) return Seeded::refused;
    pay::Purse mine;
    if (!pay::guardedPurse(b, bodyA, bodyB, &mine)) { state = -1; return Seeded::faulted; }
    if (!mine.inventory || !readable(mine.query, 8)) return Seeded::noPurse;
    if (storyA || storyB) {
        pay::Purse theirs;
        if (!pay::guardedPurse(b, storyA, storyB, &theirs)) { state = -1; return Seeded::faulted; }
        if (theirs.inventory && mine.same(theirs)) return Seeded::storyWallet;
    }
    int64_t cash = -1;
    if (!pay::guardedInventoryCash(b, mine.inventory, &cash)) { state = -1; return Seeded::faulted; }
    if (cash != 0) return Seeded::notEmpty;
    const int paid = pay::guardedPay(b, mine, amount);
    if (paid == 3) { state = -1; return Seeded::faulted; }
    if (paid == 1) return Seeded::notReady;
    if (paid == 2) return Seeded::refused;
    return Seeded::paid;
}
// ---- limit: the game's own pocket limit for cash, raised while SixM mirrors the wallet (pocket_limit.hpp) ------------
// Data only: the cash item's record in the game's item manager, found the way the game's own lookup (0x00B1ED80) finds
// it, and its most-quantity entries; no game function is called. Checked: build stamp and size, the first bytes of the
// lookup and of the "how much more fits" function, and the instructions that hold the record layout (the manager's array
// and count, the record's list and count); the record's key must be the cash item, its list 1..kMaxEntries entries,
// every address readable, every written one writable; every access under SEH. One fault turns it off for the run.
//
// 0.2.43 r4: the
// layout was checked again against the game's own code (build 1.0.2.1, disassembled from the shipped image): the lookup
// 0x00B1ED80 takes rcx = [0x0ABB75A0], reads the uint16 count at +0x60 and the array at +0x58, searches 0x68-byte records
// by the uint32 key at +0 (lower bound) and returns record + 8; 0x02EB6BB0 reads [that + 0x48] (record + 0x50) as the
// uint16 count and [that + 0x40] (record + 0x48) as the list, 0x10 bytes an entry, the int64 most at +0 and the uint32
// variant at +8. So offsets, dereference and key hash are the game's. What failed is the data at run time: the list empty
// (0x02EB6BB0 asks the inventory's own override table first: r12 + 0x178 / + 0x180, 0x02EB6DD0 / 0x02EB6EB0, entries
// {16-byte slot key, uint32 variant, int64 most}; the $20,000 may be held there), longer than the 16 entries allowed
// then, or the array or list unreadable. Which one is not provable offline, so the check says exactly what it saw (Diag,
// logged by wallet_host.inl) and is retried while the mirror wants it; a record list of up to 32 entries is accepted.
namespace limit {
inline constexpr uint64_t kManagerRva = 0x0ABB75A0;  // CItemInfoManager*: the pointer 0x008F7A1E loads for the lookup
inline constexpr uint64_t kRecordsOff = 0x58, kRecordCountOff = 0x60, kRecordSize = 0x68;  // sorted by uint32 key at +0
inline constexpr uint64_t kMostListOff = 0x48, kMostCountOff = 0x50, kMostStride = 0x10;    // {int64 most, uint32 variant}
inline constexpr walk::Sig kSigs[] = {
    {0x00B1ED80u, {0x56, 0x57, 0x48, 0x83, 0xEC, 0x28, 0x89, 0xD6, 0x48, 0x89, 0xCF, 0xE8}},  // the item lookup
    {0x00B1EDACu, {0x0F, 0xB7, 0x4F, 0x60, 0x48, 0x85, 0xC9, 0x74, 0x43, 0x48, 0x8B, 0x57}},  // count +0x60, array +0x58
    {0x02EB6BB0u, {0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x68}},  // how much more fits
    {0x02EB6C56u, {0x0F, 0xB7, 0x48, 0x48, 0x48, 0x85, 0xC9, 0x74, 0x23, 0x48, 0x8B, 0x40}},  // list count, list (rec+8 based)
    {0x008F7A1Eu, {0x48, 0x8B, 0x0D, 0x7B, 0xFB, 0x2B, 0x0A, 0xE8, 0x56, 0x73, 0x22, 0x00}},  // mov rcx, [the manager]
};
enum class Result { ok, unsupported, faulted, notLoaded, noRecord, badRecord, noStockEntry, changed };
inline const char *text(Result r) {
    switch (r) {
        case Result::ok: return "ok";
        case Result::unsupported: return "not this game build, or its item code is not the expected one";
        case Result::faulted: return "reading the item manager faulted; off for this run";
        case Result::notLoaded: return "the game's item manager is not loaded yet";
        case Result::noRecord: return "no cash item in the game's item manager";
        case Result::badRecord: return "the cash item's record failed its checks";
        case Result::noStockEntry: return "the cash item has no $20,000 entry (the limit is held elsewhere)";
        case Result::changed: return "the game changed the cash item's limits";
    }
    return "?";
}
/// Which check stopped guardedFind (Diag::step).
enum class Step { none, manager, array, arrayUnreadable, noKey, listNull, countZero, countMany, listUnreadable, ok };
inline const char *text(Step s) {
    switch (s) {
        case Step::none: return "not read";
        case Step::manager: return "the manager pointer is null or unreadable";
        case Step::array: return "the manager's record array or count is null or unreadable";
        case Step::arrayUnreadable: return "the record array is not readable over count * 0x68 bytes";
        case Step::noKey: return "no record keyed by the cash item";
        case Step::listNull: return "the cash record's most-quantity list pointer is null";
        case Step::countZero: return "the cash record's most-quantity list is empty (the limit may be the inventory's override)";
        case Step::countMany: return "the cash record's most-quantity list is longer than SixM accepts";
        case Step::listUnreadable: return "the cash record's most-quantity list is not readable";
        case Step::ok: return "all checks passed";
    }
    return "?";
}
/// Everything guardedFind saw, for the log (0.2.43 r4): the next run shows the real layout.
struct Diag {
    Step step{Step::none};
    uint64_t manager{}, records{};
    uint32_t n{};                ///< the record count (manager + 0x60)
    uint64_t index{};            ///< the first record whose key is not below the cash item's
    uint32_t key{};              ///< that record's key (0x7C407083 expected)
    uint32_t keyBefore{};        ///< the key of the record before it (below 0x7C407083 in a sorted array)
    uint64_t rec{}, def{};       ///< the record's address; record + 8, the item definition pointer
    uint64_t list{};             ///< record + 0x48
    uint32_t count{};            ///< record + 0x50 (uint16)
    bool recRead{};
    uint64_t raw[kRecordSize / 8]{};  ///< the record's 0x68 bytes
    int shown{};                 ///< entries read into `first` (at most 8, whatever `count` says, when readable)
    PocketLimitEntry first[8]{};
};
static_assert(kRecordSize % 8 == 0);
/// What SixM raised: each entry's address and the value it held.
struct Raised {
    uint64_t at[PocketLimit::kMaxEntries]{};
    int64_t was[PocketLimit::kMaxEntries]{};
    int count{};
};
struct Record {
    uint64_t list{};
    int count{};
    PocketLimitEntry entries[PocketLimit::kMaxEntries]{};
};
// 0 ok, 1 not loaded, 2 no record, 3 bad record, 4 fault. `d`: what it saw (Diag).
inline int guardedFind(uint64_t base, Record *out, Diag *d) noexcept {
    __try {
        uint64_t manager = 0, records = 0;
        uint16_t n = 0;
        d->step = Step::manager;
        if (!walk::look(base + kManagerRva, &manager, 8) || !manager) return 1;
        d->manager = manager;
        d->step = Step::array;
        const bool arrayRead = walk::look(manager + kRecordsOff, &records, 8) && walk::look(manager + kRecordCountOff, &n, 2);
        d->records = records, d->n = n;
        if (!arrayRead || !records || !n) return 1;
        d->step = Step::arrayUnreadable;
        if (!walk::readable(records, uint64_t(n) * kRecordSize)) return 3;
        uint64_t lo = 0, hi = n;  // the game's own search: the first record whose key is not below the item's
        while (lo < hi) {
            const uint64_t mid = (lo + hi) / 2;
            if (*reinterpret_cast<const uint32_t *>(records + mid * kRecordSize) < walk::kMoneyItem) lo = mid + 1;
            else hi = mid;
        }
        d->index = lo;
        if (lo > 0) d->keyBefore = *reinterpret_cast<const uint32_t *>(records + (lo - 1) * kRecordSize);
        d->step = Step::noKey;
        if (lo >= n) return 2;
        const uint64_t rec = records + lo * kRecordSize;
        d->rec = rec;
        d->key = *reinterpret_cast<const uint32_t *>(rec);
        std::memcpy(d->raw, reinterpret_cast<const void *>(rec), sizeof d->raw);
        d->recRead = true;
        d->def = d->raw[1];
        if (d->key != walk::kMoneyItem) return 2;
        const uint64_t list = *reinterpret_cast<const uint64_t *>(rec + kMostListOff);
        const uint16_t count = *reinterpret_cast<const uint16_t *>(rec + kMostCountOff);
        d->list = list, d->count = count;
        if (list) {  // what the list holds, whatever the count says (at most 8 entries, when readable)
            const int want = count < 8 ? int(count) : 8;
            for (int i = 0; i < want && walk::readable(list + uint64_t(i) * kMostStride, kMostStride); ++i, ++d->shown) {
                d->first[i].most = *reinterpret_cast<const int64_t *>(list + uint64_t(i) * kMostStride);
                d->first[i].variant = *reinterpret_cast<const uint32_t *>(list + uint64_t(i) * kMostStride + 8);
            }
        }
        d->step = !list ? Step::listNull : !count ? Step::countZero : count > PocketLimit::kMaxEntries ? Step::countMany : Step::listUnreadable;
        if (!list || !count || count > PocketLimit::kMaxEntries || !walk::readable(list, uint64_t(count) * kMostStride)) return 3;
        d->step = Step::ok;
        out->list = list;
        out->count = count;
        for (uint16_t i = 0; i < count; ++i) {
            out->entries[i].most = *reinterpret_cast<const int64_t *>(list + i * kMostStride);
            out->entries[i].variant = *reinterpret_cast<const uint32_t *>(list + i * kMostStride + 8);
        }
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 4;
    }
}
inline int &state() noexcept {  // 0 unchecked, 1 usable, -1 off
    static int s = 0;
    return s;
}
inline uint64_t &checkedBase() noexcept {
    static uint64_t b = 0;
    return b;
}
inline bool ready(void *base) noexcept {
    int &s = state();
    if (s < 0) return false;
    if (s == 0) {
        s = -1;
        const uint64_t b = buildBase(base);
        if (!b) return false;
        for (const walk::Sig &sig : kSigs) {
            unsigned char now[12]{};
            if (!walk::look(b + sig.rva, now, 12) || std::memcmp(now, sig.b, 12) != 0) return false;
        }
        checkedBase() = b;
        s = 1;
    }
    return true;
}
inline Result find(void *base, Record *out, Diag *diag = nullptr) noexcept {
    if (!ready(base)) return Result::unsupported;
    Diag local;
    switch (guardedFind(checkedBase(), out, diag ? diag : &local)) {
        case 0: return Result::ok;
        case 1: return Result::notLoaded;
        case 2: return Result::noRecord;
        case 3: return Result::badRecord;
        default: state() = -1; return Result::faulted;
    }
}
/// Raises every $20,000 entry of the cash item to `to`, or checks that a raise made before still holds (all of `done`'s
/// entries at `to` in the record found now). A record the game rebuilt is raised again (`done` replaced).
/// `entriesOut` (optional): the record as found, for the log; `diag` (optional): every value the checks saw.
inline Result raise(void *base, int64_t to, Raised *done, Record *entriesOut = nullptr, Diag *diag = nullptr) noexcept {
    Record rec;
    const Result found = find(base, &rec, diag);
    if (entriesOut) *entriesOut = rec;
    if (found != Result::ok) return found;
    if (to <= PocketLimit::kStock || to > kRaisedWalletCap) return Result::badRecord;
    // Still SixM's: every entry raised before is in this record and holds `to`.
    bool holds = done->count > 0;
    for (int k = 0; k < done->count && holds; ++k) {
        const uint64_t at = done->at[k];
        holds = at >= rec.list && at < rec.list + uint64_t(rec.count) * kMostStride && (at - rec.list) % kMostStride == 0 &&
                rec.entries[(at - rec.list) / kMostStride].most == to;
    }
    if (holds) return Result::ok;
    const uint32_t mask = PocketLimit::plan(rec.entries, rec.count);
    if (!mask) return done->count ? Result::changed : Result::noStockEntry;
    Raised next;
    for (int i = 0; i < rec.count; ++i) {
        if (!(mask & (1u << i))) continue;
        const uint64_t at = rec.list + uint64_t(i) * kMostStride;
        if (!walk::writable(at, 8)) return Result::badRecord;
        next.at[next.count] = at;
        next.was[next.count] = rec.entries[i].most;
        ++next.count;
    }
    for (int k = 0; k < next.count; ++k)
        if (!walk::guardedWrite64(next.at[k], to)) { state() = -1; return Result::faulted; }
    *done = next;
    return Result::ok;
}
/// Puts back every entry of `done` that still holds `to` (an entry the game rebuilt is left as the game made it).
/// Returns how many were put back; `done` is emptied.
inline int restore(void *base, int64_t to, Raised *done) noexcept {
    int back = 0;
    if (state() == 1 && buildBase(base) == checkedBase()) {
        for (int k = 0; k < done->count; ++k) {
            int64_t now = 0;
            if (walk::look(done->at[k], &now, 8) && now == to && walk::writable(done->at[k], 8) &&
                walk::guardedWrite64(done->at[k], done->was[k]))
                ++back;
        }
    }
    *done = Raised{};
    return back;
}
}  // namespace limit

/// The story character's BuckMe balance, as the game's own bank getter counts it (read only: see GAME_WALLET.md,
/// "BuckMe"). Checked like read(): build stamp, image size and the getter's first bytes; one fault turns it off.
inline bool readBank(void *base, int64_t *bank) noexcept {
    static int state = 0;
    static uint64_t fn = 0;
    if (state < 0) return false;
    if (!state) {
        state = -1;
        const uint64_t b = buildBase(base);
        unsigned char head[12]{};
        if (!b || !peek(b + walk::kBankRva, head, sizeof(head)) || std::memcmp(head, walk::kSigs[1].b, sizeof(head)) != 0) return false;
        fn = b + walk::kBankRva;
        state = 1;
    }
    int64_t v = 0;
    if (!call(fn, &v)) { state = -1; return false; }
    if (v < 0 || v > 2000000000000LL) return false;
    *bank = v;
    return true;
}
}  // namespace sixm::larp::native_cash
