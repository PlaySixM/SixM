#pragma once
// SixM Online: the game's minimap stays on screen during gameplay, on foot too, as in GTA Online (0.2.40).
//
// Why it hides: GTA VI's HUD setting "Minimap" defaults to Dynamic ("Minimap will display only when required for
// gameplay"): in a vehicle, with a destination (Settings > "Show Minimap with Destinations", Story Only by default),
// while wanted, or for a moment after the HUD reveal button. On foot with none of these it hides. That is the game's
// own rule, not a SixM bug: neither the SixM module nor the SixM Menu calls a radar or HUD visibility native.
//
// The mechanism: MAP::_SET_SHOW_MINIMAP_OVERRIDE(BOOL) 0xA1EA197B49682366, handler RVA 0x044C3CF0 on build
// 1794606036 (Xbox Series 1.0.2.1). The handler calls 0x1444ED850, which stores the bool in byte +0x488 of the
// minimap manager (global 0x1474FC260, the radar singleton _SET_RADAR_CONFIG_TYPE uses). It is a sticky flag, not a
// per-frame request. The story scripts set it to 1 while the minimap must show on foot and back to 0 at cleanup
// (billionairehouseattack: 1 when the escape starts, 0 when it ends; introboatchase: 1 before the boat sequence, 0 in
// its cleanup). ViceHook's table for this build lists it (args "b").
//
// The keeper shows it only in normal gameplay: the character is in the world (no loading screen, player switch or
// faded screen: CharacterCapture), no cutscene and the character creator is closed. IS_PLAYER_CONTROL_ON is not a
// gate: on this build it reads false during normal play on foot (in game, 0.2.40: "control 0" while walking; the far
// spawn dropped it for the same reason on 2026-12-13), so it hid the minimap all the time. Otherwise it gives the decision back to the game (FALSE), which hides the minimap for
// cutscenes and full-screen moments as always. The pause menu and map stop SixM's script while open. It re-asserts
// once a second, in case a game script clears the flag, and releases it when the SixM Online session ends.
#include <cstdint>

namespace sixm::larp::minimap {

inline constexpr std::uint64_t showOverrideNative = 0xA1EA197B49682366ull;  // MAP::_SET_SHOW_MINIMAP_OVERRIDE(BOOL)
inline constexpr std::uint32_t gameBuild = 1794606036u;                      // Xbox Series 1.0.2.1 (PE timestamp)
inline constexpr std::uint64_t reassertMs = 1000;
/// Leave fix (audit #27): the flag's byte, read before SixM first sets it so a release gives back what the game had (a
/// story sequence may have it on: billionairehouseattack, introboatchase). The minimap manager's global pointer (RVA,
/// VISE cam-hud-streaming: g_minimapMgr 0x1474FC260) and the byte the
/// handler 0x1444ED850 stores (+0x488). Read under SEH on this build only; a value other than 0 or 1 is not believed.
inline constexpr std::uint64_t managerRva = 0x074FC260;
inline constexpr std::uint64_t overrideOffset = 0x488;

/// What this frame looks like to the keeper.
struct Moment {
    bool online{};      ///< a live SixM Online session asks for it (PresentationRecord::gameMinimap)
    std::uint32_t build{};
    bool inWorld{};     ///< CharacterCapture::available: no loading screen, switch or faded screen
    bool cutscene{};    ///< _IS_CUTSCENE_PLAYING (or the read failed)
    bool control{};     ///< IS_PLAYER_CONTROL_ON, logged only: it reads false in normal play on this build
    bool creator{};     ///< the character creator is open (CreatorHost::active)
    bool menu{};        ///< the game's pause menu or its map is open
    bool hidden{};      ///< the server's [client.hud] hide lists "minimap": the game's own rule (vehicles only)
};

/// Normal gameplay in a SixM Online session on the supported build: the minimap shows.
inline bool wanted(const Moment &m) {
    return m.online && m.build == gameBuild && m.inWorld && !m.cutscene && !m.creator && !m.menu && !m.hidden;
}

/// The native call a frame needs: none, set the override (show), or clear it (give the decision back to the game).
enum class Call { none, show, release };

class Keeper {
  public:
    Call step(bool want, std::uint64_t now) {
        if (failed_) return Call::none;
        if (want) {
            if (applied_ && now < nextAssert_) return Call::none;
            applied_ = true;
            nextAssert_ = now + reassertMs;
            return Call::show;
        }
        if (!applied_) return Call::none;
        applied_ = false;
        return Call::release;
    }
    /// Before a show while SixM does not hold the flag: the value the game has now (0 or 1; -1 unknown).
    void remember(int previous) {
        if (!applied_) previous_ = previous == 0 || previous == 1 ? previous : -1;
    }
    /// What a release writes: the value the game had before SixM took the flag (unknown: 0, the game's own rule).
    int releaseValue() const { return previous_ == 1 ? 1 : 0; }
    int previous() const { return previous_; }
    /// The native did not return: off for this session, the game decides alone.
    void failed() { failed_ = true; applied_ = false; }
    /// A new session may try again.
    void reset() { failed_ = false; }
    bool shown() const { return applied_; }
    bool off() const { return failed_; }

  private:
    bool applied_{}, failed_{};
    int previous_{-1};
    std::uint64_t nextAssert_{};
};

}  // namespace sixm::larp::minimap
