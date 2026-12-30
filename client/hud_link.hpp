#pragma once
// SixM Online: what the game-side panel, session card and key hint show (shared/presentation_record.hpp Hud), built
// from this connection's own session status, its measured round trip and the key bindings in effect. The Larp
// adapter publishes it with the presentation record (gameHud); adapters/larp/native_hud.hpp draws it.
#include "client/rtt.hpp"
#include "client/session_status.hpp"
#include "shared/hud_words.hpp"
#include "shared/key_bindings.hpp"
#include "shared/presentation_record.hpp"

#include <msix/runtime/sdk/json.hpp>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#ifdef _WIN32
#include <windows.h>
#endif

namespace sixm::client {

/// This SixM release ("0.2.35"): launcherVersion in freeroam-version.json beside this client or one folder up (the
/// package writes it). Empty for a development build.
inline std::string releaseVersion() {
    std::filesystem::path self;
#ifdef _WIN32
    wchar_t path[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, path, MAX_PATH)) self = std::filesystem::path(path).parent_path();
#endif
    for (const auto &dir : {self, self.parent_path()}) {
        std::ifstream in(dir / "freeroam-version.json", std::ios::binary);
        if (!in) continue;
        std::stringstream text;
        text << in.rdbuf();
        namespace json = msix::rt::json;
        json::Value v;
        json::ParseError err;
        if (!json::parse(text.str(), v, err) || !v.is_object()) continue;
        const auto *version = v.find("launcherVersion");
        if (version && version->is_string() && !version->string().empty() && version->string().size() < 24) return version->string();
    }
    return {};
}

class HudLink {
  public:
    /// r3 review fix 5: what the card says while a connected session hears nothing from the server (troubled).
    static constexpr const char *troubleText = "Connection problem, reconnecting...";
    static constexpr Id stuckMs = 45000;  ///< entering the world for this long: say what may hold it up
    /// Call each loop pass. Returns the Hud block for `now`; `hintAt` is set the first time the player is in.
    /// `troubled` (Session::linkTroubled): connected, but nothing heard for a few seconds: the card shows "reconnecting"
    /// until the server is heard again. Only the drawing changes: the session's own state stays connected.
    PresentationRecord::Hud make(const SessionStatus &status, const RttTracker &rtt, Id now, const keys::Bindings &keys,
                                 bool troubled = false) {
        PresentationRecord::Hud h{};
        h.link = static_cast<std::uint8_t>(static_cast<int>(status.state()) + 1);
        const bool problem = troubled && status.state() == Link::connected;
        if (problem) h.link = static_cast<std::uint8_t>(static_cast<int>(Link::reconnecting) + 1);
        if (status.state() == Link::connected) {
            wasConnected_ = true;
            if (!hintAt_) hintAt_ = now ? now : 1;
        }
        h.wasConnected = wasConnected_ ? 1 : 0;
        // The way in stands still while the game is in a story mission or a long cutscene (a new game's first mission): the
        // join then ends after some minutes without a word in the game. Say what helps once it takes unusually long.
        const bool entering = !wasConnected_ && (status.state() == Link::synchronising_world || status.state() == Link::spawning);
        if (!entering) enteringSince_ = 0;
        else if (!enteringSince_) enteringSince_ = now ? now : 1;
        const bool stuck = entering && now >= enteringSince_ + stuckMs && status.message().empty();
        const std::string rs = status.ended() ? "unavailable" : rtt.state(now);
        h.pingState = rs == "live" ? 1 : rs == "stale" ? 2 : 0;
        h.pingMs = h.pingState ? static_cast<std::int32_t>(rtt.smoothedMs()) : -1;
        h.players = static_cast<std::int32_t>(status.players());
        h.capacity = static_cast<std::int32_t>(status.capacity());
        h.chatKey = keys.chat;
        h.playersKey = keys.players;
        h.hintAt = hintAt_;
        copy(h.server, sizeof(h.server), status.server());
        copy(h.message, sizeof(h.message), problem ? std::string(troubleText) : stuck ? std::string(words::table[words::linkFreeRoam].english) : status.message());
        return h;
    }
    /// UTF-8 text into a fixed field, cut between characters, always terminated.
    static void copy(char *dst, std::size_t size, const std::string &src) {
        std::size_t n = src.size();
        if (n >= size) {
            n = size - 1;
            while (n > 0 && (static_cast<unsigned char>(src[n]) & 0xC0) == 0x80) --n;
        }
        std::memcpy(dst, src.data(), n);
        std::memset(dst + n, 0, size - n);
    }
    [[nodiscard]] bool wasConnected() const { return wasConnected_; }

  private:
    bool wasConnected_{};
    Id enteringSince_{};
    Id hintAt_{};
};

}  // namespace sixm::client
