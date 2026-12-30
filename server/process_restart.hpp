#pragma once
// "restart schedule <delay>" (server#13): the server process starts over, as a stop and a start would.
// Before, MSix stopped and started the resources inside the process, all of them, so a roleplay server came back
// with the freeroam resources too. Linux: the process replaces itself (same process id, standard input and service),
// so systemd, Docker and Pterodactyl need no setting. Windows: start.ps1 names an exit status in SIXM_RESTART_EXIT and
// starts the server again when it sees it. Anything else (sixm-server.exe started directly): the resources restart
// inside the process, with the same start list as at the start (scheduledRestart in gameplay.cpp).
#include <cstdlib>
#include <optional>
#include <string>
#if !defined(_WIN32)
#include <csignal>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <vector>
#endif

namespace sixm::restart {

/// The exit status that asks the start script for a new server, from SIXM_RESTART_EXIT (1-255).
inline std::optional<int> exitStatus() {
    const char *v = std::getenv("SIXM_RESTART_EXIT");
    if (!v || !*v) return std::nullopt;
    char *end = nullptr;
    const long n = std::strtol(v, &end, 10);
    if (*end || n < 1 || n > 255) return std::nullopt;
    return static_cast<int>(n);
}

/// Whether this process can start over.
inline bool available() {
#if defined(_WIN32)
    return exitStatus().has_value();
#else
    return true;
#endif
}

#if !defined(_WIN32)
/// A stop from here on is not lost, everything is closed already: it waits in this thread and stays pending in the new
/// server, whose platform::onStop lets it in. That holds only while no other thread takes it: exec ends such a thread, and
/// the signal with it. The console reader is the one thread left here, and it takes none (platform::leaveStopToOthers).
/// Should there ever be another, the process ends at once. Look at the stop flag after this call: it holds what came before.
inline void holdSignals() {
    struct sigaction sa{};
    sa.sa_handler = [](int) { _exit(0); };
    sigemptyset(&sa.sa_mask);
    for (const int n : {SIGINT, SIGTERM, SIGHUP}) sigaction(n, &sa, nullptr);
    sigset_t s;
    sigemptyset(&s);
    for (const int n : {SIGINT, SIGTERM, SIGHUP}) sigaddset(&s, n);
    sigprocmask(SIG_BLOCK, &s, nullptr);
}

/// Replaces this process with a new server (the same arguments). Call it when everything is closed. Returns only when
/// the system refused. The program comes from its path, so an update that replaced the file is what starts.
inline void replaceProcess(char **argv) {
    // Nothing but standard input, output and error may reach the new server: an open port would block its own.
    std::vector<int> open;
    if (DIR *d = opendir("/proc/self/fd")) {
        while (const dirent *e = readdir(d))
            if (const int fd = std::atoi(e->d_name); fd > 2) open.push_back(fd);
        closedir(d);
    }
    for (const int fd : open)
        if (const int flags = fcntl(fd, F_GETFD); flags >= 0) fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
    if (std::strchr(argv[0], '/')) execv(argv[0], argv);
    execv("/proc/self/exe", argv);
}
#endif

} // namespace sixm::restart
