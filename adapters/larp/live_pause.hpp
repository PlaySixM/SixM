#pragma once
// SixM Online: while this game is connected to a SixM server, nothing local stops or slows the world, as in GTA Online
// (a local pause or slow motion desyncs everyone). Build-pinned code patches in five groups, each switched off by its
// own flag file (the fifth, saves, holds the story's saves, and is opt-in: on only with its .on file).
//
// The frame timer (RVA 022264D0) stops the world clock while the user-pause mask (byte 07446278), the script pause
// (0ABBE2E0) or the system pause (0ABBE2E1) is set, and scales it by the smallest of seven requested time scales.
//
// menu: when a frontend app opens (022FE3F0), 05EA9A80 takes a category-1 pause request for an app whose flags have
//    0x400 (map, settings, help, Progress, abilities) unless the game's mode object says not to. The jne after that
//    check (05EA9AA6, 75 E3) becomes jmp (EB E3), the game's own no-pause branch.
// worldpause: the timer rebuilds the mask from the pool of pause requests (022269B0 takes one) every frame and sets
//    the category-1 bit when the count of held category-1 requests leaves zero; it copies a queued script pause
//    (0744627A, set by SET_GAME_PAUSED and the game-mode object) into 0ABBE2E0. Both become jmp over the setting code
//    (0222657C 75 14 -> EB 14; 022265DE 75 0E -> EB 0E): no requester of either kind (frontend, game states, scripts)
//    pauses the world. Clearing still runs, so a pause set before stays only until its requester lets it go.
//    Category 2 (load scene) and the system pause (focus lost) are untouched.
// timescale: the timer's last min/max of the seven scales (02226683 vmaxss / 0222669D vminss xmm8, xmm1, xmm0) reads
//    its constant 1.0 in xmm6 (ModRM C0 -> C6, then VEX 72 -> 4A), so the clocks it scales run at 1.0.
// slowmotion: that is not enough (0.2.37 test): each of the ten writers of a scale slot (06DD88F0..06DD8908) also
//    recomputes the combined scale itself and stores it at 06DF5B80 after the timer, where physics, animation and
//    effects read it. Each writer's store of its slot (vmovss [slot], xmmN: C5 FA 11) becomes a load of the slot
//    (C5 FA 10, one byte), so the slot keeps 1.0 and every combine gives 1.0; the cinematic's mov [slot 2], 0.1
//    gets 1.0 as its immediate (high byte first: 1.6, 1.006, 1.00002, 1.0 on the way, all sane if executed).
//
// Safe by construction: only on image stamp 1794606036 with size 0x0B06D000; only if each patch's bytes and the
// readers that name the globals match what was recorded, each patched byte being stock or ours; every single-byte
// write leaves a valid instruction; every read and write under SEH and read back; a fault switches every patch off
// for the session. Only while connected (the client's live admission), released 5 s after it ends.
// saves: OPT-IN (0.2.43 final fix).
//    Off unless Larp\mods\sixm-livepause-saves.on
//    exists (and no sixm-livepause-saves.off: .off always wins; groupWanted). The _PLM_QUEUE_SAVEGAME_OPERATION pair is
//    no longer patched at all (answering "queued" with nothing queued can leave a HUD or story script waiting on an
//    operation that never comes): only _REQUEST_SCRIPT_SAVE and _REQUEST_AUTO_SAVE, and only under the opt-in. A pair
//    byte left on by an earlier instance is put back (retiredSaves). Effect: "COULDN'T SAVE" after a death may come back
//    until a save block is verified in game. What follows is the group's original design:
// saves (0.2.43 fix): the game's
//    scripts save the story through four natives, each a thin handler around a request function that queues a savegame
//    operation: a save in a
//    SixM session writes a story save from a player who is a SixM body in a shared world, and the game refuses it with
//    that alert. While connected, each request function answers "queued" (mov al, 1: the scripts carry on as after a
//    save) and queues nothing: _PLM_QUEUE_SAVEGAME_OPERATION (03E9A200) and _WITH_PARAM (03E9A210): xor eax, eax ->
//    mov al, 1 (31 C0 -> B0 C0 -> B0 01), then cmp ecx, 1 / jbe -> cmp ecx, 0 / jb (never taken); the free-roam
//    autosave _REQUEST_SCRIPT_SAVE (044817F0): the same mov al, 1 on its refusal, then its jne to the refusal -> jmp;
//    _REQUEST_AUTO_SAVE (04481C60): mov al, 1, then je -> jb after cmp byte, 0 (never taken). Each request function is
//    called only from its native's handler (no other caller in the image), so the game's own code and a save from the
//    pause menu are untouched; offline (released 5 s after leaving) the story saves as before.
//    0.2.43 review fix: released only once the game's wallet holds no SixM cash any more (update's holdSaves).
//    0.2.43 review (finding 5, not changed): "queued" with nothing queued. The status natives the scripts poll read the
//    savegame state and the 24-slot operation ring (_IS_SAVE_IN_PROGRESS, _IS_AUTO_SAVE_PENDING: research notes in
//    ragetools-reference/vi-natives MISC); with nothing queued they say "no save in progress", the same as right after a
//    finished save, so a script waiting for its save to finish goes on at once. Answering "refused" (al 0) instead would
//    send a script that retries a refused request into a loop, so the answer stays. Not provable offline: IN-GAME CHECK
//    while connected: die and respawn, pass a mission, let the free-roam autosave fire; no "COULDN'T SAVE" alert, no
//    stuck saving icon, no mission-pass screen that never ends. If one hangs, Larp\mods\sixm-livepause-saves.off switches
//    this group off (the alert comes back, nothing hangs).
//
// The log reports what the world did, not what was asked: the world clock's speed against the game's real clock
// over each second, the applied time scale, the pause sources, held requests and any slot below 1.0; and, when this
// script was not run for a while (a menu that stops script threads), how far the game and the world got meanwhile.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace sixm::larp::live_pause {
inline constexpr uint32_t gameBuild = 1794606036u;  // Xbox Series 1.0.2.1 (PE timestamp)
inline constexpr uint32_t imageSize = 0x0B06D000u;
inline constexpr uint32_t requestedScalesRva = 0x06DD88F0;  // seven floats, named by the timer's loads in scaleCode
inline constexpr int requestedScaleCount = 7;

