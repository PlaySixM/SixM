#pragma once
// [economy] game_wallet = "sync" (0.2.43).
// The game's pocket wallet shows the character's SixM cash (the mirror: every server
// change, an activity reward, /money-give, a purchase, the bank, is pushed down with wallet.changed), and what the game
// itself spends (a garage repair, an NPC's "give me $1", a shop) comes out of the SixM cash.
//
// The game module counts the game's own spends as one running total per game run (adapters/larp/wallet_sync.hpp
// WalletSpends) and the client reports it as "wallet-spend <run> <total>" on every change and again every few seconds.
// The server charges the difference to the total it already applied for that character and run:
//   * idempotent: the same total twice charges once; an older total charges nothing; each charge has the request key
//     game-spend:<character>:<run>:<total> in the economy ledger, so a retry after a lost reply is never charged twice;
//   * reconnect safe: the applied total is kept by character and run (not by session), so a reconnect resumes it;
//   * never below 0: the charge is at most the cash the character has; when the game spent more than that, the server
//     charges what there is and pushes the real cash down to the game (wallet.changed), which corrects the wallet;
//   * the first report the server hears of a run (a fresh game sends 0; after a server restart, whatever it has) is the
//     baseline: nothing is charged for it, so a restart never charges a run's earlier spends twice.
// Rises of the game's wallet are not here: they go through the NPC-loot report ("cash-observed", server/combat.cpp)
// with the mirror's own writes taken out: NPC loot is credited within its limits, a robbery's till goes to the robbery's
// take (sixm.wallet.rise, paid at the escape), and anything else is reverted by the mirror's next write.
// Pure rules; tests/combat_tests.cpp "wallet-sync".
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <utility>

namespace sixm::walletsync {

struct SpendDecision {
    enum Kind { baseline, stale, charge };
    Kind kind = stale;
    std::int64_t amount = 0;  ///< dollars to charge (charge)
    std::string key;          ///< the economy request key (charge)
};

class SpendBook {
  public:
    static constexpr std::int64_t kMaxTotal = 2000000000000LL;  ///< dollars: a total above this is refused as nonsense

    /// A report of `total` dollars spent by the game in run `run` of `character`'s player.
    SpendDecision report(const std::string &character, std::uint64_t run, std::int64_t total) {
        SpendDecision d;
        if (character.empty() || total < 0 || total > kMaxTotal) return d;
        const auto k = std::make_pair(character, run);
        const auto it = applied_.find(k);
        if (it == applied_.end()) {
            applied_[k] = total;
            d.kind = SpendDecision::baseline;
            return d;
        }
        if (total <= it->second) return d;  // the same report again, or an older one
        d.kind = SpendDecision::charge;
        d.amount = total - it->second;
        d.key = key(character, run, total);
        return d;
    }
    /// The charge for `total` went through (or was a replay of one that did): it never charges again.
    void applied(const std::string &character, std::uint64_t run, std::int64_t total) {
        auto &a = applied_[std::make_pair(character, run)];
        a = std::max(a, total);
    }
    /// What may be taken, in cents: the spend, but never more than the cash there is.
    static std::int64_t chargeCents(std::int64_t spendDollars, std::int64_t balanceCents) {
        if (spendDollars <= 0 || balanceCents <= 0) return 0;
        return std::min(spendDollars * 100, balanceCents);
    }
    static std::string key(const std::string &character, std::uint64_t run, std::int64_t total) {
        char hex[24];
        std::snprintf(hex, sizeof hex, "%016llx", static_cast<unsigned long long>(run));
        return "game-spend:" + character + ":" + hex + ":" + std::to_string(total);
    }
    std::size_t size() const { return applied_.size(); }

  private:
    std::map<std::pair<std::string, std::uint64_t>, std::int64_t> applied_;
};

/// "wallet-spend <run hex, 1-16 digits> <total dollars>": false when malformed.
inline bool parseSpend(const std::string &a, const std::string &b, std::uint64_t &run, std::int64_t &total) {
    if (a.empty() || a.size() > 16 || b.empty() || b.size() > 13) return false;
    std::uint64_t r = 0;
    for (char c : a) {
        const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (v < 0) return false;
        r = r * 16 + std::uint64_t(v);
    }
    std::int64_t t = 0;
    for (char c : b) {
        if (c < '0' || c > '9') return false;
        t = t * 10 + (c - '0');
    }
    if (!r || t > SpendBook::kMaxTotal) return false;
    run = r;
    total = t;
    return true;
}

}  // namespace sixm::walletsync
