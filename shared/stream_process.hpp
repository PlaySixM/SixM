#pragma once
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "shared/service.hpp"
#include <windows.h>
#include <filesystem>
#include <string>

namespace sixm::stream {
// PID reuse must never make a new game claim a previous game's session list.
// Both sides read the same process creation FILETIME, even across launcher restarts.
/// The folder both sides use, <launcher's %LOCALAPPDATA%>\SixM\Launcher\stream. The game does not have the launcher's
/// LOCALAPPDATA: Start-VisibleGame.ps1 gives it SixM's own profile folder there, and names the real one in SIXM_STREAM_DIR.
inline std::filesystem::path streamRoot() {
    wchar_t text[32768]{};
    DWORD n = GetEnvironmentVariableW(L"SIXM_STREAM_DIR", text, 32768);
    if (n && n < 32768) return text;
    n = GetEnvironmentVariableW(L"LOCALAPPDATA", text, 32768);
    if (!n || n >= 32768) return {};
    return std::filesystem::path(text) / SIXM_SERVICE_FOLDER / L"Launcher" / L"stream";
}
inline std::filesystem::path processFolder(DWORD pid) {
    const auto root = streamRoot();
    if (!pid || root.empty()) return {};
    const bool self = pid == GetCurrentProcessId();
    HANDLE process = self ? GetCurrentProcess() : OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    FILETIME created{}, exited{}, kernel{}, user{};
    const bool ok = GetProcessTimes(process, &created, &exited, &kernel, &user) != FALSE;
    if (!self) CloseHandle(process);
    if (!ok) return {};
    const auto start = (static_cast<unsigned long long>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
    return root / (std::to_wstring(pid) + L"-" + std::to_wstring(start));
}
} // namespace sixm::stream
#endif
