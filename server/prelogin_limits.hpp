#pragma once
// 0.2.43 r3 review (finding 3): connections before login are cheap to hold. hello, accept and ack are unauthenticated and
// a client that said hello may load for minutes before it signs in, so a few sockets could hold the join table.
// Owner's rule: never drop a real slow client; only limit clearly abusive volume. So:
//   * per address: at most maxPerAddress connections that have not signed in (a household or a LAN party stays well
//     under it); one more from the same address is closed at once (the newest of that address, never anyone else's);
//     loopback and unknown addresses (a local proxy, the MSix transport) are not limited unless asked (tests);
//   * silent sockets (no hello yet) beyond the global limit: the newest from the address that holds the most of them
//     goes first; with one each, the oldest that stayed silent past staleSilentMs (a real client says hello within
//     seconds: client::EarlyPump); only then the newest. Before, the oldest went, which could be a real joiner.
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace sixm::prelogin {

struct Limits {
    unsigned maxPerAddress = 8;          ///< --max-prelogin-per-ip (0: no limit)
    bool limitLoopback = false;          ///< --prelogin-limit-loopback (tests)
    unsigned maxSilent = 16;             ///< --max-hello-waiting
    std::uint64_t staleSilentMs = 30000; ///< a silent socket older than this is no real joiner mid-handshake
};

/// One connection as the limits see it (in accept order: older first).
struct Conn {
    std::string address;      ///< the peer's IP ("" unknown)
    bool silent = false;      ///< no hello yet
    bool beforeLogin = false; ///< silent, in the handshake, or joined and not signed in yet
    std::uint64_t since = 0;  ///< accepted at (ms)
};

inline bool isLoopback(const std::string &a) {
    return a == "::1" || a.rfind("127.", 0) == 0 || a.rfind("::ffff:127.", 0) == 0;
}
/// Whether an address is counted per address at all.
inline bool limited(const Limits &l, const std::string &a) {
    return l.maxPerAddress && !a.empty() && (l.limitLoopback || !isLoopback(a));
}

/// The newest connection (the last of `conns`) just arrived: whether it goes at once, because its address already holds
/// maxPerAddress connections before login (it counts itself).
inline bool overAddressLimit(const Limits &l, const std::vector<Conn> &conns) {
    if (conns.empty()) return false;
    const auto &newest = conns.back();
    if (!newest.beforeLogin || !limited(l, newest.address)) return false;
    unsigned n = 0;
    for (const auto &c : conns) n += c.beforeLogin && c.address == newest.address;
    return n > l.maxPerAddress;
}

/// Silent sockets beyond maxSilent: the indexes in `conns` to close, in the order chosen (see the file comment).
inline std::vector<std::size_t> silentToClose(const Limits &l, const std::vector<Conn> &conns, std::uint64_t now) {
    std::vector<std::size_t> silent;
    for (std::size_t i = 0; i < conns.size(); ++i)
        if (conns[i].silent) silent.push_back(i);
    std::vector<std::size_t> out;
    while (silent.size() > l.maxSilent) {
        // The address holding the most silent sockets (unknown addresses each count alone).
        std::map<std::string, unsigned> per;
        for (const auto i : silent)
            if (!conns[i].address.empty()) ++per[conns[i].address];
        std::string worst;
        unsigned most = 1;
        for (const auto &[a, n] : per)
            if (n > most) most = n, worst = a;
        std::optional<std::size_t> pick;  // position in `silent`
        if (!worst.empty()) {
            for (std::size_t k = silent.size(); k-- > 0;)
                if (conns[silent[k]].address == worst) { pick = k; break; }  // its newest
        } else if (now - std::min(now, conns[silent.front()].since) >= l.staleSilentMs) {
            pick = 0;  // the oldest, silent for long: no real client
        } else {
            pick = silent.size() - 1;  // the newest
        }
        out.push_back(silent[*pick]);
        silent.erase(silent.begin() + std::ptrdiff_t(*pick));
    }
    return out;
}

}  // namespace sixm::prelogin