struct Edit {
    uint32_t offset;  // from the patch's rva
    uint8_t stock, live;
};
struct Patch {
    const char *name;
    const char *flag;  // Larp\mods\sixm-livepause-<flag>.off switches the group off
    uint32_t rva;
    const unsigned char *code;  // the stock bytes
    size_t length;
    const Edit *edits;  // in engage order; released in reverse
    size_t editCount;
    int slot;  // the scale slot whose writer this is, or -1
};

// menu: the app's world pause request (05EA9A80, all 74 bytes).
inline constexpr unsigned char requestCode[0x4A] = {
    0x56, 0x48, 0x83, 0xEC, 0x20,                    // push rsi; sub rsp, 20h
    0xF6, 0x41, 0x1D, 0x04, 0x75, 0x06,              // test byte [rcx+1Dh], 4 (app flag 0x400); jne take
    0x48, 0x83, 0xC4, 0x20, 0x5E, 0xC3,              // done: add rsp, 20h; pop rsi; ret
    0x48, 0x8B, 0x05, 0x00, 0x0B, 0x65, 0x01,        // take: mov rax, [074FA598] (the game's mode object)
    0x48, 0x89, 0xCE, 0x48, 0x8B, 0x10, 0x48, 0x89, 0xC1, 0xFF, 0x52, 0x08,  // call [vtable+8]
    0x84, 0xC0, 0x75, 0xE3,                          // test al, al; jne done   <- 75 -> EB
    0x48, 0x8B, 0x46, 0x08, 0x48, 0x89, 0xF1, 0x48, 0x83, 0x78, 0x20, 0x00, 0x75, 0xD5,  // a token already? done
    0x48, 0x89, 0xCE, 0xB1, 0x01, 0xE8, 0xF0, 0xCE, 0x37, 0xFC,  // cl = 1; call 022269B0 (take a pause request)
    0x48, 0x8B, 0x4E, 0x08, 0x48, 0x89, 0x41, 0x20, 0xEB, 0xC1};  // store the token; jmp done
inline constexpr Edit requestEdits[] = {{0x26, 0x75, 0xEB}};
inline constexpr Patch menuPause{"menu pause", "menu", 0x05EA9A80, requestCode, sizeof(requestCode), requestEdits, 1, -1};

// timescale: the timer's time scale (02226605..022266B5: slot 1 and the constant 1.0 loaded, the slots combined, stored).
inline constexpr unsigned char scaleCode[0xB0] = {
    0xC5, 0xFA, 0x10, 0x05, 0xE7, 0x22, 0xBB, 0x04, 0xC5, 0xFA, 0x10, 0x35, 0xC3, 0x08, 0xDA, 0x03,  // xmm0 = slot 1; xmm6 = 1.0
    0x8B, 0x05, 0x95, 0x12, 0x95, 0x08, 0xC5, 0xF8, 0x2E, 0xF0, 0x0F, 0x97, 0xC3, 0x22, 0x1D, 0x50,
    0x1C, 0x6D, 0x07, 0x80, 0xFB, 0x01, 0x75, 0x0E, 0xC5, 0xF8, 0x28, 0xC6, 0xC7, 0x05, 0xB9, 0x22,
    0xBB, 0x04, 0x00, 0x00, 0x80, 0x3F, 0xC5, 0xFA, 0x10, 0x3D, 0xAD, 0x22, 0xBB, 0x04, 0xC5, 0xFA,  // the other slots
    0x10, 0x2D, 0xAD, 0x22, 0xBB, 0x04, 0xC5, 0xFA, 0x10, 0x25, 0xA9, 0x22, 0xBB, 0x04, 0xC5, 0xFA,
    0x10, 0x1D, 0xA5, 0x22, 0xBB, 0x04, 0xC5, 0xFA, 0x10, 0x15, 0xA1, 0x22, 0xBB, 0x04, 0xC5, 0xFA,
    0x10, 0x0D, 0x9D, 0x22, 0xBB, 0x04, 0x85, 0xC0, 0x74, 0x1A, 0xC5, 0xFA, 0x5F, 0xC7, 0xC5, 0xD2,  // max mode?
    0x5F, 0xC0, 0xC5, 0xDA, 0x5F, 0xC0, 0xC5, 0xE2, 0x5F, 0xC0, 0xC5, 0xEA, 0x5F, 0xC0, 0xC5, 0x72,  // ... vmaxss xmm8
    0x5F, 0xC0, 0xEB, 0x18, 0xC5, 0xFA, 0x5D, 0xC7, 0xC5, 0xD2, 0x5D, 0xC0, 0xC5, 0xDA, 0x5D, 0xC0,
    0xC5, 0xE2, 0x5D, 0xC0, 0xC5, 0xEA, 0x5D, 0xC0, 0xC5, 0x72, 0x5D, 0xC0, 0x48, 0x8B, 0x3D, 0xA8,  // ... vminss xmm8
    0xCE, 0x56, 0x04, 0x48, 0x8D, 0x74, 0x24, 0x28, 0xC5, 0x7A, 0x11, 0x05, 0xCB, 0xF4, 0xBC, 0x04};  // store 06DF5B80
inline constexpr Edit scaleEdits[] = {
    {0x81, 0xC0, 0xC6}, {0x7F, 0x72, 0x4A},  // 02226683 vmaxss xmm8, xmm1, xmm0 -> xmm1, xmm6 -> xmm6, xmm6
    {0x9B, 0xC0, 0xC6}, {0x99, 0x72, 0x4A}};  // 0222669D vminss likewise
inline constexpr Patch worldScale{"world time scale", "timescale", 0x02226605, scaleCode, sizeof(scaleCode), scaleEdits, 4, -1};

