// SixM Menu: SixM's side of the Kerosene-based F8 menu (sixm_menu.h). Built into SixMMenu.asi with the Kerosene fork's
// sources (third_party/kerosene/README.md). Runs on the menu's UI fiber.
#include "kerosene.h"
#include "sixm_menu.h"
#include "menu_pad.hpp"
#include "menu_bridge.hpp"
#include "social_bridge.hpp"
#include "quit_row.hpp"
#include "menu_pool.hpp"
#include "../larp/body_shape.hpp"
#include "../larp/face_shape.hpp"
#include "../larp/player_state_channel.hpp"  // 0.2.44: the Animations page's scenarios as player states
#include "../larp/arena_arms.hpp"  // the weapons an arena gives (arena_weapons_menu.inl)
#include "../../shared/player_orders.hpp"  // weapons by script (loadout_menu.inl)
#include "../larp/starter_weapons.hpp"  // 0.2.43: the server's starter weapons (starter_weapons_menu.inl)

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <map>
#include <memory>
#include <utility>

namespace sixm_menu {
namespace {
namespace larp = sixm::larp;
namespace orders = sixm::orders;

const char *const kGateText[] = {
    "Set by the SixM server: every player shares its clock.",
    "Set by the SixM server: every player shares its weather.",
    "Set by the SixM server: the traffic and the people around you are shared by everyone in the session.",
    "Your look is SixM's: change it in Online > Character > Edit Appearance. The server keeps it and shows it to everyone.",
    "Off in SixM Online: the people around you include other players.",
    "Story missions don't run in SixM Online.",
    "Off in SixM Online: only you would see this vehicle. Spawner > Vehicle Spawner asks the server for one everyone sees.",
    "Off in SixM Online: your money is the server's. Cash you pick up from people you take down counts (F4 bank).",
};

// ---- vehicles through the server -----------------------------------------------------------------------------------
struct Entry { const char *category, *model, *label; };
const Entry kCatalogue[] = {
#include "vehicle_catalogue.inc"
};

std::unique_ptr<sixm::menu::RequestPoster> g_poster;
std::string g_lastAnswer;
// 0.2.38: what the game made of the vehicle the player asked for (report 2026-12-14: a jet never appeared and
// the old car was gone). A failed create brings back the last land vehicle that worked (2026-12-16: never an
// aircraft, which may be what the player just died in), or none.
std::unique_ptr<sixm::menu::CreateReports> g_reports;
sixm::menu::SpawnFallback g_fallback;
sixm::menu::SpawnWatch g_spawnWatch;  // a spawn the server took that the game never showed
std::string g_bringBack;            // the catalogue id to ask for once the server's spawn cooldown allows
uint64_t g_spawnAskedAt = 0, g_bringBackAt = 0;
constexpr uint64_t kSpawnCooldownMs = 5500;  // vehicles.freeroam spawn_cooldown_s (5 s) and a margin

sixm::menu::RequestPoster &poster() {
    if (!g_poster) g_poster = std::make_unique<sixm::menu::RequestPoster>(GetCurrentProcessId(), GetTickCount64());
    return *g_poster;
}
const Entry *catalogueEntry(uint64_t key) {
    for (const Entry &e : kCatalogue)
        if (util::modelKey(e.model) == key) return &e;
    return nullptr;
}
const Entry *catalogueEntry(const char *model) {
    for (const Entry &e : kCatalogue)
        if (model && strcmp(e.model, model) == 0) return &e;
    return nullptr;
}
bool g_quietAnswer = false;  // the poster's next answer is shown on its page (lists), not notified
/// The server's menu policy blocks this request's feature: says so (unless quiet) and tells the server; nothing is sent.
bool policyStops(larp::MenuAction action, bool quiet = false);
/// A LOCKED row was pressed: the server hears of it (sixm.menu.blocked), at most once every 2 s per feature.
void reportLocked(const ui::Item &it);
void pumpMapFilter(uint64_t now);  // Online > Map Shows, below
void post(larp::MenuAction action, const char *model, const std::string &what, const larp::MenuVehicleLook *look = nullptr) {
    using Post = sixm::menu::RequestPoster::Post;
    if (policyStops(action)) return;
    const uint64_t now = GetTickCount64();
    switch (poster().post(action, model, now, look)) {
    case Post::posted:
        g_quietAnswer = false;
        g_lastAnswer = i18n::tr("asking the server...");
        util::notify("%s: asking the SixM server", what.c_str());
        if (action == larp::MenuAction::spawnVehicle) {
            g_fallback.asked(model, util::modelKey(model));
            g_spawnWatch.asked(util::modelKey(model));
            g_spawnAskedAt = now;
            g_bringBack.clear();  // the player chose: no automatic car on top of it
        }
        break;
    case Post::busy: util::notify("Still waiting for the server's answer to your last request"); break;
    case Post::offline: util::notify("Join a SixM server first: vehicles come from the server, so everyone sees them"); break;
    case Post::invalid: util::notify("%s isn't a model the SixM server knows", what.c_str()); break;
    }
}

// ---- Settings > Voice ----------------------------------------------------------------------------------------------
// The voice chat's own records (shared/voice_settings.hpp): the SixM client keeps the settings (voice.cfg) and says what
// is in effect and which devices it can use; the page shows that and proposes changes. Nothing is kept here.
namespace voice = sixm::voice;
std::unique_ptr<sixm::menu::VoiceLink> g_link;
voice::StatusRecord g_status{};       // the client's latest fresh status
bool g_have = false;                  // g_status is fresh: a client is there to change the settings with
uint64_t g_nextStatus = 0;
voice::Settings g_edit{};             // what the page shows and edits
int g_mode = 0;                       // the list: 0 Push to Talk, 1 Open Mic, 2 Off
int g_in = 100, g_out = 100, g_threshold = -40;
int g_mic = 0, g_spk = 0;             // 0: the Windows default, then the client's devices
bool g_waitingKey = false;

std::string deviceName(const voice::Device &d) {
    std::string name(d.name, strnlen(d.name, sizeof(d.name)));
    return name.empty() ? std::string(d.id, strnlen(d.id, sizeof(d.id))) : name;
}
template <size_t N>
std::vector<std::string> deviceOptions(const std::array<voice::Device, N> &list, uint32_t count) {
    std::vector<std::string> out{i18n::tr("Windows Default")};
    for (uint32_t i = 0; i < count && i < N; ++i) out.push_back(deviceName(list[i]));
    return out;
}
template <size_t N>
int deviceIndex(const std::array<voice::Device, N> &list, uint32_t count, const char *id) {
    if (!*id) return 0;
    for (uint32_t i = 0; i < count && i < N; ++i)
        if (strncmp(list[i].id, id, voice::deviceIdBytes) == 0) return int(i) + 1;
    return 0;
}
// The microphone recording now, and whether it stands in for the chosen one (unplugged or refused).
std::string micInUseText() {
    if (!g_have || !g_status.inputInUse.id[0]) return i18n::tr("none");
    const std::string name = deviceName(g_status.inputInUse);
    return g_status.inputFallback ? name + " " + i18n::tr("(yours isn't available)") : name;
}
std::string chosenMicName(const voice::StatusRecord &s) {
    for (uint32_t i = 0; i < s.inputCount && i < s.inputs.size(); ++i)
        if (strncmp(s.inputs[i].id, s.settings.inputDevice, voice::deviceIdBytes) == 0) return deviceName(s.inputs[i]);
    return i18n::tr("The microphone you chose");
}
// The page's rows from the settings in effect.
void fromSettings(const voice::Settings &s) {
    g_edit = s;
    g_mode = s.mode == voice::Mode::open ? 1 : s.mode == voice::Mode::off ? 2 : 0;
    g_in = s.inputVolume;
    g_out = s.outputVolume;
    g_threshold = s.openThresholdDb;
    g_mic = deviceIndex(g_status.inputs, g_status.inputCount, s.inputDevice);
    g_spk = deviceIndex(g_status.outputs, g_status.outputCount, s.outputDevice);
}
// The rows into a proposal for the client.
void propose() {
    if (!g_have || !g_link) return util::notify("Join a SixM server to change your voice settings");
    g_edit.mode = g_mode == 1 ? voice::Mode::open : g_mode == 2 ? voice::Mode::off : voice::Mode::pushToTalk;
    g_edit.inputVolume = uint8_t(std::max(0, std::min(200, g_in)));
    g_edit.outputVolume = uint8_t(std::max(0, std::min(200, g_out)));
    g_edit.openThresholdDb = int8_t(std::max(-70, std::min(-10, g_threshold)));
    const auto pick = [](char *dst, const std::array<voice::Device, voice::StatusRecord::maxDevices> &list, uint32_t count, int idx) {
        std::memset(dst, 0, voice::deviceIdBytes);
        if (idx > 0 && uint32_t(idx) <= count && uint32_t(idx) <= list.size())
            std::memcpy(dst, list[size_t(idx - 1)].id, strnlen(list[size_t(idx - 1)].id, voice::deviceIdBytes - 1));
    };
    pick(g_edit.inputDevice, g_status.inputs, g_status.inputCount, g_mic);
    pick(g_edit.outputDevice, g_status.outputs, g_status.outputCount, g_spk);
    if (!g_link->propose(g_edit, g_status.settingsSerial, GetTickCount64()))
        util::notify("The SixM client didn't take the voice settings: try again");
}
// ---- Online ------------------------------------------------------------------------------------------------------
larp::MenuPlayers g_players{};        // the client's latest copy of the server's list (fresh only)
bool g_haveList = false;
uint64_t g_listedAt = 0, g_nextPlayers = 0, g_askedAt = 0;
int g_playersMenu = -1, g_infoMenu = -1, g_controlsMenu = -1;
std::string g_leftServer;             // the server Leave Server was pressed on
uint64_t g_leaveArmedAt = 0;          // Leave Server: the first press, waiting for the second
int g_onlineMenu = -1;
// Respawn at Checkpoint and Leave Race show only in a race (the client's presentation record, read every 250 ms);
// Leave Race and Leave Mission ask for a second press (0.2.41).
sixm::menu::RaceState g_race{};
uint64_t g_nextRace = 0;
sixm::menu::PressTwice g_leaveRace, g_leaveMission;
std::unique_ptr<sixm::menu::KeysLink> g_keys;
sixm::keys::KeyStatusRecord g_keyStatus{};
bool g_haveKeys = false;
uint64_t g_nextKeys = 0;
const char *g_waitingFor = nullptr;   // the Controls row waiting for a key

std::string fieldText(const char *s, size_t n) { return std::string(s, strnlen(s, n)); }
std::string voiceWord(uint8_t v) { return v == 3 ? "talking" : v == 2 ? "voice on" : v == 1 ? "voice off" : "no voice"; }
std::string pingWord(int32_t ms) { return ms < 0 ? std::string("-- ms") : util::fmt("%d ms", ms); }
// A request the poster didn't send: another one is still being answered, or there is no server to send it to.
void notPosted(sixm::menu::RequestPoster::Post p, const char *offline) {
    using Post = sixm::menu::RequestPoster::Post;
    if (p == Post::busy) util::notify("Still waiting for the server's answer to your last request");
    else util::notify("%s", offline);
}
void askPlayers() {
    if (poster().waiting() || policyStops(larp::MenuAction::listPlayers, true)) return;
    if (poster().post(larp::MenuAction::listPlayers, nullptr, GetTickCount64()) == sixm::menu::RequestPoster::Post::posted) {
        g_askedAt = GetTickCount64();
        g_quietAnswer = true;
    }
}

// ---- Online > Apartments and Personal Vehicle (SixM Online: online.homes, online.garage) --------------------------
// The client writes the server's answers to MenuOnline; these pages show them and post the actions.
larp::MenuOnline g_online{};
bool g_haveOnline = false;
uint64_t g_homesAt = 0, g_vehicleAt = 0, g_nextOnline = 0, g_vehicleAskedAt = 0;
int g_homesMenu = -1, g_vehicleMenu = -1;
uint64_t g_releaseArmedAt = 0;

/// A list request whose answer the page shows (no notification).
void askQuiet(larp::MenuAction action) {
    if (poster().waiting()) return;
    if (poster().post(action, nullptr, GetTickCount64()) == sixm::menu::RequestPoster::Post::posted) g_quietAnswer = true;
}
uint64_t g_homesAskedAt = 0;
void askHomes() {
    g_homesAskedAt = GetTickCount64();
    askQuiet(larp::MenuAction::listHomes);
}
void askVehicle() {
    g_vehicleAskedAt = GetTickCount64();
    askQuiet(larp::MenuAction::personalVehicle);
}

// Paint and parts are mod items in slots (docs research-native-ui 5.3): read with _GET_CURRENT_MOD_ITEM_IN_SLOT_ON_VEHICLE,
// fitted with _ADD_MOD_ITEM_TO_VEHICLE (the last argument false), taken off with _REMOVE_MOD_ITEM_FROM_VEHICLE. Only these
// natives: no game memory is read here. 0x9CD285459F2C40F9 is not a colour getter in this game.
constexpr uint64_t kGetModItem = 0x5F92584040AFFA8Bull;
constexpr uint64_t kAddModItem = 0xF8D9720AB9633C40ull;
constexpr uint64_t kRemoveModItem = 0xBAF45734DD937C4Eull;
// PAINT1_COLOUR, PAINT2_COLOUR, PAINT3_COLOUR and the secondary paint: read first, so they are never cut off.
constexpr uint32_t kPaintSlots[] = {0xFDB508CBu, 0x96853611u, 0x5A3D8325u, 0x32A87BF6u};

int64_t readModItem(Vehicle v, uint32_t slot) {
    if (!game::nativeOk(kGetModItem)) return -1;
    const uint32_t r = vh::invoke<uint32_t>(kGetModItem, v, uint64_t(slot));
    return r == slot ? -1 : int64_t(r);  // the slot's own hash back: unknown
}
struct GameLook : sixm::menu::LookGame {
    Vehicle v;
    explicit GameLook(Vehicle car) : v(car) {}
    int64_t read(uint32_t slot) override { return readModItem(v, slot); }
    void remove(uint32_t item) override {
        if (game::nativeOk(kRemoveModItem)) vh::invoke<void>(kRemoveModItem, v, uint64_t(item));
    }
    void fit(uint32_t item) override {
        if (game::nativeOk(kAddModItem)) vh::invoke<void>(kAddModItem, v, uint64_t(item), uint64_t(0), uint64_t(0));
    }
};

/// The look of the car the player is in: the paint slots, then every slot the menu's part list names. Unknown and empty
/// slots are left out; none read means the server saves the model only (logged).
void captureLook(Vehicle v, larp::MenuVehicleLook &out) {
    out = {};
    out.model = game::modelOf(v);
    std::vector<uint32_t> slots(std::begin(kPaintSlots), std::end(kPaintSlots));
    for (uint32_t s : vshop::knownSlots())
        if (std::find(slots.begin(), slots.end(), s) == slots.end()) slots.push_back(s);
    uint32_t unknown = 0;
    for (uint32_t s : slots) {
        if (out.count == out.slots.size()) break;
        const int64_t item = readModItem(v, s);
        if (item < 0) { ++unknown; continue; }
        if (item == 0) continue;
        out.slots[out.count++] = {s, uint32_t(item)};
    }
    out.readFailed = out.count == 0 ? 1 : 0;
    if (out.readFailed)
        util::log("sixm: personal vehicle 0x%016llX: no paint or part slot could be read (%u unknown of %zu): the model only is saved",
                  (unsigned long long)out.model, unknown, slots.size());
    else
        util::log("sixm: personal vehicle 0x%016llX: %u paint and part slots read (%u unknown of %zu)", (unsigned long long)out.model,
                  out.count, unknown, slots.size());
}
void registerThisVehicle() {
    const Vehicle v = game::vehicle();
    if (!game::exists(v)) return util::notify("Get in the vehicle you want as your personal vehicle first");
    larp::MenuVehicleLook look{};
    captureLook(v, look);
    post(larp::MenuAction::registerVehicle, nullptr, i18n::tr("Register This Vehicle"), &look);
}

// The saved look goes back on the personal vehicle in this game: when the player sits in a car of its model while it is
// on the street, once per car; checked 0.4 s later and fitted again once. Other players see the plain model for now.
Vehicle g_lookCar{};
uint64_t g_lookCheckAt = 0, g_nextLook = 0;
int g_lookTries = 0;
sixm::menu::LookResult g_lookFirst{};
void lookTick(uint64_t now) {
    if (now < g_nextLook) return;
    g_nextLook = now + (g_lookCheckAt ? 100 : 500);
    if (!g_haveOnline || g_online.vehicleState != 2 || !g_online.slotCount || !g_online.vehicleModel[0]) return;
    const Vehicle v = game::vehicle();
    if (!game::exists(v)) return;
    if (game::modelOf(v) != util::modelKey(fieldText(g_online.vehicleModel, sizeof(g_online.vehicleModel)))) return;
    GameLook g(v);
    if (v != g_lookCar) {
        g_lookCar = v;
        g_lookTries = 0;
        g_lookFirst = sixm::menu::applyLook(g, g_online.slots.data(), g_online.slotCount);
        g_lookCheckAt = g_lookFirst.fitted ? now + 400 : 0;
        return;
    }
    if (!g_lookCheckAt || now < g_lookCheckAt) return;
    const uint32_t held = sixm::menu::lookHeld(g, g_online.slots.data(), g_online.slotCount);
    if (held < g_lookFirst.asked && g_lookTries++ < 1) {
        sixm::menu::applyLook(g, g_online.slots.data(), g_online.slotCount);
        g_lookCheckAt = now + 400;
        return;
    }
    g_lookCheckAt = 0;
    util::log("sixm: personal vehicle look: %u of %u slots hold their saved item (%u fitted, %u were unknown)", held,
              g_lookFirst.asked, g_lookFirst.fitted, g_lookFirst.unknown);
    util::notify(held == g_lookFirst.asked ? "Your personal vehicle's paint and parts are on"
                                           : "Your personal vehicle's paint and parts: %u of %u went on", held, g_lookFirst.asked);
}
// ---- Online > Character (SixM Online character creator: online.creator) -----------------------------------------------
// The server keeps the look (MenuCreator, from online.creator.*); the game module runs the creator mode (camera, preview
// person: creator_records.hpp) while the Edit Appearance page is open. GTA VI has no face sliders: a face is one of the
// game's own people (creator_catalogue.hpp).
larp::MenuCreator g_look{};
bool g_haveLook = false;
uint64_t g_lookAt = 0, g_nextLookRead = 0, g_nextCreatorStatus = 0, g_storyArmedAt = 0;
int g_characterMenu = -1, g_creatorMenu = -1;
int g_faceShapeMenu = -1, g_bodyPartsMenu = -1;  // Edit Appearance's own pages (0.2.40): the creator stays open on them
std::unique_ptr<sixm::menu::CreatorLink> g_creator;
int g_body = 0, g_face = 0, g_view = 0, g_turn = 0;  // Body 0 Male 1 Female; Camera 0 Auto 1 Face 2 Body 3 Full
int g_fat = 0, g_muscle = 0;  // Body Fat -100..100 and Muscle -40..100, on top of the person's own body (body_shape.hpp)
// Body type, per-part body and face (0.2.40, shared/body_look.hpp): -100..100 each, on top of the person's own.
int g_type = 0;
int g_parts[sixm::look::partCount] = {}, g_faceVals[sixm::look::faceCount] = {};
int g_outfit = 0;             // the chosen person's outfit (0-based, creator_outfits.hpp): one of their own looks
uint32_t g_framed = ~0u;  // the view last asked of the creator (Auto follows the highlighted row)
larp::CreatorStatus g_creatorStatus{};
bool g_haveCreatorStatus = false;
std::string g_creatorSaid;  // the last creator message notified (each said once)

// ---- Online > Missions (SixM Online co-op missions: online.missions) ---------------------------------------------------
// The client writes the server's answers to MenuMissions (menu_missions.hpp); the page shows the missions, the lobby the
// player is in, and posts Start (or join), Ready and Leave. The server decides everything: caps, lobbies and rewards.
larp::MenuMissions g_missions{};
bool g_haveMissions = false;
uint64_t g_missionsAt = 0, g_nextMissions = 0, g_missionsAskedAt = 0;
int g_missionsMenu = -1;
int g_minigolfMenu = -1;  // F8 > Online > Minigolf (online.minigolf): join, start now, leave
void askMissions() {
    g_missionsAskedAt = GetTickCount64();
    askQuiet(larp::MenuAction::missionsList);
}

// ---- Online > Races (SixM Online races: online.races, 0.2.43) -----------------------------------------------------------
// Joining a race is only ever on purpose (0.2.43): this page, stopping in a start's circle for 5 s, or /race join.
// The client writes the server's answers to MenuRaces (menu_races.hpp); the page lists every race (players joined /
// needed, the distance to its start, its state) and a race's page posts Join, Leave and a GPS waypoint to its start.
// The server decides everything: two racers in separate cars, the grid, the countdown.
larp::MenuRaces g_races{};
// Online > Server Pages: what the server sent (menu_pages.hpp).
larp::MenuPages g_pages{};
int g_pagesMenu = -1;
uint64_t g_nextPages = 0;
// Online > Heroes: the server's heroes (powers.freeroam, menu_heroes.hpp). The row shows where the server sent that resource's page.
larp::MenuHeroes g_heroes{};
bool g_haveHeroes = false;
int g_heroesMenu = -1;
uint64_t g_heroesAt = 0;
bool serverHasHeroes() {
    for (uint32_t i = 0; i < g_pages.count; ++i)
        if (fieldText(g_pages.rows[i].id, sizeof(g_pages.rows[i].id)) == larp::menuHeroesPage) return true;
    return false;
}
void askHeroes() { askQuiet(larp::MenuAction::heroesList); }
sixm::menu::PressTwice g_quitGame;
sixm::menu::QuitRow g_quitRow;  // while the game closes: what holds it up, and the same row stops it
uint64_t g_nextQuit = 0;
bool g_haveRaces = false;
uint64_t g_racesAt = 0, g_nextRaces = 0, g_racesAskedAt = 0;
int g_racesMenu = -1, g_raceMenu = -1;
struct RacePick { std::string id, name; } g_racePick;
sixm::menu::PressTwice g_leaveRacePage;
void askRaces() {
    g_racesAskedAt = GetTickCount64();
    askQuiet(larp::MenuAction::racesList);
}
const larp::MenuRace *raceRow(const std::string &id) {
    if (!g_haveRaces) return nullptr;
    for (uint32_t i = 0; i < g_races.count && i < g_races.rows.size(); ++i)
        if (id == fieldText(g_races.rows[i].id, sizeof(g_races.rows[i].id))) return &g_races.rows[i];
    return nullptr;
}

sixm::menu::CreatorLink &creatorLink() {
    if (!g_creator) g_creator = std::make_unique<sixm::menu::CreatorLink>(GetCurrentProcessId(), GetTickCount64());
    return *g_creator;
}
char bodyChar() { return g_body == 1 ? 'f' : 'm'; }
// Body Fat and Muscle need the game build the game module's body_shape.hpp knows (checked once, reads only): else the
// rows are N/A and Save sends the shape the server has.
const char *bodyBlocked() {
    static int state = 0;
    static const char *why = nullptr;
    if (!state) {
        larp::body_shape::ImageMemory memory{reinterpret_cast<uint64_t>(getGameBase())};
        why = larp::body_shape::Chain<larp::body_shape::ImageMemory>{memory, memory.base}.gate();
        state = why ? -1 : 1;
        if (why) util::log("sixm: creator: Body Fat and Muscle are off: %s", why);
    }
    return why;
}
sixm::look::ShapeDetail shapeDetail() {
    sixm::look::ShapeDetail d{};
    d.type = uint8_t(std::clamp(g_type, 0, int(sixm::look::custom)));
    for (int i = 0; i < sixm::look::partCount; ++i) d.parts[i] = sixm::look::clampValue(g_parts[i]);
    for (int i = 0; i < sixm::look::faceCount; ++i) d.face[i] = sixm::look::clampValue(g_faceVals[i]);
    return d;
}
void loadDetail(const sixm::look::ShapeDetail &d) {
    g_type = d.type < sixm::look::typeCount ? d.type : int(sixm::look::custom);
    for (int i = 0; i < sixm::look::partCount; ++i) g_parts[i] = d.parts[i];
    for (int i = 0; i < sixm::look::faceCount; ++i) g_faceVals[i] = d.face[i];
}
void previewShape() { creatorLink().shape(g_fat, g_muscle, shapeDetail()); }
// The face shape needs the game module's pose hook (face_shape.hpp): the same build gate, read here once (reads only),
// and what the game module says once it tried (CreatorStatus::face). Else the rows are N/A.
const char *faceBlocked() {
    if (const char *why = bodyBlocked()) return why;
    static int state = 0;
    static const char *why = nullptr;
    if (!state) {
        larp::body_shape::ImageMemory memory{reinterpret_cast<uint64_t>(getGameBase())};
        why = larp::face_shape::gate(memory, memory.base, true);
        state = why ? -1 : 1;
        if (why) util::log("sixm: creator: Face Shape is off: %s", why);
    }
    if (why) return why;
    static std::string said;
    if (g_haveCreatorStatus && g_creatorStatus.face < 0) {
        said = fieldText(g_creatorStatus.faceWhy, sizeof(g_creatorStatus.faceWhy));
        return said.empty() ? "the game module could not draw it" : said.c_str();
    }
    return nullptr;
}
int creatorTab(int page);
bool creatorPage(int page) { return page >= 0 && (creatorTab(page) >= 0 || page == g_creatorMenu || page == g_faceShapeMenu || page == g_bodyPartsMenu); }
std::string shapeText(int v) { return v ? util::fmt("%+d%%", v) : i18n::tr("Own"); }
// Group: which of the game's people the Face list shows (creator_catalogue.hpp CreatorFace::group); All by default.
int g_group = 0;
// The "Show" filter (0.2.42: everyone the game has, creator_catalogue.hpp groups).
const std::vector<std::string> kGroups = {"Everyone", "Online", "Young", "Adult", "Middle-aged", "Older", "Gangs",
                                          "Police & Security", "Workers", "Beach & Sport", "Nightlife"};
char groupChar() {
    static const char g[] = {0, 'p', 'y', 'x', 'm', 'o', 'g', 'l', 'w', 'b', 'n'};
    return g[std::clamp(g_group, 0, int(sizeof g) - 1)];
}
// The creator's tabs (0.2.42, after the reference creator): each its own page, Q / E (pad LB / RB) move between them;
// the creator stays open on every one. You is Edit Appearance itself, Face the face shape page.
const std::vector<std::string> kCreatorTabs = {"You", "Face", "Tops", "Legs", "Shoes", "Extras", "Ink", "Finish"};
int g_tabPages[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
int g_tabStepAsk = 0;  // a Next row asked to move a tab on: the per-frame tab code moves (not from inside the row)
int creatorTab(int page) {
    for (int i = 0; i < 8; ++i)
        if (page >= 0 && g_tabPages[i] == page) return i;
    return -1;
}
// The pieces and tattoos on the page (shared/look_pieces.hpp), and each slot row's choice (0 their own, 1 taken off,
// 2.. a piece of the slot's list) and colour.
sixm::look::Pieces g_pieces{};
int g_slotRow[larp::creatorSlotCount] = {}, g_colourRow[larp::creatorSlotCount] = {};
int g_inkRow[sixm::look::Pieces::maxInk + 1] = {}, g_inkColourRow[sixm::look::Pieces::maxInk] = {};
int g_orbitYaw = 0, g_orbitPitch = 0, g_zoom = 100;  // look around
// A first-time character (0.2.42, the reference creator's flow): the creator opens by itself once the player is in the
// world, after a short intro; its first Save shows the welcome card. Once per admission.
bool g_introNext = false;
uint64_t g_autoOpenedFor = 0;
const larp::CreatorFace *chosenFace() { return larp::creatorFaceOf(bodyChar(), size_t(std::max(0, g_face)), groupChar()); }
uint64_t g_lookAskedAt = 0;
void askLook() {
    g_lookAskedAt = GetTickCount64();
    askQuiet(larp::MenuAction::creatorGet);
}
// Outfit: one of the chosen person's own looks (creator_outfits.hpp, generated from the game's ped catalogues). A person
// starts on the saved outfit when it is the saved person, else on their first.
uint32_t chosenOutfit() {
    const larp::CreatorFace *f = chosenFace();
    return f ? larp::creatorOutfitAt(f->key, size_t(std::max(0, g_outfit))) : 0u;
}
int savedOutfitIndex(uint64_t key) {
    if (!g_haveLook || !g_look.saved || g_look.modelKey != key) return 0;
    return std::max(0, larp::creatorOutfitIndex(key, g_look.outfit));
}
void previewOutfit() { creatorLink().outfit(chosenOutfit()); }
void previewPieces() { creatorLink().pieces(g_pieces); }
void previewChoice() {
    if (const larp::CreatorFace *f = chosenFace()) {
        creatorLink().show(f->key);
        g_outfit = savedOutfitIndex(f->key);
        previewOutfit();
        g_pieces.fitTo(f->body);  // a new person keeps the pieces that fit their body
        previewPieces();
    }
}
std::string outfitText(uint64_t key, uint32_t outfit) {
    const int i = larp::creatorOutfitIndex(key, outfit);
    const size_t n = larp::creatorOutfits(key);
    return i < 0 ? i18n::tr("As the game picks") : util::fmt("%s %d/%zu", i18n::tr("Outfit").c_str(), i + 1, n);
}
std::string lookText() {
    if (!g_haveLook || !g_look.lookAt) return i18n::tr("--");
    if (!g_look.saved) return i18n::tr("Not created yet");
    if (!g_look.model[0]) return i18n::tr("Story character");
    const std::string label = fieldText(g_look.label, sizeof(g_look.label));
    const std::string body = fieldText(g_look.body, sizeof(g_look.body));
    return body.empty() ? label : label + " (" + i18n::tr(body.c_str()) + ")";
}
// The look on the page as Save sends it (and leaving the page with changes: menu_bridge.hpp creatorLeave).
struct LookRequest {
    const larp::CreatorFace *face{};
    bool shape{};  // the body rows are on: the shape goes with the person (else the server keeps the saved one)
    int fat{}, muscle{};
    sixm::look::ShapeDetail detail{};
    uint32_t outfit{};
    sixm::look::Pieces pieces{};  // the pieces and tattoos (0.2.42)
};
LookRequest pageRequest() {
    LookRequest r;
    r.face = chosenFace();
    r.shape = !bodyBlocked();
    r.fat = g_fat;
    r.muscle = g_muscle;
    r.detail = shapeDetail();
    r.outfit = chosenOutfit();
    r.pieces = g_pieces;
    return r;
}
sixm::menu::CreatorPageLook pageLook() {
    const LookRequest r = pageRequest();
    sixm::menu::CreatorPageLook l;
    l.person = r.face ? r.face->key : 0;
    l.outfit = r.outfit;
    l.pieces = r.pieces;
    l.shape = r.shape;
    l.fat = r.fat;
    l.muscle = r.muscle;
    l.detail = r.detail;
    return l;
}
// The page's rows when it opened: Discard Changes puts them back; leaving with a different look saves it.
struct PageRows {
    int body{}, group{}, face{}, outfit{}, fat{}, muscle{}, type{};
    int parts[sixm::look::partCount]{}, faceVals[sixm::look::faceCount]{};
    sixm::look::Pieces pieces{};
};
PageRows g_openedRows{};
sixm::menu::CreatorPageLook g_openedLook{};
// 0.2.43 auto-save (menu_bridge.hpp CreatorAutoSave): each change is saved by itself 1 s after the last one; the tab
// titles end with the state (Saving / Saved / Couldn't save, retrying). g_creatorFirst: this visit makes a first look
// (the welcome card and the step rows keep saying so even once an auto-save stored it).
sixm::menu::CreatorAutoSave g_autoSave;
bool g_autoAnswer = false, g_creatorFirst = false;
std::string g_tabTitle[8], g_autoShown;
PageRows pageRows() {
    PageRows r;
    r.body = g_body, r.group = g_group, r.face = g_face, r.outfit = g_outfit, r.fat = g_fat, r.muscle = g_muscle, r.type = g_type;
    std::copy(std::begin(g_parts), std::end(g_parts), r.parts);
    std::copy(std::begin(g_faceVals), std::end(g_faceVals), r.faceVals);
    r.pieces = g_pieces;
    return r;
}
void restoreRows(const PageRows &r) {
    g_body = r.body, g_group = r.group, g_face = r.face, g_outfit = r.outfit, g_fat = r.fat, g_muscle = r.muscle, g_type = r.type;
    std::copy(std::begin(r.parts), std::end(r.parts), g_parts);
    std::copy(std::begin(r.faceVals), std::end(r.faceVals), g_faceVals);
    g_pieces = r.pieces;
}

/// Opens the creator on the saved look (its body and face), else on the person the player is now, else the first man.
void openCreator() {
    const larp::CreatorFace *start = g_haveLook && g_look.saved ? larp::creatorFaceByKey(g_look.modelKey) : nullptr;
    if (!start) start = larp::creatorFaceByKey(game::modelOf(game::me()));
    if (start) {
        g_body = start->body == 'f' ? 1 : 0;
        g_group = 0;
        g_face = std::max(0, larp::creatorFaceIndex(start->key));
    } else {
        g_face = 0;
    }
    g_turn = 0;
    g_view = 0;  // Auto: the camera frames what the highlighted row changes
    g_fat = g_haveLook && g_look.saved ? g_look.fat : 0;
    g_muscle = g_haveLook && g_look.saved ? g_look.muscle : 0;
    loadDetail(g_haveLook && g_look.saved ? g_look.detail : sixm::look::ShapeDetail{});
    g_creatorSaid.clear();
    g_framed = ~0u;
    const larp::CreatorFace *f = chosenFace();
    g_outfit = f ? savedOutfitIndex(f->key) : 0;
    g_pieces = g_haveLook && g_look.saved && f && g_look.modelKey == f->key ? g_look.pieces : sixm::look::Pieces{};
    g_orbitYaw = g_orbitPitch = 0;
    g_zoom = 100;
    // The title: where you are in the 8 steps (0.2.42 test: the steps were not obvious). A character without a
    // look creates one ("Create: Step 3 of 8 Tops"); else it is edited.
    const char *mode = g_haveLook && g_look.saved ? "Edit" : "Create";
    g_creatorFirst = !(g_haveLook && g_look.saved);
    g_autoShown.clear();
    for (int t = 0; t < 8; ++t) {
        g_tabTitle[t] = util::fmt("%s: Step %d of 8  %s", mode, t + 1, kCreatorTabs[size_t(t)].c_str());
        if (g_tabPages[t] >= 0) ui::get(g_tabPages[t]).title = g_tabTitle[t];
    }
    creatorLink().open(f ? f->key : 0, GetTickCount64(), g_introNext ? 1 : 0);
    g_introNext = false;
    previewShape();
    previewOutfit();
    previewPieces();
    g_openedRows = pageRows();
    g_openedLook = pageLook();
    g_autoSave.open(g_openedLook);
}
// The look shared with the launcher's creator: <host profile>\sixm-look.json (menu_bridge.hpp lookFileFor: this module
// is <host profile>\Larp\mods\SixMMenu.asi, or Larp\mods\vicehook\ on larp-amd). The launcher writes it when the player
// chooses a person there; the game writes it on Save here and when the server's look is newer. Each admission, the
// file's look is sent once when it is newer than the server's (menu_bridge.hpp lookFileWins).
std::wstring lookFile() {
    static std::wstring path = [] {
        HMODULE self{};
        wchar_t wide[MAX_PATH]{};
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                reinterpret_cast<LPCWSTR>(&lookFile), &self) || !GetModuleFileNameW(self, wide, MAX_PATH))
            return std::wstring();
        std::wstring p = sixm::menu::lookFileFor(std::wstring(wide));
        if (p.empty()) util::log("sixm: creator: no host profile above this menu: the launcher's look is not shared");
        return p;
    }();
    return path;
}
sixm::menu::LookFile readLookFile() {
    const std::wstring path = lookFile();
    if (path.empty()) return {};
    std::ifstream f(path, std::ios::binary);
    std::string text;
    text.resize(4097);
    f.read(text.data(), std::streamsize(text.size()));
    text.resize(size_t(f.gcount()));
    return sixm::menu::parseLookFile(text);
}
// fat, muscle, detail: the body shape kept with the person. serial: when the look was chosen (Unix ms); 0 is now. source:
// "game" (Save here) or "server" (the server's newer look). outfit: one of the person's own looks (0: none, not written).
void writeLookModel(const char *model, int fat, int muscle, const sixm::look::ShapeDetail &detail, uint64_t serial = 0,
                    const char *source = "game", uint32_t outfit = 0, const sixm::look::Pieces *pieces = nullptr) {
    const std::wstring path = lookFile();
    if (path.empty() || !model) return;
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    const uint64_t unixMs = serial ? serial : ((uint64_t(ft.dwHighDateTime) << 32 | ft.dwLowDateTime) - 116444736000000000ull) / 10000;
    char detailText[1500] = "";
    if (!sixm::look::writeDetailJson(detail, detailText, sizeof detailText)) detailText[0] = 0;
    std::string outfitField = outfit ? util::fmt("\"outfit\":\"%08X\",", unsigned(outfit)) : std::string();
    // The pieces and tattoos (0.2.42): "pieces":{...},"ink":[...], shared with the launcher's creator.
    char piecesText[2400] = "";
    if (pieces && *model && sixm::look::writePiecesJson(*pieces, piecesText, sizeof piecesText)) outfitField += std::string(piecesText) + ",";
    const std::string text = util::fmt("{\"schema\":\"sixm.look.v1\",\"model\":\"%s\",\"shape\":{\"fat\":%d,\"muscle\":%d%s%s},%s"
                                       "\"serial\":%llu,\"source\":\"%s\"}", model, fat, muscle, detailText[0] ? "," : "", detailText,
                                       outfitField.c_str(),
                                       (unsigned long long)unixMs, source);
    const std::wstring tmp = path + L".game.tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f << text;
        if (!f) return;
    }
    MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}
