#pragma once
// [economy] game_wallet = "mirror" (0.2.43, docs/developers/GAME_WALLET.md): the game's own pocket wallet shows the
// character's cash on the server, so the game's native HUD money and a framework's HUD built on it show the server's
// balance.
//
// The server sends the character's cash with every change (wallet.changed -> PresentationRecord::serverCash) and the
// mirror's cap ("player.wallet"); the game module sets the game's wallet to target() through the game's own inventory
// code (native_cash.hpp change(), the same checked write as the loot float, both ways), once the wallet has settled.
//
// GTA VI's pocket holds at most $20,000: above the cap the wallet shows the cap and the rest stays on the server only
// (the bank is the server's anyway). While SixM has raised the game's own pocket limit (pocket_limit.hpp: a server cap
// above $20,000 and the raise holding), the pocket is that raised limit instead (`pocket`). It never shows $0: the game deletes an emptied cash item and nothing could raise the
// wallet again, so an empty server balance shows $1.
//
// No double credit with NPC loot (server/combat.cpp, "cash-observed"). The rule: the wallet SixM reports is the game's
// wallet minus everything SixM itself wrote into it (counted()), so a mirror write never moves the reported number; only
// the game's own changes do (a pickup, a purchase). A pickup raises the wallet by its amount, the report rises, the
// server credits it (or not) and its new balance comes back as the target, which the wallet already shows: no write. A
// rise the server refused is taken back out by the next write, still without moving the report. A write the game undid
// is taken back out of `written` (as the float does). counted() is never negative: if the player spends money SixM put
// there, the baseline moves down to the wallet itself (the server sees a fall, which credits nothing).
//
// When the mirror ends (the player leaves, the server switches it off), the wallet is put back to what the game's own
// changes left (restore()), so the story save keeps no server money. 0.2.43 review fix: ended() says when that is done
// (nothing SixM wrote is left, or the put-back write held); until then the game module keeps the story's saves held
// (live_pause.hpp "saves"), and a mirror that cannot put it back (off after refused writes) keeps them held for the run.
// Pure logic (tests/combat_tests.cpp wallet-mirror); the game module calls it on its script fiber.
#include <algorithm>
#include <cstdint>

namespace sixm::larp {

class WalletMirror {
  public:
    static constexpr std::int64_t kPocketCap = 20000;  ///< GTA VI's pocket cash limit (the game's own)
    static constexpr std::int64_t kMaxPocket = 1000000000;  ///< the most `pocket` may be (PocketLimit::kRaised)
    static constexpr std::uint64_t kSettleMs = 1500;   ///< the wallet unchanged this long first (a pickup is booked by then)
    static constexpr std::uint64_t kVerifyMs = 2000;   ///< a write that does not hold this long was undone by the game
    static constexpr std::uint64_t kRetryMs = 10000;   ///< after a refused write
    static constexpr int kMaxFailures = 3;             ///< then the mirror is off for the run

    /// What the wallet shows for the server's cash (dollars) under the cap: 1 .. min(cap, pocket). `pocket`: the game's
    /// pocket limit, $20,000 unless SixM raised it (PocketLimit::effective()).
    [[nodiscard]] static std::int64_t target(std::int64_t serverCash, std::int64_t cap, std::int64_t pocket = kPocketCap) {
        const std::int64_t top = std::clamp<std::int64_t>(cap, 1, std::clamp<std::int64_t>(pocket, kPocketCap, kMaxPocket));
        return std::clamp<std::int64_t>(serverCash, 1, top);
    }

