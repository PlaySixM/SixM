#pragma once
// [economy] game_wallet = "sync" (0.2.43), the game side: the game's own spends, counted for the server
// (server/wallet_sync.hpp SpendBook charges them to the character's SixM cash).
//
// A spend is a fall of the game's wallet that SixM did not write (the mirror's writes call wrote()), once the wallet has
// stayed at its new value for kSettleMs (a pickup and a purchase in the same moment count as their sum). The total of
// this game run's spends only grows; the client reports it with this run's id ("wallet-spend <run> <total>") on every
// change and every kResendMs, so a lost report or a reconnect is made good by the next one and the server charges each
// dollar once.
//
// What is never a spend:
//   * another ped (a SixM body made, the story character back): the reading starts afresh;
//   * a wallet that reads $0 for a moment (a body's inventory not ready): a fall to $0 counts only after it has stayed at
//     $0 for kZeroConfirmMs on the same ped (spending every last dollar). A fall to $0 counts at most kZeroMost ($20,000,
//     GTA VI's own pocket): with SixM's raised pocket limit (pocket_limit.hpp) the pocket can hold all the SixM cash, and
//     a fall from there to nothing is the game taking the pocket (busted), not a purchase (cash buys small things; big ones
//     go to BuckMe). So being busted costs what it cost before the raise, never the whole SixM balance;
//   * 0.2.43 review fix: the same for any other fall the game makes on its own (a hospital or police fee, a mugger, a
//     percentage of a raised pocket): a fall that coincides with a penalty state (penalty(): the player dead, being
//     arrested, the screen faded out for a respawn or a bust, a character switch; for kPenaltyMs after the state ends)
//     counts at most kZeroMost, never the rest of the SixM balance. 0.2.43 final review: any other settled fall is a
//     purchase and counts in full (a $50,000 purchase was charged $20,000: the rest was free), up to the largest cash
//     purchase (0.2.43 r3 review: purchaseMost(), default kPurchaseMost; a server may set it with "spend_most" in
//     "player.wallet", PresentationRecord::walletSpendMost): a mugger, a pickpocket or a script taking cash from a raised pocket is not a purchase the player
//     made, and the game sells nothing for cash above it, so such a fall never takes the whole SixM balance. The server's
//     own charges (a SixM shop, a robbery's take) are mirror writes (wrote()), never counted here;
//   * 0.2.43 r3 review: a fall from above $20,000 that lands on exactly kClampAt ($20,000, the game's own pocket limit):
//     the game clamped the wallet when SixM's raised pocket limit was lost (pocket_limit.hpp; the game rebuilt its cash
//     item). No spend; clamped() tells the host to raise the pocket again at once, and the mirror then writes the SixM
//     cash back. (A real purchase that happens to land on exactly $20,000 is not charged: the rare error is the player's
//     gain, never a clamp charged as a purchase.)
//   * a rise (NPC loot, a till, the body's wallet paid in): the NPC-loot report handles those.
// While a spend is on its way to the server, the mirror does not write the wallet back up (holding()): until the
// server's cash changes or kHoldMs pass. Pure rules (tests/combat_tests.cpp "wallet-spends").
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

namespace sixm::larp {

class WalletSpends {
  public:
    static constexpr std::uint64_t kSettleMs = 750;
    static constexpr std::uint64_t kZeroConfirmMs = 5000;
    static constexpr std::uint64_t kHoldMs = 6000;
    static constexpr std::int64_t kZeroMost = 20000;  ///< the most a fall to $0 or a penalty fall counts (GTA VI's own pocket limit)
    static constexpr std::uint64_t kPenaltyMs = 30000;  ///< a fall this long after a penalty state is still the game's fee
    /// The largest fall that counts as a purchase (0.2.43 r3 review): what the most expensive cash purchase could cost. In
    /// story mode cash buys small things (food, clothes, ammunition: about $1,000 at most; anything bigger is paid by
    /// BuckMe), and $50,000 covers the largest cash purchase seen with SixM's raised pocket (a $50,000 car part).
    static constexpr std::int64_t kPurchaseMost = 50000;
    /// The game's own pocket limit (PocketLimit::kStock): a fall that lands exactly here is the game's clamp.
    static constexpr std::int64_t kClampAt = 20000;

    /// The game takes money on its own now (dead, being arrested, faded out for a respawn or a bust, a character switch):
    /// called on every reading while it lasts; falls until kPenaltyMs after the last call count at most kZeroMost.
    void penalty(std::uint64_t now) {
        if (!penaltyUntil_ || now > penaltyUntil_) penaltyFrom_ = now;
        penaltyUntil_ = now + kPenaltyMs;
    }
    bool penalised(std::uint64_t at) const { return penaltyUntil_ && at >= penaltyFrom_ && at <= penaltyUntil_; }
    /// The server's largest purchase ("player.wallet" spend_most; <= 0: kPurchaseMost).
    void purchaseMost(std::int64_t most) { purchaseMost_ = most > 0 ? most : kPurchaseMost; }
    std::int64_t purchaseMost() const { return purchaseMost_; }
    /// Once per clamp seen (a fall onto kClampAt): the host checks the raised pocket limit at once.
    bool clamped() {
        const bool c = clamped_;
        clamped_ = false;
        return c;
    }
    /// How many falls were capped (purchaseMost, kZeroMost) or taken as a clamp: for the host's log.
    unsigned capped() const { return capped_; }
    unsigned clamps() const { return clamps_; }
    /// The last counted fall (dollars as charged, and as the wallet fell), for the host's log.
    std::int64_t lastCharged() const { return lastCharged_; }
    std::int64_t lastFall() const { return lastFall_; }

