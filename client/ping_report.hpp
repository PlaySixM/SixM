#pragma once
// SixM Online player list: the client reports its own smoothed round trip with its latency probe.
// "ping <ms>" is sent only after this server's pong carried "ping_report":true (an older server would
// refuse the number as an unknown command); until then, and before the first sample, plain "ping".
// The server side is server/player_status.hpp.
#include <algorithm>
#include <string>
#include <string_view>

namespace sixm::client {

class PingReport {
  public:
    /// A pong (the reply to a probe): remembers whether this server accepts reports.
    void pong(std::string_view text) {
        if (text.find("\"ping_report\":true") != std::string_view::npos) accepted_ = true;
    }
    [[nodiscard]] bool accepted() const { return accepted_; }
    /// The next probe: "ping" or "ping <smoothed ms>" (clamped to the server's 60000 ms limit).
    [[nodiscard]] std::string line(long smoothedMs) const {
        if (!accepted_ || smoothedMs < 0) return "ping";
        return "ping " + std::to_string(std::min(smoothedMs, 60000L));
    }

  private:
    bool accepted_ = false;
};

} // namespace sixm::client
