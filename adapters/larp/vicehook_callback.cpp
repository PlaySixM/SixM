// The upstream-generated native header is an external build input. Attribution
// and applicable notices are recorded in docs/ASSIGNMENT_013.md.
#include <natives.h>
#ifdef SIXM_HANDSET_LAB
#include "../../tools/phone-host/link.hpp"
#endif
#include "native_health.hpp"
#include "downed_policy.hpp"
#include "death_screen.hpp"  // 0.2.46: black from a death to the server's place
#include "../../shared/server_rules.hpp"
#include "heat_records.hpp"
#include "vehicle_presentation.hpp"
#include "vehicle_follow.hpp"
#include "flight_bike.hpp"
#include "vehicle_look_records.hpp"
#include "vehicle_look_apply.hpp"
#include "car_parts.hpp"  // no crash after parts were changed on a car nobody saw (car_parts_host.inl)
#include "ped_follow.hpp"
#include "world_walk.hpp"
#include "native_lock.hpp"    // a faulted native must not keep the game's script lock (the freeze of 12-24)
#include "world_settled.hpp"  // the one gate before natives that walk the game's object lists
#include "motion_estimate.hpp"  // smooth sync B: the local player every frame
#include "replica_smoothing.hpp"  // 0.2.43 smooth replicas: NPCs, traffic and player cars
#include "npc_roles.hpp"  // shared pedestrians (0.2.43): npc_host.inl
#include "npc_fight_roles.hpp"  // shared world v1: NPC fights, adopted clerks (npc_host.inl), crew dispatch (dispatch_host.inl)
#include "traffic_roles.hpp"  // shared traffic and parked cars (0.2.43): traffic_host.inl
#include "ambient_rules.hpp"  // 0.2.43 fix 2: only the server's entities (npc_host.inl, traffic_host.inl, ambient_sweep.inl)
#include "ambient_pressure.hpp"
#include "teleport_curtain.hpp"  // 0.2.43 teleport prewarm: dark until the destination's people and cars are there
#include "menu_mailbox.hpp"
#include "creator_catalogue.hpp"
#include "creator_records.hpp"
#include "social_records.hpp"
#include "social_gate.hpp"
#include "power_gate.hpp"
#include "arena_gate.hpp"
#include "power_flight.hpp"
#include "follow_camera.hpp"  // the camera behind a hovering bike (hover_host.inl)
#include "power_beam_view.hpp"
#include "../../shared/hero_input.hpp"
#include "body_lean.hpp"
#include "power_records.hpp"  // powers (powers_host.inl)
#include "power_move_records.hpp"  // super strength (power_moves_host.inl)
#include "hex_records.hpp"  // the hexlord (hex_host.inl)
#include "hex_draw.hpp"
#include "hex_paint.hpp"
#include "replica_lookup.hpp"
#include "pool_records.hpp"
#include "furniture_records.hpp"
#include "house_records.hpp"
#include <map>
#include <set>
#include <memory>
#include <cctype>
#include "appearance_observation.hpp"
#include "spawn_placement.hpp"
#include "place_readback.hpp"  // 0.2.47: a placement is done when the player was read at the place
#include "lifecycle_counts.hpp"
#include "remote_lease.hpp"
#include "visibility_watch.hpp"  // owner's live test: nothing the module shows stays hidden
#include "gameplay_observation.hpp"
#include "combat_observation.hpp"
#include "weapon_observation.hpp"  // 0.2.43 weapon sync (weapon_host.inl)
#include "robbery_channel.hpp"  // 0.2.43 shared robberies (robbery_host.inl)
#include "robbery_world_channel.hpp"  // 0.2.43 shared robbery world state (robbery_world_host.inl)
#include "hover_look.hpp"     // Skyhook hoverbike (hover_host.inl)
#include "hover_fx.hpp"       // its look (hover_skin_host.inl)
#include "hover_records.hpp"  // its rockets: the channels and what one screen shows
#include "../../shared/hoverbike.hpp"
#include "../../shared/hover_hold.hpp"
#include "../../shared/frame_clock.hpp"  // the game's own frame step, for what is placed on every frame
#include "lightning.hpp"        // flashes for the thunder weathers
#include "robbery_room.hpp"     // 0.2.43 robbery earnings: room in a $20,000 pocket (wallet_host.inl)
#include "remote_weapons.hpp"
#include "replica_states.hpp"  // 0.2.44 player states (player_state_host.inl)
#include "player_state_channel.hpp"
#include "player_shield.hpp"
#include "melee_hits.hpp"
#include "player_actions.hpp"
#include "home_door.hpp"
#include "context_key.hpp"
#include "scripted_anim_script.hpp"  // the game's animation clips on a ped (scripted_anim_host.inl)
#include "interact_records.hpp"  // 0.2.46 msix.interact: the press-E prompts (prompt_box.inl, interact_host.inl)
#include "interact_clips.hpp"  // and the clips of its reactions
#include "npc_pose.hpp"  // hands up and cowering, as clips
#include "key_taps.hpp"
#include "hex_wheel.hpp"
#include "../../shared/presentation_record.hpp"
#include "../../shared/map_legend.hpp"
#include "../../shared/text_markup.hpp"
#include "hud_text.hpp"
#include "native_hud.hpp"
#include "presenter_text.hpp"
#include "chat_box_host.hpp"
#include "native_cash.hpp"
#include "own_folder.hpp"
#include "map_filter.hpp"
#include "map_tab.hpp"
#include "wallet_float.hpp"
#include "open_places.hpp"
#include "wallet_mirror.hpp"
#include "wallet_seed.hpp"
#include "wallet_observation.hpp"
#include "wallet_sync.hpp"
#include "golf_records.hpp"
#include "arena_draw.hpp"
#include "arena_hud.hpp"
#include "arena_arms.hpp"
#include "arena_player.hpp"
#include "arena_records.hpp"
#include "arena_test_scene.hpp"
#include "hud_boxes.hpp"
#include "stream_seam.hpp"
#include "script_room.hpp"
#include "../../shared/rage_key.hpp"
#include "golf_putt.hpp"
#include "body_shape.hpp"
#include "ped_personality.hpp"
#include "face_shape.hpp"
#include "hero_pose_game.hpp"  // our own body poses (hero_pose_host.inl)
#include "hero_clips.hpp"
#include "hero_demo.hpp"
#include "hero_test_poses.hpp"
#include "model_looks.hpp"
#include "creator_outfits.hpp"
#include "creator_pieces.hpp"
#include "piece_looks.hpp"
#include "native_frontend.h"
#include "native_pause_page.hpp"
#include "native_phone.hpp"
#include "menu_hud.hpp"
#include "phone_contacts.hpp"
#include "live_pause.hpp"
#include "player_contact.hpp"
#include "frame_cost.hpp"
#include "deferred_log.hpp"
#include "draw_tally.hpp"
#include "minimap_keeper.hpp"
#include "quit_plan.hpp"   // F8 Leave and Quit Game (quit_host.inl)
#include "leave_plan.hpp"  // leaving SixM Online: one routine puts back what SixM changed (leave_host.inl)
#include <algorithm>
#include <string>
#include <vector>
#include <cstdio>
#include <atomic>
#include <cmath>
#include <cstring>
#include <numbers>
#include <msix/runtime/sdk/consumer.hpp>

#ifdef SIXM_HOST_UI_LINK
#include <msix/runtime/ui_bridge/host_input_link.hpp>
#include "../ui/peek_hotkey.hpp"
#endif

namespace sixm::larp {
// Per-subsystem cost of this module on the script fiber, one "SixM perf" line every 10 s (frame_cost.hpp).
perf::FrameCost frameCost;
// ViceHook serializes and flushes every write. Never wait for it on a game thread.
DeferredLog diagnostics;
inline void logLine(const char* utf8) {
    diagnostics.push(utf8);
}
// Larp\mods\sixm-trace.flag: per-tick remote evidence lines for trials (tools/larp-check C008 evidence). Without
// it, those lines are written at most every 2 s per remote player.
bool traceEvidence = false;
constexpr uint64_t evidenceEveryMs = 2000;
// The presentation permit is a named event the client owns; opening, waiting on and closing it is three system
// calls, and the frame loop asked for it once per remote player per frame. One answer serves for 8 ms.
bool permittedNow() {
    static std::int64_t until{};
    static bool value{};
    static const std::int64_t span = perf::qpcFrequency() * 8 / 1000;
    const auto now = perf::qpc();
    if (now < until) return value;
    value = presentationPermitted(GetCurrentProcessId());
    until = now + span;
    return value;
}
// NPC loot (0.2.42 fix): the game's wallet kept low where the server credits loot (wallet_float.hpp). The gameplay
// snapshot reports its count, CombatHost lowers it.
WalletFloat walletFloat;
// [economy] game_wallet = "mirror" (wallet_mirror.hpp): the gameplay snapshot reports the wallet without SixM's own
// writes, WalletHost (wallet_host.inl) writes it.
WalletMirror walletMirror;
// Leaving SixM Online (leave_plan.hpp StoryCash): the story character's own cash, read at the join before SixM writes the
// wallet, put back by the leave routine (leave_host.inl). CombatHost and WalletHost say when they wrote the wallet.
leave::StoryCash storyCash;
namespace {
// The game-drawn lobby chat box (chat_box_host.hpp, 0.2.41.2): its keys come first.
ChatBoxHost chatBox;
// The pool table's prompt shows or the player plays pool (pool_host.inl): the pool hall door's prompt, on the same
// context key and often at the same spot, waits (NativePresenter::drawDoor).
bool poolHoldsContextKey = false;
// The table the server says the player is near (online.pool.near, pool_host.inl), for the pool hall door's prompt
// beside it (home_door_host.inl): a player who cannot reach the table goes in from where they stand.
struct PoolNearTable {
    bool set{};
    float x{}, y{}, z{};
} poolNearTable;
// The context key (E) for SixM's prompts, read once a frame (context_key.hpp: E on the keyboard, or the pad's
// INPUT_CONTEXT_A, which LarpCity's keyboard layer never sends). Doors, pool and minigolf read it.
constexpr Hash kContextControl = 0x5181713Du;  // joaat("INPUT_CONTEXT_A")
sixm::larp_input::ContextKey contextKey;
sixm::larp_input::FurnitureKey furnitureKey;
#include "prompt_box.inl"
sixm::larp_input::KeyTaps keyTaps;
std::atomic<bool> keyTapsRun{};
sixm::larp_input::PowerKeys powerKeys;
sixm::larp_input::HoverKeys hoverKeys;
HexKeys hexKeys;
HANDLE keyTapsThread{};
/// The keys SixM and the F8 menu listen to: navigation, digits, letters, the number pad, function keys, punctuation.
template <class F> void eachTapKey(F &&f) {
    for (const unsigned vk : {VK_BACK, VK_RETURN, VK_ESCAPE, VK_SPACE, VK_DELETE}) f(vk);
    for (unsigned vk = VK_PRIOR; vk <= VK_DOWN; ++vk) f(vk);
    for (unsigned vk = '0'; vk <= '9'; ++vk) f(vk);
    for (unsigned vk = 'A'; vk <= 'Z'; ++vk) f(vk);
    for (unsigned vk = VK_NUMPAD0; vk <= VK_F12; ++vk) f(vk);
    for (unsigned vk = VK_OEM_1; vk <= VK_OEM_2; ++vk) f(vk);
    for (unsigned vk = VK_OEM_4; vk <= VK_OEM_7; ++vk) f(vk);
}
/// The keys as they are, like ViceHook's own reading: GetAsyncKeyState answers nothing while a page or the menu keeps the
/// keyboard from the game, and those are where a tap matters too.
using KeyStateFn = SHORT(WINAPI *)(int);
KeyStateFn realKeyState() {
    const HMODULE w = GetModuleHandleW(L"win32u.dll");
    const auto f = w ? reinterpret_cast<KeyStateFn>(GetProcAddress(w, "NtUserGetAsyncKeyState")) : nullptr;
    return f ? f : &GetAsyncKeyState;
}
DWORD WINAPI sampleKeyTaps(void *) {
    const KeyStateFn state = realKeyState();
    while (keyTapsRun) {
        DWORD pid{};
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        const bool front = pid == GetCurrentProcessId();
        eachTapKey([&](unsigned vk) { keyTaps.sample(vk, front && (state(int(vk)) & 0x8000) != 0, front); });
        const auto down = [&](int vk) { return front && (state(vk) & 0x8000) != 0; };
        powerKeys.sample(down, GetTickCount64());
        hoverKeys.sample(down, GetTickCount64());
        hexKeys.sample(down, GetTickCount64());
        Sleep(front ? 4 : 50);
    }
    return 0;
}
/// msix.interact's keys (interact_host.inl, declared after the hosts it needs).
void interactKey(DWORD key, bool up, bool repeated, std::uint64_t now);
void interactKeysElsewhere();
bool furnitureKeyboardActive() {
    DWORD pid{};
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId() &&
           !((GetAsyncKeyState(VK_CONTROL) | GetAsyncKeyState(VK_MENU) | GetAsyncKeyState(VK_SHIFT) |
              GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000);
}
#ifdef SIXM_HOST_UI_LINK
namespace mui = msix::rt::ui;
mui::HostInputLink uiLink;
bool uiKeys{};
/// A SixM page (F2-F6, the character page) has the input but the game window kept the focus: Windows refused the
/// SixM client's overlay the foreground (the key that opened the page reached it late; the player Alt+Tabbed back or
/// clicked the title bar). The game, the foreground process, may hand it over: then the page gets the typing and the
/// game is not left with no keys and nothing to type into. Only to the client's own overlay window, only while it
/// accepts the keyboard (no WS_EX_NOACTIVATE: a page is open), at most every 150 ms.
void giveOverlayKeyboard(DWORD overlayPid, bool phonePanel) {
    static ULONGLONG next{};
    const ULONGLONG now = GetTickCount64();
    if (now < next) return;
    next = now + 150;
    DWORD fgPid{};
    const HWND foreground = GetForegroundWindow();
    GetWindowThreadProcessId(foreground, &fgPid);
    if (!overlayPid || fgPid != GetCurrentProcessId()) return;
    const auto windowClass = phonePanel ? L"SixMPhonePanel" : L"MSixUiOverlayWindow";
    for (HWND w = FindWindowExW(nullptr, nullptr, windowClass, nullptr); w;
         w = FindWindowExW(nullptr, w, windowClass, nullptr)) {
        DWORD pid{};
        GetWindowThreadProcessId(w, &pid);
        if (pid != overlayPid || !IsWindowVisible(w) || (GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_NOACTIVATE)) continue;
        if (GetForegroundWindow() == foreground) SetForegroundWindow(w);
        return;
    }
}
static phone::MarketKeys marketKeys;
#ifdef SIXM_HANDSET_LAB
static LONG64 volatile handsetLastActive{};
static bool handsetOwnsKeyboard() {
    auto stamp=InterlockedCompareExchange64(&handsetLastActive,0,0);
    return stamp && GetTickCount64()-stamp<500 && handset::foreground(GetCurrentProcessId());
}
#endif
void uiKey(DWORD key, WORD, BYTE, BOOL, BOOL alt, BOOL repeated, BOOL up) {
    promptBoard.device(key, up != FALSE);
    marketKeys.key(key, !up);
#ifdef SIXM_HANDSET_LAB
    if(handsetOwnsKeyboard()) { furnitureKey.reset(); return; }
#endif
    if (uiLink.host_block_flags() & (phonePanelPadAll | phonePanelActivate)) {
        furnitureKey.reset();
        interactKeysElsewhere();
        return;
    }
    const auto now = GetTickCount64();
    if (chatBox.key(key, !up, now)) { // Includes a chat key rebound to H.
        furnitureKey.reset();
        interactKeysElsewhere();
        return;
    }
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    if (key == 'E') contextKey.event(!up && !alt && !ctrl, repeated != FALSE);
    if (alt || ctrl || shift) interactKeysElsewhere();
    else interactKey(key, up != FALSE, repeated != FALSE, now);
    if (key == 'H') {
        if (alt || ctrl || shift || chatBox.closing() || !furnitureKeyboardActive() ||
            (uiLink.host_block_flags() & (mui::kHostBlockKeyboard | mui::kHostBlockPadNavigation)))
            furnitureKey.reset();
        else
            furnitureKey.event(!up, repeated != FALSE, now);
    }
    if (!alt && !shift && !ctrl)
        uiLink.post_key(key, !up, repeated && !up);
    else if (ctrl && shift) {
        const bool win = ((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) != 0;
        if (auto page = sixm::ui::compact_page_key(key, ctrl, shift, alt != 0, win, repeated != 0, up != 0))
            uiLink.post_key(page, true, false, true);
    }
}
/// What ViceHook's keyboard handler reports, and the taps it was too slow for (key_taps.hpp).
void uiKeyHandler(DWORD key, WORD repeats, BYTE scan, BOOL extended, BOOL alt, BOOL repeated, BOOL up) {
    keyTaps.handled(key, !up);
    uiKey(key, repeats, scan, extended, alt, repeated, up);
}
void uiMissedTaps() {
    eachTapKey([](unsigned vk) {
        if (!keyTaps.take(vk)) return;
        const bool letter = (vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z') || vk == VK_SPACE;
        if (letter && chatBox.isOpen()) return;  // typed text keeps its order; a late letter would land behind the next
        uiKey(vk, 1, 0, FALSE, FALSE, FALSE, FALSE);
        uiKey(vk, 1, 0, FALSE, FALSE, TRUE, TRUE);
    });
}
#endif
// The game's lock around script natives (native_lock.hpp): given back when a faulted native left it with this thread.
class NativeLockRepair {
    struct Memory {
        bool read(uint64_t a, void *out, size_t n) const { return native_cash::peek(a, out, n); }
    };
    int state{};         // 0 unchecked, 1 bound, -1 not this build
    int saidKept{};
    uint64_t lock{}, unlockAt{};
    unsigned repairs{};
    static bool threadNumber(uint32_t &out) noexcept {
        __try {
            const auto *blocks = reinterpret_cast<const uint64_t *>(__readgsqword(0x58));
            if (!blocks || !blocks[0]) return false;
            out = *reinterpret_cast<const uint32_t *>(blocks[0] + native_lock::threadNumberTls);
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    int kept{-1};        // the levels this thread held when the pass began (-1: not known)
    bool saidStart{};
    struct Game {
        uint64_t lock, unlockAt;
        bool word(uint64_t &out) const { return native_cash::peek(lock, &out, sizeof out); }
        bool depth(uint32_t &out) const { return native_cash::peek(lock + native_lock::depthOffset, &out, sizeof out); }
        bool unlock() const noexcept {
            __try {
                reinterpret_cast<void (*)(void *)>(unlockAt)(reinterpret_cast<void *>(lock));
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
    };

    bool bound() {
        if (!state) {
            const uint64_t base = reinterpret_cast<uint64_t>(getGameBase());
            if (!base) return false;
            lock = native_lock::bind(Memory{}, base);
            unlockAt = base + native_lock::unlockRva;
            state = lock ? 1 : -1;
            logLine(lock ? "SixM native lock: ready (a faulted native cannot keep the game's script lock)"
                         : "SixM native lock: not this game build: a faulted native can still freeze the game");
        }
        return state > 0;
    }

  public:
    /// The start of a pass (and of the callback): what this thread holds now is not the module's and is kept.
    void passStart() {
        if (!bound()) return;
        uint32_t me = native_lock::nobody;
        kept = threadNumber(me) ? native_lock::held(Game{lock, unlockAt}, me) : -1;
        if (!saidStart && kept >= 0) {  // once: whether the script thread comes to a plugin with the lock
            saidStart = true;
            char line[160];
            std::snprintf(line, sizeof line, "SixM native lock: this thread holds %d level(s) of the game's script lock at the start of a pass", kept);
            logLine(line);
        } else if (kept > 0 && kept != saidKept) {
            saidKept = kept;
            char line[160];
            std::snprintf(line, sizeof line, "SixM native lock: this thread now holds %d level(s) at the start of a pass (kept)", kept);
            logLine(line);
        }
    }
    /// `when`: "a native faulted" or "the end of a pass". Cheap when there is nothing to do: three reads.
    void check(const char *when) {
        if (!bound() || kept < 0) return;
        uint32_t me = native_lock::nobody;
        if (!threadNumber(me)) return;
        const int levels = native_lock::release(Game{lock, unlockAt}, me, kept);
        if (!levels) return;
        char line[240];
        if (levels > 0)
            std::snprintf(line, sizeof line, "SixM native lock: %s with the game's script lock held by this module: %d level(s) given back, %d kept from before the pass (repair %u; the game would have frozen)",
                          when, levels, kept, ++repairs);
        else std::snprintf(line, sizeof line, "SixM native lock: %s: the lock could not be read or given back", when);
        logLine(line);
    }
};
inline NativeLockRepair &nativeLockRepair() {
    static NativeLockRepair repair;
    return repair;
}
inline settled::World &worldSettled() {
    static settled::World world;
    return world;
}
/// GET_CLOSEST_OBJECT_OF_TYPE came back: the first time in a game run, and the first time with a real object, are in
/// the log. Until 2026-12-24 no log showed it returning at all.
inline void closestObjectReturned(const char *host, uint64_t model, bool found) {
    static bool first = false, real = false;
    if (first && (real || !found)) return;
    char line[200];
    std::snprintf(line, sizeof line, "SixM objects: GET_CLOSEST_OBJECT_OF_TYPE %s (host %s, model %016llX, %s)",
                  !first ? "returned for the first time in this game run" : "found a real object for the first time in this game run",
                  host, static_cast<unsigned long long>(model), found ? "found an object" : "found none");
    logLine(line);
    first = true;
    real = real || found;
}
bool returned() {
    const auto status = nativeLastCallStatus();
    if (status == VHCallStatus::Faulted) nativeLockRepair().check("a native faulted");
    return status == VHCallStatus::Returned;
}
// On VODKA 0.8.1 the old mobile-active check stayed false even in the
// directory and dealer. The actual ped phone task spans the full visit.
bool playerUsingPhone(Ped ped) {
    if (!ped.valid()) return false;
    constexpr uint64_t task = 0x7D0DA88AD501AD08ull; // IS_PED_RUNNING_MOBILE_PHONE_TASK
    static const bool supported = nativeExists(task) != FALSE;
    if (supported) {
        const auto active = vh::invoke<BOOL>(task, ped, FALSE);
        if (returned()) return (uint32_t(active) & 0xFF) != 0;
    }
    constexpr uint64_t legacy = 0x7030AF245D52AA90ull;
    static const bool fallback = nativeExists(legacy) != FALSE;
    if (!fallback) return false;
    const auto active = vh::invoke<BOOL>(legacy, ped);
    return returned() && (uint32_t(active) & 0xFF) != 0;
}
#include "vehicle_look_host.inl"
/// Where the F8 menu's own messages start on the screen now (SixMMenu.asi, src/notices.cpp); 0: it shows none.
float menuNoticeTop() {
    using Top = float(__cdecl *)();
    static HMODULE module{};
    static Top top{};
    if (const HMODULE now = GetModuleHandleW(L"SixMMenu.asi"); now != module) {
        module = now;
        top = now ? reinterpret_cast<Top>(GetProcAddress(now, "SixMMenuNoticeTop")) : nullptr;
    }
    return top ? top() : 0.f;
}
/// The F8 menu took back every starter weapon it gave (SixMMenu.asi, starter_weapons_menu.inl). No such menu: false.
bool menuWeaponsBack() {
    using State = int(__cdecl *)();
    const HMODULE module = GetModuleHandleW(L"SixMMenu.asi");
    const auto state = module ? reinterpret_cast<State>(GetProcAddress(module, "SixMMenuStarterWeapons")) : nullptr;
    return state && state() == 1;
}
/// The F8 menu is open (it says so four times a second, to the network client's record; shared/key_bindings.hpp).
bool menuOpenNow(ULONGLONG now) {
    static HeldChannel<keys::MenuOpenRecord> channel;
    static keys::MenuOpenRecord record{};
    static ULONGLONG next{};
    if (now >= next) {
        next = now + 50;
        if (!channel.read(GetCurrentProcessId(), record) && !channel.available(GetCurrentProcessId())) record = {};
    }
    return record.open(GetCurrentProcessId(), now);
}
bool gameMenuOpen();  // the pause menu or its map (LivePause), further down
void readContextKey() {
    DWORD pid{};
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    const bool keyboard = pid == GetCurrentProcessId() &&
#if defined(SIXM_HOST_UI_LINK) && defined(SIXM_HANDSET_LAB)
        !handsetOwnsKeyboard() &&
#endif
        (GetAsyncKeyState('E') & 0x8000) != 0;
    if (gameMenuOpen()) return contextKey.menu(keyboard);  // 0.2.47: E in the map walked the player through a door behind it
    bool typing = menuOpenNow(GetTickCount64());
#ifdef SIXM_HOST_UI_LINK
    typing = typing || (uiLink.host_block_flags() & mui::kHostBlockKeyboard) != 0;
#endif
    if (typing) contextKey.elsewhere();  // ViceHook's handler hears the keys the game does not get
    const BOOL padPressed = PAD::IS_CONTROL_JUST_PRESSED(0, kContextControl);
    const bool pressedOk = returned();
    const BOOL padDown = PAD::IS_CONTROL_PRESSED(0, kContextControl);
    const bool downOk = returned();
    contextKey.frame(keyboard, pressedOk && padPressed, downOk && padDown);
}

// Documented sample kits. A checked zero and an unavailable call have different meanings.
struct WornKitSample {
    std::array<uint32_t,3> states{};
    unsigned known{};
    bool operator==(const WornKitSample &) const = default;
};
template<class Read>
void recordWornKits(const char* role, uint64_t interval, uint64_t entity, uint64_t ticket,
                    std::optional<WornKitSample>& last, Read read) {
    WornKitSample sample;
    for (size_t i=0;i<wardrobeKits.size();++i)
        if (read(wardrobeKits[i],sample.states[i])) sample.known |= 1u<<i;
    if (last && *last==sample) return;
    last=sample;
    char line[240];
    std::snprintf(line,sizeof(line),"SixM worn_kits role=%s interval=%llu entity=%llu ticket=%llu known=%u DC09F658=%08X 18CD978D=%08X DAF6AC13=%08X",
                  role,interval,entity,ticket,sample.known,sample.states[0],sample.states[1],sample.states[2]);
    logLine(line);
}

/// The time of the frame being made (frame_clock.hpp), read once on every pass of the frame loop.
sixm::FrameClock frameClock;
/// The local player rides a hovering Skyhook: its samples for the others are timed by frameClock too.
bool smoothRide = false;
void tickFrameClock() {
    static const bool frames = nativeExists(0xEB31C3C7A18DFDD6ull) != FALSE, timer = nativeExists(0x582C0998B0981713ull) != FALSE;
    static bool said = false;
    std::optional<float> step;
    std::optional<std::int32_t> ms;
    if (frames) {
        const float s = vh::invoke<float>(0xEB31C3C7A18DFDD6ull);  // GET_FRAME_TIME
        if (returned()) step = s;
    }
    if (timer) {
        const int t = MISC::GET_GAME_TIMER();
        if (returned()) ms = t;
    }
    frameClock.tick(presentationMicros(), step, ms);
    if (!said && frameClock.game()) {
        said = true;
        char line[120];
        std::snprintf(line, sizeof line, "SixM frame clock: the game's own time is used (this frame %.4f s, GET_FRAME_TIME %.4f)", frameClock.step(), step.value_or(-1.f));
        logLine(line);
    }
}
/// How far the even clock is from the wall's now, in milliseconds.
int64_t frameClockLeadMs() {
    if (!frameClock.us()) return 0;
    const auto off = std::int64_t(frameClock.us()) - std::int64_t(presentationMicros());
    return std::abs(off) < 100000 ? off / 1000 : 0;
}

struct CharacterCapture {
    Entity last{};
    ObservationRecord record{};
    CharacterCapture() {
        LARGE_INTEGER counter{};
        QueryPerformanceCounter(&counter);
        record.epoch = counter.QuadPart;
        record.pid = GetCurrentProcessId();
    }
    static void publishGameplay(GameplayObservation& sample) {
        static RecordChannel<GameplayObservation> channel;
        static const bool opened=channel.open(GetCurrentProcessId(),true);
        if(opened) channel.transfer(sample,true);
    }
    static void publishSeat(VehicleSeatObservation sample) {
        static RecordChannel<VehicleSeatObservation> channel;
        static const bool opened=channel.open(GetCurrentProcessId(),true);
        if (opened) channel.transfer(sample,true);
    }
    static void publishAppearance(AppearanceObservation sample) {
        static RecordChannel<AppearanceObservation> channel;
        static const bool opened=channel.open(GetCurrentProcessId(),true);
        if (opened) channel.transfer(sample,true);
    }
    uint64_t nextAction{};
    unsigned previousActionMask{}, previousActionValues{};
    void observeActions(Entity player, uint64_t now) {
        if (now < nextAction) return;
        nextAction = now + (pairWasEnabled ? 50 : 100);
        unsigned known = 0, values = 0;
        auto observe = [&](unsigned bit, BOOL value) {
            if (returned()) { known |= bit; if (value) values |= bit; }
        };
        observe(1, TASK::IS_PED_SPRINTING(player));
        observe(2, PED::IS_PED_JUMPING(player));
        observe(4, PED::IS_PED_DUCKING(player));
        if (pairWasEnabled) {
            observe(8, PED::IS_PED_SHOOTING(player));
            observe(16, PED::IS_PED_IN_MELEE_COMBAT(player));
        }
        if (known == previousActionMask && values == previousActionValues) return;
        if ((known & previousActionMask & 2) && (values & 2) && !(previousActionValues & 2)) {
            static RecordChannel<LocalJump> channel;
            static const bool opened = channel.open(record.pid, true);
            LocalJump edge{record.epoch, now, interval};
            if (opened) channel.transfer(edge,true);
        }
        previousActionMask = known; previousActionValues = values;
        char line[220];
        std::snprintf(line,sizeof(line),"SixM local_actions interval=%u host_ms=%llu known=%u sprint=%d jump=%d duck=%d shooting=%d melee=%d",
            interval,now,known,known&1 ? int(bool(values&1)) : -1,
            known&2 ? int(bool(values&2)) : -1,known&4 ? int(bool(values&4)) : -1,
            known&8 ? int(bool(values&8)) : -1,known&16 ? int(bool(values&16)) : -1);
        logLine(line);
    }
    uint64_t nextGameplay{};
    unsigned appearanceInterval{};
    uint64_t previousModel{};
    uint32_t previousOutfit{};
    std::optional<WornKitSample> lastKits;
    unsigned kitsInterval{};
    uint64_t kitsModel{};
    uint32_t previousWardrobe{};
    bool previousWardrobeKnown{};
    int previousGameplayCamera{-1};
    // 0.2.43 evidence (VEHICLES.md step 1): the player sits in a car that is not a SixM car (a street car, entered or
    // stolen: nobody else sees it), with what its paint and part slots read. Once per car and seat.
    Entity streetLogged{};
    int streetSeatLogged{-3};
    void streetSeatEvidence(Entity player,const VehicleSeatObservation &seat) {
        if (seat.state!=VehicleSeatObservation::State::occupied || seat.seat==VehicleSeatObservation::unknownSeat) {
            if (seat.state==VehicleSeatObservation::State::onFoot) { streetLogged={}; streetSeatLogged=-3; }
            return;
        }
        const auto vehicle=PED::GET_VEHICLE_PED_IS_USING(player,FALSE);
        if (!returned() || !vehicle.valid() || (vehicle==streetLogged && seat.seat==streetSeatLogged)) return;
        const BOOL ours=vh::invoke<BOOL>(0x341ECCCD9DD4E67Full,vehicle);  // DOES_ENTITY_BELONG_TO_THIS_SCRIPT: ViceHook's SixM cars
        if (!returned()) return;
        streetLogged=vehicle; streetSeatLogged=seat.seat;
        if (uint32_t(ours) & 0xFF) return;
        char facts[96];
        std::snprintf(facts,sizeof facts,"model=0x%016llX seat=%d shared=0",static_cast<unsigned long long>(seat.model),seat.seat);
        unsigned unknown=0;
        const auto look=vehiclelook::available() ? vehiclelook::read(vehicle,unknown) : vlook::Look{};
        vehiclelook::log("street_seat",facts,look,vehiclelook::available() ? unknown : unsigned(std::size(vlook::lookSlots)));
    }
    void observeGameplay(Entity player, uint64_t now) {
        if (now<nextGameplay) return;
        nextGameplay=now+1000;
        using G=GameplayObservation;
        G snapshot{1,GetCurrentProcessId(),interval,0,record.epoch,now};
        auto field=[&](G::Field id,int value){
            if (returned()) {snapshot.values[id]=value; snapshot.known|=1u<<id;}
        };
        field(G::health,ENTITY::GET_ENTITY_HEALTH(player));
        field(G::maxHealth,ENTITY::GET_ENTITY_MAX_HEALTH(player,FALSE));
        field(G::dead,ENTITY::IS_ENTITY_DEAD(player));
        field(G::inVehicle,PED::IS_PED_IN_ANY_VEHICLE(player,FALSE,FALSE,FALSE));
        field(G::walking,TASK::IS_PED_WALKING(player));
        field(G::running,TASK::IS_PED_RUNNING(player));
        field(G::interior,INTERIOR::GET_INTERIOR_FROM_ENTITY(player));
        field(G::hour,CLOCK::GET_CLOCK_HOURS());
        field(G::minute,CLOCK::GET_CLOCK_MINUTES());
        // The wallet as SixM counts it: the game's plus what the loot float took out of it (wallet_float.hpp), so a
        // lowering is never a fall and the next pickup is a rise.
        if (int64_t cash=0; native_cash::read(getGameBase(),&cash)) {
            walletFloat.observe(cash,now);
            // [economy] game_wallet = "mirror" (wallet_mirror.hpp): SixM's own writes are taken out again, so a mirror write
            // is never a rise or a fall to the server's NPC loot.
            snapshot.values[G::cash]=static_cast<int32_t>(std::min<int64_t>(walletMirror.counted(walletFloat.counted(cash)),2000000000));
            snapshot.known|=1u<<G::cash;
        }
        auto modelOf=[](Entity entity) {
            const auto key=vh::invoke<uint64_t>(0x6DEF2C9A2589560Cull,entity);
            return returned() ? key : uint64_t{};
        };
        snapshot.playerModel=modelOf(player);
        using Seat=VehicleSeatObservation;
        Seat seat{1, snapshot.pid, interval, Seat::State::unknown, record.epoch, now};
        if (snapshot.known & (1u<<G::inVehicle))
            seat.state=snapshot.values[G::inVehicle] ? Seat::State::occupied : Seat::State::onFoot;
        if ((snapshot.known & (1u<<G::inVehicle)) && snapshot.values[G::inVehicle]) {
            const auto vehicle=PED::GET_VEHICLE_PED_IS_USING(player,FALSE);
            if(returned() && vehicle.valid()) {
                snapshot.vehicleModel=modelOf(vehicle);
                seat.model=snapshot.vehicleModel;
                if (pairWasEnabled) {
                    const auto seats=VEHICLE::GET_VEHICLE_MAX_NUMBER_OF_PASSENGERS(vehicle);
                    if (returned() && seats>=0 && seats<=32) {
                        seat.passengers=seats;
                        for (int index=-1; index<seats; ++index) {
                            const auto occupant=VEHICLE::GET_PED_IN_VEHICLE_SEAT(vehicle,index);
                            if (returned() && occupant==player) {
                                seat.seat=index;
                                break;
                            }
                        }
                    }
                    // The character can exit or change vehicles while readings are in progress.
                    const auto stillUsing=PED::GET_VEHICLE_PED_IS_USING(player,FALSE);
                    if (!returned() || stillUsing!=vehicle) {
                        seat={1,snapshot.pid,interval,Seat::State::unknown,record.epoch,now};
                        snapshot.known &= ~(1u<<G::inVehicle);
                        snapshot.vehicleModel=0;
                    }
                }
            }
        }
        const auto current=PLAYER::PLAYER_PED_ID();
        if (!returned() || !(current==player)) { snapshot={}; seat={}; }
        if (pairWasEnabled) streetSeatEvidence(player,seat);
        if (pairWasEnabled) publishSeat(seat);
        if (snapshot.playerModel) {
            if (pairWasEnabled) {
                if (kitsInterval!=interval || snapshot.playerModel!=kitsModel) lastKits.reset();
                kitsInterval=interval;
                kitsModel=snapshot.playerModel;
                recordWornKits("local",interval,0,0,lastKits,[&](uint32_t kit,uint32_t& state) {
                    const auto value=vh::invoke<uint32_t>(0x8822848B713C385Eull,player,kit);
                    if (!returned()) return false;
                    state=value;
                    return true;
                });
            }
            const auto outfit=vh::invoke<uint32_t>(0xC876053467457493ull,player);
            const bool layerRead=returned();
            if (pairWasEnabled && lastKits) {
                AppearanceObservation appearance{1,snapshot.pid,interval,lastKits->known,record.epoch,now,
                    snapshot.playerModel,layerRead ? outfit : 0u,lastKits->states};
                if (layerRead) appearance.known |= AppearanceObservation::outfitKnown;
                const auto currentPed=PLAYER::PLAYER_PED_ID();
                if (!returned() || currentPed!=player || modelOf(player)!=snapshot.playerModel) appearance={};
                publishAppearance(appearance);
            }
            uint32_t wardrobe{};
            bool wardrobeKnown=false;
            const auto story=PERSCHAR::_GET_PERSCHAR_INDEX_FROM_PED_INDEX(player);
            if (returned() && story.valid()) {
                const auto storyKey=PERSCHAR::VI_GET_PERSCHAR_CHARACTER_HASH(story);
                if (returned() && storyKey) {
                    // The false slot is the active wardrobe. This is a persistent character
                    // identifier, distinct from a streamed appearance handle or a kit list.
                    wardrobe=vh::invoke<uint32_t>(0x191BF9A5317725A0ull,static_cast<uint32_t>(storyKey),FALSE);
                    wardrobeKnown=returned() && wardrobe!=0;
                }
            }
            const bool gameplayCamera=CAM::IS_GAMEPLAY_CAM_RENDERING();
            const int camera=returned() ? int(gameplayCamera) : -1;
            if (layerRead && (appearanceInterval!=interval || snapshot.playerModel!=previousModel || outfit!=previousOutfit || camera!=previousGameplayCamera ||
                             wardrobeKnown!=previousWardrobeKnown || (wardrobeKnown && wardrobe!=previousWardrobe))) {
                char evidence[200];
                std::snprintf(evidence,sizeof(evidence),"SixM local_appearance interval=%u model=%016llX outfit=%08X active_wardrobe_known=%d active_wardrobe=%08X gameplay_camera=%d",
                              interval,snapshot.playerModel,outfit,int(wardrobeKnown),wardrobeKnown ? wardrobe : 0u,camera);
                previousGameplayCamera=camera;
                logLine(evidence);
                appearanceInterval=interval; previousModel=snapshot.playerModel; previousOutfit=outfit;
                previousWardrobeKnown=wardrobeKnown; previousWardrobe=wardrobe;
            }
        } else if (pairWasEnabled) publishAppearance({});
        publishGameplay(snapshot);
    }
    unsigned character{};
    unsigned long long until{};
    bool keyHeld{}, markHeld{}, available{}, haveClock{}, pairWasEnabled{};
    unsigned interval{};
    unsigned long long previousMs{}, readySince{}, replacementUntil{};
    bool replacingLocalBody(uint64_t now) const {
        return pairWasEnabled && !available && now < replacementUntil;
    }
    int previousGameMs{}, previousFrame{};
    void invalidate(const char* reason) {
        if (available) {
            char line[160];
            std::snprintf(line, sizeof(line), "SixM observation_lost interval=%u reason=%s", interval, reason);
            logLine(line);
        }
        if (available) {
            record.interval = 0;
            record.character = 0;
            record.captureMs = GetTickCount64();
            ++record.sequence;
            publish(record);
        }
        if (available) {GameplayObservation empty{}; publishGameplay(empty); publishSeat({}); publishAppearance({});}
        previousActionMask = previousActionValues = 0;
        available = false;
        last = {};
    }

    const char* read(int frame, bool session) {
        const auto loading = DLC::GET_IS_LOADING_SCREEN_ACTIVE();
        if (!returned()) return "loading_query_failed";
        if (loading) return "loading_screen";
        const auto switching = STREAMING::IS_PLAYER_SWITCH_IN_PROGRESS();
        if (!returned()) return "switch_query_failed";
        if (switching) return "switching";
        const auto faded = CAM::IS_SCREEN_FADED_OUT();
        if (!returned()) return "fade_query_failed";
        if (faded) return "screen_faded";
        const auto ped = PLAYER::PLAYER_PED_ID();
        if (!returned() || !ped.valid()) return "no_character";
        const auto exists = ENTITY::DOES_ENTITY_EXIST(ped);
        if (!returned() || !exists) return "character_unavailable";
        const auto position = ENTITY::GET_ENTITY_COORDS(ped, FALSE);
        if (!returned()) return "position_read_failed";
        const auto heading = ENTITY::GET_ENTITY_HEADING(ped);
        if (!returned()) return "heading_read_failed";
        const auto speed = ENTITY::GET_ENTITY_SPEED(ped);
        if (!returned() || !std::isfinite(speed) || speed < 0) return "speed_read_failed";
        const auto gameMs = MISC::GET_GAME_TIMER();
        if (!returned()) return "timer_read_failed";
        const auto current = PLAYER::PLAYER_PED_ID();
        if (!returned() || !(current == ped)) return "character_changed";
        const auto endFrame = MISC::GET_FRAME_COUNT();
        if (!returned() || frame != endFrame) return "frame_changed";
        if (!std::isfinite(position.x) || !std::isfinite(position.y) ||
            !std::isfinite(position.z) || !std::isfinite(heading)) return "nonfinite_pose";

        const auto now = GetTickCount64();
        if (available) {
            if (!(ped == last)) {
                // The new local body needs a second clock sample. Do not tear
                // down an otherwise fresh shared street during that interval.
                invalidate("character_replaced");
                haveClock = false;
                if (session && !sampleLeaseExpired(now - previousMs, session)) replacementUntil = now + 250;
            }
            else if (sampleLeaseExpired(now - previousMs, session)) { invalidate("sample_gap"); haveClock = false; }

        }
        const bool advancing = haveClock && frame > previousFrame && gameMs > previousGameMs;
        haveClock = true;
        previousMs = now;
        previousGameMs = gameMs;
        previousFrame = frame;
        if (!advancing) return "clock_not_advancing";
        if (!available) {
            last = ped;
            readySince = now;
            ++character;
            ++interval;
            char ready[96];
            std::snprintf(ready, sizeof ready, "SixM observation_ready interval=%u", interval);
            logLine(ready);
            available = true;
        }
        // The walking trace supports radians increasing toward -X. Keep native
        // position units explicit until a physical scale reference is verified.
        const auto q = msix::rt::quat_from_heading(-double(heading) * 180.0 / std::numbers::pi);
        const auto degrees = msix::rt::heading_from_quat(q);
        record.interval = interval;
        record.character = character;
        record.captureMs = now;
        record.x = position.x;
        record.y = position.y;
        record.z = position.z;
        record.heading = degrees;
        ++record.sequence;
        publish(record);
        observeActions(ped, now);
        observeGameplay(ped,now);
        // A disk write on the game's script thread every tick added to frame time; one sample every 2 s is enough
        // for diagnostics (report 2026-12-13: hitches while driving). The line is only formatted then (0.2.41.1).
        static ULONGLONG nextSampleLog = 0;
        if (now >= nextSampleLog) {
            nextSampleLog = now + 2000;
            char line[420];
            std::snprintf(line, sizeof(line),
                "SixM character_sample pid=%lu capture_ms=%llu frame=%d character=%u "
                "x=%.6f y=%.6f z=%.6f heading_raw=%.6f world=unverified "
                "interval=%u game_ms=%d speed_raw=%.6f heading_cw_deg=%.6f epoch=%llu sequence=%llu",
                GetCurrentProcessId(), now, frame, character, position.x, position.y, position.z,
                heading, interval, gameMs, speed, degrees, record.epoch, record.sequence);
            logLine(line);
        }
        return nullptr;
    }

    // ---- Smooth sync B (DESIGN-SMOOTH-SYNC 3B, step 5) ----------------------------------------------------------------
    // The local player's position on every frame with its QPC time and velocity, for the client's ~30 Hz samples
    // (ObservationRecordV2). read() above keeps the 20 Hz record that decides intervals and admission; this one only adds
    // finer, better-timed positions while that interval holds.
    // IN-GAME CHECK: 0x27306B56B7FA2D4E is GET_ENTITY_VELOCITY in one native table and a bone position in another; it is
    // called as (ped, 0) (harmless either way) and used only once VelocityCheck saw it agree with the frames.
    static constexpr uint64_t kEntityVelocity = 0x27306B56B7FA2D4Eull;
    MotionEstimator motion;
    ObservationRecordV2 motionRecord{};
    uint64_t motionUs{}, motionInterval{};
    float motionSpeed{};
    bool velocityLogged{};
    static void publishMotion(ObservationRecordV2 &record) {
        static RecordChannel<ObservationRecordV2> channel;
        static const bool opened = channel.open(GetCurrentProcessId(), true);
        if (opened) channel.transfer(record, true);
    }
    /// Every game frame (at most every 4 ms). True while the player moves (the frame loop then runs every frame).
    bool frame() {
        if (!available || !pairWasEnabled || !last.valid() || !record.interval) return false;
        // A placed bike goes in the frames' even steps: the script's jitter in the time would be a jitter in its speed for
        // everyone else. A little behind the wall clock: the client takes no sample from the future.
        const auto wallUs = presentationMicros();
        const auto nowUs = smoothRide && frameClock.us() ? std::min(frameClock.us() - 12000, wallUs) : wallUs;
        if (nowUs <= motionUs) return motionSpeed > .2f;
        if (nowUs - motionUs < 4000) return motionSpeed > .2f;
        const auto ped = PLAYER::PLAYER_PED_ID();
        if (!returned() || !(ped == last)) return false;
        const auto position = ENTITY::GET_ENTITY_COORDS(ped, FALSE);
        if (!returned()) return false;
        const float heading = ENTITY::GET_ENTITY_HEADING(ped);
        if (!returned() || !std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z) || !std::isfinite(heading))
            return false;
        if (motionInterval != record.interval) { motion.reset(); motionInterval = record.interval; }
        Vec3f native{};
        bool haveNative = false;
        if (motion.wantNative() && !smoothRide) {  // a frozen bike's own velocity is 0
            const auto v = vh::invoke<Vector3>(kEntityVelocity, ped, 0);
            haveNative = returned() && std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
            native = {v.x, v.y, v.z};
        }
        const int verdict = motion.check.verdict;
        const auto estimate = motion.observe({position.x, position.y, position.z}, nowUs, haveNative ? &native : nullptr);
        if (motion.check.verdict != verdict && !velocityLogged) {
            velocityLogged = true;
            char line[160];
            std::snprintf(line, sizeof line, "SixM local_velocity native=%s agree=%u disagree=%u", motion.check.verdict > 0 ? "used" : "ignored",
                          motion.check.agree, motion.check.disagree);
            logLine(line);
        }
        motionUs = nowUs;
        motionSpeed = std::hypot(estimate.velocity.x, estimate.velocity.y, estimate.velocity.z);
        const auto q = msix::rt::quat_from_heading(-double(heading) * 180.0 / std::numbers::pi);
        motionRecord.pid = record.pid;
        motionRecord.epoch = record.epoch;
        motionRecord.interval = record.interval;
        motionRecord.character = record.character;
        ++motionRecord.sequence;
        motionRecord.captureUs = nowUs;
        motionRecord.x = position.x;
        motionRecord.y = position.y;
        motionRecord.z = position.z;
        motionRecord.heading = msix::rt::heading_from_quat(q);
        motionRecord.vx = estimate.velocity.x;
        motionRecord.vy = estimate.velocity.y;
        motionRecord.vz = estimate.velocity.z;
        motionRecord.velocitySource = estimate.source;
        publishMotion(motionRecord);
        return motionSpeed > .2f;
    }
    void update(int frame, bool frameValid) {
        DWORD foregroundPid{};
        GetWindowThreadProcessId(GetForegroundWindow(), &foregroundPid);
        const bool pressed = foregroundPid == GetCurrentProcessId() &&
            (GetAsyncKeyState(VK_SHIFT) & 0x8000) && (GetAsyncKeyState(VK_F8) & 0x8000);
        const auto now = GetTickCount64();
        const bool session = pairCaptureEnabled(GetCurrentProcessId());
        if (session && !pairWasEnabled) {
            lastKits.reset();
            if (!until) haveClock = false;
            until = now + 300000;
            logLine("SixM character capture attached to pair session");
        } else if (!session && pairWasEnabled) {
            invalidate("pair_disconnected");
            until = 0;
            haveClock = false;
        }
        pairWasEnabled = session;
        if (pressed && !keyHeld && !session) {
            haveClock = false;
            invalidate("rearmed");
            until = now + 300000;
            last = {};
            logLine("SixM character capture started: 300 seconds");
            showNotification("SixM pose capture started");
        }
        keyHeld = pressed;
        if (!until) return;
        if (!captureActive(until, now, session)) {
            invalidate("capture_ended");
            until = 0;
            logLine("SixM character capture ended");
            return;
        }
        const bool marker = foregroundPid == GetCurrentProcessId() &&
            (GetAsyncKeyState(VK_SHIFT) & 0x8000) && (GetAsyncKeyState(VK_F9) & 0x8000);
        if (marker && !markHeld) {
            logLine("SixM transition_marker user requested; no state change inferred");
            showNotification("SixM transition marked");
        }
        markHeld = marker;
        // Focus controls hotkeys; title state and advancing simulation define world availability.
        const char* reason = !frameValid ? "frame_unavailable" : read(frame, session);
        if (!reason || std::strcmp(reason, "clock_not_advancing") != 0) replacementUntil = 0;
        if (reason) {
            if (std::strcmp(reason, "clock_not_advancing") != 0) haveClock = false;
            invalidate(reason);
            char line[120];
            std::snprintf(line, sizeof(line), "SixM character_sample unavailable=%s", reason);
            logLine(line);
            // Do not repeatedly invoke a failing operation for the rest of the session.
            if (std::strstr(reason, "failed")) {
                until = 0;
                showNotification("SixM capture stopped: checked read failed (see log)");
            }
        }
    }
};

// These checks run on the script fiber, again immediately before a deferred move.
/// Which of mayMoveLocal's conditions holds the player back (for the log while a server move waits); nullptr = none.
const char *mayMoveBlock(const CharacterCapture &capture) {
    if (!capture.available || !capture.last.valid()) return "no character captured";
    if (!CAM::IS_GAMEPLAY_CAM_RENDERING() || !returned()) return "the gameplay camera is not rendering (idle, cinematic or shop camera)";
    const auto ped = PLAYER::PLAYER_PED_ID();
    if (!returned() || ped != capture.last) return "the player ped changed";
    if (PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE) || !returned()) return "in a vehicle";
    if (ENTITY::IS_ENTITY_DEAD(ped) || !returned()) return "dead";
    // Not IS_PLAYER_CONTROL_ON: on this build it reads false during normal play on foot (minimap_keeper.hpp).
    if (vh::invoke<BOOL>(0x5729033625EDA6F2ull) || !returned()) return "a cutscene is playing";
    return nullptr;
}

bool mayMoveLocal(const CharacterCapture &capture) {
    if (!capture.available || !capture.last.valid()) return false;
    // Let the title finish a shop, wardrobe, or other camera-controlled interaction.
    if (!CAM::IS_GAMEPLAY_CAM_RENDERING() || !returned()) return false;
    const auto ped = PLAYER::PLAYER_PED_ID();
    if (!returned() || ped != capture.last) return false;
    if (PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE) || !returned()) return false;
    if (ENTITY::IS_ENTITY_DEAD(ped) || !returned()) return false;
    // Not IS_PLAYER_CONTROL_ON: on this build it reads false during normal play on foot (minimap_keeper.hpp, in game
    // 2026-12-16: every apartment door and server move waited on it and was never carried out).
    const auto cutscene = vh::invoke<BOOL>(0x5729033625EDA6F2ull); // IS_CUTSCENE_PLAYING
    return returned() && !cutscene;
}

// Far placement (SixM Online spawn) needs only the same live character outside a cutscene. The camera and
// control checks of mayMoveLocal blocked it for the whole deadline in first person or after a load
// (report 2026-12-13). Returns the reason it must wait, or nullptr when it may place now.
constexpr const char *blockedByVehicle = "player is in a vehicle";
const char* farPlacementBlocker(const CharacterCapture &capture) {
    if (!capture.available || !capture.last.valid()) return "character unavailable";
    const auto ped = PLAYER::PLAYER_PED_ID();
    if (!returned() || ped != capture.last) return "player character changed";
    if (ENTITY::IS_ENTITY_DEAD(ped) || !returned()) return "player is dead";
    if (PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE) || !returned()) return blockedByVehicle;
    const auto cutscene = vh::invoke<BOOL>(0x5729033625EDA6F2ull); // IS_CUTSCENE_PLAYING
    if (!returned() || cutscene) return "cutscene playing";
    return nullptr;
}

// Teleport protection and God Mode (player_shield.hpp): every placement below protects the player; NativePresenter
// applies it. One owner of the local player's invincibility on this fiber.
PlayerShield playerShield;

// Both the native survey and the last check before creating road traffic
// use this. Previously learned bays can survive a client update.
bool waterAtStreetSpot(float x, float y, float surfaceZ) {
    static const bool available = nativeExists(0x5D9D3FC0230C96F5ull) != FALSE;
    if (!available) return false;
    alignas(16) float height[4]{NAN};
    const BOOL found = WATER::GET_WATER_HEIGHT_NO_WAVES(Vector3{x, y, surfaceZ + 3.f}, reinterpret_cast<Any>(height));
    return ambient::waterAtSurface(returned() && (uint32_t(found) & 0xff), height[0], surfaceZ);
}
Collision collisionAt(Vector3 target) {
    STREAMING::REQUEST_COLLISION_AT_COORD(target);
    if (!returned()) return Collision::unavailable;
    const bool loaded = ENTITY::HAS_COLLISION_LOADED_AROUND_POSITION(target);
    if (!returned()) return Collision::unavailable;
    return loaded ? Collision::ready : Collision::waiting;
}

/// The ground below a point. answered: whether the game answered at all.
bool groundBelow(Vector3 from, float &out, bool *answered = nullptr) {
    alignas(16) float z[4] = {NAN, NAN, NAN, NAN};  // audit: a native that says found but writes nothing finds nothing
    alignas(16) float normal[8] = {};
    const BOOL found = MISC::GET_GROUND_Z_AND_NORMAL_FOR_3D_COORD(from, reinterpret_cast<Any>(z), reinterpret_cast<Any>(normal));
    const bool ok = returned();
    if (answered) *answered = ok;
    out = z[0];
    return ok && (uint32_t(found) & 0xff) != 0;
}

/// Catches a player (or the car they came with) who falls through ground that was not there yet: ArrivalGuard
/// (player_actions.hpp), after a teleport and after a far placement.
struct Landing {
    ArrivalGuard guard{};
    Entity moved{};
    Vector3 at{}, safe{};
    ULONGLONG begun{};
    /// solid: where the player goes when they fall at `place`: the other player's own spot after a teleport. Two metres behind
    /// someone with a wall at their back is the inside of a closed building, which has no floor.
    void begin(Entity e, Vector3 place, Vector3 solid, ULONGLONG now) { stop(); moved = e; at = place; safe = solid; begun = now; guard.begin(place.z, now); }
    void stop() {
        if (guard.held() && moved.valid()) ENTITY::FREEZE_ENTITY_POSITION(moved, FALSE);
        guard.stop();
    }
    void step(const CharacterCapture &capture, ULONGLONG now) {
        if (!guard.active()) return;
        const bool away = std::hypot(capture.record.x - at.x, capture.record.y - at.y) > 50;  // the reading from before the move, or gone again
        if (!capture.available || !moved.valid() || (away && now - begun > 1000)) return stop();
        if (away) return;
        const float z = capture.record.z;
        const auto ground = [&] {
            float out = NAN;
            bool answered = false;
            const float from = guard.held() ? at.z + 1.5f : z + 1.f;
            const bool found = groundBelow(Vector3{at.x, at.y, from}, out, &answered);
            return !answered || (found && (!guard.held() || out > at.z - 5.f));
        };
        switch (guard.step(now, z, ground)) {
        case ArrivalGuard::Do::nothing: return;
        case ArrivalGuard::Do::hold:
            playerShield.protect(now);
            at = safe;
            ENTITY::SET_ENTITY_COORDS_NO_OFFSET(moved, Vector3{at.x, at.y, at.z + .3f}, FALSE, FALSE, FALSE, -1.f);
            ENTITY::FREEZE_ENTITY_POSITION(moved, TRUE);
            logLine("SixM arrival: the player fell with nothing below; put back on solid ground and held");
            return;
        case ArrivalGuard::Do::release:
            ENTITY::FREEZE_ENTITY_POSITION(moved, FALSE);
            playerShield.protect(now);
            logLine("SixM arrival: the ground is there; the player has control again");
            return;
        }
    }
} landing;

// Only the checked title callback can place the local player. Consume a request once,
// including on failure. A far placement answers when later samples showed the player there
// (place_readback.hpp); the client checks its own next sample against it (placedPose).
class SharedSpawn {
    SpawnReceipt last{};
    SpawnGuide guide{};
    // The client's mailboxes, held between ticks (HeldChannel, observation_channel.hpp).
    HeldChannel<SpawnPlacement> inbox;
    HeldChannel<SpawnReceipt> receipts;
    HeldChannel<SpawnGuide> guides;
public:
    bool drawGuide(const CharacterCapture& capture) const {
        if (!capture.available || !capture.pairWasEnabled || !guide.current(capture.record,GetTickCount64()) ||
            guide.withinLoadedArea(capture.record) || !permittedNow()) return false;
        const auto& p=guide.target;
        const auto distance=std::hypot(capture.record.x-p.x,capture.record.y-p.y,capture.record.z-p.z);
        char text[96];
        float x=NAN,y=NAN;
        const auto visible=GRAPHICS::GET_SCREEN_COORD_FROM_WORLD_COORD({p.x,p.y,p.z+0.6f},reinterpret_cast<Any>(&x),reinterpret_cast<Any>(&y));
        if(returned() && visible && x>=0.06f && x<=0.94f && y>=0.06f && y<=0.90f) {
            std::snprintf(text,sizeof(text),"Walk here to join (%.0f m)",std::ceil(distance));
        } else {
            x=.5f; y=.16f;
            std::snprintf(text,sizeof(text),"Turn to find the server spawn (%.0f m)",std::ceil(distance));
        }
        boxes::looseLine(text, x, y);
        return true;
    }
    /// What the player was doing in story mode (a bench, a smoke, an emote) ends when the session first places them;
    /// later placements of the same session leave the player's own animation alone.
    OncePerSession arrival;
    void endStoryAction(const Ped &ped, Id session) {
        if (!arrival.first(session)) return;
        vh::invoke<void>(0x834CDF67555CB075ull, ped, FALSE, FALSE);  // CLEAR_PED_TASKS_IMMEDIATELY (player_contact_host.inl)
        logLine(returned() ? "SixM spawn: the action from before the join ended" : "SixM spawn: CLEAR_PED_TASKS_IMMEDIATELY did not return");
    }
    /// A spawn placement is running or awaits its readback (the character creator leaves the body alone meanwhile).
    bool busy() const { return farJob.active || last.pending; }
    bool placingFar() const { return farJob.active; }
    ULONGLONG placedAt{};  ///< the last placement the game took (death_screen.hpp)
    curtain::PlaceWatch place;  ///< from the first loading frame to the player seen there (teleport_curtain.hpp)
    // SixM Online far placement (a home or respawn point the server chose): several frames, see stepFar().
    struct FarJob {
        bool active{};
        Ped ped{};
        NativePose target{};
        ULONGLONG deadline{}, nextLog{}, nextOut{};
        ULONGLONG begun{};  ///< when the job was accepted: waits for a cutscene end SpawnPlacement::farLimitMs later
        bool focusAsked{};
        FarSteps steps{};
        double fromX{}, fromY{};  ///< where the player stood before the first setter
    } farJob;
    // Evidence only: the player back where they came from after the answer.
    struct Placed {
        ULONGLONG at{};
        double fromX{}, fromY{};
    } placed;
    void watchPlaced(const CharacterCapture &capture) {
        if (!placed.at || !capture.available) return;
        const auto after = GetTickCount64() - placed.at;
        const bool back = std::hypot(capture.record.x - placed.fromX, capture.record.y - placed.fromY) < 5;
        if (back) {
            char line[128];
            std::snprintf(line, sizeof line, "SixM far placement: the game moved the player back %llu ms after it was done", after);
            logLine(line);
        }
        if (back || after > 5000) placed = {};
    }
    /// What the game says in the frame of a setter. At the place at once and gone in the next reading: something moved the
    /// player back. Not there at once: the game did not take the setter.
    void logTry(const CharacterCapture &capture, Vector3 target) const {
        const unsigned n = farJob.steps.read().tries();
        if (n > 6 && n % 10) return;
        const auto at = ENTITY::GET_ENTITY_COORDS(capture.last, FALSE);
        const double off = returned() ? std::hypot(at.x - target.x, at.y - target.y) : -1;
        const auto flag = [](BOOL v) { return returned() ? int((uint32_t(v) & 0xff) != 0) : -1; };
        const int camera = flag(CAM::IS_GAMEPLAY_CAM_RENDERING()), scenario = flag(PED::IS_PED_USING_ANY_SCENARIO(capture.last, FALSE)),
                  attached = flag(ENTITY::IS_ENTITY_ATTACHED(capture.last)), fading = flag(CAM::IS_SCREEN_FADING_IN());
        char line[240];
        std::snprintf(line, sizeof line,
                      "SixM far placement try %u: %llu ms after the body was ready; read at once %.1f m from the place; camera=%d scenario=%d attached=%d fading_in=%d",
                      n, GetTickCount64() - capture.readySince, off, camera, scenario, attached, fading);
        logLine(line);
    }
    ambient::ArrivalParking arrivalParking{};
    bool holdParking(const CharacterCapture &capture) {
        return arrivalParking.active(GetTickCount64(), capture.available && capture.pairWasEnabled && permittedNow());
    }
    void finishFar(bool ok, const CharacterCapture &capture, const char* message) {
        // Streaming focus and the hold at the destination end with the job, whatever its outcome. A hold that ran out
        // over ground that never loaded lets the player fall: protected for 15 s from here (player_shield.hpp).
        playerShield.protect(GetTickCount64());
        if (farJob.steps.focused()) STREAMING::CLEAR_FOCUS();
        if (farJob.steps.held() && farJob.ped.valid()) ENTITY::FREEZE_ENTITY_POSITION(farJob.ped, FALSE);
        last.pending = false;
        last.submitted = ok;
        last.seenThere = ok ? SpawnReceipt::seenMark : 0;
        if (ok) placedAt = GetTickCount64(), place.submitted(placedAt, true); else place.stop(), still.stop();
        if (ok) arrivalParking.begin(GetTickCount64()); else arrivalParking = {};
        if (ok) landing.begin(capture.last, {farJob.target.x, farJob.target.y, farJob.target.z}, {farJob.target.x, farJob.target.y, farJob.target.z}, GetTickCount64());
        last.sequence = capture.record.sequence;
        farJob = {};
        logLine(message);
    }
    void stepFar(const CharacterCapture &capture, bool permitted) {
        const auto now = GetTickCount64();
        playerShield.protect(now);  // for as long as the placement runs, and 15 s past its end
        if (!permitted || farJob.ped != capture.last || now >= farJob.deadline) {
            finishFar(false, capture, "SixM far placement ended: character unavailable or streaming deadline reached");
            return;
        }
        SpawnPlacement request{};
        if (!inbox.available(GetCurrentProcessId())) {
            finishFar(false,capture,"SixM far placement cancelled: client request channel closed");
            return;
        }
        if (!inbox.read(GetCurrentProcessId(),request)) return; // Let the writer finish before using its decision.
        if (!last.canFinish(request,capture.record,now) || !request.armed(GetCurrentProcessId())) {
            finishFar(false,capture,"SixM far placement cancelled: request or observed character changed");
            return;
        }
        if (const char* blocked = farPlacementBlocker(capture)) {
            place.stop();
            farJob.steps.interrupted();
            still.stop();
            // A cutscene after a save loads (test 2026-12-14: about 30 s) must not use up the job's deadline.
            farJob.deadline = std::min<ULONGLONG>(farJob.begun + SpawnPlacement::farLimitMs, std::max<ULONGLONG>(farJob.deadline, now + 15000));
            // 0.2.49: a save made in a car kept the join waiting until the player got out by hand, which nothing told them.
            if (blocked == blockedByVehicle && now - farJob.begun >= 1500 && now >= farJob.nextOut) {
                farJob.nextOut = now + 2000;
                PED::_WARP_PED_OUT_OF_VEHICLE(capture.last);
                logLine(returned() ? "SixM far placement: taking the player out of the vehicle" : "SixM far placement: the player could not be taken out of the vehicle");
            }
            if (now >= farJob.nextLog) {
                farJob.nextLog = now + 2000;
                char line[128];
                std::snprintf(line, sizeof(line), "SixM far placement waiting: %s", blocked);
                logLine(line);
            }
            return; // within the same deadline
        }
        const auto &t = farJob.target;
        const auto &r = capture.record;
        place.run(last.session, t.x, t.y, t.z, farJob.steps.loading());
        Natives game{*this, capture, {t.x, t.y, t.z}, t.radians};
        using Out = FarSteps::Out;
        switch (farJob.steps.step(game, now, r.sequence, {r.x - t.x, r.y - t.y, r.z - t.z})) {
        case Out::running:
            if (farJob.steps.read().tries()) stillFor = request, still.step(now);
            return;
        case Out::done: {
            stillFor = request, still.step(now);
            char line[160];
            std::snprintf(line, sizeof line, "SixM far placement submitted; the player was read at the place (try %u, %llu ms after the first)",
                          farJob.steps.read().tries(), farJob.steps.read().sinceFirst(now));
            if (std::hypot(farJob.fromX - t.x, farJob.fromY - t.y) > 50) placed = {now, farJob.fromX, farJob.fromY};
            finishFar(true, capture, line);
            return;
        }
        case Out::noCollision: finishFar(false, capture, "SixM far placement declined: collision query unavailable"); return;
        case Out::setterFailed: finishFar(false, capture, "SixM far placement declined: coordinate setter failed"); return;
        case Out::headingFailed: finishFar(false, capture, "SixM far placement declined: heading setter failed"); return;
        }
    }
    /// FarSteps' calls into the game.
    struct Natives {
        SharedSpawn &s;
        const CharacterCapture &capture;
        Vector3 target;
        float radians;
        bool focus() {
            if (!s.farJob.focusAsked) s.farJob.focusAsked = true, s.arrivalParking.begin(GetTickCount64());
            STREAMING::SET_FOCUS_POS_AND_VEL(target, Vector3{0.f, 0.f, 0.f});
            return returned();
        }
        Collision ground() { return collisionAt(target); }
        bool hold() {
            ENTITY::SET_ENTITY_COORDS_NO_OFFSET(capture.last, Vector3{target.x, target.y, target.z + 1.f}, FALSE, FALSE, FALSE, -1.f);
            if (!returned()) return false;
            ENTITY::FREEZE_ENTITY_POSITION(capture.last, TRUE);
            if (!returned()) return false;
            logLine("SixM far placement: holding the player at the destination while it loads");
            return true;
        }
        void release() { ENTITY::FREEZE_ENTITY_POSITION(capture.last, FALSE); }
        bool place() {
            if (!s.farJob.steps.read().tries()) s.farJob.fromX = capture.record.x, s.farJob.fromY = capture.record.y;
            s.endStoryAction(capture.last, s.last.session);
            ENTITY::SET_ENTITY_COORDS_NO_OFFSET(capture.last, target, FALSE, FALSE, FALSE, -1.f);
            return returned();
        }
        bool turn() { ENTITY::SET_ENTITY_HEADING(capture.last, radians); return returned(); }
        void tried() { s.logTry(capture, target); }
        void missed() {
            const auto &read = s.farJob.steps.read();
            if (read.tries() > 6 && read.tries() % 10) return;
            char line[160];
            std::snprintf(line, sizeof line, "SixM far placement try %u did not take: the player is %.0f m from the place (%s)", read.tries(), read.off(),
                          read.putBack() ? "was there, moved back" : "never read there");
            logLine(line);
        }
    };
    StillKeys still;
    SpawnPlacement stillFor{};  ///< its permit: the client withdraws it when it has taken the answer
    bool holdStill(const CharacterCapture &capture, bool dark) {
        if (!still.hold(GetTickCount64(), capture.available, dark, [&] { return farJob.active || stillFor.armed(GetCurrentProcessId()); })) return false;
        static constexpr std::array keys{anim::joaat("INPUT_MOVE_LR"), anim::joaat("INPUT_MOVE_UD"), anim::joaat("INPUT_LOOK_LR"),
                                         anim::joaat("INPUT_SPRINT"), anim::joaat("INPUT_JUMP"), anim::joaat("INPUT_COVER")};
        for (const auto key : keys) PAD::DISABLE_CONTROL_ACTION(0, Hash(key), TRUE);
        return true;
    }
    void update(const CharacterCapture &capture) {
        const auto pid=GetCurrentProcessId();
        const bool permitted = capture.available && capture.pairWasEnabled && permittedNow();
        watchPlaced(capture);
        if (farJob.active) {
            stepFar(capture, permitted);
            // While the job runs, each frame's answer carries the newest observation: the client counts it as
            // "still working" and keeps waiting (a stale answer left in shared memory does not).
            if (last.pending) last.sequence = capture.record.sequence;
            receipts.write(pid,last);
            return;
        }
        if (!permitted) return;
        guides.read(pid,guide);
        SpawnPlacement request{};
        if (!inbox.read(pid,request) ||
            !request.current(capture.record,GetTickCount64()) || !request.armed(pid)) return;
        if (!receipts.available(pid)) return;
        if (!last.matches(request)) {
            last={request.session,request.selection,request.epoch,capture.record.sequence,request.interval,request.character,false,false,0,request.timestamp};
            const auto ped=PLAYER::PLAYER_PED_ID();
            if (!returned() || !ped.valid() || ped!=capture.last) {
                logLine("SixM spawn declined: local character is unavailable");
            } else if (request.farPlacement) {
                farJob = {true, ped, request.target, GetTickCount64() + 30000};
                farJob.begun = GetTickCount64();
                landing.stop();
                playerShield.protect(farJob.begun);
                last.pending = true;
                logLine("SixM far placement: waiting for gameplay controls and destination collision");
            } else if (!mayMoveLocal(capture)) {
                logLine("SixM spawn declined: gameplay controls are unavailable");
            } else if (request.withinLoadedArea(capture.record)) {
                const auto p=request.target;
                playerShield.protect(GetTickCount64());
                endStoryAction(ped, request.session);
                ENTITY::SET_ENTITY_COORDS_NO_OFFSET(ped,{p.x,p.y,p.z},FALSE,FALSE,FALSE,-1.f);
                if (returned()) {
                    ENTITY::SET_ENTITY_HEADING(ped,p.radians);
                    last.submitted=returned();
                    if (last.submitted) {
                        placedAt = GetTickCount64();
                        place.run(request.session, p.x, p.y, p.z);
                        place.submitted(placedAt);
                    }
                }
                logLine(last.submitted ? "SixM shared spawn submitted; awaiting observed pose" :
                    "SixM shared spawn declined: checked local placement or loaded-area precondition failed");
            } else {
                logLine("SixM shared spawn declined: checked local placement or loaded-area precondition failed");
            }
        }
        receipts.write(pid,last);
    }
};

// Resolve the fork extension optionally so the accepted observation plugin
// remains loadable on older hosts. All reservations belong to this script fiber.
// Map blips shared by the presenter and the remote players. Hashes from the game's natives list (MAP/HUD).
namespace blips {
inline int add(uint32_t style, float x, float y, float z) {
    const int h = vh::invoke<int>(0x09692FFDAAB262ACull, Hash(style), Vector3{x, y, z});  // BLIP_ADD_FOR_COORDS
    return returned() ? h : 0;
}
inline bool move(int h, float x, float y, float z) {
    vh::invoke<BOOL>(0x1DC2B631B0098B0Aull, h, Vector3{x, y, z});  // SET_BLIP_COORDS
    return returned();
}
// SixM blips use the game's own icons in a colour of their own (request 2026-12-12): the game's
// BLIP_MODIFIER_MISSION_SIDE colour (#C6A0F7, from blip_data), and a SixM text label as name when the game's
// text tables hold it (SixM content pack); a missing label is never applied, so no blank names.
// The icon comes from SET_BLIP_SPRITE, as in the game's own scripts (map_legend::icon): in the game's order, after
// the modifier and before the name. TRUE as most of the game's calls pass (the native then also keeps it as the
// blip's parameter icon). Without it every SixM blip drew as a plain dark circle (0.2.40).
inline void present(int h, uint32_t style) {
    const bool sixm = map_legend::sixmColour(style);
    if (sixm) vh::invoke<BOOL>(0x40E921D099D2C9B5ull, h, Hash(0xC45132D4u));  // BLIP_ADD_MODIFIER(BLIP_MODIFIER_MISSION_SIDE)
    if (const auto icon = map_legend::icon(style)) vh::invoke<void>(0xF812ADA38B08B2CDull, h, Hash(icon), TRUE);  // SET_BLIP_SPRITE
    // Every SixM blip carries a name (players too, in the game's colour): the pause map shows the name when the cursor
    // rests on a blip, and an unnamed blip cannot be hovered. The labels are
    // the game's own (map_legend.hpp), as its scripts name blips: _BLIP_SET_TEXT_BY_HASH after the modifiers.
    const auto nameLabel = map_legend::nameLabel(style);
    if (nameLabel && vh::invoke<BOOL>(0x8BA6C1B45C849525ull, Hash(nameLabel)) && returned())  // DOES_TEXT_LABEL_EXIST
        vh::invoke<void>(0xDDBB343E2839E45Eull, h, Hash(nameLabel));  // _BLIP_SET_TEXT_BY_HASH
}
inline bool remove(int h) {
    int handle = h;
    vh::invoke<void>(0xB8555AB50D3C3625ull, &handle);  // REMOVE_BLIP(Blip*)
    if (!returned()) return false;
    const auto exists = vh::invoke<BOOL>(0xBF7F4C4E327D05E8ull, h);  // DOES_BLIP_EXIST
    return returned() && !exists;
}
}  // namespace blips

// 0.2.43 fix (DressHold, remote_lease.hpp): the network entities of replicas kept invisible until they wear their
// outfit. Written by OutfitHost (outfit_host.inl) every pass; the visibility repair below leaves them hidden.
static std::set<uint64_t> dressHeldEntities;

#ifdef VH_REMOTE_PED_RESERVATION_VERSION

#ifdef SIXM_SNOW_PROBE
std::wstring ownFile(const std::wstring &name);
#endif
class RemoteReservations {
    // The client's mailboxes, held between ticks (HeldChannel, observation_channel.hpp).
    HeldChannel<RemoteInterest> interestChannel;
    HeldChannel<RemotePlacementV8> poseChannel;  // smooth sync (0.2.43): read every frame by frame()
    using Reserve = uint64_t (*)(VhReplicaKey);
    using Cancel = void (*)(uint64_t);
    Reserve reserve{};
    Cancel cancel{};
    struct Lease {
        RemoteIdentity id{};
        RemoteArrival arrival{};
        uint64_t ticket{}, labelFrames{}, lastFrame{}, maxFrameMs{};
        bool submitted{}, drawable{}, confirmed{}, staleSeat{};
        // Smooth sync (0.2.43, ped_follow.hpp): moved on every frame by frame(), while `moving` (seen, not seated in a
        // car, not held by an emote; update() keeps it). The last drive readback and the refusals, for the logs.
        PedFollow follow{};
        bool moving{};
        bool aimHeld{};  ///< 0.2.43: the weapon host's aim task walks it (WeaponGate); the follow keeps its corrections
        PostureHoldCheck posture{};  ///< an animation hold the player plainly left (a state never received) is ignored
        bool postureOverridden{};
        uint64_t followedUs{}, nextFollowLog{}, lastUpdateMs{}, nextBlockedLog{};
        int gaitWalk{-1}, gaitRun{-1}, gaitSprint{-1};
        float gaitSpeed{-1};
        unsigned placeRefused{}, budgetSkips{};
        bool held{};
        // 0.2.41.1: a replica the game shows hidden
        // (not visible, or alpha below 255) is repaired again every RemoteRepair::everyMs, not once per lease; and a
        // drive command the game refused is retried after a back-off, not never again for the rest of the lease.
        RemoteRepair repair{};
        DriveBackoff driveBackoff{};
        uint64_t jumpTick{}, jumpStarted{};
        ReplicaJump jumpState{};
        uint64_t model{}, lastModel{}, nextModelRead{}, submittedAt{}, modelRequestedAt{};
        uint64_t nextVisualLog{}, nextGaitLog{}, nextPoseLog{}, lastVisualState{~0ull};
        std::optional<WornKitSample> lastKits;
        AppearanceObservation appearance{};
        uint64_t confirmedAt{};  ///< the last update the replica was drawable, on screen and unoccluded (tag hold)
        TagAnchor tag{};         ///< the name tag's smoothed world point (shared/player_tag.hpp)
        TagProjection tagProjection{};
        Vehicle tagRide{};
        RideAnchor rideAnchor{};
        float tagRoof{};
        bool present{};          ///< 0.2.44: the replica exists and has a target now (a held one too: its tag stays)
        unsigned headMisses{};   ///< head bone readings that were not usable (logged once)
    };
#ifdef VH_REMOTE_PED_POSE_VERSION
#ifdef VH_REMOTE_PED_VISUAL_VERSION
#ifdef VH_REMOTE_PED_DRIVE_VERSION
    decltype(&remotePedDrive) drive{};
    using Jump = BOOL (*)(uint64_t,BOOL,int*);
    Jump jump{};
#endif
    using ReadModel = BOOL (*)(uint64_t, uint64_t*);
    ReadModel readModel{};
    using ReadKit = BOOL (*)(uint64_t,uint32_t,uint32_t*);
    ReadKit readKit{};
    decltype(&remotePedVisual) visual{};
#endif
    decltype(&remotePedSubmit) submit{};
    decltype(&remotePedPresent) move{};
    decltype(&remotePedReadPose) readPose{};
    decltype(&remotePedBackendAvailable) backend{};
    using PedState = VhPedState (*)(uint64_t);
    PedState pedState{};
    RemotePlacementV8 placements{};
#endif
    std::array<Lease, 32> leases{};
    RemoteInterest last{};
    // 0.2.44 (report: every body change of the creator released and made again every other player's replica): a
    // moment without a valid interest (the local body changed, a respawn, a fade, the client's world held) keeps every
    // lease for leaseGraceMs, a little longer than the client holds its world (LiveAdapter::worldHoldMs). Only a valid
    // interest that no longer lists a player, a closed permit (a save, the session ending) or a longer gap releases one.
    static constexpr uint64_t leaseGraceMs = 31000;
    uint64_t interestSeenAt{};
    bool graceLogged{};
    // Name tags: their text measured in the overlay's font, and who is talking, from the voice chat's status (read at
    // most every 100 ms, as the HUD panel does).
    HudText tagText;
    voice::StatusRecord tagVoice{};
    bool tagVoiceFresh{};
    uint64_t nextTagVoice{};
    struct Tag { std::array<char, 64> name; float x, y, opacity; double distance; bool speaking; Vehicle ride{}; uint64_t entity{}; };
    static constexpr int kHeadBone = 31086;  // SKEL_Head (GET_PED_BONE_COORDS bone tag; checked by usableHead)
public:
    /// 0.2.44: the shared replica lookup (replica_peds.inl, defined after this class), for name tags on a ViceHook without
    /// remotePedHandle.
    Ped (*tagBody)(const RemoteReservations &, uint64_t entity) = nullptr;
    std::set<uint64_t> seatedVehicles;
    // OwnedVehicles clears its set before our update. Shared traffic supplies
    // independent holds at the end of the frame for the next simulation pass.
    std::set<uint64_t> trafficRiders;
    bool riding(uint64_t ticket) const {
        return seatedVehicles.contains(ticket) || trafficRiders.contains(ticket);
    }
    /// Combat (combat_host.inl): each live remote player's identity and game position. Every created replica, on screen
    /// or not: "confirmed" also needs it on screen and not occluded, which flickers at arm's length in a fist fight (the
    /// camera close to the two players) and dropped the swings and shots of those frames (fix 0.2.40).
    template <class F> void forEachRemote(F f) const {
#ifdef VH_REMOTE_PED_POSE_VERSION
        if (!readPose) return;
        for (const auto &l : leases) {
            if (!l.ticket || !l.submitted || !l.id.entity) continue;
            Vector3 p{}; float heading{};
            if (readPose(l.ticket, &p, &heading)) f(l.id, p);
        }
#else
        (void)f;
#endif
    }
    // Body shape (body_host.inl): each replica's network entity (the remote player's; l.id.session is the viewer's own,
    // audit 0.2.40 B1), ticket, game position and model key (0 unknown). Every live lease, on screen or not, so a replica
    // out of sight for a moment is not forgotten (S13).
    template<class F> void forEachReplica(F&& f) const {
        forEachReplicaIdentity([&](const RemoteIdentity &id, uint64_t ticket, const Vector3 &p, uint64_t model) {
            f(uint64_t(id.entity), ticket, p, model);
        });
    }
    template<class F> void forEachReplicaIdentity(F&& f) const {
#if defined(VH_REMOTE_PED_POSE_VERSION) && defined(VH_REMOTE_PED_VISUAL_VERSION)
        for (const auto& l : leases) {
            if (!l.submitted || !l.ticket || !l.id.entity || !readPose) continue;
            Vector3 p{}; float heading{}; uint64_t model{};
            if (!readPose(l.ticket, &p, &heading)) continue;
            if (!readModel || !readModel(l.ticket, &model)) model = 0;
            f(l.id, l.ticket, p, model);
        }
#endif
    }
    bool retireStuckRider(Id session, Id world, Id entity, uint64_t ticket) {
        for (auto &l : leases) {
            if (!ticket || l.ticket != ticket || !l.submitted || l.id.session != session ||
                l.id.world != world || l.id.entity != entity) continue;
            l.staleSeat = true;
            return true;
        }
        return false;
    }
    uint64_t ticketFor(Id session,Id world,Id entity) const {
        for(const auto &l:leases)
            if(l.submitted && l.ticket && l.id.session==session && l.id.world==world && l.id.entity==entity) return l.ticket;
        return 0;
    }
    /// SixM Online emotes (social_host.inl): the live ticket of a nearby player's replica by network entity (0: none),
    /// where that replica stands, and where the server has that player now.
    uint64_t socialTicket(Id entity) const {
        for (const auto &l : leases)
            if (l.submitted && l.ticket && l.id.entity == entity) return l.ticket;
        return 0;
    }
    bool socialPose(uint64_t ticket, Vector3 &at) const {
#ifdef VH_REMOTE_PED_POSE_VERSION
        float heading{};
        return ticket && readPose && readPose(ticket, &at, &heading);
#else
        (void)ticket; (void)at; return false;
#endif
    }
    bool socialTarget(Id entity, float &x, float &y) const {
#ifdef VH_REMOTE_PED_POSE_VERSION
        for (unsigned i = 0; i < placements.interest.count && i < placements.poses.size(); ++i)
            if (placements.interest.visible[i].entity == entity && placements.models[i] != RemotePlacement::awaitingModel &&
                placements.poses[i].valid()) {
                x = placements.poses[i].x;
                y = placements.poses[i].y;
                return true;
            }
#endif
        (void)entity; (void)x; (void)y;
        return false;
    }
    /// 0.2.43 weapon sync (weapon_host.inl): where the client has that player now and its velocity (game units), for the
    /// aim-while-moving task that takes over from the travel task while the player aims.
    bool aimGoal(Id entity, NativePose &pose, Vec3f &velocity) const {
#ifdef VH_REMOTE_PED_POSE_VERSION
        for (unsigned i = 0; i < placements.interest.count && i < placements.poses.size(); ++i)
            if (placements.interest.visible[i].entity == entity && placements.models[i] != RemotePlacement::awaitingModel &&
                placements.poses[i].valid()) {
                pose = placements.poses[i];
                velocity = placements.velocities[i];
                return true;
            }
#endif
        (void)entity; (void)pose; (void)velocity;
        return false;
    }
    // ---- the replica of a network entity (replica_peds.inl; emotes and body shape, audit 0.2.40 B1/S14) --------------
    /// The live lease of a player's network entity: its ticket, the replica's game position and model key (0 unknown).
    bool replicaOf(Id entity, uint64_t &ticket, Vector3 &at, uint64_t &model, float *headingOut = nullptr) const {
        ticket = 0; model = 0;
#if defined(VH_REMOTE_PED_POSE_VERSION) && defined(VH_REMOTE_PED_VISUAL_VERSION)
        for (const auto &l : leases) {
            if (!entity || !l.submitted || !l.ticket || l.id.entity != entity || !readPose) continue;
            float heading{};
            if (!readPose(l.ticket, &at, &heading)) return false;
            if (headingOut) *headingOut = heading;
            if (!readModel || !readModel(l.ticket, &model)) model = 0;
            ticket = l.ticket;
            return true;
        }
#else
        (void)entity; (void)at;
#endif
        return false;
    }
    /// ViceHook's own ped for a ticket (SixM fork export remotePedHandle): 1 found, 0 none, -1 this ViceHook lacks it.
    static int replicaHandle(uint64_t ticket, Ped &out) {
        using Handle = BOOL (*)(uint64_t, Ped *);
        static const Handle handle = [] {
            const auto module = GetModuleHandleW(L"ViceHook.dll");
            return module ? reinterpret_cast<Handle>(GetProcAddress(module, "remotePedHandle")) : Handle{};
        }();
        out = Ped{};
        if (!handle) return -1;
        return handle(ticket, &out) && out.valid() ? 1 : 0;
    }
    // ---- the walk to a fixed point of the world (world_walk.hpp), shared by the players and the server's people ----------
    static world_walk::Switch &worldWalk() {
        static world_walk::Switch s;
        if (!s.checked()) {
            struct Memory {
                bool read(uint64_t a, void *out, size_t n) const { return native_cash::peek(a, out, n); }
            };
            const bool build = world_walk::known(Memory{}, reinterpret_cast<uint64_t>(getGameBase()));
            const auto module = GetModuleHandleW(L"ViceHook.dll");
            const bool handles = module && GetProcAddress(module, "remotePedHandle");
            s.decide(build && handles);
            logLine(!handles ? "SixM world_walk: this ViceHook has no remotePedHandle, remotes walk relative to the viewer" :
                    build ? "SixM world_walk: remotes walk to fixed points" : "SixM world_walk: not this game build, remotes walk relative to the viewer");
        }
        s.wake(GetTickCount64());
        return s;
    }
    /// A travel step as a walk to a fixed point. `state` gets the gait before it, as remotePedDrive gives it. False: not
    /// sent (given up for the session when the game refused it): the next frame sends the relative task.
    template <class Drive> static bool walkToPoint(uint64_t ticket, Ped local, const PedStep &s, Drive drive, VhDriveState &state) {
        Ped body{};
        world_walk::Cells cells;
        if (replicaHandle(ticket, body) != 1 || body == local ||
            !world_walk::pack(s.goal.x, s.goal.y, s.goal.z, std::clamp(s.blend, 1.f, 2.f), cells)) return false;
        drive(ticket, 0, Vector3{}, 0.f, 0.f, &state);
        ENTITY::FREEZE_ENTITY_POSITION(body, FALSE);
        if (!returned()) return false;
        nativeInit(world_walk::goStraightToCoord);
        vh::push(body);
        for (const auto c : cells.at) nativePush64(c);
        nativeCall();
        if (returned()) return true;
        worldWalk().refused();
        logLine("SixM world_walk: refused by the game, remotes walk relative to the viewer");
        return false;
    }
    static void sawGait(bool gait) {
        if (worldWalk().saw(gait, GetTickCount64())) logLine("SixM world_walk: no gait seen under it, remotes walk relative to the viewer for a minute");
    }
    // Only after a successful owned readPose on this script fiber. Resolve the ticket again,
    // never a nearby or cached body. Use the Kerosene src/lab.cpp "nudge" signature, leaving
    // steering to the task instead of forcing heading on every correction (105/171 frames).
    static bool nudgeTravel(uint64_t ticket, Ped local, const PedFollow &follow, const PedStep &step) {
        if (!follow.keepTravel(step) || !step.at.valid()) return false;
        Ped body{};
        if (replicaHandle(ticket,body)!=1 || body==local) return false;
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(body,Vector3{step.at.x,step.at.y,step.at.z},TRUE,TRUE,FALSE,-1.f);
        return returned();
    }
    // ---- end of the replica lookup accessors ---------------------------------------------------------------------------
    RemoteReservations() {
        auto module = GetModuleHandleW(L"ViceHook.dll");
        if (!module) return;
#ifdef VH_REMOTE_PED_POSE_VERSION
#ifdef VH_REMOTE_PED_VISUAL_VERSION
#ifdef VH_REMOTE_PED_DRIVE_VERSION
        jump=reinterpret_cast<Jump>(GetProcAddress(module,"remotePedJump"));
        drive=reinterpret_cast<decltype(drive)>(GetProcAddress(module,"remotePedDrive"));
#endif
        readKit=reinterpret_cast<ReadKit>(GetProcAddress(module,"remotePedKitState"));
        readModel=reinterpret_cast<ReadModel>(GetProcAddress(module,"remotePedModel"));
        visual=reinterpret_cast<decltype(visual)>(GetProcAddress(module,"remotePedVisual"));
#endif
        submit=reinterpret_cast<decltype(submit)>(GetProcAddress(module,"remotePedSubmit"));
        move=reinterpret_cast<decltype(move)>(GetProcAddress(module,"remotePedPresent"));
        readPose=reinterpret_cast<decltype(readPose)>(GetProcAddress(module,"remotePedReadPose"));
        backend=reinterpret_cast<decltype(backend)>(GetProcAddress(module,"remotePedBackendAvailable"));
        pedState=reinterpret_cast<PedState>(GetProcAddress(module,"remotePedState"));
#endif
        reserve = reinterpret_cast<Reserve>(GetProcAddress(module, "reserveRemotePed"));
        cancel = reinterpret_cast<Cancel>(GetProcAddress(module, "cancelRemotePed"));
    }
    uint64_t appliedRevision{}, clockChecked{};
    unsigned environmentInterval{}, clockPoll{250};
    WeatherPresentation weather;
    // 0.2.43 weather evidence: what was last asked of the game and when to read back what it shows.
    uint32_t weatherAsked{}, gameWeather{};
    uint64_t weatherCheckAt{}, weatherLateCheckAt{}, weatherWatchAt{}, worldLogged{};
    int gameMinuteMs{};  // GET_MILLISECONDS_PER_GAME_MINUTE at the last new record (5000 on 1.0.2.1: time_scale 12)
#ifdef VH_REMOTE_PED_POSE_VERSION
    static constexpr uint64_t kGetForcedWeather = 0x0A2C87B322A9F541ull;  // _GET_FORCED_WEATHER(&persistent, &other)
    static uint32_t forcedWeather() {
        uint32_t persistent = 0, other = 0;
        vh::invoke<void>(kGetForcedWeather, &persistent, &other);
        return returned() ? persistent : 0;
    }
    static void weatherName(uint32_t hash, char (&out)[24]) {
        const auto name = WorldSettings::weatherNameOf(hash);
        if (!name.empty()) std::snprintf(out, sizeof out, "%.*s", int(name.size()), name.data());
        else std::snprintf(out, sizeof out, "%08X", hash);
    }
    /// One evidence line: what the game shows now against what SixM asked for ("SixM weather check ...").
    void logWeather(const char *when) {
        const uint32_t prev = MISC::GET_PREV_WEATHER_TYPE_HASH_NAME();
        const bool prevOk = returned();
        const uint32_t next = MISC::GET_NEXT_WEATHER_TYPE_HASH_NAME();
        const bool nextOk = returned();
        const uint32_t forced = forcedWeather();
        char asked[24], line[200];
        weatherName(weatherAsked, asked);
        std::snprintf(line, sizeof line, "SixM weather check (%s) asked=%s hash=%08X prev=%08X next=%08X persistent=%08X read_ok=%d taken=%d",
                      when, asked, weatherAsked, prev, next, forced, int(prevOk && nextOk), int(nextOk && next == weatherAsked));
        logLine(line);
    }
    /// 0.2.43: the server's weather, set the way the game keeps it (measured;
    /// VISE's weather-time-water-1.0.2.1.md). SET_WEATHER_TYPE(hash,
    /// now, persist, overTime, seconds, flags, p6): (hash, 1, 1, 0, 0, 2, 0) at once and persistent, the clouds too;
    /// (hash, 0, 0, 1, seconds, 0, 0) a blend over `seconds` that stays at its end (persistent). The call before 0.2.43,
    /// (hash, 1, 0, 1, 0, 0, 0), only jumps to a weather within the game's own cycle, which holds none of the AM_ types.
    /// Hash 0: the lock released (releaseWeather).
    bool writeWeather(uint32_t hash, float seconds) {
        if (!hash) return releaseWeather();
        if (!weatherAsked) {
            gameWeather = MISC::GET_NEXT_WEATHER_TYPE_HASH_NAME();  // the game's own (in its cycle), for the release
            if (!returned()) gameWeather = 0;
        }
        if (seconds > 0) MISC::SET_WEATHER_TYPE(hash, FALSE, FALSE, TRUE, seconds, FALSE, FALSE);
        else MISC::SET_WEATHER_TYPE(hash, TRUE, TRUE, FALSE, 0.f, 2, FALSE);
        const bool ok = returned();
        char name[24], line[160];
        weatherName(hash, name);
        std::snprintf(line, sizeof line, "SixM weather apply %s hash=%08X %s %.0f s returned=%d", name, hash,
                      seconds > 0 ? "blend" : "now", double(seconds), int(ok));
        logLine(line);
        if (ok) {
            weatherAsked = hash;
            const auto now = GetTickCount64();
            weatherCheckAt = now + 3000;
            weatherLateCheckAt = now + uint64_t(seconds * 1000.f) + 5000;
            weatherWatchAt = now + 60000;
        }
        return ok;
    }
    /// The lock released (leaving, or the server names no weather any more). A persistent type outside the game's cycle
    /// (every AM_ type) can stay persistent after CLEAR_WEATHER_TYPE_PERSIST (NOTES.md, "Clearing"): the game's own
    /// weather from before, then the one the clear moved to, then a random one of its cycle, set the cycle's way (now,
    /// not persistent), ends it, as the Kerosene menu's Back to Normal does.
    bool releaseWeather() {
        MISC::CLEAR_WEATHER_TYPE_PERSIST();
        if (!returned()) return false;
        for (uint32_t h : {gameWeather, uint32_t(MISC::GET_NEXT_WEATHER_TYPE_HASH_NAME())}) {
            if (!forcedWeather()) break;
            if (h) MISC::SET_WEATHER_TYPE(h, TRUE, FALSE, FALSE, 0.f, FALSE, FALSE);
        }
        if (forcedWeather()) {
            MISC::SET_RANDOM_WEATHER_TYPE(FALSE, FALSE);
            const uint32_t h = MISC::GET_NEXT_WEATHER_TYPE_HASH_NAME();
            if (returned() && h) MISC::SET_WEATHER_TYPE(h, TRUE, FALSE, FALSE, 0.f, FALSE, FALSE);
        }
        char line[120];
        std::snprintf(line, sizeof line, "SixM weather released: game's own %08X, next %08X, persistent %08X", gameWeather,
                      MISC::GET_NEXT_WEATHER_TYPE_HASH_NAME(), forcedWeather());
        logLine(line);
        weatherAsked = gameWeather = 0;
        weatherCheckAt = weatherLateCheckAt = weatherWatchAt = 0;
        return true;
    }
#endif
#ifdef VH_REMOTE_PED_POSE_VERSION
    /// Winter weathers (snow.hpp): ground snow and the blizzard's wind on top of the weather type.
    struct SnowGame {
        struct Memory {
            bool read(uint64_t a, void *out, size_t n) const { return native_cash::peek(a, out, n); }
            bool write(uint64_t a, const void *data, size_t n) const noexcept {
                __try { std::memcpy(reinterpret_cast<void *>(a), data, n); return true; }
                __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
            }
            bool writeConstant(uint64_t a, const void *data, size_t n) const noexcept {
                DWORD was = 0, ignored = 0;
                if (!VirtualProtect(reinterpret_cast<void *>(a), n, PAGE_READWRITE, &was)) return false;
                const bool ok = write(a, data, n);
                VirtualProtect(reinterpret_cast<void *>(a), n, was, &ignored);
                return ok;
            }
        };
        int state{};         // 0 unchecked, 1 usable, -1 not this build
        uint64_t address{};  // the snow level override
        snow::cover::Cover sheet;  // the snow on the ground
        snow::cover::Kind kind{snow::cover::Kind::whole};
        int sheetSaid{-1};
        unsigned failing{};  // one bit per call below that the game did not take: one line when it starts, one when it ends
        bool taken(unsigned bit, const char *what) {
            const bool ok = returned();
            if (ok == !(failing & bit)) return ok;
            failing ^= bit;
            char line[120];
            std::snprintf(line, sizeof line, ok ? "SixM snow: %s taken again" : "SixM snow: %s not taken by the game, tried again every 2 s", what);
            logLine(line);
            return ok;
        }
        bool cover(bool wanted) {
            const uint64_t base = reinterpret_cast<uint64_t>(getGameBase());
            const bool ok = wanted ? sheet.set(Memory{}, base, kind) : sheet.release(Memory{});
            const int say = sheet.state() == snow::cover::Cover::State::unusable ? 3 : !ok ? 2 : sheet.holding() ? 1 : 0;
            if (say != sheetSaid) {
                sheetSaid = say;
                logLine(say == 3 ? "SixM snow: no sheet of snow on this game build" : say == 2 ? "SixM snow: the sheet of snow waits for the game"
                        : say == 1 ? "SixM snow: the sheet of snow is on" : "SixM snow: the sheet of snow is off");
            }
            return ok || say == 3;
        }
        /// What the game made of it: `drawn` tells whether the pass has run at all.
        void describe(char *line, size_t size) const {
            const Memory m;
            const uint64_t base = reinterpret_cast<uint64_t>(getGameBase()), object = sheet.object();
            uint32_t mode = 0; float begins = -1, corner = 0; uint64_t textures = 0, map = 0;
            const bool ok = object && m.read(object + snow::cover::modeAt, &mode, 4) && m.read(object + snow::cover::nearAt, &begins, 4) &&
                            m.read(object + snow::cover::texturesAt, &textures, 8) && m.read(base + snow::cover::coverageRva, &map, 8) &&
                            m.read(base + snow::cover::constantsRva, &corner, 4);
            std::snprintf(line, size, "SixM snow sheet held=%d read=%d mode=%u begins=%.0f textures=%d map=%d trees=%d drawn=%d", int(sheet.holding()),
                          int(ok), mode, double(begins), int(textures != 0), int(map != 0), int(sheet.rows()), int(corner != 0));
        }
        static bool put(uint64_t a, float v) noexcept {
            __try { *reinterpret_cast<volatile float *>(a) = v; return true; }
            __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
        bool level(float v) {
            if (!state) {
                address = snow::bind(Memory{}, reinterpret_cast<uint64_t>(getGameBase()));
                state = address ? 1 : -1;
                logLine(address ? "SixM snow: ground snow ready" : "SixM snow: no ground snow on this game build");
            }
            if (state < 0) return true;  // nothing to set, nothing to hand back
            if (put(address, v)) return true;
            state = -1;
            logLine("SixM snow: the snow level cannot be written; ground snow off");
            return true;
        }
        bool wind(float v) {
            MISC::SET_WIND_SPEED(v);
            return taken(1, "the wind (SET_WIND_SPEED)");
        }
    } snowGame;
    /// The falling snow (snow.hpp fall): emitters of the game's snow machine effect, moved every frame.
    struct SnowFall {
        static constexpr uint64_t kStart = 0x98DF1D7AC33CD18Cull;        // START_PARTICLE_FX_LOOPED_AT_COORD
        static constexpr uint64_t kLoaded = 0x6EC70A299A448D0Dull, kRequest = 0x43F2B1700D4DCAC4ull, kUse = 0x3DCB22ED5EF24F80ull;
        static constexpr uint64_t kShapeResult = 0xAEF704E212175383ull;  // GET_SHAPE_TEST_RESULT
        struct How {  // a test build changes these
            snow::fall::Box box{};
            float scale{}, bright{};  // 0: the look's own size, the hour's own brightness
            float lead{.5f};   // seconds the box is ahead of a moving camera
            bool sky{true};
            int emitters{-1};  // below 0: the look's own
        } how;
        std::vector<int> handles;
        snow::fall::Sky sky;
        uint32_t seed{0x5E0Fu};
        uint64_t stepAt{}, fewerAt{}, checkAt{}, lastAt{};
        unsigned probes{};
        snow::fall::Motion motion;
        float size{}, bright{1.f};  // what the emitters have
        const snow::Look *said{};
        bool failed{}, met{};
        void clear() {  // the flakes in the air live out their few seconds
            if (handles.empty()) return;
            for (const int h : handles) GRAPHICS::STOP_PARTICLE_FX_LOOPED(h, FALSE);
            handles.clear();
            said = nullptr;
            remember();
        }
        // The emitters outlive this module when it is unloaded in a running game (nothing can be asked of the game then),
        // so the process's environment keeps their handles and the next module ends them.
        static constexpr const char *kKept = "SIXM_SNOW_EMITTERS";
        void remember() const {
            std::string list;
            for (const int h : handles) list += std::to_string(h) + ' ';
            SetEnvironmentVariableA(kKept, list.empty() ? nullptr : list.c_str());
        }
        void endStrays() {
            char list[2048]{};
            const DWORD n = GetEnvironmentVariableA(kKept, list, sizeof list);
            if (!n || n >= sizeof list) return;
            for (char *at = list, *end = nullptr;; at = end) {
                const long h = std::strtol(at, &end, 10);
                if (end == at) break;
                GRAPHICS::STOP_PARTICLE_FX_LOOPED(int(h), FALSE);
            }
            SetEnvironmentVariableA(kKept, nullptr);
            logLine("SixM snow: the emitters of an earlier module ended");
        }
        /// From well above every tower: started 60 m up, inside the hollow of a tall hotel, the probe missed the roof, met
        /// the lobby's floor and it snowed in there (a player's video, 2026-12-28). And never inside an interior.
        bool top(Vector3 cam, float x, float y, float &z) {
            const int room = INTERIOR::GET_INTERIOR_AT_COORDS(Vector3{x, y, cam.z});
            if (returned() && room) return false;
            const int h = SHAPETEST::START_EXPENSIVE_SYNCHRONOUS_SHAPE_TEST_LOS_PROBE(Vector3{x, y, cam.z + 300.f}, Vector3{x, y, cam.z - 12.f}, 1 | 16, Entity{}, 7);
            if (!returned()) return false;
            alignas(16) std::uint64_t got[2] = {}, end[2] = {}, normal[2] = {}, ent[2] = {};
            const auto st = vh::invoke<std::uint32_t>(kShapeResult, h, got, end, normal, ent, FALSE);
            if (!returned() || st != 2) return false;
            z = cam.z - 12.f;
            if (!(got[0] & 0xFF)) return true;  // nothing there: open all the way down
            Vector3 at{};
            std::memcpy(&at, end, sizeof at);
            z = at.z;
            return std::isfinite(z);
        }
        /// Once a frame while SixM drives the weather; look: null or without emitters, nothing falls any more.
        void frame(const snow::Look *look, uint64_t now) {
            namespace fall = snow::fall;
            if (!met) { met = true; endStrays(); }
            if ((!look || !look->emitters) && handles.empty()) return;
            const int hour = CLOCK::GET_CLOCK_HOURS(), minute = returned() ? CLOCK::GET_CLOCK_MINUTES() : 0;
            const float dark = returned() ? fall::night(float(hour) + float(minute) / 60.f) : 0.f;
            const auto cam = CAM::GET_FINAL_RENDERED_CAM_COORD();
            if (!returned() || !std::isfinite(cam.x + cam.y + cam.z)) return;
            const auto turn = CAM::GET_FINAL_RENDERED_CAM_ROT(2);
            if (!returned() || !std::isfinite(turn.x + turn.z)) return;
            motion.see({cam.x, cam.y, cam.z}, presentationMicros());  // flakes stay where they were made
            lastAt = now;
            // The player's own speed counts too: a camera that swings around somebody who stands is no journey.
            const auto self = PLAYER::PLAYER_PED_ID();
            const float own = returned() && self.valid() ? ENTITY::GET_ENTITY_SPEED(self) : 0.f;
            const float pace = returned() && std::isfinite(own) ? fall::pace(std::min(own, motion.metres())) : 0.f;
            const unsigned byDay = !look ? 0u : how.emitters >= 0 ? std::min(unsigned(how.emitters), fall::most) : look->emitters;
            const unsigned want = fall::moving(byDay, how.emitters >= 0 ? byDay : fall::emitters(byDay, dark), pace);
            const auto air = fall::air({cam.x, cam.y, cam.z}, turn.z, turn.x, motion.speed(), how.box, how.lead);
            probes += sky.look(air, how.box.across, now, 6 + unsigned(motion.metres() / 5.f), [&](float x, float y, float &z) { return top(cam, x, y, z); });
            const Vector3 rotation{};
            const auto spot = [&](fall::Point &p) { return fall::place(sky, air, how.box, now, seed, p, how.sky); };
            if (now >= checkAt) {  // the game dropped some (a cutscene, a load): made again
                checkAt = now + 2000;
                std::erase_if(handles, [](int h) { const BOOL there = GRAPHICS::DOES_PARTICLE_FX_LOOPED_EXIST(h); return returned() && !(there & 0xFF); });
            }
            if (look) {
                const float asked = how.scale > 0 ? how.scale : look->flake * fall::grown(byDay, pace), light = how.bright > 0 ? how.bright : fall::brightness(dark);
                if (asked != size) {
                    size = asked;
                    for (const int h : handles) GRAPHICS::SET_PARTICLE_FX_LOOPED_SCALE(h, size);
                }
                if (std::abs(light - bright) > .02f) {
                    bright = light;
                    for (const int h : handles) GRAPHICS::SET_PARTICLE_FX_LOOPED_COLOUR(h, bright, bright, bright, FALSE);
                }
            }
            if (handles.size() != want && now >= stepAt) {  // one a frame: the most take 2 s at 30 frames a second
                fall::Point p{};
                if (handles.size() > want) {
                    if (!want || now >= fewerAt) { GRAPHICS::STOP_PARTICLE_FX_LOOPED(handles.back(), FALSE); handles.pop_back(); remember(); fewerAt = now + 200; }
                } else if (spot(p) && !start(p, rotation)) stepAt = now + 5000;
            }
            for (unsigned i = 0; i < handles.size(); ++i) {
                fall::Point p{cam.x, cam.y, cam.z + 200.f};  // no open sky here: high up, where nobody sees them
                (void)spot(p);
                GRAPHICS::SET_PARTICLE_FX_LOOPED_OFFSETS(handles[i], Vector3{p.x, p.y, p.z}, rotation);
            }
            if (said != look && handles.size() == want && want) {
                said = look;
                char line[96];
                std::snprintf(line, sizeof line, "SixM snow: falling, %u emitters", want);
                logLine(line);
            }
        }
        bool start(const snow::fall::Point &p, const Vector3 &rotation) {
            const Hash asset = Hash(rworld::joaat(snow::fall::asset));
            const BOOL ready = vh::invoke<BOOL>(kLoaded, asset);
            if (!returned()) return false;
            if (!(ready & 0xFF)) { vh::invoke<void>(kRequest, asset); return false; }
            vh::invoke<void>(kUse, asset);
            if (!returned()) return false;
            const int h = vh::invoke<int>(kStart, int(rworld::joaat(snow::fall::effect)), Vector3{p.x, p.y, p.z}, rotation, size, FALSE, FALSE, FALSE, FALSE, 0);
            const bool ok = returned() && h;
            if (ok == failed) logLine(ok ? "SixM snow: the falling snow starts again" : "SixM snow: the falling snow did not start, tried again every 5 s");
            failed = !ok;
            if (!ok) return false;
            if (bright != 1.f) GRAPHICS::SET_PARTICLE_FX_LOOPED_COLOUR(h, bright, bright, bright, FALSE);
            handles.push_back(h);
            remember();
            return true;
        }
    } snowFall;
    snow::Presentation snowShown;
    uint64_t snowLogAt{};
#ifdef SIXM_SNOW_PROBE
    /// Test builds: `sixm-snow.txt` beside the module, read every second. "use=<name>" picks the line that begins with
    /// that name, "use=cycle every=20" goes through all of them; the name is on the screen. What a line can have:
    /// n=<emitters> s=<scale> across= below= above= ahead=<metres> lead=<seconds> bright=<times>, roof=0: also indoors, sheet=whole|storm|off
    struct Variant { std::string name; SnowFall::How how; snow::cover::Kind sheet{snow::cover::Kind::whole}; };
    std::vector<Variant> variants{Variant{}};
    size_t variant{};
    uint64_t snowProbeAt{}, variantAt{}, frameLogAt{}, frames{}, fallUs{};
    unsigned cycleS{};
    std::string snowProbeText;
    static std::string keyOf(const std::string &line, const char *key) {
        const auto at = (" " + line).find(std::string(" ") + key + "=");
        if (at == std::string::npos) return {};
        const auto from = at + std::strlen(key) + 1;
        return line.substr(from, line.find_first_of(" \t", from) - from);
    }
    static float numberOf(const std::string &line, const char *key, float other) {
        const auto v = keyOf(line, key);
        return v.empty() ? other : float(std::atof(v.c_str()));
    }
    void pickVariant(size_t i, uint64_t now) {
        variant = i;
        variantAt = now;
        snowFall.clear();
        snowFall.stepAt = 0;
        snowFall.how = variants[i].how;
        snowGame.kind = variants[i].sheet;
        logLine(("SixM snow probe: " + variants[i].name).c_str());
    }
    void snowProbe(uint64_t now) {
        if (now >= snowProbeAt) {
            snowProbeAt = now + 1000;
            std::string text(8192, '\0');
            size_t n = 0;
            if (FILE *f = _wfopen(ownFile(L"sixm-snow.txt").c_str(), L"rb")) { n = std::fread(text.data(), 1, text.size(), f); std::fclose(f); }
            text.resize(n);
            if (snowProbeText != text) {
                snowProbeText = text;
                std::vector<Variant> read;
                std::string use = "cycle";
                cycleS = 0;
                for (size_t at = 0; at < text.size();) {
                    const auto end = std::min(text.find_first_of("\r\n", at), text.size());
                    const std::string line = text.substr(at, end - at);
                    at = end + 1;
                    if (line.empty() || line[0] == '#') continue;
                    if (const auto u = keyOf(line, "use"); !u.empty()) { use = u; cycleS = unsigned(numberOf(line, "every", 20.f)); continue; }
                    Variant v;
                    v.name = line.substr(0, line.find_first_of(" \t"));
                    auto &h = v.how;
                    h.emitters = int(numberOf(line, "n", -1));
                    h.scale = std::clamp(numberOf(line, "s", 0), 0.f, 20.f);
                    h.box.across = std::clamp(numberOf(line, "across", h.box.across), 1.f, 56.f);
                    h.box.below = numberOf(line, "below", h.box.below);
                    h.box.above = numberOf(line, "above", h.box.above);
                    h.box.ahead = numberOf(line, "ahead", h.box.ahead);
                    h.bright = numberOf(line, "bright", 0);
                    h.lead = std::clamp(numberOf(line, "lead", h.lead), 0.f, 3.f);
                    h.sky = numberOf(line, "roof", 1) != 0;
                    const auto sheet = keyOf(line, "sheet");
                    v.sheet = sheet == "off" ? snow::cover::Kind::off : sheet == "storm" ? snow::cover::Kind::storm : snow::cover::Kind::whole;
                    read.push_back(v);
                }
                if (read.empty()) read.push_back({});
                size_t pick = 0;
                for (size_t i = 0; i < read.size(); ++i) if (read[i].name == use) pick = i;
                if (use != "cycle") cycleS = 0;
                variants = read;
                pickVariant(pick, now);
            }
        }
        if (cycleS && now >= variantAt + cycleS * 1000ull) pickVariant((variant + 1) % variants.size(), now);
        if (!snowShown.shown()) return;
        drawText(("snow: " + variants[variant].name).c_str(), 0.5f, 0.02f, 0.022f, 0xFFFF00FF, 1);
        ++frames;
        if (now < frameLogAt) return;
        if (frameLogAt) {
            char line[200];
            std::snprintf(line, sizeof line, "SixM snow probe: %s emitters=%zu speed=%.0f frame_ms=%.1f ours_us=%.0f roof_probes=%u", variants[variant].name.c_str(),
                          snowFall.handles.size(), double(snowFall.motion.metres()), 10000.0 / double(frames), double(fallUs) / double(frames), snowFall.probes);
            logLine(line);
        }
        frameLogAt = now + 10000;
        frames = fallUs = 0;
        snowFall.probes = 0;
    }
#endif
    void applySnow(unsigned target, uint64_t now, float seconds) {
#ifdef SIXM_SNOW_PROBE
        snowProbe(now);
#endif
        const unsigned was = snowShown.shown();
        snowShown.update(target, now, seconds, snowGame);
#ifdef SIXM_SNOW_PROBE
        const auto fallFrom = presentationMicros();
#endif
        snowFall.frame(snow::look(snowShown.shown()), now);
#ifdef SIXM_SNOW_PROBE
        fallUs += presentationMicros() - fallFrom;
#endif
        if (was != snowShown.shown()) {
            const auto *l = snow::look(snowShown.shown());
            char line[160];
            std::snprintf(line, sizeof line, "SixM snow: %.*s over %.0f s", l ? int(l->name.size()) : 3,
                          l ? l->name.data() : "off", double(seconds));
            logLine(line);
            snowLogAt = now + uint64_t(seconds * 1000.f) + 3000;
        }
        if (snowLogAt && now >= snowLogAt && snowShown.shown()) {
            snowLogAt = now + 60000;
            const float seen = MISC::GET_SNOW_LEVEL();
            char line[160];
            std::snprintf(line, sizeof line, "SixM snow check asked=%.2f game=%.2f read_ok=%d emitters=%zu",
                          double(snowShown.level()), double(seen), int(returned()), snowFall.handles.size());
            logLine(line);
            snowGame.describe(line, sizeof line);
            logLine(line);
        }
    }
#endif
    bool worldApplying{};  // leave fix: applyWorld applied the server's world this pass (leaveWeather waits)
    bool pedDensityFailed{}, trafficDensityFailed{};
    /// 0.2.43 fix: the world-state densities (1 without one), the level the population gates fade the game's own from.
    float pedDensity() const {
#ifdef VH_REMOTE_PED_POSE_VERSION
        const auto& env=placements.environment;
        if (env.valid() && env.pedestrians>=0) return env.pedestrians;
#endif
        return 1.f;
    }
    float trafficDensity() const {
#ifdef VH_REMOTE_PED_POSE_VERSION
        const auto& env=placements.environment;
        if (env.valid() && env.traffic>=0) return env.traffic;
#endif
        return 1.f;
    }
    /// Leaving SixM Online (leave_host.inl, step world; audit #24): the server's weather lock released. applyWorld only
    /// released it while the capture was available, so after a kick or a crash the story kept the server's weather.
    /// True once nothing is held (CLEAR_WEATHER_TYPE_PERSIST returned, or SixM never set the weather).
    bool leaveWeather() {
#ifdef VH_REMOTE_PED_POSE_VERSION
        if (worldApplying) return false;  // applyWorld still sets the server's weather (its records are fresh): wait
        weather.update(0, 0, GetTickCount64(), [this](uint32_t hash, float) {
            if (hash) return false;
            const bool ok = releaseWeather();
            logLine(ok ? "SixM leave: world: the server's weather lock released (CLEAR_WEATHER_TYPE_PERSIST)"
                       : "SixM leave: world: CLEAR_WEATHER_TYPE_PERSIST did not return; tried again");
            return ok;
        });
        const bool snowing = snowShown.holding();
        snowFall.clear();
        const bool melted = snowShown.release(snowGame);
        if (snowing && melted) logLine("SixM leave: world: the snow handed back to the game");
        snowLogAt = 0;
        appliedRevision = 0;
        return melted && !weather.holding();
#else
        return true;
#endif
    }
    int arenaMinute{-1};
    lightning::Clock lightningClock;
    bool lightningFailed{}, lightningSaid{};
    bool applyWorld(const CharacterCapture& capture) {
        const auto now=GetTickCount64();
#ifdef VH_REMOTE_PED_POSE_VERSION
        const auto& env=placements.environment;
        auto write=[this](uint32_t hash, float seconds) {
            const bool ok=writeWeather(hash,seconds);
            if (!ok) logLine("SixM weather write unavailable");
            return ok;
        };
        if (!capture.available || !env.valid() || now<env.received ||
            !placements.validFor(capture.record.epoch,capture.interval,now) ||
            !permittedNow()) {
            // 0.2.43: the server's weather stays through a gap in the presentation (it was released and set again, and
            // the sky popped); the leave routine releases it when the session really ends (leaveWeather).
            worldApplying=false;
            appliedRevision=0;
            if (now > snowFall.lastAt + 2000) snowFall.clear();  // or the emitters stand still and heap the snow up
            return false;
        }
        worldApplying=true;
        const bool shownBefore=weatherAsked || snowShown.holding();  // a joiner gets the snow at once, as the weather
        weather.update(arenaGate.weather ? arenaGate.weather : env.weatherHash,capture.interval,now,write,float(env.transitionS));
        applySnow(env.snow,now,shownBefore ? float(env.transitionS) : 0.f);
        if (const unsigned mean = weatherAsked && !lightningFailed ? lightning::meanSeconds(WorldSettings::weatherNameOf(weatherAsked)) : 0; mean) {
            FILETIME ft{};
            GetSystemTimeAsFileTime(&ft);
            if (lightningClock.due(((uint64_t(ft.dwHighDateTime) << 32) | ft.dwLowDateTime) / 10000, mean)) {
                MISC::FORCE_LIGHTNING_FLASH();
                if (!returned()) { lightningFailed = true; logLine("SixM weather: the game's lightning call did not return; no flashes"); }
                else if (!std::exchange(lightningSaid, true)) logLine("SixM weather: first lightning flash asked for");
            }
        }
        if (weatherAsked && weatherCheckAt && now>=weatherCheckAt) { weatherCheckAt=0; logWeather("3 s"); }
        if (weatherAsked && weatherLateCheckAt && now>=weatherLateCheckAt) { weatherLateCheckAt=0; logWeather("after the blend"); }
        if (weatherAsked && weatherWatchAt && now>=weatherWatchAt) { weatherWatchAt=now+60000; logWeather("every 60 s"); }
        if (appliedRevision!=env.revision || environmentInterval!=capture.interval)
            pedDensityFailed=trafficDensityFailed=false;
        if (env.pedestrians>=0 && !pedDensityFailed) {
            PED::SET_PED_DENSITY_MULTIPLIER_THIS_FRAME(env.pedestrians);
            if (!returned()) { pedDensityFailed=true; logLine("SixM pedestrian density call unavailable"); }
        }
        if (env.traffic>=0 && !trafficDensityFailed) {
            VEHICLE::SET_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(env.traffic);
            if (!returned()) { trafficDensityFailed=true; logLine("SixM traffic density call unavailable"); }
        }
        if (std::exchange(arenaMinute,arenaGate.minute)!=arenaGate.minute) appliedRevision=0;  // an arena with its own hour
        if (appliedRevision!=env.revision || environmentInterval!=capture.interval || now-clockChecked>=clockPoll) {
            const bool fresh=appliedRevision!=env.revision || environmentInterval!=capture.interval;
            if(fresh){
                const int minuteMs=CLOCK::GET_MILLISECONDS_PER_GAME_MINUTE();
                gameMinuteMs=returned()?minuteMs:0;
                clockPoll=env.clockPollMs(gameMinuteMs);
            }
            appliedRevision=env.revision; environmentInterval=capture.interval; clockChecked=now;
            const auto time=arenaGate.minute>=0 ? arenaGate.minute*60 : env.timeAt(now);
            const int h=CLOCK::GET_CLOCK_HOURS(); if (!returned()) return true;
            const int m=CLOCK::GET_CLOCK_MINUTES(); if (!returned()) return true;
            const int s=CLOCK::GET_CLOCK_SECONDS(); if (!returned()) return true;
            const bool correction=env.clockOff(h*3600+m*60+s,time);
            if (correction) CLOCK::SET_CLOCK_TIME(time/3600,(time/60)%60,time%60,FALSE);
            // Evidence: every pass that corrects, the first after a new record, then every 30 s (it was every pass,
            // 5 a second while the server's clock ran slower than the game's).
            if (correction || fresh || now-worldLogged>=30000) {
                worldLogged=now;
                char evidence[260];
                std::snprintf(evidence,sizeof(evidence),"SixM world_state revision=%llu interval=%u expected=%u observed=%d corrected=%d returned=%d pedestrians=%.2f traffic=%.2f time_scale=%.1f game_minute_ms=%d poll_ms=%u",
                    env.revision,capture.interval,time,h*3600+m*60+s,correction,returned(),env.pedestrians,env.traffic,
                    double(env.rate),gameMinuteMs,clockPoll);
                logLine(evidence);
            }
        }
        return clockPoll<250 || (env.pedestrians>=0 && !pedDensityFailed) || (env.traffic>=0 && !trafficDensityFailed);
#else
        return false;
#endif
    }
    bool drawLabels(const CharacterCapture& capture) {
#ifdef VH_REMOTE_PED_VISUAL_VERSION
        bool active=false;
        std::array<Tag, 32> tags{};
        std::size_t tagCount = 0;
        const auto tagNow = GetTickCount64();
        const auto tagUs = presentationMicros();
        if (tagNow >= nextTagVoice) {
            nextTagVoice = tagNow + 100;
            RecordChannel<voice::StatusRecord> channel;  // the client owns it; opened for this read only
            voice::StatusRecord s{};
            tagVoiceFresh = channel.open(GetCurrentProcessId(), false) && channel.transfer(s, false) &&
                            s.version == voice::StatusRecord::currentVersion && s.pid == GetCurrentProcessId() && s.stamp &&
                            s.stamp <= tagNow && tagNow - s.stamp <= 2000;
            if (tagVoiceFresh) tagVoice = s;
        }
        for (auto& lease : leases) {
            // Temporary holds keep their tag. A synced death hides it
            // immediately, even during the normal occlusion grace period.
            if (stateGate.hideTag(lease.id.entity)) {
                lease.tag = {}; lease.tagProjection = {}; lease.tagRide = {}; lease.rideAnchor = {};
                lease.confirmedAt = 0;
                continue;
            }
            // Only a successful draw below carries history into the next frame.
            auto projection = lease.tagProjection;
            lease.tagProjection = {};
            if (!projection.atUs) lease.tag = {};
            if (!lease.ticket || !(lease.moving || lease.present)) continue;
            if (!permittedNow()) return false;
            active=true;
            const auto clock=GetTickCount64();
            if(lease.lastFrame) lease.maxFrameMs=(std::max)(lease.maxFrameMs,clock-lease.lastFrame);
            lease.lastFrame=clock;
            // A flicker of the 20 Hz on-screen/occlusion check no longer blinks the tag (tagHoldMs).
            if (!capture.available || !tagShown(lease.confirmedAt, clock)) continue;
            // 0.2.44: the body itself, read from the game this frame: ViceHook's ped for the ticket, else the replica the
            // shared lookup found (an older ViceHook without remotePedHandle: the tag sat on the ticket's pose).
            Ped body{};
            if (replicaHandle(lease.ticket, body) != 1) body = tagBody ? tagBody(*this, lease.id.entity) : Ped{};
            Vector3 p{}; float heading{};
            bool rooted = false;
            if (body.valid()) {
                p = vh::invoke<Vector3>(0x6C660BB25792A0F9ull, body, FALSE);  // GET_ENTITY_COORDS
                rooted = returned() && std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
            }
            if (!rooted && !readPose(lease.ticket,&p,&heading)) continue;
            double distance = std::hypot(p.x - capture.record.x, p.y - capture.record.y, p.z - capture.record.z);
            // Anchored to the replica's head bone, read from the game this frame, so the tag stays on the body when
            // the player crouches, climbs, lies on a car or ragdolls (0.2.41: it floated metres off). Without a
            // usable head bone: 1.15 m above the root, as before. Only the head's offset is smoothed (followBody).
            Vector3 anchor{p.x, p.y, p.z + tagAboveRootM};
            bool hasHead = false;
            if (body.valid()) {
                const Vector3 head = PED::GET_PED_BONE_COORDS(body, kHeadBone, Vector3{0.f, 0.f, 0.f});
                hasHead = returned() && usableHead(p.x, p.y, p.z, head.x, head.y, head.z);
                if (hasHead)
                    anchor = {head.x, head.y, head.z + tagAboveHeadM};
                else if (lease.headMisses++ == 0) {
                    char line[160];
                    std::snprintf(line, sizeof line, "SixM tag: entity=%llu head bone unusable; tag above the root",
                                  (unsigned long long)lease.id.entity);
                    logLine(line);
                }
            }
            Vehicle ride{};
            // A missed seat update must not move the chip inside the car. Only
            // use its roof if this frame's native seat check still confirms it.
            if (body.valid() && (riding(lease.ticket) || lease.tagRide.valid())) {
                const Vehicle candidate = PED::GET_VEHICLE_PED_IS_USING(body, FALSE);
                if (returned() && candidate.valid() &&
                    (uint32_t(PED::IS_PED_IN_VEHICLE(body, candidate, FALSE, FALSE, FALSE)) & 0xff) && returned()) {
                    const auto centre = ENTITY::GET_ENTITY_COORDS(candidate, FALSE);
                    if (returned() && std::isfinite(centre.x) && std::isfinite(centre.y) && std::isfinite(centre.z)) {
                        ride = candidate;
                        if (!(lease.tagRide == ride)) {
                            float top = 0.f;
                            const auto key = vh::invoke<uint64_t>(0x6DEF2C9A2589560Cull, ride);
                            if (returned() && key && nativeExists(0x2FAB58182347222Aull)) {
                                alignas(16) float lo[8]{}, hi[8]{};
                                vh::invoke<void>(0x2FAB58182347222Aull, key, reinterpret_cast<Any>(lo), reinterpret_cast<Any>(hi));
                                if (returned() && hi[2] > lo[2]) top = hi[2];
                            }
                            lease.tagRoof = vehicleTagHeight(top);
                        }
                        // Use the current vehicle origin for every occupant. A
                        // passenger's animated head must not bob the entire stack.
                        distance = std::hypot(centre.x-capture.record.x, centre.y-capture.record.y, centre.z-capture.record.z);
                        const float roof = centre.z + lease.tagRoof;
                        lease.rideAnchor.remember(p.x, p.y, p.z, centre.x, centre.y, roof, tagUs);
                        p = {centre.x, centre.y, roof};
                    }
                }
            }
            if (!ride.valid() && lease.tagRide.valid() && lease.rideAnchor.hold(riding(lease.ticket), tagUs)) {
                ride = lease.tagRide;  // identity only, no native calls with this cached handle
                p = {p.x + lease.rideAnchor.dx, p.y + lease.rideAnchor.dy, p.z + lease.rideAnchor.dz};
            }
            if (!ride.valid()) lease.rideAnchor = {};
            if (!(lease.tagRide == ride)) { lease.tag = {}; projection = {}; }
            lease.tagRide = ride;
            if (!ride.valid()) {
                lease.tag.followBody(p.x, p.y, p.z, anchor.x, anchor.y, anchor.z, tagUs / 1000, hasHead);
                p = {lease.tag.x, lease.tag.y, lease.tag.z};
            }
            float x=NAN,y=NAN;
            const auto ok=GRAPHICS::GET_SCREEN_COORD_FROM_WORLD_COORD(p,reinterpret_cast<Any>(&x),reinterpret_cast<Any>(&y));
            if (returned() && ok) {
                const float opacity = playerTagOpacity(x, y, distance, socialGate.tagRange(placements.tagRange));  // online.social
                if (opacity <= 0) continue;
                char fallback[64];
                std::snprintf(fallback, sizeof(fallback), "Player %llu", lease.id.entity);
                const char* name = fallback;
                uint64_t tagPlayer = 0;
                for (unsigned i = 0; i < placements.interest.count && i < placements.names.size(); ++i) {
                    if (placements.interest.visible[i] != lease.id) continue;
                    const auto player = placements.players[i];
                    tagPlayer = player;
                    if (player) std::snprintf(fallback, sizeof(fallback), "Player %llu", player);
                    const auto& text = placements.names[i];
                    const auto end = std::find(text.begin(), text.end(), '\0');
                    if (end != text.end() && usablePlayerName({text.data(), size_t(end - text.begin())}))
                    {
                        if (placements.showIds && player && !(player >> 62))  // an AI player has no number anybody could use
                            std::snprintf(fallback, sizeof(fallback), "%s [%llu]", text.data(), player);
                        else name = text.data();
                    }
                    break;
                }
                if (tagCount < tags.size()) {
                    if (!tagCount) tagText.frame();
                    projection.update(x, y, tagUs, tagText.pixelW(), tagText.pixelH());
                    lease.tagProjection = projection;
                    auto& t = tags[tagCount++];
                    std::snprintf(t.name.data(), t.name.size(), "%s", name);
                    t.x = projection.x; t.y = projection.y; t.opacity = opacity; t.distance = distance;
                    t.ride = ride;
                    t.entity = lease.id.entity;
                    t.speaking = hud::speaking(tagVoiceFresh ? &tagVoice : nullptr, tagPlayer, lease.id.entity);
                }
                ++lease.labelFrames;
            }
        }
        // Farthest first, so a nearer player's tag is drawn over one behind it (presenter_text.hpp).
        if (tagCount) {
            // Stack by stable player identity, independent of camera distance or draw order.
            for (size_t i = 0; i < tagCount; ++i) {
                if (!tags[i].ride.valid()) continue;
                const float py = tagText.pixelH();
                for (size_t j = 0; j < tagCount; ++j)
                    if (tags[j].ride == tags[i].ride && tags[j].entity < tags[i].entity)
                        tags[i].y -= 1.5f * hud::tagTextSize(tags[j].distance, py) + 3.f * py;
            }
            std::sort(tags.begin(), tags.begin() + tagCount, [](const Tag& a, const Tag& b) { return a.distance > b.distance; });
            for (std::size_t i = 0; i < tagCount; ++i)
                drawPlayerTag(tagText, tags[i].name.data(), tags[i].x, tags[i].y, tags[i].distance, tags[i].opacity, tags[i].speaking);
        }
        return active;
#endif
        return false;
    }
    /// Smooth sync (0.2.43, DESIGN-SMOOTH-SYNC A, ped_follow.hpp): every game frame, moves each remote player's ped toward
    /// where the client has it now (RemotePlacementV8, led to this frame): a travel task with a gait from its speed,
    /// small corrections (remotePedPresent) and a placement when it is far off or faster than a sprint. update() keeps
    /// the lifecycle, models, jumps and visuals at 20 Hz. Peds within pedNearM first and every frame, further ones every
    /// 50 ms; at most pedFrameBudgetUs of work a frame (the rest wait a frame). True while there is one to move.
    static constexpr std::int64_t pedFrameBudgetUs = 1500;
    /// A replica the powers host places (power_gate.hpp): its player flies or super-jumps, on foot, not carried or down.
    bool flies(const Lease& l) const {
        return powerGate.holds(l.id.entity) && !riding(l.ticket) && (!stateGate.holds(l.id.entity) || stateGate.posedOnly(l.id.entity));
    }
    struct Flight { uint64_t ticket{}; NativePose target{}; Vec3f velocity{}; };
    /// Where a flying replica belongs on this frame.
    bool flightOf(uint64_t entity, Flight& out) const {
#if defined(VH_REMOTE_PED_POSE_VERSION) && defined(VH_REMOTE_PED_DRIVE_VERSION)
        const auto nowUs=presentationMicros();
        for (const auto& l : leases) {
            if (l.id.entity!=entity || !l.ticket || !l.submitted || l.held || !flies(l)) continue;
            for (unsigned i=0;i<placements.interest.count;++i) {
                if (placements.interest.visible[i]!=l.id || placements.models[i]==RemotePlacement::awaitingModel) continue;
                out.ticket=l.ticket;
                out.target=leadPed(placements.poses[i],placements.velocities[i],placements.poseUs[i],nowUs);
                out.velocity=playerFrameVelocity(placements.velocities[i],placements.poseUs[i],nowUs);
                return out.target.valid();
            }
        }
#endif
        (void)entity; (void)out;
        return false;
    }
    /// The same place by ViceHook's own command, for one without the ped handle.
    void placeFlight(const Flight& f) {
#ifdef VH_REMOTE_PED_POSE_VERSION
        if (move) move(f.ticket,{f.target.x,f.target.y,f.target.z},f.target.radians);
#endif
        (void)f;
    }
    /// It is on its feet again: the movement driver starts afresh.
    void flightEnded(uint64_t entity) {
        for (auto& l : leases) if (l.id.entity==entity) l.follow.reset();
    }
    bool frame(const CharacterCapture& capture) {
#if defined(VH_REMOTE_PED_POSE_VERSION) && defined(VH_REMOTE_PED_DRIVE_VERSION)
        if (!readPose || !drive || std::none_of(leases.begin(), leases.end(), [](const Lease& l) { return l.ticket && l.moving; }))
            return false;
        const auto pid=GetCurrentProcessId();
        poseChannel.read(pid,placements);  // on contention the previous one serves
        const auto now=GetTickCount64();
        if (!capture.available || !placements.validFor(capture.record.epoch,capture.interval,now) || !permittedNow()) return true;
        const auto nowUs=presentationMicros();
        const NativePose viewer{float(capture.record.x),float(capture.record.y),float(capture.record.z),
                                float(capture.record.heading*std::numbers::pi/180.0)};
        struct Due { float distance; Lease* lease; unsigned index; };
        std::array<Due, 32> due{};
        unsigned count=0;
        for (auto& l : leases) {
            if (!l.ticket || !l.submitted || !l.moving || l.held || l.jumpStarted) continue;
            // update() sets moving at 20 Hz and social/vehicles run after it: an emote or a seat that began since then
            // is not driven over (audit 12-17).
            if (riding(l.ticket) || socialGate.holds(l.id.entity) || flies(l)) continue;
            for (unsigned i=0;i<placements.interest.count;++i) {
                if (placements.interest.visible[i]!=l.id || placements.models[i]==RemotePlacement::awaitingModel) continue;
                if (stateGate.holds(l.id.entity) && (!l.postureOverridden || !stateGate.posedOnly(l.id.entity) ||
                    l.posture.episode != stateGate.episode(l.id.entity))) break;
                const auto& at=placements.poses[i];
                const float distance=std::hypot(at.x-viewer.x,at.y-viewer.y,at.z-viewer.z);
                if (pedDueThisFrame(distance,nowUs-l.followedUs)) due[count++]={distance,&l,i};
                break;
            }
        }
        std::sort(due.begin(),due.begin()+count,[nowUs](const Due& a,const Due& b){
            return pedFollowBefore(a.distance, nowUs-a.lease->followedUs, b.distance, nowUs-b.lease->followedUs);
        });
        const auto budgetEnd=perf::qpc()+perf::qpcFrequency()*pedFrameBudgetUs/1000000;
        for (unsigned k=0;k<count;++k) {
            auto& l=*due[k].lease;
            if (k && perf::qpc()>budgetEnd) { ++l.budgetSkips; continue; }
            Vector3 actual{}; float heading{};
            l.followedUs=nowUs;  // A lost ticket must not monopolise the overdue queue while awaiting retirement.
            if (!readPose(l.ticket,&actual,&heading)) continue;
            const auto i=due[k].index;
            const Vec3f velocity=playerFrameVelocity(placements.velocities[i],placements.poseUs[i],nowUs);
            const NativePose target=leadPed(placements.poses[i],placements.velocities[i],placements.poseUs[i],nowUs);
            if (!target.valid()) continue;
            Ped known{};
            l.follow.worldGoal=worldWalk().on() && replicaHandle(l.ticket,known)==1;
            const auto s=l.follow.step({actual.x,actual.y,actual.z,heading},target,velocity,nowUs,&viewer);
            // 0.2.43 weapon sync: while the player aims, the weapon host's aim-while-moving task walks the replica
            // (weapon_host.inl): no travel task over it. When the aim ends a travel task is dispatched again at once.
            const bool aimHeld=weaponGate.holds(l.id.entity);
            if (aimHeld!=l.aimHeld) { l.aimHeld=aimHeld; if (!aimHeld) l.follow.lastCommand=-1; }
            const bool corrected=!aimHeld && nudgeTravel(l.ticket,capture.last,l.follow,s);
            if (!corrected && s.place!=PedStep::Place::none && move && move(l.ticket,{s.at.x,s.at.y,s.at.z},s.at.radians)==FALSE) ++l.placeRefused;
            if (aimHeld) continue;
            if (!s.command) {
                if (l.follow.probeTravel(nowUs)) {
                    VhDriveState observed{-1,-1,-1,-1};
                    if (drive(l.ticket,0,{},0.f,0.f,&observed)) {
                        l.gaitWalk=observed.walk; l.gaitRun=observed.run;
                        l.gaitSprint=observed.sprint; l.gaitSpeed=observed.speed;
                        const float speed = std::hypot(velocity.x,velocity.y);
                        if (l.follow.worldGoal && speed>PedFollow::walkSpeed && observed.walk>=0 && observed.run>=0 && observed.sprint>=0)
                            sawGait(observed.walk || observed.run || observed.sprint);
                        l.follow.observeGait(nowUs, speed, std::hypot(target.x-actual.x,target.y-actual.y),
                                             observed.walk, observed.run, observed.sprint);
                        if (!l.follow.forceRetarget && l.follow.assistGait(speed,observed.walk,observed.run,observed.sprint)) {
                            Ped body{};
                            if (replicaHandle(l.ticket,body)==1 && body!=capture.last)
                                TASK::SET_PED_DESIRED_MOVE_BLEND_RATIO(body,l.follow.lastBlend);
                        }
                    } else l.follow.noGaitUs = 0;
                }
                continue;
            }
            const auto ms=GetTickCount64();
            if (!l.driveBackoff.ready(ms)) continue;
            VhDriveState state{-1,-1,-1,-1};
            if (s.command==3 && l.follow.worldGoal ? walkToPoint(l.ticket,capture.last,s,drive,state)
                                                   : drive(l.ticket,s.command,{s.goal.x,s.goal.y,s.goal.z},s.goal.radians,std::clamp(s.blend,1.f,2.f),&state)!=FALSE) {
                l.follow.accepted(s,nowUs);
                l.driveBackoff.succeeded();
                l.gaitWalk=state.walk; l.gaitRun=state.run; l.gaitSprint=state.sprint; l.gaitSpeed=state.speed;
            } else {
                const auto wait=l.driveBackoff.failed(ms);
                char fault[160];
                std::snprintf(fault,sizeof(fault),"SixM remote_drive_refused ticket=%llu entity=%llu command=%d retry_ms=%llu",
                              l.ticket,l.id.entity,s.command,(unsigned long long)wait);
                logLine(fault);
            }
        }
        return true;
#else
        (void)capture;
        return false;
#endif
    }
    void update(const CharacterCapture& capture) {
#ifdef VH_REMOTE_PED_COUNTS_VERSION
        using ReadCounts = BOOL (*)(VhRemoteCounts*);
        static auto read = reinterpret_cast<ReadCounts>(
            GetProcAddress(GetModuleHandleW(L"ViceHook.dll"), "remotePedCountsV1"));
        static RecordChannel<LifecycleCounts> publisher;
        static const bool opened = publisher.open(GetCurrentProcessId(), true);
        VhRemoteCounts c{};
        const bool countsKnown=read && read(&c);
        if (opened && countsKnown) {
            LifecycleCounts snapshot{1, GetCurrentProcessId(), GetTickCount64(), c.reservations, c.queued,
                c.running, c.live, c.retiring, c.late, c.failedRetirements, c.quarantined};
            publisher.transfer(snapshot, true);
        }
#endif
        if (!reserve || !cancel) return;
        // A contended mailbox keeps its last snapshot only through its lease.
        if (interestChannel.available(GetCurrentProcessId())) interestChannel.read(GetCurrentProcessId(), last);
        else last = {};
        // The offline controller owns the permit. Closing it or pausing for a save drains leases.
        const bool permitted = permittedNow();
#ifdef VH_REMOTE_PED_COUNTS_VERSION
        if (!permitted && countsKnown && !c.reservations && !c.queued && !c.running && !c.live &&
            !c.retiring && !c.failedRetirements && !c.quarantined) {
            const auto name=L"Local\\SixM.Larp.DrainAcknowledged."+std::to_wstring(GetCurrentProcessId());
            if (HANDLE ack=OpenEventW(EVENT_MODIFY_STATE,FALSE,name.c_str())) {
                SetEvent(ack);
                CloseHandle(ack);
            }
        }
#endif
        const auto graceNow = GetTickCount64();
        const bool interestKnown = permitted && capture.available && last.validFor(capture.record.epoch, capture.interval, graceNow);
        if (interestKnown) interestSeenAt = graceNow;
        const bool keepAll = !interestKnown && permitted && interestSeenAt && graceNow - interestSeenAt <= leaseGraceMs;
        if (keepAll != graceLogged) {
            const auto live = std::count_if(leases.begin(), leases.end(), [](const Lease &l) { return l.ticket != 0; });
            char line[128];
            std::snprintf(line, sizeof line, "SixM remote grace %s leases=%lld", keepAll ? "begins" : "ends", (long long)live);
            if (live || !keepAll) logLine(line);
            graceLogged = keepAll;
        }
        const auto count = interestKnown ? last.count : 0u;
        auto end = last.visible.begin() + count;
#ifdef VH_REMOTE_PED_POSE_VERSION
        #ifdef VH_REMOTE_PED_DRIVE_VERSION
        const bool armed=submit && drive && readPose && backend && backend();
#else
        constexpr bool armed=false;
#endif
        if (poseChannel.available(GetCurrentProcessId())) poseChannel.read(GetCurrentProcessId(),placements);
        else placements={};
        const bool fresh=armed && capture.available &&
            placements.validFor(capture.record.epoch,capture.interval,GetTickCount64());
        auto targetFor=[&](RemoteIdentity id) -> const NativePose* {
            if (fresh) for (unsigned i=0;i<placements.interest.count;++i)
                if (placements.interest.visible[i]==id && placements.models[i]!=RemotePlacement::awaitingModel) return &placements.poses[i];
            return nullptr;
        };
        static RecordChannel<BackendSample> report;
        static const bool reporting=report.open(GetCurrentProcessId(),true);
        BackendSample bs{GetCurrentProcessId(),uint32_t(armed),GetTickCount64()};
        if (reporting) report.transfer(bs,true);
#endif
        for (auto& lease : leases) {
            bool departed=!keepAll && std::find(last.visible.begin(), end, lease.id)==end;
            // A temporarily missing movement target pauses updates; membership owns the lifetime.
#ifdef VH_REMOTE_PED_POSE_VERSION
            // Arrest/respawn can invalidate an unsubmitted reservation during grace.
            // Never discard a live actor on a transient capture gap.
            if (lease.ticket && !lease.submitted && fresh && lease.arrival.obsolete(capture.interval)) departed=true;
            if (const auto* target=lease.ticket ? targetFor(lease.id) : nullptr; target && lease.submitted) {
                const auto chosen=placements.models[target-placements.poses.data()];
                departed |= lease.model!=(chosen ? chosen : placements.model);
            }
            // A submission the backend lost (creation timeout, failure, character gone) never reads back:
            // release it so the reservation pass below creates the player again.
            if (const auto resident=lease.ticket && lease.submitted && !departed && pedState ?
                    uint32_t(pedState(lease.ticket)) : uint32_t(larp::ResidentPedState::owned);
                larp::residentPedLost(resident)) {
                cancel(lease.ticket);
                char line[200];
                std::snprintf(line,sizeof(line),"SixM remote lost ticket=%llu entity=%llu state=%u after_ms=%llu confirmed=%d",
                              lease.ticket,lease.id.entity,resident,GetTickCount64()-lease.submittedAt,int(lease.confirmed));
                logLine(line);
                lease = {};
                continue;
            }
#endif
            if (lease.ticket && (departed || lease.staleSeat)) {
                cancel(lease.ticket);
                char line[160];
                std::snprintf(line,sizeof(line),"SixM remote released ticket=%llu entity=%llu permit=%d interval=%u",
                              lease.ticket, lease.id.entity, int(permitted), capture.interval);
                logLine(line);
                lease = {};
            }
        }
        for (auto it = last.visible.begin(); it != end; ++it) {
            if (std::any_of(leases.begin(), leases.end(), [&](const Lease& l){ return l.ticket && l.id == *it; }))
                continue;
#ifdef VH_REMOTE_PED_POSE_VERSION
            // The live failure submitted on the first update after a focus/clock discontinuity.
            if (!targetFor(*it) || GetTickCount64()-capture.readySince < 1500) continue;
#endif
            auto free = std::find_if(leases.begin(), leases.end(), [](const Lease& l){ return !l.ticket; });
            if (free == leases.end()) break;
            auto ticket = reserve({it->session, it->entity, it->world, it->generation});
            if (ticket) {
                *free = {};
                free->id = *it;
                free->ticket = ticket;
#ifdef VH_REMOTE_PED_POSE_VERSION
                free->arrival.reservedInterval=capture.interval;
#endif
                char line[160];
                std::snprintf(line, sizeof(line), "SixM remote reserved entity=%llu generation=%llu ticket=%llu",
                              it->entity, it->generation, ticket);
                logLine(line);
            }
        }
#ifdef VH_REMOTE_PED_POSE_VERSION
        // A trial can hold the movement targets (one event for all players: read once per tick, not per player).
        int trialHold=-1;
        const auto evidenceNow=GetTickCount64();
        for (auto& lease : leases) {
            const auto* pose=lease.ticket ? targetFor(lease.id) : nullptr;
            if (!pose) {lease.moving=false; lease.present=false; lease.jumpStarted=0; lease.follow.reset(); lease.appearance={}; continue;}
            if(lease.ticket){
                if(trialHold<0) {
                    const auto name=L"Local\\SixM.Larp.TrialTargetDelay."+std::to_wstring(GetCurrentProcessId());
                    HANDLE delay=OpenEventW(SYNCHRONIZE,FALSE,name.c_str());
                    trialHold=delay && WaitForSingleObject(delay,0)==WAIT_OBJECT_0;
                    if(delay) CloseHandle(delay);
                }
                const bool held=trialHold==1;
                if(held!=lease.held){logLine(held ? "SixM test_target_hold begin" : "SixM test_target_hold end");lease.held=held;}
                if(held) continue;
            }
            Vector3 p{pose->x,pose->y,pose->z};
            if (!lease.submitted) {
                const auto chosen=placements.models[pose-placements.poses.data()];
                lease.model=chosen ? chosen : placements.model;
                // The private controller preloads catalogue assets. Check the full SDK cell
                // before creating: this build's generated Hash typedef is only 32 bits.
                if (chosen) {
                    nativeInit(0x622A2E49ED7C4747ull); // HAS_MODEL_LOADED
                    nativePush64(chosen);
                    auto result=nativeCall();
                    if (!returned() || !result || !result[0]) {
                        // A model the controller did not preload (a creator person, for example) is streamed
                        // here: REQUEST_MODEL at most once a second until it is in (0.2.40: such a player was
                        // reserved and never created).
                        const auto now=GetTickCount64();
                        if (!lease.modelRequestedAt || now-lease.modelRequestedAt>=1000) {
                            nativeInit(0x9DB903CF05D701C5ull); // REQUEST_MODEL, keep the complete 64-bit key
                            nativePush64(chosen); nativePush64(0); nativeCall();
                            if (!lease.modelRequestedAt) {
                                char line[160];
                                std::snprintf(line,sizeof(line),"SixM remote model requested ticket=%llu model=%016llX",
                                              (unsigned long long)lease.ticket,(unsigned long long)chosen);
                                logLine(line);
                            }
                            lease.modelRequestedAt=now;
                        }
                        continue;
                    }
                }
                const float distance=float(std::hypot(capture.record.x-p.x,capture.record.y-p.y,capture.record.z-p.z));
                if(lease.arrival.wait(collisionAt(p)==Collision::waiting,distance,GetTickCount64())) continue;
                lease.submitted=submit(lease.ticket,lease.model,p,pose->radians)!=FALSE;
                if (lease.submitted) {
                    lease.submittedAt=GetTickCount64();
                    logLine("SixM remote creation submitted");
                } else if (lease.arrival.rejected(GetTickCount64())) {
                    cancel(lease.ticket);
                    logLine("SixM remote submission refused for 1s, renewing reservation");
                    lease={};
                    continue;
                }
            } else {
                Vector3 actual{}; float heading{};
                const bool observed=readPose(lease.ticket,&actual,&heading)!=FALSE;
#ifdef VH_REMOTE_PED_VISUAL_VERSION
                VhPedVisual state{};
                lease.drawable=observed && visual && visual(lease.ticket,FALSE,&state);
                if (!lease.drawable) lease.appearance={};
                if (lease.drawable) {
                    uint64_t observedModel=0;
                    const auto modelClock=GetTickCount64();
                    if (readModel && modelClock>=lease.nextModelRead) {
                        lease.nextModelRead=modelClock+1000;
                        recordWornKits("remote",capture.interval,lease.id.entity,lease.ticket,lease.lastKits,
                            [&](uint32_t kit,uint32_t& state) {return readKit && readKit(lease.ticket,kit,&state);});
                        const bool modelRead=readModel(lease.ticket,&observedModel)!=FALSE;
                        lease.appearance={};
                        if (modelRead && observedModel==lease.model && lease.lastKits) {
                            const auto& kits=*lease.lastKits;
                            lease.appearance={1,GetCurrentProcessId(),capture.interval,kits.known,capture.record.epoch,
                                modelClock,observedModel,state.outfitKnown ? state.outfit : 0u,kits.states};
                            if (state.outfitKnown) lease.appearance.known |= AppearanceObservation::outfitKnown;
                        }
                        if (modelRead && observedModel!=lease.lastModel) {
                            lease.lastModel=observedModel;
                            char modelLine[192];
                            std::snprintf(modelLine,sizeof(modelLine),"SixM remote_model ticket=%llu entity=%llu requested=%016llX observed=%016llX match=%d",
                                          lease.ticket,lease.id.entity,lease.model,observedModel,int(observedModel==lease.model));
                            logLine(modelLine);
                        }
                    }
                    const bool dressHeld=dressHeldEntities.contains(lease.id.entity);  // hidden until dressed (outfit_host.inl)
                    const bool repair=!dressHeld && lease.repair.due(state.visible==0 || (state.alpha>=0 && state.alpha<255),modelClock);
                    const int priorVisible=state.visible, priorAlpha=state.alpha;
                    if (repair) lease.drawable=visual(lease.ticket,TRUE,&state);
                    lease.confirmed=lease.drawable && state.ready==1 && state.visible==1 && state.alpha==255 &&
                                    state.onScreen==1 && state.occluded==0;
                    if (lease.confirmed) lease.confirmedAt=GetTickCount64();
                    const uint64_t visualState=uint64_t(state.ready&3)|uint64_t(state.visible&3)<<2|uint64_t(state.alpha&0x1FF)<<4|
                        uint64_t(state.onScreen&3)<<13|uint64_t(state.occluded&3)<<15|uint64_t(state.outfitKnown&3)<<17|
                        uint64_t(state.projected&3)<<19|uint64_t(repair)<<21|uint64_t(state.outfit)<<32;
                    if (traceEvidence || repair || visualState!=lease.lastVisualState || evidenceNow>=lease.nextVisualLog) {
                    lease.lastVisualState=visualState;
                    lease.nextVisualLog=evidenceNow+evidenceEveryMs;
                    char evidence[320];
                    std::snprintf(evidence,sizeof(evidence),"SixM remote_visual ticket=%llu entity=%llu ready=%d visible=%d alpha=%d screen=%d occluded=%d outfit_known=%d outfit=%08X projected=%d repair=%d repairs=%u prior_visible=%d prior_alpha=%d label_frames=%llu",
                                  lease.ticket,lease.id.entity,state.ready,state.visible,state.alpha,state.onScreen,state.occluded,
                                  state.outfitKnown,state.outfit,state.projected,int(repair),lease.repair.count,priorVisible,priorAlpha,lease.labelFrames);
                    logLine(evidence);
                    }
                }
#endif
                bool accepted=false;
                lease.present=observed;
                // Follow again after confirmed motion away from a stale animation, only for this episode.
                if (stateGate.holds(lease.id.entity)) {
                    const auto& v=placements.velocities[pose-placements.poses.data()];
                    const bool stale=lease.posture.movedOn(stateGate.posedOnly(lease.id.entity), stateGate.episode(lease.id.entity),
                                                             pose->x, pose->y, std::hypot(v.x,v.y), presentationMicros());
                    if (stale && !lease.postureOverridden) {
                        char line[160];
                        std::snprintf(line,sizeof(line),"SixM remote_state_hold_ignored ticket=%llu entity=%llu (the player moves on: a state was missed)",
                                      lease.ticket,lease.id.entity);
                        logLine(line);
                    }
                    lease.postureOverridden=stale;
                } else {
                    lease.posture={};
                    lease.postureOverridden=false;
                }
                if(observed && !riding(lease.ticket) && !socialGate.holds(lease.id.entity) &&
                   (!stateGate.holds(lease.id.entity) || lease.postureOverridden)) {  // emote: social_host.inl; 0.2.44 state: player_state_host.inl
                    lease.moving=true;  // frame() moves it (not during a jump: jumpStarted)
#ifdef VH_REMOTE_PED_DRIVE_VERSION
                    const auto now=GetTickCount64();
                    const auto& cue=placements.jumps[pose-placements.poses.data()];
                    const bool cancelJump=(lease.jumpStarted || cue.tick>lease.jumpTick) && (powerGate.holds(lease.id.entity) ||
                        ReplicaJump::cancelled(cue.tick,std::hypot(actual.x-p.x,actual.y-p.y,actual.z-p.z)));
                    if (cancelJump) {
                        if (cue.tick>lease.jumpTick) lease.jumpTick=cue.tick;
                        if (lease.jumpStarted) {
                            lease.jumpStarted=0;
                            lease.follow.reset();
                        }
                    }
                    const bool request=!cancelJump && cue.tick>lease.jumpTick && cue.receipt<=now && now-cue.receipt<=400;
                    if (request || lease.jumpStarted) {
                        if (request) {
                            lease.jumpTick=cue.tick;
                            lease.jumpStarted=now;
                            lease.jumpState={};
                        }
                        int jumping=-1;
                        const bool checked=jump && jump(lease.ticket,request,&jumping);
                        if (request || (checked && jumping==1 && !lease.jumpState.seen)) {
                            char entry[180];
                            std::snprintf(entry,sizeof(entry),"SixM remote_jump entity=%llu ticket=%llu tick=%llu request=%d returned=%d observed=%d",
                                lease.id.entity,lease.ticket,lease.jumpTick,int(request),int(checked),jumping);
                            logLine(entry);
                        }
                        const auto age=now-lease.jumpStarted;
                        bool airborne=false;
                        if (checked && jumping==0) {
                            Ped body{};
                            if (replicaHandle(lease.ticket,body)==1 && body!=capture.last) {
                                const auto air=ENTITY::IS_ENTITY_IN_AIR(body);
                                airborne=returned() && air==TRUE;
                            }
                        }
                        if (lease.jumpState.holds(age,checked,jumping==1,airborne)) continue;
                        const char* outcome=!checked ? "read_failed" : !lease.jumpState.seen ? "takeoff_unobserved" :
                                            (jumping || airborne) ? "landing_unobserved" : "landed";
                        char end[160];
                        std::snprintf(end,sizeof(end),"SixM remote_jump_end entity=%llu ticket=%llu tick=%llu outcome=%s elapsed_ms=%llu",
                                      lease.id.entity,lease.ticket,lease.jumpTick,outcome,age);
                        logLine(end);
                        lease.jumpStarted=0;
                        lease.follow.reset();
                    }
                    accepted=true;
                    const auto interval=lease.lastUpdateMs ? now-lease.lastUpdateMs : 0;
                    lease.lastUpdateMs=now;
                    // The old per-tick gait evidence (tools/larp-check C008), from the last task frame() gave.
                    const auto& f=lease.follow;
                    const int requested=f.lastCommand==3 ? (f.lastBlend>=1.75f ? 2 : 1) : 0;
                    if (traceEvidence || now>=lease.nextGaitLog) {
                    lease.nextGaitLog=now+evidenceEveryMs;
                    char evidence[440];
                    std::snprintf(evidence,sizeof(evidence),"SixM remote_gait ticket=%llu entity=%llu requested=%d applied=%d walking=%d running=%d sprinting=%d speed=%.3f blend=%.3f command=%d dt_ms=%llu max_frame_ms=%llu error_m=%.4f error_deg=%.3f corrections=%u host_ms=%llu game_ms=%d game_frame=%d target_age_ms=%llu parked=%d",
                        lease.ticket,lease.id.entity,requested,int(f.dispatchedUs!=0),lease.gaitWalk,lease.gaitRun,lease.gaitSprint,lease.gaitSpeed,
                        f.lastBlend,f.lastCommand,interval,lease.maxFrameMs,std::hypot(actual.x-p.x,actual.y-p.y,actual.z-p.z),
                        std::abs(std::remainder(heading-pose->radians,2.f*std::numbers::pi_v<float>))*180.f/std::numbers::pi_v<float>,f.stats.snaps,now,capture.previousGameMs,capture.previousFrame,now-placements.interest.timestamp,0);
                    logLine(evidence);
                    lease.maxFrameMs=0;
                    }
                    // Smooth sync (DESIGN-SMOOTH-SYNC F): how well this remote was followed over the last 10 s.
                    if (traceEvidence || now>=lease.nextFollowLog) {
                        lease.nextFollowLog=now+10000;
                        const auto s=lease.follow.take();
                        char summary[420];
                        std::snprintf(summary,sizeof(summary),"SixM ped_follow ticket=%llu entity=%llu frames=%u error_mean_m=%.3f error_max_m=%.3f nudges=%u nudge_max_m=%.3f snaps=%u placed_frames=%u tasks=%u task=%d blend=%.2f walking=%d running=%d sprinting=%d speed=%.2f place_refused=%u budget_skips=%u lateral_starts=%u gait_retries=%u",
                            lease.ticket,lease.id.entity,s.frames,s.frames ? s.errorM/s.frames : 0.0,s.errorMaxM,s.nudges,s.stepMaxM,s.snaps,s.placed,
                            s.dispatches,f.lastCommand,f.lastBlend,lease.gaitWalk,lease.gaitRun,lease.gaitSprint,lease.gaitSpeed,lease.placeRefused,lease.budgetSkips,
                            s.lateralStarts,s.gaitRetries);
                        logLine(summary);
                        lease.placeRefused=lease.budgetSkips=0;
                    }
#endif
                } else {
                    lease.moving=false;
                    lease.follow.reset();
                    lease.jumpStarted=0;
                    // A stopped follower never reaches ped_follow. Distinguish a
                    // legitimate hold from a missing or lagging body in the log.
                    const auto now = GetTickCount64();
                    if (now >= lease.nextBlockedLog && now >= lease.submittedAt && now - lease.submittedAt >= 2000) {
                        const float gap = observed ? std::hypot(actual.x-p.x, actual.y-p.y, actual.z-p.z) : -1.f;
                        if (!observed || gap >= 2.f) {
                            lease.nextBlockedLog = now + 5000;
                            char line[220];
                            std::snprintf(line, sizeof line, "SixM remote_follow_blocked entity=%llu ticket=%llu observed=%d gap_m=%.2f rider=%d social=%d state=%d fixed=%d",
                                lease.id.entity, lease.ticket, int(observed), gap, int(riding(lease.ticket)), int(socialGate.holds(lease.id.entity)),
                                int(stateGate.holds(lease.id.entity)), int(stateGate.holds(lease.id.entity) && !stateGate.posedOnly(lease.id.entity)));
                            logLine(line);
                        }
                    }
                }
                if (!traceEvidence && evidenceNow<lease.nextPoseLog) continue;
                lease.nextPoseLog=evidenceNow+evidenceEveryMs;
                char line[340];
                std::snprintf(line,sizeof(line),"SixM remote_pose ticket=%llu entity=%llu observed=%d actual=%.5f,%.5f,%.5f,%.5f next=%.5f,%.5f,%.5f,%.5f accepted=%d",
                    lease.ticket,lease.id.entity,int(observed),actual.x,actual.y,actual.z,heading,
                    p.x,p.y,p.z,pose->radians,int(accepted));
                logLine(line);
            }
        }
#ifdef VH_REMOTE_PED_VISUAL_VERSION
        static RecordChannel<OwnedAppearanceList> appearances;
        static const bool recording=appearances.open(GetCurrentProcessId(),true);
        if (recording) {
            OwnedAppearanceList list{};
            if (armed && fresh && permitted && readModel && visual) {
                list={1,GetCurrentProcessId(),capture.interval,0,capture.record.epoch,GetTickCount64()};
                for (const auto& lease : leases) {
                    if (lease.ticket && lease.appearance.current(list.pid,list.epoch,list.interval,0,list.stamp))
                        list.entries[list.count++]={lease.id,lease.ticket,lease.appearance};
                }
            }
            appearances.transfer(list,true);
        }
#endif
#endif
    }
};

#else
struct RemoteReservations { void update(const CharacterCapture&) {} bool frame(const CharacterCapture&){return false;} bool drawLabels(const CharacterCapture&){return false;} bool applyWorld(const CharacterCapture&){return false;} bool leaveWeather(){return true;}
    float pedDensity() const {return 1.f;} float trafficDensity() const {return 1.f;}
    uint64_t socialTicket(Id) const {return 0;} bool socialPose(uint64_t, Vector3&) const {return false;} bool socialTarget(Id, float&, float&) const {return false;}
    bool replicaOf(Id, uint64_t &t, Vector3 &, uint64_t &m, float * = nullptr) const {t = 0; m = 0; return false;} int replicaHandle(uint64_t, Ped &) const {return -1;}
    template <class F> void forEachRemote(F) const {} template<class F> void forEachReplica(F&&) const {} template<class F> void forEachReplicaIdentity(F&&) const {}
    bool aimGoal(Id, NativePose &, Vec3f &) const {return false;} Ped (*tagBody)(const RemoteReservations &, uint64_t) = nullptr; };
#endif

#include "script_camera_host.inl"  // the camera of the heroes and of the hoverbike
#include "vehicle_host.inl"

// SixM Online native-first presentation. The client publishes the whole desired presentation
// (shared/presentation.hpp); this draws it each frame and converges the game's own GPS waypoint
// and health on it. Every native operation is checked; one that fails is not used again this
// session (logged), and its element falls back to nothing rather than to guessing.
#include "map_filter_host.inl"  // the big map's Online switch (0.2.47)
#include "map_tab_host.inl"  // the Online tab of the game's own map list (0.2.47)
#include "home_door_host.inl"  // apartment doors: prompt, safe interior load, server moves
#include "downed_host.inl"

class NativePresenter {
    PresentationRecord r{};
    HeldChannel<PresentationRecord> channel;  // the client's, held between ticks (observation_channel.hpp)
    bool live{};
    uint32_t waypointRevision{};
    bool waypointSet{}, waypointFailed{};
    Vector3 ownedWaypoint{};
    NativeHealthDelivery health;
    DownedHost downed;
    HudText &hud = overlayText();
    // The multiplayer panel, session card and key hint (native_hud.hpp): shown from the record's Hud block whenever
    // the client asks for it (gameHud), also before admission and after a failed join, when nothing else is live.
    NativeHud panel;
    PresentationRecord::Hud hudRecord{};
    std::int64_t hudCash{-1};  // the server's cash for the panel (-1 unknown)
    bool hudFloat{};           // the loot float is on: the game's wallet is not the player's money
    bool statusHidden{};       // the server draws its own HUD: no SixM panel ([client.hud] hide = "status")
    bool hudOn{}, minimapShown{};
    // Objective, checkpoints, race panel, countdown, result card and feed (presenter_text.hpp).
    PresenterText text{hud};
    // Race start circles, grid slots and checkpoints in the game's own light (presenter_text.hpp Glow, 0.2.43):
    // DRAW_LIGHT_WITH_RANGE for every glow the presenter left, on every frame it draws. IN-GAME CHECK (corroborated in
    // the native lists and used by the SixM Menu's sandbox, never yet by SixM): the pool of light on the road, its size
    // and brightness by day and night. A call that does not return switches the lights off for the session.
    bool glowsFailed{}, glowsLogged{}, ringTried{};
    void drawGlows() {
        if (glowsFailed) return;
        for (std::size_t i = 0; i < text.glowCount; ++i) {
            const auto &g = text.glows[i];
            GRAPHICS::DRAW_LIGHT_WITH_RANGE({g.x, g.y, g.z}, int((g.rgb >> 16) & 0xFF), int((g.rgb >> 8) & 0xFF), int(g.rgb & 0xFF),
                                            g.range, g.intensity);
            if (!returned()) {
                glowsFailed = true;
                logLine("SixM race marker: DRAW_LIGHT_WITH_RANGE did not return; race circles and checkpoints keep the soft ring only");
                return;
            }
            if (!glowsLogged) {
                glowsLogged = true;
                char line[160];
                std::snprintf(line, sizeof line, "SixM race marker: game light drawn at %.1f, %.1f, %.1f (range %.1f m, intensity %.0f)",
                              double(g.x), double(g.y), double(g.z), double(g.range), double(g.intensity));
                logLine(line);
            }
        }
    }
    // The soft ring image (hud_icons.hpp softRing), made once per game run in %LOCALAPPDATA%\SixM\hud as the
    // microphones are (native_hud.hpp): without it the light alone marks the circles.
    void loadRing() {
        if (ringTried) return;
        ringTried = true;
        const char *local = std::getenv("LOCALAPPDATA");
        if (!local || !*local) return;
        std::error_code ec;
        const auto dir = std::filesystem::path(local) / SIXM_SERVICE_FOLDER / "hud";
        std::filesystem::create_directories(dir, ec);
        const auto path = dir / "race-ring-v1.png";
        if (!std::filesystem::exists(path, ec)) {
            const auto bytes = hud::encodePng(hud::softRing(PresenterText::kYellow));
            std::ofstream out(path, std::ios::binary);
            out.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
            if (!out) { logLine("SixM race marker: the ring image could not be written; the light alone marks race circles"); return; }
        }
        const auto utf8 = path.u8string();
        text.ringTexture = createTexture(reinterpret_cast<const char *>(utf8.c_str()));
        if (text.ringTexture < 0) logLine("SixM race marker: the ring image did not load; the light alone marks race circles");
    }
    // The lobby chat's newest lines while its box is closed (chat_feed.hpp): read ten times a second.
    ChatFeed chatFeed{};
    bool chatFeedOn{};
    uint64_t chatFeedReadAt{};
    void readChatFeed(uint64_t now) {
        if (now < chatFeedReadAt) return;
        chatFeedReadAt = now + 100;
        RecordChannel<ChatFeed> channel;
        ChatFeed next{};
        const bool read = channel.open(GetCurrentProcessId(), false) && channel.transfer(next, false);
        const std::uint32_t version = next.version;
        chatFeedOn = read && chatFeedUsable(next, GetCurrentProcessId(), now);
        if (chatFeedOn) chatFeed = next;
        // One line when the feed comes, goes or the server moves it; a record of another version says so once.
        const std::uint32_t state = chatFeedOn ? 1 + (chatFeed.place << 1) + (chatFeed.showMs << 8)
                                    : read && version != ChatFeed::currentVersion && next.pid == GetCurrentProcessId() ? 0xFFFFFFFFu : 0;
        if (state == chatFeedSaid) return;
        const bool was = chatFeedSaid != 0 && chatFeedSaid != 0xFFFFFFFFu;
        chatFeedSaid = state;
        char line[200];
        if (chatFeedOn)
            std::snprintf(line, sizeof line, "SixM chat feed: the client's feed is here (place %u, a line stays %u ms)", unsigned(chatFeed.place),
                          unsigned(chatFeed.showMs ? chatFeed.showMs : ChatFeed::defaultShowMs));
        else if (state)
            std::snprintf(line, sizeof line, "SixM chat feed: the client's feed is version %u, this game module reads %u: no chat lines are drawn",
                          unsigned(version), unsigned(ChatFeed::currentVersion));
        else if (was) std::snprintf(line, sizeof line, "SixM chat feed: the client's feed is gone");
        else return;
        logLine(line);
    }
    std::uint32_t chatFeedSaid{};
    // The words a server replaced in what SixM draws (shared/hud_words.hpp), read twice a second.
    HeldChannel<words::HudWords> wordsChannel;
    uint64_t wordsReadAt{};
    void readWords(uint64_t now) {
        if (now < wordsReadAt) return;
        wordsReadAt = now + 500;
        const std::string line = words::followedLine(words::follow(wordsChannel, GetCurrentProcessId()), wordsSaid);
        if (!line.empty()) logLine(line.c_str());
    }
    int wordsSaid{-1};
    static constexpr uint32_t kWhite = PresenterText::kWhite;
    void outlined(const char *t, float x, float y, float size, uint32_t rgb, float alpha, int align) {
        text.outlined(t, x, y, size, rgb, alpha, align);
    }
    // The game's own map blips, one per SixM blip id (home, race starts...). Style hashes come from the
    // record; positions are already in the game's frame.
    struct Placed { uint32_t id, style; float x, y, z, radius; int handle; PlayerBlipTween motion{}; };
    std::vector<Placed> placed;
    uint32_t blipsRevision{};
    bool blipsFailed{}, blipsLeft{}, blipsFull{};  // blipsLeft: more to make on the next tick
    std::vector<uint32_t> refusedStyles;
    void removeBlip(Placed &p) {
        if (!blips::remove(p.handle)) { blipsFailed = true; logLine("SixM presentation: native blip removal unavailable; no more blips"); }
    }
    void clearBlips() {
        for (auto &p : placed) removeBlip(p);
        placed.clear();
        blipsRevision = 0;
        blipsLeft = blipsFull = false;
    }
    void syncBlips() {
        if (blipsFailed || (r.blipsRevision == blipsRevision && !blipsLeft)) return;
        blipsRevision = r.blipsRevision;
        blipsLeft = false;
        const auto now = presentationMicros();
        // Remove what is gone or changed style, move what moved (players follow their players: SET_BLIP_COORDS, no
        // new blip each second), then add what is new.
        for (auto it = placed.begin(); it != placed.end();) {
            const auto match = std::find_if(r.blips.begin(), r.blips.end(), [&](const PresentationRecord::Blip &b) {
                return b.id == it->id && b.style == it->style && b.radius == it->radius;
            });
            const bool moved = match != r.blips.end() && (match->x != it->x || match->y != it->y || match->z != it->z);
            if (moved && match->style == map_legend::style("player")) {
                it->motion.retarget({it->x,it->y,it->z}, {match->x,match->y,match->z}, now);
                it->x = match->x; it->y = match->y; it->z = match->z;
                ++it;
            } else if (moved && blips::move(it->handle, match->x, match->y, match->z)) {
                it->x = match->x; it->y = match->y; it->z = match->z;
                ++it;
            } else if (match == r.blips.end() || moved) { removeBlip(*it); it = placed.erase(it); if (blipsFailed) return; }
            else ++it;
        }
        int made = 0;
        for (const auto &b : r.blips) {
            if (!b.id || std::any_of(placed.begin(), placed.end(), [&](const Placed &p) { return p.id == b.id; })) continue;
            // 0.2.47: up to 180 places at a login. Some each tick, or one frame makes a thousand native calls.
            if (++made > 24) { blipsLeft = true; break; }
            const auto add = [&](uint32_t style) {
                return b.radius > 0 ? MAP::BLIP_ADD_FOR_RADIUS(Hash(style), Vector3{b.x, b.y, b.z}, b.radius, FALSE)
                                    : vh::invoke<int>(0x09692FFDAAB262ACull, Hash(style), Vector3{b.x, b.y, b.z});  // BLIP_ADD_FOR_COORDS
            };
            int handle = add(b.style);
            if (returned() && !handle && b.style != blipFallbackStyle) {  // a style the game refuses: the fallback style
                if (std::find(refusedStyles.begin(), refusedStyles.end(), b.style) == refusedStyles.end()) {
                    refusedStyles.push_back(b.style);
                    char line[120];
                    std::snprintf(line, sizeof line, "SixM presentation: blip style %08X refused; using the fallback style", b.style);
                    logLine(line);
                }
                handle = add(blipFallbackStyle);
            }
            if (returned() && !handle && b.radius > 0) {  // an area the game does not take: the other places still come
                if (!std::exchange(areaRefused, true)) logLine("SixM presentation: the game takes no map area; the places without one go on");
                continue;
            }
            if (returned() && !handle && !placed.empty()) {  // the game has no room for more: what is there stays
                if (!blipsFull) logLine("SixM presentation: the game takes no more map blips; the rest are left out");
                blipsFull = true;
                break;
            }
            if (!returned() || !handle) { blipsFailed = true; logLine("SixM presentation: native blips unavailable"); return; }
            placed.push_back({b.id, b.style, b.x, b.y, b.z, b.radius, handle});
            // Race checkpoints keep the game's own objective look and names (GTA Online: the next two checkpoints
            // in the objective colour); SixM places get their kind's icon, the SixM colour and their kind's name label
            // ("Races", "Pool", "Mini Golf", "Apartment"), which the map's Online section files them by (map_legend.hpp).
            if (b.radius <= 0) blips::present(handle, b.style);  // an area has no icon or name
        }
        if (placed.size() != loggedBlips) {  // players move every second: log the count only when it changes
            loggedBlips = placed.size();
            char line[96];
            std::snprintf(line, sizeof(line), "SixM presentation: %zu map blips", placed.size());
            logLine(line);
        }
    }
    bool areaRefused{};
    std::size_t loggedBlips = std::size_t(-1);
    MapFilterHost mapFilter;
    MapTabHost mapTab;
    // Apartment doors (home_door_host.inl): the prompt, the safe interior load, the server's moves.
    HomeDoorHost door;
    // Pool hall doors (online.pool_door): the same prompt and transition from the street to the point beside a pool table.
    HomeDoorHost poolDoor{HomeDoorHost::Kind::pool};
    // The game's own race HUD (coordinator probe 2026-12-15, GTA VI through VODKA 0.7.3, story mode: every call
    // returned): the mission HUD title box with the game label "Races" under the compass, the game's timer bottom
    // right, and the next checkpoint as the compass objective pin. The timer does not run by itself: the elapsed
    // race time is set every 50 ms (frozen at the racer's finish). Any call that does not return turns the native
    // HUD off for the session and the overlay draws title and TIME again (PresenterText::nativeRaceHud).
    // Cleanup hides the title and timer. 0x450048896ACC781D (reported as _UI_DESTROY_MISSION_HUD) is not called:
    // the SDK names it OPEN_REPORTUGC_MENU and it is untested.
    struct NativeRaceHud {
        bool acquired{}, failed{}, timerShown{};
        uint64_t nextTimer{};
        float routeX{NAN}, routeY{NAN}, routeZ{NAN};
    } raceHud;
    void raceHudOff(const char *why) {
        raceHud.failed = true;
        text.nativeRaceHud = false;
        char line[128];
        std::snprintf(line, sizeof(line), "SixM race HUD: native %s did not return; the overlay draws the race title and clock", why);
        logLine(line);
    }
    void endRaceHud() {
        if (raceHud.acquired && !raceHud.failed) {
            vh::invoke<void>(0x0FEB1DD85C7F7C88ull, FALSE);  // _SET_MISSION_HUD_SHOW_TIMER
            vh::invoke<void>(0xE7D98FE45D1F8AA9ull, FALSE);  // _SET_MISSION_HUD_ITEM_VISIBLE
            if (!returned()) logLine("SixM race HUD: hiding the mission HUD did not return");
        }
        // The checkpoint pin on the compass and minimap stays until its GPS slot is stopped (probe 7, 2026-12-15:
        // _STOP_ROUTE_IN_GPS_SLOT(0) removes it, CLEAR_GPS_PLAYER_WAYPOINT does not, and a new route can be added after).
        if (!std::isnan(raceHud.routeX)) {
            vh::invoke<void>(0xFD65655FBAC675BEull, 0);  // _STOP_ROUTE_IN_GPS_SLOT(0)
            if (!returned()) logLine("SixM race HUD: _STOP_ROUTE_IN_GPS_SLOT did not return (the compass pin may stay)");
        }
        const bool failed = raceHud.failed;
        raceHud = {};
        raceHud.failed = failed;  // stays off for this session
        text.nativeRaceHud = false;
    }
    void stepRaceHud() {
        const bool wanted = r.raceActive && (r.flags & PresentationRecord::gameText);
        if (!wanted) { if (raceHud.acquired || raceHud.timerShown || !std::isnan(raceHud.routeX)) endRaceHud(); return; }
        if (raceHud.failed) return;
        if (!raceHud.acquired) {
            const BOOL ok = vh::invoke<BOOL>(0x97EEEEFD6783B02Aull);  // _ACQUIRE_MISSION_HUD
            if (!returned() || !ok) { raceHudOff("_ACQUIRE_MISSION_HUD"); return; }
            vh::invoke<void>(0xF485F847455766CCull, int(0xB12B5F7Au));  // _SET_MISSION_HUD_ITEM_TITLE_LABEL_HASH("Races")
            if (!returned()) { raceHudOff("_SET_MISSION_HUD_ITEM_TITLE_LABEL_HASH"); return; }
            vh::invoke<void>(0xE7D98FE45D1F8AA9ull, TRUE);  // _SET_MISSION_HUD_ITEM_VISIBLE
            if (!returned()) { raceHudOff("_SET_MISSION_HUD_ITEM_VISIBLE"); return; }
            raceHud.acquired = true;
            text.nativeRaceHud = true;
            logLine("SixM race HUD: native title shown");
        }
        const auto now = GetTickCount64();
        const bool clock = r.raceTimeMs >= 0 || (r.raceStart && now >= r.raceStart);
        if (clock && now >= raceHud.nextTimer) {
            raceHud.nextTimer = now + 50;
            const auto ms = r.raceTimeMs >= 0 ? uint64_t(r.raceTimeMs) : now - r.raceStart;
            vh::invoke<void>(0xA99153DE76E59E09ull, int(std::min<uint64_t>(ms, 0x7FFFFFFF)));  // _SET_MISSION_HUD_TIMER_DURATION
            if (!returned()) { raceHudOff("_SET_MISSION_HUD_TIMER_DURATION"); return; }
            if (!raceHud.timerShown) {
                vh::invoke<void>(0x0FEB1DD85C7F7C88ull, TRUE);  // _SET_MISSION_HUD_SHOW_TIMER
                if (!returned()) { raceHudOff("_SET_MISSION_HUD_SHOW_TIMER"); return; }
                raceHud.timerShown = true;
            }
        }
        // The next checkpoint as the compass objective pin (and its minimap pin), when it changes.
        if (r.next.set && (r.next.x != raceHud.routeX || r.next.y != raceHud.routeY || r.next.z != raceHud.routeZ)) {
            raceHud.routeX = r.next.x; raceHud.routeY = r.next.y; raceHud.routeZ = r.next.z;
            vh::invoke<void>(0x6D028598F91FEBECull, 0, Vector3{r.next.x, r.next.y, r.next.z});  // _PLAYER_ADD_ROUTE_TO_COORD(0, pos)
            if (!returned()) logLine("SixM race HUD: _PLAYER_ADD_ROUTE_TO_COORD did not return (the GPS waypoint still leads)");
        }
    }
    // Race respawn (online.race.respawn): the racer, and the vehicle they drive, at their last checkpoint facing the
    // next one, once collision there is loaded. One placement per serial and only while the request is fresh, so a
    // restarted presenter never replays an old one. The server ignores the path there (online.races).
    uint32_t respawnDone{};
    // The start grid hold (0.2.43): the entity placed on a grid slot (the car, or the racer on foot) is frozen from its
    // placement until GO, so nobody starts early. Released at GO (raceStart), when the race screen closes, when the
    // session ends, on a new placement, or after kGridHoldMaxMs whatever happens (never left frozen).
    static constexpr ULONGLONG kGridHoldMaxMs = 15000;
    Entity gridFrozen{};
    ULONGLONG gridFrozenAt{};
    void releaseGrid(const char *why) {
        if (!gridFrozen.valid()) return;
        const BOOL exists = ENTITY::DOES_ENTITY_EXIST(gridFrozen);
        if (returned() && exists) ENTITY::FREEZE_ENTITY_POSITION(gridFrozen, FALSE);
        gridFrozen = Entity{};
        char line[96];
        std::snprintf(line, sizeof line, "SixM race grid: released (%s)", why);
        logLine(line);
    }
    void stepGridHold() {
        if (!gridFrozen.valid()) return;
        const auto now = GetTickCount64();
        if (!r.raceActive) releaseGrid("the race screen closed");
        else if (r.raceStart) releaseGrid("GO");
        else if (now - gridFrozenAt > kGridHoldMaxMs) releaseGrid("hold timed out");
    }
    void stepRespawn(const CharacterCapture &capture) {
        if (r.respawnSerial == respawnDone) return;
        const auto now = GetTickCount64();
        if (!r.respawnAt.set || !r.respawnStamp || now < r.respawnStamp || now - r.respawnStamp > 10000) {
            if (r.respawnAt.set && r.respawnStamp) logLine("SixM race respawn: not placed within 10 s");
            respawnDone = r.respawnSerial;
            return;
        }
        if (!capture.available || !capture.last.valid()) return;
        const auto ped = PLAYER::PLAYER_PED_ID();
        if (!returned() || ped != capture.last) return;
        const bool dead = ENTITY::IS_ENTITY_DEAD(ped);
        if (!returned() || dead) return;  // the game's own death and revival come first
        const auto cutscene = vh::invoke<BOOL>(0x5729033625EDA6F2ull);  // IS_CUTSCENE_PLAYING
        if (!returned() || cutscene) return;
        const Vector3 at{r.respawnAt.x, r.respawnAt.y, r.respawnAt.z};
        const auto collision = collisionAt(at);
        if (collision == Collision::waiting) return;
        respawnDone = r.respawnSerial;
        if (collision == Collision::unavailable) { logLine("SixM race respawn declined: collision query unavailable"); return; }
        Entity moved = ped;
        const BOOL inVehicle = PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE);
        if (!returned()) return;
        if (inVehicle) {
            const auto vehicle = PED::GET_VEHICLE_PED_IS_USING(ped, FALSE);
            if (returned() && vehicle.valid()) moved = vehicle;
        }
        playerShield.protect(now);
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(moved, at, FALSE, FALSE, FALSE, -1.f);
        if (!returned()) { logLine("SixM race respawn declined: coordinate setter failed"); return; }
        ENTITY::SET_ENTITY_HEADING(moved, r.respawnHeading);
        if (moved != ped) ENTITY::SET_ENTITY_VELOCITY(moved, Vector3{0.f, 0.f, 0.f});
        releaseGrid("placed again");  // a new placement (a grid resend, a checkpoint respawn) starts from no hold
        if (r.respawnKind == 1 && r.raceActive && !r.raceStart) {  // online.race.grid: the start grid slot, held until GO
            ENTITY::FREEZE_ENTITY_POSITION(moved, TRUE);
            if (returned()) { gridFrozen = moved; gridFrozenAt = now; }
        }
        if (r.respawnKind == 1)  // online.race.grid: the start grid slot at the countdown
            logLine(moved != ped ? "SixM race grid: vehicle placed on its start grid slot (held until GO)" : "SixM race grid: placed on the start grid slot (held until GO)");
        else
            logLine(moved != ped ? "SixM race respawn: vehicle placed at the last checkpoint" : "SixM race respawn: placed at the last checkpoint");
    }
    // Ambient observation and mirror creation await typed enumeration and cancellable,
    // ticket-owned vehicle/driver lifetimes. A map blip never authorises modifying the
    // population, police dispatch or a last-driven story vehicle.
    /// The door prompt, the fade and the door marker, drawn on the overlay (home_door_host.inl). Returns whether it drew.
    bool drawDoor(const CharacterCapture &capture) {
        bool padBlocked = chatBox.isOpen() || promptBoard.hidden;  // E typed into the chat box is no door press
#ifdef SIXM_HOST_UI_LINK
        padBlocked = padBlocked || (uiLink.host_block_flags() & (mui::kHostBlockPadNavigation | phonePanelPadAll)) != 0;
#endif
        auto project = [](float wx, float wy, float wz, float &x, float &y) {
            const bool on = GRAPHICS::GET_SCREEN_COORD_FROM_WORLD_COORD({wx, wy, wz}, reinterpret_cast<Any>(&x), reinterpret_cast<Any>(&y));
            return returned() && on;
        };
        auto write = [&](const char *t, float x, float y, float size, uint32_t rgb, float alpha, int align) { outlined(t, x, y, size, rgb, alpha, align); };
        const bool home = door.draw(capture, padBlocked, write, project);
        const bool pool = poolDoor.draw(capture, padBlocked || poolHoldsContextKey, write, project);
        return home || pool;
    }
    bool stillOwnWaypoint() const {
        if (!waypointSet) return false;
        const auto active=HUD::IS_WAYPOINT_ACTIVE();
        if (!returned() || !active) return false;
        const auto current=MAP::_GET_WAYPOINT_COORDS();
        return returned() && std::hypot(current.x-ownedWaypoint.x,current.y-ownedWaypoint.y) <= 0.5f;
    }
    void clearWaypoint() {
        if (!waypointSet) return;
        if (stillOwnWaypoint()) {
            HUD::SET_WAYPOINT_OFF();
            if (!returned()) logLine("SixM presentation: clearing the waypoint failed");
        }
        waypointSet = false;
    }
    // SixM Online: the game's minimap during gameplay, on foot too (minimap_keeper.hpp). The gate is read at most
    // every 100 ms; the override is a sticky flag, so a frame between reads changes nothing.
    minimap::Keeper minimapKeeper;
    int minimapPreviousSaid{-2};
    /// The override byte as the game holds it now (minimap_keeper.hpp managerRva / overrideOffset): 0 or 1, -1 unknown.
    static int readMinimapOverride() {
        const uint64_t base = native_cash::buildBase(getGameBase());
        if (!base) return -1;
        uint64_t manager = 0;
        if (!native_cash::peek(base + minimap::managerRva, &manager, sizeof manager) || manager < 0x10000 ||
            manager >= 0x00007FFFFFFF0000ull)
            return -1;
        uint8_t value = 0xFF;
        if (!native_cash::peek(manager + minimap::overrideOffset, &value, 1)) return -1;
        return value <= 1 ? int(value) : -1;
    }
    uint64_t minimapSession{}, minimapNextRead{}, minimapNextNote{}, fowNext{};
    bool fowHidden{};  // SixM Online shows the whole map: the game's fog of war is hidden (SET_MINIMAP_HIDE_FOW)
    bool minimapWant{}, minimapAnnounced{};
    // The pause map (0.2.41 hotfix): SET_MINIMAP_HIDE_FOW only clears the minimap; the pause map keeps the save's fog.
    // Kerosene's Reveal Map (Kerosene-SixM-body src/world.cpp, checked in game on 1.0.2.1): SET_MINIMAP_FOW_REVEAL_COORDINATE
    // (point, fog map) every 25 m over the whole map on the game's single fog map 0x36548962, then
    // _SET_MINIMAP_FOW_SHOULD_UPDATE(TRUE, map). Here it runs by itself when a SixM Online session is in the world (the
    // same `online` gate as the HIDE_FOW flag), a ~3.5 ms slice of calls a frame so nothing stutters.
    // The game can fog the map again (RESET_MINIMAP_FOW from the gamemodes and introboatchase scripts, or a save load
    // restores the save's fog), so every 10 s while online a few sample points are read with
    // _IS_LOCATION_REVEALED_IN_FOW_AREA and the reveal runs again when one is fogged (research-fog-run.md, 0.2.41b).
    // The revealed fog is kept in the save the game has loaded: SixM's own host copy (hosts\<id>\Larp), never the
    // player's own game save, but story mode played through SixM's copy shows the whole map too (the game's only undo,
    // RESET_MINIMAP_FOW, fogs everything again, explored parts included).
    static constexpr uint64_t kFowRevealCoordinate = 0xA99134918CCB7BFDull;  // SET_MINIMAP_FOW_REVEAL_COORDINATE(Vector3, Hash)
    static constexpr uint64_t kFowShouldUpdate = 0x0815AC2C9CD55EF4ull;      // _SET_MINIMAP_FOW_SHOULD_UPDATE(BOOL, Hash)
    static constexpr uint64_t kFowIsRevealed = 0x7F9AA9034D23A7FBull;        // _IS_LOCATION_REVEALED_IN_FOW_AREA(Vector3, Hash) -> BOOL
    static constexpr Hash kFogMap = 0x36548962u;
    static constexpr float kFowStep = 25.f;
    // The pause map image's bounds (vi-data map_regions.json): land reaches y 9655 and offshore places x 4705, so the
    // earlier extent (x -10500..3800, y -8700..9600) left the north strip fogged. About 490,000 points at 25 m.
    static constexpr float kFowX0 = -11264.f, kFowX1 = 4096.f, kFowY0 = -9216.f, kFowY1 = 10752.f;
    static constexpr uint64_t kFowCheckMs = 10000;
    static constexpr unsigned kFowMaxRuns = 6;  // reveals per game run (the first and up to 5 again)
    int revealState{};  // 0 to run, 1 running, 2 done (checked every 10 s), 3 given up for this game run
    float revealX{kFowX0}, revealY{kFowY0};
    unsigned revealSent{}, revealFailed{}, revealFrames{}, revealRuns{};
    std::int64_t revealStarted{};
    uint64_t fowCheckNext{};
    int fowCheckSaid{-1};  // the last check result logged: 1 all revealed, 0 fogged; -1 none yet
    /// Every 10 s after a reveal: sample points spread over the map; true when one reads fogged (a reveal is due).
    bool fowFoggedAgain(uint64_t now) {
        if (now < fowCheckNext) return false;
        fowCheckNext = now + kFowCheckMs;
        static constexpr float pts[][2] = {{-9000.f, -7500.f}, {0.f, -7500.f}, {2000.f, 0.f}, {-5000.f, 0.f},
                                           {-3000.f, 4000.f}, {-9000.f, 8000.f}, {0.f, 9500.f}, {1500.f, 9000.f}};
        unsigned revealed = 0, answered = 0;
        for (const auto &p : pts) {
            const BOOL on = vh::invoke<BOOL>(kFowIsRevealed, Vector3{p[0], p[1], 0.f}, kFogMap);
            if (!returned()) continue;
            ++answered;
            if (on) ++revealed;
        }
        if (!answered) {  // the check can't read the fog on this build: the reveal stays as it is, no more checks
            revealState = 3;
            logLine("SixM map: check: _IS_LOCATION_REVEALED_IN_FOW_AREA did not return; the pause map is not checked again");
            return false;
        }
        const int all = revealed == answered ? 1 : 0;
        if (all != fowCheckSaid) {
            fowCheckSaid = all;
            char line[200];
            std::snprintf(line, sizeof line, all ? "SixM map: check: pause map verified revealed (%u of %u points)"
                                                 : "SixM map: check: the pause map is fogged again (%u of %u points revealed)",
                          revealed, answered);
            logLine(line);
        }
        return !all;
    }
    uint64_t firstPersonSession{}, firstPersonNext{};
  public:
    /// Once per SixM Online session, when the player is in the world on foot: says in the log whether the game shows
    /// first person (0.2.41b; the owner was stuck in it by two menus' F12 toggles, efd219a). SixM never asks for first
    /// person and does not change the view here: the player's own choice (F12 / a menu row) stays.
    void noteFirstPerson(const CharacterCapture &capture) {
        const bool online = live && (r.flags & PresentationRecord::gameMinimap);
        if (!online || !capture.available || r.session == firstPersonSession) return;
        const auto now = GetTickCount64();
        if (now < firstPersonNext) return;
        firstPersonNext = now + 1000;
        const Ped ped = PLAYER::PLAYER_PED_ID();
        if (!returned() || !ped.valid()) return;
        const BOOL foot = PED::IS_PED_ON_FOOT(ped);
        if (!returned() || !foot) return;  // asked again on foot
        const BOOL first = vh::invoke<BOOL>(0xE391F2AC5DB3E2CBull, FALSE, FALSE, FALSE);  // IS_FIRST_PERSON_CAMERA_ACTIVE
        const bool known = returned();
        firstPersonSession = r.session;
        logLine(!known  ? "SixM camera: the view mode could not be read at the session start"
                : (uint32_t(first) & 0xFF) ? "SixM camera: first person is on (F12 / menu); SixM leaves the view as it is"
                        : "SixM camera: third person at the session start");
    }
    /// One slice of the pause map reveal (or the 10-second check); true while it still needs the next frame (the frame
    /// loop then waits one frame, not until the next pass).
    bool revealPauseMap(const CharacterCapture &capture) {
        if (revealState == 3) return false;
        const bool online = live && (r.flags & PresentationRecord::gameMinimap);
        if (!online || !capture.available) return false;  // paused where it is; it goes on when the session is back
        if (revealState == 2) {
            if (!fowFoggedAgain(GetTickCount64())) return false;
            if (revealRuns >= kFowMaxRuns) {
                revealState = 3;
                logLine("SixM map: the pause map keeps fogging again; no more reveals this game run");
                return false;
            }
            revealState = 0;
            revealX = kFowX0, revealY = kFowY0;
            revealSent = revealFailed = revealFrames = 0;
        }
        const auto freq = perf::qpcFrequency();
        if (revealState == 0) {
            revealState = 1;
            ++revealRuns;
            revealStarted = perf::qpc();
            logLine(revealRuns == 1 ? "SixM map: revealing the pause map for SixM Online (a few ms a frame)"
                                    : "SixM map: revealing the pause map again (the game fogged it)");
        }
        const auto sliceEnd = perf::qpc() + freq * 35 / 10000;  // 3.5 ms
        unsigned n = 0;
        while (revealY <= kFowY1) {
            // The same arguments as Kerosene's HUD::SET_MINIMAP_FOW_REVEAL_COORDINATE(Vector3, Hash) and this module's
            // BLIP_ADD_FOR_COORDS(Hash, Vector3): a 16-byte Vector3 by value.
            vh::invoke<void>(kFowRevealCoordinate, Vector3{revealX, revealY, 0.f}, kFogMap);
            if (!returned()) {
                ++revealFailed;
                if (revealSent == 0) {  // the very first call: this build has no such native, nothing more is tried
                    revealState = 3;
                    logLine("SixM map: the pause map can't be revealed (SET_MINIMAP_FOW_REVEAL_COORDINATE did not return); "
                            "only the minimap shows the whole map");
                    return false;
                }
            }
            ++revealSent;
            revealX += kFowStep;
            if (revealX > kFowX1) { revealX = kFowX0; revealY += kFowStep; }
            if ((++n & 63) == 0 && perf::qpc() >= sliceEnd) { ++revealFrames; return true; }
        }
        vh::invoke<void>(kFowShouldUpdate, TRUE, kFogMap);
        const bool updated = returned();
        revealState = 2;
        fowCheckNext = GetTickCount64() + 2000;  // the first check soon after, so the log says whether it held
        fowCheckSaid = -1;
        char line[240];
        std::snprintf(line, sizeof line,
                      "SixM map: pause map revealed for SixM Online (run %u: %u points in %.1f s, %u frames, %u calls did not return%s)",
                      revealRuns, revealSent, double(perf::qpc() - revealStarted) / double(freq), revealFrames + 1, revealFailed,
                      updated ? "" : "; _SET_MINIMAP_FOW_SHOULD_UPDATE did not return");
        logLine(line);
        return false;
    }
    /// Shows the game's minimap during gameplay in a SixM Online session, and gives the decision back to the game for
    /// cutscenes, scripted moments without control, loading, fades, the creator and when the session ends.
    void keepMinimap(const CharacterCapture &capture, bool creatorOpen) {
        const auto now = GetTickCount64();
        const bool online = live && (r.flags & PresentationRecord::gameMinimap);
        if (online && r.session != minimapSession) { minimapSession = r.session; minimapKeeper.reset(); }
        // The whole map in SixM Online (0.2.41): story mode darkens the areas you have not been to; online the map
        // and minimap show everything. SET_MINIMAP_HIDE_FOW is a runtime flag (the explored areas of the story save are
        // not touched), re-asserted every second in case a game script sets it back, and given back when the session ends.
        if (online && now >= fowNext) {
            fowNext = now + 1000;
            vh::invoke<void>(0x1B95E258670B3C14ull, TRUE);  // SET_MINIMAP_HIDE_FOW
            if (returned() && !fowHidden) { fowHidden = true; logLine("SixM map: the whole map is shown (fog of war hidden for SixM Online)"); }
        } else if (!online && fowHidden) {
            vh::invoke<void>(0x1B95E258670B3C14ull, FALSE);  // SET_MINIMAP_HIDE_FOW: the game's own fog again
            fowHidden = false;
            logLine("SixM map: fog of war back to the game (no SixM Online session)");
        }
        if (!online) {
            minimapWant = false;
            if (now >= minimapNextNote) {  // why it stays with the game (once in 10 s)
                minimapNextNote = now + 10000;
                char line[160];
                std::snprintf(line, sizeof line, "SixM minimap: no SixM Online flag (live %d flags %u)", int(live), unsigned(r.flags));
                logLine(line);
            }
        }
        else if (now >= minimapNextRead) {
            minimapNextRead = now + 100;
            minimap::Moment m{};
            m.online = true;
            m.build = getGameVersion();
            m.inWorld = capture.available;
            m.creator = creatorOpen;
            m.menu = gameMenuOpen();
            if (m.build == minimap::gameBuild && m.inWorld && !m.creator) {
                const BOOL cutscene = vh::invoke<BOOL>(0x5729033625EDA6F2ull);  // _IS_CUTSCENE_PLAYING
                m.cutscene = !returned() || cutscene;
                const int player = PLAYER::GET_PLAYER_INDEX();
                if (returned()) {
                    const BOOL control = vh::invoke<BOOL>(0xBF3072E0CFFAE89Eull, player);  // IS_PLAYER_CONTROL_ON
                    m.control = returned() && control;
                }
            }
            m.hidden = (r.serverRules & rules::hideMinimap) != 0;
            minimapWant = minimap::wanted(m);
            if (minimapWant && now >= minimapNextNote) {
                minimapNextNote = now + 10000;
                const BOOL gameplay = CAM::IS_GAMEPLAY_CAM_RENDERING();
                const int game = returned() ? int(gameplay != 0) : -1;
                const BOOL cinematic = CAM::IS_CINEMATIC_CAM_RENDERING();
                const int cinema = returned() ? int(cinematic != 0) : -1;
                char note[150];
                std::snprintf(note, sizeof note, "SixM minimap: gameplay_cam=%d cinematic_cam=%d control=%d requested=%d",
                              game, cinema, int(m.control), int(minimapKeeper.shown()));
                logLine(note);
            }
            if (!minimapWant && now >= minimapNextNote) {  // why it stays with the game (once in 10 s)
                minimapNextNote = now + 10000;
                char line[200];
                std::snprintf(line, sizeof line, "SixM minimap: with the game (build %u in_world %d cutscene %d control %d creator %d hidden_by_server %d)",
                              m.build, int(m.inWorld), int(m.cutscene), int(m.control), int(m.creator), int(m.hidden));
                logLine(line);
            }
        }
        // Leave fix (audit #27): what the game had before SixM takes the flag, so a release gives that back (a story
        // sequence may have it on) instead of FALSE.
        if (minimapWant && !minimapKeeper.shown() && !minimapKeeper.off()) {
            minimapKeeper.remember(readMinimapOverride());
            if (minimapKeeper.previous() != minimapPreviousSaid) {
                minimapPreviousSaid = minimapKeeper.previous();
                char line[120];
                std::snprintf(line, sizeof line, "SixM minimap: the game's own override before SixM took it: %d (-1 unknown)", minimapPreviousSaid);
                logLine(line);
            }
        }
        const auto call = minimapKeeper.step(minimapWant, now);
        if (call == minimap::Call::none) return;
        vh::invoke<void>(minimap::showOverrideNative,  // _SET_SHOW_MINIMAP_OVERRIDE
                         call == minimap::Call::show ? TRUE : (minimapKeeper.releaseValue() ? TRUE : FALSE));
        if (!returned()) {
            minimapKeeper.failed();
            logLine("SixM minimap: _SET_SHOW_MINIMAP_OVERRIDE did not return; the game shows its minimap by its own rule");
            return;
        }
        if (call == minimap::Call::show && !minimapAnnounced) {
            minimapAnnounced = true;
            logLine("SixM minimap: requested during gameplay (_SET_SHOW_MINIMAP_OVERRIDE 1)");
        } else if (call == minimap::Call::release) {
            minimapAnnounced = false;
            logLine(online ? "SixM minimap: back to the game (cutscene, scripted moment, loading, fade or creator)"
                           : "SixM minimap: back to the game (no SixM Online session)");
        }
    }
    /// The live record (fresh, for this game and a session), or null.
    const PresentationRecord *liveRecord() const { return live ? &r : nullptr; }
    bool doorFading() const { return door.fading() || poolDoor.fading(); }
    /// At the door of the player's home (Start Inside: the server's move in may follow).
    bool atHomeDoor(float x, float y, float z) const {
        return live && r.doorEntrance.set && std::hypot(x - r.doorEntrance.x, y - r.doorEntrance.y) <= 15.f && std::abs(z - r.doorEntrance.z) <= 4.f;
    }
    bool heldDown() const { return downed.active(); }
    /// A line of the game module's own in the notification feed (6 s, as the client's).
    PresentationRecord::Note ownNote{};
    void say(const char *text) {
        ownNote = {};
        ownNote.at = GetTickCount64();
        std::snprintf(ownNote.text, sizeof ownNote.text, "%s", text);
    }
    /// gameplay.toml [client.world] and [client.hud] of the live session (shared/server_rules.hpp); 0 without one.
    std::uint32_t serverRules() const { return live ? r.serverRules : 0; }

    // The server's rules that need a call every frame. After the population and traffic gates, so off wins over the
    // world-state density; SixM's own people and cars are script entities and no density touches them. The people and cars
    // that are already there go with AmbientSweep. Without a rule nothing is called: the game's density is back at once.
    std::uint32_t rulesSaid{};
    std::uint64_t rulesSession{};
    bool rulesWaitSaid{};
    bool rulePedsFailed{}, ruleCarsFailed{};
    rules::IdleCamera idleCamera;
    bool applyServerRules(const CharacterCapture &capture, bool atSite, bool pageOpen, ULONGLONG now) {
        const std::uint32_t want = serverRules();
        const std::uint64_t session = live ? r.session : 0;
        // Once for each session, also when the server has no rule: "none" in the log means the record arrived without
        // one, no line means it never arrived.
        if (want != rulesSaid || session != rulesSession) {
            const bool had = rulesSaid != 0;
            rulesSaid = want;
            rulesSession = session;
            rulePedsFailed = ruleCarsFailed = rulesWaitSaid = false;
            if (session) logLine(("SixM rules: from the server: " + rules::describe(want)).c_str());
            else if (had) logLine("SixM rules: the session is over: the game as it is");
        }
        if (want && !capture.available && !rulesWaitSaid) {
            rulesWaitSaid = true;
            logLine("SixM rules: not applied yet: the player's body is not there (a loading screen, a respawn)");
        }
        if (capture.available) rulesWaitSaid = false;
        if (!capture.available || (!want && !pageOpen)) return false;
        bool frame = false;
        if ((want & rules::noAmbientPeds) && !rulePedsFailed) {
            PED::SET_PED_DENSITY_MULTIPLIER_THIS_FRAME(0.f);
            bool ok = returned();
            PED::SET_SCENARIO_PED_DENSITY_MULTIPLIER_THIS_FRAME(atSite ? 1.f : 0.f);  // shops keep their staff
            ok = ok && returned();
            if (!ok) { rulePedsFailed = true; logLine("SixM rules: ped density call unavailable; the game's own people stay"); }
            frame = true;
        }
        if ((want & rules::noAmbientVehicles) && !ruleCarsFailed) {
            VEHICLE::SET_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(0.f);
            bool ok = returned();
            VEHICLE::SET_RANDOM_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(0.f);
            ok = ok && returned();
            VEHICLE::SET_PARKED_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(0.f);
            ok = ok && returned();
            VEHICLE::SET_DISABLE_RANDOM_TRAINS_THIS_FRAME(TRUE);
            ok = ok && returned();
            if (!ok) { ruleCarsFailed = true; logLine("SixM rules: vehicle density call unavailable; the game's own cars stay"); }
            frame = true;
        }
        // [untested in game] _TRIGGER_CINEMATIC_CAM_EXIT: the vi-natives table reads it as the cinematic director's exit,
        // called by the game's scripts while IS_CINEMATIC_CAM_RENDERING. The game has no known reset of its idle timer.
        // Also while a page has the keys: the player reads, the game sees nobody at the controls, starts the idle camera
        // and takes the HUD away (2026-12-24). It is known by the cinematic camera on foot: the idle query was true once,
        // then false for the 100 s that camera stayed on (05:26, cinematic_cam=1 in the minimap lines).
        if (idleCamera.due(pageOpen || (want & rules::noIdleCamera) != 0, now)) {
            constexpr std::uint64_t kIdle = 0x7A1B32DF74B52D9Aull, kExit = 0x2C3F3E766539A5C9ull;
            static const bool have = nativeExists(kIdle) != FALSE && nativeExists(kExit) != FALSE;
            if (!have) {
                idleCamera.unavailable();
                logLine("SixM rules: the idle camera calls are unavailable; the game's idle camera stays");
                return frame;
            }
            const auto is = [](BOOL v) { return returned() && (std::uint32_t(v) & 0xFF) != 0; };
            rules::IdleCamera::Seen seen;
            seen.idle = is(vh::invoke<BOOL>(kIdle));  // IS_CINEMATIC_IDLE_CAM_RENDERING
            seen.cinematic = is(CAM::IS_CINEMATIC_CAM_RENDERING());
            seen.page = pageOpen;
            if (seen.idle || seen.cinematic) {
                seen.onFoot = is(PED::IS_PED_ON_FOOT(capture.last));
                seen.cutscene = is(vh::invoke<BOOL>(0x5729033625EDA6F2ull));  // IS_CUTSCENE_PLAYING
            }
            std::uint64_t took = 0;
            const auto what = idleCamera.step(idleCamera.rendering(seen), now, took);
            char line[160];
            if (idleCamera.began(now)) {
                std::snprintf(line, sizeof line, "SixM rules: idle camera on (idle=%d cinematic=%d page=%d), ending it", int(seen.idle), int(seen.cinematic), int(pageOpen));
                logLine(line);
            }
            if (took) {
                std::snprintf(line, sizeof line, "SixM rules: idle camera gone after %llu ms", (unsigned long long)took);
                logLine(line);
            }
            if (what == rules::IdleCamera::Do::exit) {
                vh::invoke<void>(kExit);
                if (!returned()) logLine("SixM rules: the idle camera exit did not return");
            } else if (what == rules::IdleCamera::Do::look) {
                constexpr Hash kLook = sixm::larp::anim::joaat("INPUT_LOOK_LR");
                const BOOL ok = PAD::SET_CONTROL_VALUE_NEXT_FRAME(0, kLook, .3f);
                static bool said = false;
                if (!said) { said = true; logLine(is(ok) ? "SixM rules: idle camera: look input given" : "SixM rules: idle camera: look input not taken"); }
            }
            if (idleCamera.gaveUp()) logLine("SixM rules: the idle camera keeps coming back; left alone until the rule changes");
        }
        return frame;
    }
    bool holdControls(const CharacterCapture &capture) const { return downed.controls(capture); }

    // ---- leaving SixM Online (leave_host.inl runs these; each does nothing when there is nothing to undo) ----------
    /// Step shield: SixM's invincibility off on the player (God Mode, teleport protection). The presenter's own release
    /// wrote it only while the capture was available (never after a kick or a crash: audit #22).
    leave::Outcome leaveShield(const Ped &ped) {
        if (!shieldEver) return leave::Outcome::done;
        ENTITY::SET_ENTITY_INVINCIBLE(ped, FALSE);
        bool ok = returned();
        ENTITY::SET_ENTITY_CAN_BE_DAMAGED(ped, TRUE);
        ok = ok && returned();
        if (!ok) return leave::Outcome::wait;
        logLine("SixM leave: shield: the player can be damaged again (SixM's God Mode / teleport protection off)");
        return leave::Outcome::done;
    }
    bool shieldWasOn() const { return shieldEver; }
    void shieldForgotten() { shieldEver = false; }
    /// Step options: F8 Infinite Ammo off (on the player and on the story character, which may have had it while it was
    /// the player) and Never Wanted off: the wanted cap the game had before SixM first wrote it (audit #24). The three
    /// wanted switches SixM sets on joining (_SET_DISABLE_PLAYER_WANTED_LEVEL, SET_POLICE_IGNORE_PLAYER,
    /// SET_EVERYONE_IGNORE_PLAYER) have no getter on this build: what a story mission had there cannot be read back.
    leave::Outcome leaveOptions(const Ped &ped, const Ped &story) {
        constexpr std::uint32_t neverWanted = 2, ammo = 4;
        const std::uint32_t was = appliedOptions;
        if (was & ammo) {
            vh::invoke<void>(0x494358BE0455E1F9ull, ped, FALSE);  // SET_PED_INFINITE_AMMO_CLIP
            if (!returned()) return leave::Outcome::wait;
            if (story.valid() && story != ped && ENTITY::DOES_ENTITY_EXIST(story) && returned())
                vh::invoke<void>(0x494358BE0455E1F9ull, story, FALSE);
        }
        const bool capWritten = storyWantedCap >= 0 || (was & neverWanted);
        const int cap = storyWantedCap >= 0 ? std::clamp(storyWantedCap, 0, 6) : 5;
        if (capWritten) {
            PLAYER::SET_MAX_WANTED_LEVEL(cap);
            if (!returned()) return leave::Outcome::wait;
        }
        if (was & neverWanted) PLAYER::SET_POLICE_IGNORE_PLAYER(ped, FALSE);
        if (was || capWritten) {
            char line[200];
            std::snprintf(line, sizeof line, "SixM leave: options: infinite ammo %s, never wanted %s, the wanted cap %s %d",
                          (was & ammo) ? "off" : "was off", (was & neverWanted) ? "off" : "was off",
                          storyWantedCap >= 0 ? "back to the game's" : "at the game's default", capWritten ? cap : -1);
            logLine(line);
        }
        if (lockOnOff) {
            vh::invoke<void>(kSetPedConfigFlag, ped, kDisablePlayerLockon, FALSE);
            if (!returned()) return leave::Outcome::wait;
            lockOnOff = false;
            logLine("SixM leave: options: aim lock-on back with the game");
        }
        appliedOptions = 0;
        wantedDefaultsInterval = 0;
        storyWantedCap = -1;
        nextOptions = 0;
        return leave::Outcome::done;
    }
    /// Step interior (audit #26): a player left inside a SixM apartment or the pool hall has no exit prompt once the
    /// session is gone: put at the street door, once its collision is in (at most 10 s, as a door transition waits).
    leave::Outcome leaveInterior(const Ped &ped, ULONGLONG now) {
        const Vector3 at = ENTITY::GET_ENTITY_COORDS(ped, FALSE);
        if (!returned()) return leave::Outcome::wait;
        ::sixm::door::Spec s{};
        HomeDoorHost *d = door.leftInside(at, s) ? &door : poolDoor.leftInside(at, s) ? &poolDoor : nullptr;
        if (!d) {
            door.forgetInside();
            poolDoor.forgetInside();
            interiorSince = 0;
            return leave::Outcome::done;
        }
        if (!interiorSince) interiorSince = now;
        const Vector3 to{float(s.entrance.x), float(s.entrance.y), float(s.entrance.z)};
        if (collisionAt(to) == Collision::waiting && now - interiorSince < 10000) return leave::Outcome::wait;
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(ped, to, FALSE, FALSE, FALSE, -1.f);
        if (!returned()) {
            if (now - interiorSince < 15000) return leave::Outcome::wait;
            logLine("SixM leave: interior: SET_ENTITY_COORDS_NO_OFFSET did not return; the player stays inside");
            d->forgetInside();
            interiorSince = 0;
            return leave::Outcome::gaveUp;
        }
        ENTITY::SET_ENTITY_HEADING(ped, s.entrance.heading);
        d->forgetInside();
        door.reset();
        poolDoor.reset();
        interiorSince = 0;
        char line[160];
        std::snprintf(line, sizeof line, "SixM leave: interior: the player was inside (%s); put at its street door %.1f, %.1f, %.1f",
                      d == &door ? "apartment" : "pool hall", double(to.x), double(to.y), double(to.z));
        logLine(line);
        return leave::Outcome::done;
    }
    /// Step interior has something to check: a door is kept for the apartment or pool hall the player was inside.
    bool leaveInteriorNeeded() const { return door.insideKept() || poolDoor.insideKept(); }
    /// Part of step world: the minimap override is back with the game (released by keepMinimap once not live).
    bool minimapWithGame() const { return !minimapKeeper.shown(); }
    void update(const CharacterCapture &capture) {
        const auto pid = GetCurrentProcessId();
        // The networking client owns this mapping. The game holds it between ticks only while the client does
        // (HeldChannel lets go once it holds the last handle), so a rejoin creates a new one.
        PresentationRecord next = r;
        const bool havePublisher = permittedNow() && channel.available(pid);
        if (havePublisher) channel.read(pid, next); // retain a fresh snapshot on contention
        // Text from another process: always terminated before anything draws it.
        auto terminate = [](auto &text) { text[sizeof(text) - 1] = '\0'; };
        terminate(next.objective); terminate(next.raceName); terminate(next.result); terminate(next.resultTitle);
        for (auto &row : next.resultRows) terminate(row.name);
        terminate(next.hud.server); terminate(next.hud.message);
        for (auto &note : next.notes) terminate(note.text);
        const auto now = GetTickCount64();
        hudOn = havePublisher && next.version == PresentationRecord::currentVersion && next.pid == pid && next.stamp &&
                next.stamp <= now && now - next.stamp <= 5000 && (next.flags & PresentationRecord::gameHud);
        hudRecord = hudOn ? next.hud : PresentationRecord::Hud{};
        // The money on the panel: the server's cash in SixM Online (0.2.42 loot fix), not the game's loot float.
        const bool moneyHidden = hudOn && (next.serverRules & rules::hideMoney);
        statusHidden = hudOn && (next.serverRules & rules::hideStatus);
        hudCash = hudOn && !moneyHidden ? next.serverCash : -1;
        hudFloat = moneyHidden || (hudOn && (next.combatFlags & PresentationRecord::lootFloat) && next.walletMode < 2);  // mirror/sync: the wallet is the money
        // The game shows its minimap in a vehicle (and on foot only for a destination, a wanted level or the HUD reveal
        // button); in SixM Online the keeper (minimap_keeper.hpp) keeps it shown during gameplay on foot too.
        if (hudOn && capture.available) {
            const auto ped = PLAYER::PLAYER_PED_ID();
            const bool pedOk = returned() && ped.valid();
            const BOOL inVehicle = pedOk ? PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE) : FALSE;
            minimapShown = minimapKeeper.shown() || (pedOk && returned() && inVehicle);
        }
        live = havePublisher && next.version == PresentationRecord::currentVersion && next.pid == pid &&
               next.session && next.stamp && next.stamp <= now && now - next.stamp <= 5000;
        downed.update(capture, live ? &next : nullptr, now);
        if (!live || next.session != r.session) {
            clearWaypoint();
            if (!placed.empty()) clearBlips();
            door.resetSession();
            poolDoor.resetSession();
            waypointRevision = blipsRevision = 0;
            respawnDone = 0;
            releaseGrid("the session ended");
            endRaceHud();
            raceHud.failed = false;  // a new session may try the native HUD again
            health = {};
            waypointFailed = blipsFailed = false;
            r = {};
            // Leaving SixM (or a new session): SixM's own invincibility (God Mode, teleport protection) goes with it.
            if (playerShield.release() && capture.available) {
                const auto ped = PLAYER::PLAYER_PED_ID();
                if (returned() && ped.valid()) {
                    ENTITY::SET_ENTITY_INVINCIBLE(ped, FALSE);
                    ENTITY::SET_ENTITY_CAN_BE_DAMAGED(ped, TRUE);
                }
            }
            if (!live) return;
        }
        r = next;
        if (ownNote.at && now - ownNote.at < 6000) r.notes.back() = ownNote;  // the module's own words, in the feed
        stepGridHold();  // the start grid hold ends at GO, with the race, or by its time limit (0.2.43)
        if (!capture.available) {
            door.reset();
            poolDoor.reset();
            return;
        }
        // The game's own GPS: one waypoint, set when the destination changes.
        if ((r.flags & PresentationRecord::gameWaypoint) && !waypointFailed && r.destinationRevision != waypointRevision) {
            waypointRevision = r.destinationRevision;
            const auto active=HUD::IS_WAYPOINT_ACTIVE();
            const bool maySet=returned() && (!active || stillOwnWaypoint());
            if (r.destination.set && maySet) {
                vh::invoke<void>(0x43D5F41AED047FF0ull, r.destination.x, r.destination.y, r.destination.z, 0);  // _SET_NEW_WAYPOINT_AT_COORD
                waypointSet = returned();
                ownedWaypoint = {r.destination.x, r.destination.y, r.destination.z};
                if (!waypointSet) { waypointFailed = true; logLine("SixM presentation: native waypoint unavailable"); }
            } else if (!r.destination.set) clearWaypoint();
            else waypointSet = false; // The player or title owns the active route.
        }
        if (!(r.flags & PresentationRecord::gameWaypoint)) clearWaypoint();
        door.step(capture, r);
        poolDoor.step(capture, r);
        if (r.flags & PresentationRecord::gameText) stepRespawn(capture);
        stepRaceHud();
        if (r.flags & PresentationRecord::gameBlips) syncBlips();
        else if (!placed.empty()) clearBlips();
        // The game's own health bar follows the server's health when the server changes it.
        if ((r.flags & PresentationRecord::gameHealth) && !heldDown()) {
            health.update(r.healthRevision, r.health, now, [&]() -> NativeHealthDelivery::Reading {
                const auto ped = PLAYER::PLAYER_PED_ID();
                if (!returned() || !ped.valid() || ped != capture.last) return {};
                const int maximum = ENTITY::GET_ENTITY_MAX_HEALTH(ped, FALSE);
                if (!returned() || maximum <= 0) return {};
                const int current = ENTITY::GET_ENTITY_HEALTH(ped);
                return returned() ? NativeHealthDelivery::Reading{current, maximum} : NativeHealthDelivery::Reading{};
            }, [&](int target) {
                ENTITY::SET_ENTITY_HEALTH(capture.last, target, Entity{}, FALSE, FALSE);
                const bool ok = returned();
                if (!ok) logLine("SixM presentation: native health write unavailable");
                return ok;
            });
        }
        applyPlayerOptions(r, capture, now);
        downed.pose(now);
    }
    // SixM Online F8 menu > Player (shared/player_options.hpp): personal options on the local player, the way
    // Kerosene (MIT, ACDevkit: player.cpp, game.cpp) does them on this build. Toggles are re-applied every second
    // (the game resets some on load); each action runs once per serial.
    std::uint32_t appliedOptions{}, appliedActionSerial{}, wantedDefaultsInterval{};
    int storyWantedCap{-1};  // leave fix: the game's wanted cap before SixM first wrote it (-1 unknown)
    bool shieldEver{};       // leave fix: SixM made the player invincible this session (God Mode, teleport protection)
    bool shieldLogged{};
    ULONGLONG interiorSince{};  // leave fix: the interior step started waiting for the street door's collision
    heat::Scanner heatScan;
    ULONGLONG nextOptions{};
    // SET_PED_CONFIG_FLAG with PCF_DisablePlayerLockon (VISE ped flags 1.0.2.1; Kerosene asplayer.cpp clears the same flag
    // on the player to give lock-on back). [untested in game]
    static constexpr std::uint64_t kSetPedConfigFlag = 0x40BE3B9CE6EC01B3ull;
    static constexpr int kDisablePlayerLockon = 724;
    bool lockOnOff{};
    static std::uint32_t joaatLower(const char* text) {
        std::uint32_t h = 0;
        for (; *text; ++text) { h += static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(*text))); h += h << 10; h ^= h >> 6; }
        h += h << 3; h ^= h >> 11; h += h << 15;
        return h;
    }
    void applyPlayerOptions(const PresentationRecord &r, const CharacterCapture &capture, ULONGLONG now) {
        // Online, the world never slows down: weapon and radio wheels and other single-player slow motion.
        vh::invoke<void>(0xAF7AB7A9697D509Full, 1.0f);  // SET_TIME_SCALE
        const auto ped = PLAYER::PLAYER_PED_ID();
        if (!returned() || !ped.valid() || ped != capture.last) return;
        constexpr std::uint32_t god = 1, neverWanted = 2, ammo = 4, stamina = 8;
        // [client.world] wanted_level = false is the server's Never Wanted, whatever the player's own switch says.
        const std::uint32_t t = r.playerToggles | ((r.serverRules & rules::noWanted) ? neverWanted : 0), was = appliedOptions;
        // Invincible only for God Mode or teleport protection (player_shield.hpp); otherwise the game is told once per
        // character interval that the player can be damaged (fix 0.2.40: nobody is in god mode by default).
        {
            bool inVehicle = false;
            if (const BOOL in = PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE); returned()) inVehicle = in != FALSE;
            if (playerShield.sample(now, capture.interval, capture.record.x, capture.record.y, capture.record.z, inVehicle || powerGate.local || now < powerGate.steppedUntil || arenaGate.moved(now)))
                logLine("SixM shield: the player's position jumped (a teleport): protected for 15 s");
            const bool shielded = !arenaGate.inside && playerShield.protectedAt(now, r.protectedUntil);  // in an arena its rules count
            const auto write = playerShield.decide((t & god) || shielded || heldDown() || powerGate.protects(now) || arenaGate.harmless, capture.interval, now);
            if (write != PlayerShield::Write::none) {
                const bool on = write == PlayerShield::Write::on;
                vh::invoke<void>(0x3BD903475A3C78C9ull, ped, on ? TRUE : FALSE);   // SET_ENTITY_INVINCIBLE
                bool ok = returned();
                vh::invoke<void>(0x46F179E0F2F92ADDull, ped, on ? FALSE : TRUE);   // SET_ENTITY_CAN_BE_DAMAGED
                ok = ok && returned();
                if (!ok) playerShield.failed();
                else if (on) shieldEver = true;  // leave fix: the leave routine makes the player damageable again
                if (on != shieldLogged) {
                    shieldLogged = on;
                    logLine(on ? (heldDown() ? "SixM shield: downed" : (t & god) ? "SixM shield: invincible (God Mode)" : "SixM shield: invincible (teleport protection)")
                               : "SixM shield: the player can be damaged");
                }
            }
        }
        // Wanted on by default (fix 0.2.40): once per character interval, unless Never Wanted is on, the game's own wanted
        // level works: the 5-star cap, not disabled, the police and everyone react to the player (nothing left over from
        // single player, a menu or a host keeps the police away). A choice made afterwards (F8) is left alone.
        if (capture.interval != wantedDefaultsInterval && !(t & neverWanted)) {
            wantedDefaultsInterval = capture.interval;
            const int cap = PLAYER::GET_MAX_WANTED_LEVEL();
            const bool capOk = returned();
            if (capOk && storyWantedCap < 0) storyWantedCap = cap;  // leave fix (audit #24): given back at the leave
            if (!capOk || cap < 5) PLAYER::SET_MAX_WANTED_LEVEL(5);
            PLAYER::_SET_DISABLE_PLAYER_WANTED_LEVEL(ped, FALSE);  // ped, as Kerosene calls these on this build
            PLAYER::SET_POLICE_IGNORE_PLAYER(ped, FALSE);
            PLAYER::SET_EVERYONE_IGNORE_PLAYER(ped, FALSE);
            char line[96];
            std::snprintf(line, sizeof line, "SixM wanted: on for this character (the cap was %d)", capOk ? cap : -1);
            logLine(line);
        }
        if (now >= nextOptions || t != was) {
            nextOptions = now + 1000;
            if (t & neverWanted) {
                if (storyWantedCap < 0) {  // leave fix (audit #24): the cap before Never Wanted first writes 0
                    const int cap = PLAYER::GET_MAX_WANTED_LEVEL();
                    if (returned()) storyWantedCap = cap;
                }
                vh::invoke<void>(0x6D738559B1B46693ull, ped);                            // CLEAR_PLAYER_WANTED_LEVEL
                vh::invoke<void>(0x11DC91E6D75B42D3ull, 0);                              // SET_MAX_WANTED_LEVEL
                // 0.2.49: no stars was not enough: a shot still brought sirens, shouting officers and chase music.
                PLAYER::SET_POLICE_IGNORE_PLAYER(ped, TRUE);
            } else if (was & neverWanted) {
                vh::invoke<void>(0x11DC91E6D75B42D3ull, 5);
                PLAYER::SET_POLICE_IGNORE_PLAYER(ped, FALSE);
            }
            if ((t | was) & ammo) vh::invoke<void>(0x494358BE0455E1F9ull, ped, (t & ammo) ? TRUE : FALSE); // SET_PED_INFINITE_AMMO_CLIP
            if (t & stamina) vh::invoke<void>(0x76405DE098A97F2Full, ped, 100.f);       // _RESTORE_PED_STAMINA
            // [client.world] lock_on = false: a flag on the body, so a new body gets it again within a second.
            if (const bool off = (r.serverRules & rules::noLockOn) != 0; off || lockOnOff) {
                vh::invoke<void>(kSetPedConfigFlag, ped, kDisablePlayerLockon, off ? TRUE : FALSE);
                const bool ok = returned();
                if (ok && off != lockOnOff) logLine(off ? "SixM rules: aim lock-on off (flag 724)" : "SixM rules: aim lock-on back with the game");
                if (ok) lockOnOff = off;
            }
            appliedOptions = t;
        }
        if (r.playerActionSerial && r.playerActionSerial != appliedActionSerial) {
            appliedActionSerial = r.playerActionSerial;
            static const char* const sets[] = {"LOADOUT_CHEAT_BASIC_WEAPONS", "LOADOUT_CHEAT_GUNSLINGER_WEAPONS",
                                               "LOADOUT_CHEAT_HEAVY_WEAPONS", "LOADOUT_CHEAT_STEALTH_WEAPONS"};
            if (r.playerAction == 10 || r.playerAction == 11) vh::invoke<void>(0x6D738559B1B46693ull, ped); // CLEAR_PLAYER_WANTED_LEVEL
            if (r.playerAction == 11 && !heatScan.active()) heatScan.start(heat::Mode::clearHeat);
            else if (r.playerAction == 12 && !heatScan.active()) heatScan.start(heat::Mode::clearIdentification);
            else if (r.playerAction >= 1 && r.playerAction <= 4)                       // _GIVE_WEAPON_COLLECTION_TO_PED
                vh::invoke<void>(0x338DA2FB7665FB50ull, ped, Hash(joaatLower(sets[r.playerAction - 1])), Hash(joaatLower("loadout")));
        }
    }
    /// Clear Heat / Clear Identification: the memory search, 2 ms per game frame while it runs (it ran on the
    /// 20 Hz tick with a GetTickCount64 budget, which allowed up to 16 ms per tick). True while it needs frames.
    bool stepHeat() {
        if (!heatScan.active()) return false;
        if (!heatScan.step(2.0)) return true;
        char line[96];
        std::snprintf(line, sizeof(line), "SixM heat: %d police record(s) changed", heatScan.changed());
        logLine(line);
        return false;
    }
    /// Every frame: the big map's Online switch. True while the map is open.
    bool filterMap(bool blocked) {
        if (!live) { mapFilter.off(); return false; }
        std::vector<map_filter::Blip> own;
        own.reserve(placed.size());
        for (const auto &p : placed) own.push_back({p.handle, p.style});
        return mapFilter.frame(own, mapTab.chosen(), blocked, text, hud);
    }
    /// Every frame: the Online tab of the game's own map list.
    void listMap(const CharacterCapture &capture) {
        if (!live || (r.serverRules & rules::hideMapTab)) { mapTab.off(live); return; }
        std::vector<map_tab::Place> places;
        places.reserve(placed.size());
        for (const auto &p : placed) places.push_back({p.style, p.x, p.y, p.z});
        mapTab.frame(places, float(capture.record.x), float(capture.record.y));
    }
    /// In-game text for what the game has no SixM-usable interface for: objective line, checkpoint markers,
    /// race panel, countdown, result card and the notification feed. Returns whether it drew.
    bool draw(const CharacterCapture &capture) {
        if (!live && !hudOn) return false;
        readWords(GetTickCount64());  // before the joining panel, which is drawn while nothing is live yet
        hud.frame();
        if (hudOn) panel.money(hudCash, hudFloat);  // -1 and true: no amount, and the game's wallet is not read instead
        const bool hudDrew = hudOn && panel.draw(hud, hudRecord, capture.available, promptBoard.dark, minimapShown, GetTickCount64(), statusHidden);
        if (!live) return hudDrew;
        bool markerMoving = false;
        if (capture.available && !blipsFailed && (r.flags & PresentationRecord::gameBlips)) {
            const auto tick = presentationMicros();
            for (auto &p : placed) {
                PlayerBlipTween::Point pos{};
                if (p.motion.step(tick, pos) && !blips::move(p.handle, pos.x, pos.y, pos.z)) {
                    p.motion = {};
                    blipsRevision = 0;
                    p.style = 0;  // rebuild this failed marker on the next sync
                }
                markerMoving |= p.motion.duration != 0;
            }
        }
        const bool doorDrew = drawDoor(capture);
        if (!capture.available || !(r.flags & PresentationRecord::gameText)) return doorDrew || hudDrew || markerMoving;
        const auto now = GetTickCount64();
        bool drew = doorDrew || hudDrew || markerMoving;
        const auto project = [&](float wx, float wy, float wz, float &x, float &y) {
            const bool on = GRAPHICS::GET_SCREEN_COORD_FROM_WORLD_COORD({wx, wy, wz}, reinterpret_cast<Any>(&x), reinterpret_cast<Any>(&y));
            return returned() && on;
        };
        // The character where it is this frame for checkpoint distances and the gates (after 0.2.42.3): capture.record is the
        // 20 Hz observation tick's sample, and what was sized from it changed in steps while driving. That sample when
        // the read fails.
        PresenterText::Where me{capture.record.x, capture.record.y, capture.record.z};
        // Race start circles too (0.2.43): their light fades with the distance read here, every frame.
        if (r.raceActive || r.next.set || r.after.set || r.raceAreaCount) {
            const auto ped = PLAYER::PLAYER_PED_ID();
            if (returned() && ped.valid()) {
                const auto at = ENTITY::GET_ENTITY_COORDS(ped, FALSE);
                if (returned() && std::isfinite(at.x) && std::isfinite(at.y) && std::isfinite(at.z)) me = {at.x, at.y, at.z};
            }
        }
        if (r.raceAreaCount || r.raceActive) loadRing();
        text.dark(promptBoard.dark);
        text.match(arenaGate.hud);
        text.menuNotices(menuNoticeTop());
        if (text.draw(r, now, me, project)) drew = true;
        drawGlows();  // this frame's lights: drawn again on every frame while draw() keeps returning true
        readChatFeed(now);
        if (chatBox.isOpen()) {  // the open box replaces the closed chat's lines
            if (chatBox.draw(text, now)) drew = true;
        } else if (chatFeedOn && text.drawChat(chatFeed, now)) {
            drew = true;
        }
        return drew;
    }
};

// One lookup from another player's network entity to the ped of their replica (emotes and body shape).
// Crime witnesses (2026-12-18 follow-up): when each other player's replica last fired (its weapon sync's shots,
// shown or not), by network entity: weapon_host.inl writes it, CombatHost::witnessRemote reads it (IS_PED_SHOOTING on a
// replica is true for one frame only, and the witness pass runs five times a second).
static std::map<uint64_t, uint64_t> remoteShotAt;
// 0.2.43 teleport prewarm (teleport_curtain.hpp): the screen after a teleport; NpcHost and TrafficHost skip their own
// fade-in while it is dark or clearing.
static sixm::larp::curtain::Curtain teleportCurtain;
static sixm::larp::death::Curtain deathCurtain;
static bool curtainHeldNow() { return teleportCurtain.phase() == sixm::larp::curtain::Phase::holding; }
/// After populationView, so the curtain is this frame's.
static bool promptsHiddenNow(bool placing, bool down, const PresentationRecord *r) {
    const auto asked = [](BOOL v) { return returned() ? std::optional<bool>((uint32_t(v) & 0xFF) != 0) : std::nullopt; };
    const Ped me = PLAYER::PLAYER_PED_ID();
    std::optional<bool> dead;
    if (returned() && me.valid()) dead = asked(ENTITY::IS_ENTITY_DEAD(me));
    const auto fadedOut = asked(CAM::IS_SCREEN_FADED_OUT()), fadingOut = asked(CAM::IS_SCREEN_FADING_OUT());
    const bool curtain = teleportCurtain.held() || deathCurtain.held(), downedMode = r && (r->combatFlags & PresentationRecord::downedMode);
    const bool card = r && (r->combatFlags & PresentationRecord::combatOn) &&
                      sixm::larp::death::cardShows(downedMode, r->deathSerial, r->deathStamp, r->respawnedAt, GetTickCount64());
    const bool menu = gameMenuOpen();  // the game's own menu has the screen: no clock, cash or prompts over its map
    promptBoard.dark = menu || curtain || fadedOut.value_or(false) || fadingOut.value_or(false) ||
                       sixm::larp::death::clearsHud(downedMode, card, dead.value_or(false));
    return sixm::larp_input::promptsHidden(curtain, placing, down, dead, fadedOut, fadingOut, menu);
}
static AmbientPressure ambientPressure;
static void observeAmbientPressure(const CharacterCapture &capture) {
    const auto &m = capture.motionRecord;
    const auto now = GetTickCount64();
    const auto us = presentationMicros();
    const bool current = capture.available && m.epoch == capture.record.epoch && m.interval == capture.interval &&
                         m.velocitySource && us >= m.captureUs && us - m.captureUs <= 250000;
    const float speed = current ? std::hypot(m.vx, m.vy) : 0.f;
    auto &p = ambientPressure;
    const bool entered = p.step(now, capture.record.epoch, capture.interval, speed, curtainHeldNow());
    if ((entered || p.deferred || p.driverWaits) && now >= p.nextLog) {
        char line[256];
        std::snprintf(line, sizeof line,
            "SixM ambient_pressure active=%d speed=%.1f requests=%u terrain_waits=%u pauses=%u deferred=%u driver_waits=%u cooldown_ms=%llu",
            int(p.holding(now)), speed, p.requests, p.collisions, p.pauses, p.deferred, p.driverWaits,
            static_cast<unsigned long long>(p.cooldownMs));
        logLine(line);
        p.nextLog = now + 5000;
        p.deferred = p.driverWaits = p.requests = p.collisions = 0;
    }
}
#include "replica_peds.inl"
std::wstring ownFile(const std::wstring &name);
#include "scripted_anim_host.inl"  // the game's animation clips on a ped, and the sixm-anim-test.txt test
#include "npc_host.inl"  // shared pedestrians (0.2.43): server-decided NPCs, owner or replica
#include "traffic_host.inl"  // shared traffic and parked cars (0.2.43): server-decided cars and drivers
namespace parts = sixm::larp::car_parts;
#include "car_parts_host.inl"  // crash guard: parts changed on a car that is not drawn
#include "ambient_sweep.inl"  // 0.2.43 fix 2: the game's own cars and people near the player removed while strict
#include "player_actions_host.inl"  // Online > Players > a player: waypoint, teleport, spectate
// The SixM Online character creator (game side).
#include "creator_host.inl"
// SixM Online emotes and name tag settings (game side).
#include "social_host.inl"
#include "player_orders_host.inl"  // weapons, restraints and engine by script, vehicles without keys
// SixM Online combat (game side): hits on other players, the shared wanted level, the server's deaths.
#include "combat_host.inl"
#include "robbery_host.inl"  // 0.2.43 shared robberies: the robbery site here, other players' alarms
#include "robbery_world_host.inl"  // 0.2.43 shared robbery world state: cases, loot, vault doors, charges
#include "dispatch_host.inl"  // shared world v1: crew dispatch (several suspects), the game's own dispatch off
#include "weapon_host.inl"  // 0.2.43 weapon sync: the local player's weapon, other players' weapons on their replicas
#include "player_state_host.inl"  // 0.2.44 player states: postures, scenarios, carries on both sides
#include "player_contact_host.inl"  // 0.2.43 fix: only punches and kicks between players, nobody pushed over

// [world] open_places (open_places.hpp): the same open places in every player's game while the server asks for it and
// the player is in the world; given back on leaving (open_places.hpp decides when). _IS_/_SET_UNAVAILABLE_CONTENT_LOCATION (rage.tools vi-natives,
// MISC 0x29517EB3D1233D86 / 0x4FE6BB85FEA33ED6).
struct OpenPlacesHost {
    sixm::larp::OpenPlaces places;
    std::size_t reportedPasses = 0;
    bool reportedFailure = false;
    bool frame(const CharacterCapture &capture, const PresentationRecord *r) {
        sixm::larp::OpenPlaces::Input in;
        in.live = r && permittedNow();
        in.open = in.live && (r->combatFlags & PresentationRecord::openPlaces);
        in.inWorld = capture.available;
        const auto holding = places.holding();
        const bool more = places.update(
            in, GetTickCount64(),
            [](std::uint32_t h) {
                const BOOL closed = vh::invoke<BOOL>(0x29517EB3D1233D86ull, h);
                return returned() ? (closed ? 1 : 0) : -1;
            },
            [](std::uint32_t h, bool closed) {
                vh::invoke<void>(0x4FE6BB85FEA33ED6ull, h, closed ? TRUE : FALSE);
                return returned();
            });
        if (places.passes() != reportedPasses && places.passes() <= 3) {  // the first passes, then quiet
            char line[160];
            std::snprintf(line, sizeof(line), "SixM open places: pass %zu, %zu opened in total, %zu held", places.passes(),
                          places.openedTotal(), places.holding());
            logLine(line);
        }
        reportedPasses = places.passes();
        if (places.failed() != reportedFailure) {
            reportedFailure = places.failed();
            if (reportedFailure) logLine("SixM open places: the game refused the call; nothing more is tried until the places are given back");
        }
        if (holding && !places.holding()) logLine("SixM open places: every place given back");
        return more;
    }
};
// 0.2.43 r3 review fix 4: LivePause's "saves" patches are on now (the story cannot save); defined after LivePause.
bool liveSavesHeld();
// [economy] game_wallet: the game's wallet and BuckMe read for the server, the wallet mirrored (game side).
#include "wallet_host.inl"
#include "golf_host.inl"
#include "pool_host.inl"
#include "furniture_host.inl"  // SixM Online furniture: the room, H, the editor camera and preview
#include "house_host.inl"  // SixM Builder: the houses near the player, their doors, the build camera (online.builder)
#include "stream_probe_host.inl"  // server-sent content probes T2 / N1 (request files only)

HMODULE selfModule{};
// 0.2.43 audit: SixM's flag files (sixm-*.on, sixm-*.off, sixm-*.flag) are found with the wide-character APIs. The ANSI
// ones turned a profile path with letters outside the system code page into '?', and every flag was ignored.
// 0.2.47: they are in Larp\mods, which on larp-amd is one folder above this module (own_folder.hpp).
std::wstring selfPath() {
    wchar_t path[MAX_PATH]{};
    return selfModule && GetModuleFileNameW(selfModule, path, MAX_PATH) ? std::wstring(path) : std::wstring();
}
bool fileThere(const std::wstring &path) { return !path.empty() && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }
std::wstring ownFile(const std::wstring &name) { return own_folder::file(selfPath(), name, fileThere); }
bool ownFlag(const std::wstring &name) { return fileThere(ownFile(name)); }
namespace hp = sixm::larp::hero_pose;
#include "hero_pose_host.inl"  // the hero poses on the player and on the other players near
#include "powers_host.inl"  // powers: the local player's flight and jump, and other players'
#include "power_moves_host.inl"  // super strength: punches, slams, cars and people lifted and thrown
#include "power_beam_host.inl"  // heat vision: the beams of every player near, and the cars they set on fire
#include "arena_host.inl"  // SixM Arcade: the stage, the player in it, the match HUD (msix.arena)
#include "hex_host.inl"    // the hexlord: bolts, wards, cages, gates and their wheel
#include "interact_host.inl"  // 0.2.46 msix.interact: the press-E prompt and what people do when spoken to
void interactKey(DWORD key, bool up, bool repeated, std::uint64_t now) { if (interactHost) interactHost->key(key, up, repeated, now); }
void interactKeysElsewhere() { if (interactHost) interactHost->keysElsewhere(); }
// Server-sent game content (stream_seam.hpp): off until a session list exists for this game; pre-launch lists and the
// P0 probe start a watcher thread from registerCallback (it runs once DllMain returns), the rest runs in callback().
std::unique_ptr<stream::Seam> streamSeam;
void ownFilesWatch(unsigned ms, bool arena) {
    if (streamSeam) streamSeam->watch(ms, arena ? stream::OwnFate::arena : stream::OwnFate::hoverbike);
}

// SixM Online body shape: Body Fat and Muscle on the player, every replica and the creator's preview person.
#include "body_host.inl"
// SixM Online outfits: one of the person's own looks on the player, every replica and the creator's preview person.
#include "outfit_host.inl"
// SixM Online creator pieces (0.2.42): catalogue clothing and tattoos over the person's outfit, on the same peds.
#include "piece_host.inl"

// The pause menu's Online > Current Session page (docs/NATIVE_FRONTEND_PROVIDER.md). This module is the page's
// provider: it consumes the frontend interface (native_frontend.h) on its own script fiber and publishes the view
// into the title's script data store, where the authored page binds ScriptDatastoreRoot.sixmSession.*. Rows of
// the page post SIXM_PM_CURRENT_SESSION (select) and SIXM_PM_SESSION_BACK (Back).
class NativePausePage {
    const SixmNativeFrontendV1* api = sixmGetNativeFrontendV1(1, sizeof(SixmNativeFrontendV1), 1794606036);
    uint64_t attachment{}, visit{}, visitStarted{}, nextRead{}, nextCreate{};
    int container{}, createTries{};
    int handles[pause_page::fieldCount]{};
    pause_page::Values shown{};
    bool created{}, failed{}, shownValid{}, connected{}, joining{}, leaving{};
    uint64_t nextConnectedCheck{}, joinStarted{}, leaveStarted{}, requestSerial{};
    leave::PauseLift pauseLift;  // audit #27: SET_GAME_PAUSED(FALSE) once per pause, not every frame
    bool pauseLiftSaid{};
    std::wstring requestPath;  // <host profile>\sixm-native-request.json, read by the launcher
    // Online > Create Character / My Character: asked of the F8 menu once the pause menu has closed (CreatorOpenRequest).
    RecordChannel<CreatorOpenRequest> creatorOpen;
    bool creatorOpenMade{}, creatorWanted{};
    uint32_t creatorPage{};  // CreatorOpenRequest::Page
    uint64_t creatorWantedAt{}, creatorSerial{};

    // Play Online: the launcher joins with the open game using its signed-in session. The request is replaced
    // atomically; the launcher takes it only for the game it started and only while fresh.
    bool requestPlayOnline() {
        if (requestPath.empty()) return false;
        FILETIME ft{};
        GetSystemTimeAsFileTime(&ft);
        const uint64_t unixMs = ((uint64_t(ft.dwHighDateTime) << 32 | ft.dwLowDateTime) - 116444736000000000ull) / 10000;
        if (!requestSerial) requestSerial = (uint64_t(GetCurrentProcessId()) << 32) ^ GetTickCount64();
        const std::string text = pause_page::playOnlineRequest(++requestSerial, GetCurrentProcessId(), unixMs);
        const std::wstring temp = requestPath + L".tmp";
        HANDLE f = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) return false;
        DWORD wrote{};
        const bool ok = WriteFile(f, text.data(), static_cast<DWORD>(text.size()), &wrote, nullptr) && wrote == text.size();
        CloseHandle(f);
        return ok && MoveFileExW(temp.c_str(), requestPath.c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    // Development probe (Larp\mods\sixm-native-pause.flag): logs pause-state flags as they change, and with the
    // line keep-ticking asks the title to keep this script thread running under the pause menu, as its own
    // photo mode and network scripts do (SET_THIS_SCRIPT_CAN_BE_PAUSED(false)).
    // With the line blink, "ready" toggles once a second instead of following the page, so a native element bound
    // to it shows whether bindings resolve and whether this script runs while the menu is open.
    // SixM Online: this script keeps running under the menu (SET_THIS_SCRIPT_CAN_BE_PAUSED(false)), and while
    // connected a script pause is lifted. The menus' own world pause is the user-pause request LivePause turns off.
    bool probe{}, keepTicking{true}, keepTickingApplied{}, blink{};
    int lastPauseFlags = -1, blinks{};
    uint64_t nextBlink{};

    static bool pending(uint32_t ch) {
        const bool p = vh::invoke<BOOL>(0x9C0D08DD9812A586ull, Hash(ch)) && returned();  // EVENTS_UI_IS_PENDING
        if (p) vh::invoke<void>(0x0B7137C67175DC96ull, Hash(ch));  // EVENTS_UI_POP_MESSAGE
        return p;
    }
    bool create() {
        using namespace pause_page;
        container = static_cast<int>(vh::invoke<Hash>(0x8717141B28246B54ull, static_cast<Any>(0),
                                                      Hash(dataName(containerName))));  // ADD_DATA_CONTAINER_FROM_PATH_BY_HASH
        if (!returned() || !container) return false;
        for (int i = 0; i < fieldCount; ++i) {
            const Hash name = Hash(dataName(fields[i].name));
            handles[i] = static_cast<int>(fields[i].isBool
                ? vh::invoke<Hash>(0xD1358F29436A2C51ull, container, name, FALSE)  // ADD_DATA_BOOL_BY_HASH
                : vh::invoke<Hash>(0x0BCAF521D9806AD8ull, container, name, 0));   // ADD_DATA_INT_BY_HASH
            if (!returned() || !handles[i]) return false;
        }
        return true;
    }
    void show(pause_page::Values values) {
        using namespace pause_page;
        applyCapabilities(values, pause_page::MenuState{connected, joining, leaving, !requestPath.empty()});
        if (shownValid && values == shown) return;
        for (int i = 0; i < fieldCount; ++i) {
            if (shownValid && values.v[i] == shown.v[i]) continue;
            if (fields[i].isBool) vh::invoke<void>(0x6EFB988F547774B4ull, handles[i], values.v[i] ? TRUE : FALSE);  // WRITE_DATA_BOOL
            else vh::invoke<void>(0xC8994726CCA3C094ull, handles[i], values.v[i]);  // WRITE_DATA_INT
            if (!returned()) { failed = true; logLine("SixM native pause page: data store write unavailable; stopped"); return; }
        }
        shown = values;
        shownValid = true;
    }
    void endVisit(const char* why) {
        if (!visit) return;
        api->close(attachment, visit);
        visit = 0;
        logLine(why);
    }
public:
    void configure() {
        // The launcher's request file sits in <host profile>.
        if (const std::wstring profile = own_folder::profile(selfPath(), fileThere); !profile.empty())
            requestPath = profile + L"\\sixm-native-request.json";
        const std::wstring probeFile = ownFile(L"sixm-native-pause.flag");
        if (probeFile.empty()) return;
        if (FILE* f = _wfopen(probeFile.c_str(), L"rb")) {
            char text[256]{};
            std::fread(text, 1, sizeof(text) - 1, f);
            std::fclose(f);
            probe = true;
            keepTicking = std::strstr(text, "keep-ticking") != nullptr;
            blink = std::strstr(text, "blink") != nullptr;
            char line[96];
            std::snprintf(line, sizeof(line), "SixM native pause probe: on%s%s", keepTicking ? ", keep-ticking" : "",
                          blink ? ", blink" : "");
            logLine(line);
        }
    }
    // Every frame the loop runs. True while a visit is open, so the loop keeps running every frame.
    bool update(uint64_t now) {
        if (failed || !api) return false;
        if (!created) {
            if (now < nextCreate) return false;
            if (!create()) {
                // The data store may not be ready on the first frames; drop a half-built container and retry.
                if (container) vh::invoke<void>(0xFABE0D25F5166C72ull, Hash(container));  // _DATABINDING_REMOVE_DATA_ENTRY
                container = 0;
                nextCreate = now + 5000;
                if (++createTries >= 12) { failed = true; logLine("SixM native pause page: script data store unavailable"); }
                return false;
            }
            created = true;
            show(pause_page::fromView(nullptr));
            logLine("SixM native pause page: ScriptDatastoreRoot.sixmSession published");
        }
        if (keepTicking && !keepTickingApplied) {
            vh::invoke<void>(0x860915E7CDEAC891ull, FALSE);  // SET_THIS_SCRIPT_CAN_BE_PAUSED
            keepTickingApplied = true;
            logLine(returned() ? "SixM native pause probe: this script thread keeps running under pause"
                               : "SixM native pause probe: SET_THIS_SCRIPT_CAN_BE_PAUSED unavailable");
        }
        {
            // Audit #27: once when the pause flags rise (leave_plan.hpp PauseLift), no longer every frame while set (a
            // call every frame fought the frontend moments that set them: the weapon and radio wheels, the HUD).
            const int paused = vh::invoke<int>(0x720E1FEEB8C2F549ull);  // _GET_PAUSE_STATE_FLAGS
            const bool read = returned();
            if (pauseLift.step(connected, read, paused)) {
                vh::invoke<void>(0xD74E21B50513F772ull, FALSE);  // SET_GAME_PAUSED
                if (!pauseLiftSaid) {
                    pauseLiftSaid = true;
                    char line[96];
                    std::snprintf(line, sizeof line, "SixM native pause page: pause flags 0x%X lifted once (SET_GAME_PAUSED 0)", paused);
                    logLine(line);
                }
            }
        }
        if (probe) {
            const int flags = vh::invoke<int>(0x720E1FEEB8C2F549ull);  // _GET_PAUSE_STATE_FLAGS
            if (returned() && flags != lastPauseFlags) {
                char line[96];
                std::snprintf(line, sizeof(line), "SixM native pause probe: pause flags 0x%X at %llu", flags, now);
                logLine(line);
                lastPauseFlags = flags;
            }
        }
        if (blink) {
            if (now >= nextBlink) {
                pause_page::Values v = pause_page::fromView(nullptr);
                v.v[pause_page::offline] = 0;
                v.v[pause_page::ready] = ++blinks & 1;
                show(v);
                char line[96];
                std::snprintf(line, sizeof(line), "SixM native pause probe: blink %d at %llu", blinks, now);
                logLine(line);
                nextBlink = now + 1000;
            }
            return true;
        }
        if (now >= nextConnectedCheck) {
            connected = frontendConnected();
            nextConnectedCheck = now + 500;
            if (joining && (connected || now - joinStarted > pause_page::joinTimeoutMs)) {
                joining = false;
                logLine(connected ? "SixM native Online menu: joined" : "SixM native Online menu: Play Online gave up waiting");
            }
            if (leaving && (!connected || now - leaveStarted > pause_page::leaveTimeoutMs)) leaving = false;
        }
        if (pending(pause_page::channel(pause_page::playOnlineChannel))) {
            // Once: not while connected or a request is outstanding (the row is disabled then too).
            if (!connected && !joining && requestPlayOnline()) {
                joining = true;
                joinStarted = now;
                logLine("SixM native Online menu: Play Online requested from the launcher");
            } else {
                logLine("SixM native Online menu: Play Online refused (connected, already joining, or no launcher profile)");
            }
        }
        if (pending(pause_page::channel(pause_page::leaveOnlineChannel))) {
            if (connected && !leaving && postFrontendAction(FrontendAction::leaveOnline)) {
                leaving = true;
                leaveStarted = now;
                logLine("SixM native Online menu: Leave Online sent");
            } else {
                logLine("SixM native Online menu: Leave Online refused (not connected or already leaving)");
            }
        }
        // Online menu rows that act through the server. A disabled row cannot post; check again anyway.
        for (const auto& a : pause_page::menuActions) {
            if (!pending(pause_page::channel(a.channel))) continue;
            const bool sent = connected && !leaving && postFrontendAction(a.action);
            char line[112];
            std::snprintf(line, sizeof(line), "SixM native Online menu: %.*s %s", static_cast<int>(a.channel.size()),
                          a.channel.data(), sent ? "sent" : "refused (no live admission)");
            logLine(line);
        }
        const bool voicePage = pending(pause_page::channel(pause_page::onlineSettingsChannel));
        if (voicePage | pending(pause_page::channel(pause_page::createCharacterChannel)) | pending(pause_page::channel(pause_page::myCharacterChannel))) {
            creatorWanted = connected && !leaving;
            creatorWantedAt = now;
            creatorPage = voicePage ? CreatorOpenRequest::voice : CreatorOpenRequest::creator;
            logLine(creatorWanted ? "SixM native Online menu: Character asked; the creator opens when the menu closes"
                                  : "SixM native Online menu: Character refused (no live admission)");
        }
        if (creatorWanted) {
            const int flags = vh::invoke<int>(0x720E1FEEB8C2F549ull);  // _GET_PAUSE_STATE_FLAGS: 0 once the menu is gone
            if (returned() && flags == 0) {
                if (!creatorOpenMade) creatorOpenMade = creatorOpen.open(GetCurrentProcessId(), true);
                CreatorOpenRequest r{1, GetCurrentProcessId(), now, ++creatorSerial, creatorPage};
                const bool sent = creatorOpenMade && creatorOpen.transfer(r, true);
                logLine(sent ? "SixM native Online menu: creator opening" : "SixM native Online menu: creator request could not be written");
                creatorWanted = false;
            } else if (now - creatorWantedAt > 60000) {
                creatorWanted = false;
                logLine("SixM native Online menu: Character dropped (the menu stayed open for a minute)");
            }
        }
        if (pending(pause_page::channel(pause_page::backChannel))) endVisit("SixM native pause page: Back");
        if (pending(pause_page::channel(pause_page::openChannel))) {
            endVisit("SixM native pause page: reselected");
            if (!attachment) attachment = api->attach();
            visit = attachment ? api->open(attachment) : 0;
            visitStarted = now;
            nextRead = 0;
            logLine(visit ? "SixM native pause page: Current Session opened" : "SixM native pause page: Current Session refused");
        }
        if (visit && now - visitStarted > pause_page::visitLeaseMs) endVisit("SixM native pause page: visit lease ended");
        if (!visit) {
            show(pause_page::fromView(nullptr));
            return false;
        }
        if (now >= nextRead) {
            SixmNativePageViewV1 view{};
            if (api->read(attachment, visit, &view)) show(pause_page::fromView(&view));
            else { show(pause_page::fromView(nullptr)); visit = 0; logLine("SixM native pause page: visit no longer valid"); }
            nextRead = now + pause_page::readIntervalMs;
        }
        return true;
    }
};

// SixM app on the game's own phone (docs/NATIVE_PHONE_APP.md, native_phone.hpp). Off unless the phone content is
// installed: Install-GameContent.ps1 writes Larp\mods\sixm-phone.on with the patched app screen and removes it without.
// Then this publishes ScriptDatastoreRoot.sixmPhone, pops the screen's SIXM_PHONE_* channels every frame the phone is up,
// and relays purchases to the network client (PhoneRequest / PhoneView, client/native_phone.hpp).
// Step 0 probe (Larp\mods\sixm-probe-phone.flag, test, no content needed): once a second it logs whether the
// player's phone is up, its state, whether the ped may use a phone, the pause flags, and the longest gap between two
// ticks of this script, so the log shows whether SixM keeps running while the phone is open.
class NativePhone {
    bool enabled{}, probe{}, created{}, failed{}, phoneUp{};
    int container{}, createTries{};
    std::vector<int> handles;
    std::vector<int32_t> shown;
    bool shownValid{};
    uint64_t nextCreate{}, nextProbe{}, nextPhoneCheck{}, lastTick{}, longestGap{}, serial{}, nextView{}, nextRefresh{};
    bool refreshDealerNext{true};
    phone::Model model;
    std::vector<std::pair<uint32_t, phone::Channel>> channels;
    larp::PhoneView view{};
    bool viewValid{};
    // The client owns these mailboxes. HeldChannel reuses a mapping across
    // polls and releases it on disconnect so a new client can claim the PID.
    larp::HeldChannel<larp::PhoneView> viewChannel;
    larp::HeldChannel<larp::PhoneRequest> requestChannel;
    static bool pending(uint32_t ch) {
        const bool p = vh::invoke<BOOL>(0x9C0D08DD9812A586ull, Hash(ch)) && returned();  // EVENTS_UI_IS_PENDING
        if (p) vh::invoke<void>(0x0B7137C67175DC96ull, Hash(ch));  // EVENTS_UI_POP_MESSAGE
        return p;
    }
#ifdef SIXM_HANDSET_LAB
    handset::Link lab;
    phone::LeaveKey leaveKey;
    bool marketDeafSaid{};
    // Escape, or the page's own Exit button. The typed letters never reach the game's Back key here.
    bool leavingMarket() {
        const bool open = phoneUp && model.page == phone::Page::market;
#ifdef SIXM_HOST_UI_LINK
        const bool held = marketKeys.escape();  // GetAsyncKeyState answers nothing while the page has the keyboard
#else
        const bool held = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
#endif
        const bool escape = leaveKey.update(open, handset::foreground(GetCurrentProcessId()) && held);
        auto w = open ? lab.open(GetCurrentProcessId()) : nullptr;
        if (!open) marketDeafSaid = false;
        else if (!w && !marketDeafSaid) {  // once for each time the page is opened
            marketDeafSaid = true;
            logLine("SixM phone: the market page's record cannot be opened: its Exit button is not heard, Escape leaves");
        }
        const auto asked = w ? InterlockedExchange64(&w->leave, 0) : 0;
        const bool exit = asked && asked == handset::load(w->visit);
        if (escape || exit) logLine(escape ? "SixM phone: the market page left with Escape" : "SixM phone: the market page left with its Exit button");
        return open && (escape || exit);
    }
#endif
    bool create() {
        const auto& names = phone::fieldNames();
        container = static_cast<int>(vh::invoke<Hash>(0x8717141B28246B54ull, static_cast<Any>(0),
                                                      Hash(phone::dataName(phone::containerName))));  // ADD_DATA_CONTAINER_FROM_PATH_BY_HASH
        if (!returned() || !container) return false;
        handles.assign(names.size(), 0);
        for (size_t i = 0; i < names.size(); ++i) {
            const Hash name = Hash(phone::dataName(names[i].name));
            handles[i] = static_cast<int>(names[i].isBool
                ? vh::invoke<Hash>(0xD1358F29436A2C51ull, container, name, FALSE)  // ADD_DATA_BOOL_BY_HASH
                : vh::invoke<Hash>(0x0BCAF521D9806AD8ull, container, name, 0));   // ADD_DATA_INT_BY_HASH
            if (!returned() || !handles[i]) return false;
        }
        return true;
    }
    void show(const std::vector<int32_t>& values) {
        const auto& names = phone::fieldNames();
        for (size_t i = 0; i < values.size() && i < handles.size(); ++i) {
            if (shownValid && values[i] == shown[i]) continue;
            if (names[i].isBool) vh::invoke<void>(0x6EFB988F547774B4ull, handles[i], values[i] ? TRUE : FALSE);  // WRITE_DATA_BOOL
            else vh::invoke<void>(0xC8994726CCA3C094ull, handles[i], values[i]);  // WRITE_DATA_INT
            if (!returned()) { failed = true; logLine("SixM phone: data store write unavailable; stopped"); return; }
        }
        shown = values;
        shownValid = true;
    }
    bool readView(uint64_t now) {
        if (now < nextView) return viewValid;
        nextView = now + 100;
        larp::PhoneView v{};
        const DWORD pid = GetCurrentProcessId();
        if (!viewChannel.read(pid, v)) {
            // A writer may hold the nonblocking mutex for a single poll.
            viewValid = viewValid && viewChannel.available(pid) && larp::phoneFresh(view.stamp, now);
            return viewValid;
        }
        const bool wasLive = viewValid;
        viewValid = v.version == 1 && v.pid == pid && v.connection && larp::phoneFresh(v.stamp, now);
        if (viewValid != wasLive) logLine(viewValid ? "SixM phone: online view connected" : "SixM phone: view expired");
        if (viewValid) {
            if (view.connection != v.connection) {
                model = {};
                nextRefresh = 0;
            }
            view = v;
        }
        return viewValid;
    }
    void ask(const phone::Ask& a, uint64_t now) {
        if (!a || !viewValid || model.busy(&view)) return;
        larp::PhoneRequest q{};
        q.pid = GetCurrentProcessId();
        q.connection = view.connection;
        if (!serial) serial = (uint64_t(GetCurrentProcessId()) << 32) ^ now;
        q.serial = ++serial;
        q.stamp = now;
        q.action = a.action;
        q.slot = a.slot;
        q.colour = a.colour;
        q.garage = a.garage;
        q.home = a.home;
        if (!requestChannel.write(q.pid, q)) {
            logLine("SixM phone: the network client is not listening");
            return;
        }
        if (a.action == larp::PhoneAction::refreshMarket || a.action == larp::PhoneAction::refreshDealer || a.action == larp::PhoneAction::refreshProperty) return;
        model.sent(q.serial);
        char line[128];
        std::snprintf(line, sizeof(line), "SixM phone: request %u slot %d colour %d garage %d home %d", unsigned(a.action),
                      a.slot, a.colour, a.garage, a.home);
        logLine(line);
    }
    void probeTick(uint64_t now) {
        const Ped ped = PLAYER::PLAYER_PED_ID();
        const BOOL active = playerUsingPhone(ped);
        const int state = vh::invoke<int>(0xA0567FFC02A30D36ull, ped);       // _GET_MOBILE_PHONE_STATE_FOR_PED
        const BOOL canUse = vh::invoke<BOOL>(0xC8FCA87ACD4A3FA2ull, ped);   // _CAN_PED_USE_MOBILE_PHONE
        const int paused = vh::invoke<int>(0x720E1FEEB8C2F549ull);           // _GET_PAUSE_STATE_FLAGS
        const uint32_t pedModel = static_cast<uint32_t>(vh::invoke<Hash>(0x6DEF2C9A2589560Cull, ped));  // GET_ENTITY_MODEL
        char line[224];
        std::snprintf(line, sizeof(line), "SixM phone probe: at %llu active %d state %d can_use %d pause 0x%X model 0x%08X "
                      "longest_tick_gap_ms %llu container %s", static_cast<unsigned long long>(now), active ? 1 : 0, state,
                      canUse ? 1 : 0, paused, pedModel, static_cast<unsigned long long>(longestGap), created ? "published" : "none");
        logLine(line);
        longestGap = 0;
    }
    // Probe only: what the phone's own script is sent (channel CELLPHONE), read without taking it, so the log shows
    // which message opens Contacts before the game acts on it (or that the game takes it first: then no line).
    uint64_t lastPeek[4]{};
    void peekPhone() {
        constexpr uint32_t kCellphone = 0xC44A10D7u;  // VISE phone-contacts-1.0.2.1: the Contacts rows and Call post here
        if (!vh::invoke<BOOL>(0x9C0D08DD9812A586ull, Hash(kCellphone)) || !returned()) return;  // EVENTS_UI_IS_PENDING
        alignas(16) uint64_t m[32]{};
        vh::invoke<void>(0x0D8086C86FDC8EFCull, Hash(kCellphone), reinterpret_cast<Any>(m));    // EVENTS_UI_PEEK_MESSAGE
        if (!returned() || std::memcmp(m, lastPeek, sizeof lastPeek) == 0) return;
        std::memcpy(lastPeek, m, sizeof lastPeek);
        char line[160];
        std::snprintf(line, sizeof line, "SixM phone probe: CELLPHONE message %016llX %016llX %016llX %016llX",
                      (unsigned long long)m[0], (unsigned long long)m[1], (unsigned long long)m[2], (unsigned long long)m[3]);
        logLine(line);
    }
public:
    bool marketOpen() const { return phoneUp && model.page == phone::Page::market; }
    void configure() {
        if (selfPath().empty()) return;
        enabled = ownFlag(L"sixm-phone.on");
        probe = ownFlag(L"sixm-probe-phone.flag");
        for (const auto& c : phone::channels()) channels.push_back({phone::channel(c.name), c});
        if (enabled) logLine("SixM phone: the SixM app is installed (sixm-phone.on)");
        if (probe) logLine("SixM phone probe: on (sixm-probe-phone.flag), one line a second");
    }
    // Every frame the loop runs. True while the phone is up, so the loop keeps running every frame.
    bool update(uint64_t now) {
        if (!enabled && !probe) return false;
        if (lastTick && now - lastTick > longestGap) longestGap = now - lastTick;
        lastTick = now;
        if (probe && now >= nextProbe) { nextProbe = now + 1000; probeTick(now); }
        if (probe) peekPhone();
        if (!enabled || failed) return false;
        if (!created) {
            if (now < nextCreate) return false;
            if (!create()) {
                if (container) vh::invoke<void>(0xFABE0D25F5166C72ull, Hash(container));  // _DATABINDING_REMOVE_DATA_ENTRY
                container = 0;
                nextCreate = now + 5000;
                if (++createTries >= 12) { failed = true; logLine("SixM phone: script data store unavailable"); }
                return false;
            }
            created = true;
            logLine("SixM phone: ScriptDatastoreRoot.sixmPhone published");
        }
        if (now >= nextPhoneCheck) {
            nextPhoneCheck = now + 250;
            const bool up = playerUsingPhone(PLAYER::PLAYER_PED_ID());
            if (phoneUp && !up) model.reset();  // put away: the next visit starts at the directory
            phoneUp = up;
        }
        const bool live = readView(now);
        phone::PressFrame presses{model.page};
        for (const auto& [hash, c] : channels)
            if (pending(hash)) presses.offer(c.press, c.index);
#ifdef SIXM_HANDSET_LAB
        if (leavingMarket()) presses.offer(phone::Press::back, 0);
#endif
        if (const auto selected = presses.resolved(); selected != phone::Press::none) {
            char line[96];
            std::snprintf(line, sizeof(line), "SixM phone: page %u action %u row %d", unsigned(model.page), unsigned(selected), presses.index);
            logLine(line);
            auto request=model.press(selected, presses.index, live ? &view : nullptr);
#ifdef SIXM_HANDSET_LAB
            // The website already refreshes its data. Do not poll the native quotes feed behind it.
            if(request.action!=larp::PhoneAction::refreshMarket)
#endif
                ask(request, now);
            nextRefresh = now + (model.page == phone::Page::market ? 20000 : 2500);
        }
        // While the phone is up, both sites' prices, money and ownership are asked again every 2.5 s, never over an
        // unanswered purchase (one request record: a refresh written over it would lose the purchase). SixM Realty can
        // be opened from the Real Estate tile without any press reaching this module.
        if (phoneUp && live && now >= nextRefresh && !model.busy(&view)
#ifdef SIXM_HANDSET_LAB
            && model.page!=phone::Page::market
#endif
        ) {
            phone::Ask refresh;
            if (model.page == phone::Page::market) refresh.action = larp::PhoneAction::refreshMarket;
            else refresh.action = refreshDealerNext ? larp::PhoneAction::refreshDealer : larp::PhoneAction::refreshProperty;
            refreshDealerNext = !refreshDealerNext;
            ask(refresh, now);
            nextRefresh = now + (model.page == phone::Page::market ? 20000 : 2500);
        }
#ifdef SIXM_HANDSET_LAB
        auto fields=model.values(live ? &view : nullptr,live);
        bool paint=false;
        static ULONGLONG started=0,opening=0;
        static bool active=false;
        const auto game=GetCurrentProcessId();
        const bool inMarket=phoneUp && live && model.page==phone::Page::market;
        const bool focused=inMarket && handset::foreground(game);
        if(!focused) opening=started=0;
        else if(!opening) opening=now;
        if(auto w=lab.open(game)) {
            // Focus controls presentation, not the authenticated visit. The
            // latter ends when the user leaves the market or loses the session.
            const bool selected=focused && handset::fresh(w->client) && handset::fresh(w->host);
#ifdef SIXM_HOST_UI_LINK
            InterlockedExchange(&w->overlayPid,selected ? LONG(uiLink.overlay_process()) : 0);
            InterlockedExchange64(&handsetLastActive,selected ? LONG64(GetTickCount64()) : 0);
#endif
            if(inMarket && !active) {
                InterlockedExchange64(&w->frame,0);
                InterlockedExchange64(&w->match,0);
                InterlockedIncrement64(&w->visit);
                opening=now;
                started=0;
            }
            if(selected && handset::fresh(w->frame,750)) {
                if(!started) started=now;
                paint=(now-started<2500 || handset::fresh(w->match));
            }
            if(inMarket) handset::mark(w->page);
            else InterlockedExchange64(&w->page,0);
            active=inMarket;
        }
        const bool waiting=inMarket && (!focused || (opening && now-opening<20000 && (!started || now-started<2500)));
        for(size_t i=0;i<fields.size();++i) {
            const auto& field=phone::fieldNames()[i].name;
            if(field=="surfaceReady") fields[i]=paint;
            if(field=="marketWait") fields[i]=!paint && waiting;
            if(field=="marketError") fields[i]=opening && !paint && !waiting;
        }
        show(fields);
#else
        show(model.values(live ? &view : nullptr, live));
#endif
        return phoneUp;
    }
};

// SixM Online: while this game is connected to a SixM server, no pause request (the frontend's apps, game states,
// scripts) pauses the world and no local system (focus ability, crash cinematic, scripts, frontend) slows it
// (live_pause.hpp). Logs to ViceHook.log as "SixM live pause: ...", with the world clock's measured speed.
class LivePause {
    live_pause::ImageMemory memory{nullptr};
    live_pause::Controller<live_pause::ImageMemory> controller;
    uint64_t nextConnectedCheck{};
    bool connected{}, haveBase{}, holdSaves{}, unloaded{};
public:
    LivePause() = default;
    LivePause(const LivePause &) = delete;
    LivePause &operator=(const LivePause &) = delete;
    // The module can stop while still connected (script reload): put the game's bytes back now, as if
    // the release delay had passed, so offline play pauses normally again.
    // Nothing at static destruction: at process exit the game's memory goes anyway, and ViceHook (its log, its threads) may
    // be gone; a plugin unload calls unload() from unregisterCallback first.
    ~LivePause() = default;
    /// Audit #27: the module going away (unregisterCallback) releases the patches as if the release delay had passed.
    /// The callback's fiber never returns, so ~LivePause of the one on its stack never ran and the patches stayed: the
    /// instance lives in livePauseInstance() now. Once per registration; update() does nothing after, until the module is
    /// registered again (reload()).
    void unload() {
        if (unloaded) return;
        unloaded = true;
        // Review fix: story saves stay held if the wallet still holds SixM's cash (an unloaded module cannot put it back).
        if (haveBase) controller.update(memory, false, GetTickCount64() + 24ull * 3600 * 1000, [](const char *line) { logLine(line); }, holdSaves);
    }
    /// 0.2.43 r3 review fix 8: the module registered again in the same game run (ViceHook re-registers a plugin without
    /// unloading the DLL): the live pause works again. unload() left the patches released (or only the saves held, which
    /// update() keeps or releases as before); the binding and the flag files are the same image's, so they stay.
    void reload() { unloaded = false; }
    /// `storyWalletHeld`: WalletHost::holdStorySaves (review fix: no story save keeps SixM's cash).
    void update(uint64_t now, bool storyWalletHeld) {
        if (unloaded) return;
        holdSaves = storyWalletHeld;
        if (!haveBase) {  // ViceHook finds the image before plugins load; wait for it rather than refuse
            void *base = getGameBase();
            if (!base) return;
            memory = live_pause::ImageMemory{base};
            haveBase = true;
            // Larp\mods\sixm-livepause-<menu|timescale|worldpause|slowmotion|saves>.off switches one group off (diagnosis);
            // the saves group is opt-in (final fix): on only with sixm-livepause-saves.on (and no .off). Without the
            // module's path nothing is known: every opt-in group stays off. Wide-character lookups (0.2.43 audit).
            const bool known = !selfPath().empty();
            auto has = [&](const char *flag, const wchar_t *ext) {
                return known && ownFlag(L"sixm-livepause-" + std::wstring(flag, flag + std::strlen(flag)) + ext);  // flags are ASCII
            };
            for (const char *flag : live_pause::flags) controller.configure(flag, has(flag, L".on"), has(flag, L".off"));
        }
        if (now >= nextConnectedCheck) {
            connected = frontendConnected();
            nextConnectedCheck = now + 500;
        }
        controller.update(memory, connected, now, [](const char *line) { logLine(line); }, holdSaves);
    }
    /// r3 review fix 4: the "saves" patches are on now (connected, or held after leaving); false when the group is off.
    bool savesHeld() const { return controller.savesHeld(); }
    bool menuOpen() { return haveBase && !unloaded && controller.menuOpen(memory); }
};

/// The one LivePause of this module (audit #27): static storage, so unregisterCallback and the DLL's static destruction
/// release its patches (one on the never-returning callback fiber's stack was never destroyed: ~LivePause never ran).
LivePause &livePauseInstance() {
    static LivePause instance;
    return instance;
}
bool liveSavesHeld() { return livePauseInstance().savesHeld(); }
bool gameMenuOpen() { return livePauseInstance().menuOpen(); }

// The game's minimap and compass, hidden while its pause menu is open in a session (menu_hud.hpp). Static storage like the
// live pause's: the game's table must not keep a holder of a module that is gone.
class MenuHud {
    struct Memory {
        bool read(uint64_t a, void *out, size_t n) const { return native_cash::peek(a, out, n); }
    };
    struct Calls {
        bool take(uint64_t f, uint32_t *holder, uint32_t context) {
            __try { reinterpret_cast<void(__fastcall *)(uint32_t *, uint32_t, uint8_t)>(f)(holder, context, 1); return true; }
            __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
        bool give(uint64_t f, uint32_t *holder) {
            __try { reinterpret_cast<void(__fastcall *)(uint32_t *)>(f)(holder); return true; }
            __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
    };
    menu_hud::Hold hold;
    Calls calls;
    uint64_t base{};
    bool looked{}, on{};

    static void say(menu_hud::Change c) {
        if (c != menu_hud::Change::none) logLine((std::string("SixM menu: ") + menu_hud::text(c)).c_str());
    }

public:
    /// Every pass. `menu`: gameMenuOpen(), which is false without a session.
    void update(bool menu) {
        if (menu && !looked) {
            looked = true;
            base = native_cash::buildBase(getGameBase());
            on = base && !ownFlag(L"sixm-menu-hud.off");
            if (!on) logLine(base ? "SixM menu: the minimap and compass stay over the menu (sixm-menu-hud.off)"
                                  : "SixM menu: the minimap and compass stay over the menu, this game is not the known build");
        }
        if (on) say(hold.step(Memory{}, calls, base, menu));
    }
    void unload() { say(hold.release(calls, base)); }
};
MenuHud &menuHudInstance() {
    static MenuHud instance;
    return instance;
}

// The phone's Contacts on a SixM body (phone_contacts.hpp). Static storage like the live pause's, so that
// unregisterCallback puts the game's script back.
class PhoneContacts {
    struct Memory {
        bool read(uint64_t a, void *out, size_t n) const { return native_cash::walk::look(a, out, n); }
        bool peek(uint64_t a, uint32_t &out) const { return native_cash::peek(a, &out, sizeof out); }
        bool region(uint64_t from, uint64_t &begin, uint64_t &end) const {
            MEMORY_BASIC_INFORMATION mi{};
            for (uint64_t a = from; VirtualQuery(reinterpret_cast<void *>(a), &mi, sizeof mi); a = end) {
                begin = reinterpret_cast<uint64_t>(mi.BaseAddress), end = begin + mi.RegionSize;
                if (mi.State == MEM_COMMIT && !(mi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) && (mi.Protect & 0xEE)) return true;
                if (end >= phone_contacts::heapEnd) return false;
            }
            return false;
        }
        // Script code: 4 bytes, or 8 aligned ones in a single write. The page's protection is put back.
        bool write(uint64_t a, const void *data, size_t n) const {
            if (!native_cash::walk::readable(a, n)) return false;
            void *at = reinterpret_cast<void *>(a);
            DWORD old = 0, ignored = 0;
            const bool open = native_cash::walk::writable(a, n);
            if (!open && !VirtualProtect(at, n, PAGE_READWRITE, &old)) return false;
            const bool ok = poke(at, data, n);
            if (!open) VirtualProtect(at, n, old, &ignored);
            return ok;
        }
        static bool poke(void *at, const void *data, size_t n) noexcept {
            __try {
                if (n == 8) *static_cast<volatile uint64_t *>(at) = *static_cast<const uint64_t *>(data);
                else std::memcpy(at, data, n);
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
    };
    static constexpr uint64_t characterHash = 0x6BB683FC651CCE47ull;  // GET_PLAYER_CHARACTER_HASH(player)
    phone_contacts::Contacts contacts;
    bool ready{}, silent{};

    void step(bool inSession, uint32_t character, uint64_t now) {
        const char *line = contacts.step(Memory{}, reinterpret_cast<uint64_t>(getGameBase()), inSession, character, now);
        if (!line) return;
        if (!contacts.off()) {
            logLine(("SixM phone: " + std::string(line)).c_str());
            return;
        }
        std::string text = "SixM phone: the Contacts fix is off: " + std::string(line) + "; the function:";
        char hex[4];
        for (size_t i = 0; i < phone_contacts::length; ++i) {
            std::snprintf(hex, sizeof hex, " %02x", contacts.seen()[i]);
            text += hex;
        }
        logLine(text.c_str());
    }

public:
    /// Every pass. `body`: the player's body is there; without it (a load, a respawn) a live session keeps what it has.
    void update(bool live, bool body, uint64_t now) {
        if (!getGameBase() || (live && !body) || !contacts.due(now)) return;
        if (!ready) {
            ready = true;
            if (ownFlag(L"sixm-phone-contacts.off")) {
                contacts.switchOff();
                logLine("SixM phone: the Contacts fix is switched off (sixm-phone-contacts.off)");
            } else if (nativeExists(characterHash) == FALSE) {
                contacts.switchOff();
                logLine("SixM phone: the Contacts fix is off, this game has no character call");
            }
            if (contacts.off()) return;
        }
        uint32_t character = 0;
        if (live) {
            character = static_cast<uint32_t>(vh::invoke<int>(characterHash, PLAYER::GET_PLAYER_INDEX()));
            if (!returned()) {
                if (!silent) logLine("SixM phone: the game did not say who the player is; the Contacts fix waits");
                silent = true;
                return;
            }
        }
        step(live, character, now);
    }
    bool safe() const { return contacts.safe(); }
    void unload() { step(false, 0, GetTickCount64()); }
};
PhoneContacts &phoneContactsInstance() {
    static PhoneContacts instance;
    return instance;
}

// Leaving SixM Online: the one routine that puts back what SixM changed (leave_plan.hpp, leave_host.inl).
#include "leave_host.inl"
#include "story_partner_host.inl"
#include "quit_host.inl"

// Stale drawing is hidden by the resident overlay renderer. This unloadable script
// module owns no game worker thread. A short-lived log drain holds its own
// module reference and never accesses the script or its registrations.

/// 0.2.43 teleport prewarm and no dead zone, every frame after the population hosts: the teleport curtain (dark from the
/// frame the player's position jumps until the destination's ground and the server's people and cars there are in, at
/// most 6 s; teleport_curtain.hpp) and, every 10 s, the census line: the server's people and cars live within 0-40,
/// 40-80 and 80+ m of the player, the ones still being created, and the releases of shown ones within 80 m (NEAR, never
/// meant to happen). Returns whether it drew.
static bool populationView(const CharacterCapture &capture, const NpcHost &npcs, const TrafficHost &cars, SharedSpawn &spawn,
                           const NativePresenter &presenter, const CreatorHost &creator, const OutfitHost &outfits, const PieceHost &pieces) {
    namespace cu = sixm::larp::curtain;
    const auto now = GetTickCount64();
    cu::Input in{};
    in.now = now;
    in.available = capture.available && capture.last.valid() && !arenaGate.moved(now);  // an arena moves the player by itself
    unsigned peds[3] = {}, carBands[3] = {}, pedsPending = 0, carsPending = 0;
    if (in.available) {
        in.x = float(capture.record.x), in.y = float(capture.record.y), in.z = float(capture.record.z);
        unsigned pedsNear = 0, carsNear = 0;  // live within readyRadiusM: the place left behind is still in the bands for a moment
        npcs.census(peds, pedsPending, cu::readyRadiusM, &pedsNear);
        cars.census(carBands, carsPending, cu::readyRadiusM, &carsNear);
        in.population = npcs.hasRecord() || cars.hasRecord();
        in.parkingSession = cars.parkingSession();
        const bool lot = cars.sharedLot();
        in.parkingArrival = carsPending && lot;
        in.parkingReady = lot && (!carsPending || cu::mostlyThere(carsNear, carsPending));
        in.parkingSurvey = in.parkingSession && !lot && npcs.surveyedLot(in.parkingSession, now);
        // Only what this game will create: its 32 people and 32 car slots (npc_roles.hpp maxSlots, traffic_roles.hpp maxCars).
        const unsigned pedsLive = peds[0] + peds[1] + peds[2], carsLive = carBands[0] + carBands[1] + carBands[2];
        in.pending = std::min(pedsPending, pedsLive < 32 ? 32 - pedsLive : 0u) + std::min(carsPending, carsLive < 32 ? 32 - carsLive : 0u);
        in.live = pedsNear + carsNear;
        in.place = spawn.place.look(now, in.x, in.y, in.z);
        in.dark = deathCurtain.held();
        in.doorFading = presenter.doorFading();
        if (teleportCurtain.held() || in.place.on) {
            const auto *rec = presenter.liveRecord();
            in.admitted = rec && rec->worldAdmitted;
            in.homeDoor = presenter.atHomeDoor(in.x, in.y, in.z);
            in.dress = !in.admitted || !rec->lookRevision ? cu::Dress::unknown
                       : creator.lookPending(*rec) || !outfits.playerSettled(*rec) || !pieces.playerSettled(*rec) ? cu::Dress::waiting
                                                                                                                  : cu::Dress::done;
        }
        if (teleportCurtain.held() || in.place.on || in.parkingSurvey) {  // only while preparing a destination
            const BOOL loaded = ENTITY::HAS_COLLISION_LOADED_AROUND_ENTITY(capture.last);
            in.collisionLoaded = !returned() || loaded;  // a call that does not return never holds the screen
            const int interior = INTERIOR::GET_INTERIOR_FROM_ENTITY(capture.last);
            in.interior = returned() && interior != 0;
        }
    }
    const float dark = teleportCurtain.step(in);
    if (teleportCurtain.began()) {
        char line[160];
        std::snprintf(line, sizeof line, "SixM teleport curtain: dark (at %.0f, %.0f; population %s; %s)", in.x, in.y,
                      in.population ? "on" : "off",
                      !teleportCurtain.placed() ? "a teleport or the first lot" : teleportCurtain.joining() ? "joining" : "the server's place");
        logLine(line);
    }
    if (teleportCurtain.arrived()) {
        char line[160];
        std::snprintf(line, sizeof line, "SixM teleport curtain: the player is at the place (%.0f, %.0f)", in.x, in.y);
        logLine(line);
    }
    if (teleportCurtain.ended()) {
        char line[300];
        std::snprintf(line, sizeof line, "SixM teleport curtain: clear after %llu ms (%s; %llu of them before the player was at the place): ground %s, clothes %s, people live %u/%u/%u, cars live %u/%u/%u, being created %u",
                      (unsigned long long)teleportCurtain.heldMs(), cu::text(teleportCurtain.why()),
                      (unsigned long long)teleportCurtain.placeMs(), in.collisionLoaded ? "loaded" : "loading",
                      in.dress == cu::Dress::done ? "on" : in.dress == cu::Dress::waiting ? "still changing" : "unknown", peds[0], peds[1], peds[2], carBands[0],
                      carBands[1], carBands[2], in.pending);
        logLine(line);
    }
    static uint64_t nextCensus = 0;
    if (in.available && in.population && now >= nextCensus) {
        nextCensus = now + 10000;
        char line[260];
        std::snprintf(line, sizeof line,
                      "SixM population census peds 0-40=%u 40-80=%u 80+=%u creating=%u cars 0-40=%u 40-80=%u 80+=%u creating=%u near_releases=%u",
                      peds[0], peds[1], peds[2], pedsPending, carBands[0], carBands[1], carBands[2], carsPending,
                      npcs.nearReleases() + cars.nearReleases());
        logLine(line);
    }
    if (dark <= 0.f) return false;
    drawRect(0, 0, 1, 1, 0x00000000u | unsigned(std::clamp(dark, 0.f, 1.f) * 255));
    return true;
}

/// After populationView: the screen stays black from the game's own black after a death until the server's place
/// (death_screen.hpp). Returns whether it drew.
static bool deathView(const PresentationRecord *r, bool placing, uint64_t placedAt) {
    namespace ds = sixm::larp::death;
    const auto yes = [](BOOL v) { return returned() && (uint32_t(v) & 0xFF) != 0; };
    ds::Input in{};
    in.now = GetTickCount64();
    in.live = r != nullptr;
    if (r) {
        in.downedMode = r->combatFlags & PresentationRecord::downedMode;
        in.deathStamp = r->deathStamp;
        in.places = placing || (r->combatFlags & PresentationRecord::respawnPlaced);
    }
    const Ped me = PLAYER::PLAYER_PED_ID();
    in.dead = !returned() || !me.valid() || yes(ENTITY::IS_ENTITY_DEAD(me));  // no body yet: not alive either
    in.black = yes(CAM::IS_SCREEN_FADED_OUT());
    in.placedAt = placedAt;
    in.teleport = curtainHeldNow();
    const float dark = deathCurtain.step(in);
    if (deathCurtain.began()) logLine("SixM death curtain: dark until the server's place");
    if (deathCurtain.ended() != ds::Curtain::End::none) {
        char line[120];
        std::snprintf(line, sizeof line, "SixM death curtain: ends after %llu ms (%s%s)", (unsigned long long)deathCurtain.heldMs(), ds::text(deathCurtain.ended()),
                      deathCurtain.again() ? "; a second death inside it" : "");
        logLine(line);
    }
    if (dark > 0.f) drawRect(0, 0, 1, 1, unsigned(dark * 255));
    // The black lasts up to 15 s when home is far away: a small line says that it goes on (also under the teleport curtain
    // that takes over), so nobody takes it for a hang.
    static uint64_t waitFrom = 0;
    if (deathCurtain.began()) waitFrom = in.now;
    const bool waiting = waitFrom && in.live && (dark >= 1.f || in.teleport);
    if (!waiting) waitFrom = 0;
    else if (in.now - waitFrom >= 1500) {
        char line[128];
        std::snprintf(line, sizeof line, "%s%s", words::word(words::deathRespawn), (in.now - waitFrom) / 1000 % 2 ? "." : "..");
        boxes::looseLine(line, 0.5f, 0.92f, 0xB0B0B0u);
    }
    return dark > 0.f || waiting;
}

void callback() {
    nativeLockRepair().passStart();  // what the thread holds before the module's first native is kept
#ifdef SIXM_HOST_UI_LINK
    if (!uiKeys && uiLink.open(GetCurrentProcessId(), mui::HostInputLink::Role::host)) {
        keyboardHandlerRegister(uiKeyHandler);
        keyTapsRun = true;
        keyTapsThread = CreateThread(nullptr, 0, sampleKeyTaps, nullptr, 0, nullptr);
        uiKeys = true;
    }
#endif
    RemoteReservations remotes;
    remotes.tagBody = [](const RemoteReservations &r, uint64_t entity) { return replicaPeds.resolve(r, entity); };  // 0.2.44 tags
    NpcHost npcs;  // shared pedestrians (npc_host.inl)
    npcHost = &npcs;
    TrafficHost cars;  // shared traffic and parked cars (traffic_host.inl)
    trafficHost = &cars;
    npcs.setPlayers([&remotes](const std::function<void(const Vector3 &)> &f) { remotes.forEachRemote([&](const auto &, const Vector3 &at) { f(at); }); });
    npcs.setCarLookup([&cars](uint32_t link) { return cars.carHandle(link); });  // 0.2.43 police officers ride in police cars
    AmbientSweep ambientSweep;  // 0.2.43 fix 2: only the server's entities near the player, and the census line
    OwnedVehicles vehicles;
    CarPartsHost carParts;  // crash guard: parts changed on a car that is not drawn (car_parts_host.inl)
    CharacterCapture capture;
    SharedSpawn spawn;
    NativePresenter presenter;
    CreatorHost creator;
    StoryPartnerHost partner;  // the story's other protagonist stays out of a session (story_partner_host.inl)
    FocusBlock focusBlock;
    EmptyHands emptyHands;
    SocialHost social;
    CombatHost combat;
    WeaponHost weapons;
    PlayerStateHost states;  // 0.2.44 player states (player_state_host.inl)
    PlayerContactHost contacts;  // 0.2.43 fix: contact between players (player_contact_host.inl)
    RobberyHost robbery;  // 0.2.43 shared robberies (robbery_host.inl)
    RobberyWorldHost robberyWorld;  // 0.2.43 shared robbery world state (robbery_world_host.inl)
    DispatchHost dispatch;  // shared world v1: crew dispatch (dispatch_host.inl)
    OpenPlacesHost openPlaces;
    WalletHost wallet;
    GolfHost golf;  // SixM Online minigolf (golf_host.inl)
    PoolHost pool;
    FurnitureHost furniture;  // SixM Online furniture (furniture_host.inl)
    const auto houseHost = std::make_unique<HouseHost>();  // SixM Builder (house_host.inl); its records are too big for this stack
    HouseHost &houses = *houseHost;
    InteractHost interact;    // 0.2.46 msix.interact (interact_host.inl)
    interactHost = &interact;
    StreamProbeHost streamProbe;  // server-sent content probes (stream_probe_host.inl): only with a request file
#ifdef SIXM_ANIM_TEST
    AnimTestHost animTest;        // clips on the player's own character (scripted_anim_host.inl)
#endif
    HeroPoseHost heroPoses;       // hero_pose_host.inl
    PowersHost powers{heroPoses};  // powers_host.inl: nothing without the server's grant
#ifdef SIXM_ANIM_TEST
    HeroPoseTest heroTest;        // sixm-hero-test.txt
#endif
    PowerMovesHost powerMoves;    // power_moves_host.inl
    const auto arenas = std::make_unique<ArenaHost>();  // arena_host.inl
    arenaHost = arenas.get();
    PowerBeamHost powerBeams;     // power_beam_host.inl
    const auto hexHost = std::make_unique<HexHost>();  // hex_host.inl
    HexHost &hexes = *hexHost;
    BodyHost bodies;
    OutfitHost outfits;
    npcs.setDressedCheck([&outfits](uint64_t entity, const Ped &ped) { return outfits.npcDressed(entity, ped); });  // 0.2.43 smooth replicas
    PieceHost pieces;
    PlayerActionsHost actions;  // player_actions_host.inl
    PlayerOrdersHost playerOrders;  // player_orders_host.inl
    NativePausePage pausePage;
    pausePage.configure();
    NativePhone nativePhone;  // SixM app on the game's phone (off unless its content is installed)
    nativePhone.configure();
    PhoneContacts &phoneContacts = phoneContactsInstance();
    phone::ContactsNotice contactsNotice;
    LivePause &livePause = livePauseInstance();
    LeaveHost leaving;  // leaving SixM Online: one routine for every way out (leave_host.inl)
    QuitHost quitting;  // F8 Leave and Quit Game, after the routine (quit_host.inl)
    // Larp\mods\sixm-trace.flag, looked for every 5 s: a trial can create it with the game already running.
    ULONGLONG nextTraceCheck = 0;
    bool traceAnnounced = false;
    auto checkTrace = [&](ULONGLONG now) {
        if (now < nextTraceCheck || !selfModule) return;
        nextTraceCheck = now + 5000;
        const bool on = ownFlag(L"sixm-trace.flag");
        if (on == traceEvidence && traceAnnounced) return;
        traceEvidence = on;
        traceAnnounced = true;
        logLine(on ? "SixM trace: per-tick remote evidence (sixm-trace.flag)"
                   : "SixM trace: remote evidence every 2 s per player; SixM perf every 10 s");
    };
    unsigned long long tick = 0;
    DrawTally drawTally;
    char perfLine[1024];
    auto reportCost = [&] {
        const auto now = perf::qpc();
        if (!frameCost.due(now)) return;
        frameCost.report(now, perfLine, sizeof perfLine);
        const auto used = std::strlen(perfLine);
        std::snprintf(perfLine + used, sizeof perfLine - used,
                      " log_dropped=%u log_slow=%u log_submit_failed=%u",
                      diagnostics.dropped(), diagnostics.slowWrites(), diagnostics.submitFailures());
        logLine(perfLine);
    };
    for (;;) {
        const auto frameStart=GetTickCount64();
        if (streamSeam) streamSeam->tick();
        const auto build = getGameVersion();
        if (build == 1794606036) streamProbe.tick(frameStart);
        const auto frame = build == 1794606036 ? MISC::GET_FRAME_COUNT() : 0;
        const auto status = build == 1794606036 ? nativeLastCallStatus() : VHCallStatus::NoResult;
        ++tick;
        static ULONGLONG nextCallbackLog = 0;  // every 5 s, not every tick (see character_sample); formatted only then
        if (frameStart >= nextCallbackLog) {
            nextCallbackLog = frameStart + 5000;
            char line[256];
            std::snprintf(line, sizeof(line),
                "SixM callback pid=%lu tid=%lu tick=%llu time_ms=%llu build=%u frame=%d status=%u local_observe=unsupported",
                GetCurrentProcessId(), GetCurrentThreadId(), tick, GetTickCount64(), build, frame,
                static_cast<unsigned>(status));
            logLine(line);
        }
        checkTrace(frameStart);
#ifdef SIXM_ANIM_TEST
        if (build == 1794606036)
            animTest.tick(frameStart, [](const Ped &me) {
                const bool dead = ScriptedAnimNatives::yes(ENTITY::IS_ENTITY_DEAD(me)) || !returned();
                return !dead && ScriptedAnimNatives::yes(PED::IS_PED_ON_FOOT(me)) && returned();
            });
#endif
        HeldChannels::sweep();  // let go of the client's mailboxes it closed (observation_channel.hpp)
        // PvP protection (0.2.43): before the capture reads the health the client reports to the server.
        { perf::Timed t(frameCost, perf::presenter); combat.pvpGuard(capture, remotes, presenter.liveRecord()); }
        { perf::Timed t(frameCost, perf::capture); capture.update(frame, status == VHCallStatus::Returned); }
        { perf::Timed t(frameCost, perf::spawn); spawn.update(capture); }
        {   // world_settled.hpp: before every host that may ask the game for objects around the player
            settled::Moment m{};
            m.body = capture.available && capture.last.valid();
            if (m.body) {
                m.ped = capture.last.a ^ (capture.last.b * 0x9E3779B97F4A7C15ull);
                m.x = float(capture.record.x), m.y = float(capture.record.y), m.z = float(capture.record.z);
                const BOOL dead = ENTITY::IS_ENTITY_DEAD(capture.last);
                m.dead = !returned() || (uint32_t(dead) & 0xFF) != 0;
            }
            m.placing = spawn.busy();
            m.curtain = teleportCurtain.phase() != sixm::larp::curtain::Phase::idle;
            static settled::Why said = settled::Why::settled;
            static bool wasSettled = false;
            worldSettled().frame(m, GetTickCount64());
            const bool now = worldSettled().settled(GetTickCount64());
            if (now != wasSettled || (!now && worldSettled().why() != said)) {  // one line per change
                wasSettled = now;
                said = worldSettled().why();
                logLine(now ? "SixM world settled: objects around the player may be looked for"
                            : (std::string("SixM world not settled (") + settled::text(said) + "): objects are not looked for until 5 s after it").c_str());
            }
        }
        { perf::Timed t(frameCost, perf::vehicles); vehicles.update(capture,remotes); }
        { perf::Timed t(frameCost, perf::remotes); remotes.update(capture); }
        { perf::Timed t(frameCost, perf::presenter); presenter.update(capture); }
        // Leaving SixM Online: right after the presenter decided live or not, before any host writes the wallet this tick.
        { perf::Timed t(frameCost, perf::presenter); leaving.update(capture, presenter, creator, wallet, combat, remotes, npcs, cars); }
        quitting.update(leaving.live(), leaving.restoring(), leaving.holds());
        { perf::Timed t(frameCost, perf::presenter); actions.update(capture, presenter.liveRecord()); landing.step(capture, GetTickCount64()); }
        { perf::Timed t(frameCost, perf::presenter); creator.update(capture, presenter.liveRecord(), spawn.busy()); }
        partner.update(presenter.liveRecord() != nullptr, capture, creator.hiddenStory());
        {
            const bool dead = capture.available && (uint32_t(PED::IS_PED_DEAD_OR_DYING(capture.last, TRUE)) & 0xFF) != 0;
            emptyHands.update(presenter.liveRecord() != nullptr, dead, capture.available && !spawn.busy() && !arenaGate.inside, capture.last, GetTickCount64());
        }
        { perf::Timed t(frameCost, perf::remotes); social.update(capture, remotes); }
        {
            perf::Timed t(frameCost, perf::remotes);
            const auto *order = presenter.liveRecord();
            playerOrders.update(capture, remotes, vehicles, order);
            loadoutsNow.live = order != nullptr;
            ownBodyNow = creator.hiddenStory().valid();
            if (order) loadoutsNow.session = order->session, loadoutsNow.list = order->loadouts;
            if (const auto line = playerOrders.takeSay(); !line.empty()) presenter.say(line.c_str());
        }
        { perf::Timed t(frameCost, perf::presenter); combat.update(capture, remotes, presenter.liveRecord()); }
        { perf::Timed t(frameCost, perf::remotes); weapons.update(capture, remotes); }
        { perf::Timed t(frameCost, perf::remotes); states.update(capture, remotes, presenter.heldDown()); }
        { perf::Timed t(frameCost, perf::remotes); contacts.update(capture, remotes, presenter.liveRecord()); }
        { perf::Timed t(frameCost, perf::remotes); robbery.update(capture); }
        { perf::Timed t(frameCost, perf::remotes); robberyWorld.update(capture, remotes); }  // 0.2.43
        { perf::Timed t(frameCost, perf::remotes); dispatch.update(capture, remotes); }
        { perf::Timed t(frameCost, perf::presenter); wallet.update(capture, creator, presenter.liveRecord(), robbery.robbingHere()); }
        { perf::Timed t(frameCost, perf::presenter); golf.update(capture); }
        { perf::Timed t(frameCost, perf::presenter); pool.update(capture); }
        { perf::Timed t(frameCost, perf::presenter); furniture.update(capture); }
        { perf::Timed t(frameCost, perf::houses); houses.update(capture); }
        { perf::Timed t(frameCost, perf::presenter); bodies.update(presenter.liveRecord(), remotes, creator); }
        { perf::Timed t(frameCost, perf::presenter); outfits.update(presenter.liveRecord(), remotes, creator, weapons.combatView(capture)); }
        const bool noPeds = (presenter.serverRules() & rules::noAmbientPeds) != 0, noCars = (presenter.serverRules() & rules::noAmbientVehicles) != 0;
        npcs.setCopsOff((presenter.serverRules() & (rules::noDispatch | rules::noAmbientPeds)) != 0);
        ambientSweep.setKeepOut(presenter.liveRecord() ? &presenter.liveRecord()->keepOut : nullptr);
        { perf::Timed t(frameCost, perf::world); ambientSweep.update(capture, npcs.strict() || noPeds, cars.movingStrict() || noCars, cars.parkingStrict() || noCars, npcs.livePeds(), cars.liveCars(), npcs.serverPolice(), teleportCurtain.phase() == sixm::larp::curtain::Phase::holding && cars.sharedLot(), cars.parkingSession() != 0); }
        { perf::Timed t(frameCost, perf::presenter); pieces.update(presenter.liveRecord(), remotes, creator, outfits); }
#ifdef SIXM_HOST_UI_LINK
        const HWND foreground = GetForegroundWindow();
        DWORD windowPid{};
        GetWindowThreadProcessId(foreground, &windowPid);
        if (windowPid == GetCurrentProcessId()) uiLink.set_window(foreground);
        uiLink.set_world(capture.interval, capture.available);
#endif
        const auto next=capture.pairWasEnabled && capture.until ? frameStart+50 : GetTickCount64()+(capture.until ? 250 : 1000);
        do {
            frameCost.frame(perf::qpc());
#ifdef SIXM_HOST_UI_LINK
            uiMissedTaps();  // keys pressed and let go between two ticks
#endif
            readContextKey();  // one reading of E for every prompt this frame
            { perf::Timed t(frameCost, perf::log); diagnostics.pump(::logLine); }
            reportCost();
            bool densityFrame, guideFrame, presentFrame, pageFrame, labelFrame, heatFrame, golfFrame, carFrame, motionFrame;
            { perf::Timed t(frameCost, perf::capture); motionFrame = capture.frame(); }  // smooth sync B: the local player
            observeAmbientPressure(capture);
            { perf::Timed t(frameCost, perf::cars); carFrame = vehicles.frame(); }  // other players' cars, every frame
            bool pedFrame;
            { perf::Timed t(frameCost, perf::peds); powers.begin(capture); }  // which replicas a power moves
            { perf::Timed t(frameCost, perf::peds); pedFrame = remotes.frame(capture); }  // other players, every frame
            bool npcFrame;
            { perf::Timed t(frameCost, perf::peds); npcFrame = npcs.frame(capture); }  // shared pedestrians, every frame
            { perf::Timed t(frameCost, perf::cars); npcFrame = cars.frame(capture, remotes, vehicles) || npcFrame; }  // shared traffic, every frame
            { perf::Timed t(frameCost, perf::cars); carParts.frame(vehicles, cars); }
            { perf::Timed t(frameCost, perf::draw); if (populationView(capture, npcs, cars, spawn, presenter, creator, outfits, pieces)) npcFrame = true; }  // teleport curtain, census
            if (deathView(presenter.liveRecord(), spawn.placingFar(), spawn.placedAt)) npcFrame = true;
            promptBoard.hidden = promptsHiddenNow(spawn.busy(), presenter.heldDown(), presenter.liveRecord());
            { perf::Timed t(frameCost, perf::world); densityFrame = remotes.applyWorld(capture); }
            { perf::Timed t(frameCost, perf::world); npcFrame = npcs.applyGate(capture, remotes.pedDensity(), ambientSweep.atSite()) || npcFrame; }  // population gate
            { perf::Timed t(frameCost, perf::world); npcFrame = cars.applyGate(remotes.trafficDensity()) || npcFrame; }  // traffic gate
            bool pageOpen = menuOpenNow(GetTickCount64());
#ifdef SIXM_HOST_UI_LINK
            pageOpen = pageOpen || (uiLink.overlay_process() && (uiLink.host_block_flags() & mui::kHostBlockKeyboard));
#endif
#ifdef SIXM_HANDSET_LAB
            pageOpen = pageOpen || nativePhone.marketOpen();
#endif
            { perf::Timed t(frameCost, perf::world); npcFrame = presenter.applyServerRules(capture, ambientSweep.atSite(), pageOpen || powerGate.inUse(GetTickCount64()), GetTickCount64()) || npcFrame; }  // [client.world]
            if (spawn.holdParking(capture)) {
                VEHICLE::SET_PARKED_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(0.f);
                npcFrame = true;
            }
            { perf::Timed t(frameCost, perf::guide); guideFrame = spawn.drawGuide(capture); }
            { perf::Timed t(frameCost, perf::draw); presentFrame = presenter.draw(capture); }
            { perf::Timed t(frameCost, perf::draw); presentFrame = presenter.filterMap(pageOpen || chatBox.isOpen()) || presentFrame; }
            { perf::Timed t(frameCost, perf::draw); presenter.listMap(capture); }
            { perf::Timed t(frameCost, perf::draw); presenter.keepMinimap(capture, creator.active()); }
            { perf::Timed t(frameCost, perf::draw); presenter.noteFirstPerson(capture); }
            bool revealFrame;
            { perf::Timed t(frameCost, perf::world); revealFrame = presenter.revealPauseMap(capture); }
            { perf::Timed t(frameCost, perf::draw); golfFrame = golf.frame(capture, chatBox.isOpen()); }
            { perf::Timed t(frameCost, perf::page); pageFrame = pausePage.update(GetTickCount64()); }
            { perf::Timed t(frameCost, perf::page); pageFrame = nativePhone.update(GetTickCount64()) || pageFrame; }
            { perf::Timed t(frameCost, perf::page); phoneContacts.update(presenter.liveRecord(), capture.available, GetTickCount64()); }
            if (!phoneContacts.safe() && contactsNotice.poll(presenter.liveRecord() && capture.available, GetTickCount64())) {
                Ped made{}, story{};
                const bool ownBody = creator.madeBody(made, story) && made == capture.last;
                if (contactsNotice.show(ownBody, ownBody && playerUsingPhone(capture.last))) {
                    presenter.say("Don't open ~y~Contacts~s~ on the phone: it closes the game for online characters");
                    logLine("SixM phone: Contacts warning shown (the player is on a SixM body)");
                }
            }
            { perf::Timed t(frameCost, perf::labels); labelFrame = remotes.drawLabels(capture); }
            { perf::Timed t(frameCost, perf::heat); heatFrame = presenter.stepHeat(); }
            emptyHands.frame();
            if (presenter.liveRecord() && capture.available && capture.last.valid()) focusBlock.frame(capture.last, GetTickCount64());
            { perf::Timed t(frameCost, perf::draw); heatFrame = social.draw() || heatFrame; }  // the drunk haze
            bool combatFrame, placesFrame;
            { perf::Timed t(frameCost, perf::remotes); combatFrame = combat.frame(capture, remotes, presenter.liveRecord()); }
            { perf::Timed t(frameCost, perf::remotes); combatFrame = weapons.frame(capture, remotes) || combatFrame; }  // 0.2.43
            { perf::Timed t(frameCost, perf::world); placesFrame = openPlaces.frame(capture, presenter.liveRecord()); }
            { perf::Timed t(frameCost, perf::page); livePause.update(GetTickCount64(), wallet.holdStorySaves() || leaving.holdSaves()); }
            { perf::Timed t(frameCost, perf::page); menuHudInstance().update(gameMenuOpen()); }
            bool poolFrame, actionsFrame, furnitureFrame;
            {
                perf::Timed t(frameCost, perf::draw);
                bool poolKeysBlocked = chatBox.isOpen() || presenter.heldDown();
#ifdef SIXM_HOST_UI_LINK
                poolKeysBlocked = poolKeysBlocked || (uiLink.host_block_flags() & (mui::kHostBlockPadNavigation | phonePanelPadAll)) != 0;
#endif
                vehicles.entryFrame(poolKeysBlocked || promptBoard.hidden || interact.offers('G'), cars.passengerCar(), cars);  // 0.2.43 fix: F / G gets into another player's car (vehicle_host.inl)
#ifdef VH_REMOTE_VEHICLE_VERSION
                HoverHost::Screen bikeView;  // the chat leaves the bike its camera; everything else takes it
                bikeView.dark = promptBoard.dark || spawn.busy();
                bikeView.away = pageFrame || promptBoard.hidden || presenter.heldDown() || creator.active() || gameMenuOpen() || menuOpenNow(GetTickCount64());
#ifdef SIXM_HOST_UI_LINK
                bikeView.away = bikeView.away || (!chatBox.isOpen() && !chatBox.closing() && (uiLink.host_block_flags() & mui::kHostBlockKeyboard) != 0);
#endif
                carFrame = vehicles.flightFrame(poolKeysBlocked || pageFrame, bikeView) || carFrame;
                carFrame = vehicles.hoverScene(pageFrame || promptBoard.hidden, cars) || carFrame;  // Skyhook: rockets, looks, HUD
#endif
                poolFrame = pool.draw(capture, poolKeysBlocked || promptBoard.hidden);
                bool furnitureBlocked = poolKeysBlocked || promptBoard.hidden || chatBox.closing() || pageFrame || creator.active();
#ifdef SIXM_HOST_UI_LINK
                furnitureBlocked = furnitureBlocked || (uiLink.host_block_flags() & mui::kHostBlockKeyboard) != 0;
#endif
                furnitureFrame = furniture.frame(capture, furnitureBlocked);
                { perf::Timed h(frameCost, perf::houses); furnitureFrame = houses.frame(capture, furnitureBlocked || poolHoldsContextKey) || furnitureFrame; }
                bool interactBlocked = furnitureBlocked || menuOpenNow(GetTickCount64()) || poolHoldsContextKey || playerUsingPhone(capture.last), padBlock = false;
                bool clipBusy = presenter.heldDown() || creator.active();
#ifdef SIXM_ANIM_TEST
                clipBusy = clipBusy || animTest.player.busy();
#endif
                furnitureFrame = interact.frame(capture, remotes, npcs, interactBlocked, furnitureKeyboardActive(), clipBusy,
                                                padBlock) || furnitureFrame;
                if (padBlock) blockGameInput(VH_BLOCK_PAD_NAV);
                PowerBlock powerBlock;
                powerBlock.dark = promptBoard.dark || spawn.busy();
                powerBlock.typing = furnitureBlocked && !promptBoard.hidden && !presenter.heldDown();
                powerBlock.by = chatBox.isOpen() || chatBox.closing() ? "the chat is open" : presenter.heldDown() ? "the player is down" : powerBlock.dark ? "the screen is dark" :
                                promptBoard.hidden ? "the player is not ready" : creator.active() ? "the creator is open" : furnitureBlocked ? "a page has the keyboard" :
                                poolHoldsContextKey ? "pool has the keys" : playerUsingPhone(capture.last) ? "the phone is out" : interactBlocked ? "a menu is open" : nullptr;
                furnitureFrame = powers.frame(capture, remotes, powerBlock) || furnitureFrame;
                StrongCars strong{cars, vehicles};
                PowerBlock handsBlock = powerBlock;  // while the power wheel is open the mouse and the numbers are its
                if (!handsBlock && hexes.wheelOpen()) handsBlock.by = "the power wheel is open", handsBlock.typing = true;
                furnitureFrame = powerMoves.frame(capture, remotes, npcs, strong, powers, handsBlock) || furnitureFrame;
                for (const auto &b : powerMoves.takeBurns()) powerBeams.burns(b.entity, b.until, GetTickCount64(), b.person);
                furnitureFrame = powerBeams.frame(capture, remotes, npcs, strong, powers, handsBlock) || furnitureFrame;
                furnitureFrame = hexes.frame(capture, remotes, npcs, strong, powers, powerMoves, *arenas, powerBlock) || furnitureFrame;
                {
                    perf::Timed h(frameCost, perf::houses);
                    const bool arenaKeys = interactBlocked || presenter.heldDown() || interact.offers('T') || interact.offers('B');
                    furnitureFrame = arenas->frame(capture, remotes, vehicles, presenter.liveRecord() != nullptr, leaving.restoring(), arenaKeys,
                                                   promptBoard.dark || spawn.busy() || creator.active() || gameMenuOpen()) || furnitureFrame;
                }
                powers.motions(remotes);
                if (const auto hint = powers.takeHint(); !hint.empty()) presenter.say(hint.c_str());
#ifdef SIXM_ANIM_TEST
                heroTest.tick(heroPoses, capture);
#endif
                furnitureFrame = heroPoses.frame(capture) || furnitureFrame;
                powers.lean();
            }
            { perf::Timed t(frameCost, perf::draw); actionsFrame = actions.frame(capture, remotes, presenter.liveRecord()); }
            bool creatorFrame;
            { perf::Timed t(frameCost, perf::draw); creatorFrame = creator.frame(); }  // intro, shade, welcome: every frame
            bool needsFrame = labelFrame || guideFrame || densityFrame || presentFrame || pageFrame || heatFrame || combatFrame || golfFrame ||
                              poolFrame || actionsFrame || revealFrame || carFrame || pedFrame || creatorFrame || furnitureFrame || placesFrame || npcFrame ||
                              motionFrame;
            if (presenter.holdControls(capture)) needsFrame = true;
            if (playerOrders.frame(capture)) needsFrame = true;
            if (spawn.holdStill(capture, curtainHeldNow() || deathCurtain.held())) needsFrame = true;
            unsigned held = 0;  // why SixM keeps the game's keys (and, with them, its mouse buttons) this frame
            {  // the chat box: open only in a live session with the player in the world, every frame while open
                const auto now = GetTickCount64();
                chatBox.setAllowed(presenter.liveRecord() && capture.available && !creator.active()
#if defined(SIXM_HOST_UI_LINK) && defined(SIXM_HANDSET_LAB)
                    && !handsetOwnsKeyboard()
#endif
                    , now);
                if (chatBox.update(now)) needsFrame = true;
                if (chatBox.isOpen()) held |= sixm::ui::HoldReport::chatBox;
                if (chatBox.closing()) held |= sixm::ui::HoldReport::chatClosing;
            }
#if defined(SIXM_HOST_UI_LINK) && defined(SIXM_HANDSET_LAB)
            if (marketKeys.keep(GetTickCount64(), nativePhone.marketOpen(), handsetOwnsKeyboard())) {
                blockGameInput(VH_BLOCK_KEYBOARD);
                held |= sixm::ui::HoldReport::page;
                needsFrame = true;
            }
#endif
#ifdef SIXM_HOST_UI_LINK
            if (uiLink.overlay_process()) {
                const auto flags = uiLink.host_block_flags();
                const unsigned block = (flags & mui::kHostBlockKeyboard ? VH_BLOCK_KEYBOARD : 0) |
                                       (flags & mui::kHostBlockPadNavigation ? VH_BLOCK_PAD_NAV : 0) |
                                       (flags & phonePanelPadAll ? 4u : 0u);  // ViceHook VH_BLOCK_PAD_ALL
                if (block) blockGameInput(block);
                const bool panel = (flags & (phonePanelPadAll | phonePanelActivate)) != 0;
                if (panel || (flags & mui::kHostBlockKeyboard)) giveOverlayKeyboard(uiLink.overlay_process(), panel);
                if (flags & mui::kHostBlockKeyboard) held |= sixm::ui::HoldReport::page;
                needsFrame = true;
            }
#endif
            {  // ViceHook.log "SixM input:": when and why the game's input is kept, and for how long
                static sixm::ui::HoldReport holdReport;
                const std::string line = holdReport.update(GetTickCount64(), held);
                if (!line.empty()) logLine(line.c_str());
            }
            {  // ViceHook.log "SixM draw": per 10 s, the frames each layer drew on and how often it appeared and went away
                const bool drawn[DrawTally::layerCount] = {creatorFrame, needsFrame};
                drawTally.frame(drawn);
                char drawLine[256];
                if (drawTally.report(GetTickCount64(), drawLine, sizeof drawLine) > 0) logLine(drawLine);
            }
            nativeLockRepair().check("the end of a pass");  // never into the game's own frame with its script lock
            if(!needsFrame) {
                const auto now=GetTickCount64();
                scriptWait(now<next ? static_cast<DWORD>(next-now) : 0);
                if (build == 1794606036) tickFrameClock();
                nativeLockRepair().passStart();  // back from the game: what the thread holds now is kept
                if (now<next) { frameCost.idle(); drawTally.idle(); }  // the next interval spans the idle wait, not one game frame
                break;
            }
            scriptWait(0);
            nativeLockRepair().passStart();
            if (build == 1794606036) tickFrameClock();
        } while(GetTickCount64()<next);
    }
}
}
// ViceHook recognises this marker before unloading any plugin in the batch.
extern "C" __declspec(dllexport) void SixMRequiresProcessRestart() {}
/// For the SixM Menu (arena_weapons_menu.inl): the weapons an arena gives this player. False: no arena host.
extern "C" __declspec(dllexport) bool SixMArenaArms(sixm::larp::ArenaArmsV1 *out) {
    if (!out || out->layout != sizeof(sixm::larp::ArenaArmsV1) || !sixm::larp::arenaHost) return false;
    *out = sixm::larp::arenaHost->arms();
    return true;
}
/// For the SixM Menu (loadout_menu.inl): the weapons the server's scripts ordered for this player; false: no session.
extern "C" __declspec(dllexport) bool SixMLoadoutOrders(std::uint32_t bytes, std::uint64_t *session, sixm::orders::Loadouts *out) {
    if (bytes != sizeof(sixm::orders::Loadouts) || !session || !out || !sixm::larp::loadoutsNow.live) return false;
    *session = sixm::larp::loadoutsNow.session;
    *out = sixm::larp::loadoutsNow.list;
    return true;
}
/// For the SixM Menu: the player is a body SixM made, not a story character, whose weapons are in the story save.
extern "C" __declspec(dllexport) bool SixMOwnBody() { return sixm::larp::ownBodyNow; }
/// Which of the player's own weapons the menu found to stand in for one of the arena's (0: none).
extern "C" __declspec(dllexport) void SixMArenaStandIn(std::uint32_t hash, std::uint32_t own) {
    if (sixm::larp::arenaHost) sixm::larp::arenaHost->standIn(hash, own);
}
/// For the F8 menu: how many presses of `vk` were too short for ViceHook's keyboard handlers so far (key_taps.hpp).
extern "C" __declspec(dllexport) unsigned SixMMissedKeyTaps(unsigned vk) {
#ifdef SIXM_HOST_UI_LINK
    return keyTaps.count(vk);
#else
    (void)vk;
    return 0;
#endif
}
void registerCallback(HMODULE module) {
    selfModule = module;
    livePauseInstance().reload();  // r3 review fix 8: unregisterCallback's unload() is not for good
    streamSeam = std::make_unique<stream::Seam>([](const std::string &line) { logLine(line.c_str()); });
    streamSeam->start();
    const char *const narrow = script_room::widen(reinterpret_cast<std::uintptr_t>(getGameBase()));
    char room[160];
    std::snprintf(room, sizeof room, "SixM objects: room for %u%s%s", narrow ? script_room::stock : script_room::wanted, narrow ? ", as the game has it: " : "", narrow ? narrow : "");
    logLine(room);
    scriptRegister(module, callback);
}
void unregisterCallback(HMODULE module) {
    scriptUnregister(module);
    menuHudInstance().unload();  // the minimap and compass back to the game
    livePauseInstance().unload();  // audit #27: the live pause patches back to the game's own bytes
    phoneContactsInstance().unload();  // the phone's script back to the game's own
    if (streamSeam) streamSeam->stop();  // the object stays: a game thread may still be on its way through the hook
    sixm::larp::hero_pose::detach(true);   // its two job hooks, before the pose hook they share a stage with
    sixm::larp::face_shape::detach(true);  // the pose hook's stub stays (never freed); SixM's callback goes
#ifdef SIXM_HOST_UI_LINK
    if (uiKeys) keyboardHandlerUnregister(uiKeyHandler);
    keyTapsRun = false;
    if (keyTapsThread) { WaitForSingleObject(keyTapsThread, 200); CloseHandle(keyTapsThread); keyTapsThread = nullptr; }
    uiKeys = false;
    uiLink.close();
#endif
}
}
