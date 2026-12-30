#pragma once
// The few socket calls that differ between Winsock and POSIX (Linux). Everything else
// (socket, bind, listen, accept, connect, recv, send, select, getaddrinfo) is the same.
#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
namespace sixm::sock {
inline int lastError() { return WSAGetLastError(); }
inline bool wouldBlock(int e) { return e == WSAEWOULDBLOCK; }
inline bool connectPending(int e) { return e == WSAEWOULDBLOCK; }
inline bool connectionLost(int e) { return e == WSAECONNRESET || e == WSAECONNABORTED; }
inline int close(SOCKET s) { return closesocket(s); }
inline bool setNonBlocking(SOCKET s, bool on) {
    u_long v = on ? 1 : 0;
    return ioctlsocket(s, FIONBIO, &v) == 0;
}
inline void setTimeouts(SOCKET s, unsigned ms) {
    DWORD t = ms;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&t), sizeof t);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char *>(&t), sizeof t);
}
/// Windows: default bind behaviour, unchanged from A009.
inline void prepareListener(SOCKET) {}
/// Highest descriptor + 1 for select() (ignored by Winsock).
inline int nfds(SOCKET) { return 0; }
constexpr int sendFlags = 0;
struct Init {
    Init() {
        WSADATA data{};
        ok = WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }
    ~Init() {
        if (ok)
            WSACleanup();
    }
    bool ok{};
};
} // namespace sixm::sock
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
using SOCKET = int;
constexpr SOCKET INVALID_SOCKET = -1;
using u_short = unsigned short;
constexpr int SD_SEND = SHUT_WR;
constexpr int SD_BOTH = SHUT_RDWR;
namespace sixm::sock {
inline int lastError() { return errno; }
inline bool wouldBlock(int e) { return e == EWOULDBLOCK || e == EAGAIN || e == EINTR; }
inline bool connectPending(int e) { return e == EINPROGRESS || e == EINTR; }
inline bool connectionLost(int e) { return e == ECONNRESET || e == ECONNABORTED || e == EPIPE; }
inline int close(SOCKET s) { return ::close(s); }
inline bool setNonBlocking(SOCKET s, bool on) {
    const int flags = fcntl(s, F_GETFL, 0);
    return flags >= 0 && fcntl(s, F_SETFL, on ? flags | O_NONBLOCK : flags & ~O_NONBLOCK) == 0;
}
inline void setTimeouts(SOCKET s, unsigned ms) {
    timeval t{static_cast<time_t>(ms / 1000), static_cast<suseconds_t>((ms % 1000) * 1000)};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof t);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof t);
}
/// Linux: SO_REUSEADDR lets a restarted server bind while old connections are in
/// TIME_WAIT. Unlike on Windows it never allows a second listener on the same port.
inline void prepareListener(SOCKET s) {
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
}
inline int nfds(SOCKET s) { return s + 1; }
/// A peer that closed must not raise SIGPIPE.
constexpr int sendFlags = MSG_NOSIGNAL;
struct Init {
    bool ok{true};
};
} // namespace sixm::sock
#endif
