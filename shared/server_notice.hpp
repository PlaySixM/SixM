#pragma once
// Telling players about a restart (0.2.41.1).
//
// - restartNotice: the countdown behind the console command "restart notice <minutes> [reason]". It announces the
//   restart to every player at the start, 1 minute and 10 seconds before, and at zero; it never restarts anything
//   itself. The operator (sixm restart --in, a deploy script) restarts the server when it reaches zero.
// - closingText: the sentence every connected player gets when the server shuts down (Reason::closing with tag 8),
//   so the client says why instead of "the connection was lost". Tag 8 is printable ASCII, at most 256 bytes; older
//   clients show it as is, so it must not look like an A014 "missing=" / "host=" detail.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace sixm::notice {

/// Printable ASCII, single spaces, ';' and '=' replaced, at most `limit` bytes (cut at a word when it can be).
inline std::string plainText(std::string_view text, std::size_t limit = 200) {
    std::string out;
    bool space = false;
    for (unsigned char c : text) {
        if (c < 0x20 || c == 0x7f || c == ' ') { space = !out.empty(); continue; }
        if (c > 0x7e) continue;  // UTF-8 and other bytes do not travel in tag 8
        if (space) out += ' ';
        space = false;
        out += c == ';' ? ',' : c == '=' ? ':' : static_cast<char>(c);
    }
    if (out.size() > limit) {
        out.resize(limit);
        if (const auto cut = out.rfind(' '); cut != std::string::npos && cut > limit / 2) out.resize(cut);
    }
    return out;
}

inline constexpr std::string_view defaultClosing = "The server is restarting. Reconnect in a minute.";

/// What a player is told when the server closes: the operator's reason, or the default sentence.
inline std::string closingText(std::string_view reason) {
    const std::string r = plainText(reason, 180);
    if (r.empty()) return std::string(defaultClosing);
    return "Server restarting: " + r + (r.back() == '.' || r.back() == '!' || r.back() == '?' ? "" : ".") + " Reconnect in a minute.";
}

/// "5 minutes", "1 minute", "90 seconds", "10 seconds".
inline std::string spoken(std::uint64_t seconds) {
    if (seconds >= 60 && seconds % 60 == 0) return std::to_string(seconds / 60) + (seconds == 60 ? " minute" : " minutes");
    return std::to_string(seconds) + (seconds == 1 ? " second" : " seconds");
}

/// "5", "5m", "90s": seconds from 1 s to 24 h, or nothing. A bare number is minutes.
inline std::optional<std::uint64_t> parseDelay(std::string_view word) {
    if (word.empty() || word.size() > 6) return std::nullopt;
    std::uint64_t unit = 60;
    if (word.back() == 'm' || word.back() == 's') {
        unit = word.back() == 's' ? 1 : 60;
        word.remove_suffix(1);
    }
    if (word.empty()) return std::nullopt;
    std::uint64_t n = 0;
    for (char c : word) {
        if (c < '0' || c > '9') return std::nullopt;
        n = n * 10 + unsigned(c - '0');
    }
    n *= unit;
    if (n < 1 || n > 24 * 3600) return std::nullopt;
    return n;
}

/// The restart countdown. Times are milliseconds on any steady clock.
class RestartNotice {
  public:
    /// Starts (or replaces) a countdown of `seconds`; returns the first announcement.
    std::string start(std::uint64_t nowMs, std::uint64_t seconds, std::string_view reason) {
        reason_ = plainText(reason, 160);
        due_ = nowMs + seconds * 1000;
        next_ = 0;
        while (next_ < 2 && kWarnings[next_] >= seconds) ++next_;  // warnings the first announcement covers
        active_ = true;
        return line(seconds);
    }
    /// Stops the countdown; true when one was running.
    bool cancel() {
        const bool was = active_;
        active_ = false;
        return was;
    }
    bool active() const { return active_; }
    const std::string &reason() const { return reason_; }
    std::uint64_t remainingSeconds(std::uint64_t nowMs) const {
        return !active_ || nowMs >= due_ ? 0 : (due_ - nowMs + 999) / 1000;
    }
    /// The announcement due now, if any: 1 minute and 10 seconds before, then "now" (which ends the countdown).
    std::optional<std::string> tick(std::uint64_t nowMs) {
        if (!active_) return std::nullopt;
        if (nowMs >= due_) {
            active_ = false;
            return "Server restarting now" + std::string(reason_.empty() ? "" : ": " + reason_) + ". Reconnect in a minute.";
        }
        const std::uint64_t left = due_ - nowMs;
        if (next_ < 2 && left <= kWarnings[next_] * 1000) {
            std::size_t i = next_;
            while (i + 1 < 2 && left <= kWarnings[i + 1] * 1000) ++i;  // a stalled tick announces only the latest
            next_ = i + 1;
            return line(kWarnings[i]);
        }
        return std::nullopt;
    }

  private:
    static constexpr std::uint64_t kWarnings[2] = {60, 10};
    std::string line(std::uint64_t seconds) const {
        return "Server restart in " + spoken(seconds) + (reason_.empty() ? "" : ": " + reason_) + ". Reconnect about a minute after it.";
    }
    std::string reason_;
    std::uint64_t due_ = 0;
    std::size_t next_ = 0;
    bool active_ = false;
};

}  // namespace sixm::notice