// worldpause: the timer's pause requests (02226571..02226605).
inline constexpr unsigned char pauseCode[0x94] = {
    0x83, 0x3D, 0x78, 0xFD, 0x21, 0x05, 0x00, 0x74, 0x0D,  // cmp [074462F0] (held category-1 requests), 0; je clear1
    0x85, 0xF6, 0x75, 0x14,                                // test esi (held last frame); jne next   <- 75 -> EB
    0xB1, 0x01, 0xE8, 0x0B, 0x04, 0x00, 0x00, 0xEB, 0x0B,  // cl = 1; call 02226990 (set mask bit); jmp next
    0x85, 0xF6, 0x74, 0x07, 0xB1, 0x01, 0xE8, 0x0E, 0x04, 0x00, 0x00,  // clear1: none now: clear the bit (022269A0)
    0x83, 0x3D, 0x5B, 0xFD, 0x21, 0x05, 0x00, 0x74, 0x0F, 0x48, 0xC1, 0xEE, 0x20, 0x75, 0x16,  // category 2 (load scene)
    0xB1, 0x02, 0xE8, 0xE8, 0x03, 0x00, 0x00, 0xEB, 0x0D, 0x48, 0xC1, 0xEE, 0x20, 0x74, 0x07, 0xB1,
    0x02, 0xE8, 0xE9, 0x03, 0x00, 0x00, 0x48, 0x8D, 0x0D, 0xC2, 0xFC, 0x21, 0x05, 0xE8, 0xED, 0x74,  // unlock the pool
    0xB7, 0x02, 0x8A, 0x05, 0xB0, 0xFC, 0x21, 0x05, 0x38, 0x05, 0x12, 0x7D, 0x99, 0x08, 0x74, 0x06,  // system pause copy
    0x88, 0x05, 0x0A, 0x7D, 0x99, 0x08,
    0x80, 0x3D, 0x9C, 0xFC, 0x21, 0x05, 0x01, 0x75, 0x0E,  // cmp [0744627A] (script pause wanted), 1; jne   <- 75 -> EB
    0xC6, 0x05, 0xF9, 0x7C, 0x99, 0x08, 0x01, 0xC6, 0x05, 0x8C, 0xFC, 0x21, 0x05, 0x00,  // [0ABBE2E0] = 1; wanted = 0
    0x80, 0x3D, 0x86, 0xFC, 0x21, 0x05, 0x01, 0x75, 0x0E, 0x31, 0xC0, 0x88, 0x05, 0xE1, 0x7C, 0x99,  // unpause wanted
    0x08, 0x88, 0x05, 0x76, 0xFC, 0x21, 0x05};
inline constexpr Edit pauseEdits[] = {{0x0B, 0x75, 0xEB}, {0x6D, 0x75, 0xEB}};
inline constexpr Patch worldPause{"world pause requests", "worldpause", 0x02226571, pauseCode, sizeof(pauseCode), pauseEdits, 2, -1};

// slowmotion: each writer of a scale slot, from 8 bytes before its store (offset 8) to 0x28 bytes on.
inline constexpr Edit storeEdits[] = {{0x0A, 0x11, 0x10}};  // vmovss [slot], xmmN -> vmovss xmmN, [slot]
inline constexpr unsigned char slot0Code[0x28] = {  // F51CB0 (slot 0)
    0x5C, 0x83, 0x3D, 0x70, 0x57, 0xC2, 0x09, 0x00, 0xC5, 0xFA, 0x11, 0x15, 0xA8, 0x67, 0xE8, 0x05,
    0xC5, 0xFA, 0x10, 0x35, 0xA4, 0x67, 0xE8, 0x05, 0xC5, 0xFA, 0x10, 0x2D, 0xA0, 0x67, 0xE8, 0x05,
    0xC5, 0xFA, 0x10, 0x25, 0x9C, 0x67, 0xE8, 0x05};
inline constexpr unsigned char slot1aCode[0x28] = {  // 289D460 (slot 1)
    0x00, 0xC6, 0x05, 0xDD, 0xAD, 0x05, 0x07, 0x00, 0xC5, 0xFA, 0x11, 0x15, 0x51, 0xB4, 0x53, 0x04,
    0xC5, 0xFA, 0x10, 0x35, 0x45, 0xB4, 0x53, 0x04, 0xC5, 0xFA, 0x10, 0x2D, 0x45, 0xB4, 0x53, 0x04,
    0xC5, 0xFA, 0x10, 0x25, 0x41, 0xB4, 0x53, 0x04};
inline constexpr unsigned char slot1bCode[0x28] = {  // 3E957B0 (slot 1: SET_TIME_SCALE)
    0x3D, 0xB8, 0x2A, 0xA6, 0x05, 0x00, 0x75, 0x7B, 0xC5, 0xFA, 0x11, 0x05, 0x2A, 0x31, 0xF4, 0x02,
    0x83, 0x3D, 0xDF, 0x20, 0xCE, 0x06, 0x00, 0xC5, 0xFA, 0x10, 0x35, 0x17, 0x31, 0xF4, 0x02, 0xC5,
    0xFA, 0x10, 0x2D, 0x17, 0x31, 0xF4, 0x02, 0xC5};
inline constexpr unsigned char slot2aCode[0x28] = {  // 1F68ED0 (slot 2: a timed blend)
    0xF2, 0x5C, 0xCA, 0xC4, 0xE2, 0x79, 0xA9, 0xCA, 0xC5, 0xFA, 0x11, 0x0D, 0x6D, 0xF9, 0xE6, 0x04,
    0xC5, 0xFA, 0x10, 0x35, 0x5D, 0xF9, 0xE6, 0x04, 0xC5, 0xFA, 0x10, 0x3D, 0x59, 0xF9, 0xE6, 0x04,
    0xC5, 0xFA, 0x10, 0x2D, 0x59, 0xF9, 0xE6, 0x04};
inline constexpr unsigned char slot2bCode[0x28] = {  // 2259160 (slot 2: the slow-motion sequence's 0.1)
    0x84, 0xC0, 0x0F, 0x85, 0xD7, 0x01, 0x00, 0x00, 0xC7, 0x05, 0x19, 0xF6, 0xB7, 0x04, 0xCD, 0xCC,
    0xCC, 0x3D, 0x83, 0x3D, 0xCA, 0xE5, 0x91, 0x08, 0x00, 0xC5, 0xFA, 0x10, 0x25, 0x02, 0xF6, 0xB7,
    0x04, 0xC5, 0xFA, 0x10, 0x2D, 0xFE, 0xF5, 0xB7};
inline constexpr Edit immediateEdits[] = {  // mov dword [slot 2], 0.1 (3DCCCCCD) -> 1.0 (3F800000), high byte first
    {0x11, 0x3D, 0x3F}, {0x10, 0xCC, 0x80}, {0x0F, 0xCC, 0x00}, {0x0E, 0xCD, 0x00}};
