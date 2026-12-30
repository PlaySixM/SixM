#pragma once
// sixm-compile as the client uses it: the program runs as a separate process, and the stock files it needs from the
// player's own game are kept in <cache>/built/. Used for a server's files (stream_stage.hpp) and SixM's own models
// (own_models.hpp). Whatever it builds holds parts of the player's game: it stays on this PC.
#include "shared/content_rules.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace sixm::client {

/// The version of what sixm-compile writes; part of every built file's cache key.
inline constexpr std::string_view compilerGeneration = "ztd-1";
inline constexpr std::string_view propGeneration = "prop-3";
/// The game names of SixM's own models start with this; no server may offer such a name.
inline constexpr std::string_view ownModelPrefix = "sixm_";

class StreamCompiler {
  public:
    StreamCompiler(std::filesystem::path cache, std::filesystem::path compiler, std::filesystem::path game)
        : cache_(std::move(cache)), compiler_(std::move(compiler)), game_(std::move(game)) {}

  protected:
    /// A path as UTF-8: path::string() throws on a folder name the PC's code page cannot write.
    static std::string utf8(const std::filesystem::path &p) {
        const auto u = p.generic_u8string();
        return std::string(u.begin(), u.end());
    }
    static std::string sha256File(const std::filesystem::path &p) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(p, ec) || std::filesystem::file_size(p, ec) > (256ull << 20)) return {};
        std::ifstream in(p, std::ios::binary);
        std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return in || in.eof() ? content::sha256Hex(data) : std::string();
    }

    // Runs sixm-compile with `args` (wide, so any folder name works); true when it exits 0 within `limitMs`. Its
    // output line goes to `out`.
    bool run(const std::vector<std::wstring> &args, std::string &out, unsigned long long limitMs = 120000) const {
#ifdef _WIN32
        std::wstring cmd = L"\"" + compiler_.wstring() + L"\"";
        for (const auto &a : args) cmd += L" \"" + a + L"\"";
        SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
        HANDLE readEnd = nullptr, writeEnd = nullptr;
        if (!CreatePipe(&readEnd, &writeEnd, &sa, 0)) return false;
        SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOW si{};
        si.cb = sizeof si;
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = writeEnd;
        si.hStdError = writeEnd;
        si.hStdInput = nullptr;
        PROCESS_INFORMATION pi{};
        std::vector<wchar_t> line(cmd.begin(), cmd.end());
        line.push_back(0);
        const BOOL started = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS,
                                            nullptr, nullptr, &si, &pi);
        CloseHandle(writeEnd);
        if (!started) {
            CloseHandle(readEnd);
            out = "sixm-compile could not be started";
            return false;
        }
        // Read what it prints while it runs; a run past its time is ended (a stuck tool never holds the client).
        char buf[4096];
        DWORD waited = WAIT_TIMEOUT;
        const ULONGLONG deadline = GetTickCount64() + limitMs;
        for (;;) {
            DWORD avail = 0, n = 0;
            while (PeekNamedPipe(readEnd, nullptr, 0, nullptr, &avail, nullptr) && avail &&
                   ReadFile(readEnd, buf, std::min<DWORD>(avail, sizeof buf), &n, nullptr) && n)
                if (out.size() < 65536) out.append(buf, n);
            if (waited == WAIT_OBJECT_0) break;
            waited = WaitForSingleObject(pi.hProcess, 50);
            if (waited != WAIT_OBJECT_0 && GetTickCount64() > deadline) break;
        }
        CloseHandle(readEnd);
        DWORD code = 1;
        if (waited != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 1), WaitForSingleObject(pi.hProcess, 5000);
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
        return waited == WAIT_OBJECT_0 && code == 0;
#else
        (void)args, (void)limitMs;
        out = "game files are built on Windows only";
        return false;
#endif
    }

    // A donor body from the player's game, kept in <cache>/built/donor-<key>.bin with its row words in .words.
    bool donor(const std::string &path, std::filesystem::path &file, std::string &words, std::string &why, unsigned long long limitMs = 120000) const {
        std::error_code ec;
        const auto exe = game_ / "game_scarlett_master.exe";
        const auto exeTime = std::filesystem::last_write_time(exe, ec);
        if (ec) {
            why = "the game folder has no game_scarlett_master.exe";
            return false;
        }
        const auto key = content::sha256Hex(path + "\n" + utf8(game_) + "\n" +
                                            std::to_string(exeTime.time_since_epoch().count()) + "\n" +
                                            std::to_string(std::filesystem::file_size(exe, ec)));
        file = cache_ / "built" / ("donor-" + key + ".bin");
        const auto wordsFile = std::filesystem::path(file).concat(".words");
        if (std::filesystem::exists(file, ec) && std::filesystem::exists(wordsFile, ec)) {
            std::string hash;
            if ((std::ifstream(wordsFile) >> words >> hash) && content::validHash(hash) &&
                content::sha256Hex(words + "\n" + sha256File(file)) == hash) return true;
        }
        std::filesystem::create_directories(file.parent_path(), ec);
        std::string out;
        auto wide = [](const std::string &ascii) { return std::wstring(ascii.begin(), ascii.end()); };
        if (!run({L"donor", L"--game", game_.wstring(), L"--path", wide(path), L"--out", file.wstring()}, out, limitMs) || out.rfind("ok ", 0) != 0) {
            why = "the donor could not be read from the game: " + out.substr(0, 200);
            return false;
        }
        words = out.substr(out.rfind(' ') + 1);
        std::ofstream(wordsFile) << words << "\n" << content::sha256Hex(words + "\n" + sha256File(file)) << "\n";
        return true;
    }

    std::filesystem::path cache_, compiler_, game_;
};

} // namespace sixm::client
