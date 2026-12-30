#pragma once
// SixM Online: the game's minimap and compass are not drawn over the pause menu and its map (0.2.47).
//
// Why they were: the world keeps running online while the menu is open (live_pause.hpp), so the game's HUD keeps running
// too. The rules that hide the two parts (below) have no case for the pause menu.
//
// How the game shows and hides its HUD (build 1.0.2.1, read in the exe, its UI scenes and the running game): every part has
// a visibility slot (the minimap 0x22, the compass 0x58), and every slot a list of rules, tried in order. Most rules ask
// whether a "context" is held: a table of {name hash, number of holders} in the object at [0A02D008]. The game's own code
// takes one with 00450A00 (holder*, context, alone) and gives it back with 015448E0 (holder*); both take the table's lock.
// The game does the same for its own scenes, and a holder that gives back leaves nothing behind.
//
// The context used here, B0881FA6, is in the rules of exactly two slots, the minimap's (hidden at once) and the compass's
// (faded out), before any rule that shows them. No code of the exe names it. The big map's page uses neither slot; its icons
// and the player's marker are its own. What its name is, is not known.
//
// Safe by construction: only where the two functions are byte for byte the known ones and the context is in the table (00450A00
// would write outside the table for one that is not). Held only while the menu is open; given back when it closes, when the
// session ends and when the module goes.
#include <array>
#include <cstddef>
#include <cstdint>

namespace sixm::larp::menu_hud {

inline constexpr std::uint32_t context = 0xB0881FA6u;
inline constexpr std::uint64_t contextsRva = 0xA02D008;  // the object's address: +8 table, +0x10 u16 how many
inline constexpr std::uint64_t takeRva = 0x450A00;       // void (u32 *holder, u32 context, bool alone)
inline constexpr std::uint64_t giveRva = 0x15448E0;      // void (u32 *holder)
inline constexpr std::uint32_t newHolder = 0xFFFFFFFFu;  // 00450A00 gives such a holder a number of its own
inline constexpr std::size_t mostContexts = 1024;        // 190 in this build
inline constexpr std::array<std::uint8_t, 77> takeCode{
    0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x8B, 0x39, 0x44, 0x89, 0xC3, 0x89, 0xD6, 0x83, 0xFF,
    0xFF, 0x75, 0x0A, 0x48, 0x89, 0xCF, 0xE8, 0x05, 0xCE, 0x06, 0x01, 0x8B, 0x3F, 0x89, 0xF9, 0xE8,
    0x2C, 0xCE, 0x06, 0x01, 0x84, 0xC0, 0x74, 0x1B, 0x48, 0x8B, 0x0D, 0xD9, 0xC5, 0xBD, 0x09, 0x89,
    0xFA, 0x41, 0x89, 0xF0, 0x41, 0x89, 0xD9, 0x48, 0x83, 0xC4, 0x20, 0x5B, 0x5F, 0x5E, 0xE9, 0x2D,
    0x27, 0xE8, 0x01, 0x31, 0xC0, 0x48, 0x83, 0xC4, 0x20, 0x5B, 0x5F, 0x5E, 0xC3};
inline constexpr std::array<std::uint8_t, 39> giveCode{
    0x56, 0x48, 0x83, 0xEC, 0x20, 0x8B, 0x11, 0x83, 0xFA, 0xFD, 0x77, 0x15, 0x48, 0x89, 0xCE, 0x48,
    0x8B, 0x0D, 0x12, 0x87, 0xAE, 0x08, 0xE8, 0x15, 0x00, 0x00, 0x00, 0xC7, 0x06, 0xFE, 0xFF, 0xFF,
    0xFF, 0x48, 0x83, 0xC4, 0x20, 0x5E, 0xC3};

enum class Change { none, hidden, back, unknown, failed };
constexpr const char *text(Change c) {
    switch (c) {
        case Change::hidden: return "the pause menu is open: the game's minimap and compass are hidden";
        case Change::back: return "the pause menu is closed: the minimap and compass are back with the game";
        case Change::unknown: return "this game's HUD contexts are not the known ones; the minimap and compass stay over the menu";
        case Change::failed: return "a call of the game's did not return; the minimap and compass stay over the menu";
        default: return "";
    }
}

/// Holds the context while the menu is open. `Memory`: read(address, out, n). `Calls`: take(address, holder*, context) and
/// give(address, holder*), false when the game's function did not return. Must live in static storage.
class Hold {
  public:
    template <class M, class C> Change step(const M &m, C &calls, std::uint64_t base, bool menu) {
        if (!menu) return release(calls, base);
        if (off_ || !base) return Change::none;
        std::uint32_t holders{};
        const int there = find(m, base, holders);
        if (there == 0) return Change::none;  // the game has not made the table yet
        if (there < 0) { off_ = true; return held_ ? release(calls, base) : Change::unknown; }
        if (held_ && holders) return Change::none;
        // Not held yet; or held and nobody counts any more (another holder was there first and is gone): taken again.
        if (!known_) {
            if (!same(m, base + takeRva, takeCode) || !same(m, base + giveRva, giveCode)) { off_ = true; return Change::unknown; }
            known_ = true;
        }
        const bool again = held_;
        if (again && !calls.give(base + giveRva, &holder_)) return fail();
        holder_ = newHolder;
        if (!calls.take(base + takeRva, &holder_, context)) return fail();
        held_ = true;
        return again ? Change::none : Change::hidden;
    }
    /// Back to the game, if SixM holds it: the menu closed, the session ended or the module goes.
    template <class C> Change release(C &calls, std::uint64_t base) {
        if (!held_) return Change::none;
        held_ = false;
        const bool ok = calls.give(base + giveRva, &holder_);
        holder_ = newHolder;
        if (!ok) return fail();
        return Change::back;
    }
    bool held() const { return held_; }
    bool off() const { return off_; }

  private:
    Change fail() { off_ = true; held_ = false; return Change::failed; }
    template <class M, std::size_t N> static bool same(const M &m, std::uint64_t at, const std::array<std::uint8_t, N> &code) {
        std::array<std::uint8_t, N> now{};
        return m.read(at, now.data(), N) && now == code;
    }
    /// 1: the context is in the table, with its holders. 0: no table yet. -1: not the known table.
    template <class M> static int find(const M &m, std::uint64_t base, std::uint32_t &holders) {
        std::uint64_t object{}, table{};
        std::uint16_t count{};
        if (!m.read(base + contextsRva, &object, 8)) return -1;
        if (!object) return 0;
        if (!m.read(object + 8, &table, 8) || !m.read(object + 0x10, &count, 2)) return -1;
        if (!table || !count) return 0;
        if (count > mostContexts) return -1;
        struct Entry { std::uint32_t name, holders; };
        static_assert(sizeof(Entry) == 8);
        std::array<Entry, mostContexts> all;
        if (!m.read(table, all.data(), count * sizeof(Entry))) return -1;
        for (std::size_t i = 0; i < count; ++i)
            if (all[i].name == context) { holders = all[i].holders; return 1; }
        return -1;
    }
    std::uint32_t holder_{newHolder};
    bool held_{}, known_{}, off_{};
};

}  // namespace sixm::larp::menu_hud
