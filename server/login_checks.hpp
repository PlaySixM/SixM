#pragma once
// Which SixM logins the server asks the account service about, how often, and what it does with no answer.
//
// Before (review for the open-source release): every login attempt with a valid-looking join token cost one request to
// the account service, also one whose token had already been used. Repeating one used token took this server's whole
// allowance there, and then nobody could sign in. Also at most eight checks could wait: when a full server restarted,
// most of its players were refused.
//
// Now, for each login:
//   * a token that was used, or that the service already called inactive, is refused here without a request;
//   * the same token again while its check runs (a player whose connection broke) takes over that check;
//   * the rest is counted per account and per address; a refusal says how long to wait. The counters only slow down,
//     they never add up to anything, and they allow far more than a player with a bad connection or a household needs;
//   * checks beyond maxRunning wait in line instead of being refused; a busy service is asked again a little later.
// Players already in the game are asked about every few minutes ("standing"). Only a clear "ended" removes one; no
// answer, or an older service without that question, changes nothing.
#include "server/account_status.hpp"
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace sixm::logincheck {

struct Limits {
    unsigned accountBurst = 6;               ///< logins one account may try at once
    std::uint64_t accountRefillMs = 10000;   ///< and one more every 10 s
    unsigned addressBurst = 64;              ///< a LAN party or a provider's shared address after a restart
    std::uint64_t addressRefillMs = 1000;
    std::size_t maxRunning = 8;              ///< requests to the account service at the same time
    std::uint64_t waitAdmitMs = 12000;       ///< longest wait for an answer where unchecked logins are admitted
    std::uint64_t waitRefuseMs = 30000;      ///< and where they are refused
};

/// Loopback, private and unknown addresses are not counted: behind a panel's or container's proxy every player has one.
inline bool sharedAddress(std::string_view a) {
    if (a.starts_with("::ffff:")) a.remove_prefix(7);
    if (a.empty() || a == "::1" || a.starts_with("fc") || a.starts_with("fd") || a.starts_with("fe80")) return true;
    unsigned x = 0, y = 0;
    const auto first = std::from_chars(a.data(), a.data() + a.size(), x);
    if (first.ec != std::errc{} || first.ptr == a.data() + a.size() || *first.ptr != '.') return false;
    if (std::from_chars(first.ptr + 1, a.data() + a.size(), y).ec != std::errc{}) return false;
    return x == 127 || x == 10 || x == 0 || (x == 192 && y == 168) || (x == 172 && y >= 16 && y <= 31) || (x == 169 && y == 254) ||
           (x == 100 && y >= 64 && y <= 127);
}

/// One allowance per key: `burst` at once, one more every refillMs.
class Allowance {
  public:
    Allowance(unsigned burst, std::uint64_t refillMs) : burst_(burst), refillMs_(refillMs) {}
    /// 0: allowed (not taken yet, see take). Otherwise how long until the next one (ms).
    std::uint64_t wait(const std::string &key, std::uint64_t now) const {
        const auto it = used_.find(key);
        if (it == used_.end()) return 0;
        // `until`: when everything taken has been given back. Each one taken moves it by refillMs.
        const std::uint64_t full = burst_ * refillMs_, left = it->second > now ? it->second - now : 0;
        return left + refillMs_ <= full ? 0 : left + refillMs_ - full;
    }
    void take(const std::string &key, std::uint64_t now) {
        if (used_.size() >= 4096) std::erase_if(used_, [&](const auto &e) { return e.second <= now; });
        auto &until = used_[key];
        until = (std::max)(until, now) + refillMs_;
    }
    std::size_t size() const { return used_.size(); }

  private:
    unsigned burst_;
    std::uint64_t refillMs_;
    std::unordered_map<std::string, std::uint64_t> used_;
};

/// Token ids the account service called inactive, until they expire.
class Refused {
  public:
    void add(const std::string &jti, std::int64_t exp, std::int64_t nowS) {
        if (seen_.size() >= 4096) std::erase_if(seen_, [&](const auto &e) { return e.second <= nowS; });
        if (seen_.size() < 65536) seen_[jti] = exp;
    }
    bool has(const std::string &jti) const { return seen_.contains(jti); }

  private:
    std::unordered_map<std::string, std::int64_t> seen_;
};

/// For the player: a code first, then when to try again. "too many login attempts" is matched by launchers (SIXM-AUTH-1004).
inline std::string waitText(std::uint64_t waitMs) {
    const auto s = (std::max<std::uint64_t>)(1, (waitMs + 999) / 1000);
    return "rate-limited: too many login attempts in a short time. Wait " + std::to_string(s) + (s == 1 ? " second" : " seconds") +
           ", then press Join once. Your account is fine.";
}

/// Whether to ask again after `r`, and when: the service is there but busy (429, 5xx), and the player has not waited
/// `maxWaitMs` yet. No connection at all is not repeated here (accountcheck::query already tried twice).
inline std::optional<std::uint64_t> retryIn(const accountcheck::Result &r, unsigned attempts, std::uint64_t waitedMs, std::uint64_t maxWaitMs) {
    if (accountcheck::answered(r) || (r.status != 429 && (r.status < 500 || r.status > 599))) return std::nullopt;
    const std::uint64_t delay = 1000ull << (std::min)(attempts, 3u);  // 2, 4, 8, 8 s
    if (waitedMs + delay >= maxWaitMs) return std::nullopt;
    return delay;
}

// ------------------------------------------------------------------------------------------------------------------
// Standing: POST {issuer}/v1/join-token/standing {"audience", "tokens": [..]} -> {"results": ["ok"|"ended"|"unknown", ..]}

constexpr std::size_t standingBatch = 32, standingBytes = 48 * 1024;

/// Which of the `asked` players' accounts are certainly suspended or deleted. Anything that is not exactly the expected
/// answer (another status, another number of results, a word this server does not know) is no answer: nullopt.
inline std::optional<std::vector<bool>> parseStanding(int status, std::string_view body, std::size_t asked) {
    if (status != 200) return std::nullopt;
    std::string compact;
    for (const char c : body)
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') compact += c;
    constexpr std::string_view head = "{\"results\":[", tail = "]}";
    std::string_view rest(compact);
    if (!rest.starts_with(head) || !rest.ends_with(tail) || rest.size() < head.size() + tail.size()) return std::nullopt;
    rest = rest.substr(head.size(), rest.size() - head.size() - tail.size());
    std::vector<bool> ended;
    while (!rest.empty()) {
        const auto comma = rest.find(',');
        const auto word = rest.substr(0, comma);
        if (word != "\"ok\"" && word != "\"ended\"" && word != "\"unknown\"") return std::nullopt;
        ended.push_back(word == "\"ended\"");
        if (comma == std::string_view::npos) break;
        rest.remove_prefix(comma + 1);
        if (rest.empty()) return std::nullopt;
    }
    if (ended.size() != asked) return std::nullopt;
    return ended;
}

} // namespace sixm::logincheck
