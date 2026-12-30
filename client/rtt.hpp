#pragma once
// C016: round-trip latency of the current multiplayer session.
//
// The client sends a "ping" command on its already established connection every `interval` ms
// (never a new connection) and matches the server's reply by its request id, timed with the
// monotonic clock. This is application round-trip time: it includes the server loop picking the
// command up (up to one tick). It is not the server-list status ping (connection setup plus a query),
// not rendering FPS or frame time, and not the delay before a remote character visibly moves
// (that adds snapshot rate and interpolation delay).
#include "shared/types.hpp"

#include <cmath>
#include <map>

namespace sixm::client {

class RttTracker {
  public:
    static constexpr Id interval = 2000;  ///< one probe every 2 s
    static constexpr Id timeout = 5000;   ///< an unanswered probe counts as lost after 5 s
    static constexpr double alpha = 0.25; ///< smoothing of new samples

    /// A probe is due: none outstanding for long, and `interval` since the last one.
    [[nodiscard]] bool due(Id now) const { return outstanding_.size() < 3 && (!lastSent_ || now - lastSent_ >= interval); }
    void sent(Id request, Id now) {
        if (!request) return;
        outstanding_[request] = now;
        lastSent_ = now;
    }
    /// The reply to a probe: true (and a new sample) when `request` was one; false for any other.
    bool reply(Id request, Id now) {
        const auto it = outstanding_.find(request);
        if (it == outstanding_.end()) return false;
        const double sample = static_cast<double>(now >= it->second ? now - it->second : 0);
        outstanding_.erase(it);
        last_ = sample;
        smoothed_ = samples_ ? smoothed_ + alpha * (sample - smoothed_) : sample;
        ++samples_;
        lastReply_ = now;
        return true;
    }
    /// Drops probes older than `timeout` (counted as lost). Returns how many expired now.
    unsigned expire(Id now) {
        unsigned n = 0;
        for (auto it = outstanding_.begin(); it != outstanding_.end();)
            if (now - it->second >= timeout) {
                it = outstanding_.erase(it);
                ++n;
            } else
                ++it;
        lost_ += n;
        return n;
    }
    /// "unavailable" before the first sample, "live" while replies keep arriving, "stale" when the
    /// newest sample is older than interval + timeout (the connection stopped answering).
    [[nodiscard]] const char *state(Id now) const {
        if (!samples_) return "unavailable";
        // The caller's `now` can be a moment older than the reply (read at the start of the loop): not 2^64 ms ago.
        return now <= lastReply_ || now - lastReply_ <= interval + timeout ? "live" : "stale";
    }
    [[nodiscard]] long smoothedMs() const { return samples_ ? std::lround(smoothed_) : -1; }
    [[nodiscard]] long lastMs() const { return samples_ ? std::lround(last_) : -1; }
    [[nodiscard]] unsigned samples() const { return samples_; }
    [[nodiscard]] unsigned lost() const { return lost_; }

  private:
    std::map<Id, Id> outstanding_;
    Id lastSent_{}, lastReply_{};
    double last_{}, smoothed_{};
    unsigned samples_{}, lost_{};
};

} // namespace sixm::client
