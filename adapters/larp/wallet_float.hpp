#pragma once
// SixM Online NPC loot (0.2.42 fix): the game's wallet is kept low, so a pickup always raises it.
//
// The server credits a rise of the game's own wallet after an NPC kill (server/combat.cpp, "cash-observed"). GTA VI caps
// pocket cash at $20,000, and a story save often holds that much: a full wallet cannot rise, so no loot was ever seen
// (2026-12-16). Where the server says loot is on
// (PresentationRecord::lootFloat), the game module lowers the wallet to kFloat through the game's own inventory code
// (native_cash.hpp lower()) once it has reached kLowerAt and stayed unchanged for kSettleMs (no pickup booking then).
//
// What is taken out is never credited: the wallet SixM reports ("counted") is the game's wallet plus everything SixM took
// out of it this run, so a lowering does not move the reported number at all and the next pickup is a rise. The
// player's story cash above the float is not converted into SixM money (that would mint it); it is simply gone from
// the game's wallet while playing SixM Online. Nothing here can raise the reported number by itself:
//   * `taken` only grows by a drop the game's own getter read back after the write;
//   * a lowering the game undid (the wallet back at or above where it was, within kVerifyMs) is taken back out of
//     `taken`; after three of them the float is off for the run;
//   * a wallet that reads 0 is reported as 0 (the creator's body has no wallet), so its coming back is never a rise
//     (the server ignores a rise from 0).
// Pure logic (tests/combat_tests.cpp loot-reports); the game module calls it on its script fiber.
#include <cstdint>

namespace sixm::larp {

class WalletFloat {
  public:
    static constexpr std::int64_t kFloat = 100;      ///< dollars left in the wallet after a lowering
    static constexpr std::int64_t kLowerAt = 500;    ///< lowered once it holds this much
    static constexpr std::uint64_t kSettleMs = 3000; ///< unchanged this long first (a pickup is booked by then)
    static constexpr std::uint64_t kVerifyMs = 5000; ///< a lowering that does not hold this long was undone by the game
    static constexpr std::uint64_t kRetryMs = 30000; ///< after a refused write
    static constexpr int kMaxFailures = 3;

    /// Every reading of the game's wallet (dollars, >= 0).
    void observe(std::int64_t wallet, std::uint64_t now) {
        if (pending_ && wallet >= pendingFrom_) {  // the game put it back: the lowering did not hold
            taken_ -= pendingFrom_ - pendingTo_;
            pending_ = false;
            ++undone_;
            if (++failures_ >= kMaxFailures) off_ = true;
            retryAt_ = now + kRetryMs;
        } else if (pending_ && now - pendingAt_ > kVerifyMs) {
            pending_ = false;
        }
        if (wallet != wallet_ || !seen_) {
            wallet_ = wallet;
            changedAt_ = now;
            seen_ = true;
        }
    }
    /// The wallet as SixM reports it: the game's plus what SixM took out of it (0 stays 0).
    [[nodiscard]] std::int64_t counted(std::int64_t wallet) const { return wallet > 0 ? wallet + taken_ : 0; }
    /// Whether to lower the wallet to kFloat now (the caller decides that loot is on and the player is in the world).
    [[nodiscard]] bool due(std::uint64_t now) const {
        return !off_ && !pending_ && seen_ && wallet_ >= kLowerAt && now - changedAt_ >= kSettleMs && now >= retryAt_;
    }
    /// A lowering was written: the wallet read `before` and, read back by the game's getter, `after`.
    void lowered(std::int64_t before, std::int64_t after, std::uint64_t now) {
        if (after >= before || after < 0) { failed(now); return; }
        taken_ += before - after;
        ++lowerings_;
        failures_ = 0;
        pending_ = true;
        pendingFrom_ = before;
        pendingTo_ = after;
        pendingAt_ = now;
        wallet_ = after;
        changedAt_ = now;
    }
    /// Leave fix: the leave routine put the story character's own cash back (leave_host.inl) and it held: nothing is
    /// taken any more. The next session's first report is the server's baseline (server/combat_rules.hpp LootBook).
    void forget() {
        taken_ = 0;
        pending_ = false;
    }
    /// The write was refused or did not change the wallet.
    void failed(std::uint64_t now) {
        retryAt_ = now + kRetryMs;
        if (++failures_ >= kMaxFailures) off_ = true;
    }
    [[nodiscard]] std::int64_t taken() const { return taken_; }
    [[nodiscard]] std::int64_t wallet() const { return seen_ ? wallet_ : -1; }
    [[nodiscard]] unsigned lowerings() const { return lowerings_; }
    [[nodiscard]] unsigned undone() const { return undone_; }
    [[nodiscard]] bool off() const { return off_; }

  private:
    std::int64_t taken_{}, wallet_{}, pendingFrom_{}, pendingTo_{};
    std::uint64_t changedAt_{}, pendingAt_{}, retryAt_{};
    unsigned lowerings_{}, undone_{};
    int failures_{};
    bool seen_{}, pending_{}, off_{};
};

}  // namespace sixm::larp