inline constexpr unsigned char slot3Code[0x28] = {  // C4A7F0 (slot 3)
    0x2E, 0xD1, 0x0F, 0x82, 0xB7, 0x00, 0x00, 0x00, 0xC5, 0xFA, 0x11, 0x05, 0x18, 0xE0, 0x18, 0x06,
    0x83, 0x3D, 0xC5, 0xCF, 0xF2, 0x09, 0x00, 0xC5, 0xFA, 0x10, 0x25, 0xFD, 0xDF, 0x18, 0x06, 0xC5,
    0xFA, 0x10, 0x35, 0xF9, 0xDF, 0x18, 0x06, 0xC5};
inline constexpr unsigned char slot4Code[0x28] = {  // 2108DC0 (slot 4)
    0x00, 0x83, 0x3D, 0x49, 0xEA, 0xA6, 0x08, 0x00, 0xC5, 0xFA, 0x11, 0x05, 0x91, 0xFA, 0xCC, 0x04,
    0xC5, 0xFA, 0x10, 0x25, 0x79, 0xFA, 0xCC, 0x04, 0xC5, 0xFA, 0x10, 0x35, 0x75, 0xFA, 0xCC, 0x04,
    0xC5, 0xFA, 0x10, 0x2D, 0x71, 0xFA, 0xCC, 0x04};
inline constexpr unsigned char slot5Code[0x28] = {  // F88DE0 (slot 5)
    0x03, 0x05, 0xC5, 0xF8, 0x2E, 0xF8, 0x77, 0x79, 0xC5, 0xFA, 0x11, 0x05, 0xEC, 0xFA, 0xE4, 0x05,
    0x83, 0x3D, 0x91, 0xEA, 0xBE, 0x09, 0x00, 0xC5, 0xFA, 0x10, 0x25, 0xC9, 0xFA, 0xE4, 0x05, 0xC5,
    0xFA, 0x10, 0x35, 0xC5, 0xFA, 0xE4, 0x05, 0xC5};
inline constexpr unsigned char slot6aCode[0x28] = {  // 4C3F050 (slot 6)
    0x01, 0x01, 0xC4, 0xE3, 0x71, 0x4A, 0xC2, 0x00, 0xC5, 0xFA, 0x11, 0x05, 0x2D, 0x98, 0x19, 0x02,
    0xC5, 0xFA, 0x10, 0x25, 0x0D, 0x98, 0x19, 0x02, 0xC5, 0xFA, 0x10, 0x35, 0x09, 0x98, 0x19, 0x02,
    0xC5, 0xFA, 0x10, 0x2D, 0x05, 0x98, 0x19, 0x02};
inline constexpr unsigned char slot6bCode[0x28] = {  // 4C3F160 (slot 6)
    0x00, 0x83, 0x3D, 0x2F, 0x87, 0xF3, 0x05, 0x00, 0xC5, 0xFA, 0x11, 0x05, 0x7F, 0x97, 0x19, 0x02,
    0xC5, 0xFA, 0x10, 0x25, 0x5F, 0x97, 0x19, 0x02, 0xC5, 0xFA, 0x10, 0x35, 0x5B, 0x97, 0x19, 0x02,
    0xC5, 0xFA, 0x10, 0x2D, 0x57, 0x97, 0x19, 0x02};
inline constexpr Patch slowMotion[] = {
    {"slow motion slot 0 (writer F51CB0)", "slowmotion", 0x00F52138, slot0Code, sizeof(slot0Code), storeEdits, 1, 0},
    {"slow motion slot 1 (writer 289D460)", "slowmotion", 0x0289D493, slot1aCode, sizeof(slot1aCode), storeEdits, 1, 1},
    {"slow motion slot 1 (SET_TIME_SCALE)", "slowmotion", 0x03E957BA, slot1bCode, sizeof(slot1bCode), storeEdits, 1, 1},
    {"slow motion slot 2 (writer 1F68ED0)", "slowmotion", 0x01F68F7B, slot2aCode, sizeof(slot2aCode), storeEdits, 1, 2},
    {"slow motion slot 2 (cinematic 0.1, 2259160)", "slowmotion", 0x022592CD, slot2bCode, sizeof(slot2bCode), immediateEdits, 4, 2},
    {"slow motion slot 3 (writer C4A7F0)", "slowmotion", 0x00C4A8D4, slot3Code, sizeof(slot3Code), storeEdits, 1, 3},
    {"slow motion slot 4 (writer 2108DC0)", "slowmotion", 0x02108E5F, slot4Code, sizeof(slot4Code), storeEdits, 1, 4},
    {"slow motion slot 5 (writer F88DE0)", "slowmotion", 0x00F88E08, slot5Code, sizeof(slot5Code), storeEdits, 1, 5},
    {"slow motion slot 6 (writer 4C3F050)", "slowmotion", 0x04C3F0CB, slot6aCode, sizeof(slot6aCode), storeEdits, 1, 6},
    {"slow motion slot 6 (writer 4C3F160)", "slowmotion", 0x04C3F179, slot6bCode, sizeof(slot6bCode), storeEdits, 1, 6}};

// saves: the story save requests (see the top). Every intermediate state is a valid instruction: B0 C0 (mov al, C0h)
// before B0 01; cmp ecx, 0 / jbe (op 0 only) before jb.
inline constexpr unsigned char saveOpCode[0x0C] = {  // 03E9A200 (_PLM_QUEUE_SAVEGAME_OPERATION's request)
    0x83, 0xF9, 0x01,                    // cmp ecx, 1        <- 01 -> 00
    0x0F, 0x86, 0x07, 0x16, 0xA2, 0xFE,  // jbe 028BB810 (queue the operation)  <- 86 -> 82 (jb)
    0x31, 0xC0, 0xC3};                   // xor eax, eax; ret <- B0 01: mov al, 1
inline constexpr unsigned char saveParamCode[0x0C] = {  // 03E9A210 (_PLM_QUEUE_SAVEGAME_OPERATION_WITH_PARAM's request)
    0x83, 0xF9, 0x01, 0x0F, 0x86, 0xE7, 0x16, 0xA2, 0xFE, 0x31, 0xC0, 0xC3};
