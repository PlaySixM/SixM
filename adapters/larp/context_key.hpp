#pragma once
#include <cstdint>
#include <optional>
// The context key (E) for SixM's own prompts: the apartment and pool hall doors (home_door_host.inl), the pool table's
// "E  Pool: play" and the shooter's power (pool_host.inl), and the minigolf putt (golf_host.inl). Tested headless
// (tests/home_door.cpp).
//
// Why not only the game's control: these prompts read PAD INPUT_CONTEXT_A (0x5181713D = joaat("INPUT_CONTEXT_A")), the
// pad's context button. LarpCity's keyboard layer (Larp\controls.ini) has `interact = none` and maps E to
// `enter_vehicle`, so on a keyboard nothing ever reaches INPUT_CONTEXT_A: pressing E at a door or table did nothing
// (2026-12-16).
// So the key is read from the keyboard too
// (E, only while the game window is in front), and the pad's button still works.
//
// One reading per frame (NativePresenter's frame loop), so every prompt sees the same press: `pressed` is true for the
// one frame the key went down (keyboard: down now and not at the last reading; pad: IS_CONTROL_JUST_PRESSED).
namespace sixm::larp_input {

/// No prompt of SixM's (door, pool, furniture, msix.interact) shows or takes a key while the player cannot see it or does
/// not stand where they will: the teleport curtain, a placement on its way, down or dead, the game's own fade, the pause menu.
/// nullopt: the native did not return; that never hides them.
constexpr bool promptsHidden(bool curtain, bool placing, bool down, std::optional<bool> dead, std::optional<bool> fadedOut,
                             std::optional<bool> fadingOut, bool menu = false) noexcept {
    return curtain || placing || down || menu || dead.value_or(false) || fadedOut.value_or(false) || fadingOut.value_or(false);
}

struct ContextKey {
    bool down{};     ///< held this frame (keyboard E or the pad's button)
    bool pressed{};  ///< went down this frame
    /// The keyboard key at the last reading. Starts held: a key already down when SixM starts reading is no press.
    bool keyWas{true};
    bool queued{};   ///< the keyboard handler reported a press since the last reading (a tap shorter than a frame)

    void event(bool isDown, bool repeated) { queued = queued || (isDown && !repeated); }

    /// The key belongs to a page or the F8 menu now: what the handler reported is typing, not a press at a door.
    void elsewhere() { queued = false; }

    /// One reading while the game's pause menu or map is open: E is the menu's. A key still held as it closes is no press.
    void menu(bool keyboardDown) {
        queued = pressed = down = false;
        keyWas = keyboardDown;
    }

    /// One reading. keyboardDown: E is down and the game window is in front; padPressed/padDown: the game's control.
    void frame(bool keyboardDown, bool padPressed, bool padDown) {
        pressed = padPressed || ((keyboardDown || queued) && !keyWas);
        queued = false;
        keyWas = keyboardDown;
        down = keyboardDown || padDown;
    }
};

// ViceHook delivers keyboard transitions before the script fibers on the
// same tick thread. Preserve a whole down/up tap until the next prompt frame.
class FurnitureKey {
    bool active_{}, held_{}, queued_{};
    std::uint64_t at_{};
  public:
    // Only arm after one eligible frame. A key held on entry, after typing
    // or when switching windows is a baseline, never a new press.
    void reset() { active_ = held_ = queued_ = false; }
    void event(bool down, bool repeated, std::uint64_t now) {
        if (active_ && down && !held_ && !repeated) {
            queued_ = true;
            at_ = now;
        }
        held_ = down;
    }
    bool frame(bool allowed, bool down, std::uint64_t now) {
        if (!allowed) { reset(); return false; }
        const bool tap = queued_ && now >= at_ && now - at_ <= 500;
        const bool pressed = active_ && (tap || (down && !held_));
        queued_ = false;
        active_ = true;
        held_ = down;
        return pressed;
    }
};

}  // namespace sixm::larp_input
