#pragma once
// SixM Online player list: what the server knows about each player's connection for the Z list.
//
// Ping: each client already measures its own application round trip on its connection
// (client/rtt.hpp, a "ping" command every 2 s). A client that has seen "ping_report":true in a pong
// sends "ping <smoothed ms>" instead, and the server keeps the newest value per session. It is the
// player's own measurement (a client can lie about it); it is shown, never used for a decision.
//
// Negotiation: an older server answers "ping 42" with an unknown-command error, so a client sends
// the number only after this server's pong said "ping_report":true. An older client keeps sending
// "ping", and its ping shows as unknown.
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace sixm {

class PlayerStatusBook {
  public:
    static constexpr std::int64_t maxPingMs = 60000;   ///< larger reports are refused
    static constexpr std::int64_t staleAfterMs = 10000; ///< no report for this long: unknown again

    /// "ping" (no report) or "ping <0..60000>". nullopt for any other line or an invalid number.
    struct PingLine {
        bool report = false;
        std::int64_t ms = 0;
    };
    static std::optional<PingLine> parse(std::string_view line) {
        if (line == "ping") return PingLine{};
        constexpr std::string_view prefix = "ping ";
        if (!line.starts_with(prefix)) return std::nullopt;
        const std::string_view digits = line.substr(prefix.size());
        if (digits.empty() || digits.size() > 5) return std::nullopt;
        std::int64_t ms = 0;
        for (char c : digits) {
            if (c < '0' || c > '9') return std::nullopt;
            ms = ms * 10 + (c - '0');
        }
        if (ms > maxPingMs) return std::nullopt;
        return PingLine{true, ms};
    }

    void report(const std::string &session, std::int64_t ms, std::int64_t nowMs) { pings_[session] = {ms, nowMs}; }
    /// The newest report, or nullopt when there is none or it is older than staleAfterMs.
    [[nodiscard]] std::optional<std::int64_t> ping(const std::string &session, std::int64_t nowMs) const {
        const auto it = pings_.find(session);
        if (it == pings_.end() || nowMs - it->second.at > staleAfterMs) return std::nullopt;
        return it->second.ms;
    }
    void forget(const std::string &session) { pings_.erase(session); }
    [[nodiscard]] std::size_t size() const { return pings_.size(); }

  private:
    struct Sample {
        std::int64_t ms = 0, at = 0;
    };
    std::map<std::string, Sample> pings_;
};

} // namespace sixm
