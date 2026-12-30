#pragma once
// GTA VI's $20,000 pocket cash limit, raised while SixM mirrors the wallet (0.2.43, docs/developers/GAME_WALLET.md,
// "The pocket limit").
//
// Where the limit lives (build 1.0.2.1, static reading of the game's code, GAME_WALLET.md "The pocket limit"): not in
// a data file and not a constant in the code. The game's item manager (a pointer at 0x0ABB75A0, its records looked up by
// 0x00B1ED80: a sorted array at +0x58, uint16 count at +0x60, 0x68 bytes each, uint32 item hash at +0) keeps for each item
// a list of most-quantities, one per variant ({int64 most, uint32 variant} at record+0x48, uint16 count at +0x50). The
// game's "how much more fits" (0x02EB6BB0, called by the transaction's slot search 0x008F79A0 and by seven other inventory
// functions) returns the entry of the variant asked for, else the one of the default variant 0xD7E2D44A; a per-inventory
// override table is asked first. The cash item (currency_cash, 0x7C407083) holds 20000 there: a pickup, a till, a credit
// above it does not fit, which is the "can't carry any more cash, deposit it at an ATM" message, and a purchase with the
// wallet above it fails (Kerosene research/cash/NOTES.md, "The wallet limit").
//
// SixM raises every entry of the cash record that holds exactly $20,000 to kRaised, only while the server mirrors the
// wallet (game_wallet "mirror"/"sync") with a game_wallet_cap above $20,000, and puts each one back when the mirror has
// ended and the wallet is the story's own again (at most $20,000). The patch is memory only: the game folder, the
// archives and the story save are never touched. A record the game rebuilt (a value no longer SixM's) is found and
// raised again; while the raise does not hold, the mirror keeps the old $20,000 pocket (effective()).
// Pure rules (tests/combat_tests.cpp "pocket-limit"); native_cash.hpp limit:: reads and writes, wallet_host.inl drives it.
#include <algorithm>
#include <cstdint>

namespace sixm::larp {

struct PocketLimitEntry {
    std::uint32_t variant{};
    std::int64_t most{};
};

class PocketLimit {
  public:
    static constexpr std::int64_t kStock = 20000;          ///< the game's own pocket limit (the cash record's entries)
    static constexpr std::int64_t kRaised = 1000000000;    ///< SixM's pocket while it mirrors ($1 billion; int32-safe)
    /// A cash record with more variants than this is not touched. 0.2.43 r4: 32 (was 16; a longer list is one of the
    /// readings that fit the owner's "failed its checks", native_cash.hpp limit::Diag says which). Masks are 32 bits.
    static constexpr int kMaxEntries = 32;
    static constexpr std::uint64_t kCheckMs = 2000;        ///< the raise checked (and made again) this often
    static constexpr std::uint64_t kRetryMs = 10000;       ///< after a refusal
    static constexpr int kMaxFailures = 5;                 ///< then off for the run (the $20,000 pocket stays)
    /// 0.2.43 r4: a record that is not there or not as expected yet (waiting()) is retried this often after kMaxFailures
    /// tries, for as long as the mirror wants the raise: the inventory may be built later (a new body, a respawn).
    static constexpr std::uint64_t kSlowRetryMs = 30000;

    /// The entries to raise: those at exactly the stock $20,000 (bit i: entry i). 0 when there are none or too many.
    [[nodiscard]] static std::uint32_t plan(const PocketLimitEntry *entries, int count) {
        if (!entries || count <= 0 || count > kMaxEntries) return 0;
        std::uint32_t mask = 0;
        for (int i = 0; i < count; ++i)
            if (entries[i].most == kStock) mask |= 1u << i;
        return mask;
    }
    /// Whether the server's wallet asks for a pocket above $20,000: the mirror (mode 2) or sync (3) with a larger cap.
    [[nodiscard]] static bool wanted(std::uint32_t walletMode, std::int64_t serverCap) {
        return (walletMode == 2 || walletMode == 3) && serverCap > kStock;
    }
    /// The pocket the mirror may fill: kRaised while the raise holds, else the game's $20,000.
    [[nodiscard]] std::int64_t effective() const { return raised_ ? kRaised : kStock; }
    [[nodiscard]] bool raised() const { return raised_; }
    [[nodiscard]] bool off() const { return off_; }

    /// 0.2.43 r3 review: the wallet was clamped to $20,000 (wallet_sync.hpp WalletSpends::clamped): the raise was lost,
    /// check (and make) it again on the next pass instead of after kCheckMs or kRetryMs.
    void recheck(std::uint64_t now) {
        if (!off_) nextAt_ = std::min(nextAt_, now);
    }
    /// Whether to raise (or check the raise) now.
    [[nodiscard]] bool due(bool want, std::uint64_t now) const { return want && !off_ && now >= nextAt_; }
    /// Whether the raised limit is still needed: the server asks for it, or the mirror is ending (the player left, the
    /// server switched it off) and has not yet put the story's own wallet back (it still holds more than $20,000).
    [[nodiscard]] static bool keep(bool wanted, bool mirrorEnding, std::int64_t wallet) {
        return wanted || (mirrorEnding && wallet > kStock);
    }
    /// 0.2.43 r3 review fix 9: whether to keep the raise this tick. Wanted; or not wanted any more and the wallet holds
    /// more than the game's own $20,000 (lowering the limit under it breaks the game's shop code) or cannot be read now
    /// (`wallet` < 0: the next valid reading decides, for at most kUnreadMs of `unreadMs` in a row: a wallet this module
    /// can never read must not keep the game's limit raised for the rest of the run). Put back on the first valid
    /// reading at or under $20,000, whenever that comes: the leave routine's pocket step gives up after Plan::pocketMs,
    /// this does not.
    static constexpr std::uint64_t kUnreadMs = 60000;
    [[nodiscard]] static bool hold(bool wanted, std::int64_t wallet, std::uint64_t unreadMs = 0) {
        return wanted || wallet > kStock || (wallet < 0 && unreadMs < kUnreadMs);
    }
    /// Whether the raise is to be put back now (raised, and not kept any more).
    [[nodiscard]] bool restoreDue(bool kept) const { return raised_ && !kept; }

    /// The raise holds (made or checked).
    void held(std::uint64_t now) {
        raised_ = true;
        failures_ = 0;
        nextAt_ = now + kCheckMs;
    }
    /// The raise was refused or did not hold: the $20,000 pocket until it is made again.
    void refused(std::uint64_t now) {
        raised_ = false;
        nextAt_ = now + kRetryMs;
        if (++failures_ >= kMaxFailures) off_ = true;
    }
    /// 0.2.43 r4: the record was not found or failed its checks (data, not code: it may be built or rebuilt later). The
    /// $20,000 pocket until a later check passes; retried every kRetryMs, then every kSlowRetryMs, never off for the run.
    /// Nothing is written until every check passes (native_cash.hpp limit::raise).
    void waiting(std::uint64_t now) {
        raised_ = false;
        if (failures_ < kMaxFailures) ++failures_;
        nextAt_ = now + (failures_ >= kMaxFailures ? kSlowRetryMs : kRetryMs);
    }
    /// A refusal that will not change in this run (another game build, the code not the expected one, a fault).
    void unsupported() {
        raised_ = false;
        off_ = true;
    }
    /// Put back (or nothing left to put back).
    void restored(std::uint64_t now) {
        raised_ = false;
        nextAt_ = now;
    }

  private:
    std::uint64_t nextAt_{};
    int failures_{};
    bool raised_{}, off_{};
};

}  // namespace sixm::larp
