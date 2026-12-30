#pragma once
// SixM menu (F8, the Kerosene-based in-game menu, SixMMenu.asi) <-> network client. Plain records over the same
// Local\ mappings as the other Larp channels (observation_channel.hpp). Data only: no handles, bounded text.
//
// Requests and results (vehicle actions that every player must see): the network client owns both mappings for one
// admission, like the native pause page's FrontendActionRequest. The menu opens them for each use, writes one request
// per selection and reads the result of its newest serial. The client sends the matching online.freeroam.* UI method
// on its own permission-checked connection, once per serial, only for its live connection and a fresh stamp, and
// writes back the server's reply text. The server stays the authority: it checks the model against its catalogue and
// enforces one vehicle per player, replacing the previous one.
//
// Settings > Voice uses the voice chat's own records (shared/voice_settings.hpp: VoiceSettings and VoiceStatus, both
// owned by the network client).
//
// Online (the menu's top page): Open Chat and Leave Server are requests the client does itself (no server call);
// Players asks the server for online.players.list and the client writes the answer to MenuPlayers (client-owned),
// with the game position of each player this game has nearby, and each player's session (the target of the actions).
//
// Online > Players > a player (online.chat's player actions, 0.2.41): Set Waypoint, Teleport to Player and Spectate ask
// the server (online.players.waypoint / teleport / spectate {player: session}); Waypoint to Nearest Player is
// online.players.waypoint without a player. The server answers with a sentence and sends the game module what to do
// (online.player.waypoint / teleport / spectate events into the presentation record), from its own positions, so they
// work at any distance.
//
// Online > Apartments and Personal Vehicle (SixM Online): online.home.* and online.garage.* requests; the client writes
// the answers to MenuOnline (client-owned). Register This Vehicle first writes MenuVehicleLook (the car's paint and
// part slot items, read by the menu with the game's own natives) with the request's serial; the client sends those
// slots with that request only.
//
// Online > Emotes & Name Tags (SixM Online, online.social): online.social.emote / online.social.stop requests; the
// emote plays when the server sends it back (social_records.hpp). Show Name Tags is the menu's own SocialPrefs record.
//
// Online > Character (SixM Online character creator): online.creator.* requests; the client writes the answers (the
// saved look) to MenuCreator (client-owned). The creator mode itself (camera, preview person) is the game module's:
// creator_records.hpp.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <type_traits>
#include "../../shared/body_look.hpp"
#include "../../shared/look_pieces.hpp"

