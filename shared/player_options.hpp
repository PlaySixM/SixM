#pragma once
// SixM Online personal options (F8 menu > Player): set by the overlay's local methods, published to the game-side
// presenter with the presentation record. They act on the local player only; the server never trusts them.
#include <atomic>
#include <cstdint>

namespace sixm::player_options {
enum Toggle : std::uint32_t { god = 1, neverWanted = 2, infiniteAmmo = 4, stamina = 8 };
enum Action : std::uint32_t { weaponsBasic = 1, weaponsGunslinger = 2, weaponsHeavy = 3, weaponsStealth = 4, clearWanted = 10, clearHeat = 11, clearIdentification = 12 };
inline std::atomic<std::uint32_t> toggles{0}, actionSerial{0}, action{0};
// The other direction: the local character's cash as the game counts it (-1 unknown), for the HUD. Where the loot float
// is on (adapters/larp/wallet_float.hpp) that is SixM's count of it, not the player's money.
inline std::atomic<std::int64_t> nativeCash{-1};
// The character's cash on the server (wallet.changed, dollars; -1 unknown): the money shown in SixM Online (0.2.42).
inline std::atomic<std::int64_t> serverCash{-1};
inline void request(Action a) { action.store(a); actionSerial.fetch_add(1); }
inline bool flip(Toggle t) { return (toggles.fetch_xor(t) ^ t) & t; }  // returns the new state
}  // namespace sixm::player_options
