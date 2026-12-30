#pragma once
// Process-level differences between Windows and Linux: stop signals, timer resolution
// and memory statistics. Header-only, so every SixM program can use it.
#include <atomic>
#include <cstdint>
#include <optional>
#if defined(_WIN32)
#include <windows.h>
#include <psapi.h>
#include <timeapi.h>
#pragma comment(lib, "winmm.lib")
#else
#include <csignal>
#include <fstream>
#include <string>
#include <unistd.h>
#endif

namespace sixm::platform {

inline bool stdinIsTerminal() {
#if defined(_WIN32)
    DWORD mode{};
    return GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &mode) != 0;
#else
    return isatty(STDIN_FILENO) != 0;
#endif
}

namespace detail {
inline std::atomic_bool *&stopFlag() {
    static std::atomic_bool *flag = nullptr;
    return flag;
}
#if defined(_WIN32)
inline BOOL WINAPI onConsole(DWORD) {
    if (auto *f = stopFlag())
        *f = true;
    return TRUE;
}
#else
inline void onSignal(int) {
    if (auto *f = stopFlag())
        *f = true; // lock-free atomic store: async-signal-safe
}
#endif
} // namespace detail

/// Sets `flag` on Ctrl+C, Ctrl+Break and console close (Windows) or on SIGINT, SIGTERM and
/// SIGHUP (Linux: systemd stop, kill, a closed SSH session). Linux also ignores SIGPIPE.
inline void onStop(std::atomic_bool &flag) {
    detail::stopFlag() = &flag;
#if defined(_WIN32)
    SetConsoleCtrlHandler(detail::onConsole, TRUE);
#else
    struct sigaction sa{};
    sa.sa_handler = detail::onSignal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
    sigaction(SIGHUP, &sa, nullptr);
    std::signal(SIGPIPE, SIG_IGN);
    sigset_t held;  // held by a server that replaced itself with this one (server/process_restart.hpp)
    sigemptyset(&held);
    for (const int n : {SIGINT, SIGTERM, SIGHUP}) sigaddset(&held, n);
    sigprocmask(SIG_UNBLOCK, &held, nullptr);
#endif
}

/// 1 ms sleep granularity for the 1 ms poll loops. Windows defaults to 15.6 ms; Linux
/// already sleeps with high resolution.
inline void fineTimer() {
#if defined(_WIN32)
    timeBeginPeriod(1);
#endif
}

/// 0.2.41.1, the dedicated server: Windows 11 may throttle a process without a visible window (a hosted server started
/// hidden): its timer requests are ignored and it runs on efficiency cores, so 1 ms sleeps took tens of milliseconds
/// and ticks went out late. The server opts out. Linux: nothing to do.
inline void keepForegroundTiming() {
#if defined(_WIN32) && defined(PROCESS_POWER_THROTTLING_CURRENT_VERSION)
    PROCESS_POWER_THROTTLING_STATE state{};
    state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
#if defined(PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION)
    state.ControlMask |= PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
#endif
    state.StateMask = 0;  // controlled and off: never throttled
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof state);
#endif
}

/// Resident memory of this process.
inline std::optional<std::uint64_t> workingSetBytes() {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS memory{};
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof memory))
        return memory.WorkingSetSize;
    return std::nullopt;
#else
    std::ifstream in("/proc/self/statm");
    std::uint64_t size = 0, resident = 0;
    if (in >> size >> resident)
        return resident * static_cast<std::uint64_t>(sysconf(_SC_PAGESIZE));
    return std::nullopt;
#endif
}

} // namespace sixm::platform