namespace sixm::larp {

enum class MenuAction : std::uint32_t {
    none = 0,
    spawnVehicle = 1,   ///< online.freeroam.spawn {model}: replaces the player's previous vehicle
    deleteVehicle = 2,  ///< online.freeroam.delete: the player's own spawned vehicle
    repairVehicle = 3,  ///< online.freeroam.repair
    lockVehicle = 4,    ///< online.freeroam.lock
    unlockVehicle = 5,  ///< online.freeroam.unlock
    heal = 6,           ///< online.freeroam.heal
    openChat = 7,       ///< the client opens the chat page (no server call)
    leaveServer = 8,    ///< the client leaves the server cleanly (no server call)
    listPlayers = 9,    ///< online.players.list: the answer goes to MenuPlayers
    leaveActivity = 10, ///< online.activities.leave: out of the race or activity you are in (leave mid-race)
    // SixM Online apartments (online.homes). Every answer is the apartment list: the client writes it to MenuOnline.
    listHomes = 11,     ///< online.home.get
    moveHome = 12,      ///< online.home.move {home_id}: MenuRequest::model carries the apartment id
    homeSpawnOn = 13,   ///< online.home.spawn {enabled: true}: start at home
    homeSpawnOff = 14,  ///< online.home.spawn {enabled: false}: start at the server spawn
    routeHome = 15,     ///< online.home.route: a GPS route home
    // SixM Online personal vehicle (online.garage). Every answer is the vehicle: the client writes it to MenuOnline.
    personalVehicle = 16,  ///< online.garage.get
    registerVehicle = 17,  ///< online.garage.register {slots}: the car the player drives, its look from MenuVehicleLook
    requestVehicle = 18,   ///< online.garage.request: delivered beside the player
    releaseVehicle = 19,   ///< online.garage.release: no longer the player's personal vehicle
    respawnRace = 20,      ///< online.races.respawn: back to the last checkpoint, facing the next one
    // SixM Online character creator (online.creator). Every answer is the look: the client writes it to MenuCreator.
    creatorGet = 21,       ///< online.creator.get
    creatorSet = 22,       ///< online.creator.set {model, fat?, muscle?, outfit?, type?, parts?, face?}: MenuRequest::model
                           ///< carries the person (catalogue id), MenuRequest::fat and muscle the body shape (menuShapeNone
                           ///< in fat: the saved one stays), MenuRequest::outfit one of the person's outfits (0: the saved
                           ///< one stays), MenuRequest::detail the body type, parts and face when hasDetail
    creatorReset = 23,     ///< online.creator.reset: back to the story character
    // SixM Online emotes (online.social): the server plays them on the player for everyone nearby.
    emote = 24,            ///< online.social.emote {emote}: MenuRequest::model carries the emote id
    emoteStop = 25,        ///< online.social.stop
    // SixM Online co-op missions (online.missions). Every answer is the mission list: MenuMissions (menu_missions.hpp).
    missionsList = 26,     ///< online.missions.list
    missionStart = 27,     ///< online.missions.start {mission_id}: MenuRequest::model carries the mission id
    missionReady = 28,     ///< online.missions.ready: ready or not ready in the mission's lobby
    // SixM Online minigolf (online.minigolf). The answers are plain results; the game is drawn by the game module.
    minigolfJoin = 40,     ///< online.minigolf.join: the nearest course's lobby (the server sets the GPS when too far)
    minigolfStart = 41,    ///< online.minigolf.start: start the lobby now (2 or more players)
    minigolfLeave = 42,    ///< online.minigolf.leave
    // Player actions (online.chat, 0.2.41): MenuRequest::model carries the other player's session (decimal digits).
    playerWaypoint = 43,   ///< online.players.waypoint {player}: the server sends the GPS waypoint to them (any distance)
    playerTeleport = 44,   ///< online.players.teleport {player}: the server sends where to place you
    playerSpectate = 45,   ///< online.players.spectate {player}: your camera follows them until you stop
    spectateStop = 46,     ///< online.players.spectate_stop
    nearestWaypoint = 47,  ///< online.players.waypoint without a player: the nearest other player
    blockPlayer = 48,      ///< online.players.block {player, blocked: true}: they can't teleport to or spectate you
    unblockPlayer = 49,    ///< online.players.block {player, blocked: false}
    // SixM Online homes for sale (online.property, 0.2.43): the server opens its Homes page (online.page.open).
    openHomes = 51,        ///< online.property.open (50 is feature/menu-policy's blockedFeature)
    // The server's menu policy (0.2.43, server/menu_policy.hpp): the player pressed a row or hotkey it blocks.
    blockedFeature = 50,   ///< sixm.menu.blocked {feature}: MenuRequest::model carries the feature's name; nothing to do
    // PvP protection (0.2.43, server/combat.cpp): no damage to or from other players while on; the server decides.
    pvpProtectionOn = 52,  ///< online.freeroam.pvp_protection {enabled: true}
    pvpProtectionOff = 53, ///< online.freeroam.pvp_protection {enabled: false}
    // SixM Online races (online.races, 0.2.43): F8 > Online > Races. Every answer is the race list: MenuRaces
    // (menu_races.hpp). Stopping in a start's circle joins too, decided by the server ([auto_join]).
    racesList = 54,        ///< online.races.list
    raceJoin = 55,         ///< online.races.join {race_id}: MenuRequest::model carries the race id
    raceLeave = 56,        ///< online.races.leave: out of the race the player is in (lobby, countdown, racing, finished)
    raceRoute = 57,        ///< online.races.route {race_id}: a GPS waypoint to the race's start
    spawnFlight = 58,
    openPage = 59,         ///< Online > Server Pages: MenuRequest::model carries the id of a page the server sent (menu_pages.hpp)
    // SixM Heroes (powers.freeroam): F8 > Online > Heroes. Every answer is the hero list: MenuHeroes (menu_heroes.hpp).
    heroesList = 60,       ///< powers.freeroam.state
    heroChoose = 61,       ///< powers.freeroam.choose {what}: MenuRequest::model carries a hero's id, "on" or "off"
};

/// Requests the client carries out itself.
inline bool menuActionLocal(MenuAction a) noexcept {
    return a == MenuAction::openChat || a == MenuAction::leaveServer || a == MenuAction::openPage;
}

/// One player of the server's list.
struct MenuPlayer {
    char name[48]{};
    std::int32_t pingMs{-1};  ///< as their own client reports it; -1 unknown
    std::uint8_t voice{};     ///< 0 unavailable, 1 off, 2 on, 3 talking
    std::uint8_t me{};        ///< this player
    std::uint8_t located{};   ///< x, y, z are set: this game has the player nearby
    std::uint8_t blocked{};   ///< you block their teleports and spectating (Block Teleports)
    float x{}, y{}, z{};      ///< the game's own coordinates (for a waypoint)
    char session[24]{};       ///< the player's session (decimal digits; "" from a server older than 0.2.41)
};

/// A session as the player actions send it: 1..20 decimal digits (the server's session ids).
inline bool menuSessionValid(const char *s) noexcept {
    if (!s) return false;
    std::size_t n = 0;
    for (; n < 21 && s[n]; ++n)
        if (s[n] < '0' || s[n] > '9') return false;
    return n > 0 && n <= 20;
}

/// Client -> menu: the server's player list and session facts (Online > Players, Server Info).
struct MenuPlayers {
    static constexpr auto channelName = L"MenuPlayers";
    static constexpr std::size_t maxPlayers = 32;
    static constexpr std::uint32_t currentVersion = 2;  // 2: each row's session (player actions, 0.2.41)
    std::uint32_t version{currentVersion}, pid{};
    std::uint64_t connection{};  ///< the live admission it belongs to (MenuResult::connection)
    std::uint64_t stamp{};       ///< client uptime (ms) of the last write
    std::uint64_t listedAt{};    ///< client uptime (ms) when the list arrived; 0: never
    std::uint32_t count{};       ///< rows used
    std::int32_t players{-1}, capacity{-1};  ///< the server's count and slots; -1 unknown
    std::int32_t myPingMs{-1};   ///< this client's measured round trip; -1 unknown
    char server[64]{};           ///< the server's name
    char profile[24]{};          ///< its UI profile ("online", "freeroam")
    char release[24]{};          ///< this SixM release (freeroam-version.json), "" when unknown
    char text[160]{};            ///< why the list failed, when it did
    std::array<MenuPlayer, maxPlayers> rows{};
};

/// MenuRequest::fat for a creatorSet that leaves the saved body shape as it is.
inline constexpr std::int16_t menuShapeNone = -32768;

struct MenuRequest {
    static constexpr auto channelName = L"MenuRequest";
    static constexpr std::size_t modelSize = 64;
    static constexpr std::uint32_t currentVersion = 3;  // 2: the creator's body type, parts and face (0.2.40);
                                                        // 3: the creator's pieces and tattoos (0.2.42)
    std::uint32_t version{currentVersion}, pid{};
    std::uint64_t connection{}, serial{}, stamp{};  ///< connection: from MenuResult; stamp: GetTickCount64()
    MenuAction action{MenuAction::none};
    std::int16_t fat{menuShapeNone}, muscle{};      ///< creatorSet: the body shape (fat -100..100, muscle -40..100)
    std::uint32_t outfit{};   ///< creatorSet: one of the person's outfits (creator_outfits.hpp; 0: the saved one stays)
    char model[modelSize]{};  ///< spawnVehicle: the catalogue model id (lower case letters, digits, _ and -)
    std::uint32_t hasDetail{};  ///< creatorSet: 1 sends `detail` (it replaces the saved one); 0 keeps the saved one
    look::ShapeDetail detail{};
    std::uint32_t hasPieces{};  ///< creatorSet (3): 1 sends `pieces` (they replace the saved ones); 0 keeps the saved ones
    look::Pieces pieces{};
};

struct MenuResult {
    static constexpr auto channelName = L"MenuResult";
    static constexpr std::size_t textSize = 160;
    std::uint32_t version{1}, pid{};
    std::uint64_t connection{};  ///< the live admission; 0 while offline. Requests must carry it.
    std::uint64_t serial{};      ///< the request this answers (0: none yet)
    std::uint64_t stamp{};       ///< client uptime (ms) of the last write: the client is alive while fresh
    std::uint32_t state{};       ///< 0 none, 1 sent (waiting for the server), 2 done, 3 refused, 4 failed (no reply)
    std::uint32_t reserved{};
    char text[textSize]{};       ///< what to tell the player (UTF-8)
};

static_assert(std::is_trivially_copyable_v<MenuRequest> && sizeof(MenuRequest) == 176 + 4 + sizeof(look::Pieces));
static_assert(std::is_trivially_copyable_v<MenuResult> && sizeof(MenuResult) == 200);

/// One paint or part slot of a vehicle and the mod item in it: the game's own hashes (_GET_CURRENT_MOD_ITEM_IN_SLOT_ON_VEHICLE
/// 0x5F92584040AFFA8B reads them, _ADD_MOD_ITEM_TO_VEHICLE 0xF8D9720AB9633C40 fits them; paint is slot PAINT1_COLOUR
/// 0xFDB508CB, PAINT2_COLOUR 0x96853611...).
struct MenuVehicleSlot {
    std::uint32_t slot{}, item{};
};

/// Menu -> client, written just before a registerVehicle request (owned by the client like MenuRequest): the look of the
/// car the player drives, as the menu read it from the game. The client sends it with the request of the same serial.
struct MenuVehicleLook {
    static constexpr auto channelName = L"MenuVehicleLook";
    static constexpr std::size_t maxSlots = 64;
    std::uint32_t version{1}, pid{};
    std::uint64_t serial{};       ///< the MenuRequest this belongs to
    std::uint64_t model{};        ///< the game's model key of the car (for the log)
    std::uint32_t count{};        ///< slots used
    std::uint32_t readFailed{};   ///< 1: the game gave no slot items; the server saves the model only
    std::array<MenuVehicleSlot, maxSlots> slots{};
};

/// One apartment of the server's list (online.home.get).
struct MenuHome {
    char id[32]{};       ///< the apartment id (online.home.move)
    char name[48]{};
    char area[40]{};     ///< "Downtown, Vice City"
    char tier[24]{};     ///< "Starter"
    char price[16]{};    ///< "Free" or "$120000"
    std::uint8_t current{};    ///< the player's home
    std::uint8_t available{};  ///< it can be chosen (a measured doorstep)
    std::uint8_t reserved[2]{};
};

/// Client -> menu: SixM Online's apartment list and the player's personal vehicle (Online > Apartments and Personal
/// Vehicle), from the server's answers. Owned by the client; the menu reads it.
struct MenuOnline {
    static constexpr auto channelName = L"MenuOnline";
    static constexpr std::size_t maxHomes = 16;
    std::uint32_t version{1}, pid{};
    std::uint64_t connection{};  ///< the live admission it belongs to (MenuResult::connection)
    std::uint64_t stamp{};       ///< client uptime (ms) of the last write
    std::uint64_t homesAt{};     ///< client uptime (ms) when the apartment list arrived; 0: never
    std::uint64_t vehicleAt{};   ///< client uptime (ms) when the personal vehicle answer arrived; 0: never
    std::uint32_t homeCount{};
    std::uint8_t haveHome{}, spawnAtHome{}, reserved[2]{};
    char text[160]{};            ///< why the apartment list failed, when it did
    std::array<MenuHome, maxHomes> homes{};
    std::uint32_t vehicleState{};  ///< 0 none, 1 in storage, 2 on the street, 3 destroyed
    std::uint32_t slotCount{};     ///< saved paint and part slots (slots)
    char vehicleModel[64]{};       ///< the catalogue model id
    char vehicleLabel[48]{};
    std::array<MenuVehicleSlot, MenuVehicleLook::maxSlots> slots{};
};
static_assert(std::is_trivially_copyable_v<MenuVehicleLook> && std::is_trivially_copyable_v<MenuOnline>);

/// Client -> menu: the character's saved look (Online > Character), from the server's answer to online.creator.*.
/// Owned by the client; the menu reads it.
struct MenuCreator {
    static constexpr auto channelName = L"MenuCreator";
    static constexpr std::uint32_t currentVersion = 3;  // 2: detail (0.2.40); 3: pieces (0.2.42)
    std::uint32_t version{currentVersion}, pid{};
    std::uint64_t connection{};  ///< the live admission it belongs to (MenuResult::connection)
    std::uint64_t stamp{};       ///< client uptime (ms) of the last write
    std::uint64_t lookAt{};      ///< client uptime (ms) when the answer arrived; 0: never
    std::uint64_t modelKey{};    ///< the person's 64-bit model key; 0: the story character
    std::uint8_t saved{};        ///< the character has a saved look (else the server prompts for one)
    std::uint8_t reserved[3]{};
    std::uint32_t people{};      ///< how many people the server offers
    char model[64]{};            ///< the person (catalogue id), "" for the story character
    char label[48]{};
    char body[8]{};              ///< "male", "female" or ""
    char text[160]{};            ///< why the request failed, when it did
    std::int16_t fat{}, muscle{};  ///< the saved body shape (0, 0: the person's own body)
    std::uint64_t changedAt{};   ///< when the server's look last changed (Unix ms, the server's clock); 0: unknown (no
                                 ///< look, a look saved before 0.2.39, or a server older than 0.2.39)
    std::uint32_t outfit{};      ///< the saved outfit: one of the person's own looks (creator_outfits.hpp; 0: none)
    std::uint32_t outfits{};     ///< how many outfits the server lists for the person
    look::ShapeDetail detail{};  ///< the saved body type, parts and face (shared/body_look.hpp)
    look::Pieces pieces{};       ///< the saved pieces and tattoos (3, shared/look_pieces.hpp)
};
static_assert(std::is_trivially_copyable_v<MenuCreator>);

/// Online > Players > a player: the actions online.chat answers (their refusals read "code: sentence").
inline bool menuPlayerAction(MenuAction a) noexcept {
    return a == MenuAction::playerWaypoint || a == MenuAction::playerTeleport || a == MenuAction::playerSpectate ||
           a == MenuAction::spectateStop || a == MenuAction::nearestWaypoint || a == MenuAction::blockPlayer ||
           a == MenuAction::unblockPlayer;
}

/// Actions whose answer is the character's look (MenuCreator).
inline bool menuCreatorAction(MenuAction a) noexcept {
    return a == MenuAction::creatorGet || a == MenuAction::creatorSet || a == MenuAction::creatorReset;
}
/// Actions whose answer is the apartment list (MenuOnline homes).
inline bool menuHomesAction(MenuAction a) noexcept {
    return a == MenuAction::listHomes || a == MenuAction::moveHome || a == MenuAction::homeSpawnOn ||
           a == MenuAction::homeSpawnOff || a == MenuAction::routeHome;
}
/// Actions whose answer is the personal vehicle (MenuOnline vehicle).
inline bool menuVehicleAction(MenuAction a) noexcept {
    return a == MenuAction::personalVehicle || a == MenuAction::registerVehicle || a == MenuAction::requestVehicle ||
           a == MenuAction::releaseVehicle;
}

inline const char *menuActionMethod(MenuAction a) noexcept {
    switch (a) {
    case MenuAction::spawnVehicle: return "online.freeroam.spawn";
    case MenuAction::spawnFlight: return "online.freeroam.flight";
    case MenuAction::deleteVehicle: return "online.freeroam.delete";
    case MenuAction::repairVehicle: return "online.freeroam.repair";
    case MenuAction::lockVehicle: return "online.freeroam.lock";
    case MenuAction::unlockVehicle: return "online.freeroam.unlock";
    case MenuAction::heal: return "online.freeroam.heal";
    case MenuAction::listPlayers: return "online.players.list";
    case MenuAction::leaveActivity: return "online.activities.leave";
    case MenuAction::respawnRace: return "online.races.respawn";
    case MenuAction::listHomes: return "online.home.get";
    case MenuAction::moveHome: return "online.home.move";
    case MenuAction::homeSpawnOn:
    case MenuAction::homeSpawnOff: return "online.home.spawn";
    case MenuAction::routeHome: return "online.home.route";
    case MenuAction::personalVehicle: return "online.garage.get";
    case MenuAction::registerVehicle: return "online.garage.register";
    case MenuAction::requestVehicle: return "online.garage.request";
    case MenuAction::releaseVehicle: return "online.garage.release";
    case MenuAction::creatorGet: return "online.creator.get";
    case MenuAction::creatorSet: return "online.creator.set";
    case MenuAction::creatorReset: return "online.creator.reset";
    case MenuAction::emote: return "online.social.emote";
    case MenuAction::emoteStop: return "online.social.stop";
    case MenuAction::missionsList: return "online.missions.list";
    case MenuAction::missionStart: return "online.missions.start";
    case MenuAction::missionReady: return "online.missions.ready";
    case MenuAction::minigolfJoin: return "online.minigolf.join";
    case MenuAction::minigolfStart: return "online.minigolf.start";
    case MenuAction::minigolfLeave: return "online.minigolf.leave";
    case MenuAction::playerWaypoint:
    case MenuAction::nearestWaypoint: return "online.players.waypoint";
    case MenuAction::playerTeleport: return "online.players.teleport";
    case MenuAction::playerSpectate: return "online.players.spectate";
    case MenuAction::spectateStop: return "online.players.spectate_stop";
    case MenuAction::blockPlayer:
    case MenuAction::unblockPlayer: return "online.players.block";
    case MenuAction::openHomes: return "online.property.open";
    case MenuAction::blockedFeature: return "sixm.menu.blocked";
    case MenuAction::pvpProtectionOn:
    case MenuAction::pvpProtectionOff: return "online.freeroam.pvp_protection";
    case MenuAction::racesList: return "online.races.list";
    case MenuAction::raceJoin: return "online.races.join";
    case MenuAction::raceLeave: return "online.races.leave";
    case MenuAction::raceRoute: return "online.races.route";
    case MenuAction::heroesList: return "powers.freeroam.state";
    case MenuAction::heroChoose: return "powers.freeroam.choose";
    default: return nullptr;
    }
}

/// A catalogue model id as the server's vehicle catalogue spells it: 1..63 of a-z, 0-9, '_' and '-'.
/// Nothing that could break out of the JSON string or the command line it is sent in.
inline bool menuModelValid(const char *model) noexcept {
    if (!model) return false;
    std::size_t n = 0;
    for (; n < MenuRequest::modelSize && model[n]; ++n) {
        const char c = model[n];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    }
    return n > 0 && n < MenuRequest::modelSize;
}

/// A look's slots as the server takes them: "SLOT:ITEM,..." with 8 upper-case hex digits each (online.garage parse_slots).
/// Empty items and slots are left out. False when it does not fit.
inline bool menuSlotsText(const MenuVehicleLook &look, char *out, std::size_t size) noexcept {
    if (!out || size == 0) return false;
    std::size_t at = 0;
    out[0] = 0;
    const std::size_t count = look.count < MenuVehicleLook::maxSlots ? look.count : MenuVehicleLook::maxSlots;
    for (std::size_t i = 0; i < count; ++i) {
        const MenuVehicleSlot &s = look.slots[i];
        if (!s.slot || !s.item) continue;
        const int n = std::snprintf(out + at, size - at, at ? ",%08X:%08X" : "%08X:%08X", unsigned(s.slot), unsigned(s.item));
        if (n <= 0 || std::size_t(n) >= size - at) return false;
        at += std::size_t(n);
    }
    return true;
}

/// The UI command the client sends for a request, or false when the request is not one to send. `look`: the car's slots
/// for registerVehicle (none: the model only).
inline bool menuCommand(const MenuRequest &r, char *out, std::size_t size, const MenuVehicleLook *look = nullptr) noexcept {
    const char *method = menuActionMethod(r.action);
    if (!method || !out || size == 0) return false;
    int n;
    if (r.action == MenuAction::spawnVehicle) {
        if (!menuModelValid(r.model)) return false;
        n = std::snprintf(out, size, R"(ui {"id":3,"method":"%s","params":{"model":"%s"}})", method, r.model);
    } else if (r.action == MenuAction::moveHome) {
        if (!menuModelValid(r.model)) return false;  // apartment ids are spelled like model ids
        n = std::snprintf(out, size, R"(ui {"id":3,"method":"%s","params":{"home_id":"%s"}})", method, r.model);
    } else if (r.action == MenuAction::creatorSet) {
        if (!menuModelValid(r.model)) return false;  // creator people are catalogue ids, spelled like model ids
        char outfit[24] = "";
        if (r.outfit) std::snprintf(outfit, sizeof outfit, R"(,"outfit":"%08X")", unsigned(r.outfit));
        // The detail (body type, parts, face) rides along when the menu sends one: ,"type":..,"parts":{..},"face":{..}.
        char detail[look::partSlots * 24 + look::faceSlots * 24 + 64] = "";
        if (r.hasDetail) {
            look::ShapeDetail d = r.detail;
            for (auto &v : d.parts) v = look::clampValue(v);
            for (auto &v : d.face) v = look::clampValue(v);
            detail[0] = ',';
            if (!look::writeDetailJson(d, detail + 1, sizeof(detail) - 1)) return false;
        }
        // The pieces and tattoos (0.2.42) ride along when the menu sends them: ,"pieces":{..},"ink":[..].
        char pieces[look::Pieces::maxPieces * 28 + look::Pieces::maxInk * 12 + 32] = "";
        if (r.hasPieces) {
            pieces[0] = ',';
            if (!look::writePiecesJson(r.pieces, pieces + 1, sizeof(pieces) - 1)) return false;
        }
        if (r.fat == menuShapeNone) {
            n = std::snprintf(out, size, R"(ui {"id":3,"method":"%s","params":{"model":"%s"%s%s%s}})", method, r.model, outfit,
                              detail, pieces);
        } else {
            const int fat = r.fat < -100 ? -100 : r.fat > 100 ? 100 : r.fat;
            const int muscle = r.muscle < -40 ? -40 : r.muscle > 100 ? 100 : r.muscle;
            n = std::snprintf(out, size, R"(ui {"id":3,"method":"%s","params":{"model":"%s","fat":%d,"muscle":%d%s%s%s}})",
                              method, r.model, fat, muscle, outfit, detail, pieces);
        }
    } else if (r.action == MenuAction::emote) {
        if (!menuModelValid(r.model)) return false;  // emote ids are spelled like model ids
        n = std::snprintf(out, size, R"(ui {"id":3,"method":"%s","params":{"emote":"%s"}})", method, r.model);
    } else if (r.action == MenuAction::raceJoin || r.action == MenuAction::raceRoute) {
        if (!menuModelValid(r.model)) return false;  // race ids are spelled like model ids
        n = std::snprintf(out, size, R"(ui {"id":3,"method":"%s","params":{"race_id":"%s"}})", method, r.model);
    } else if (r.action == MenuAction::heroChoose) {
        if (!menuModelValid(r.model)) return false;  // hero ids are spelled like model ids
        n = std::snprintf(out, size, R"(ui {"id":3,"method":"%s","params":{"what":"%s"}})", method, r.model);
    } else if (r.action == MenuAction::missionStart) {
        if (!menuModelValid(r.model)) return false;  // mission ids are spelled like model ids
        n = std::snprintf(out, size, R"(ui {"id":3,"method":"%s","params":{"mission_id":"%s"}})", method, r.model);
    } else if (r.action == MenuAction::playerWaypoint || r.action == MenuAction::playerTeleport ||
               r.action == MenuAction::playerSpectate) {
        if (!menuSessionValid(r.model)) return false;  // a session: digits only
        n = std::snprintf(out, size, R"(ui {"id":3,"method":"%s","params":{"player":"%s"}})", method, r.model);
    } else if (r.action == MenuAction::blockPlayer || r.action == MenuAction::unblockPlayer) {
        if (!menuSessionValid(r.model)) return false;
        n = std::snprintf(out, size, R"(ui {"id":3,"method":"%s","params":{"player":"%s","blocked":%s}})", method, r.model,
                          r.action == MenuAction::blockPlayer ? "true" : "false");
    } else if (r.action == MenuAction::blockedFeature) {
        if (!menuModelValid(r.model)) return false;  // feature names are spelled like model ids
        n = std::snprintf(out, size, R"(ui {"id":3,"method":"%s","params":{"feature":"%s"}})", method, r.model);
    } else if (r.action == MenuAction::homeSpawnOn || r.action == MenuAction::homeSpawnOff) {
        n = std::snprintf(out, size, R"(ui {"id":3,"method":"%s","params":{"enabled":%s}})", method,
                          r.action == MenuAction::homeSpawnOn ? "true" : "false");
    } else if (r.action == MenuAction::pvpProtectionOn || r.action == MenuAction::pvpProtectionOff) {
        n = std::snprintf(out, size, R"(ui {"id":3,"method":"%s","params":{"enabled":%s}})", method,
                          r.action == MenuAction::pvpProtectionOn ? "true" : "false");
    } else if (r.action == MenuAction::registerVehicle) {
        char slots[MenuVehicleLook::maxSlots * 18 + 1];
        if (!menuSlotsText(look ? *look : MenuVehicleLook{}, slots, sizeof(slots))) return false;
        n = std::snprintf(out, size, R"(ui {"id":3,"method":"%s","params":{"slots":"%s"}})", method, slots);
    } else {
        n = std::snprintf(out, size, R"(ui {"id":3,"method":"%s"})", method);
    }
    return n > 0 && std::size_t(n) < size;
}

/// Client -> menu: the server's F8 menu policy for this player (0.2.43, the "player.menu" event; server/menu_policy.hpp).
/// A game that has heard nothing keeps legacy features only. Bit i of `features` is
/// the server's feature i (menuFeatureNames, the server's order); a bit the menu does not know is ignored.
inline constexpr std::uint32_t legacyMenuMask = (1u << 14) - 1;
struct MenuPolicy {
    static constexpr auto channelName = L"MenuPolicy";
    static constexpr std::uint32_t currentVersion = 1;
    std::uint32_t version{currentVersion}, pid{};
    std::uint64_t connection{};  ///< the live admission it belongs to (MenuResult::connection)
    std::uint64_t stamp{};       ///< client uptime (ms) of the last write
    std::uint64_t serial{};      ///< goes up with each policy the server sends; 0: none for this admission
    std::uint32_t enabled{1};    ///< 0: F8 does nothing on this server (a toast says so once)
    std::uint32_t features{legacyMenuMask};
    char mode[16]{};             ///< "everyone", "roles" or "off", as the server said
};
inline constexpr const char *menuFeatureNames[] = {"teleport", "vehicle_spawn", "vehicle_tools", "god_mode", "never_wanted",
                                                   "weapons",  "noclip",        "freecam",       "sandbox",  "visuals",
                                                   "player_list", "spectate",   "appearance", "pvp_protection", "special_vehicles"};
inline constexpr int menuFeatureCount = int(sizeof(menuFeatureNames) / sizeof(menuFeatureNames[0]));

/// Both sides read the same system uptime clock. A stamp from the future or older than 5 s fails closed.
inline bool menuFresh(std::uint64_t stamp, std::uint64_t now) noexcept {
    return stamp != 0 && stamp <= now && now - stamp <= 5000;
}

/// Copies UTF-8 text into a fixed field, cut at a character boundary, always terminated.
inline void menuCopyText(char *dst, std::size_t size, const char *src) noexcept {
    if (!dst || size == 0) return;
    std::size_t n = src ? std::strlen(src) : 0;
    if (n >= size) {
        n = size - 1;
        while (n > 0 && (static_cast<unsigned char>(src[n]) & 0xC0) == 0x80) --n;  // never half a character
    }
    if (n) std::memcpy(dst, src, n);
    std::memset(dst + n, 0, size - n);
}
// What became of the newest vehicle the local player is to drive (0.2.38): the game module's vehicle host (owner,
// vehicle_host.inl) writes one report per outcome; the F8 menu reads it to tell the player and, when the game could
// not create the car the player asked for, to ask the server for the last one that worked (so a failed create never
// leaves the player with no car). Data only: model keys, no handles.
struct VehicleCreateReport {
    static constexpr auto channelName = L"VehicleCreateReport";
    enum State : std::uint32_t { none = 0, created = 1, failed = 2 };
    std::uint64_t serial{};  ///< changes with every report (0: none yet)
    std::uint64_t stamp{};   ///< GetTickCount64() of the report
    std::uint64_t model{};   ///< the model key the server asked for
    std::uint64_t entity{}, spawn{};
    std::uint32_t state{};
    char reason[64]{};       ///< failed: model_not_loaded, collision_unavailable, submission_refused, not_created
};

}  // namespace sixm::larp
