#pragma once
// [economy] game_wallet (0.2.43, docs/developers/GAME_WALLET.md): what the game module saw of the game's own money, for
// the networking client to report ("wallet-observed <cash> <bank> <state>", server/gameplay.cpp) and resources to read
// (msix.players.game_wallet). The game module (wallet_host.inl) owns the record; the client reads it (live_adapter.hpp,
// WalletReports below). Plain data, no handles.
#include <cstdint>
#include <cstring>
#include <string>

namespace sixm::larp {

struct WalletObservation {
    static constexpr auto channelName = L"WalletObservation";
    static constexpr std::uint32_t currentVersion = 2;  // 2: run, spent, syncing (game_wallet = "sync")
    enum State : std::uint32_t { off, reading, mirroring, capped, noWallet, unsupported, restored };
    std::uint32_t version{currentVersion}, pid{};
    std::uint64_t stamp{};           ///< game uptime (ms) of the last write
    std::int64_t cash{-1};           ///< the game's pocket wallet (dollars, as its getter counts it); -1 unknown
    std::int64_t bank{-1};           ///< the story character's BuckMe balance (dollars); -1 unknown or not asked
    std::int64_t written{};          ///< what the mirror wrote into the wallet this run (net dollars)
    std::uint32_t state{};           ///< State
    std::uint32_t writes{};          ///< mirror writes this run
    std::uint64_t run{};             ///< this game run's id (sync: the server's spend book; never 0 once written)
    std::int64_t spent{};            ///< sync: the game's own spends this run (dollars, only grows; wallet_sync.hpp)
    std::uint32_t syncing{};         ///< game_wallet = "sync": the client reports `spent` ("wallet-spend")
};
inline const char *walletStateName(std::uint32_t s) {
    switch (s) {
    case WalletObservation::reading: return "read";
    case WalletObservation::mirroring: return "on";
    case WalletObservation::capped: return "capped";
    case WalletObservation::noWallet: return "no-wallet";
    case WalletObservation::unsupported: return "unsupported";
    case WalletObservation::restored: return "restored";
    default: return "off";
    }
}

/// The client's report of the record: "wallet-observed <cash> <bank> <state>" on a change, at most once a second, and
/// every 30 s while nothing changes. "" when there is nothing to send.
class WalletReports {
  public:
    std::string next(const WalletObservation &r, bool on, std::uint64_t now) {
        if (!on || r.version != WalletObservation::currentVersion) return {};
        const bool changed = r.cash != cash_ || r.bank != bank_ || r.state != state_;
        if (sentAt_ && now - sentAt_ < 1000) return {};
        if (!changed && sentAt_ && now - sentAt_ < 30000) return {};
        cash_ = r.cash;
        bank_ = r.bank;
        state_ = r.state;
        sentAt_ = now ? now : 1;
        return "wallet-observed " + std::to_string(r.cash < 0 ? -1 : r.cash) + " " + std::to_string(r.bank < 0 ? -1 : r.bank) + " " +
               walletStateName(r.state);
    }
    void reset() { *this = {}; }

  private:
    std::int64_t cash_{-2}, bank_{-2};
    std::uint32_t state_{0xFFFFFFFFu};
    std::uint64_t sentAt_{};
};

}  // namespace sixm::larp