sixm::menu::AdmissionLook g_admissionLook;  // the server's look asked, and the launcher's look checked, per admission
bool g_lookAskPending = false;               // the automatic online.creator.get awaits its answer

// A page opened from the game's pause menu (Online > Create Character / Voice Chat): the menu shows exactly Main >
// pages, whatever was open before. ui::close() keeps the navigation, so pushing onto it would stack another copy each
// time, and Back would later walk into an old Edit Appearance frame and start the creator again. The navigation is
// unwound to the main menu first (ui::pop() stops at it).
void openFromPauseMenu(std::initializer_list<int> pages) {
    if (!ui::isOpen() && !mayOpen()) return;  // the server turned the menu off: the pause menu cannot open it either
    if (!ui::isOpen()) ui::open();
    for (int guard = 0; guard < 64 && ui::currentMenu() > 0; ++guard) ui::pop();  // menu 0 is the main menu (ui::open)
    for (const int page : pages)
        if (page >= 0) ui::push(page);
}
std::string g_lookSyncing;      // the launcher's look sent at this admission, until the server answers ("" none)
bool g_lookSyncPending = false;
std::string g_lookRefused;      // a launcher look a server refused: not sent again while the game runs
bool g_lookWasRefused = false;

// Saving a look: the Save row and leaving Edit Appearance with changes take this one path (menu -> MenuRequest
// creatorSet -> the client's online.creator.set -> the server keeps it and sends online.look to everyone).
bool g_saveAnswer = false;          // the poster's next answer is a look save: said as "Appearance saved" or why not
std::unique_ptr<LookRequest> g_pendingSave;  // a save made on leaving while another request was being answered
uint64_t g_pendingSaveAt = 0;

