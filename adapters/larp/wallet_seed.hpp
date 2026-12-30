#pragma once
// SixM Online: a pocket wallet for the player's SixM body (0.2.43, player report 2026-12-17).
//
// The bug: an ambient story NPC asked "want some advice? give me $1"; the player accepted, nothing happened, the NPC never
// got the dollar, and afterwards the player could not sprint. A SixM Online look is a ped of another model that the player
// is moved into (creator_host.inl, _CHANGE_PLAYER_PED), and that ped has an inventory of its own with no cash item: the
// game's wallet reads $0 on it (ViceHook.log: "wallet=0" all session; "inventory id: story character
// -1073741822, body -1073741823"). The game's ambient scripts take money from the wallet of the ped the player controls,
// so the payment could not be taken, the encounter never moved on, and the walk it holds the player to stayed on.
//
// The fix: with game_wallet = "sync", once the player has been on a SixM body whose wallet reads $0 for kSettleMs, the game
// module pays the character's SixM cash (the mirror's target, at most $20,000) into that body's own inventory through the
// game's own cash credit (native_cash.hpp seed(): the game creates the cash item); from then on the mirror keeps it at the
// SixM cash and the game's spends are charged to it (wallet_sync.hpp). With no SixM cash nothing is paid in (as in single
// player with an empty pocket). The server never credits the pay-in: a rise from $0 is ignored by the NPC-loot report.
//
// Rules (pure; tests/combat_tests.cpp "wallet-seed"): one seed per body at a time; a seed must show (the wallet above 0)
// within kVerifyMs or it counts as a failure; kMaxFailures failures turn it off for the run; a body that spends its
// wallet back to $0 is paid in again when the SixM cash allows (`quick`), else at most every kReseedMs. A new body
// (another ped) starts afresh.
#include <cstdint>

namespace sixm::larp {

class WalletSeed {
  public:
    static constexpr std::uint64_t kSettleMs = 3000;  ///< the body's wallet reads $0 this long first (its inventory is ready)
    static constexpr std::uint64_t kVerifyMs = 3000;  ///< the game books a credit on its own time: it must show by then
    static constexpr std::uint64_t kRetryMs = 15000;  ///< after a failed seed
    static constexpr std::uint64_t kNotReadyMs = 2000;///< after "the inventory is not ready" (no failure counted)
    static constexpr std::uint64_t kReseedMs = 600000;///< a body that spent its wallet to $0 again: at most every 10 min
    static constexpr int kMaxFailures = 3;

    /// Every reading while the player controls a SixM body (`body`: a key for that ped; 0 = not on a SixM body).
    void observe(std::uint64_t body, std::int64_t wallet, std::uint64_t now) {
        if (body != body_) {  // another body (or none): start afresh
            body_ = body;
            pending_ = false;
            zero_ = false;
            lastSeedAt_ = 0;
            hasSeeded_ = false;
        }
        if (!body_) return;
        if (pending_ && wallet > 0) {  // the seed showed: the re-seed wait counts from it (a failed one does not)
            pending_ = false;
            hasSeeded_ = true;
            lastSeedAt_ = pendingAt_;
            failures_ = 0;
            ++seeds_;
        } else if (pending_ && now - pendingAt_ > kVerifyMs) {
            pending_ = false;
            fail(now);
        }
        if (wallet <= 0) {
            if (!zero_) zeroSince_ = now;
            zero_ = true;
        } else {
            zero_ = false;
        }
    }
    /// Whether to pay the SixM cash into the body now. The caller decides that the player is alive on foot in the world.
    /// `quick`: a seed reflects money the player really has (sync), so no kReseedMs wait.
    [[nodiscard]] bool due(std::uint64_t now, bool quick = false) const {
        return !off_ && body_ && !pending_ && zero_ && now - zeroSince_ >= kSettleMs && now >= retryAt_ &&
               (quick || !hasSeeded_ || now - lastSeedAt_ >= kReseedMs);
    }
    /// The credit call was made and the game took it (it books it on its own time).
    void paid(std::uint64_t now) {
        pending_ = true;
        pendingAt_ = now;
    }
    /// The body's inventory is not ready yet (just made): ask again a little later; not a failure.
    void later(std::uint64_t now) { retryAt_ = now + kNotReadyMs; }
    /// The credit was refused, faulted or the inventory was not the body's own.
    void fail(std::uint64_t now) {
        retryAt_ = now + kRetryMs;
        if (++failures_ >= kMaxFailures) off_ = true;
    }
    [[nodiscard]] bool pending() const { return pending_; }
    [[nodiscard]] unsigned seeds() const { return seeds_; }
    [[nodiscard]] bool off() const { return off_; }

  private:
    std::uint64_t body_{}, zeroSince_{}, pendingAt_{}, retryAt_{}, lastSeedAt_{};
    unsigned seeds_{};
    int failures_{};
    bool pending_{}, off_{}, hasSeeded_{}, zero_{};
};

}  // namespace sixm::larp
