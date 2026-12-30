#pragma once
// The phone's Contacts on a SixM body (0.2.46): the game's own app, showing Lucia's list, instead of closing the game.
//
// What the game does (its scripts, build 1.0.2.1; bytecode addresses). The phone keeps one contact list for each of
// player_jason, player_lucia and nate, always all three (the table is filled at program 047E6E6147FA3186, 04C3F9).
// "The current character's list" is a function of the program `shared` (hash 08D17348, 343DBF):
//     hash = GET_PLAYER_CHARACTER_HASH(PLAYER_ID());
//     if (!hash && an engine-wide flag) hash = 0x5B642E54;     // no list for that one either
//     return lists.find(hash) ? its id : 0;
// A SixM body is no story character, so the id is 0, there is no list 0, and Contacts reads the missing list: address 8
// in `gamemodes` (hash 17CA1D94) at 2503C0. That is the crash players reported (larp-image+0x3de5770, the script
// interpreter): the 128 bytes of script in both crash reports are that place and no other in the game's 746 programs.
//
// The fix: while the player is on such a body, that function looks up player_lucia. Lucia, because the same screens
// already name every contact as Lucia knows them for anyone who is not Jason. Nine bytes of the loaded script change
// (memory only; no game file, archive or save): the hash is stored and the check jumped over, and the constant is
// Lucia's. Every encoding is taken from the same program (the constant 154 times, the jump 535, the store 22,936).
// Put back when the player is a story character again or leaves the session. The engine-wide flag is left alone: about
// 60 engine functions read it.
//
// Where the program is: its own header says so (hash, a pointer to its code right behind the header, the code's size).
// The first version read a table at a fixed address of the image; that table was empty in the running game (VODKA 0.8.1,
// 2026-12-24), so the fix never came on and Contacts closed the game. The search reads one word every 64 KB of the
// game's own heap, a slice a pass, about a second in all; the place found is checked again every two seconds.
//
// Fails closed, with one log line: another game build, a program that is not the expected one, or any other byte in the
// function, and nothing is written. Larp\mods\sixm-phone-contacts.off switches it off (the warning of 2f40e07 is then
// shown again, native_phone.hpp ContactsNotice).
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sixm::larp::phone_contacts {
inline constexpr std::uint32_t gameBuild = 1794606036u, imageSize = 0x0B06D000u;  // Xbox Series 1.0.2.1 (PE stamp, size)
inline constexpr std::uint64_t heapStart = 0x10000, heapEnd = 0x2000000000ull, step64K = 0x10000;  // where programs are loaded
inline constexpr std::uint32_t sharedProgram = 0x08D17348u, sharedCodeBytes = 10298695u;
inline constexpr std::uint64_t hashOff = 0x10, codeOff = 0xE8, codeBytesOff = 0xF8, codeStart = 0x180;
inline constexpr std::uint32_t function = 0x343DBF;                                    // bytecode address
inline constexpr std::uint32_t jason = 0x072B3FF4u, lucia = 0xD058819Fu, nate = 0x0C5B75FBu;  // who has a list
inline constexpr std::size_t length = 76;

/// The function as the game ships it. The operands of its three native calls are not compared (`native`): the game may
/// have bound them.
inline constexpr std::uint8_t stock[length] = {
    0x37, 0xAB, 0xD5,                                // 343DBF enter
    0x1F, 0xCD, 0x25, 0xEB, 0x37, 0x22, 0xC1, 0xB5,  // 343DC2 PLAYER_ID
    0x1F, 0xCD, 0x55, 0x66, 0x37, 0x22, 0xA4, 0xB5,  // 343DCA GET_PLAYER_CHARACTER_HASH
    0xA0, 0x87, 0x85,                                // 343DD2 hash = it, and keep it
    0xD7, 0x32, 0x61,                                // 343DD5 if (hash) goto 343DEB
    0x1F, 0xCD, 0x95, 0x47, 0x67, 0x99, 0xC1, 0xB5,  // 343DD8 the engine-wide flag
    0x20, 0xA6, 0x08,                                // 343DE0 if (!flag) goto 343DEB
    0xF6, 0xC2, 0xA1, 0xB2, 0xD3, 0x51,              // 343DE3 0x5B642E54
    0xB8, 0x65,                                      // 343DE9 hash = it
    0x03, 0x8B, 0xD5, 0x19, 0xB7, 0x3E, 0x5D, 0xE0, 0x68, 0x40, 0xAA, 0xC8, 0x06, 0x11,  // 343DEB lists.find(hash)
    0x20, 0xA6, 0x7C, 0x56, 0x3B, 0x8D, 0xE6,        // 343DF9 found: return its id
    0xDD, 0x0B, 0xB0, 0x17, 0xE0, 0x5E, 0x67, 0x67, 0x85, 0x8D, 0xE6};                   // 343E00 return 0
inline constexpr bool native(std::size_t i) { return (i >= 5 && i < 11) || (i >= 13 && i < 19) || (i >= 27 && i < 33); }

inline constexpr std::size_t constantAt = 38, branchAt = 19;
inline constexpr std::uint8_t constantStock[4] = {0xA1, 0xB2, 0xD3, 0x51}, constantLucia[4] = {0x3E, 0x71, 0x1F, 0xA6};
inline constexpr std::uint8_t branchStock[5] = {0xA0, 0x87, 0x85, 0xD7, 0x32};
inline constexpr std::uint8_t branchLucia[5] = {0xB8, 0x65, 0x69, 0x19, 0xA4};  // hash = it; goto 343DE3

/// Whether the game has a contact list for the character with this hash (0: a body that is no story character).
inline constexpr bool hasList(std::uint32_t character) { return character == jason || character == lucia || character == nate; }

enum class Found : std::uint8_t {
    stock,      ///< the game's own function
    patched,    ///< SixM's
    otherBuild,
    searching,  ///< not found so far, more of the heap to look at
    notLoaded,  ///< nowhere in the heap: the game has not loaded its scripts yet
    different,  ///< the program or the function is not the expected one
};
inline const char *text(Found f) {
    switch (f) {
        case Found::stock: return "the game's own";
        case Found::patched: return "SixM's";
        case Found::otherBuild: return "not this game build";
        case Found::searching: return "still looking for the phone's script";
        case Found::notLoaded: return "the game's scripts are not loaded yet";
        case Found::different: return "the phone's script is not the expected one";
    }
    return "?";
}

/// Where the search is, and the program once it is found.
struct Search {
    std::uint64_t program{}, cursor{heapStart};
    void restart() { program = 0, cursor = heapStart; }
};

/// The program's header at `p`: the hash, the code right behind it, the size of this build's program.
template <class M> bool header(const M &m, std::uint64_t p) {
    std::uint32_t hash = 0, bytes = 0;
    std::uint64_t code = 0;
    return m.read(p + hashOff, &hash, 4) && hash == sharedProgram && m.read(p + codeOff, &code, 8) && code == p + codeStart &&
           m.read(p + codeBytesOff, &bytes, 4) && bytes == sharedCodeBytes;
}

/// Finds the function in the game's loaded scripts. Reads only. `M` has read(address, out, n) and write(address, data, n),
/// both false when the memory is not there; peek(address, u32&), the same for one word of a region known to be there; and
/// region(from, begin, end): the next committed, readable stretch at or after `from`, false when there is none.
/// `budget`: how many places to look at in this call. `seen` (length bytes) gets the function as it is in memory, for the log.
template <class M> Found find(const M &m, std::uint64_t base, Search &search, std::uint64_t &at, int budget, std::uint8_t *seen = nullptr) {
    at = 0;
    const auto get = [&](std::uint64_t a, auto &v) { return a > 0x10000 && m.read(a, &v, sizeof v); };
    std::uint32_t pe = 0, stamp = 0, size = 0;
    if (!base || !get(base + 0x3C, pe) || pe < 0x40 || pe > 0x1000 || !get(base + pe + 8, stamp) ||
        !get(base + pe + 0x18 + 0x38, size) || stamp != gameBuild || size < imageSize) return Found::otherBuild;
    if (search.program && !header(m, search.program)) search.restart();  // the game loaded its scripts again
    constexpr std::uint64_t whole = codeStart + sharedCodeBytes;
    while (!search.program) {
        std::uint64_t begin = 0, end = 0;
        if (--budget < 0) return Found::searching;
        if (search.cursor >= heapEnd || !m.region(search.cursor, begin, end) || begin >= heapEnd) {
            search.restart();
            return Found::notLoaded;
        }
        std::uint64_t p = ((begin > search.cursor ? begin : search.cursor) + step64K - 1) & ~(step64K - 1);
        for (; p + whole <= end; p += step64K) {
            if (--budget < 0) {
                search.cursor = p;
                return Found::searching;
            }
            std::uint32_t hash = 0;
            if (m.peek(p + hashOff, hash) && hash == sharedProgram && header(m, p)) {
                search.program = p;
                break;
            }
        }
        if (!search.program) search.cursor = end;
    }
    const std::uint64_t code = search.program + codeStart;
    std::uint8_t now[length]{};
    if (!m.read(code + function, now, length)) return Found::different;
    if (seen) std::memcpy(seen, now, length);
    const auto same = [&](std::size_t from, const std::uint8_t *want, std::size_t n) { return !std::memcmp(now + from, want, n); };
    for (std::size_t i = 0; i < length; ++i) {
        const bool ours = (i >= branchAt && i < branchAt + sizeof branchStock) || (i >= constantAt && i < constantAt + sizeof constantStock);
        if (!ours && !native(i) && now[i] != stock[i]) return Found::different;
    }
    const bool branchIsStock = same(branchAt, branchStock, sizeof branchStock);
    if (!branchIsStock && !same(branchAt, branchLucia, sizeof branchLucia)) return Found::different;
    if (!same(constantAt, constantStock, sizeof constantStock) && !same(constantAt, constantLucia, sizeof constantLucia)) return Found::different;
    at = code + function;
    // Between the two (a write that stopped half way) counts as patched, so that putting it back is always done.
    return branchIsStock && same(constantAt, constantStock, sizeof constantStock) ? Found::stock : Found::patched;
}

/// Writes one of the two forms at `at` (from find) and reads it back. The order keeps the function valid after each
/// write: the constant is only reached through the branch in the patched form, and the branch is one aligned 8-byte
/// write (the game loads a program's code 16-byte aligned; anything else is refused).
template <class M> bool put(const M &m, std::uint64_t at, bool patched) {
    const std::uint64_t word = at + branchAt - 2;
    if (word % 8) return false;
    std::uint8_t eight[8]{};
    if (!m.read(word, eight, 8)) return false;
    std::memcpy(eight + 2, patched ? branchLucia : branchStock, 5);
    const auto constant = [&] { return m.write(at + constantAt, patched ? constantLucia : constantStock, 4); };
    const auto branch = [&] { return m.write(word, eight, 8); };
    if (patched ? !(constant() && branch()) : !(branch() && constant())) return false;
    std::uint8_t now[length]{};
    return m.read(at, now, length) && !std::memcmp(now + branchAt, patched ? branchLucia : branchStock, 5) &&
           !std::memcmp(now + constantAt, patched ? constantLucia : constantStock, 4);
}

/// When to do it. step() is called every pass; it returns a line for the log when something changed.
class Contacts {
  public:
    static constexpr std::uint64_t askMs = 250, checkMs = 2000, waitMs = 5000, tellMs = 60000;
    static constexpr int placesPerPass = 2048;

    void switchOff() { off_ = true; }
    /// Contacts can be opened on a SixM body: the warning is not needed.
    bool safe() const { return held_; }
    /// Time to ask the game who the player is.
    bool due(std::uint64_t now) const { return !off_ && now >= next_; }

    /// `character`: GET_PLAYER_CHARACTER_HASH now. `inSession`: connected, with a body in the world.
    template <class M> const char *step(const M &m, std::uint64_t base, bool inSession, std::uint32_t character, std::uint64_t now) {
        if (off_) return nullptr;
        next_ = now + askMs;
        const bool want = inSession && !hasList(character);
        if (want == held_ && now < check_) return nullptr;
        if (!want && !held_) return nullptr;
        check_ = now + checkMs;
        std::uint64_t at = 0;
        // Off is for good (a leave, the module's unload): the place is known then, one call does it.
        const Found f = find(m, base, search_, at, placesPerPass, seen_);
        if (f == Found::searching || f == Found::notLoaded) {  // the game took its scripts away: nothing of ours is left in them
            held_ = false, check_ = 0;
            if (f == Found::searching) next_ = now;
            else next_ = now + waitMs;
            if (!since_) since_ = now;
            if (told_ || now - since_ < tellMs) return nullptr;
            told_ = true;
            return "the phone's script was not found for a minute: Contacts is not safe yet, the warning stays";
        }
        since_ = 0;
        if (f != Found::stock && f != Found::patched) {
            held_ = false, off_ = true;
            return text(f);
        }
        if ((f == Found::patched) != want && !put(m, at, want)) {
            (void)put(m, at, false);
            held_ = false, off_ = true;
            return "the phone's script could not be written";
        }
        const bool changed = held_ != want;
        held_ = want;
        if (!changed) return nullptr;
        return want ? "Contacts shows Lucia's list while you are on a SixM body" : "Contacts is the game's own again";
    }
    bool off() const { return off_; }
    /// The function as last read (all zero: never), logged with a refusal.
    const std::uint8_t *seen() const { return seen_; }

  private:
    Search search_;
    std::uint64_t next_{}, check_{}, since_{};
    bool held_{}, off_{}, told_{};
    std::uint8_t seen_[length]{};
};
}  // namespace sixm::larp::phone_contacts
