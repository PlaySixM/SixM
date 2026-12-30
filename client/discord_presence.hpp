#pragma once
// Discord Rich Presence for SixM: "Playing on <server>", the player count and the time since joining.
//
// What Discord shows is SixM's own wording, built only from this connection's own session (client/session_status.hpp):
// the server's name and player count. A server can turn it off (gameplay.toml [presence] enabled = false), not write
// its own text; a page or a server script cannot reach it. A player turns it off with %LOCALAPPDATA%\SixM\presence.cfg
// ("enabled = false", the launcher's setting; read when the client starts) or --discord-presence 0.
// Without a Discord application id (CMake SIXM_DISCORD_APP_ID, or --discord-app) nothing is sent.
//
// The Discord connection (the discord-ipc-N named pipe, its 8-byte frame header, the handshake and SET_ACTIVITY) is
// adapted from VI-Presence by IkBrian (MIT licence: third_party/vi-presence/LICENSE, shipped in the package notices). Unlike the original, every text
// field is JSON-escaped and cut at a UTF-8 boundary, reads time out instead of blocking, a refused update is not sent
// again, and Discord's rate limit is respected (at most one update per 15 seconds; a change waits for the next slot).
#include "shared/service.hpp"
#include "shared/json.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#ifndef SIXM_DISCORD_APP_ID
#define SIXM_DISCORD_APP_ID ""  // SixM's own Discord application (CMakeLists.txt); empty: presence is off
#endif

namespace sixm::client::presence {

/// What the activity is built from: the session's own state and the server's [presence].
struct View {
    bool allowed = true;   ///< the server's [presence] enabled
    std::string link;      ///< client::linkName(): connecting ... connected, disconnected, failed
    std::string server;    ///< the server's name (session.loading / ui.profile)
    long players = -1, capacity = -1;
    long long startUnixMs = 0;  ///< when this session started (Discord shows the elapsed time)
};

/// The longest prefix of `text` of at most `limit` bytes that ends on a UTF-8 character boundary.
inline std::string utf8Prefix(std::string_view text, std::size_t limit) {
    if (text.size() <= limit) return std::string(text);
    std::size_t end = limit;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;  // not inside a character
    return std::string(text.substr(0, end));
}

/// Characters (UTF-8 code points) in `text`.
inline std::size_t utf8Length(std::string_view text) {
    std::size_t n = 0;
    for (const char c : text) n += (static_cast<unsigned char>(c) & 0xC0) != 0x80;
    return n;
}

/// Discord's text fields take 2 to 128 characters: a shorter value is replaced, a longer one cut (at 128 bytes, which
/// is never more than 128 characters).
inline std::string field(std::string_view text, std::string_view fallback) {
    std::string out = utf8Prefix(text, 128);
    return utf8Length(out) < 2 ? std::string(fallback) : out;
}

/// The activity object for SET_ACTIVITY, or "" when Discord should show nothing (the server turned presence off,
/// the session ended, or it has not started).
inline std::string activityJson(const View &v) {
    if (!v.allowed || v.link.empty() || v.link == "disconnected" || v.link == "failed") return {};
    const bool connected = v.link == "connected";
    const std::string details = v.server.empty() ? std::string("Playing SixM") : field("Playing on " + v.server, "Playing SixM");
    std::string state;
    if (v.link == "reconnecting") state = "Reconnecting";
    else if (!connected) state = "Joining";
    else if (v.players >= 0 && v.capacity > 0) state = std::to_string(v.players) + " of " + std::to_string(v.capacity) + " players";
    else state = "In game";
    std::string out = "{\"type\":0,\"details\":\"" + jsonEscape(details) + "\",\"state\":\"" + jsonEscape(state) + "\"";
    if (v.startUnixMs > 0) out += ",\"timestamps\":{\"start\":" + std::to_string(v.startUnixMs) + "}";
    out += ",\"assets\":{\"large_image\":\"sixm_logo\",\"large_text\":\"SixM\"}";
    if (sizeof SIXM_SERVICE_WEBSITE > 1) out += ",\"buttons\":[{\"label\":\"Get SixM\",\"url\":\"" SIXM_SERVICE_WEBSITE "\"}]";
    out += "}";
    return out;
}

/// A Discord application id: 17-20 digits.
inline bool validAppId(std::string_view id) {
    if (id.size() < 17 || id.size() > 20) return false;
    for (const char c : id)
        if (c < '0' || c > '9') return false;
    return true;
}

inline std::filesystem::path defaultSettingsFile() {
    if (const char *local = std::getenv("LOCALAPPDATA"); local && *local) return std::filesystem::path(local) / SIXM_SERVICE_FOLDER / "presence.cfg";
    return "presence.cfg";
}

/// The player's own choice: false only when the file says "enabled = false" (or 0 / off / no). Missing file: on.
inline bool playerAllows(const std::filesystem::path &file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return true;
    std::string line;
    while (std::getline(in, line)) {
        std::string compact;
        for (const char c : line)
            if (c != ' ' && c != '\t' && c != '\r' && c != '"') compact += static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
        if (compact.rfind("enabled=", 0) == 0) {
            const std::string v = compact.substr(8);
            return !(v == "false" || v == "0" || v == "off" || v == "no");
        }
    }
    return true;
}

/// Unix time in milliseconds.
inline long long unixMillis() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

/// Sends the wanted activity to the local Discord client from a background thread. set() never blocks the caller.
class DiscordPresence {
  public:
    /// `pipeBase`: the pipe names tried, with 0-9 appended (tests use their own; the real one is Discord's).
    explicit DiscordPresence(std::string appId, std::string pipeBase = "\\\\.\\pipe\\discord-ipc-")
        : appId_(std::move(appId)), pipeBase_(std::move(pipeBase)) {
#ifdef _WIN32
        if (validAppId(appId_)) worker_ = std::thread([this] { run(); });
#endif
    }
    ~DiscordPresence() {
        stop_ = true;
        if (!worker_.joinable()) return;
#ifdef _WIN32
        // A write to a Discord that stopped reading would block: after 300 ms (time for the final clear) cancel it
        // (reads already notice stop_).
        for (int i = 0; i < 30 && !done_; ++i) Sleep(10);
        for (int i = 0; i < 100 && !done_; ++i) {
            CancelSynchronousIo(worker_.native_handle());
            Sleep(10);
        }
#endif
        worker_.join();
    }
    DiscordPresence(const DiscordPresence &) = delete;
    DiscordPresence &operator=(const DiscordPresence &) = delete;

