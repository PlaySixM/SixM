#pragma once
// SixM Menu (SixMMenu.asi, F8): what the Kerosene-based menu asks of SixM. The Kerosene fork's files include this
// header where SixM changes their behaviour (third_party/kerosene/README.md lists every such place).
//
// The rule: anything every player must see goes through the SixM server (vehicles); what the server owns stays off
// in the menu (time, weather, the population, the character's look); everything else stays on this game only.
#include <cstdint>
#include <string>
#include <vector>

namespace ui {
struct Menu;
struct Item;
}  // namespace ui

namespace sixm_menu {
constexpr bool kActive = true;  // this build is SixM's menu: the patched Kerosene code reads it

// Rows that are N/A in SixM Online, and why.
enum class Gate {
    serverTime,        ///< the clock and the game speed
    serverWeather,     ///< the weather
    serverPopulation,  ///< traffic, pedestrians, police dispatch, clearing or freezing them
    appearance,        ///< model, clothes, body: the character creator's (Online > Character), stored by the server
    sharedPeople,      ///< acting on the peds around you, other players among them
    story,             ///< story missions
    localVehicle,      ///< a vehicle only this game would see
    cash,              ///< the game's own wallet and BuckMe: the server credits looted cash from it (0.2.42)
};
const char *gateText(Gate g);
/// The last row of m: N/A, with gateText(g) as its description and its message.
void gate(ui::Menu &m, Gate g);
/// The message for an N/A row that gate() marked, or nullptr for any other.
const char *gateMessage(const ui::Item &it);
/// SixM's own keys (its overlay pages): who uses vk, or nullptr.
const char *reservedKey(int vk);

// The server's menu policy (gameplay.toml [menu], server/menu_policy.hpp; 0.2.43): where it blocks a feature, its rows
// are LOCKED with "Disabled on this server", its hotkeys do nothing and the server refuses its actions anyway; where it
// turns the menu off, F8 opens nothing. Without a SixM server (single player) or a policy, nothing changes.
/// After a dynamic page's rebuild(): locks the rows the policy blocks (Kerosene's ui.cpp runRebuild).
void pageBuilt(int id);
/// A hotkey (ui::Hotkey) went down: true when the policy blocks its feature (it then does nothing).
bool hotkeyBlocked(int hotkey);
/// F8 was pressed with the menu closed: false where the server turned the menu off (a toast says so, once).
bool mayOpen();
/// The badge of an N/A row: "LOCKED" for one the policy blocks, else "N/A".
const char *naBadge(const ui::Item &it);

// Vehicles: the SixM server spawns them (online.freeroam.*), so every player sees them, one per player.
enum VehicleAction { kDeleteVehicle = 2, kRepairVehicle = 3, kLockVehicle = 4, kUnlockVehicle = 5, kHeal = 6 };
void spawnFlight();
void spawnVehicle(uint64_t key, const std::string &label);  // a model of the list (Spawner, Spawn by Hash, Saved Vehicles)
void spawnModel(const std::string &typed);                  // Spawn by Model Name (the server checks it)
void vehicleAction(VehicleAction action);
bool online();               ///< a SixM client relays requests for a live admission
std::string onlineText();    ///< "Connected" / "Not connected", for a row's value
std::string lastAnswer();    ///< the server's latest answer, for a row's value
/// game::createVehicle asks before every local vehicle: true means refused (SixM vehicles come from the server).
bool refuseLocalVehicle(uint64_t key);
/// The Vehicle Spawner's list: the server's catalogue, as models::addLine lines ("Category|model|||title=Name").
std::vector<std::string> vehicleLines();

// Settings > Voice, on the voice chat's records (shared/voice_settings.hpp, kept by the SixM client). Built once: the
// Online page and Settings link the same page.
int buildVoiceMenu();
// Online (the first page of the main menu): Players (everyone on the server, ping, voice, a waypoint to them), Open
// Chat, Character (SixM Online's character creator: body, face, camera views and rotation, Save or Cancel), Emotes & Name
// Tags (emotes everyone near you sees, through the server; the name tag toggle), Apartments (SixM Online: choose your home, start there, a route home), Personal Vehicle (register the car you
// drive, request it, release it), Races (0.2.43: every race, players joined / needed, distance, Join / Leave, a waypoint
// to its start), Voice, Controls (the chat, player list and push-to-talk keys), Server Info and Leave
// Server.
int buildOnlineMenu();
/// PvP Protection (0.2.43): the row (On / Off, the server decides), for Online and Kerosene's Player page.
void pvpRow(ui::Menu &m);
void load();
void tick(double now);
}  // namespace sixm_menu
