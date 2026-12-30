#pragma once
// SixM Online: the ped personality of a creator body (0.2.42, "heavy characters can't run").
//
// What the game does (static reading of game_scarlett_master.exe 1.0.2.1; data from packs/base/data/metapeds.zmt and
// data/metadata/pedpersonality.zmt, exported with OpenRage):
//   * When control moves into a ped (_CHANGE_PLAYER_TO_PED 0x0AB768C90340657C, core switch at RVA 0x01EBA830), the game
//     picks that ped's personality again (RVA 0x00B4B0E0 -> 0x00B4B2C0): a ped that is the player gets its model's
//     PlayerPersonality (metapeds.zmt, archetype +0x174) when the model has one, else the model's own ambient
//     personality (+0x170, resolved through CompoundPersonalities). Jason and Lucia get player_jason / player_lucia.
//   * The ped is then marked as the player's (the switch passes the player's flags to RVA 0x05BDB450 -> 0x01DD5FA0:
//     personality component +0x2B bit 1, mirrored into the entity flag table; the old body's mark is cleared),
//     and _SET_PED_PERSONALITY (handler 0x04BDA380 -> 0x05E8ECE0) refuses any ped with that mark: it returns normally
//     and changes nothing. That is why 0.2.41b's carry logged "the player's D058819F, the new body's 40F1AA09 ->
//     40F1AA09 (set 1)": the native was called after control moved and the game kept the body's own personality.
//   * Behind the refusal the native calls the game's own setter (RVA 0x00B4B170: u32 ECS id, u32 personality hash), the
//     same routine the game uses itself. Called directly it sets the personality of the player's ped too; the game
//     picks one again only at the next switch of control.
// The arcade player models that could only walk (ag_beu_player01/03, retired in 0.2.41.1) are the only playable people
// whose model gives the player an arcade personality (joaat "player_arcade_male" 0x5CF82C83 /
// "player_arcade_female" 0x94700FD3, BehaviorFlags 0xF0020: bits 0x40000 and 0x80000 that no lead and no ambient
// personality of the creator's 1,018 people has). Of the creator's people only ag_tss_player01_m_00 (Online C) still
// gets it. So a SixM body gets the personality of the lead of its build (player_jason for a man, player_lucia for a
// woman): the personality the game itself gives its female online player model (ag_tss_player02_f_00's
// PlayerPersonality is player_lucia), and the one the story character runs and sprints with.
//
// Safety: the PE stamp and size and the first bytes of the resolver and the setter are checked before the first call
// (nothing is ever called on a mismatch); every call is under SEH and one fault turns this off for the session.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include "body_shape.hpp"

