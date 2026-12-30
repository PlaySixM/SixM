#pragma once
// SixM Online key bindings the player can change in the F8 menu (Online > Controls): the chat key and the player
// list key. Push to talk is the voice chat's own setting (shared/voice_settings.hpp pttKey). Plain data only.
//
// Who writes what (the same pattern as voice_settings.hpp):
//   * KeysRecord: the F8 menu proposes bindings and bumps `serial`. The network client owns the mapping and the
//     file (keys.cfg beside voice.cfg) and applies a record with a newer serial after check(); it never trusts it.
//   * KeyStatusRecord: the network client only: the bindings in effect, the serial it last applied and, when it
//     refused one, why. The menu shows it; the game-side HUD shows the bindings in its key hint.
// Both mappings are the client's (adapters/larp/observation_channel.hpp RecordChannel); the game side opens them for
// one read or write at a time. Nothing here reaches the server. C++17 (the menu builds with it).
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>

namespace sixm::keys {

inline constexpr std::uint32_t defaultChatKey = 0x59;     // Y (Enter is the game's confirm key and the F8 menu's select)
inline constexpr std::uint32_t defaultPlayersKey = 0x21;  // Page Up (the game binds Z: vehicle look behind)
inline constexpr std::uint32_t menuKey = 0x77;            // F8: the SixM Menu (fixed)

struct Bindings {
    std::uint32_t chat{defaultChatKey};
    std::uint32_t players{defaultPlayersKey};
    friend bool operator==(const Bindings &a, const Bindings &b) { return a.chat == b.chat && a.players == b.players; }
    friend bool operator!=(const Bindings &a, const Bindings &b) { return !(a == b); }
};

/// Menu -> client.
struct KeysRecord {
    static constexpr auto channelName = L"Keys";
    static constexpr std::uint32_t currentVersion = 1;
    std::uint32_t version{currentVersion}, pid{};
    std::uint64_t serial{}, stamp{};
    Bindings keys{};
};

/// Menu -> client: the F8 menu is open, rewritten every 250 ms while it is. The menu then has the controller, so a
/// controller chord for a server page (client/ui_overlay.cpp) waits.
struct MenuOpenRecord {
    static constexpr auto channelName = L"MenuOpen";
    static constexpr std::uint32_t currentVersion = 2;  // 2: typing
    static constexpr std::uint64_t staleMs = 1000;
    std::uint32_t version{currentVersion}, pid{};
    std::uint64_t stamp{};  ///< 0: closed
    std::uint64_t typing{};  ///< 1: a text box of the menu is open (letters are text, no key of SixM)
    /// Whether the game `game` said at most a second ago that its menu is open.
    [[nodiscard]] bool open(std::uint32_t game, std::uint64_t now) const {
        return version == currentVersion && pid == game && stamp && stamp <= now && now - stamp <= staleMs;
    }
};

/// Client -> menu and HUD.
struct KeyStatusRecord {
    static constexpr auto channelName = L"KeyStatus";
    static constexpr std::uint32_t currentVersion = 2;  // 2: pageKeys
    std::uint32_t version{currentVersion}, pid{};
    std::uint64_t stamp{}, applied{};  ///< applied: the newest serial the client took (or refused)
    Bindings keys{};                   ///< in effect
    char refused[96]{};                ///< why the last proposal was refused; empty when it was taken
    /// The F-keys that open (or show and hide) a SixM page on this server now: bit n is F(n+1). The F8 menu's Controls
    /// lists only these (0.2.41.5): SixM Online enables none of F2, F3, F4 and F6, and on VODKA an F6 that opens nothing
    /// in SixM unlocks VODKA's cursor (the mouse no longer turns the camera or aims).
    std::uint32_t pageKeys{};
};
/// Bit of KeyStatusRecord::pageKeys for F1-F12 (0 for any other key).
constexpr std::uint32_t pageKeyBit(std::uint32_t vk) { return vk >= 0x70 && vk <= 0x7B ? 1u << (vk - 0x70) : 0u; }

/// The keys chat and the player list may use. The game passes only F2-F12, Y and Page Up to SixM's pages (the
/// host input link's privacy rule: MSix-runtime host_input_link.hpp is_ui_hotkey, enforced in post_key). On Larp every
/// F-key is already someone's: SixM's pages F2-F6, the SixM Menu F8, F11 noclip and F12 first person, and Larp's own
/// F7 (first person), F9 (performance panel) and F10 (settings). Enter is the game's confirm key and selects in the F8
/// menu (report 2026-12-14: Enter in the menu opened chat). Y is free in Larp's key map. That leaves Y and Page Up.
inline constexpr std::uint32_t pageKeys[] = {0x59, 0x21};  // Y, Page Up
inline bool pageKey(std::uint32_t vk) {
    for (auto k : pageKeys)
        if (k == vk) return true;
    return false;
}

/// Windows virtual-key name as the game's own help text spells keys: "Enter", "Z", "F8", "PgUp", "Num 5".
inline std::string name(std::uint32_t vk) {
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) return std::string(1, char(vk));
    if (vk >= 0x70 && vk <= 0x87) return "F" + std::to_string(vk - 0x6F);
    if (vk >= 0x60 && vk <= 0x69) return "Num " + std::to_string(vk - 0x60);
    switch (vk) {
    case 0x01: return "Mouse 1";
    case 0x02: return "Mouse 2";
    case 0x04: return "Mouse 3";
    case 0x05: return "Mouse 4";
    case 0x06: return "Mouse 5";
    case 0x08: return "Backspace";
    case 0x09: return "Tab";
    case 0x0D: return "Enter";
    case 0x10: return "Shift";
    case 0x11: return "Ctrl";
    case 0x12: return "Alt";
    case 0x13: return "Pause";
    case 0x14: return "Caps Lock";
    case 0x1B: return "Esc";
    case 0x20: return "Space";
    case 0x21: return "PgUp";
    case 0x22: return "PgDn";
    case 0x23: return "End";
    case 0x24: return "Home";
    case 0x25: return "Left";
    case 0x26: return "Up";
    case 0x27: return "Right";
    case 0x28: return "Down";
    case 0x2D: return "Insert";
    case 0x2E: return "Delete";
    case 0x6A: return "Num *";
    case 0x6B: return "Num +";
    case 0x6D: return "Num -";
    case 0x6E: return "Num .";
    case 0x6F: return "Num /";
    case 0xA0: return "Left Shift";
    case 0xA1: return "Right Shift";
    case 0xA2: return "Left Ctrl";
    case 0xA3: return "Right Ctrl";
    case 0xA4: return "Left Alt";
    case 0xA5: return "Right Alt";
    case 0xBA: return ";";
    case 0xBB: return "=";
    case 0xBC: return ",";
    case 0xBD: return "-";
    case 0xBE: return ".";
    case 0xBF: return "/";
    case 0xC0: return "`";
    case 0xDB: return "[";
    case 0xDC: return "\\";
    case 0xDD: return "]";
    case 0xDE: return "'";
    default: break;
    }
    char hex[16];
    std::snprintf(hex, sizeof(hex), "Key 0x%02X", unsigned(vk & 0xFF));
    return hex;
}

