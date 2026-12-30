#pragma once
// Its own header: shared/platform.hpp brings <windows.h>, whose macros (near, far) break server/gameplay.cpp.
#if !defined(_WIN32)
#include <csignal>
#include <pthread.h>
#endif

namespace sixm::platform {

/// For a thread that is still there when the process replaces itself (server/process_restart.hpp): it never takes a stop
/// signal, another thread does. Only the calling thread changes.
inline void leaveStopToOthers() {
#if !defined(_WIN32)
    sigset_t s;
    sigemptyset(&s);
    for (const int n : {SIGINT, SIGTERM, SIGHUP}) sigaddset(&s, n);
    pthread_sigmask(SIG_BLOCK, &s, nullptr);
#endif
}

}  // namespace sixm::platform