sixm::menu::RequestPoster::Post sendLook(const LookRequest &r, uint64_t now, bool autoSave = false) {
    using Post = sixm::menu::RequestPoster::Post;
    if (!r.face) return Post::invalid;
    if (policyStops(larp::MenuAction::creatorSet)) return Post::invalid;
    // The body shape goes with the person, unless this game build can't show it (the server keeps the saved one). The
    // body type, parts and face go with it the same way. The outfit is one of the person's own looks: everyone sees it.
    const Post p = poster().post(larp::MenuAction::creatorSet, r.face->id, now, nullptr,
                                 r.shape ? int16_t(r.fat) : larp::menuShapeNone, int16_t(r.muscle), r.outfit,
                                 r.shape ? &r.detail : nullptr, &r.pieces);
    if (p != Post::posted) return p;
    g_quietAnswer = true;  // the answer is said once, as "Appearance saved" or why not (tick)
    g_saveAnswer = !autoSave;  // an auto-save is said in the tab titles, not as a notification each time
    g_autoAnswer = autoSave;
    g_lastAnswer = i18n::tr("asking the server...");
    // The launcher's creator shows the same look.
    writeLookModel(r.face->id, r.shape ? r.fat : (g_haveLook ? g_look.fat : 0), r.shape ? r.muscle : (g_haveLook ? g_look.muscle : 0),
                   r.shape ? r.detail : (g_haveLook ? g_look.detail : sixm::look::ShapeDetail{}), 0, "game", r.outfit, &r.pieces);
    util::log("sixm: creator: saving %s (0x%016llX), body fat %d, muscle %d, outfit %08X, type %s, parts %s, face %s", r.face->id,
              (unsigned long long)r.face->key, r.fat, r.muscle, r.outfit, sixm::look::typeKey(r.detail.type),
              r.detail.anyParts() ? "set" : "own", r.detail.anyFace() ? "set" : "own");
    return p;
}
void saveCreator() {
    const LookRequest r = pageRequest();
    if (!r.face) return;
    using Post = sixm::menu::RequestPoster::Post;
    const uint64_t now = GetTickCount64();
    switch (sendLook(r, now)) {
    case Post::posted:
        if (g_creatorFirst || !(g_haveLook && g_look.saved)) {  // a first look: the welcome card once the creator closes
            std::string name;
            for (uint32_t i = 0; i < g_players.count; ++i)
                if (g_players.rows[i].me) name = fieldText(g_players.rows[i].name, sizeof(g_players.rows[i].name));
            creatorLink().welcome(name.c_str());
        }
        creatorLink().finish(larp::CreatorControl::save, now);  // the game moves you into the person now
        ui::pop();
        break;
    case Post::busy: util::notify("Still waiting for the server's answer to your last request"); break;
    case Post::offline: util::notify("Join a SixM Online server first: your look is kept by the server"); break;
    case Post::invalid: util::notify("%s isn't a person the SixM server knows", r.face->label); break;
    }
}
std::string creatorStateText();
/// Back or closing the menu on Edit Appearance (0.2.41): a changed look is saved as Save does, an unchanged one is Cancel
/// (the game gives you back as you were). Discard Changes on the page puts back the look it opened with.
void leaveCreator(uint64_t now) {
    using Post = sixm::menu::RequestPoster::Post;
    const bool failed = g_haveCreatorStatus && g_creatorStatus.visit == creatorLink().visit() &&
                        g_creatorStatus.state == larp::CreatorStatus::failed;
    const std::string state = creatorStateText();
    switch (sixm::menu::creatorLeave(g_openedLook, pageLook(), failed)) {
    case sixm::menu::CreatorLeave::cancel:
        creatorLink().finish(larp::CreatorControl::cancel, now);
        util::log("sixm: creator: left the page with no change (closed as you were)");
        return;
    case sixm::menu::CreatorLeave::notShown:
        creatorLink().finish(larp::CreatorControl::cancel, now);
        util::log("sixm: creator: left the page; the changes are not saved (the creator never showed: %s)", state.c_str());
        util::notify("Appearance not saved: the creator couldn't show you (%s)", state.c_str());
        return;
    case sixm::menu::CreatorLeave::save: break;
    }
    const LookRequest r = pageRequest();
    switch (sendLook(r, now)) {
    case Post::posted:
        creatorLink().finish(larp::CreatorControl::save, now);
        util::log("sixm: creator: left the page with changes: saved");
        break;
    case Post::busy:  // another request is being answered: sent as soon as it is (tick); the game shows it now
        g_pendingSave = std::make_unique<LookRequest>(r);
        g_pendingSaveAt = now;
        creatorLink().finish(larp::CreatorControl::save, now);
        util::log("sixm: creator: left the page with changes: saved once the last request is answered");
        break;
    case Post::offline:
        creatorLink().finish(larp::CreatorControl::cancel, now);
        util::notify("Appearance not saved: join a SixM Online server first, the server keeps your look");
        break;
    case Post::invalid:
        creatorLink().finish(larp::CreatorControl::cancel, now);
        util::notify("Appearance not saved: %s isn't a person the SixM server knows", r.face ? r.face->label : "that");
        break;
    }
}
/// Auto-save while Edit Appearance is open (0.2.43): the page's look, 1 s after the last change, through sendLook as Save
/// does; never while the creator failed to show (not saved blind) or another request waits for its answer.
void autoSaveTick(uint64_t now) {
    if (!online() || !creatorLink().active()) return;
    const bool failed = g_haveCreatorStatus && g_creatorStatus.visit == creatorLink().visit() &&
                        g_creatorStatus.state == larp::CreatorStatus::failed;
    const sixm::menu::CreatorPageLook look = pageLook();
    if (!failed && g_autoSave.due(look, now, !poster().waiting() && !g_pendingSave)) {
        using Post = sixm::menu::RequestPoster::Post;
        const Post p = sendLook(pageRequest(), now, true);
        g_autoSave.posted(look);
        if (p != Post::posted) g_autoSave.answered(false, now);  // offline or refused here: retried with backoff
    }
    using St = sixm::menu::CreatorAutoSave::State;
    const St st = g_autoSave.state();
    const char *word = st == St::saving || st == St::pending ? "Saving..." : st == St::saved ? "Saved"
                     : st == St::retrying ? "Couldn't save, retrying" : "Saves automatically";
    if (g_autoShown == word) return;
    g_autoShown = word;
    for (int t = 0; t < 8; ++t)
        if (g_tabPages[t] >= 0 && !g_tabTitle[t].empty()) ui::get(g_tabPages[t]).title = g_tabTitle[t] + "   |   " + word;
}
/// A save made on leaving while the poster was busy: sent once the poster is free (at most 15 s later).
void pendingSaveTick(uint64_t now) {
    if (!g_pendingSave || poster().waiting()) return;
    using Post = sixm::menu::RequestPoster::Post;
    const Post p = now - g_pendingSaveAt > 15000 ? Post::offline : sendLook(*g_pendingSave, now);
    if (p != Post::posted) {
        util::log("sixm: creator: the look saved on leaving could not be sent (%d)", int(p));
        util::notify("Appearance not saved: the SixM client didn't take it. Open Edit Appearance and save again.");
    }
    g_pendingSave.reset();
}
std::string creatorStateText() {
    if (!g_haveCreatorStatus || g_creatorStatus.visit != creatorLink().visit()) return i18n::tr("starting...");
    switch (g_creatorStatus.state) {
    case larp::CreatorStatus::loading: return i18n::tr("loading the person...");
    case larp::CreatorStatus::showing: return g_creatorStatus.cameraRendering ? i18n::tr("ready") : i18n::tr("ready (game camera)");
    case larp::CreatorStatus::failed: return fieldText(g_creatorStatus.text, sizeof(g_creatorStatus.text));
    default: return i18n::tr("closed");
    }
}

// ---- the creator's tabs: pieces, tattoos, camera (0.2.42) ----------
// Each slot row (creator_pieces.hpp): Their own (the person's own clothes there), Taken off, then the pieces of the
// slot that fit the body, "name  n of N"; a piece with colours has a colour row under it. Left / Right change it, R (pad
// X) picks one at random, Delete (pad Y) takes the slot off or gives it back.
std::string slotRowLabel(size_t slot) { return larp::creatorSlots[slot].label; }
std::string colourRowLabel(size_t slot) { return std::string(larp::creatorSlots[slot].label) + ": colour"; }
void loadSlotRow(size_t slot) {
    const larp::CreatorSlotList list{slot, bodyChar()};
    const auto *p = g_pieces.in(slot);
    size_t group = 0, colour = 0;
    g_slotRow[slot] = !p ? 0 : p->off ? 1 : list.find(p->item, group, colour) ? int(group) + 2 : 0;
    g_colourRow[slot] = int(colour);
}
void slotChanged(size_t slot) {
    const larp::CreatorSlotList list{slot, bodyChar()};
    const int row = g_slotRow[slot];
    if (row <= 0) g_pieces.set(slot, 0, false);
    else if (row == 1) g_pieces.set(slot, 0, true);
    else if (const larp::CreatorPiece *first = list.group(size_t(row - 2))) {
        const size_t colours = list.colours(first->group);
        const larp::CreatorPiece *c = list.colour(first->group, std::min(size_t(std::max(0, g_colourRow[slot])), colours ? colours - 1 : 0));
        g_pieces.set(slot, (c ? c : first)->item);
    }
    loadSlotRow(slot);
    previewPieces();
    ui::refresh();  // the colour row comes or goes
}
void colourChanged(size_t slot) {
    const larp::CreatorSlotList list{slot, bodyChar()};
    const auto *p = g_pieces.in(slot);
    const larp::CreatorPiece *piece = p && !p->off ? larp::creatorPieceByItem(p->item) : nullptr;
    if (!piece) return;
    if (const larp::CreatorPiece *c = list.colour(piece->group, size_t(std::max(0, g_colourRow[slot])))) g_pieces.set(slot, c->item);
    previewPieces();
}
void randomSlot(size_t slot) {
    const larp::CreatorSlotList list{slot, bodyChar()};
    const size_t groups = list.groups();
    if (!groups) return;
    const larp::CreatorPiece *first = list.group(size_t(rand()) % groups);
    const size_t colours = first ? list.colours(first->group) : 0;
    const larp::CreatorPiece *c = colours ? list.colour(first->group, size_t(rand()) % colours) : first;
    if (c) g_pieces.set(slot, c->item);
    loadSlotRow(slot);
    previewPieces();
    ui::refresh();
}
void slotRows(ui::Menu &m, const char *tab) {
    for (size_t slot = 0; slot < larp::creatorSlotCount; ++slot) {
        if (std::strcmp(larp::creatorSlots[slot].tab, tab) != 0) continue;
        const larp::CreatorSlotList list{slot, bodyChar()};
        const size_t groups = list.groups();
        if (!groups) continue;  // nothing of this kind for this body
        loadSlotRow(slot);
        std::vector<std::string> opts = {i18n::tr("Their own"), i18n::tr("Taken off")};
        opts.reserve(groups + 2);
        list.eachGroup([&](const larp::CreatorPiece &p) { opts.push_back(util::fmt("%s  %zu of %zu", p.name, opts.size() - 1, groups)); });
        m.list(slotRowLabel(slot), &g_slotRow[slot], opts,
               "Left and right: what this person wears here. Their own keeps their clothes, Taken off takes them off. R: one at "
               "random. Delete: take off or give back. A / D, W / S: look around.",
               [slot] { slotChanged(slot); }).noSave();
        const auto *p = g_pieces.in(slot);
        const larp::CreatorPiece *piece = p && !p->off ? larp::creatorPieceByItem(p->item) : nullptr;
        const size_t colours = piece ? list.colours(piece->group) : 0;
        if (colours > 1) {
            std::vector<std::string> names;
            for (size_t c = 0; c < colours; ++c)
                if (const larp::CreatorPiece *v = list.colour(piece->group, c))
                    names.push_back(util::fmt("%s  %zu of %zu", v->colour[0] ? v->colour : "Colour", c + 1, colours));
            m.list(colourRowLabel(slot), &g_colourRow[slot], names, "Left and right: the colours this piece comes in.",
                   [slot] { colourChanged(slot); }).noSave();
        }
    }
}
// Ink: a row per tattoo worn (None takes it away), then Add a Tattoo. Tattoos go on in this order.
void inkRows(ui::Menu &m) {
    const int inkSlot = larp::creatorInkSlot();
    if (inkSlot < 0) return;
    const larp::CreatorSlotList list{size_t(inkSlot), bodyChar()};
    const size_t groups = list.groups();
    std::vector<std::string> opts = {i18n::tr("None")};
    list.eachGroup([&](const larp::CreatorPiece &p) { opts.push_back(util::fmt("%s  %zu of %zu", p.name, opts.size(), groups)); });
    for (size_t i = 0; i <= g_pieces.inkCount && i < sixm::look::Pieces::maxInk; ++i) {
        const bool adding = i == g_pieces.inkCount;
        size_t group = 0, colour = 0;
        g_inkRow[i] = !adding && list.find(g_pieces.ink[i], group, colour) ? int(group) + 1 : 0;
        m.list(adding ? std::string(i18n::tr("Add a Tattoo")) : util::fmt("%s %zu", i18n::tr("Tattoo").c_str(), i + 1), &g_inkRow[i], opts,
               adding ? "Left and right: a tattoo to add (they go on in this order, at most 16)."
                      : "Left and right: another tattoo here; None takes it away.",
               [i, list] {
                   const int row = g_inkRow[i];
                   const larp::CreatorPiece *p = row > 0 ? list.group(size_t(row - 1)) : nullptr;
                   if (i < g_pieces.inkCount) {
                       if (!p) g_pieces.removeInk(g_pieces.ink[i]);
                       else if (!g_pieces.hasInk(p->item)) g_pieces.ink[i] = p->item;  // another tattoo in its place
                   } else if (p) {
                       g_pieces.addInk(p->item);
                   }
                   previewPieces();
                   ui::refresh();
               }).noSave();
    }
    if (g_pieces.inkCount)
        m.action("Remove All Tattoos", "Takes every tattoo away.", [] {
            g_pieces.inkCount = 0;
            for (auto &v : g_pieces.ink) v = 0;
            previewPieces();
            ui::refresh();
        });
}
// The camera's framing for the highlighted row (Camera: Auto): the head for hair, hats, glasses and the face, the chest for
// necklaces, the waist up for tops, the legs, the feet, three-quarter from behind for bags, all of the person otherwise.
larp::CreatorView slotView(size_t slot) {
    static const char *const face[] = {"hair", "hair_colour", "beard", "beard_colour", "brows", "makeup", "piercings", "grills",
                                       "hats", "helmets", "glasses", "masks", "headphones"};
    static const char *const legs[] = {"trousers", "shorts", "skirts", "underwear", "leggings"};
    const char *id = larp::creatorSlots[slot].id;
    for (const char *f : face) if (!std::strcmp(id, f)) return larp::CreatorView::face;
    for (const char *f : legs) if (!std::strcmp(id, f)) return larp::CreatorView::legs;
    if (!std::strcmp(id, "necklaces")) return larp::CreatorView::chest;
    if (!std::strcmp(id, "shoes") || !std::strcmp(id, "socks")) return larp::CreatorView::feet;
    if (!std::strcmp(id, "bags")) return larp::CreatorView::back;
    if (!std::strcmp(id, "costumes") || !std::strcmp(id, "coveralls") || !std::strcmp(id, "dresses")) return larp::CreatorView::full;
    return larp::CreatorView::body;  // tops, jewellery on the arms, nails, gloves, armour, tattoos
}
/// The slot a row is about (its own row or its colour row), or -1.
int rowSlot(const std::string &row) {
    for (size_t slot = 0; slot < larp::creatorSlotCount; ++slot)
        if (row == slotRowLabel(slot) || row == colourRowLabel(slot)) return int(slot);
    return -1;
}
void randomPerson() {
    const size_t count = larp::creatorBodyCount(bodyChar(), groupChar());
    if (!count) return;
    g_face = int(size_t(rand()) % count);
    previewChoice();
    if (const larp::CreatorFace *f = chosenFace()) {
        const size_t n = larp::creatorOutfits(f->key);
        g_outfit = n ? int(size_t(rand()) % n) : 0;
        previewOutfit();
    }
    ui::refresh();
}

std::string vehicleStateText() {
    if (!g_haveOnline || !g_online.vehicleAt) return i18n::tr("--");
    if (!g_online.vehicleModel[0]) return i18n::tr("None");
    std::string label = fieldText(g_online.vehicleLabel, sizeof(g_online.vehicleLabel));
    if (label.empty()) label = fieldText(g_online.vehicleModel, sizeof(g_online.vehicleModel));
    const char *state = g_online.vehicleState == 2 ? "out" : g_online.vehicleState == 3 ? "destroyed" : "in storage";
    return label + " (" + i18n::tr(state) + ")";
}
// ---- Online > Players > a player (online.chat's player actions, 0.2.41) ------------------------------------------
// Set Waypoint and Waypoint to Nearest Player use online.social's player blips (every other player of your session,
// wherever they are, renewed every second) and set the game's waypoint here; only when a player has no blip (a freeroam
// server without online.social, someone who just joined) the server is asked (online.players.waypoint), and it sends the
// waypoint itself. Teleport to Player and Spectate always ask the server: it decides, from its own positions.
struct Target {
    std::string session, name;
};
Target g_target;                       // the player whose page is open
int g_playerMenu = -1;
sixm::menu::PvpState g_pvp{};  // PvP protection (0.2.43): the server's word from the presentation record
sixm::menu::SpectateState g_spectate{};  // whom the camera follows (the presentation record: the server's word)
bool g_stopAsked = false;              // Backspace asked to stop; sent once the poster is free

void setWaypointAt(float x, float y, float z) {
    vh::invoke<void>(0x43D5F41AED047FF0ull, x, y, z, 0);  // _SET_NEW_WAYPOINT_AT_COORD (the SixM module uses it too)
}
/// A player action the server answers: its sentence is the notice.
void askPlayerAction(larp::MenuAction action, const char *session) {
    if (policyStops(action)) return;
    const auto p = poster().post(action, session, GetTickCount64());
    if (p != sixm::menu::RequestPoster::Post::posted) return notPosted(p, "Join a SixM server first");
    g_quietAnswer = false;
}
void waypointTo(const Target &t) {
    if (policyStops(larp::MenuAction::playerWaypoint)) return;
    if (const auto *r = sixm::menu::readPresentation(GetCurrentProcessId(), GetTickCount64()))
        if (const auto *b = sixm::menu::playerBlip(*r, t.session.c_str())) {
            setWaypointAt(b->x, b->y, b->z);
            return util::notify("Waypoint set to %s", t.name.c_str());
        }
    askPlayerAction(larp::MenuAction::playerWaypoint, t.session.c_str());
}
void waypointNearest() {
    if (policyStops(larp::MenuAction::nearestWaypoint)) return;
    if (!online()) return util::notify("Join a SixM server first");
    const uint64_t now = GetTickCount64();
    if (const auto *r = sixm::menu::readPresentation(GetCurrentProcessId(), now); r && g_haveList && g_players.listedAt) {
        const Vector3 me = game::coords(game::me());
        uint32_t row = 0;
        float metres = 0;
        if (sixm::menu::nearestPlayerBlip(*r, g_players, me.x, me.y, me.z, row, metres)) {
            const auto *b = sixm::menu::playerBlip(*r, g_players.rows[row].session);
            setWaypointAt(b->x, b->y, b->z);
            return util::notify("Waypoint set to the nearest player, %s (%s away)",
                                fieldText(g_players.rows[row].name, sizeof(g_players.rows[row].name)).c_str(),
                                sixm::menu::distanceText(metres).c_str());
        }
    }
    askPlayerAction(larp::MenuAction::nearestWaypoint, nullptr);  // the server finds them (or says nobody is there)
}
void teleportTo(const Target &t) {
    if (g_race.inRace) return util::notify("You're in a race: leave it first (Online > Leave Race)");
    askPlayerAction(larp::MenuAction::playerTeleport, t.session.c_str());
}
void spectate(const Target &t) {
    if (g_race.inRace) return util::notify("You're in a race: leave it first (Online > Leave Race)");
    if (game::exists(game::vehicle())) return util::notify("Get out of your vehicle to spectate");
    if (policyStops(larp::MenuAction::playerSpectate)) return;
    const auto p = poster().post(larp::MenuAction::playerSpectate, t.session.c_str(), GetTickCount64());
    if (p != sixm::menu::RequestPoster::Post::posted) return notPosted(p, "Join a SixM server first");
    g_quietAnswer = false;
    ui::close();  // a clear view; Backspace stops, F8 opens the menu with Stop Spectating
}
/// Block Teleports: the server keeps it with your character; the row shows the change at once (the list confirms it).
void setBlocked(const Target &t, bool on) {
    const auto p = poster().post(on ? larp::MenuAction::blockPlayer : larp::MenuAction::unblockPlayer, t.session.c_str(), GetTickCount64());
    if (p != sixm::menu::RequestPoster::Post::posted) return notPosted(p, "Join a SixM server first");
    g_quietAnswer = false;
    for (uint32_t i = 0; i < g_players.count; ++i)
        if (t.session == fieldText(g_players.rows[i].session, sizeof(g_players.rows[i].session))) g_players.rows[i].blocked = on ? 1 : 0;
    ui::refresh();
}
void stopSpectating() {
    const auto p = poster().post(larp::MenuAction::spectateStop, nullptr, GetTickCount64());
    if (p == sixm::menu::RequestPoster::Post::busy) { g_stopAsked = true; return; }  // sent when the last answer is in
    g_stopAsked = false;
    if (p != sixm::menu::RequestPoster::Post::posted) return notPosted(p, "Join a SixM server first");
    g_quietAnswer = false;
}
/// Backspace (with the menu closed) stops spectating; a stop asked while another request was out goes when it is answered.
void spectateKeys() {
    if (!g_spectate.active) { g_stopAsked = false; return; }
    if (!ui::isOpen() && !ui::textInputActive() && ui::keyPressed(VK_BACK)) stopSpectating();
    else if (g_stopAsked && !poster().waiting()) stopSpectating();
}
bool proposeKeys(const sixm::keys::Bindings &b) {
    if (!g_keys || !g_haveKeys) {
        util::notify("Join a SixM server to change these keys: the SixM client keeps them");
        return false;
    }
    std::string why;
    if (!sixm::keys::check(b, g_have ? g_status.settings.pttKey : 0, &why)) {
        util::notify("%s", why.c_str());
        return false;
    }
    if (!g_keys->propose(b, g_keyStatus.applied, GetTickCount64())) {
        util::notify("The SixM client didn't take the keys: try again");
        return false;
    }
    return true;
}
// Waits for one keyboard key for a Controls row; `set` gets it. Esc, Backspace or a pad button cancel.
void captureFor(const char *row, std::function<void(uint32_t)> set) {
    g_waitingFor = row;
    ui::refresh();
    ui::captureAnyKey([set](int vk) {
        g_waitingFor = nullptr;
        if ((vk & ui::kPadCaptured) || vk == ui::kCaptureClear || vk <= 0 || vk >= 0xFF) {
            if (vk & ui::kPadCaptured) util::notify("Pick a keyboard key (pad buttons for push to talk are in Voice)");
            return ui::refresh();
        }
        set(uint32_t(vk));
        ui::refresh();
    });
}
std::string bindingText(const char *row, uint32_t vk) {
    if (g_waitingFor == row) return i18n::tr("press a key...");
    return vk ? sixm::keys::name(vk) : i18n::tr("none");
}

std::string keyText(const voice::Settings &s) {
    std::string out = ui::bindKeyName(int(s.pttKey));
    if (out.empty()) out = ui::keyName(int(s.pttKey));
    if (out.empty()) out = util::fmt("0x%02X", s.pttKey);
    if (s.pttPad) out += " / " + ui::padComboName(int(s.pttPad));
    if (s.psMic()) out += " / PS Mic button";  // set in the launcher (Controls)
    return out;
}

// The radio key, on Settings > Voice and Online > Controls: it speaks into a radio channel a server's script put the player
// in (docs/developers/VOICE_CHANNELS.md) and does nothing anywhere else.
void radioKeyRow(ui::Menu &m) {
    m.action("Radio Key", "Hold it to talk on the radio, on servers that have one (a job's radio, for example): only the players on "
             "your channel hear you, wherever they are. It does nothing without a channel. Select, then press the new key.", [] {
        if (!g_have) return util::notify("Join a SixM server with voice to change the radio key");
        captureFor("radio", [](uint32_t vk) {
            if (vk == g_keyStatus.keys.chat || vk == g_keyStatus.keys.players || vk == g_edit.pttKey || vk >= voice::noRadioKey)
                return util::notify("%s is already a SixM key: pick another", sixm::keys::name(vk).c_str());
            g_edit.radioKey = uint8_t(vk);
            propose();
        });
    }).val([] {
        const uint32_t vk = g_edit.radioKey == voice::noRadioKey ? 0 : g_edit.radioKey;
        return g_have ? bindingText("radio", vk) : i18n::tr("not on this server");
    });
}

#include "social_menu.inl"  // Online > Emotes & Name Tags
#include "starter_weapons_menu.inl"  // 0.2.43: the server's starter weapons, given in game
#include "arena_weapons_menu.inl"  // the weapons of an arena, given and taken back
#include "loadout_menu.inl"  // weapons the server's scripts give and take