    [[nodiscard]] bool running() const { return worker_.joinable(); }
    /// Updates Discord answered with an error (not sent again until the activity changes).
    [[nodiscard]] int refused() const { return refused_; }
    /// The activity to show ("" clears it). Only the latest one is sent.
    void set(std::string activity) {
        std::lock_guard<std::mutex> lock(mutex_);
        wanted_ = std::move(activity);
    }

  private:
#ifdef _WIN32
    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    int nonce_ = 0;

    bool send(int op, const std::string &json) {
        std::string frame(8, '\0');
        const auto len = static_cast<std::int32_t>(json.size());
        std::memcpy(&frame[0], &op, 4);
        std::memcpy(&frame[4], &len, 4);
        frame += json;
        DWORD n = 0;
        return WriteFile(pipe_, frame.data(), static_cast<DWORD>(frame.size()), &n, nullptr) && n == frame.size();
    }
    /// Reads exactly `size` bytes, giving up when no data came for `patienceMs_` (or on stop). A busy Discord can take
    /// more than two seconds to answer the handshake; giving up then costs the player 30 seconds without a status.
    DWORD patienceMs_ = 10000;
    bool readExact(void *buf, DWORD size) {
        DWORD got = 0;
        for (auto quietSince = GetTickCount64(); got < size;) {
            DWORD avail = 0;
            if (!PeekNamedPipe(pipe_, nullptr, 0, nullptr, &avail, nullptr)) return false;
            if (!avail) {
                if (stop_ || GetTickCount64() - quietSince > patienceMs_) return false;
                Sleep(10);
                continue;
            }
            DWORD n = 0;
            if (!ReadFile(pipe_, static_cast<char *>(buf) + got, (std::min)(avail, size - got), &n, nullptr) || !n) return false;
            got += n;
            quietSince = GetTickCount64();
        }
        return true;
    }
    /// The next frame's opcode and body; false when the pipe broke or nothing came in time.
    bool frame(std::int32_t &op, std::string &body) {
        std::int32_t header[2]{};
        if (!readExact(header, 8) || header[1] < 0 || header[1] > (1 << 20)) return false;
        body.assign(static_cast<std::size_t>(header[1]), '\0');
        if (header[1] && !readExact(body.data(), static_cast<DWORD>(header[1]))) return false;
        op = header[0];
        return true;
    }
    /// The reply to the frame just sent: the first FRAME (opcode 1) that carries `nonce`, or the READY dispatch when
    /// `nonce` is empty (the handshake). A PING is answered and other frames skipped. "" when the pipe broke, Discord
    /// closed it (opcode 2) or no reply came.
    std::string receive(const std::string &nonce) {
        const std::string tag = "\"nonce\":\"" + nonce + "\"";
        for (int frames = 0; frames < 16; ++frames) {
            std::int32_t op = 0;
            std::string body;
            if (!frame(op, body) || op == 2) return {};
            if (op == 3) {  // PING: answer with PONG and keep waiting
                if (!send(4, body)) return {};
                continue;
            }
            if (op != 1) continue;
            if (nonce.empty() ? body.find("\"READY\"") != std::string::npos : body.find(tag) != std::string::npos) return body;
        }
        return {};
    }
    void disconnect() {
        if (pipe_ != INVALID_HANDLE_VALUE) CloseHandle(pipe_);
        pipe_ = INVALID_HANDLE_VALUE;
    }
    bool connect() {
        for (int i = 0; i < 10 && !stop_; ++i) {
            const std::string name = pipeBase_ + std::to_string(i);
            pipe_ = CreateFileA(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (pipe_ == INVALID_HANDLE_VALUE) continue;
            if (send(0, "{\"v\":1,\"client_id\":\"" + appId_ + "\"}") && !receive("").empty()) return true;
            disconnect();
        }
        return false;
    }
    enum class Reply { ok, refused, broken };
    /// Sends the activity. `refused`: Discord answered with an error (the text, an asset, a button); the connection is
    /// fine and the same activity would be refused again. `broken`: the pipe broke or no reply came.
    Reply setActivity(const std::string &activity) {
        const std::string nonce = std::to_string(++nonce_);
        std::string msg = "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":" + std::to_string(GetCurrentProcessId());
        if (!activity.empty()) msg += ",\"activity\":" + activity;
        msg += "},\"nonce\":\"" + nonce + "\"}";
        const std::string reply = send(1, msg) ? receive(nonce) : std::string();
        if (reply.empty()) return Reply::broken;
        return reply.find("\"evt\":\"ERROR\"") == std::string::npos ? Reply::ok : Reply::refused;
    }
    void run() {
        using clock = std::chrono::steady_clock;
        std::string sent = "\n";  // never a real activity, so the first one is always sent
        auto nextSend = clock::now(), nextConnect = clock::now();
        while (!stop_) {
            std::string wanted;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                wanted = wanted_;
            }
            const auto now = clock::now();
            if (wanted != sent && now >= nextSend) {
                if (pipe_ == INVALID_HANDLE_VALUE && now >= nextConnect && !connect()) nextConnect = now + std::chrono::seconds(30);
                if (pipe_ != INVALID_HANDLE_VALUE) {
                    const Reply r = setActivity(wanted);
                    if (r == Reply::broken) {
                        disconnect();  // Discord closed or restarted: connect again on the next try
                        nextConnect = now + std::chrono::seconds(5);
                    } else {
                        // Refused: not sent again until the wanted activity changes (a refusal would repeat), and
                        // counted for the log.
                        if (r == Reply::refused) ++refused_;
                        sent = wanted;
                        nextSend = now + std::chrono::seconds(15);
                    }
                }
            }
            Sleep(250);
        }
        if (pipe_ != INVALID_HANDLE_VALUE) {
            (void)setActivity("");  // clear what Discord shows when SixM closes
            disconnect();
        }
        done_ = true;
    }
#endif
    std::string appId_, pipeBase_;
    std::mutex mutex_;
    std::string wanted_;
    std::atomic<bool> stop_{false}, done_{false};
    std::atomic<int> refused_{0};
    std::thread worker_;
};

} // namespace sixm::client::presence
