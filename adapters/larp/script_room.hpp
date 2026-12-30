// Room for the objects SixM makes. Every object, person or car a script makes takes a place in two stores of the game: one
// for the thing itself (400 places) and one for the list it hangs in. With a stage of 188 plates and SixM's own models over
// them the first was full, with the 336 of Car Trapdoor the second, and the game stops itself then (12-27, at its own int3).
// The size of each is read from the game's settings by a name, once, while the game starts. widen() changes that name to one
// the settings do not have, and the size used in that case to `wanted`. It must run before the game sets its stores up; if it
// is too late, or the game is another build, nothing is changed.
// left() is asked before anything is made in numbers, on every build: SixM never takes the last places.
#pragma once

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace sixm::larp::script_room {

constexpr unsigned stock = 400, wanted = 2400, spare = 40;
struct Store {
    std::uintptr_t pool;     ///< its address: {items, item size +8, places +0xC, taken +0x10}
    std::uintptr_t maker;    ///< mov rax, [settings]; mov r8d, name; mov r9d, 1; mov rcx, [rax + 8]; mov edx, [rax + 10]
    unsigned item;           ///< bytes of one
    unsigned char code[26];  ///< what stands at maker
};
constexpr std::size_t nameAt = 9, sizeAt = 15;
constexpr Store stores[] = {
    {0x07BC4FD8u, 0x05B49F76u, 0x78, {0x48, 0x8B, 0x05, 0x73, 0x4F, 0x07, 0x05, 0x41, 0xB8, 0xCB, 0x29, 0x71, 0xEF, 0x41, 0xB9, 0x01, 0, 0, 0, 0x48, 0x8B, 0x48, 0x08, 0x8B, 0x50, 0x10}},
    {0x07445E88u, 0x05B49D1Du, 0x20, {0x48, 0x8B, 0x05, 0xCC, 0x51, 0x07, 0x05, 0x41, 0xB8, 0xA9, 0x2D, 0xEA, 0x3E, 0x41, 0xB9, 0x01, 0, 0, 0, 0x48, 0x8B, 0x48, 0x08, 0x8B, 0x50, 0x10}},
};

struct Room { unsigned places{}, taken{}; };

inline bool read(std::uintptr_t base, const Store &store, Room &room) {
    __try {
        const auto pool = base ? *reinterpret_cast<const volatile std::uintptr_t *>(base + store.pool) : 0;
        if (!pool || *reinterpret_cast<const volatile unsigned *>(pool + 8) != store.item) return false;
        room.places = *reinterpret_cast<const volatile unsigned *>(pool + 0xC);
        room.taken = *reinterpret_cast<const volatile unsigned *>(pool + 0x10);
        return room.places >= 64 && room.places <= 0x1FFFE && room.taken <= room.places;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
/// How many more SixM may make now: what the fuller store has. Not to be read: as if half the stock store were free, a stage
/// of that size always ran.
inline unsigned left(std::uintptr_t base) {
    unsigned least = ~0u;
    for (const Store &s : stores) {
        Room r;
        if (!read(base, s, r)) return stock / 2;
        least = (std::min)(least, r.places - r.taken > spare ? r.places - r.taken - spare : 0);
    }
    return least;
}
/// nullptr: done. Else why not. All or none: what fits is what the smaller one holds.
inline const char *widen(std::uintptr_t base) {
    __try {
        if (!base) return "the game is not there yet";
        for (const Store &s : stores) {
            if (std::memcmp(reinterpret_cast<const void *>(base + s.maker), s.code, sizeof s.code) != 0) return "another build of the game";
            if (*reinterpret_cast<const volatile std::uintptr_t *>(base + s.pool)) return "the game has made it already";
        }
        for (const Store &s : stores) {
            auto *at = reinterpret_cast<unsigned char *>(base + s.maker);
            DWORD old{}, none{};
            if (!VirtualProtect(at, sizeof s.code, PAGE_EXECUTE_READWRITE, &old)) return "the place could not be written";
            const std::uint32_t size = wanted, name = 0x5349584Du;  // "SIXM": no setting has it
            std::memcpy(at + sizeAt, &size, 4);  // first: until the name changes it means nothing
            std::memcpy(at + nameAt, &name, 4);
            VirtualProtect(at, sizeof s.code, old, &none);
            FlushInstructionCache(GetCurrentProcess(), at, sizeof s.code);
        }
        return nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return "the game could not be read";
    }
}

}  // namespace sixm::larp::script_room