// ---- 0.2.44 player states: a scenario from the Animations page reaches other players ------------------------------------
// The game has no read of the scenario a ped plays, only "does it play this hash" (IS_PED_USING_SCENARIO_HASH). Each
// Animations row says its hash ("... Scenario 0x663E823F."): its action is wrapped once to tell SixM's game module that
// hash (ScenarioHint) before it plays, and the game module asks the game about it when the player starts a scenario.
namespace {
const bool *g_scenarioIntro = nullptr;  // the page's "Enter Animation" toggle
uint64_t g_nextScenarioScan = 0;
struct ScenarioRow {
    std::function<void()> inner;
    uint32_t hash;
    void operator()() const {
        larp::ScenarioHint h{};
        h.version = larp::ScenarioHint::currentVersion;
        h.pid = GetCurrentProcessId();
        h.stamp = GetTickCount64();
        h.hash = hash;
        h.flags = g_scenarioIntro && *g_scenarioIntro ? 1u : 0u;
        larp::RecordChannel<larp::ScenarioHint> channel;  // SixM's game module owns it
        if (channel.open(GetCurrentProcessId(), false)) channel.transfer(h, true);
        if (inner) inner();
    }
};
uint32_t scenarioOfRow(const std::string &desc) {
    const auto at = desc.find("Scenario 0x");
    if (at == std::string::npos || at + 19 > desc.size()) return 0;
    uint32_t h = 0;
    for (size_t i = at + 11; i < at + 19; ++i) {
        const char c = desc[i];
        const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (v < 0) return 0;
        h = h << 4 | uint32_t(v);
    }
    return h;
}
void scenarioRowsTick(uint64_t now) {
    if (now < g_nextScenarioScan) return;
    g_nextScenarioScan = now + 1000;  // pages made or rebuilt since are wrapped within a second
    for (int id = 0; id < ui::menuCount(); ++id)
        for (ui::Item &it : ui::get(id).items) {
            if (it.type == ui::Type::Toggle && it.b && it.label == "Enter Animation") g_scenarioIntro = it.b;
            if (it.type != ui::Type::Action || !it.fn || it.fn.target<ScenarioRow>()) continue;
            if (const uint32_t h = scenarioOfRow(it.desc)) it.fn = ScenarioRow{std::move(it.fn), h};
        }
}
}  // namespace
}  // namespace

// ---- gates ---------------------------------------------------------------------------------------------------------
const char *gateText(Gate g) { return kGateText[int(g)]; }
void gate(ui::Menu &m, Gate g) {
    if (m.items.empty()) return;
    m.items.back().desc = gateText(g);
    m.na();
}
const char *gateMessage(const ui::Item &it) {
    for (const char *t : kGateText)
        if (it.desc == t) return t;
    if (it.desc == sixm::menu::policy::kRowText) {  // locked by the server's menu policy: told to the server once
        reportLocked(it);
        return "Disabled on this server";
    }
    return nullptr;
}
const char *reservedKey(int vk) {
    switch (vk) {
    case VK_F2: return "SixM's character page";
    case VK_F3: return "SixM's inventory";
    case VK_F4: return "SixM's bank";
    case VK_F5: return "SixM's HUD";
    case VK_F6: return "SixM's Online menu";
    default: return nullptr;
    }
}

// ---- vehicles ------------------------------------------------------------------------------------------------------
void spawnFlight() {
    post(larp::MenuAction::spawnFlight, nullptr, "Flight bike");
}
void spawnVehicle(uint64_t key, const std::string &label) {
    const Entry *e = catalogueEntry(key);
    if (!e) return util::notify("%s isn't on this server's vehicle list", label.empty() ? "That vehicle" : label.c_str());
    post(larp::MenuAction::spawnVehicle, e->model, label.empty() ? std::string(e->label) : label);
}
void spawnModel(const std::string &typed) {
    std::string s = util::lower(util::trim(typed));
    if (s.size() > 2 && s[0] == '0' && s[1] == 'x') {  // a key: only a model of the list has a name to send
        const Entry *e = catalogueEntry(strtoull(s.c_str() + 2, nullptr, 16));
        if (!e) return util::notify("%s isn't on this server's vehicle list", typed.c_str());
        s = e->model;
    }
    post(larp::MenuAction::spawnVehicle, s.c_str(), typed);
}
void vehicleAction(VehicleAction action) {
    const auto a = larp::MenuAction(action);
    const char *what = a == larp::MenuAction::deleteVehicle ? "Delete your vehicle"
                     : a == larp::MenuAction::repairVehicle ? "Repair your vehicle"
                     : a == larp::MenuAction::lockVehicle ? "Lock your vehicle"
                     : a == larp::MenuAction::unlockVehicle ? "Unlock your vehicle" : "Heal";
    post(a, nullptr, i18n::tr(what));
}
bool online() { return poster().online(GetTickCount64()); }
std::string serverName() { return g_haveList ? fieldText(g_players.server, sizeof(g_players.server)) : std::string(); }
std::string onlineText() { return i18n::tr(online() ? "Connected" : "Not connected"); }
std::string lastAnswer() { return g_lastAnswer; }
bool refuseLocalVehicle(uint64_t key) {
    static double lastSaid = -100;
    util::log("sixm: a local vehicle 0x%016llX was refused (vehicles come from the SixM server)", (unsigned long long)key);
    const double now = util::now();
    if (now - lastSaid > 5) {
        lastSaid = now;
        util::notify("%s", i18n::tr(gateText(Gate::localVehicle)).c_str());
    }
    return true;
}
std::vector<std::string> vehicleLines() {
    std::vector<std::string> out;
    out.reserve(std::size(kCatalogue));
    for (const Entry &e : kCatalogue)
        if (*e.model) out.push_back(std::string(e.category) + "|" + e.model + "|||title=" + e.label);
    return out;
}

// ---- Combat defaults (fix 0.2.40, 0.2.42) --------------------------------------------------------------------------
// In SixM Online everyone starts damageable and the police can want them (2026-12-15). Kerosene's Remember
// Options brings back at every game start any row the player once switched on, God Mode and Never Wanted included, so a
// player who tried them in single player joined invincible or never wanted. For the first 20 s after the menu finds a
// SixM server, and again for 20 s after each time Remember Options restores rows while on one (it restores 5 s after
// the player is in control, which after a slow load is later than the join: menu::JoinSwitchOff), these rows are
// switched off with their own change code, as if the player had done it; Remember Options then forgets them. The
// player can switch them on again. 0.2.42: the rows that help in a fight too (Fast Health Regeneration, No Ragdoll,
// Unlimited Stamina, Invisible, Super Jump, Infinite Ammo, No Reload, One-Hit Kills, vehicle Indestructible and Auto
// Repair); the fork never restores those (noSave()), so here they only go off when switched on before joining.
namespace {
sixm::menu::JoinSwitchOff g_joinOff;
void combatDefaults(uint64_t now) {
    if (!g_joinOff.due(online(), now, remember::restores())) return;
    player::State &s = player::state();
    const bool *const own[] = {&s.god,   &s.neverWanted, &s.policeIgnore, &s.everyoneIgnore, &s.regen,
                               &s.noRagdoll, &s.stamina, &s.invisible,    &s.superJump};
    std::string names;
    for (int id = 0; id < ui::menuCount(); ++id) {
        ui::Menu &m = ui::get(id);
        for (ui::Item &it : m.items) {
            if (it.type != ui::Type::Toggle || !it.b || !*it.b) continue;
            const std::string &name = it.key.empty() ? it.label : it.key;
            const bool ours = std::find(std::begin(own), std::end(own), it.b) != std::end(own) ||
                              sixm::menu::joinOffRow(m.image, name);
            if (!ours) continue;
            *it.b = false;
            if (it.fn) it.fn();  // switches the effect off in the game (applyOffs), as a menu change does
            names += (names.empty() ? "" : ", ") + name;
        }
    }
    if (names.empty()) return;
    util::log("sixm: joined a SixM server: %s switched off (players start damageable and wantable)", names.c_str());
    util::notify("SixM Online: %s switched off. Everyone starts able to be hurt and wanted by the police; you can switch "
                 "them on again in the menu.", names.c_str());
    ui::refresh();
}
}  // namespace

// ---- The server's menu policy (gameplay.toml [menu], 0.2.43) ------------------------------------------------------
// The client writes the server's "player.menu" event to MenuPolicy (client/menu_mailbox.hpp); every 250 ms the menu reads
// it for the live admission. What the policy blocks: the feature's pages (and the pages only they lead to), their links
// and single rows (menu::policy) show LOCKED with "Disabled on this server." and do nothing; a toggle of theirs that was on
// is switched off with its own change code; the feature's hotkeys do nothing (Kerosene's hotkeyPressed asks
// hotkeyBlocked); its server requests are not sent (policyStops) and the server refuses them anyway. Each blocked press
// is said and reported once every 2 s (sixm.menu.blocked, for the server's resources). Where the menu is off, F8 opens
// nothing and a toast says so once per admission; an open menu closes. Without a policy (single player, a server without
// [menu]) every row is as Kerosene and SixM made it.
namespace {
namespace pol = sixm::menu::policy;
pol::State g_policy;
uint64_t g_nextPolicy = 0;
pol::OffToast g_offToast;
pol::BlockedSay g_blockedSay;
struct Locked {  // a row of a static page the policy locked, and what it was
    int menu;
    size_t row;
    std::string label, desc;
    ui::Badge badge;
};
std::vector<Locked> g_locked;
std::vector<int> g_pageFeature;  // by menu id: the blocked feature a page belongs to, or none
std::map<std::string, int> g_rowFeature;  // locked rows (static and rebuilt), by English name -> their feature

std::string pageId(const ui::Menu &m) { return m.image.empty() ? m.title : m.image; }
std::string rowName(const ui::Item &it) { return it.key.empty() ? it.label : it.key; }
bool restricts() {
    constexpr auto mask = (1u << larp::menuFeatureCount) - 1;
    return !g_policy.enabled || (g_policy.features & mask) != mask;
}

void report(int f) {
    if (poster().waiting()) return;  // never queued behind (or in front of) the player's own request
    if (poster().post(larp::MenuAction::blockedFeature, pol::name(f), GetTickCount64()) == sixm::menu::RequestPoster::Post::posted)
        g_quietAnswer = true;
}
void sayBlocked(int f) {
    if (!g_blockedSay.due(f, GetTickCount64())) return;
    util::notify("%s: %s", i18n::tr(pol::label(f)).c_str(), i18n::tr("Disabled on this server").c_str());
    report(f);
}
int itemFeature(const ui::Item &it) {
    const auto found = g_rowFeature.find(rowName(it));
    return found == g_rowFeature.end() ? pol::none : found->second;
}
/// The page features under the current policy: each page's own, then pages without an image id (Visuals' and the
/// Spooner's sub-pages) that only a blocked page links to.
void mapPages() {
    const int n = ui::menuCount();
    g_pageFeature.assign(size_t(n), pol::none);
    for (int id = 0; id < n; ++id) {
        const int f = pol::pageFeature(pageId(ui::get(id)));
        if (f >= 0 && !g_policy.allows(f)) g_pageFeature[size_t(id)] = f;
    }
    for (bool grew = true; grew;) {
        grew = false;
        for (int id = 0; id < n; ++id) {
            const int f = g_pageFeature[size_t(id)];
            if (f < 0) continue;
            for (const ui::Item &it : ui::get(id).items)
                if (it.type == ui::Type::Link && it.target >= 0 && it.target < n && g_pageFeature[size_t(it.target)] < 0 &&
                    ui::get(it.target).image.empty()) {
                    g_pageFeature[size_t(it.target)] = f;
                    grew = true;
                }
        }
    }
}
/// Locks the blocked rows of page `id`; `keep`: remember what each was (a static page, unlocked in place later).
void lockPage(int id, bool keep, std::string &switchedOff) {
    ui::Menu &m = ui::get(id);
    const int page = id < int(g_pageFeature.size()) ? g_pageFeature[size_t(id)] : pol::none;
    const std::string pid = pageId(m);
    for (size_t i = 0; i < m.items.size(); ++i) {
        ui::Item &it = m.items[i];
        int f = page;
        if (f < 0 && it.type == ui::Type::Link && it.target >= 0 && it.target < int(g_pageFeature.size()))
            f = g_pageFeature[size_t(it.target)];
        if (f < 0) {
            const int row = pol::rowFeature(pid, rowName(it));
            if (row >= 0 && !g_policy.allows(row)) f = row;
        }
        if (f < 0) continue;
        g_rowFeature[rowName(it)] = f;
        if (it.badge == ui::Badge::NA && it.desc == pol::kRowText) continue;  // already locked
        if (keep) g_locked.push_back({id, i, it.label, it.desc, it.badge});
        if (it.type == ui::Type::Toggle && it.b && *it.b) {
            *it.b = false;
            if (it.fn) it.fn();  // off in the game too, as a menu change does
            switchedOff += (switchedOff.empty() ? "" : ", ") + rowName(it);
        }
        it.badge = ui::Badge::NA;
        it.desc = pol::kRowText;
    }
}
void unlockAll() {
    for (const Locked &l : g_locked) {
        if (l.menu < 0 || l.menu >= ui::menuCount()) continue;
        auto &items = ui::get(l.menu).items;
        if (l.row < items.size() && items[l.row].label == l.label) {
            items[l.row].badge = l.badge;
            items[l.row].desc = l.desc;
        }
    }
    g_locked.clear();
    g_rowFeature.clear();
    g_pageFeature.clear();
}
void applyPolicy() {
    unlockAll();
    std::string switchedOff;
    if (restricts()) {
        mapPages();
        for (int id = 0; id < ui::menuCount(); ++id)
            if (!ui::get(id).rebuild) lockPage(id, true, switchedOff);  // dynamic pages: on their next build (pageBuilt)
    }
    if (!switchedOff.empty()) {
        util::log("sixm: menu policy: %s switched off (disabled on this server)", switchedOff.c_str());
        util::notify("%s: %s", switchedOff.c_str(), i18n::tr("switched off, disabled on this server").c_str());
    }
    if (ui::isOpen()) ui::refresh();
}
void policyTick(uint64_t now) {
    if (now < g_nextPolicy) return;
    g_nextPolicy = now + 250;
    larp::MenuPolicy rec{};
    const pol::State next = sixm::menu::readPolicy(GetCurrentProcessId(), now, rec) ? pol::fromRecord(rec) : pol::State{};
    // A new page created since (a dynamic list, an addon) is mapped on the next change; pages are made at start.
    if (next == g_policy) return;
    const bool wasEnabled = !g_policy.known || g_policy.enabled;
    g_policy = next;
    util::log("sixm: menu policy: %s, features %08X", !next.known ? "legacy" : next.enabled ? "menu on" : "menu off",
              next.features);
    ui::setHome(pol::onlineOnly(next) ? g_onlineMenu : 0);
    applyPolicy();
    if (next.known && !next.enabled && ui::isOpen()) {  // turned off while open
        ui::close();
        if (g_offToast.due(next.connection)) util::toast("%s", i18n::tr(pol::kOffToast).c_str());
    } else if (next.known && next.enabled && !wasEnabled) {
        util::notify("%s", i18n::tr("The menu is on again on this server: F8").c_str());
    }
}
bool policyStops(larp::MenuAction action, bool quiet) {
    const int f = pol::actionFeature(action);
    if (f < 0 || g_policy.allows(f)) return false;
    if (!quiet) sayBlocked(f);
    return true;
}
void reportLocked(const ui::Item &it) {
    if (const int f = itemFeature(it); f >= 0 && g_blockedSay.due(f, GetTickCount64())) report(f);
}
}  // namespace

void pageBuilt(int id) {
    if (!restricts() || id < 0 || id >= ui::menuCount()) return;
    if (int(g_pageFeature.size()) != ui::menuCount()) mapPages();
    std::string switchedOff;
    lockPage(id, false, switchedOff);
}
bool hotkeyBlocked(int hotkey) {
    const int f = pol::hotkeyFeature(hotkey);
    if (f < 0 || g_policy.allows(f)) return false;
    sayBlocked(f);
    return true;
}
bool mayOpen() {
    if (!g_policy.known || g_policy.enabled) return true;
    if (g_offToast.due(g_policy.connection)) util::toast("%s", i18n::tr(pol::kOffToast).c_str());
    return false;
}
const char *naBadge(const ui::Item &it) { return it.desc == pol::kRowText ? "LOCKED" : "N/A"; }

// ---- Settings > Voice ----------------------------------------------------------------------------------------------
void load() {
    if (!g_reports) g_reports = std::make_unique<sixm::menu::CreateReports>(GetCurrentProcessId());
    if (!g_link) g_link = std::make_unique<sixm::menu::VoiceLink>(GetCurrentProcessId());
    if (!g_keys) g_keys = std::make_unique<sixm::menu::KeysLink>(GetCurrentProcessId());
}