inline constexpr Edit saveOpEdits[] = {{0x09, 0x31, 0xB0}, {0x0A, 0xC0, 0x01}, {0x02, 0x01, 0x00}, {0x04, 0x86, 0x82}};
inline constexpr unsigned char scriptSaveCode[0x40] = {  // 044817F0 (_REQUEST_SCRIPT_SAVE's request: the free-roam autosave)
    0x48, 0x83, 0xEC, 0x28, 0xE8, 0x37, 0x00, 0x00, 0x00,  // sub rsp, 28h; call 04481830 (a save pending?)
    0x84, 0xC0, 0x75, 0x23,                                // test al, al; jne refuse   <- 75 -> EB (jmp)
    0x48, 0x8B, 0x05, 0xDC, 0x24, 0x65, 0x06, 0x48, 0x8B, 0x48, 0x08, 0x48, 0x8B, 0x01, 0xFF, 0x50, 0x48,  // game state
    0x80, 0xB8, 0x10, 0x04, 0x00, 0x00, 0x01, 0x75, 0x09,  // cmp byte [rax+410h], 1; jne refuse
    0x80, 0x3D, 0xA2, 0x5F, 0x97, 0x05, 0x00, 0x74, 0x07,  // cmp byte [09DF77C0], 0 (saves blocked); je save
    0x31, 0xC0,                                            // refuse: xor eax, eax       <- B0 01: mov al, 1
    0x48, 0x83, 0xC4, 0x28, 0xC3,                          // add rsp, 28h; ret
    0x48, 0x83, 0xC4, 0x28, 0xE9, 0xD0, 0x9C, 0x43, 0xFE}; // save: add rsp, 28h; jmp 028BB500 (queue it)
inline constexpr Edit scriptSaveEdits[] = {{0x30, 0x31, 0xB0}, {0x31, 0xC0, 0x01}, {0x0B, 0x75, 0xEB}};
inline constexpr unsigned char autoSaveCode[0x10] = {  // 04481C60 (_REQUEST_AUTO_SAVE's request)
    0x80, 0x3D, 0x59, 0x5B, 0x97, 0x05, 0x00,  // cmp byte [09DF77C0], 0
    0x0F, 0x84, 0xD3, 0x9A, 0x43, 0xFE,        // je 028BB740 (queue it)  <- 84 -> 82 (jb: never after cmp with 0)
    0x31, 0xC0, 0xC3};                         // xor eax, eax; ret       <- B0 01: mov al, 1
inline constexpr Edit autoSaveEdits[] = {{0x0D, 0x31, 0xB0}, {0x0E, 0xC0, 0x01}, {0x08, 0x84, 0x82}};
inline constexpr Patch storySaves[] = {
    {"story save _REQUEST_SCRIPT_SAVE (autosave)", "saves", 0x044817F0, scriptSaveCode, sizeof(scriptSaveCode), scriptSaveEdits, 3, -1},
    {"story save _REQUEST_AUTO_SAVE", "saves", 0x04481C60, autoSaveCode, sizeof(autoSaveCode), autoSaveEdits, 3, -1}};
/// Never engaged any more (final fix): only put back to stock if an earlier instance left them on.
inline constexpr Patch retiredSaves[] = {
    {"story save _PLM_QUEUE_SAVEGAME_OPERATION (retired)", "saves", 0x03E9A200, saveOpCode, sizeof(saveOpCode), saveOpEdits, 4, -1},
    {"story save _PLM_QUEUE_SAVEGAME_OPERATION_WITH_PARAM (retired)", "saves", 0x03E9A210, saveParamCode, sizeof(saveParamCode), saveOpEdits, 4, -1}};

inline constexpr const Patch *patches[] = {&menuPause, &worldScale, &worldPause, &slowMotion[0], &slowMotion[1],
                                           &slowMotion[2], &slowMotion[3], &slowMotion[4], &slowMotion[5],
                                           &slowMotion[6], &slowMotion[7], &slowMotion[8], &slowMotion[9],
                                           &storySaves[0], &storySaves[1]};
inline constexpr const char *flags[] = {"menu", "timescale", "worldpause", "slowmotion", "saves"};
/// Groups that are off unless their sixm-livepause-<flag>.on file exists (opt-in).
inline constexpr const char *optInFlags[] = {"saves"};
/// Whether a group is used, from its flag files beside the module: .off always switches it off; an opt-in group also
/// needs .on; every other group is on by default.
inline bool groupWanted(const char *flag, bool onFile, bool offFile) {
    if (offFile) return false;
    for (const char *o : optInFlags)
        if (std::strcmp(o, flag) == 0) return onFile;
    return true;
}

// Read only, for the log: each reader's bytes name the global it reads.
struct Source {
    uint32_t readerRva;
    unsigned char code[11];
    size_t length;
    uint32_t byteRva;
};
inline constexpr Source userPause{0x04F7B6A0, {0x80, 0x3D, 0xD1, 0xAB, 0x4C, 0x02, 0x00, 0x0F, 0x95, 0xC0, 0xC3}, 11, 0x07446278};
inline constexpr Source scriptPause{0x0523C900, {0x8A, 0x05, 0xDA, 0x19, 0x98, 0x05, 0xC3}, 7, 0x0ABBE2E0};
inline constexpr Source systemPause{0x0523C910, {0x0F, 0xB6, 0x05, 0xCA, 0x19, 0x98, 0x05, 0xC3}, 8, 0x0ABBE2E1};
// The applied time scale (06DF5B80, float, 1.0 normal): its start-up store.
inline constexpr Source timeScale{0x05A55249, {0xB8, 0x00, 0x00, 0x80, 0x3F, 0x89, 0x05, 0x2C, 0x09, 0x3A, 0x01}, 11, 0x06DF5B80};
// Held pause requests per category (074462F0: u32 category 1, u32 category 2): the timer's reset of the counts.
inline constexpr Source heldRequests{0x02226509, {0x48, 0xC7, 0x05, 0xDC, 0xFD, 0x21, 0x05, 0x00, 0x00, 0x00, 0x00}, 11, 0x074462F0};
// Clocks {u32 ms, u32 frames, ...}: the world clock (stops under a pause, scaled, steps capped at 1/15 s) and the
// game's real clock (every frame, unscaled): the timer's lea rcx of each before its clock update.
inline constexpr Source worldClock{0x02226741, {0x48, 0x8D, 0x0D, 0xF8, 0x87, 0x99, 0x08}, 7, 0x0ABBEF40};
inline constexpr Source realClock{0x022267D8, {0x48, 0x8D, 0x0D, 0xA9, 0xCF, 0x71, 0x08}, 7, 0x0A943788};
inline constexpr const Source *sources[] = {&userPause, &scriptPause, &systemPause, &timeScale, &heldRequests, &worldClock, &realClock};

