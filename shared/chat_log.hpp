#pragma once
// SixM Online lobby chat log on the player's PC (0.2.41).
//
// One file a day, %LOCALAPPDATA%\SixM\logs\chat-YYYY-MM-DD.log (local date), UTF-8, one line per message:
//   2026-12-15 21:04:05 [MOD] Ana: hello
//   2026-12-15 21:04:09 SERVER (notice): Restart in 5 minutes
//   2026-12-15 21:04:12 SixM (reply): /help: ...
// Text is cleaned first (chat_history.hpp cleanChatText: no control characters, so one message is one line). A day's
// file stops at `maxBytes` with one closing line; only the newest `keepFiles` days are kept. Lines the server sent from
// before you joined are not logged (a reconnect would log them twice). Nothing here reaches the server.
// Plain std; unit-tested in chat-tests.
#include "shared/service.hpp"
#include "shared/chat_history.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

namespace sixm::chat {

/// "HOST", "ADMIN", "DEV", "MOD", "STAFF": the tag the chat page shows for an operator role; "" for none.
inline const char *roleTag(std::string_view role) {
    if (role == "owner") return "HOST";
    if (role == "admin") return "ADMIN";
    if (role == "developer") return "DEV";
    if (role == "moderator") return "MOD";
    if (role == "viewer") return "STAFF";
    return "";
}

/// One log line (with its newline) for `line`, stamped with the local time `t`.
inline std::string chatLogLine(const ChatLine &line, const std::tm &t) {
    char stamp[32];
    std::snprintf(stamp, sizeof stamp, "%04d-%02d-%02d %02d:%02d:%02d ", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour,
                  t.tm_min, t.tm_sec);
    std::string out = stamp;
    if (const char *tag = roleTag(line.role); *tag) out += std::string("[") + tag + "] ";
    std::string from = cleanChatText(line.from, 64);
    if (from.empty()) from = line.kind.empty() ? "A player" : "SixM";
    out += from;
    if (!line.kind.empty()) out += " (" + line.kind + ")";
    out += ": " + cleanChatText(line.text, 1000) + "\n";
    return out;
}

/// "chat-2026-12-15.log"
inline std::string chatLogFileName(const std::tm &t) {
    char name[32];
    std::snprintf(name, sizeof name, "chat-%04d-%02d-%02d.log", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
    return name;
}

/// The default folder: %LOCALAPPDATA%\SixM\logs (beside voice.cfg and keys.cfg); "logs" when it is unknown.
inline std::filesystem::path defaultChatLogDir() {
#ifdef _WIN32
    char *local = nullptr;
    std::size_t n = 0;
    std::filesystem::path dir = "logs";
    if (_dupenv_s(&local, &n, "LOCALAPPDATA") == 0 && local && *local) dir = std::filesystem::path(local) / SIXM_SERVICE_FOLDER / "logs";
    std::free(local);
    return dir;
#else
    if (const char *local = std::getenv("LOCALAPPDATA"); local && *local) return std::filesystem::path(local) / SIXM_SERVICE_FOLDER / "logs";
    return "logs";
#endif
}

class ChatLog {
  public:
    static constexpr std::uintmax_t defaultMaxBytes = 4u << 20;  ///< per day
    static constexpr std::size_t defaultKeepFiles = 14;          ///< days

    explicit ChatLog(std::filesystem::path dir, std::uintmax_t maxBytes = defaultMaxBytes, std::size_t keepFiles = defaultKeepFiles)
        : dir_(std::move(dir)), maxBytes_(maxBytes), keepFiles_(std::max<std::size_t>(1, keepFiles)) {}

    const std::filesystem::path &dir() const { return dir_; }
    /// The file written last ("" before the first line).
    const std::filesystem::path &file() const { return file_; }

    /// Appends `line` stamped with local time `t`; false when it was not written (an earlier line, the day's file is
    /// full, or the folder cannot be written: the chat itself goes on).
    bool write(const ChatLine &line, const std::tm &t) {
        if (line.earlier) return false;
        const auto path = dir_ / chatLogFileName(t);
        std::error_code ec;
        if (path != file_) {  // the first line, or a new day: open that day's file and drop old days
            std::filesystem::create_directories(dir_, ec);
            file_ = path;
            full_ = false;
            prune();
        }
        if (full_) return false;
        const std::string text = chatLogLine(line, t);
        const auto size = std::filesystem::exists(path, ec) ? std::filesystem::file_size(path, ec) : 0;
        std::ofstream out(path, std::ios::binary | std::ios::app);
        if (!out) return false;
        if (!ec && size + text.size() > maxBytes_) {
            full_ = true;
            out << "-- chat log full for today (" << (maxBytes_ >> 10) << " KiB): later messages are not logged --\n";
            return false;
        }
        out << text;
        return bool(out);
    }

  private:
    // Keeps the newest keepFiles_ chat-YYYY-MM-DD.log files (the names sort by date); other files are never touched.
    void prune() {
        std::error_code ec;
        std::vector<std::filesystem::path> logs;
        for (const auto &e : std::filesystem::directory_iterator(dir_, ec)) {
            // wstring: string() throws for a name the code page can't represent (a stranger's file in the logs folder).
            const auto name = e.path().filename().wstring();
            if (name.size() == 19 && name.rfind(L"chat-", 0) == 0 && name.compare(name.size() - 4, 4, L".log") == 0 && e.is_regular_file(ec))
                logs.push_back(e.path());
        }
        if (std::find(logs.begin(), logs.end(), file_) == logs.end()) logs.push_back(file_);  // today's, about to be made
        if (logs.size() <= keepFiles_) return;
        std::sort(logs.begin(), logs.end());
        for (std::size_t i = 0; i + keepFiles_ < logs.size(); ++i)
            if (logs[i] != file_) std::filesystem::remove(logs[i], ec);
    }

    std::filesystem::path dir_, file_;
    std::uintmax_t maxBytes_;
    std::size_t keepFiles_;
    bool full_{};
};

}  // namespace sixm::chat