namespace sixm::larp::ped_personality {
inline constexpr uint64_t setterRva = 0x00B4B170;  // void (u32 ECS id, u32 personality hash)
inline constexpr unsigned char setterPrologue[10] = {0x56, 0x57, 0x48, 0x83, 0xEC, 0x28, 0x89, 0xCF, 0x89, 0xD1};
inline constexpr uint32_t jason = 0x072B3FF4u;        // joaat("player_jason")
inline constexpr uint32_t lucia = 0xD058819Fu;        // joaat("player_lucia")
inline constexpr uint32_t arcadeMale = 0x5CF82C83u;   // joaat("player_arcade_male")
inline constexpr uint32_t arcadeFemale = 0x94700FD3u; // joaat("player_arcade_female")

/// The personality a SixM body gets: the lead of its build ('f' Lucia, anything else Jason).
inline constexpr uint32_t leadFor(char body) noexcept { return body == 'f' ? lucia : jason; }
inline const char *nameOf(uint32_t h) noexcept {
    switch (h) {
    case jason: return "player_jason";
    case lucia: return "player_lucia";
    case arcadeMale: return "player_arcade_male";
    case arcadeFemale: return "player_arcade_female";
    }
    return "the model's own";
}

/// The build gate: the PE stamp and size, the ped resolver's and the setter's first bytes. Reads only. `M` has
/// read(address, out, n).
template <class M> const char *gate(const M &m, uint64_t base) {
    uint32_t pe = 0, stamp = 0, size = 0;
    auto rd = [&](uint64_t a, uint32_t &v) { return a > 0x10000 && m.read(a, &v, sizeof v); };
    if (!base || !rd(base + 0x3C, pe) || pe < 0x40 || pe > 0x1000 || !rd(base + pe + 8, stamp) || !rd(base + pe + 0x18 + 0x38, size))
        return "the game image can't be read";
    if (stamp != body_shape::gameBuild || size < body_shape::imageSize) return "needs game build 1.0.2.1";
    auto same = [&](uint64_t rva, const unsigned char *bytes, size_t n) {
        unsigned char now[16]{};
        return n <= sizeof(now) && m.read(base + rva, now, n) && std::memcmp(now, bytes, n) == 0;
    };
    if (!same(body_shape::resolveRva, body_shape::resolvePrologue, sizeof body_shape::resolvePrologue) ||
        !same(setterRva, setterPrologue, sizeof setterPrologue))
        return "the game's personality routine isn't where build 1.0.2.1 has it";
    return nullptr;
}

/// Sets personality `hash` on the ped with script reference {a, b} through the game's own setter. `M` has
/// resolve(a, b, out CPed*), read(address, out, n) and setPersonality(ecs, hash) (false: it faulted). Returns false when
/// the ped can't be found; `fault` is set when a game call faulted.
template <class M> bool apply(const M &m, uint64_t a, uint64_t b, uint32_t hash, bool &fault) {
    fault = false;
    uint64_t cped = 0;
    if (!m.resolve(a, b, cped)) { fault = true; return false; }
    uint32_t ecs = 0;
    if (!cped || !m.read(cped + body_shape::ecsOffset, &ecs, sizeof ecs) || !ecs) return false;
    if (!m.setPersonality(ecs, hash)) { fault = true; return false; }
    return true;
}

/// When the player's SixM body gets the wanted personality (again): at once for a new body, then a check every
/// checkMs; the game picks one again on its own only at a switch of control, so a re-apply should be rare. At most
/// maxPerWindow re-applies a minute, then it gives up until the body or the wish changes. Pure rules, no game calls.
class Keeper {
  public:
    static constexpr uint64_t checkMs = 2000;
    static constexpr uint64_t windowMs = 60000;
    static constexpr int maxPerWindow = 5;
    enum class Act { none, apply, giveUp };

    void reset() { *this = Keeper{}; }
    uint32_t want() const { return want_; }
    int applies() const { return applies_; }
    /// One pass for body `ped` (0: the player is not in a SixM body) that should have `want` and reads `current`
    /// (`known` false: no answer, nothing is done).
    Act update(uint64_t now, uint64_t ped, uint32_t want, uint32_t current, bool known) {
        if (!ped || !want) { reset(); return Act::none; }
        if (ped != ped_ || want != want_) {
            reset();
            ped_ = ped, want_ = want;
        }
        if (now < next_) return Act::none;
        next_ = now + checkMs;
        if (!known || current == want) return Act::none;
        if (gaveUp_) return Act::none;
        if (!windowStart_ || now - windowStart_ >= windowMs) windowStart_ = now, inWindow_ = 0;
        if (inWindow_ >= maxPerWindow) {
            gaveUp_ = true;
            return Act::giveUp;
        }
        ++inWindow_;
        ++applies_;
        return Act::apply;
    }

  private:
    uint64_t ped_{}, next_{}, windowStart_{};
    uint32_t want_{};
    int inWindow_{}, applies_{};
    bool gaveUp_{};
};
}  // namespace sixm::larp::ped_personality

#if defined(_WIN32) && defined(_MSC_VER)
namespace sixm::larp::ped_personality {
/// The running game: body_shape's reads and resolver plus the setter, every call under SEH.
struct GameMemory : body_shape::ImageMemory {
    bool setPersonality(uint32_t ecs, uint32_t hash) const noexcept {
        __try { reinterpret_cast<void(__fastcall *)(uint32_t, uint32_t)>(base + setterRva)(ecs, hash); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
};
}  // namespace sixm::larp::ped_personality
#endif