struct Snapshot {
    uint8_t user{}, script{}, system{};
    uint32_t menuRequests{}, loadRequests{};
    float scale{1}, slots[requestedScaleCount]{};
    uint32_t worldMs{}, worldFrames{}, realMs{}, realFrames{};
};

enum class Bind { ok, noImage, wrongBuild, codeMismatch, gateUnknown };
inline const char *text(Bind b) {
    switch (b) {
        case Bind::ok: return "ok";
        case Bind::noImage: return "the game image can't be read";
        case Bind::wrongBuild: return "not game build 1794606036 (Xbox Series 1.0.2.1)";
        case Bind::codeMismatch: return "the game's code isn't the expected one (signature mismatch)";
        case Bind::gateUnknown: return "a patched byte holds neither the stock nor SixM's value";
    }
    return "?";
}

// Memory: bool read(uint64_t rva, void *out, size_t n); bool writeCode(uint64_t rva, uint8_t value);
// bool writeData(uint64_t rva, const void *data, size_t n).
template <class Memory> Bind bindImage(Memory &m, uint32_t *stampOut = nullptr) {
    uint32_t pe = 0, stamp = 0, size = 0;
    if (!m.read(0x3C, &pe, 4) || pe < 0x40 || pe > 0x1000 || !m.read(pe + 8, &stamp, 4) || !m.read(pe + 0x18 + 0x38, &size, 4))
        return Bind::noImage;
    if (stampOut) *stampOut = stamp;
    if (stamp != gameBuild || size < imageSize) return Bind::wrongBuild;
    for (const Source *s : sources) {
        unsigned char code[sizeof(s->code)]{};
        if (!m.read(s->readerRva, code, s->length)) return Bind::noImage;
        if (std::memcmp(code, s->code, s->length) != 0) return Bind::codeMismatch;
    }
    return Bind::ok;
}

template <class Memory> Bind bindPatch(Memory &m, const Patch &p) {
    unsigned char now[0x100]{};
    if (p.length > sizeof(now) || !m.read(p.rva, now, p.length)) return Bind::noImage;
    bool unknown = false;
    for (size_t i = 0; i < p.editCount; ++i) {
        uint8_t &b = now[p.edits[i].offset];
        if (b != p.edits[i].stock && b != p.edits[i].live) unknown = true;
        b = p.edits[i].stock;
    }
    if (std::memcmp(now, p.code, p.length) != 0) return Bind::codeMismatch;
    return unknown ? Bind::gateUnknown : Bind::ok;
}

// Writes the patch's bytes (each only from the stock value to ours or back) in order and reads each back.
template <class Memory> bool setLive(Memory &m, const Patch &p, bool live) {
    for (size_t k = 0; k < p.editCount; ++k) {
        const Edit &e = p.edits[live ? k : p.editCount - 1 - k];
        uint8_t b = 0;
        if (!m.read(p.rva + e.offset, &b, 1) || (b != e.stock && b != e.live)) return false;
        const uint8_t want = live ? e.live : e.stock;
        if (b != want && !m.writeCode(p.rva + e.offset, want)) return false;
        if (!m.read(p.rva + e.offset, &b, 1) || b != want) return false;
    }
    return true;
}
template <class Memory> bool isLive(Memory &m, const Patch &p) {
    for (size_t k = 0; k < p.editCount; ++k) {
        uint8_t b = 0;
        if (!m.read(p.rva + p.edits[k].offset, &b, 1) || b != p.edits[k].live) return false;
    }
    return true;
}

inline int percent(float v) { return v >= 0 && v <= 100 ? static_cast<int>(v * 100 + 0.5f) : -1; }
template <class Memory> bool readSnapshot(Memory &m, Snapshot *out) {
    uint32_t held[2]{}, world[2]{}, real[2]{};
    if (!m.read(userPause.byteRva, &out->user, 1) || !m.read(scriptPause.byteRva, &out->script, 1) ||
        !m.read(systemPause.byteRva, &out->system, 1) || !m.read(timeScale.byteRva, &out->scale, 4) ||
        !m.read(requestedScalesRva, out->slots, sizeof(out->slots)) || !m.read(heldRequests.byteRva, held, 8) ||
        !m.read(worldClock.byteRva, world, 8) || !m.read(realClock.byteRva, real, 8))
        return false;
    out->menuRequests = held[0];
    out->loadRequests = held[1];
    out->worldMs = world[0];
    out->worldFrames = world[1];
    out->realMs = real[0];
    out->realFrames = real[1];
    return true;
}

// What the log line says; a new line only when it changes.
struct Report {
    uint8_t user{}, script{}, system{};
    uint32_t menuRequests{}, loadRequests{};
    int applied{};  // the applied time scale, percent
    int world{-1};  // the world clock's speed against the game's real clock over the last second, percent (10s)
    int slots[requestedScaleCount]{};
    bool operator==(const Report &) const = default;
};
// 100 from 95 up (frame-time noise); otherwise to the nearest 10.
inline int speedBucket(uint32_t worldMs, uint32_t realMs) {
    if (!realMs) return -1;
    const uint64_t p = (uint64_t(worldMs) * 100 + realMs / 2) / realMs;
    return p >= 95 ? 100 : static_cast<int>((p + 5) / 10 * 10);
}
inline Report report(const Snapshot &s, int world) {
    Report r{s.user, s.script, s.system, s.menuRequests, s.loadRequests, percent(s.scale), world, {}};
    for (int i = 0; i < requestedScaleCount; ++i) r.slots[i] = percent(s.slots[i]);
    return r;
}
inline void format(const Report &r, char *line, size_t size) {
    char world[40], slots[96] = "";
    if (r.world < 0) std::snprintf(world, sizeof(world), "world speed pending");
    else std::snprintf(world, sizeof(world), "world at %d%% of real time", r.world);
    size_t n = 0;
    for (int i = 0; i < requestedScaleCount; ++i)
        if (r.slots[i] != 100 && n < sizeof(slots))
            n += std::snprintf(slots + n, sizeof(slots) - n, " slot%d=%d%%", i, r.slots[i]);
    std::snprintf(line, size,
                  "SixM live pause: %s, applied time scale %d%%, pause user=0x%X script=%u system=%u, held requests "
                  "menu=%u load=%u, slots below 100%%:%s%s%s%s%s",
                  world, r.applied, r.user, r.script, r.system, r.menuRequests, r.loadRequests, n ? slots : " none",
                  r.world >= 0 && r.world < 100 ? (r.world == 0 ? " -- the world clock stood still" : " -- the world clock fell behind") : "",
                  r.applied >= 0 && r.applied < 100 ? " -- slow motion applied" : "",
                  (r.user & 1) || r.script || r.system ? " -- a world pause is set" : "",
                  r.menuRequests && !(r.user & 1) ? " -- a pause request is held and ignored" : "");
}