    /// Every reading of the game's wallet (dollars, >= 0) on ped `ped` (a key; 0 none).
    void observe(std::uint64_t ped, std::int64_t wallet, std::uint64_t now) {
        if (ped != ped_ || !ped) {
            ped_ = ped;
            base_ = wallet > 0 ? wallet : -1;
            candidate_ = wallet;
            changedAt_ = now;
            zeroAt_ = 0;
            return;
        }
        if (wallet <= 0) {
            if (base_ <= 0) return;  // nothing known to spend from
            if (!zeroAt_) zeroAt_ = now ? now : 1;
            if (now - zeroAt_ < kZeroConfirmMs) return;
            spend(base_ < kZeroMost ? base_ : kZeroMost, base_, now);  // every last dollar, at most the game's own pocket
            base_ = 0;
            candidate_ = 0;
            zeroAt_ = 0;
            return;
        }
        zeroAt_ = 0;
        if (base_ <= 0) {  // from nothing (a body's wallet paid in): the new baseline, never a spend
            base_ = candidate_ = wallet;
            changedAt_ = now;
            return;
        }
        if (wallet != candidate_) {
            candidate_ = wallet;
            changedAt_ = now;
            return;
        }
        if (candidate_ == base_ || now - changedAt_ < kSettleMs) return;
        if (candidate_ < base_) {
            const std::int64_t fall = base_ - candidate_;
            if (candidate_ == kClampAt && base_ > kClampAt) {  // the game's clamp: SixM's raised pocket was lost
                clamped_ = true;
                ++clamps_;
            } else {
                // A fee the game takes on its own (death, a bust): at most the game's own pocket; a purchase: in full,
                // up to the largest cash purchase (a mugger, a pickpocket, a script: never the whole SixM balance).
                const std::int64_t most = penalised(changedAt_) || penalised(now) ? std::min(kZeroMost, purchaseMost_) : purchaseMost_;
                spend(std::min(fall, most), fall, now);
            }
        }
        base_ = candidate_;  // a rise: the loot report's business
    }
    /// SixM set the wallet to `after` (a mirror write, the body's wallet paid in): the new baseline, no spend.
    void wrote(std::int64_t after, std::uint64_t now) {
        base_ = after > 0 ? after : -1;
        candidate_ = after;
        changedAt_ = now;
        zeroAt_ = 0;
    }
    /// The server's cash as the client last heard it (dollars; -1 unknown).
    void server(std::int64_t cash) { serverCash_ = cash; }
    /// The mirror waits: a spend is on its way and the server's cash has not changed since.
    bool holding(std::uint64_t now) const { return holdAt_ && now - holdAt_ < kHoldMs && serverCash_ == holdCash_; }
    /// This run's spends so far (dollars).
    std::int64_t total() const { return total_; }

  private:
    void spend(std::int64_t amount, std::int64_t fall, std::uint64_t now) {
        total_ += amount;
        holdAt_ = now ? now : 1;
        holdCash_ = serverCash_;
        lastCharged_ = amount;
        lastFall_ = fall;
        if (amount < fall) ++capped_;
    }
    std::uint64_t ped_{}, changedAt_{}, zeroAt_{}, holdAt_{}, penaltyFrom_{}, penaltyUntil_{};
    std::int64_t base_{-1}, candidate_{-1}, total_{}, serverCash_{-1}, holdCash_{-1};
    std::int64_t purchaseMost_{kPurchaseMost}, lastCharged_{}, lastFall_{};
    unsigned capped_{}, clamps_{};
    bool clamped_{};
};

/// The client's "wallet-spend <run hex> <total>": on a change of the total, and again every kResendMs (the server
/// charges a total once, whatever arrives twice). "" when there is nothing to send.
class SpendReports {
  public:
    static constexpr std::uint64_t kResendMs = 5000;
    std::string next(std::uint64_t run, std::int64_t total, bool on, std::uint64_t now) {
        if (!on || !run || total < 0) return {};
        if (run == run_ && total == total_ && sentAt_ && now - sentAt_ < kResendMs) return {};
        if (sentAt_ && now - sentAt_ < 200) return {};  // at most 5 a second
        run_ = run;
        total_ = total;
        sentAt_ = now ? now : 1;
        char hex[24];
        std::snprintf(hex, sizeof hex, "%llx", static_cast<unsigned long long>(run));
        return std::string("wallet-spend ") + hex + " " + std::to_string(total);
    }
    void reset() { *this = {}; }

  private:
    std::uint64_t run_{}, sentAt_{};
    std::int64_t total_{-1};
};

}  // namespace sixm::larp