    /// Every reading of the game's wallet (dollars, >= 0).
    void observe(std::int64_t wallet, std::uint64_t now) {
        if (pending_ && wallet == pendingFrom_ && pendingFrom_ != pendingTo_) {  // the game put it back
            written_ -= pendingTo_ - pendingFrom_;
            pending_ = false;
            restoring_ = false;  // a put-back write undone: not done
            ++undone_;
            fail(now);
        } else if (pending_ && now - pendingAt_ > kVerifyMs) {
            pending_ = false;
        }
        if (wallet != wallet_ || !seen_) {
            wallet_ = wallet;
            changedAt_ = now;
            seen_ = true;
        }
        if (wallet_ > 0 && wallet_ - written_ < 0) written_ = wallet_;  // spent what SixM put there: counted() is 0, not less
    }
    /// The wallet as SixM reports it ("cash-observed"): the game's minus SixM's own writes (0 stays 0).
    [[nodiscard]] std::int64_t counted(std::int64_t wallet) const { return wallet > 0 ? std::max<std::int64_t>(0, wallet - written_) : 0; }
    /// Whether to set the wallet to target(serverCash, cap) now. serverCash < 0: unknown (no write). The caller decides
    /// that the mirror is on and the player is alive in the world. `holdDown` (0.2.43 review, robberies): a robbery runs
    /// where the player is: cash the game puts in the wallet (a till, a vault stack, a safe) stays on screen as in single
    /// player instead of being written back down to the server's cash; the server credits the take at the escape
    /// (online.robberies), and a forfeited take is written down once the robbery is over. Raising writes still happen.
    [[nodiscard]] bool due(std::int64_t serverCash, std::int64_t cap, std::uint64_t now, std::int64_t pocket = kPocketCap,
                           bool holdDown = false) const {
        if (holdDown && wallet_ > target(serverCash, cap, pocket)) return false;
        return !off_ && !pending_ && seen_ && wallet_ > 0 && serverCash >= 0 && wallet_ != target(serverCash, cap, pocket) &&
               now - changedAt_ >= kSettleMs && now >= retryAt_;
    }
    /// The mirror ended: the wallet to put back (what the game's own changes left, at least $1), or 0 for nothing to do.
    [[nodiscard]] std::int64_t restore() const {
        if (off_ || pending_ || !seen_ || wallet_ <= 0 || written_ == 0) return 0;
        return std::clamp<std::int64_t>(wallet_ - written_, 1, kPocketCap);
    }
    /// After the mirror ended (review fix): done (the wallet is the story's own again), write (put restore() back now),
    /// wait (a write is being verified, or nothing to read yet), or stuck (the mirror is off with SixM's money still in
    /// the wallet: the story must not save it).
    enum class Ended { done, write, wait, stuck };
    [[nodiscard]] Ended ended() const {
        if (written_ == 0) return Ended::done;
        if (pending_) return Ended::wait;
        if (restoring_) return Ended::done;  // the put-back write held (verified, not undone)
        if (off_) return Ended::stuck;
        if (!seen_ || wallet_ <= 0) return Ended::wait;
        return restore() ? Ended::write : Ended::wait;
    }
    /// The put-back write (restore()) was made; ended() says done once it held.
    void restoring() { restoring_ = true; }
    /// Leave fix: the leave routine put the story character's own cash back by itself (leave_host.inl) and it held:
    /// nothing SixM wrote is in the wallet any more (ended() is done). The server's loot book takes the next session's
    /// first report as a baseline, so counted() starting afresh credits nothing.
    void forget() {
        written_ = 0;
        pending_ = restoring_ = false;
    }
    /// A write happened: the game's getter read `before`, then `after`.
    void wrote(std::int64_t before, std::int64_t after, std::uint64_t now) {
        if (after < 0 || after == before) { fail(now); return; }
        restoring_ = false;  // a new write: a put-back says so itself (restoring()) after this
        written_ += after - before;
        ++writes_;
        failures_ = 0;
        pending_ = true;
        pendingFrom_ = before;
        pendingTo_ = after;
        pendingAt_ = now;
        wallet_ = after;
        changedAt_ = now;
    }
    /// The write was refused (no wallet of its own, not this build, nothing changed).
    void fail(std::uint64_t now) {
        retryAt_ = now + kRetryMs;
        if (++failures_ >= kMaxFailures) off_ = true;
    }
    [[nodiscard]] std::int64_t written() const { return written_; }
    [[nodiscard]] std::int64_t wallet() const { return seen_ ? wallet_ : -1; }
    [[nodiscard]] unsigned writes() const { return writes_; }
    [[nodiscard]] unsigned undone() const { return undone_; }
    [[nodiscard]] bool off() const { return off_; }

  private:
    std::int64_t written_{}, wallet_{}, pendingFrom_{}, pendingTo_{};
    std::uint64_t changedAt_{}, pendingAt_{}, retryAt_{};
    unsigned writes_{}, undone_{};
    int failures_{};
    bool seen_{}, pending_{}, off_{}, restoring_{};
};

}  // namespace sixm::larp
