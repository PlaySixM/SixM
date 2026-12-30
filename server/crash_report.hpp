#pragma once
// Dedicated server crash reports. install(dir) arranges that a fatal fault leaves, in dir:
//   crash-<unix seconds>.txt  the signal or exception code, the server version and (Linux) a backtrace,
//                             or (Windows) the faulting module and offset;
//   crash-<unix seconds>.dmp  (Windows only) a stack-only minidump: no heap, so no player data.
// Nothing is uploaded. The operator attaches these to a support request.
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <string>

#ifdef _WIN32
#include <windows.h>
#include <dbghelp.h>
#else
#include <csignal>
#include <execinfo.h>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace sixm::crash {

inline char g_dir[1024];
inline char g_version[64];

#ifdef _WIN32
inline LONG WINAPI onException(EXCEPTION_POINTERS* info) {
    const auto stamp = static_cast<long long>(std::time(nullptr));
    char path[1200];
    std::snprintf(path, sizeof path, "%s\\crash-%lld.txt", g_dir, stamp);
    if (FILE* f = std::fopen(path, "wb")) {
        const void* at = info->ExceptionRecord->ExceptionAddress;
        HMODULE module{};
        char name[MAX_PATH] = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               static_cast<LPCSTR>(at), &module))
            GetModuleFileNameA(module, name, MAX_PATH);
        const char* base = std::strrchr(name, '\\');
        std::fprintf(f, "sixm-server %s crashed\nexception 0x%08lX at %s+0x%llX\n", g_version,
                     info->ExceptionRecord->ExceptionCode, base ? base + 1 : name,
                     static_cast<unsigned long long>(reinterpret_cast<const char*>(at) - reinterpret_cast<const char*>(module)));
        std::fclose(f);
    }
    // dbghelp is loaded only now, so a normal run never maps it.
    using WriteDump = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                    PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);
    if (HMODULE dbghelp = LoadLibraryW(L"dbghelp.dll")) {
        if (auto write = reinterpret_cast<WriteDump>(GetProcAddress(dbghelp, "MiniDumpWriteDump"))) {
            std::snprintf(path, sizeof path, "%s\\crash-%lld.dmp", g_dir, stamp);
            HANDLE file = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file != INVALID_HANDLE_VALUE) {
                MINIDUMP_EXCEPTION_INFORMATION e{GetCurrentThreadId(), info, FALSE};
                write(GetCurrentProcess(), GetCurrentProcessId(), file, MiniDumpNormal, &e, nullptr, nullptr);
                CloseHandle(file);
            }
        }
    }
    std::fprintf(stderr, "sixm-server crashed; report written to %s\n", g_dir);
    return EXCEPTION_CONTINUE_SEARCH;
}
#else
inline void writeText(int fd, const char* s) { if (::write(fd, s, std::strlen(s)) < 0) return; }
inline void onSignal(int sig) {
    // Only async-signal-safe calls from here on.
    char path[1200];
    std::snprintf(path, sizeof path, "%s/crash-%lld.txt", g_dir, static_cast<long long>(std::time(nullptr)));
    const int fd = ::open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd >= 0) {
        char head[160];
        std::snprintf(head, sizeof head, "sixm-server %s crashed\nsignal %d\nbacktrace:\n", g_version, sig);
        writeText(fd, head);
        void* frames[64];
        backtrace_symbols_fd(frames, backtrace(frames, 64), fd);
        ::close(fd);
    }
    writeText(2, "sixm-server crashed; report written to the data directory's crashes folder\n");
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}
#endif

// Call once, early in main. An empty dir disables the reports.
inline bool install(const std::filesystem::path& dir, const char* version) {
    if (dir.empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::string d = dir.string();
    if (ec || d.size() >= sizeof g_dir) return false;
    std::snprintf(g_dir, sizeof g_dir, "%s", d.c_str());
    std::snprintf(g_version, sizeof g_version, "%s", version);
#ifdef _WIN32
    SetUnhandledExceptionFilter(onException);
#else
    { void* warm[1]; backtrace(warm, 1); } // load libgcc now, not inside the handler
    for (int sig : {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT}) std::signal(sig, onSignal);
#endif
    return true;
}

}  // namespace sixm::crash
