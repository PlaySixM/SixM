#pragma once
// SixM Online combat (feature/combat): what the game module saw, for the networking client to report.
//
// The game module (combat_host.inl) publishes one CombatObservation record: the wanted level the game shows and a
// ring of the last hits of this player's bullets and swings on another player's body. A hit names the remote
// player by the server's entity and visibility generation (never a native handle) and carries no damage: the
// server decides that (server/combat_rules.hpp). The client (CombatReports below, live_adapter.hpp) turns new hits
// and wanted changes into the player commands "combat-hit" and "wanted-observed", after declaring itself with
// "combat-client 1" (the server leaves clients that never do out of combat: audit 0.2.40 S5).
//
// NPC loot (0.2.42, version 2): the record also counts the NPCs the local player killed (npcKills) and the changes of
// the player's ped (pedEpoch: a creator or appearance body, a story character switch, a reload, a respawn). The client
// reports both with the game's wallet ("cash-observed <dollars> <kills> <ped epoch>"); the server credits a wallet rise
// only after a recent kill and starts a new baseline when the ped changed (server/combat.cpp). Both fields sit where
// version 1 had a reserved word that its writers left 0, so the layout and size did not change: a version 1 record is
// still read (no kill data: its wallet rises are never credited).
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <type_traits>

namespace sixm::larp {

struct CombatObservation {
    static constexpr auto channelName = L"CombatObservation";
    static constexpr std::uint32_t currentVersion = 2;
    static constexpr std::uint32_t oldestVersion = 1;  ///< version 1: no npcKills/pedEpoch (both 0)
    /// struck (0.2.43 review fix 8): the LOCAL player was hit by the car of the player `entity`; `reserved` holds the
    /// health lost in thousandths of the game's maximum. Written only while the server takes it (PresentationRecord::
    /// vehicleHits); an older client skips kinds it does not know.
    enum Kind : std::uint32_t { firearm = 0, melee = 1, struck = 2 };
    struct Hit {
        std::uint64_t entity{}, generation{};  ///< the remote player's server entity and visibility generation
        std::uint64_t stamp{};                 ///< game module clock (GetTickCount64) when it landed
        std::uint32_t serial{};                ///< 1, 2, 3 ... (0: empty slot)
        std::uint32_t weapon{};                ///< the game's weapon hash (0 unknown)
        std::uint32_t kind{};                  ///< Kind
        std::uint32_t reserved{};
    };
    static constexpr std::size_t ringSize = 32;
    std::uint32_t version{}, pid{}, interval{};
    std::int32_t wanted{-1};                   ///< the game's wanted level (0..5); -1 unknown
    std::uint64_t epoch{}, stamp{};            ///< the observation epoch and the time of the last write
    std::uint32_t hitSerial{};                 ///< the newest hit's serial
    std::uint16_t npcKills{};                  ///< v2: NPCs the local player killed (a serial: wraps at 65536)
    std::uint16_t pedEpoch{};                  ///< v2: bumped on every change of the player's ped or model, and on revival
    std::array<Hit, ringSize> hits{};          ///< hits[serial % ringSize]
};
static_assert(std::is_trivially_copyable_v<CombatObservation>);
static_assert(sizeof(CombatObservation) == 40 + CombatObservation::ringSize * sizeof(CombatObservation::Hit),
              "the channel's layout must not change: an old game module and a new client share it");

/// Client side: new hits and wanted changes from the record -> player commands. Pure logic (tests/combat_tests.cpp).
class CombatReports {
  public:
    /// Reads one record. `epoch`/`interval`: the observation the client tracks; `pid`: the game process.
    void take(const CombatObservation &r, std::uint32_t pid, std::uint64_t epoch, std::uint32_t interval, std::uint64_t now) {
        if (r.version < CombatObservation::oldestVersion || r.version > CombatObservation::currentVersion || r.pid != pid || !epoch || r.epoch != epoch || !interval ||
            r.interval != interval || !r.stamp || r.stamp > now || now - r.stamp > 2000)
            return;
        if (r.epoch != epoch_ || r.interval != interval_) {  // a new observation: earlier serials mean nothing now
            epoch_ = r.epoch;
            interval_ = r.interval;
            seen_ = r.hitSerial;
            pending_.clear();
        }
        recordSeen_ = true;
        if (r.wanted >= 0 && r.wanted <= 5) gameWanted_ = r.wanted;
        killsKnown_ = r.version >= 2;
        if (killsKnown_) {
            if (pedEpoch_ >= 0 && r.pedEpoch != pedEpoch_) cashSettle_ = now + kCashSettleMs;  // the wallet reading follows the ped late
            gameKills_ = r.npcKills;
            pedEpoch_ = r.pedEpoch;
        }
        if (r.hitSerial < seen_) seen_ = r.hitSerial;  // the module restarted its count
        std::uint32_t from = seen_ + 1;
        if (r.hitSerial - seen_ > CombatObservation::ringSize) from = r.hitSerial - CombatObservation::ringSize + 1;
        for (std::uint32_t s = from; s && s <= r.hitSerial; ++s) {
            const auto &h = r.hits[s % CombatObservation::ringSize];
            if (h.serial != s || !h.entity || h.kind > CombatObservation::struck || h.stamp > now || now - h.stamp > 1500) continue;
            if (h.kind == CombatObservation::struck) {  // the frames of one crash add up (at most the whole health)
                if (h.reserved < 1 || h.reserved > 1000) continue;
                auto &p = struck_[{h.entity, h.generation}];
                p.permille = std::min<int>(p.permille + int(h.reserved), 1000);
                p.massKg = std::max<std::uint32_t>(p.massKg, h.weapon <= 100000 ? h.weapon : 0);  // the car's mass (kg)
                continue;
            }
            auto &n = pending_[{h.entity, h.generation, h.weapon, h.kind}];
            n = std::min(n + 1, 64);
        }
        seen_ = r.hitSerial;
    }
    /// The next command to send ("" none): a wanted change first, then hits on one player (at most 8 per command), at
    /// most ten hit reports a second: the server refuses one closer than 50 ms to the last, and a refused report's
    /// hits would be lost (audit 0.2.40 M1); hits wait here and merge instead.
    /// The level is repeated every five seconds, 0 included: the server ignores a report for a moment after it changed
    /// this player's level (audit 0.2.40 S2), and the repeat makes good one it ignored.
    std::string next(std::uint64_t now) {
        if (!announced_) {  // first: this client takes part (once the game module has published its record)
            // Not waiting for a wanted reading: a game whose wanted level cannot be read (another host, a build without
            // the native) still deals and takes player damage; it only sends no wanted reports (fix 0.2.40).
            if (!recordSeen_) return {};
            announced_ = declared_ = true;
            return "combat-client 1";
        }
        if (gameWanted_ >= 0 && (gameWanted_ != sentWanted_ || now - wantedAt_ >= 5000) && now - wantedAt_ >= 300) {
            sentWanted_ = gameWanted_;
            wantedAt_ = now;
            return "wanted-observed " + std::to_string(gameWanted_);
        }
        // The wallet: on a change of it, of the kill count or of the ped, at most once a second (a pickup's rise is reported
        // once; a fall, a purchase, moves the server's baseline without credit). The first report after a reset only sets
        // the baseline. A new kill is reported at once, so the server times its loot window from the kill; after a change
        // of the ped the wallet waits kCashSettleMs (the reading drops to 0 in a creator body and comes back late).
        // 0.2.43 robbery earnings: the same wallet again every kCashRepeatMs. The server refuses a report that lands within
        // 400 ms of the one before (network jitter can bunch two), and nothing else would carry that rise (the last grab
        // of a robbery) until the wallet changed again; the wallet is a total, so a repeat credits only what was missed.
        const bool cashChanged = gameCash_ != sentCash_ ||
                                 (killsKnown_ && (gameKills_ != sentKills_ || pedEpoch_ != sentEpoch_));
        const bool cashRepeat = cashAt_ && now - cashAt_ >= kCashRepeatMs;
        if (gameCash_ >= 0 && (cashChanged || cashRepeat) && (!cashAt_ || now - cashAt_ >= 1000) && now >= cashSettle_) {
            sentCash_ = gameCash_;
            cashAt_ = std::max<std::uint64_t>(now, 1);
            if (!killsKnown_) return "cash-observed " + std::to_string(gameCash_);
            sentKills_ = gameKills_;
            sentEpoch_ = pedEpoch_;
            return "cash-observed " + std::to_string(gameCash_) + " " + std::to_string(gameKills_) + " " + std::to_string(pedEpoch_);
        }
        if (hitAt_ && now >= hitAt_ && now - hitAt_ < 100) return {};
        if (!struck_.empty()) {  // review fix 8: another player's car hit this player (the server applies it)
            const auto it = struck_.begin();
            const auto [entity, generation] = it->first;
            std::string line = "combat-struck " + std::to_string(entity) + " " + std::to_string(generation) + " " +
                               std::to_string(it->second.permille) + (it->second.massKg ? " " + std::to_string(it->second.massKg) : std::string());
            struck_.erase(it);
            hitAt_ = std::max<std::uint64_t>(now, 1);
            return line;
        }
        for (auto it = pending_.begin(); it != pending_.end(); ++it) {
            auto &[key, count] = *it;
            const auto [entity, generation, weapon, kind] = key;
            const int hits = std::min(count, 8);
            count -= hits;
            char weaponHex[16];
            std::snprintf(weaponHex, sizeof weaponHex, "%08X", unsigned(weapon));
            std::string line = "combat-hit " + std::to_string(entity) + " " + std::to_string(generation) + " " + weaponHex + " " +
                               std::to_string(hits) + (kind == CombatObservation::melee ? " m" : " f");
            if (!count) pending_.erase(it);
            hitAt_ = std::max<std::uint64_t>(now, 1);
            return line;
        }
        return {};
    }
    /// Leaving the world (death, loading, another session): nothing pending is sent later; the next report declares
    /// the client again.
    void reset() {
        pending_.clear();
        struck_.clear();
        gameWanted_ = -1;
        sentWanted_ = -1;
        wantedAt_ = 0;
        sentCash_ = -1;
        cashAt_ = 0;
        cashSettle_ = 0;
        sentKills_ = sentEpoch_ = -1;
        announced_ = false;
        recordSeen_ = false;
    }
    /// The client can no longer take part (its game stopped showing the server's health): "combat-client 0" once if it
    /// had declared itself, "" otherwise.
    std::string withdraw() {
        reset();
        if (!declared_) return {};
        declared_ = false;
        return "combat-client 0";
    }
    /// The game's own pocket cash (native_cash.hpp; -1 unknown), for "cash-observed": cash looted from NPCs goes up in
    /// the game's wallet only, and the server credits a rise after a recent NPC kill as loot, within its limits (0.2.42,
    /// server/combat.cpp).
    void setGameCash(std::int64_t cash) { gameCash_ = cash; }
    int gameWanted() const { return gameWanted_; }
    std::size_t pending() const { return pending_.size() + struck_.size(); }
    /// A car hit waits to be sent (the client holds back the game's own death report meanwhile, so a fatal hit is
    /// judged first and the kill is credited to the driver).
    bool struckPending() const { return !struck_.empty(); }

  private:
    std::uint64_t epoch_{};
    std::uint32_t interval_{}, seen_{};
    int gameWanted_{-1}, sentWanted_{-1};
    bool announced_{}, declared_{}, recordSeen_{};
    std::uint64_t wantedAt_{}, hitAt_{}, cashAt_{}, cashSettle_{};
    std::int64_t gameCash_{-1}, sentCash_{-1};
    static constexpr std::uint64_t kCashSettleMs = 2000;
    static constexpr std::uint64_t kCashRepeatMs = 3000;  ///< the wallet repeated unchanged (a lost or refused report)
    bool killsKnown_{};                                   // the record is version 2 (kills and ped epoch)
    int gameKills_{}, pedEpoch_{-1}, sentKills_{-1}, sentEpoch_{-1};
    std::map<std::tuple<std::uint64_t, std::uint64_t, std::uint32_t, std::uint32_t>, int> pending_;
    struct Struck { int permille{}; std::uint32_t massKg{}; };
    std::map<std::pair<std::uint64_t, std::uint64_t>, Struck> struck_;  ///< attacker (entity, generation) -> the loss
};

}  // namespace sixm::larp
