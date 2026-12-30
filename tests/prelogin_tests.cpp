// 0.2.43 r3 review (finding 3): limits on connections before login (server/prelogin_limits.hpp).
#include "server/held_inputs.hpp"
#include "server/prelogin_limits.hpp"
#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace sixm::prelogin;

namespace {
void check(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}
Conn silent(const std::string &a, std::uint64_t since) { return {a, true, true, since}; }
Conn handshake(const std::string &a, std::uint64_t since) { return {a, false, true, since}; }
Conn playing(const std::string &a, std::uint64_t since) { return {a, false, false, since}; }
bool has(const std::vector<std::size_t> &v, std::size_t i) { return std::find(v.begin(), v.end(), i) != v.end(); }

void addressLimit() {
    Limits l;
    check(l.maxPerAddress == 8, "8 per address by default");
    std::vector<Conn> c;
    for (int i = 0; i < 8; ++i) {
        c.push_back(i % 2 ? handshake("203.0.113.5", i) : silent("203.0.113.5", i));
        check(!overAddressLimit(l, c), "up to 8 before login from one address");
    }
    c.push_back(silent("203.0.113.5", 9));
    check(overAddressLimit(l, c), "the 9th from the same address goes (the newest, nobody else)");
    c.back() = silent("198.51.100.7", 9);
    check(!overAddressLimit(l, c), "another address is not affected");
    // Signed-in players from the address do not count: a household of ten playing, and one more joining.
    std::vector<Conn> home;
    for (int i = 0; i < 10; ++i) home.push_back(playing("203.0.113.9", i));
    home.push_back(handshake("203.0.113.9", 10));
    check(!overAddressLimit(l, home), "players already in do not count");
    // A connection that is in (the newest a player) is never refused by the limit.
    std::vector<Conn> nine(9, silent("203.0.113.5", 0));
    nine.back() = playing("203.0.113.5", 1);
    check(!overAddressLimit(l, nine), "only a connection before login is refused");
    // Loopback (a local proxy) and unknown addresses are not limited unless asked.
    std::vector<Conn> local(20, silent("127.0.0.1", 0));
    check(!overAddressLimit(l, local), "loopback is not limited by default");
    std::vector<Conn> unknown(20, silent("", 0));
    check(!overAddressLimit(l, unknown), "unknown addresses are not limited");
    Limits tests = l;
    tests.limitLoopback = true;
    check(overAddressLimit(tests, local), "--prelogin-limit-loopback: loopback is limited too");
    Limits off = l;
    off.maxPerAddress = 0;
    check(!overAddressLimit(off, std::vector<Conn>(20, silent("203.0.113.5", 0))), "0: no limit");
    check(isLoopback("127.0.0.1") && isLoopback("::1") && isLoopback("127.9.9.9") && !isLoopback("10.0.0.1"), "loopback");
}

void silentEviction() {
    Limits l;
    l.maxSilent = 4;
    // The review's case: a real joiner (oldest, still silent for a moment) and silent sockets from one address after it.
    std::vector<Conn> c{silent("198.51.100.1", 1000)};
    for (int i = 0; i < 6; ++i) c.push_back(silent("203.0.113.5", 1100 + i));
    auto out = silentToClose(l, c, 1200);
    check(out.size() == 3, "three beyond the limit of four");
    check(!has(out, 0), "the real joiner (another address) stays");
    check(has(out, 6) && has(out, 5) && has(out, 4), "the flooding address's newest go");
    // Connections in the handshake or playing are never evicted by the silent rule.
    std::vector<Conn> mixed{handshake("203.0.113.5", 0), playing("203.0.113.5", 0)};
    for (int i = 0; i < 6; ++i) mixed.push_back(silent("203.0.113.5", 10 + i));
    out = silentToClose(l, mixed, 100);
    check(out.size() == 2 && !has(out, 0) && !has(out, 1), "only silent sockets go");
    // One each (many addresses): the oldest silent for long first; a fresh one never before it.
    std::vector<Conn> spread;
    for (int i = 0; i < 5; ++i) spread.push_back(silent("192.0.2." + std::to_string(i), 1000 + std::uint64_t(i) * 1000));
    out = silentToClose(l, spread, 1000 + 40000);
    check(out.size() == 1 && out[0] == 0, "silent 40 s: the oldest goes (no real client is silent that long)");
    out = silentToClose(l, spread, 1000 + 5000);
    check(out.size() == 1 && out[0] == 4, "all silent for seconds only: the newest goes, never a joiner mid-handshake");
    // Unknown addresses count alone (the MSix transport), not as one address.
    std::vector<Conn> anon(6, silent("", 1000));
    out = silentToClose(l, anon, 2000);
    check(out.size() == 2 && out[0] == 5 && out[1] == 4, "unknown addresses: the newest");
    // Under the limit: nobody.
    check(silentToClose(l, std::vector<Conn>(4, silent("203.0.113.5", 0)), 100000).empty(), "four of four: nobody goes");
}
/// Inputs of a player who is not ready (server/held_inputs.hpp): `perSecond` for `seconds`; when it was called a flood (ms, 0 never).
std::uint64_t floodAt(sixm::HeldInputs &h, std::uint64_t start, unsigned perSecond, unsigned seconds) {
    for (std::uint64_t i = 0; i < std::uint64_t(perSecond) * seconds; ++i)
        if (h.flooding(start + i * 1000 / perSecond)) return i * 1000 / perSecond + 1;
    return 0;
}
void heldInputs() {
    const std::uint64_t t = 1000000;
    sixm::HeldInputs h;
    check(!floodAt(h, t, 50, 900), "a client loading for 15 minutes, a car's samples included");
    for (int i = 0; i < 3000; ++i) check(!h.flooding(t + 900000), "60 s of inputs in one go");
    check(!floodAt(h, t + 901000, 50, 60), "and it goes on as before");
    sixm::HeldInputs slow;
    check(!floodAt(slow, t, 700, 5), "a long stall that a slow line pays out over 5 s");
    sixm::HeldInputs hiccups;  // a line that stalls again and again: every burst is a full one, never ten in a row
    for (int n = 0; n < 100; ++n) check(!floodAt(hiccups, t + n * 6000, 900, 3), "stall after stall");
    sixm::HeldInputs flood;
    const auto at = floodAt(flood, t, 1000, 60);
    check(at > 9000 && at < 12000, "a flood without end closes after about ten seconds");
}
}  // namespace

int main(int argc, char **argv) try {
    if (argc != 2) return 2;
    const std::string suite = argv[1];
    if (suite == "address-limit") addressLimit();
    else if (suite == "silent-eviction") silentEviction();
    else if (suite == "held-inputs") heldInputs();
    else return 2;
    std::cout << "passed " << suite << '\n';
    return 0;
} catch (const std::exception &e) {
    std::cerr << "FAILED: " << e.what() << '\n';
    return 1;
}