void tick(double) {
    const uint64_t now = GetTickCount64();
    if (g_link && now >= g_nextStatus) {
        g_nextStatus = now + 250;
        voice::StatusRecord s{};
        const bool fresh = g_link->status(now, s);
        bool changed = fresh != g_have;
        if (fresh) {
            s.inputInUse.id[sizeof(s.inputInUse.id) - 1] = s.inputInUse.name[sizeof(s.inputInUse.name) - 1] = 0;
            s.settings.inputDevice[sizeof(s.settings.inputDevice) - 1] = 0;
            const bool micChanged = s.inputFallback != g_status.inputFallback ||
                                    strncmp(s.inputInUse.id, g_status.inputInUse.id, voice::deviceIdBytes) != 0;
            // Said once each time it happens: the chosen microphone is not there, and which one records instead.
            if (micChanged && s.inputFallback && s.inputInUse.id[0])
                util::notify("%s isn't available: voice chat uses %s. Settings > Voice > Microphone.", chosenMicName(s).c_str(),
                             deviceName(s.inputInUse).c_str());
            changed = changed || micChanged || s.inputCount != g_status.inputCount || s.outputCount != g_status.outputCount ||
                      s.settingsSerial != g_status.settingsSerial;
            g_status = s;
            // The settings in effect, once the client has applied what the page proposed last (or anything newer).
            if (s.settingsSerial >= g_link->lastSerial() && !(s.settings == g_edit)) {
                fromSettings(s.settings);
                changed = true;
            }
        }
        g_have = fresh;
        if (changed) ui::refresh();
    }
    if (g_keys) {
        // In a session the client must hear that the menu is open (a controller chord for a server page waits for it):
        // one line when that starts or stops working. Without a session there is no client and nothing to say.
        static int heard = -1;
        const int told = g_keys->menuOpen(ui::isOpen() || ui::textInputActive(), now, ui::textInputActive());
        if (told >= 0 && told != heard && (told == 1 || online())) {
            heard = told;
            util::log(told ? "sixm: menu open: the SixM client is told when the menu opens"
                           : "sixm: menu open: the SixM client's record is not there: a controller's page chord also fires under the menu");
        }
    }
    if (g_keys && now >= g_nextKeys) {
        g_nextKeys = now + 250;
        sixm::keys::KeyStatusRecord k{};
        const bool fresh = g_keys->status(now, k);
        const bool changed = fresh != g_haveKeys || (fresh && (k.keys != g_keyStatus.keys || k.applied != g_keyStatus.applied ||
                                                                         k.pageKeys != g_keyStatus.pageKeys));
        if (fresh && k.applied != g_keyStatus.applied && k.applied >= g_keys->lastSerial() && g_keys->lastSerial() && k.refused[0])
            util::notify("%s", k.refused);
        if (fresh) g_keyStatus = k;
        g_haveKeys = fresh;
        if (changed && (ui::currentMenu() == g_controlsMenu)) ui::refresh();
    }
    if (now >= g_nextPlayers) {
        g_nextPlayers = now + 250;
        larp::MenuPlayers list{};
        const bool fresh = sixm::menu::readPlayers(GetCurrentProcessId(), now, list);
        const bool changed = fresh != g_haveList || (fresh && list.listedAt != g_listedAt);
        if (fresh) g_players = list;
        g_haveList = fresh;
        g_listedAt = fresh ? list.listedAt : 0;
        const int cur = ui::isOpen() ? ui::currentMenu() : -1;
        // Online > Players refreshes itself every 3 s while it is open (every 15 s while the server refuses it).
        const uint64_t every = fresh && !list.listedAt && list.text[0] ? 15000 : 3000;
        if (cur == g_playersMenu && fresh && now - g_askedAt > every) askPlayers();
        if (changed && (cur == g_playersMenu || cur == g_infoMenu)) ui::refresh();
    }
    if (now >= g_nextOnline) {
        g_nextOnline = now + 250;
        larp::MenuOnline info{};
        const bool fresh = sixm::menu::readOnline(GetCurrentProcessId(), now, info);
        const bool changed = fresh != g_haveOnline ||
                             (fresh && (info.homesAt != g_homesAt || info.vehicleAt != g_vehicleAt));
        if (fresh) g_online = info;
        if (fresh && info.vehicleAt != g_vehicleAt) g_lookCar = Vehicle{};  // a new answer (a new look): fit it again
        g_haveOnline = fresh;
        g_homesAt = fresh ? info.homesAt : 0;
        g_vehicleAt = fresh ? info.vehicleAt : 0;
        const int cur = ui::isOpen() ? ui::currentMenu() : -1;
        if (changed && (cur == g_homesMenu || cur == g_vehicleMenu)) ui::refresh();
        // A page opened while another request was being answered asked nothing and showed "Asking the server..." for
        // good (0.2.41 audit): while it is open with no answer and no refusal, it asks again every 3 s.
        if (fresh && !poster().waiting() && !info.text[0]) {
            if (cur == g_homesMenu && !info.homesAt && now - g_homesAskedAt > 3000) askHomes();
            else if (cur == g_vehicleMenu && !info.vehicleAt && now - g_vehicleAskedAt > 3000) askVehicle();
        }
        // The personal vehicle's look is needed without opening its page: ask once in a while until there is an answer.
        if (fresh && !info.vehicleAt && now - g_vehicleAskedAt > 30000 && !poster().waiting()) askVehicle();
    }
    if (g_quitRow.closing() && now >= g_nextQuit) {
        g_nextQuit = now + 250;
        larp::quit::QuitState s{};
        const std::string row = g_quitRow.value();
        const char *say = g_quitRow.tick(sixm::menu::readQuit(GetCurrentProcessId(), s) ? &s : nullptr, now);
        if (say) util::notify("%s", i18n::tr(say).c_str());
        if ((say || row != g_quitRow.value()) && ui::isOpen() && ui::currentMenu() == g_onlineMenu) ui::refresh();
    }
    lookTick(now);
    spectateKeys();
    combatDefaults(now);
    policyTick(now);
    pool::tick(now);
    starterWeaponsTick(now);  // 0.2.43 (starter_weapons_menu.inl)
    arenaWeaponsTick(now);
    loadoutTick(now);
    if (now >= g_nextRace) {
        g_nextRace = now + 250;
        sixm::menu::SpectateState spectating;
        sixm::menu::PvpState pvp;
        const auto race = sixm::menu::readRace(GetCurrentProcessId(), now, &spectating, &pvp);
        if (pvp != g_pvp) {  // the PvP Protection row's status
            g_pvp = pvp;
            if (ui::isOpen() && ui::currentMenu() == g_onlineMenu) ui::refresh();
        }
        if (race != g_race) {
            if (!race.inRace) g_leaveRace.reset();
            g_race = race;
            if (ui::isOpen() && ui::currentMenu() == g_onlineMenu) ui::refresh();  // the race rows come and go
        }
        if (spectating != g_spectate) {  // Stop Spectating comes and goes on Online, Players and the player's page
            g_spectate = spectating;
            const int cur = ui::isOpen() ? ui::currentMenu() : -1;
            if (cur == g_onlineMenu || cur == g_playersMenu || cur == g_playerMenu) ui::refresh();
        }
    }
    if (now >= g_nextMissions) {
        g_nextMissions = now + 250;
        larp::MenuMissions list{};
        const bool fresh = sixm::menu::readMissions(GetCurrentProcessId(), now, list);
        const bool changed = fresh != g_haveMissions || (fresh && list.listedAt != g_missionsAt);
        if (fresh) g_missions = list;
        g_haveMissions = fresh;
        g_missionsAt = fresh ? list.listedAt : 0;
        const int cur = ui::isOpen() ? ui::currentMenu() : -1;
        // Online > Missions asks again every 2 s while it is open: lobby players and ready counts change.
        if (cur == g_missionsMenu && fresh && now - g_missionsAskedAt > 2000 && !poster().waiting()) askMissions();
        if (changed && cur == g_missionsMenu) ui::refresh();
    }
    if (now >= g_nextPages) {  // Online > Server Pages
        g_nextPages = now + 500;
        larp::MenuPages list{};
        if (!sixm::menu::readPages(GetCurrentProcessId(), now, list)) list = {};
        const bool changed = list != g_pages;
        if (list.count != g_pages.count) util::log("sixm: server pages: %u in Online > Server Pages", unsigned(list.count));
        g_pages = list;
        const int cur = ui::isOpen() ? ui::currentMenu() : -1;
        if (changed && (cur == g_pagesMenu || cur == g_onlineMenu)) ui::refresh();
        larp::MenuHeroes heroes{};
        const bool fresh = sixm::menu::readHeroes(GetCurrentProcessId(), now, heroes);
        const bool told = fresh != g_haveHeroes || (fresh && (heroes.listedAt != g_heroesAt || std::strcmp(heroes.text, g_heroes.text)));
        if (fresh) g_heroes = heroes;
        g_haveHeroes = fresh;
        g_heroesAt = fresh ? heroes.listedAt : 0;
        if (told && cur == g_heroesMenu) ui::refresh();
    }
    if (now >= g_nextRaces) {  // Online > Races (0.2.43)
        g_nextRaces = now + 250;
        larp::MenuRaces list{};
        const bool fresh = sixm::menu::readRaces(GetCurrentProcessId(), now, list);
        const bool changed = fresh != g_haveRaces || (fresh && list.listedAt != g_racesAt);
        if (fresh) g_races = list;
        g_haveRaces = fresh;
        g_racesAt = fresh ? list.listedAt : 0;
        const int cur = ui::isOpen() ? ui::currentMenu() : -1;
        const bool open = cur == g_racesMenu || cur == g_raceMenu;
        // Asked again every 2 s while Races or a race is open: lobby players and distances change.
        if (open && fresh && now - g_racesAskedAt > 2000 && !poster().waiting()) askRaces();
        if (changed && open) ui::refresh();
    }
    // Online > Character: the saved look (from the server) and the creator mode (with the game module).
    if (now >= g_nextLookRead) {
        g_nextLookRead = now + 250;
        larp::MenuCreator look{};
        const bool fresh = sixm::menu::readCreator(GetCurrentProcessId(), now, look);
        const bool changed = fresh != g_haveLook || (fresh && look.lookAt != g_lookAt);
        if (fresh) g_look = look;
        g_haveLook = fresh;
        // The server's look is only known here after an answer to online.creator.*: asked quietly as soon as the
        // admission is live, so the launcher's look is compared on join, not only once Online > Character is opened.
        if (g_admissionLook.shouldAsk(fresh, look, now, poster().waiting()) &&
            poster().post(larp::MenuAction::creatorGet, nullptr, now) == sixm::menu::RequestPoster::Post::posted) {
            g_admissionLook.asked(look.connection, now);
            g_quietAnswer = true;
            g_lookAskPending = true;
            util::log("sixm: creator: asking the server's look for this admission (try %d)", g_admissionLook.tries());
        }
        // The launcher's look (sixm-look.json), once per admission: sent quietly when it is newer than the server's
        // look (or the server has none). When the server's look is newer, it is written to the file instead, so the
        // launcher shows it and the older one is never sent back.
        if (g_admissionLook.shouldCheck(fresh, look, poster().waiting())) {
            g_admissionLook.checked(look.connection);
            const sixm::menu::LookFile file = readLookFile();
            const std::string have(look.model, strnlen(look.model, sizeof(look.model)));
            if (sixm::menu::lookFileWins(file, look) && !(g_lookWasRefused && file.model == g_lookRefused)) {
                const larp::CreatorFace *f = file.model.empty() ? nullptr : larp::creatorFaceById(file.model.c_str());
                const auto action = file.model.empty() ? larp::MenuAction::creatorReset : larp::MenuAction::creatorSet;
                // The body shape and the outfit go with the person when the file has them (an older launcher's file keeps
                // the server's); an outfit that is not the person's is left out.
                const uint32_t outfit = f && larp::creatorOutfitIndex(f->key, file.outfit) >= 0 ? file.outfit : 0u;
                if ((file.model.empty() || f) && !policyStops(action, true) &&
                    poster().post(action, f ? f->id : nullptr, now, nullptr, file.hasShape ? int16_t(file.fat) : larp::menuShapeNone,
                                  int16_t(file.muscle), outfit, file.hasDetail ? &file.detail : nullptr,
                                  file.hasPieces ? &file.pieces : nullptr) ==
                        sixm::menu::RequestPoster::Post::posted) {
                    g_quietAnswer = true;  // an automatic sync: the server's own notice says it worked; a refusal is logged
                    g_lookSyncing = file.model;
                    g_lookSyncPending = true;
                    util::log("sixm: creator: the launcher's look %s sent (body %s %d %d; chosen %llu, the server's %llu)",
                              file.model.empty() ? "(story character)" : file.model.c_str(), file.hasShape ? "fat, muscle" : "kept",
                              file.fat, file.muscle, (unsigned long long)file.serial, (unsigned long long)look.changedAt);
                } else if (!file.model.empty() && !f) {
                    util::log("sixm: creator: the launcher's look %s is not a person this game knows", file.model.c_str());
                }
            } else if (sixm::menu::lookFileStale(file, look)) {
                writeLookModel(have.c_str(), look.fat, look.muscle, look.detail, look.changedAt, "server", look.outfit, &look.pieces);
                util::log("sixm: creator: the server's look %s is newer than the launcher's: written for the launcher",
                          have.empty() ? "(story character)" : have.c_str());
            } else {
                util::log("sixm: creator: the launcher's look %s kept as it is (the server's %s, saved %d, changed %llu; file %s %llu)",
                          file.valid ? (file.model.empty() ? "(story character)" : file.model.c_str()) : "(none)",
                          have.empty() ? "(story character)" : have.c_str(), int(look.saved),
                          (unsigned long long)look.changedAt, file.valid ? "chosen" : "unreadable", (unsigned long long)file.serial);
            }
        }
        // A first-time character (0.2.42): once the launcher's look had its chance and the server still has none, the
        // creator opens by itself with its intro, once per admission, as soon as the game module can show it.
        if (fresh && look.lookAt && !look.saved && look.connection && g_autoOpenedFor != look.connection && !g_lookSyncPending &&
            !g_lookAskPending && !poster().waiting() && online() && !creatorLink().active()) {
            larp::CreatorStatus st{};
            if (creatorLink().status(now, st) && st.worldReady) {
                g_autoOpenedFor = look.connection;
                g_introNext = true;
                openFromPauseMenu({buildOnlineMenu(), g_characterMenu, g_creatorMenu});
                util::log("sixm: creator: a first-time character: the creator opens with its intro");
            }
        }
        g_lookAt = fresh ? look.lookAt : 0;
        const int cur = ui::isOpen() ? ui::currentMenu() : -1;
        if (changed && (cur == g_characterMenu || creatorPage(cur))) ui::refresh();
        // Online > Character without the server's look yet (its ask met a busy poster): asked again every 3 s while open.
        if (cur == g_characterMenu && fresh && !look.lookAt && !look.text[0] && !poster().waiting() && now - g_lookAskedAt > 3000)
            askLook();
    }
    {
        // Entering the Edit Appearance page (by its link, or the menu reopening on it) starts the creator.
        static int lastPage = -1;
        const int page = ui::isOpen() ? ui::currentMenu() : -1;
        if (page == g_creatorMenu && lastPage != g_creatorMenu && g_creatorMenu >= 0 && online() && !creatorLink().active()) {
            openCreator();
            ui::refresh();  // Body and Face show the person the creator starts on
        }
        lastPage = page;
    }
    pumpMapFilter(now);
    // The pause menu's Online > Create Character / My Character (the game module's CreatorOpenRequest, written once the
    // pause menu has closed) opens Online > Character > Edit Appearance, which starts the creator.
    {
        static uint64_t handledOpen = 0, nextOpenRead = 0;
        // The game module owns the record; kept open once found (before that, looked for every 100 ms).
        static std::unique_ptr<larp::RecordChannel<larp::CreatorOpenRequest>> channel;
        if (now >= nextOpenRead) {
            nextOpenRead = now + 100;
            if (!channel) {
                auto c = std::make_unique<larp::RecordChannel<larp::CreatorOpenRequest>>();
                if (c->open(GetCurrentProcessId(), false)) channel = std::move(c);
            }
            larp::CreatorOpenRequest r{};
            if (channel && channel->transfer(r, false) && r.version == 1 && r.pid == GetCurrentProcessId() && r.serial &&
                r.serial != handledOpen) {
                handledOpen = r.serial;
                if (larp::creatorFresh(r.stamp, now, 5000) && r.page == larp::CreatorOpenRequest::voice) {
                    openFromPauseMenu({buildOnlineMenu(), buildVoiceMenu()});
                    util::log("sixm: voice settings opened from the pause menu");
                } else if (larp::creatorFresh(r.stamp, now, 5000) && online() && g_creatorMenu >= 0) {
                    openFromPauseMenu({buildOnlineMenu(), g_characterMenu, g_creatorMenu});
                    util::log("sixm: creator: opened from the pause menu");
                }
            }
        }
    }
    if (g_creator) {
        // Leaving the Edit Appearance page (Back, closing the menu) keeps the changes: a changed look is saved like Save,
        // an unchanged one closes the creator as you were (0.2.41, report: leaving was Cancel and lost the change).
        int cur = ui::isOpen() ? ui::currentMenu() : -1;
        if (g_creator->active() && !creatorPage(cur)) leaveCreator(now);
        // The camera frames what the highlighted row changes (Auto), or the view the player holds; the game module glides
        // between them (creator_host.inl).
        if (g_creator->active() && creatorPage(cur)) {
            // Tabs: Q / E (pad LB / RB) move to the tab before or after, Tab to the next (Shift+Tab back), and a tab's
            // Next row to the next; the creator stays open.
            constexpr int padLB = VK_GAMEPAD_LEFT_SHOULDER, padRB = VK_GAMEPAD_RIGHT_SHOULDER;
            constexpr int padX = VK_GAMEPAD_X, padY = VK_GAMEPAD_Y;
            constexpr int stickUp = VK_GAMEPAD_RIGHT_THUMBSTICK_UP, stickDown = VK_GAMEPAD_RIGHT_THUMBSTICK_DOWN;
            constexpr int stickRight = VK_GAMEPAD_RIGHT_THUMBSTICK_RIGHT, stickLeft = VK_GAMEPAD_RIGHT_THUMBSTICK_LEFT;
            const int asked = g_tabStepAsk;
            g_tabStepAsk = 0;
            if (const int tab = creatorTab(cur); tab >= 0) {
                const bool tabKey = ui::keyPressed(VK_TAB), shift = ui::keyDown(VK_SHIFT);
                int step = ui::keyPressed('E') || ui::keyPressed(padRB) || (tabKey && !shift) ? 1
                           : ui::keyPressed('Q') || ui::keyPressed(padLB) || (tabKey && shift) ? -1
                                                                                                : 0;
                if (!step) step = asked;
                if (step) {
                    ui::pop();
                    ui::push(g_tabPages[(tab + step + 8) % 8]);
                    cur = ui::currentMenu();
                }
            }
            // Look around: A / D and W / S (the right stick) orbit the camera round the person, Z / X zoom.
            {
                static uint64_t lastLook = 0;
                const float dt = lastLook ? std::min(0.1f, float(now - lastLook) / 1000.f) : 0.f;
                lastLook = now;
                const auto &pad = controller::motion;
                const int yaw = int(ui::keyDown('D') || ui::keyDown(stickRight) || pad.yaw > 0) -
                                int(ui::keyDown('A') || ui::keyDown(stickLeft) || pad.yaw < 0);
                const int pitch = int(ui::keyDown('W') || ui::keyDown(stickUp) || pad.pitch > 0) -
                                  int(ui::keyDown('S') || ui::keyDown(stickDown) || pad.pitch < 0);
                const int zoom = int(ui::keyDown('X') || pad.zoom > 0) - int(ui::keyDown('Z') || pad.zoom < 0);
                static float fy = 0, fp = 0, fz = 100;
                if (yaw || pitch || zoom) {
                    fy += float(yaw) * 120.f * dt;
                    fp = std::clamp(fp + float(pitch) * 60.f * dt, -20.f, 35.f);
                    fz = std::clamp(fz + float(zoom) * 60.f * dt, 60.f, 150.f);
                    while (fy > 180.f) fy -= 360.f;
                    while (fy < -180.f) fy += 360.f;
                    g_orbitYaw = int(std::lround(fy)), g_orbitPitch = int(std::lround(fp)), g_zoom = int(std::lround(fz));
                    creatorLink().orbit(g_orbitYaw, g_orbitPitch, g_zoom);
                } else {
                    fy = float(g_orbitYaw), fp = float(g_orbitPitch), fz = float(g_zoom);
                }
            }
            larp::CreatorView want = larp::CreatorView::full;
            const std::string row = ui::currentLabel();
            const int slot = rowSlot(row);
            if (g_view > 0) want = larp::CreatorView(std::min(g_view - 1, int(larp::creatorViewCount) - 1));
            else if (cur == g_faceShapeMenu) want = larp::CreatorView::face;  // the face shape shows close up only
            else if (cur == g_bodyPartsMenu) want = larp::CreatorView::full;
            else if (slot >= 0) want = slotView(size_t(slot));
            else if (cur == g_tabPages[6]) want = larp::CreatorView::body;  // tattoos
            else if (row == "Person" || row == "Show") want = larp::CreatorView::face;
            else if (row == "Their Outfit" || row == "Body" || row == "Rotate") want = larp::CreatorView::full;
            // R (pad X): the highlighted row at random; Delete (pad Y) on a slot row: take it off, or give it back.
            if (ui::keyPressed('R') || ui::keyPressed(padX)) {
                if (slot >= 0) randomSlot(size_t(slot));
                else if (row == "Person") randomPerson();
                else if (row == "Their Outfit") {
                    if (const larp::CreatorFace *f = chosenFace())
                        if (const size_t n = larp::creatorOutfits(f->key)) { g_outfit = int(size_t(rand()) % n); previewOutfit(); ui::refresh(); }
                }
            }
            if (slot >= 0 && (ui::keyPressed(VK_DELETE) || ui::keyPressed(padY)) && row == slotRowLabel(size_t(slot))) {
                const auto *p = g_pieces.in(size_t(slot));
                g_slotRow[slot] = p && p->off ? 0 : 1;
                slotChanged(size_t(slot));
            }
            if (cur == g_creatorMenu) {
                // Delete puts the highlighted body row back on the person's own body.
                if ((row == "Body Fat" || row == "Muscle") && ui::keyPressed(VK_DELETE) && !bodyBlocked()) {
                    (row == "Body Fat" ? g_fat : g_muscle) = 0;
                    previewShape();
                    ui::refresh();
                }
            }
            // Delete on Body Parts or Face Shape puts the highlighted row back on the person's own.
            if ((cur == g_faceShapeMenu || cur == g_bodyPartsMenu) && ui::keyPressed(VK_DELETE) && !bodyBlocked()) {
                bool hit = false;
                for (int i = 0; i < sixm::look::partCount; ++i)
                    if (cur == g_bodyPartsMenu && row == sixm::look::parts[i].label) g_parts[i] = 0, hit = true;
                for (int i = 0; i < sixm::look::faceCount; ++i)
                    if (cur == g_faceShapeMenu && row == sixm::look::faces[i].label) g_faceVals[i] = 0, hit = true;
                if (hit) {
                    g_type = sixm::look::typeOfParts(shapeDetail());
                    previewShape();
                    ui::refresh();
                }
            }
            // A new framing starts from straight on: look around is for the framing you are at.
            if (uint32_t(want) != g_framed && (g_orbitYaw || g_orbitPitch || g_zoom != 100)) {
                g_orbitYaw = g_orbitPitch = 0;
                g_zoom = 100;
                creatorLink().orbit(0, 0, 100);
            }
            if (uint32_t(want) != g_framed) {
                g_framed = uint32_t(want);
                creatorLink().view(want);
            }
        }
        // The intro plays with the menu hidden (it stays open: the creator is its page).
        ui::veil(g_creator->active() && g_haveCreatorStatus && g_creatorStatus.visit == g_creator->visit() && g_creatorStatus.intro);
        g_creator->tick(now);
        if (now >= g_nextCreatorStatus) {
            g_nextCreatorStatus = now + 200;
            larp::CreatorStatus s{};
            const bool fresh = g_creator->status(now, s);
            const bool changed = fresh != g_haveCreatorStatus || (fresh && (s.state != g_creatorStatus.state || s.visit != g_creatorStatus.visit ||
                                                                            s.cameraRendering != g_creatorStatus.cameraRendering));
            if (fresh) {
                // Said once each: why the creator can't open or show a person, and a save that could not move you.
                const bool mine = s.visit && s.visit == g_creator->control().visit;
                std::string say;
                if (mine && s.state == larp::CreatorStatus::failed && s.text[0]) say = s.text;
                if (s.savedSerial && s.savedSerial == g_creator->control().actionSerial && !s.saveOk && s.text[0]) say = s.text;
                if (!say.empty() && say != g_creatorSaid) {
                    g_creatorSaid = say;
                    util::notify("%s", say.c_str());
                }
                g_creatorStatus = s;
            }
            g_haveCreatorStatus = fresh;
            if (changed && ui::isOpen() && creatorPage(ui::currentMenu())) ui::refresh();
        }
    }
    pendingSaveTick(now);
    autoSaveTick(now);
    socialTick(now);  // Online > Emotes & Name Tags: the name tag toggle for the game module, what plays
    scenarioRowsTick(now);  // 0.2.44: Animations rows tell the game module their scenario (player states)
    larp::VehicleCreateReport report{};
    if (g_reports && g_reports->next(now, report)) {
        g_spawnWatch.reported(report.model);
        const Entry *e = catalogueEntry(report.model);
        const std::string label = e ? std::string(e->label) : util::fmt("0x%016llX", (unsigned long long)report.model);
        if (report.state == larp::VehicleCreateReport::created) {
            util::log("sixm: the game created %s for you", label.c_str());
            g_fallback.created(report.model, e ? e->model : "", e && sixm::menu::groundVehicle(e->category, e->model));
        } else if (report.state == larp::VehicleCreateReport::failed) {
            util::log("sixm: the game could not create %s (%s)", label.c_str(), report.reason);
            g_bringBack = g_fallback.failed(report.model);
            if (g_bringBack.empty()) {
                util::notify("The game couldn't create %s (%s). Pick another vehicle in the Vehicle Spawner.", label.c_str(),
                             report.reason);
            } else {
                const Entry *back = catalogueEntry(g_bringBack.c_str());
                util::notify("The game couldn't create %s (%s): bringing back your %s.", label.c_str(), report.reason,
                             back ? back->label : g_bringBack.c_str());
                g_bringBackAt = g_spawnAskedAt + kSpawnCooldownMs;
            }
        }
    }
    if (const uint64_t lost = g_spawnWatch.lost(now)) {
        const Entry *e = catalogueEntry(lost);
        const std::string label = e ? std::string(e->label) : std::string("vehicle");
        util::log("sixm: spawn: the server took %s 20 s ago and the game neither created nor refused it (look for \"SixM "
                  "vehicle\" lines in ViceHook.log)", label.c_str());
        util::notify("Your %s didn't appear. Move to an open spot and spawn it again.", label.c_str());
    }
    // The car that worked last, once the server's spawn cooldown allows another spawn.
    if (!g_bringBack.empty() && now >= g_bringBackAt && !poster().waiting()) {
        const std::string back = std::exchange(g_bringBack, std::string());
        const Entry *e = catalogueEntry(back.c_str());
        post(larp::MenuAction::spawnVehicle, back.c_str(), e ? std::string(e->label) : back);
    }
    if (!g_poster) return;
    sixm::menu::RequestPoster::Answer answer;
    if (g_poster->poll(now, answer)) {
        g_lastAnswer = answer.text;
        g_spawnWatch.answered(answer.ok, now);
        // A list's own answer is shown on its page; a look save as "Appearance saved" (or why not); everything else as a
        // notification.
        const bool quiet = std::exchange(g_quietAnswer, false);
        if (std::exchange(g_autoAnswer, false)) {
            g_autoSave.answered(answer.ok, now);
            if (!answer.ok) util::log("sixm: creator: auto-save not taken (%d): %s", g_autoSave.failures(), answer.text.c_str());
        } else if (std::exchange(g_saveAnswer, false)) {
            if (answer.ok) util::notify("Appearance saved");
            else util::notify("Appearance not saved: %s", answer.text.c_str());
        } else if (answer.left && !g_leftServer.empty()) {
            util::notify("You left %s", g_leftServer.c_str());
        } else if (!quiet) {
            util::notify("%s", answer.text.c_str());
        }
        if (std::exchange(g_lookAskPending, false) && !answer.ok)
            util::log("sixm: creator: the server's look could not be read (try %d of %d): %s", g_admissionLook.tries(),
                      sixm::menu::AdmissionLook::maxTries, answer.text.c_str());
        if (std::exchange(g_lookSyncPending, false) && !answer.ok) {
            // This server doesn't offer the person (an older catalogue, a community server): not sent again while the
            // game runs. No answer at all (the client went away) is not a refusal: the next admission tries again.
            if (answer.text.rfind("No answer from the SixM client", 0) != 0) {
                g_lookRefused = g_lookSyncing;
                g_lookWasRefused = true;
            }
            util::log("sixm: creator: the server refused the launcher's look %s: %s", g_lookSyncing.c_str(), answer.text.c_str());
        }
    }
}