// Engages while connected, releases after releaseAfterMs without a connection, logs every change. Log: void(const char*).
// A patch whose code doesn't match is refused on its own; the others still work.
template <class Memory> class Controller {
public:
    static constexpr uint64_t releaseAfterMs = 5000, sourcesEveryMs = 250, speedWindowMs = 1000, heldMs = 2000;
    static constexpr size_t patchCount = sizeof(patches) / sizeof(patches[0]);
    enum class State { unbound, idle, live, off };

    /// `holdSaves` (0.2.43 review fix): the story must not save yet (the game's wallet still holds SixM's cash:
    /// WalletHost::holdStorySaves). The "saves" patches then stay on after the others are released, however long it takes,
    /// and are released only once it clears: never early.
    template <class Log> void update(Memory &m, bool connected, uint64_t now, Log &&log, bool holdSaves = false) {
        char line[400];
        if (state == State::off) return;
        if (state == State::unbound && !bind(m, connected, log)) return;
        if (connected) lastConnected = now;
        const bool want = connected || (state == State::live && now - lastConnected < releaseAfterMs);
        if (want != (state == State::live)) {
            for (size_t i = 0; i < patchCount; ++i) {
                const bool target = want || (holdSaves && isSaves(i) && savesLive);
                if (usable[i] && !setLive(m, *patches[i], target)) return fail(m, log, want ? "engaging" : "releasing", patches[i]->name);
            }
            state = want ? State::live : State::idle;
            savesLive = savesUsable() && (want || (holdSaves && savesLive));
            log(want ? (savesUsable() ? "SixM live pause: engaged (connected to a SixM server): no menu pauses, nothing slows the world, no story saves"
                                      : "SixM live pause: engaged (connected to a SixM server): no menu pauses, nothing slows the world "
                                        "(story saves not held: the saves group is opt-in, sixm-livepause-saves.on)")
                     : savesLive ? "SixM live pause: released (no SixM server for 5 s): menus pause and slow motion works; story saves stay held "
                                   "until the wallet is the story's own again"
                                 : "SixM live pause: released (no SixM server for 5 s): menus pause, slow motion works and the story saves again");
            if (want) resetSlots(m, log);
            nextSources = 0;
            haveLast = haveBase = shownValid = false;
            world = -1;
        }
        if (state == State::idle && savesLive && !holdSaves) {  // the wallet is the story's own again: saves back
            for (size_t i = 0; i < patchCount; ++i)
                if (usable[i] && isSaves(i) && !setLive(m, *patches[i], false)) return fail(m, log, "releasing", patches[i]->name);
            savesLive = false;
            log("SixM live pause: story saves released (the wallet is the story's own again)");
        }
        if (state != State::live || now < nextSources) return;
        nextSources = now + sourcesEveryMs;
        Snapshot cur{};
        if (!readSnapshot(m, &cur)) return fail(m, log, "reading the pause sources", "");
        if (haveLast && now - lastAt >= heldMs) {
            // This script was not run (a menu that stops script threads, a hitch): how far did the game and the world get?
            const uint32_t real = cur.realMs - last.realMs, frames = cur.realFrames - last.realFrames;
            const uint32_t worldMs = cur.worldMs - last.worldMs;
            std::snprintf(line, sizeof(line),
                          "SixM live pause: this script was held for %.1f s; meanwhile the game ran %u frames (%.1f s of "
                          "game time) and the world clock advanced %.1f s%s",
                          (now - lastAt) / 1000.0, frames, real / 1000.0, worldMs / 1000.0,
                          !frames ? " (the whole game loop stood still)"
                          : uint64_t(worldMs) * 2 < real ? " (the world was stopped or slowed while the game ran)"
                                                        : " (the world kept running)");
            log(line);
            base = last;  // the speed window restarts after the gap
            baseAt = lastAt;
            haveBase = true;
        }
        if (!haveBase) {
            base = cur;
            baseAt = now;
            haveBase = true;
        } else if (now - baseAt >= speedWindowMs) {
            world = speedBucket(cur.worldMs - base.worldMs, cur.realMs - base.realMs);
            base = cur;
            baseAt = now;
        }
        last = cur;
        lastAt = now;
        haveLast = true;
        const Report r = report(cur, world);
        if (shownValid && r == shown) return;
        format(r, line, sizeof(line));
        log(line);
        shown = r;
        shownValid = true;
    }
    State current() const { return state; }
    /// The pause menu or its map is open: their pause request is held (seen in game 2026-12-24: 1 for both, 0 for the phone
    /// and the weapon wheel). Only while connected; a failed read is no menu.
    bool menuOpen(Memory &m) const {
        uint32_t held{};
        return state == State::live && m.read(heldRequests.byteRva, &held, sizeof held) && held != 0;
    }
    /// The "saves" patches are on (connected, or held after leaving: holdSaves).
    bool savesHeld() const { return savesLive; }
    bool patchUsable(size_t i) const { return i < patchCount && usable[i]; }
    /// Switches a group of patches off before binding (a flag file beside the module, sixm-livepause-<flag>.off: the
    /// owner can tell which patch an in-game effect comes from without a new build). A byte left on is put back.
    void disable(const char *flag) {
        for (size_t i = 0; i < patchCount; ++i)
            if (std::strcmp(patches[i]->flag, flag) == 0) skipped[i] = true;
    }
    /// Uses a group as its flag files say (groupWanted): an opt-in group without its .on file is off.
    void configure(const char *flag, bool onFile, bool offFile) {
        if (!groupWanted(flag, onFile, offFile)) disable(flag);
    }

private:
    static bool isSaves(size_t i) { return std::strcmp(patches[i]->flag, "saves") == 0; }
    bool savesUsable() const {
        for (size_t i = 0; i < patchCount; ++i)
            if (isSaves(i) && usable[i]) return true;
        return false;
    }
    template <class Log> bool bind(Memory &m, bool connected, Log &&log) {
        char line[220];
        uint32_t stamp = 0;
        const Bind image = bindImage(m, &stamp);
        if (image != Bind::ok) {
            std::snprintf(line, sizeof(line), "SixM live pause: refused, %s (image stamp %u); menus pause and slow motion works as before",
                          text(image), stamp);
            log(line);
            state = State::off;
            return false;
        }
        size_t ready = 0;
        for (size_t i = 0; i < patchCount; ++i) {
            const Bind b = bindPatch(m, *patches[i]);
            usable[i] = b == Bind::ok;
            if (usable[i] && skipped[i]) {
                const bool restored = !isLive(m, *patches[i]) || setLive(m, *patches[i], false);
                usable[i] = false;
                std::snprintf(line, sizeof(line), "SixM live pause: %s switched off (flag files: sixm-livepause-%s.off, or no .on for an opt-in group)%s",
                              patches[i]->name, patches[i]->flag, restored ? "" : " (a byte left on could not be put back)");
                log(line);
                continue;
            }
            if (usable[i]) {
                ++ready;
                std::snprintf(line, sizeof(line), "SixM live pause: %s ready for build %u (RVA %08X%s)", patches[i]->name, gameBuild,
                              patches[i]->rva, isLive(m, *patches[i]) ? ", left on by an earlier instance" : "");
            } else {
                std::snprintf(line, sizeof(line), "SixM live pause: %s refused, %s (RVA %08X)", patches[i]->name, text(b), patches[i]->rva);
            }
            log(line);
        }
        for (const Patch &p : retiredSaves)  // final fix: never engaged; put back if an earlier instance left it on
            if (bindPatch(m, p) == Bind::ok && isLive(m, p)) {
                const bool back = setLive(m, p, false);
                std::snprintf(line, sizeof(line), "SixM live pause: %s was left on by an earlier instance: %s", p.name,
                              back ? "put back" : "could NOT be put back");
                log(line);
            }
        if (!ready) { state = State::off; return false; }
        state = State::idle;
        if (!connected)  // a byte left on by an earlier instance is put back now
            for (size_t i = 0; i < patchCount; ++i)
                if (usable[i] && !setLive(m, *patches[i], false)) { fail(m, log, "putting the stock bytes back", patches[i]->name); return false; }
        return true;
    }
    // With every writer of a slot patched, nothing raises a slot left below 1.0 when engaging: set it to 1.0.
    template <class Log> void resetSlots(Memory &m, Log &&log) {
        float slots[requestedScaleCount]{};
        if (!m.read(requestedScalesRva, slots, sizeof(slots))) return;
        for (int s = 0; s < requestedScaleCount; ++s) {
            if (!(slots[s] < 1.0f)) continue;
            bool covered = false, all = true;
            for (size_t i = 0; i < patchCount; ++i)
                if (patches[i]->slot == s) { covered = true; all = all && usable[i]; }
            if (!covered || !all) continue;
            const float one = 1.0f;
            char line[160];
            std::snprintf(line, sizeof(line), "SixM live pause: scale slot %d was at %d%% when engaging; %s", s, percent(slots[s]),
                          m.writeData(requestedScalesRva + 4u * s, &one, 4) ? "set to 100%" : "it could not be written");
            log(line);
        }
    }
    // Off for the session; every patch is put back as far as the memory allows.
    template <class Log> void fail(Memory &m, Log &&log, const char *what, const char *name) {
        char line[200];
        bool restored = true;
        for (size_t i = 0; i < patchCount; ++i)
            if (usable[i]) restored = setLive(m, *patches[i], false) && restored;
        std::snprintf(line, sizeof(line), "SixM live pause: off for this session, the game memory faulted while %s %s%s", what,
                      name, restored ? "" : " (some bytes could not be put back)");
        log(line);
        state = State::off;
        savesLive = false;
    }
    State state = State::unbound;
    bool usable[patchCount]{}, skipped[patchCount]{};
    uint64_t lastConnected{}, nextSources{}, lastAt{}, baseAt{};
    Snapshot last{}, base{};
    bool haveLast{}, haveBase{}, shownValid{}, savesLive{};
    int world{-1};
    Report shown{};
};
}  // namespace sixm::larp::live_pause