/// Keys no binding may take, and who has them: SixM's own pages and menu, and keys a player needs to type or leave
/// a page with. Returns nullptr when vk is free for a SixM binding.
inline const char *reserved(std::uint32_t vk) {
    switch (vk) {
    case 0x00: return "no key";
    case 0x01: case 0x02: return "the mouse buttons the game aims and shoots with";
    case 0x08: return "Backspace (typing)";
    case 0x1B: return "Esc (it closes pages and the pause menu)";
    case 0x5B: case 0x5C: return "the Windows key";
    case 0x71: return "the character page (F2)";
    case 0x72: return "the inventory (F3)";
    case 0x73: return "the bank (F4)";
    case 0x74: return "the HUD (F5)";
    case 0x75: return "the Online menu (F6)";
    case menuKey: return "the SixM Menu (F8)";
    default: return vk > 0xFE ? "no key" : nullptr;
    }
}

/// Whether `proposed` may replace `current`, given the push-to-talk key in effect (pttKey, 0: none). On refusal
/// `why` says why in a sentence for the player.
inline bool check(const Bindings &proposed, std::uint32_t pttKey, std::string *why) {
    auto refuse = [&](std::string text) {
        if (why) *why = std::move(text);
        return false;
    };
    using Row = std::pair<std::uint32_t, const char *>;
    for (const Row &row : {Row{proposed.chat, "Chat"}, Row{proposed.players, "Player list"}}) {
        const std::uint32_t vk = row.first;
        const char *what = row.second;
        if (const char *who = reserved(vk)) return refuse(std::string(what) + " can't use " + who);
        if (!pageKey(vk)) return refuse(std::string(what) + " can use Y or PgUp: the game passes only those to SixM's pages");
        if (pttKey && vk == pttKey) return refuse(std::string(what) + " can't use " + name(vk) + ": it is your push-to-talk key");
    }
    if (proposed.chat == proposed.players) return refuse("Chat and the player list need different keys");
    if (why) why->clear();
    return true;
}

// ---- keys.cfg (owned by the client): one "key=value" per line; unknown keys and bad values are ignored ----
inline std::string serialize(const Bindings &b) {
    return "# SixM key bindings (Windows virtual-key codes)\nchat=" + std::to_string(b.chat) + "\nplayers=" + std::to_string(b.players) + "\n";
}

inline Bindings parse(std::string_view text) {
    Bindings b;
    while (!text.empty()) {
        const auto end = text.find('\n');
        auto line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.remove_suffix(1);
        const auto eq = line.find('=');
        if (line.empty() || line.front() == '#' || eq == std::string_view::npos) continue;
        const auto key = line.substr(0, eq), value = line.substr(eq + 1);
        if (value.empty() || value.size() > 3) continue;
        std::uint32_t n = 0;
        bool digits = true;
        for (char c : value) {
            if (c < '0' || c > '9') digits = false;
            else n = n * 10 + std::uint32_t(c - '0');
        }
        if (!digits || reserved(n) || !pageKey(n)) continue;
        if (key == "chat") b.chat = n;
        else if (key == "players") b.players = n;
    }
    if (b.chat == b.players) b = Bindings{};
    return b;
}

}  // namespace sixm::keys