int buildVoiceMenu() {
    static int built = -1;
    if (built >= 0) return built;
    const int id = built = ui::create("Voice", "voice");
    ui::get(id).remember = false;  // the SixM client keeps these (voice.cfg), not the menu
    ui::get(id).rebuild = [](ui::Menu &m) {
        if (!g_have) {
            m.info("Voice Chat", "Join a SixM server to change your voice settings: the SixM client keeps them and uses "
                   "them as soon as you're in.", [] { return i18n::tr("Not connected"); });
            return;
        }
        m.list("Voice Chat", &g_mode, {"Push to Talk", "Open Mic", "Off"},
               "Push to Talk: the others hear you while you hold the key (or the pad buttons). Open Mic: whenever you speak "
               "louder than Open Mic Threshold. Off: you're muted (you still hear the others).", [] { propose(); })
            .action("Push-to-Talk Key", "Press this, then the key to hold while you talk, or hold one pad button and press "
                    "another (both held talk). Esc: no pad buttons (and not the PS mic button). Backspace cancels.", [] {
                g_waitingKey = true;
                ui::refresh();
                ui::captureAnyKey([](int vk) {
                    g_waitingKey = false;
                    if (vk & ui::kPadCaptured) {
                        const int bits = vk & 0xFFFF;
                        if (bits & ~int(voice::padButtons)) {
                            util::notify("LT and RT can't be push-to-talk buttons: pick two others");
                            return ui::refresh();
                        }
                        g_edit.pttPad = uint16_t(bits);
                    } else if (vk == ui::kCaptureClear) {
                        g_edit.pttPad = 0;
                        g_edit.setPsMic(false);
                    } else if (vk > 0 && vk < 0xFF) {
                        g_edit.pttKey = uint32_t(vk);
                    } else {
                        return ui::refresh();
                    }
                    propose();
                    util::notify("Push to talk: %s", keyText(g_edit).c_str());
                    ui::refresh();
                });
            })
            .val([] { return g_waitingKey ? i18n::tr("press a key...") : keyText(g_edit); });
        radioKeyRow(m);
        m.list("Microphone", &g_mic, deviceOptions(g_status.inputs, g_status.inputCount),
                  "Which microphone the voice chat records. Windows Default follows Windows' sound settings.", [] { propose(); })
            .info("Microphone in Use", "The microphone the voice chat records now. When the one you chose is unplugged or "
                  "won't open, it records from Windows' default instead and says so here.", [] { return micInUseText(); })
            .list("Speakers", &g_spk, deviceOptions(g_status.outputs, g_status.outputCount),
                  "Where you hear the other players. Windows Default follows Windows' sound settings.", [] { propose(); })
            .integer("Microphone Volume", &g_in, 0, 200, 10, "%d%%", "How loud the others hear you.", [] { propose(); })
            .integer("Voice Volume", &g_out, 0, 200, 10, "%d%%", "How loud you hear the other players.", [] { propose(); })
            .integer("Open Mic Threshold", &g_threshold, -70, -10, 5, "%d dB", "With Open Mic: how loud you must speak "
                     "before the others hear you. Lower picks up quieter speech (and more background noise).", [] { propose(); })
            .info("Microphone Level", "What your microphone hears now: speak and watch it move.",
                  [] { return util::fmt("%u%%", unsigned(g_status.inputLevel)); })
            .info("Voice on This Server", "Whether this server has voice chat, and how far away you can be heard.", [] {
                if (!g_status.serverVoice) return i18n::tr("not on this server");
                return g_status.available ? util::fmt("%.0f m", double(g_status.rangeM)) : i18n::tr("no microphone or codec");
            });
    };
    return id;
}
}  // namespace sixm_menu