#ifdef _WIN32
#include <windows.h>
namespace sixm::larp::live_pause {
// The game image in this process (ViceHook's getGameBase()). Every access under SEH.
class ImageMemory {
public:
    explicit ImageMemory(void *base) : base(reinterpret_cast<uint64_t>(base)) {}
    bool read(uint64_t rva, void *out, size_t n) const noexcept { return base && peek(base + rva, out, n); }
    bool writeCode(uint64_t rva, uint8_t value) const noexcept {
        if (!base) return false;
        void *at = reinterpret_cast<void *>(base + rva);
        DWORD old = 0, ignored = 0;
        if (!VirtualProtect(at, 1, PAGE_EXECUTE_READWRITE, &old)) return false;
        const bool ok = poke(base + rva, value);
        VirtualProtect(at, 1, old, &ignored);
        FlushInstructionCache(GetCurrentProcess(), at, 1);
        return ok;
    }
    // Game data (writable already): a scale slot.
    bool writeData(uint64_t rva, const void *data, size_t n) const noexcept { return base && copyTo(base + rva, data, n); }

private:
    static bool copyTo(uint64_t address, const void *data, size_t n) noexcept {
        __try { std::memcpy(reinterpret_cast<void *>(address), data, n); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    static bool peek(uint64_t address, void *out, size_t n) noexcept {
        __try { std::memcpy(out, reinterpret_cast<const void *>(address), n); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    static bool poke(uint64_t address, uint8_t value) noexcept {
        __try { *reinterpret_cast<volatile uint8_t *>(address) = value; return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    uint64_t base;
};
}  // namespace sixm::larp::live_pause
#endif
