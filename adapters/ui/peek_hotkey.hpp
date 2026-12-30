#pragma once
// SixM Online player list (Z): hotkey rules for a HUD that a key shows for a few seconds.
//
// A letter or digit hotkey belongs to the game only while no menu is open, so a page's text box
// (the lobby chat) still receives that letter. So do Enter (the chat sends on it) and Page Up / Page Down
// (the chat scrolls its history with them, 0.2.41; a pad's triggers send them too). F-keys stay game-owned.
// A "peek" resource opens on its key and closes by itself after `duration`; each press starts it
// again (the page reopens, so its fade-in plays again). Plain functions: no Windows or UI host.
#include <cstdint>
#include <string>

namespace sixm::ui {

// Map only deliberate Ctrl+Shift number-row presses to page keys. F8 belongs to
// the native menu. The host link receives the mapped key, never the typed digit.
constexpr std::uint32_t compact_page_key(std::uint32_t vk, bool ctrl, bool shift, bool alt,
                                         bool win, bool repeat, bool up) {
    if (!ctrl || !shift || alt || win || repeat || up) return 0;
    if (vk == '1') return 0x21; // Page Up
    if (vk >= '2' && vk <= '9' && vk != '8') return 0x70 + vk - '1';
    if (vk == '0') return 0x79; // F10
    if (vk == 0xbd) return 0x7a; // OEM minus
    if (vk == 0xbb) return 0x7b; // OEM plus
    return 0;
}

/// 0-9 and A-Z (Windows virtual keys equal their ASCII codes).
constexpr bool typing_key(std::uint32_t vk) { return (vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z'); }

/// Page Up and Page Down (VK_PRIOR, VK_NEXT): an open page's scroll keys.
constexpr bool page_scroll_key(std::uint32_t vk) { return vk == 0x21 || vk == 0x22; }

/// End and Delete: a server's page gets them when F2 to F6 are taken. In a text box they edit.
constexpr bool page_edit_key(std::uint32_t vk) { return vk == 0x23 || vk == 0x2E; }

/// The game takes `vk` for a resource with `hotkey` (instead of passing it to the focused page).
constexpr bool hotkey_owned(std::uint32_t hotkey, std::uint32_t vk, bool menu_open) {
    // While a page is open, letters, digits, Enter and the scroll keys belong to it (the chat box sends on Enter and
    // scrolls its history on Page Up / Page Down).
    return hotkey != 0 && hotkey == vk && !((typing_key(vk) || vk == 0x0D /* Enter */ || page_scroll_key(vk) || page_edit_key(vk)) && menu_open);
}

/// "Z", "F6", "key 13": how a hotkey is named in log lines.
inline std::string hotkey_name(std::uint32_t vk) {
    if (typing_key(vk)) return std::string(1, static_cast<char>(vk));
    if (vk >= 0x70 && vk <= 0x87) return "F" + std::to_string(vk - 0x6F);
    if (vk == 0x23) return "End";
    if (vk == 0x2E) return "Delete";
    return "key " + std::to_string(vk);
}

// A server's page gets F2-F6: the one it asks for, or a free one. F7 to F12 are taken on every PC: the port's first
// person view, performance panel and settings (F7, F9, F10) and the SixM Menu's F8, Noclip (F11) and first person (F12).
// A page there opened together with the port's own window (F10, 2026-12-24).
// With all five taken: End, then Delete (a server with more pages than keys). Insert is ViceHook's plugin reload,
// Home the SixM Menu's.
/// Bit of a key in the `used` mask below: F1 to F12, End, Delete.
constexpr std::uint32_t server_page_bit(std::uint32_t vk) {
    return vk >= 0x70 && vk <= 0x7B ? 1u << (vk - 0x70) : vk == 0x23 ? 1u << 12 : vk == 0x2E ? 1u << 13 : 0;
}
inline std::uint32_t server_page_key(std::uint32_t requested, std::uint32_t used) {
    if (requested < 0x71 || requested > 0x7B) return 0;
    const auto free = [used](std::uint32_t vk) { return !(used & server_page_bit(vk)); };
    if (requested <= 0x75 && free(requested)) return requested;
    for (auto vk : {0x72u, 0x73u, 0x71u, 0x74u, 0x75u, 0x23u, 0x2Eu})
        if (free(vk)) return vk;
    return 0;
}

class PeekTimer {
  public:
    static constexpr std::int64_t duration = 4000; ///< ms shown per press (ReVIvedMP shows its list for 4 s)
    void press(std::int64_t now) { until_ = now + duration; }
    [[nodiscard]] bool active() const { return until_ != 0; }
    /// True once when the time is up (the caller then closes the view).
    bool expire(std::int64_t now) {
        if (!until_ || now < until_) return false;
        until_ = 0;
        return true;
    }
    void clear() { until_ = 0; }

  private:
    std::int64_t until_ = 0;
};

} // namespace sixm::ui
