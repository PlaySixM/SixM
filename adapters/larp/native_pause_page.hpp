#pragma once
// Native pause page: what SixM writes into the title's script data store for the pause menu's
// Online > Current Session page. Kept free of natives so it can be tested on its own.
//
// How the page reaches the screen (docs/NATIVE_FRONTEND_PROVIDER.md):
// - The title's own scripts publish values for native screens with
//   _DATABINDING_ADD_DATA_CONTAINER_FROM_PATH_BY_HASH(null, name) and _DATABINDING_ADD_DATA_INT/BOOL_BY_HASH.
//   A screen binds them as ScriptDatastoreRoot.<container>.<field>; scriptbase's "wantedInfo" container is bound
//   that way by the wanted-level HUD. Names are hashed with their case kept.
// - The authored page binds ScriptDatastoreRoot.sixmSession.<field> below. Only ints and bools: free text
//   cannot be published safely from a plugin, so the page names the session type with its own labels.
// - The page's rows post SixM UI event channels, hashed like the title's own channels (lowercase joaat).
#include "native_frontend.h"
#include "native_frontend_wire.hpp"
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace sixm::larp::pause_page {

constexpr uint32_t joaat(std::string_view text, bool lower) {
    uint32_t h = 0;
    for (char c : text) {
        uint8_t b = static_cast<uint8_t>(c);
        if (lower && b >= 'A' && b <= 'Z') b = static_cast<uint8_t>(b + 32);
        h += b;
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    h += h << 15;
    return h;
}
constexpr uint32_t dataName(std::string_view name) { return joaat(name, false); }
constexpr uint32_t channel(std::string_view name) { return joaat(name, true); }

// The title's own wanted-level container proves the hashing of data names.
static_assert(dataName("wantedInfo") == 0xF790A7D4u && dataName("numberOfStarsVisible") == 0x1A2E8ECBu);

inline constexpr std::string_view containerName = "sixmSession";
inline constexpr std::string_view openChannel = "SIXM_PM_CURRENT_SESSION";
inline constexpr std::string_view backChannel = "SIXM_PM_SESSION_BACK";

enum Field : uint8_t {
    serverPlayers, capacity, roomPlayers,                      // ints, nonzero only when ready
    ready, waiting, offline, unavailable,                      // exactly one is true
    isPublic, isSolo, isInviteOnly,                            // at most one is true, only when ready
    // Online menu rows: each is enabled only while its action works (no dead options).
    canPlayOnline, canCurrentSession, canCreateCharacter, canMyCharacter, canFindSession, canInvitePlayer,
    canSoloSession, canInviteOnlySession, canActivities, canHome, canOnlineSettings, canLeaveOnline,
    joining,                                                   // Play Online sent; until admitted or it gives up
    fieldCount
};
struct FieldName {
    std::string_view name;
    bool isBool;
};
inline constexpr FieldName fields[fieldCount] = {
    {"serverPlayers", false}, {"capacity", false}, {"roomPlayers", false},
    {"ready", true}, {"waiting", true}, {"offline", true}, {"unavailable", true},
    {"isPublic", true}, {"isSolo", true}, {"isInviteOnly", true},
    {"canPlayOnline", true}, {"canCurrentSession", true}, {"canCreateCharacter", true}, {"canMyCharacter", true},
    {"canFindSession", true}, {"canInvitePlayer", true}, {"canSoloSession", true}, {"canInviteOnlySession", true},
    {"canActivities", true}, {"canHome", true}, {"canOnlineSettings", true}, {"canLeaveOnline", true},
    {"joining", true},
};


struct Values {
    int32_t v[fieldCount]{};
    friend bool operator==(const Values&, const Values&) = default;
};

// Online menu rows that act through the server: the row's event, its enable flag and the action the client sends
// (native_frontend_wire.hpp). The rest of the rows stay disabled until their services exist.
struct MenuAction {
    std::string_view channel;
    Field enabledBy;
    FrontendAction action;
};
inline constexpr MenuAction menuActions[] = {
    {"SIXM_PM_FIND_SESSION", canFindSession, FrontendAction::publicSession},
    {"SIXM_PM_SOLO_SESSION", canSoloSession, FrontendAction::soloSession},
    {"SIXM_PM_INVITE_ONLY_SESSION", canInviteOnlySession, FrontendAction::inviteOnlySession},
    {"SIXM_PM_HOME", canHome, FrontendAction::routeHome},
};

// Entry and exit. Play Online asks the launcher (which holds the signed-in session) to join with the open game;
// Leave Online asks the client to leave as the Online menu's Leave does. Each is offered only when it can work and
// only once until its outcome is known.
inline constexpr std::string_view playOnlineChannel = "SIXM_PM_PLAY_ONLINE";
inline constexpr std::string_view leaveOnlineChannel = "SIXM_PM_LEAVE_ONLINE";
// Create Character / My Character open the character creator (the F8 menu's Edit Appearance, with its camera and
// preview) once the pause menu has closed.
inline constexpr std::string_view createCharacterChannel = "SIXM_PM_CREATE_CHARACTER";
inline constexpr std::string_view myCharacterChannel = "SIXM_PM_MY_CHARACTER";
// Online Settings (shown as Voice Chat) opens the F8 menu's Voice page the same way.
inline constexpr std::string_view onlineSettingsChannel = "SIXM_PM_ONLINE_SETTINGS";
inline constexpr uint64_t joinTimeoutMs = 3 * 60 * 1000;   // the launcher's own join steps allow minutes
inline constexpr uint64_t leaveTimeoutMs = 30 * 1000;
struct MenuState {
    bool connected{}, joining{}, leaving{}, canRequestJoin{};
};
// The request the launcher reads from the host profile (sixm-native-request.json). stampMs is Unix time.
inline std::string playOnlineRequest(uint64_t serial, uint32_t pid, uint64_t stampMs) {
    char text[192];
    std::snprintf(text, sizeof(text),
                  "{\"schema\":\"sixm.native-request.v1\",\"action\":\"play_online\",\"serial\":%llu,\"pid\":%u,\"stamp\":%llu}",
                  static_cast<unsigned long long>(serial), pid, static_cast<unsigned long long>(stampMs));
    return text;
}

// What the Online menu offers now. Current Session works with or without a connection (it says which); the
// server actions only while the client reports a live admission.
inline void applyCapabilities(Values& v, const MenuState& s) {
    v.v[canCurrentSession] = 1;
    for (const auto& a : menuActions) v.v[a.enabledBy] = s.connected && !s.leaving ? 1 : 0;
    v.v[canPlayOnline] = !s.connected && !s.joining && s.canRequestJoin ? 1 : 0;
    v.v[canLeaveOnline] = s.connected && !s.leaving ? 1 : 0;
    v.v[canCreateCharacter] = v.v[canMyCharacter] = v.v[canOnlineSettings] = s.connected && !s.leaving ? 1 : 0;
    // The page's status: joining replaces "not connected"; an unavailable reply reads as waiting for the server.
    v.v[joining] = s.joining && !s.connected && !v.v[ready] ? 1 : 0;
    if (v.v[joining]) v.v[offline] = 0;
    if (v.v[unavailable]) v.v[waiting] = 1;
}

// No visit, or anything but a READY view, shows no numbers and no session type: a page never shows a
// value it cannot vouch for (the frontend contract's rule for the literal text applies here too).
inline Values fromView(const SixmNativePageViewV1* view) {
    Values out;
    const uint32_t state = view ? view->state : SIXM_PAGE_OFFLINE;
    switch (state) {
    case SIXM_PAGE_READY: out.v[ready] = 1; break;
    case SIXM_PAGE_WAITING: out.v[waiting] = 1; break;
    case SIXM_PAGE_UNAVAILABLE: out.v[unavailable] = 1; break;
    default: out.v[offline] = 1; return out;
    }
    if (state != SIXM_PAGE_READY) return out;
    const std::string_view mode(view->room_mode, sizeof(view->room_mode));
    const auto is = [&](std::string_view m) { return mode.substr(0, m.size()) == m && (m.size() == mode.size() || mode[m.size()] == 0); };
    out.v[isPublic] = is("public");
    out.v[isSolo] = is("solo");
    out.v[isInviteOnly] = is("invite_only");
    if (!out.v[isPublic] && !out.v[isSolo] && !out.v[isInviteOnly]) {
        out = {};
        out.v[unavailable] = 1;
        return out;
    }
    out.v[serverPlayers] = static_cast<int32_t>(view->server_players);
    out.v[capacity] = static_cast<int32_t>(view->server_capacity);
    out.v[roomPlayers] = static_cast<int32_t>(view->room_players);
    return out;
}

// One visit lasts until the page's Back, a new select, or this bound: a pause menu closed from the page
// itself posts no event, and the page's data requests must not continue for ever after it.
inline constexpr uint64_t visitLeaseMs = 10 * 60 * 1000;
inline constexpr uint64_t readIntervalMs = 250;

}  // namespace sixm::larp::pause_page