// ---- Online --------------------------------------------------------------------------------------------------------
namespace sixm_menu {
// The creator's steps (0.2.42): each tab is a step, its title "Step 3 of 8: Tops",
// a row at the top says what to do (a first look: every tab, then Save on Finish) and the next step's key, and a Next
// row at the bottom moves on (as E / Tab do). The move itself is made by the per-frame tab code (g_tabStepAsk).
bool creatorFirstLook() { return creatorLink().active() ? g_creatorFirst : !(g_haveLook && g_look.saved); }
void creatorStepTop(ui::Menu &m, int tab) {
    const int next = (tab + 1) % 8;
    if (tab == 7) {
        m.info(creatorFirstLook() ? "Last Step: Save Your Character" : "Last Step: Save Your Changes",
               "Save Character (below) makes you this person and puts you in the world. The server keeps your look: everyone "
               "sees you as this person, every time you join. Change it any time in F8 > Online > Character.",
               [] { return std::string("Save below"); });
        return;
    }
    const std::string label = creatorFirstLook() ? std::string("Do Every Tab, Then Save on Finish")
                                                 : util::fmt("Step %d of 8: %s", tab + 1, kCreatorTabs[size_t(tab)].c_str());
    m.info(label, "The creator has 8 steps, one per tab: You, Face, Tops, Legs, Shoes, Extras, Ink and Finish. E or Tab goes "
           "to the next one, Q to the one before (pad RB / LB). Finish saves your character.",
           [next] { return util::fmt("Next: %s  (E)", kCreatorTabs[size_t(next)].c_str()); });
}
void creatorStepNext(ui::Menu &m, int tab) {
    const int next = (tab + 1) % 8;
    m.action(util::fmt("Next: %s", kCreatorTabs[size_t(next)].c_str()),
             next == 7 ? "Go to Finish: save your character there." : "Go to the next step. E or Tab does the same.",
             [] { g_tabStepAsk = 1; })
        .val([] { return std::string("E / Tab"); });
}
// PvP Protection (0.2.43, server/combat.cpp): the server decides and answers; the row shows its word (the presentation
// record, g_pvp). On Online and on Kerosene's Player page next to God Mode (sixm_menu.h).
void pvpRow(ui::Menu &m) {
    m.action("PvP Protection", "On: other players can't hurt you (bullets, punches, explosives, running you over) and "
             "you can't hurt them. The world still can: falls, fire, NPCs, traffic, the police. Not while you're wanted "
             "or in a fight, and at most once every 30 s.", [] {
        if (!online()) return util::notify("Join a SixM server first");
        const auto action = g_pvp.on ? larp::MenuAction::pvpProtectionOff : larp::MenuAction::pvpProtectionOn;
        if (policyStops(action)) return;
        if (g_pvp.known && !g_pvp.available && !g_pvp.on) return util::notify("PvP Protection: not on this server");
        const auto p = poster().post(action, nullptr, GetTickCount64());
        if (p != sixm::menu::RequestPoster::Post::posted) return notPosted(p, "Join a SixM server first");
        g_quietAnswer = false;  // the server's answer is the notice
    }).val([] {
        if (!online() || !g_pvp.known) return std::string();
        if (!g_pvp.available && !g_pvp.on) return i18n::tr("not on this server");
        return g_pvp.on ? i18n::tr("On") : i18n::tr("Off");
    });
}

// The big map's Online switch (0.2.47, adapters/larp/map_filter.hpp): the game module keeps the choice and does the work;
// this row shows it and asks for another. The key on the map (O, left stick press) changes the same choice.
namespace {
int g_mapShows = 0;
larp::map_filter::Reason g_mapReason = larp::map_filter::Reason::offline;
bool g_mapKnown = false;
uint64_t g_mapAskedAt = 0;
void pumpMapFilter(uint64_t now) {
    static uint64_t next = 0;
    static std::unique_ptr<larp::RecordChannel<larp::map_filter::Status>> channel;  // the game module owns it
    if (now < next) return;
    next = now + 250;
    if (!channel) {
        auto c = std::make_unique<larp::RecordChannel<larp::map_filter::Status>>();
        if (c->open(GetCurrentProcessId(), false)) channel = std::move(c);
    }
    larp::map_filter::Status s{};
    if (!channel || !channel->transfer(s, false)) return;
    const bool known = s.usable(GetCurrentProcessId(), now);
    const auto reason = larp::map_filter::Reason(s.reason);
    if (known != g_mapKnown || reason != g_mapReason) {
        g_mapKnown = known;
        g_mapReason = reason;
        if (ui::isOpen()) ui::refresh();
    }
    if (known && now - g_mapAskedAt > 1000) g_mapShows = int(larp::map_filter::modeOf(s.mode));  // the key on the map may have changed it
}
void askMapFilter() {
    static std::unique_ptr<larp::RecordChannel<larp::map_filter::Ask>> channel;
    static uint64_t serial = GetTickCount64();
    if (!channel) {
        auto c = std::make_unique<larp::RecordChannel<larp::map_filter::Ask>>();
        if (!c->open(GetCurrentProcessId(), true)) return util::notify("Map: the choice could not be sent");
        channel = std::move(c);
    }
    larp::map_filter::Ask ask{};
    ask.pid = GetCurrentProcessId();
    ask.serial = ++serial;
    ask.mode = uint8_t(larp::map_filter::modeOf(uint32_t(g_mapShows)));
    if (channel->transfer(ask, true)) g_mapAskedAt = GetTickCount64();
}
void mapRow(ui::Menu &m) {
    if (!g_mapKnown || (g_mapReason != larp::map_filter::Reason::none && g_mapReason != larp::map_filter::Reason::offline)) {
        m.info("Map Shows", "Which icons the big map shows. It needs the SixM game module and this version of the game.",
               [] { return i18n::tr(g_mapKnown ? larp::map_filter::text(g_mapReason) : "not available"); });
        return;
    }
    std::vector<std::string> names;
    for (const auto &mode : larp::map_filter::modes) names.push_back(i18n::tr(mode.label));
    m.list("Map Shows", &g_mapShows, names, "What the big map shows: everything, only SixM Online's places and players, only the "
           "game's own, or one part of SixM Online. With the map open, O or a press of the left stick changes it too. The "
           "minimap keeps everything.", [] { askMapFilter(); });
}
}  // namespace

int buildOnlineMenu() {
    static int built = -1;
    if (built >= 0) return built;
    const int id = built = g_onlineMenu = ui::create("Online", "online");
    ui::get(id).remember = false;
    g_playersMenu = ui::create("Players", "players");
    g_playerMenu = ui::create("Player", "players");
    g_infoMenu = ui::create("Server Info", "server_info");
    g_controlsMenu = ui::create("Controls", "controls");
    g_homesMenu = ui::create("Apartments", "online");
    g_vehicleMenu = ui::create("Personal Vehicle", "online");
    g_characterMenu = ui::create("Character", "online");
    g_creatorMenu = ui::create("Edit Appearance", "online");
    g_faceShapeMenu = ui::create("Face Shape", "online");
    g_bodyPartsMenu = ui::create("Body Parts", "online");
    // The creator's tabs (0.2.42): You is Edit Appearance, Face the face shape page; the rest are their own pages.
    g_tabPages[0] = g_creatorMenu;
    g_tabPages[1] = g_faceShapeMenu;
    for (int t = 2; t < 8; ++t) g_tabPages[t] = ui::create("Edit Appearance", "online");
    for (int t = 0; t < 8; ++t) {
        ui::Menu &tab = ui::get(g_tabPages[t]);
        tab.title = util::fmt("Step %d of 8  %s", t + 1, kCreatorTabs[size_t(t)].c_str());  // where you are (set again on opening)
        tab.tabs = kCreatorTabs;
        tab.tabActive = [t] { return t; };
        tab.tabHintLeft = "< Q";
        tab.tabHintRight = "E / Tab >";
        tab.remember = false;
    }
    g_missionsMenu = ui::create("Missions", "online");
    g_minigolfMenu = ui::create("Minigolf", "online");
    g_pagesMenu = ui::create("Server Pages", "online");
    g_heroesMenu = ui::create("Heroes", "online");
    g_racesMenu = ui::create("Races", "online");
    g_raceMenu = ui::create("Race", "online");
    for (int page : {id, g_playersMenu, g_playerMenu, g_infoMenu, g_controlsMenu, g_homesMenu, g_vehicleMenu, g_characterMenu, g_creatorMenu,
                     g_faceShapeMenu, g_bodyPartsMenu,
                     g_missionsMenu, g_minigolfMenu, g_racesMenu, g_raceMenu, g_pagesMenu, g_heroesMenu})
        ui::get(page).remember = false;
    const int voiceM = buildVoiceMenu();
    const int socialM = buildSocialMenu();
    const int poolM = pool::build();

    ui::get(id).rebuild = [=](ui::Menu &m) {
        m.info("Status", "Whether this game is in a SixM server, and which.", [] {
            if (!online()) return i18n::tr("Not connected");
            const std::string server = g_haveList ? fieldText(g_players.server, sizeof(g_players.server)) : std::string();
            return server.empty() ? i18n::tr("Connected") : server;
        });
        if (g_spectate.active)
            m.action("Stop Spectating", "Your camera goes back to you. Backspace does the same with the menu closed.",
                     [] { stopSpectating(); })
                .val([] { return g_spectate.name; });
        m.link("Players", g_playersMenu, "Everyone on this server: their ping and voice. Select a player for a waypoint to them, "
               "to teleport to them or to spectate them.", [] { askPlayers(); });
        if (serverHasHeroes())
            m.link("Heroes", g_heroesMenu, "Be a superhero: choose one and you have the powers and the costume. Everyone sees it.",
                   [] { askHeroes(); });
        if (g_pages.count)  // the server's own pages: with a controller this list is the way to each of them
            m.link("Server Pages", g_pagesMenu, "The pages this server made: shops, jobs, texts. Choose one to open it.")
                .val([] { return std::to_string(g_pages.count); });
        m.action("Open Chat", "Talk to everyone on the server. The chat key opens it too (Controls).", [] {
            const auto p = poster().post(larp::MenuAction::openChat, nullptr, GetTickCount64());
            if (p != sixm::menu::RequestPoster::Post::posted) return notPosted(p, "Join a SixM server to chat");
            g_quietAnswer = false;
            ui::close();
        });
        m.link("Character", g_characterMenu, "Your SixM Online look: choose your body and your face from the game's own people. "
               "The server keeps it and everyone sees you as that person.", [] { askLook(); });
        m.link("Emotes & Name Tags", socialM, "Dance, smoke or have a drink: everyone near you sees it. Show or hide the names "
               "above the other players.");
        pvpRow(m);  // 0.2.43: PvP protection (also on the Player page, next to God Mode)
        m.link("Apartments", g_homesMenu, "SixM Online apartments: pick the one you live in, and whether you start there.",
               [] { askHomes(); });
        // 0.2.43: the Homes page (online.property): homes for sale, your homes, settings. Chat /homes does the same.
        m.action("Homes", "Homes for sale and the homes you own: buy, sell, set as home, show on the map. Inside your home, "
                 "H furnishes it.", [] {
            post(larp::MenuAction::openHomes, nullptr, i18n::tr("Homes"));
            ui::close();  // the page opens once no menu is in front
        });
        m.link("Personal Vehicle", g_vehicleMenu, "Your personal vehicle: register the car you drive, have it delivered, or "
               "release it. The server keeps it and brings it when you join.", [] { askVehicle(); });
        mapRow(m);
        m.link("Races", g_racesMenu, "Street races against other players: see who is waiting, join one, or set a GPS "
               "waypoint to its start. A race starts with 2 or more racers, each in their own car.", [] { askRaces(); });
        m.link("Missions", g_missionsMenu, "Co-op missions: small jobs you do together with other players. Start one or "
               "join a lobby, get ready, and the server pays everyone who took part.", [] { askMissions(); });
        m.link("Pool", poolM, "8-ball at the pool table you stand at: play another player, aim and shoot from this page. "
               "Everyone nearby sees the game; the winner gets a small reward.");
        m.link("Minigolf", g_minigolfMenu, "Minigolf with 2-4 players at the nearest course: join "
               "its lobby, start it now, or leave.");
        // Only in a race: Respawn while racing, Leave Race from the lobby until the race ends (finished included).
        if (g_race.racing)
            m.action("Respawn at Checkpoint", "Puts you back at your last race checkpoint, facing the next one.", [] {
                const auto p = poster().post(larp::MenuAction::respawnRace, nullptr, GetTickCount64());
                if (p != sixm::menu::RequestPoster::Post::posted) return notPosted(p, "Join a SixM server first");
                g_quietAnswer = false;  // the server's answer is the notice
            });
        if (g_race.inRace)
            m.action("Leave Race", "Leaves the race you are in, at any point (it counts as not finished). Press twice.", [] {
                const uint64_t now = GetTickCount64();
                if (!g_leaveRace.press(now)) {
                    util::notify("Press Leave Race again to leave the race");
                    return ui::refresh();
                }
                const auto p = poster().post(larp::MenuAction::leaveActivity, nullptr, now);
                if (p != sixm::menu::RequestPoster::Post::posted) return notPosted(p, "Join a SixM server first");
                g_quietAnswer = false;  // the server's answer is the notice
                ui::refresh();
            }).val([] { return g_leaveRace.armed(GetTickCount64()) ? i18n::tr("press again") : std::string(); });
        m.link("Voice", voiceM, "Proximity voice: push to talk or an open microphone, the push-to-talk key, your microphone and "
               "speakers, and how loud you and the others are.");
        m.link("Controls", g_controlsMenu, "Every SixM key, and the ones you can change: chat, player list and push to talk.");
        m.link("Server Info", g_infoMenu, "The server's name, how many play, your ping and this SixM version.", [] { askPlayers(); });
        m.action("Leave Server", "Leaves the server cleanly and goes back to your own game. Press twice.", [] {
            const uint64_t now = GetTickCount64();
            if (!online()) return util::notify("You're not in a SixM server");
            if (!g_leaveArmedAt || now - g_leaveArmedAt > 4000) {
                g_leaveArmedAt = now;
                util::notify("Press Leave Server again to leave");
                return ui::refresh();
            }
            g_leaveArmedAt = 0;
            g_leftServer = serverName();
            if (poster().post(larp::MenuAction::leaveServer, nullptr, now) == sixm::menu::RequestPoster::Post::posted) ui::close();
            else util::notify("The SixM client didn't answer: try again");
        }).val([] {
            return g_leaveArmedAt && GetTickCount64() - g_leaveArmedAt <= 4000 ? i18n::tr("press again") : std::string();
        });
        // Alt+F4 in a server ends the game with SixM's changes still in it; this way they are put back first.
        m.action("Leave and Quit Game", "Leaves the server, waits until your own character, cash and settings are back, then "
                 "closes the game. Press twice; once more while it waits keeps the game open.", [] {
            const uint64_t now = GetTickCount64();
            if (g_quitRow.closing()) {
                if (!sixm::menu::askQuit(GetCurrentProcessId(), now, true)) util::notify("That didn't get through: press it again");
                g_nextQuit = 0;
                return ui::refresh();
            }
            if (!g_quitGame.press(now)) {
                util::notify("Press Leave and Quit Game again to close the game");
                return ui::refresh();
            }
            g_leftServer = serverName();
            if (online() && poster().post(larp::MenuAction::leaveServer, nullptr, now) != sixm::menu::RequestPoster::Post::posted)
                return util::notify("The SixM client didn't answer: try again");
            const uint64_t serial = sixm::menu::askQuit(GetCurrentProcessId(), now);
            if (!serial) return util::notify("The game can't be closed from here: use the pause menu");
            g_quitRow.asked(serial, now);
            ui::close();
        }).val([] {
            if (g_quitRow.closing()) return i18n::tr(g_quitRow.value());
            return g_quitGame.armed(GetTickCount64()) ? i18n::tr("press again") : std::string();
        });
    };

    ui::get(g_pagesMenu).rebuild = [](ui::Menu &m) {
        if (!g_pages.count) {
            m.info("Server Pages", "The pages of a server you joined show here.",
                   [] { return i18n::tr(online() ? "None on this server" : "Not connected"); });
            return;
        }
        for (uint32_t i = 0; i < g_pages.count; ++i) {
            const std::string id = fieldText(g_pages.rows[i].id, sizeof(g_pages.rows[i].id));
            const uint32_t key = g_pages.rows[i].key;
            m.action(fieldText(g_pages.rows[i].title, sizeof(g_pages.rows[i].title)), "Opens this page. Escape closes it (pad B).", [id] {
                const auto p = poster().post(larp::MenuAction::openPage, id.c_str(), GetTickCount64());
                if (p != sixm::menu::RequestPoster::Post::posted) return notPosted(p, "Join a SixM server first");
                g_quietAnswer = true;  // the page is the answer
                ui::close();
            }).val([key] { return key ? sixm::keys::name(key) : std::string(); });
        }
    };

    ui::get(g_heroesMenu).rebuild = [](ui::Menu &m) {
        if (!online() || !serverHasHeroes()) {
            m.info("Heroes", "Join a server with superheroes to choose one.",
                   [] { return i18n::tr(online() ? "None on this server" : "Not connected"); });
            return;
        }
        if (!g_haveHeroes || !g_heroes.listedAt) {
            const std::string why = g_haveHeroes ? fieldText(g_heroes.text, sizeof(g_heroes.text)) : std::string();
            m.info(why.empty() ? "Asking the server..." : "No Heroes", why.empty() ? "The list shows in a moment." : why);
            return;
        }
        if (const std::string why = fieldText(g_heroes.unavailable, sizeof(g_heroes.unavailable)); !why.empty())
            m.info("Not Available", why);
        for (uint32_t i = 0; i < g_heroes.count; ++i) {
            const larp::MenuHero &h = g_heroes.rows[i];
            const std::string id = fieldText(h.id, sizeof(h.id)), name = fieldText(h.name, sizeof(h.name));
            m.action(name, fieldText(h.note, sizeof(h.note)), [id, name] { post(larp::MenuAction::heroChoose, id.c_str(), name); })
                .val([mine = h.mine != 0] { return mine ? i18n::tr("You") : std::string(); });
        }
        const bool on = g_heroes.on != 0;
        m.action(on ? "Powers Off" : "Powers On", on ? "Back to an ordinary person. Your hero is kept." : "Your last hero again.",
                 [on] { post(larp::MenuAction::heroChoose, on ? "off" : "on", i18n::tr(on ? "Powers Off" : "Powers On")); });
        m.action("Costume and Trail", "Opens the server's hero page: the costume for men or women, your own clothes, and the trail.", [] {
            const auto p = poster().post(larp::MenuAction::openPage, larp::menuHeroesPage, GetTickCount64());
            if (p != sixm::menu::RequestPoster::Post::posted) return notPosted(p, "Join a SixM server first");
            g_quietAnswer = true;  // the page is the answer
            ui::close();
        });
    };

    ui::get(g_minigolfMenu).rebuild = [](ui::Menu &m) {
        m.action("Play Minigolf", "Minigolf with 2-4 players at the nearest course. Near the "
                 "course you join its lobby; further away the GPS takes you there. Chat: /minigolf join.",
                 [] { post(larp::MenuAction::minigolfJoin, nullptr, i18n::tr("Minigolf")); });
        m.action("Start Minigolf Now", "Starts the minigolf lobby you are in without waiting (2 or more players).",
                 [] { post(larp::MenuAction::minigolfStart, nullptr, i18n::tr("Minigolf")); });
        m.action("Leave Minigolf", "Leaves the minigolf game or lobby you are in. The others play on.",
                 [] { post(larp::MenuAction::minigolfLeave, nullptr, i18n::tr("Minigolf")); });
    };

    ui::get(g_playersMenu).rebuild = [](ui::Menu &m) {
        if (!online()) {
            m.info("Players", "Join a SixM server to see who is on it.", [] { return i18n::tr("Not connected"); });
            return;
        }
        if (!g_haveList || !g_players.listedAt) {
            const std::string why = g_haveList ? fieldText(g_players.text, sizeof(g_players.text)) : std::string();
            m.info(why.empty() ? "Asking the server..." : "No player list", why.empty() ? "The list shows in a moment." : why);
            return;
        }
        if (g_spectate.active)
            m.action("Stop Spectating", "Your camera goes back to you. Backspace does the same with the menu closed.",
                     [] { stopSpectating(); })
                .val([] { return g_spectate.name; });
        m.action("Waypoint to Nearest Player", "Sets your GPS to the nearest other player in your session, however far away. "
                 "The notice says who it is and how far.", [] { waypointNearest(); });
        for (uint32_t i = 0; i < g_players.count; ++i) {
            const larp::MenuPlayer p = g_players.rows[i];
            const std::string name = fieldText(p.name, sizeof(p.name));
            const std::string value = voiceWord(p.voice) + "   " + pingWord(p.pingMs);
            if (p.me) {
                m.info(name + " (you)", "You. Your ping as the server measures it.", [value] { return value; });
                continue;
            }
            const std::string session = fieldText(p.session, sizeof(p.session));
            if (session.empty()) {  // a server older than 0.2.41 names no sessions: no actions
                m.info(name, "This server is older than SixM 0.2.41: it has no player actions.", [value] { return value; });
                continue;
            }
            m.link(name, g_playerMenu, "Set a waypoint to them, teleport to them, spectate them or block their teleports.",
                   [session, name] { g_target = {session, name}; })
                .val([value, blocked = p.blocked != 0] { return blocked ? i18n::tr("Teleports blocked") + "   " + value : value; });
        }
        m.info("Players on the Server", "Everyone in the list, and how many the server takes.", [] {
            return g_players.capacity > 0 ? util::fmt("%u / %d", g_players.count, g_players.capacity)
                                          : util::fmt("%u", g_players.count);
        });
    };

    ui::get(g_playerMenu).rebuild = [](ui::Menu &m) {
        m.title = g_target.name.empty() ? std::string("Player") : g_target.name;
        const larp::MenuPlayer *row = nullptr;
        if (g_haveList)
            for (uint32_t i = 0; i < g_players.count; ++i)
                if (g_target.session == fieldText(g_players.rows[i].session, sizeof(g_players.rows[i].session))) row = &g_players.rows[i];
        if (!online() || !row) {
            m.info(g_target.name.empty() ? "Player" : g_target.name, "Not on the server any more, or you left it.",
                   [] { return i18n::tr("Not on the server"); });
            return;
        }
        // Ping and voice at the top, as on the list; they follow the list while the page is open.
        const std::string session = g_target.session;
        auto find = [session]() -> const larp::MenuPlayer * {
            for (uint32_t i = 0; i < g_players.count; ++i)
                if (session == fieldText(g_players.rows[i].session, sizeof(g_players.rows[i].session))) return &g_players.rows[i];
            return nullptr;
        };
        m.info("Ping", "Their round trip to the server, as their own game measures it.",
               [find] { const auto *p = find(); return p ? pingWord(p->pingMs) : std::string("--"); });
        m.info("Voice", "Their proximity voice chat.", [find] { const auto *p = find(); return p ? i18n::tr(voiceWord(p->voice)) : std::string("--"); });
        m.action("Set Waypoint", "Sets your GPS to where they are, however far away.", [] { waypointTo(g_target); });
        m.action("Teleport to Player", "Takes you (and the car you drive) to them. The server decides: not in a race or "
                 "mission, and not too often.", [] { teleportTo(g_target); });
        const bool watching = g_spectate.active && g_spectate.session == g_target.session;
        if (watching)
            m.action("Stop Spectating", "Your camera goes back to you. Backspace does the same with the menu closed.",
                     [] { stopSpectating(); });
        else
            m.action("Spectate", "Your camera follows them, however far away; you stay safe where you are. Backspace stops.",
                     [] { spectate(g_target); });
        m.action("Block Teleports", "On: they can't teleport to you, spectate you or set a waypoint on you (the server refuses it). "
                 "Kept with your character, also after you or they rejoin.", [find] {
            const auto *p = find();
            if (p) setBlocked(g_target, !p->blocked);
        }).val([find] { const auto *p = find(); return i18n::tr(p && p->blocked ? "On" : "Off"); });
    };

    ui::get(g_homesMenu).rebuild = [](ui::Menu &m) {
        if (!online()) {
            m.info("Apartments", "Join a SixM Online server to choose an apartment.", [] { return i18n::tr("Not connected"); });
            return;
        }
        if (!g_haveOnline || !g_online.homesAt) {
            const std::string why = g_haveOnline ? fieldText(g_online.text, sizeof(g_online.text)) : std::string();
            m.info(why.empty() ? "Asking the server..." : "No Apartments", why.empty() ? "The list shows in a moment." : why);
            return;
        }
        for (uint32_t i = 0; i < g_online.homeCount; ++i) {
            const larp::MenuHome h = g_online.homes[i];
            const std::string id = fieldText(h.id, sizeof(h.id)), name = fieldText(h.name, sizeof(h.name));
            const std::string area = fieldText(h.area, sizeof(h.area)), tier = fieldText(h.tier, sizeof(h.tier));
            const std::string price = fieldText(h.price, sizeof(h.price));
            std::string desc = area;
            if (!tier.empty()) desc += (desc.empty() ? "" : "   ") + tier;
            if (!price.empty()) desc += (desc.empty() ? "" : "   ") + price;
            desc += h.current ? (g_online.spawnAtHome ? ". Your home: you start at its door."
                                                      : ". Your home. You start at the marina. Turn on Start at Home to start here.")
                  : h.available ? ". Select to live here."
                                : ". Not available yet: its street entrance hasn't been measured.";
            m.action(name, desc, [id, name, available = h.available != 0, current = h.current != 0] {
                if (current) return util::notify("%s is already your home", name.c_str());
                if (!available) return util::notify("%s isn't available yet", name.c_str());
                post(larp::MenuAction::moveHome, id.c_str(), name);
            }).val([current = h.current != 0, available = h.available != 0, price] {
                return current ? i18n::tr("Your Home") : available ? price : i18n::tr("Soon");
            });
        }
        m.action("Start at Home", "On: you join SixM Online at your apartment's door. Off: at the marina, where everyone "
                 "meets (the server's spawn).", [] {
            post(g_online.spawnAtHome ? larp::MenuAction::homeSpawnOff : larp::MenuAction::homeSpawnOn, nullptr,
                 i18n::tr("Start at Home"));
        }).val([] { return i18n::tr(g_online.spawnAtHome ? "On" : "Off"); });
        m.action("GPS Route Home", "Sets a GPS route to your apartment's door.", [] {
            post(larp::MenuAction::routeHome, nullptr, i18n::tr("GPS Route Home"));
        });
    };

    ui::get(g_missionsMenu).rebuild = [](ui::Menu &m) {
        if (!online()) {
            m.info("Missions", "Join a SixM Online server to play missions.", [] { return i18n::tr("Not connected"); });
            return;
        }
        if (!g_haveMissions || !g_missions.listedAt) {
            const std::string why = g_haveMissions ? fieldText(g_missions.text, sizeof(g_missions.text)) : std::string();
            m.info(why.empty() ? "Asking the server..." : "No Missions", why.empty() ? "The list shows in a moment." : why);
            return;
        }
        using State = larp::MenuMission::State;
        if (g_missions.inMission) {
            const bool lobby = g_missions.currentState == State::lobby || g_missions.currentState == State::full;
            m.info(fieldText(g_missions.currentName, sizeof(g_missions.currentName)),
                   lobby ? "Your mission's lobby. It starts when everyone in it is ready (or when its timer runs out, without "
                           "the players who weren't ready)." : "The mission you are on.", [] {
                return util::fmt("%u/%u players   %u ready", unsigned(g_missions.currentPlayers), unsigned(g_missions.currentMax),
                                 unsigned(g_missions.currentReady));
            });
            if (lobby)
                m.action("Ready", "Tell your team you're ready; press again if you're not. The mission starts when everyone in "
                         "the lobby is ready.", [] { post(larp::MenuAction::missionReady, nullptr, i18n::tr("Ready")); })
                    .val([] { return i18n::tr(g_missions.youReady ? "Ready" : "Not Ready"); });
            m.action("Leave Mission", "Leaves the mission or its lobby. Leaving pays nothing for this run. Press twice.", [] {
                if (!g_leaveMission.press(GetTickCount64())) {
                    util::notify("Press Leave Mission again to leave the mission");
                    return ui::refresh();
                }
                post(larp::MenuAction::leaveActivity, nullptr, i18n::tr("Leave Mission"));
                ui::refresh();
            }).val([] { return g_leaveMission.armed(GetTickCount64()) ? i18n::tr("press again") : std::string(); });
        }
        for (uint32_t i = 0; i < g_missions.count; ++i) {
            const larp::MenuMission r = g_missions.rows[i];
            const std::string id = fieldText(r.id, sizeof(r.id)), name = fieldText(r.name, sizeof(r.name));
            const std::string note = fieldText(r.note, sizeof(r.note)), reward = fieldText(r.reward, sizeof(r.reward));
            std::string desc = fieldText(r.description, sizeof(r.description));
            desc += util::fmt("  %u-%u players.", unsigned(r.minPlayers), unsigned(r.maxPlayers));
            if (!reward.empty()) desc += "  Reward: " + reward + " each for a full team.";
            if (!note.empty()) desc += "  You: no reward now (" + note + ").";
            m.action(name, desc, [id, name, joined = r.joined != 0] {
                if (joined) return util::notify("You're in %s already", name.c_str());
                if (g_missions.inMission) return util::notify("Leave your mission first");
                post(larp::MenuAction::missionStart, id.c_str(), name);
            }).val([state = r.state, joined = r.joined != 0, players = r.players, max = r.maxPlayers] {
                if (joined) return i18n::tr("Joined");
                if (state == State::lobby) return util::fmt("Join %u/%u", unsigned(players), unsigned(max));
                if (state == State::full || state == State::starting || state == State::running) return i18n::tr("Start New");
                return i18n::tr("Start");
            });
        }
    };

    ui::get(g_racesMenu).rebuild = [](ui::Menu &m) {
        if (!online()) {
            m.info("Races", "Join a SixM Online server to race.", [] { return i18n::tr("Not connected"); });
            return;
        }
        if (!g_haveRaces || !g_races.listedAt) {
            const std::string why = g_haveRaces ? fieldText(g_races.text, sizeof(g_races.text)) : std::string();
            m.info(why.empty() ? "Asking the server..." : "No Races", why.empty() ? "The list shows in a moment." : why);
            return;
        }
        if (g_races.current != larp::MenuRaces::notInRace) {
            const std::string name = fieldText(g_races.currentName, sizeof(g_races.currentName));
            m.info(name, "The race you are in. In the lobby: it starts once 2 or more racers in their own cars are in, and "
                   "everyone is put on the start grid for the countdown.", [] {
                switch (g_races.current) {
                case larp::MenuRaces::starting: return i18n::tr("Starting");
                case larp::MenuRaces::racing: return i18n::tr("Racing");
                case larp::MenuRaces::finished: return i18n::tr("Finished");
                default: return i18n::tr("In the lobby");
                }
            });
            m.action("Leave Race", "Leaves the race you are in, at any point (it counts as not finished). Press twice.", [] {
                if (!g_leaveRacePage.press(GetTickCount64())) {
                    util::notify("Press Leave Race again to leave the race");
                    return ui::refresh();
                }
                post(larp::MenuAction::raceLeave, nullptr, i18n::tr("Leave Race"));
                ui::refresh();
            }).val([] { return g_leaveRacePage.armed(GetTickCount64()) ? i18n::tr("press again") : std::string(); });
        }
        if (!g_races.count) m.info("No Races", "This server offers no races right now.");
        for (uint32_t i = 0; i < g_races.count && i < g_races.rows.size(); ++i) {
            const larp::MenuRace r = g_races.rows[i];
            const std::string id = fieldText(r.id, sizeof(r.id)), name = fieldText(r.name, sizeof(r.name));
            std::string desc = r.foot ? "On foot." : "In your own car.";
            if (r.lengthM > 0) desc += util::fmt(" %.1f km.", r.lengthM / 1000.0);
            desc += util::fmt(" Starts with %u or more racers. Select it to join, leave or set a waypoint to its start.",
                              unsigned(r.minPlayers));
            m.link(name, g_raceMenu, desc, [id, name] { g_racePick = {id, name}; }).val([id] {
                const larp::MenuRace *row = raceRow(id);
                if (!row) return std::string();
                char line[64];
                larp::menuRaceSummary(*row, line, sizeof line);
                return std::string(line);
            });
        }
    };

    ui::get(g_raceMenu).rebuild = [](ui::Menu &m) {
        m.title = g_racePick.name.empty() ? std::string("Race") : g_racePick.name;
        const larp::MenuRace *row = raceRow(g_racePick.id);
        if (!online() || !row) {
            m.info(m.title, "This race is not offered any more, or you left the server.", [] { return i18n::tr("Not available"); });
            return;
        }
        const std::string id = g_racePick.id, name = g_racePick.name;
        m.info("Racers", "Racers in its lobby, and how many it needs to start (each in their own car).", [id] {
            const larp::MenuRace *r = raceRow(id);
            return r ? util::fmt("%u joined / %u needed", unsigned(r->players), unsigned(r->minPlayers)) : std::string("--");
        });
        m.info("Distance to Start", "How far you are from its start line.", [id] {
            const larp::MenuRace *r = raceRow(id);
            if (!r || r->distanceM < 0) return std::string("--");
            return r->distanceM >= 1000 ? util::fmt("%.1f km", r->distanceM / 1000.0) : util::fmt("%d m", int(r->distanceM));
        });
        m.info("Status", "Open: nobody waiting yet. Waiting: racers in its lobby. Racing: one is under way; you can join the next.",
               [id] {
            const larp::MenuRace *r = raceRow(id);
            if (!r) return std::string("--");
            if (r->joined) return i18n::tr("Joined");
            return i18n::tr(r->state == larp::MenuRace::waiting ? "Waiting" : r->state == larp::MenuRace::racing ? "Racing"
                            : r->state == larp::MenuRace::closed ? "Closed" : "Open");
        });
        if (row->joined) {
            m.action("Leave Race", "Leaves this race (it counts as not finished). Press twice.", [] {
                if (!g_leaveRacePage.press(GetTickCount64())) {
                    util::notify("Press Leave Race again to leave the race");
                    return ui::refresh();
                }
                post(larp::MenuAction::raceLeave, nullptr, i18n::tr("Leave Race"));
                ui::refresh();
            }).val([] { return g_leaveRacePage.armed(GetTickCount64()) ? i18n::tr("press again") : std::string(); });
        } else {
            m.action("Join Race", row->foot ? "Joins its lobby. It starts with 2 or more racers; everyone is put on the start "
                                              "grid for the countdown."
                                            : "Joins its lobby. Drive your own car: it starts with 2 or more racers in separate "
                                              "cars, and everyone is put on the start grid with their car for the countdown.",
                     [id, name] {
                if (g_races.current != larp::MenuRaces::notInRace) return util::notify("Leave your race first");
                if (g_race.inRace) return util::notify("You're in a race: leave it first (Online > Leave Race)");
                post(larp::MenuAction::raceJoin, id.c_str(), name);
            });
        }
        m.action("Set Waypoint to Start", "Sets your GPS to its start line, however far away.", [id, name] {
            post(larp::MenuAction::raceRoute, id.c_str(), name);
        });
    };

    ui::get(g_characterMenu).rebuild = [](ui::Menu &m) {
        if (!online()) {
            m.info("Character", "Join a SixM Online server to create your look.", [] { return i18n::tr("Not connected"); });
            return;
        }
        if (g_haveLook && !g_look.lookAt && g_look.text[0]) {
            m.info("No Character Creator", fieldText(g_look.text, sizeof(g_look.text)));
            return;
        }
        m.info("Your Look", "Who you are in SixM Online. The server keeps it with your character and everyone sees you as "
               "this person.", [] { return lookText(); });
        m.link("Edit Appearance", g_creatorMenu, "Choose your body and face from the game's own people, with the camera on you. "
               "Every change saves by itself; Discard Changes puts back the look you had.");
        m.action("Story Character", "Go back to the game's own story character as your look. Press twice.", [] {
            const uint64_t now = GetTickCount64();
            if (!g_storyArmedAt || now - g_storyArmedAt > 4000) {
                g_storyArmedAt = now;
                util::notify("Press Story Character again to use the story character as your look");
                return ui::refresh();
            }
            g_storyArmedAt = 0;
            post(larp::MenuAction::creatorReset, nullptr, i18n::tr("Story Character"));
        }).val([] {
            return g_storyArmedAt && GetTickCount64() - g_storyArmedAt <= 4000 ? i18n::tr("press again") : std::string();
        });
        m.info("Outfit", "Your outfit: one of your person's own looks. Everyone sees it. Change it in Edit Appearance.", [] {
            if (!g_haveLook || !g_look.saved || !g_look.model[0]) return std::string("--");
            return outfitText(g_look.modelKey, g_look.outfit);
        });
        m.info("Body", "Your body type, fat and muscle, on top of the person's own body. Change them in Edit Appearance.", [] {
            const bool parts = g_haveLook && g_look.saved && g_look.detail.anyParts();
            if (!g_haveLook || !g_look.saved || (!g_look.fat && !g_look.muscle && !parts)) return i18n::tr("Own body");
            std::string text = parts ? i18n::tr(sixm::look::typeLabel(g_look.detail.type)) + "   " : std::string();
            return text + i18n::tr("Fat") + " " + shapeText(g_look.fat) + "   " + i18n::tr("Muscle") + " " + shapeText(g_look.muscle);
        });
        m.info("Face Shape", "Jaw, chin, cheekbones, head, eyes and ears, on top of the person's own face. It shows up close. "
               "Change it in Edit Appearance > Face Shape.", [] {
            return g_haveLook && g_look.saved && g_look.detail.anyFace() ? i18n::tr("Shaped") : i18n::tr("Own face");
        });
        m.info("People", "How many of the game's people you can choose from on this server.", [] {
            return g_haveLook && g_look.people ? util::fmt("%u", g_look.people) : std::string("--");
        });
    };

    // Edit Appearance > You (0.2.42, the reference creator's first tab): who you are (the person: any of the game's own
    // people, by body and Show), their outfit, then hair, colour, nails and piercings over them, then the body shape.
    ui::get(g_creatorMenu).rebuild = [](ui::Menu &m) {
        if (!online()) {
            m.info("Edit Appearance", "Join a SixM Online server to create your look.", [] { return i18n::tr("Not connected"); });
            return;
        }
        creatorStepTop(m, 0);
        m.list("Body", &g_body, {"Man", "Woman"}, "Man or woman: the people you can choose from.", [] {
            g_face = 0;
            previewChoice();
            ui::refresh();  // the Person list is the new body's
        });
        m.list("Show", &g_group, kGroups, "Which of the game's people Person shows: everyone, the online player models, locals "
               "by age, gangs, police and security, workers, beach and sport, or nightlife.", [] {
            g_face = 0;
            previewChoice();
            ui::refresh();
        }).noSave();
        std::vector<std::string> faces;
        const size_t count = larp::creatorBodyCount(bodyChar(), groupChar());
        faces.reserve(count);
        for (size_t i = 0; i < count; ++i)
            if (const larp::CreatorFace *f = larp::creatorFaceOf(bodyChar(), i, groupChar()))
                faces.push_back(util::fmt("%s  %zu of %zu", f->label, i + 1, count));
        if (g_face >= int(faces.size())) g_face = 0;
        m.list("Person", &g_face, faces, "Left and right: who you are. Every person is one of the game's own people, with "
               "their own face, hair, skin and body. R: anybody at all.", [] { previewChoice(); ui::refresh(); });
        // Their outfit: the person's own looks (the game's clothes, hair and accessories for them; some change the face).
        std::vector<std::string> outfits;
        const larp::CreatorFace *shown = chosenFace();
        const size_t outfitCount = shown ? larp::creatorOutfits(shown->key) : 0;
        for (size_t i = 0; i < outfitCount; ++i) outfits.push_back(util::fmt("%zu of %zu", i + 1, outfitCount));
        if (outfits.empty()) {
            m.info("Their Outfit", "This person has no outfits of their own: the game dresses them.", [] { return std::string("N/A"); }).na();
        } else {
            if (g_outfit >= int(outfits.size())) g_outfit = 0;
            m.list("Their Outfit", &g_outfit, outfits, "Left and right: another outfit of theirs from the game (clothes, hair, "
                   "sometimes the face). Everyone sees the one you save. R: one at random.", [] { previewOutfit(); }).noSave();
        }
        m.action("Their Own Clothes", "Takes every piece you chose off this person: they wear their own outfit again (tattoos "
                 "stay).", [] {
            g_pieces.count = 0;
            for (auto &p : g_pieces.pieces) p = {};
            previewPieces();
            ui::refresh();
        });
        slotRows(m, "you");
        // Body Fat and Muscle: on top of the chosen person's own body (0 is the person as the game draws them).
        if (const char *why = bodyBlocked()) {
            const std::string text = std::string("N/A: ") + why;
            m.info("Body Fat", text, [] { return std::string("N/A"); }).na();
            m.info("Muscle", text, [] { return std::string("N/A"); }).na();
        } else {
            m.integer("Body Fat", &g_fat, larp::body_shape::fatMin, larp::body_shape::fatMax, 5, "%+d%%",
                      "Lean (left) to heavy (right), on top of this person's own body: 0 is them as they are. Delete "
                      "resets it.", [] { previewShape(); }).noSave();
            m.integer("Muscle", &g_muscle, larp::body_shape::muscleMin, larp::body_shape::muscleMax, 5, "%+d%%",
                      "Softer (left) to more muscular (right), on top of this person's own body. Delete resets it.",
                      [] { previewShape(); }).noSave();
            std::vector<std::string> types;
            for (int t = 0; t < sixm::look::typeCount; ++t) types.push_back(sixm::look::types[t].label);
            m.list("Body Type", &g_type, types, "A build to start from: Slim, Athletic, Muscular, Heavy, Curvy or Stocky, on top "
                   "of this person's own body. Body Fat and Muscle still add to it; Body Parts fine-tunes each part (Custom).", [] {
                if (g_type != sixm::look::custom) {
                    sixm::look::ShapeDetail d = shapeDetail();
                    sixm::look::applyType(d, g_type);
                    for (int i = 0; i < sixm::look::partCount; ++i) g_parts[i] = d.parts[i];
                }
                previewShape();
            }).noWrap().noSave();
            m.link("Body Parts", g_bodyPartsMenu, "Chest, belly and waist, hips and butt, legs, arms and shoulders, back and neck: "
                   "fat and muscle of each, and hip width, butt, belly and breast shape.");
        }
        creatorStepNext(m, 0);
    };
    // Tops, Legs, Shoes and Extras: a row per slot of the game's clothing catalogue (creator_pieces.hpp).
    struct PieceTab { int index; const char *tab, *empty; };
    for (const PieceTab t : {PieceTab{2, "tops", "Tops"}, PieceTab{3, "legs", "Legs"}, PieceTab{4, "shoes", "Shoes"},
                             PieceTab{5, "extras", "Extras"}}) {
        const char *tabId = t.tab;
        const int index = t.index;
        ui::get(g_tabPages[t.index]).rebuild = [tabId, index](ui::Menu &m) {
            if (!online() || !creatorLink().active()) {
                m.info("Edit Appearance", "Open Online > Character > Edit Appearance first.", [] { return i18n::tr("Not open"); });
                return;
            }
            creatorStepTop(m, index);
            const size_t before = m.items.size();
            slotRows(m, tabId);
            if (m.items.size() == before)
                m.info("Nothing Here", "The game has nothing of this kind for this body.", [] { return std::string("--"); });
            creatorStepNext(m, index);
        };
    }
    ui::get(g_tabPages[6]).rebuild = [](ui::Menu &m) {
        if (!online() || !creatorLink().active()) {
            m.info("Edit Appearance", "Open Online > Character > Edit Appearance first.", [] { return i18n::tr("Not open"); });
            return;
        }
        creatorStepTop(m, 6);
        inkRows(m);
        creatorStepNext(m, 6);
    };
    // Finish: save, look again from every side, or put everything back.
    ui::get(g_tabPages[7]).rebuild = [](ui::Menu &m) {
        if (!online() || !creatorLink().active()) {
            m.info("Edit Appearance", "Open Online > Character > Edit Appearance first.", [] { return i18n::tr("Not open"); });
            return;
        }
        // Save first, so it is the row highlighted on arriving here (0.2.42 test: the way out was not obvious).
        m.action(">> SAVE CHARACTER <<", "Saves your character and puts you in the world as this person. The server keeps the "
                 "look with your character: everyone sees you as this person, and you come back as them every time you join "
                 "or respawn. Change it later in F8 > Online > Character. Every change also saves by itself.",
                 [] { saveCreator(); })
            .val([] { return std::string("Enter"); });
        creatorStepTop(m, 7);
        m.info("Person", "Who you are: one of the game's own people.", [] {
            const larp::CreatorFace *f = chosenFace();
            return f ? std::string(f->label) : std::string("--");
        });
        m.info("Pieces", "Clothes and accessories you chose over their outfit.", [] { return util::fmt("%u", unsigned(g_pieces.count)); });
        m.info("Tattoos", "Tattoos you chose.", [] { return util::fmt("%u", unsigned(g_pieces.inkCount)); });
        m.list("Camera", &g_view, {"Auto", "Face", "Waist Up", "Full", "Chest", "Legs", "Feet", "Back"},
               "Auto frames what you're changing. Or hold one view. A / D and W / S (right stick): look around.",
               [] { g_framed = ~0u; }).noSave();
        m.integer("Rotate", &g_turn, -180, 180, 15, "%d deg", "Turn around to see yourself from every side.",
                  [] { creatorLink().turn(g_turn); });
        m.action("Discard Changes", "Puts back the look you had when you opened the creator, and saves it again (every "
                 "change saves by itself).", [] {
            const bool changed = sixm::menu::creatorLookChanged(g_openedLook, pageLook());
            restoreRows(g_openedRows);
            if (const larp::CreatorFace *f = chosenFace()) creatorLink().show(f->key);
            previewShape();
            previewOutfit();
            previewPieces();
            ui::refresh();
            util::notify(changed ? "Changes discarded: back to the look you had" : "No changes to discard");
        });
        std::string statusDesc = "What the creator is doing: loading a person, ready, or why it can't show one.";
        if (g_haveCreatorStatus && g_creatorStatus.visit == creatorLink().visit() && g_creatorStatus.state == larp::CreatorStatus::failed &&
            g_creatorStatus.text[0])
            statusDesc += "  " + fieldText(g_creatorStatus.text, sizeof(g_creatorStatus.text));
        m.info("Status", statusDesc, [] { return creatorStateText(); });
    };

    // Edit Appearance > Body Parts (0.2.40): each part on top of Body Fat and Muscle; the creator stays open here.
    ui::get(g_bodyPartsMenu).rebuild = [](ui::Menu &m) {
        if (!online() || !creatorLink().active()) {
            m.info("Body Parts", "Open Online > Character > Edit Appearance first.", [] { return i18n::tr("Not open"); });
            return;
        }
        if (const char *why = bodyBlocked()) {
            m.info("Not Available", std::string("N/A: ") + why, [] { return std::string("N/A"); }).na();
            return;
        }
        m.info("Body Type", "Changing a part makes the body type Custom. Body Type on Edit Appearance starts again from a "
               "preset.", [] { return i18n::tr(sixm::look::typeLabel(g_type)); });
        for (int i = 0; i < sixm::look::partCount; ++i) {
            if (i == sixm::look::breasts && g_body == 0) continue;  // a man's body has no such control
            const bool fat = std::strstr(sixm::look::parts[i].key, "_fat") != nullptr;
            const bool muscle = std::strstr(sixm::look::parts[i].key, "_muscle") != nullptr;
            const char *desc = fat ? "Less (left) or more (right) fat here, added to Body Fat. Delete resets it."
                             : muscle ? "Softer (left) or more muscle (right) here, added to Muscle. Delete resets it."
                                      : "Smaller (left) or bigger (right) than this person's own. Delete resets it.";
            m.integer(sixm::look::parts[i].label, &g_parts[i], sixm::look::valueMin, sixm::look::valueMax, 5, "%+d%%", desc, [] {
                g_type = sixm::look::typeOfParts(shapeDetail());
                previewShape();
            }).noSave();
        }
        m.action("Reset Body Parts", "Every part back to this person's own (Body Fat and Muscle stay).", [] {
            for (int &v : g_parts) v = 0;
            g_type = sixm::look::own;
            previewShape();
            ui::refresh();
        });
    };

    // Edit Appearance > Face Shape (0.2.40): the head's bones (face_shape.hpp), close up; the creator stays open here.
    ui::get(g_faceShapeMenu).rebuild = [](ui::Menu &m) {
        if (!online() || !creatorLink().active()) {
            m.info("Face Shape", "Open Online > Character > Edit Appearance first.", [] { return i18n::tr("Not open"); });
            return;
        }
        creatorStepTop(m, 1);
        m.info("Close Up", "GTA VI has no face sliders: these move the bones of the head. Everyone sees them up close; from "
               "further away the game draws a simpler head, with this person's own face. Nose, lips and brows follow the "
               "face's expressions and can't be changed.", [] { return i18n::tr("shows up close"); });
        if (const char *why = faceBlocked()) {
            m.info("Not Available", std::string("N/A: ") + why, [] { return std::string("N/A"); }).na();
            creatorStepNext(m, 1);
            return;
        }
        for (int i = 0; i < sixm::look::faceCount; ++i)
            m.integer(sixm::look::faces[i].label, &g_faceVals[i], sixm::look::valueMin, sixm::look::valueMax, 5, "%+d%%",
                      "Less (left) or more (right) than this person's own face. Delete resets it.", [] { previewShape(); }).noSave();
        m.action("Random Face", "A random face shape on this person (again for another one).", [] {
            for (int &v : g_faceVals) v = (rand() % 25 - 12) * 5;  // -60..60 in steps of 5
            previewShape();
            ui::refresh();
        });
        m.action("Reset Face Shape", "Every face row back to this person's own face.", [] {
            for (int &v : g_faceVals) v = 0;
            previewShape();
            ui::refresh();
        });
        creatorStepNext(m, 1);
    };

    ui::get(g_vehicleMenu).rebuild = [](ui::Menu &m) {
        if (!online()) {
            m.info("Personal Vehicle", "Join a SixM Online server to use your personal vehicle.", [] { return i18n::tr("Not connected"); });
            return;
        }
        m.info("Your Vehicle", "The server keeps it with your character. It's delivered near you when you join, with its own "
               "blip on the map.", [] { return vehicleStateText(); });
        m.action("Register This Vehicle", "The vehicle you drive becomes your personal vehicle: its model and, where the game "
                 "lets SixM read them, its paint and parts. It replaces the one you had.", [] { registerThisVehicle(); });
        m.action("Request Personal Vehicle", "Delivers it beside you; the copy left on the street goes away. If it was "
                 "destroyed, insurance replaces it for free.", [] {
            post(larp::MenuAction::requestVehicle, nullptr, i18n::tr("Request Personal Vehicle"));
        });
        m.action("Release Vehicle", "It stops being your personal vehicle and leaves the street. Press twice.", [] {
            const uint64_t now = GetTickCount64();
            if (!g_releaseArmedAt || now - g_releaseArmedAt > 4000) {
                g_releaseArmedAt = now;
                util::notify("Press Release Vehicle again to give it up");
                return ui::refresh();
            }
            g_releaseArmedAt = 0;
            post(larp::MenuAction::releaseVehicle, nullptr, i18n::tr("Release Vehicle"));
        }).val([] {
            return g_releaseArmedAt && GetTickCount64() - g_releaseArmedAt <= 4000 ? i18n::tr("press again") : std::string();
        });
    };

    ui::get(g_infoMenu).rebuild = [](ui::Menu &m) {
        if (!online()) {
            m.info("Server", "Join a SixM server to see its details.", [] { return i18n::tr("Not connected"); });
            return;
        }
        m.info("Server", "The server's name.", [] {
            const std::string s = g_haveList ? fieldText(g_players.server, sizeof(g_players.server)) : std::string();
            return s.empty() ? i18n::tr("SixM server") : s;
        });
        m.info("Players", "How many play on it now, and how many it takes.", [] {
            if (!g_haveList || g_players.players < 0) return std::string("--");
            return g_players.capacity > 0 ? util::fmt("%d / %d", g_players.players, g_players.capacity) : util::fmt("%d", g_players.players);
        });
        m.info("Your Ping", "The round trip between your game and the server.", [] {
            return g_haveList ? pingWord(g_players.myPingMs) : std::string("--");
        });
        m.info("Mode", "What the server runs.", [] {
            const std::string p = g_haveList ? fieldText(g_players.profile, sizeof(g_players.profile)) : std::string();
            return p == "online" ? std::string("SixM Online") : p == "freeroam" ? std::string("Freeroam") : p.empty() ? std::string("--") : p;
        });
        m.info("Version", "This SixM release.", [] {
            const std::string v = g_haveList ? fieldText(g_players.release, sizeof(g_players.release)) : std::string();
            return v.empty() ? i18n::tr("development build") : "v" + v;
        });
    };

    ui::get(g_controlsMenu).rebuild = [](ui::Menu &m) {
        namespace keys = sixm::keys;
        const keys::Bindings now = g_haveKeys ? g_keyStatus.keys : keys::Bindings{};
        m.info("SixM Menu", "Opens and closes this menu.", [] { return keys::name(keys::menuKey); });
        m.info("Controller", "Open or close with the displayed combo. D-pad to move or adjust. Cross / A selects. Circle / B goes back.",
               [] { return ui::padComboName(ui::padCombo(ui::Hotkey::Menu)); });
        m.info("Character Controls", "Use the shoulder buttons for tabs. Square / X randomises. Triangle / Y toggles a clothing slot.",
               [] { return util::padFamily() == 1 ? std::string("L1 / R1") : std::string("LB / RB"); });
        // Chat and the player list are pages of the in-game UI: the game passes only a few keys to them (no typing).
        static int chatIdx = 0, playersIdx = 1;
        std::vector<std::string> names;
        for (size_t i = 0; i < std::size(keys::pageKeys); ++i) {
            names.push_back(keys::name(keys::pageKeys[i]));
            if (keys::pageKeys[i] == now.chat) chatIdx = int(i);
            if (keys::pageKeys[i] == now.players) playersIdx = int(i);
        }
        // A choice is used at once (before 0.2.41 it needed Enter and was lost on Back); the other row takes the other key.
        static const auto pick = [](bool chatRow) {
            const int idx = chatRow ? chatIdx : playersIdx;
            const keys::Bindings b = sixm::menu::pagePair(g_keyStatus.keys, chatRow, keys::pageKeys[size_t(idx)]);
            if (!proposeKeys(b)) return ui::refresh();  // back to the keys in effect
            for (size_t i = 0; i < std::size(keys::pageKeys); ++i) {
                if (keys::pageKeys[i] == b.chat) chatIdx = int(i);
                if (keys::pageKeys[i] == b.players) playersIdx = int(i);
            }
            util::notify("Chat: %s   Player list: %s", keys::name(b.chat).c_str(), keys::name(b.players).c_str());
        };
        m.list("Chat", &chatIdx, names, "Opens the chat. Left and right choose its key; the player list takes the other "
               "one. The game passes only Y and PgUp to SixM's pages (never what you type), so the two share them.",
               [] { pick(true); });
        m.list("Player List", &playersIdx, names, "Shows everyone on the server for a few seconds. Left and right choose its "
               "key; chat takes the other one.", [] { pick(false); });
        m.action("Push to Talk", "Hold it while you talk (with Voice set to Push to Talk). Select, then press the new key.", [] {
            if (!g_have) return util::notify("Join a SixM server with voice to change push to talk");
            captureFor("ptt", [](uint32_t vk) {
                if (vk == g_keyStatus.keys.chat || vk == g_keyStatus.keys.players || vk == g_edit.radioKey)
                    return util::notify("%s is already a SixM key: pick another", keys::name(vk).c_str());
                g_edit.pttKey = vk;
                propose();
            });
        }).val([] { return g_have ? bindingText("ptt", g_edit.pttKey) : i18n::tr("not on this server"); });
        radioKeyRow(m);
        // Only the pages this server enables (the client's KeyStatus, 0.2.41.5). SixM Online enables none of F2, F3, F4
        // and F6: listed anyway, the players pressed F6 for an Online menu that never opened, and on VODKA that F6
        // unlocked VODKA's cursor, so the mouse no longer turned the camera or aimed (live 2026-12-16).
        const std::uint32_t pages = g_haveKeys ? g_keyStatus.pageKeys : 0;
        if (pages & keys::pageKeyBit(VK_F2)) m.info("Character", "Your character page.", [] { return std::string("F2"); });
        if (pages & keys::pageKeyBit(VK_F3)) m.info("Inventory", "What you carry.", [] { return std::string("F3"); });
        if (pages & keys::pageKeyBit(VK_F4)) m.info("Bank", "Your bank account.", [] { return std::string("F4"); });
        if (pages & keys::pageKeyBit(VK_F5)) m.info("Show or Hide the HUD", "SixM's on-screen panels.", [] { return std::string("F5"); });
        if (pages & keys::pageKeyBit(VK_F6)) m.info("Online Menu", "Sessions, activities and your home.", [] { return std::string("F6"); });
        m.info("Compact Keyboard", "Hold Ctrl + Shift. Press 8 for the default menu, 1 for Page Up or 2 to 6 for F2 to F6.", [] { return std::string("Ctrl + Shift"); });
        m.action("Reset to Defaults", "Chat on Y, the player list on PgUp and push to talk on N.", [] {
            const bool keysOk = proposeKeys(keys::Bindings{});
            if (g_have && (g_edit.pttKey != voice::defaultPttKey || g_edit.radioKey != voice::defaultRadioKey)) {
                g_edit.pttKey = voice::defaultPttKey;
                g_edit.radioKey = voice::defaultRadioKey;
                propose();
            }
            if (keysOk) util::notify(g_have ? "Keys reset: chat Y, player list PgUp, push to talk N" : "Keys reset: chat Y, player list PgUp");
            ui::refresh();
        });
        if (g_haveKeys && g_keyStatus.refused[0])
            m.info("Last Change", g_keyStatus.refused, [] { return i18n::tr("not taken"); });
        if (!g_haveKeys)
            m.info("Not Connected", "The SixM client keeps these keys: join a server to change them.");
    };
    return id;
}
}  // namespace sixm_menu

/// For the leave routine (adapters/larp/leave_plan.hpp): 1 when no story character holds a starter weapon SixM gave.
extern "C" __declspec(dllexport) int SixMMenuStarterWeapons() {
    return sixm_menu::starter::g_state == 1 && !sixm_menu::scriptarms::g_plan.settled() ? 2 : int(sixm_menu::starter::g_state);
}
