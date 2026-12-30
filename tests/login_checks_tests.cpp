// Which logins the account service is asked about, and what its silence means (server/login_checks.hpp).
#include "server/login_checks.hpp"
#include <iostream>
#include <stdexcept>
#include <string>

using namespace sixm;
using namespace sixm::logincheck;

namespace {
void check(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}
accountcheck::Result http(int status, bool active = false) {
    return accountcheck::parse(status, active ? "{\"active\":true}" : "{\"active\":false}", {});
}

void allowance() {
    const Limits l;
    // One player whose connection breaks again and again: a try every 10 seconds is never refused.
    Allowance account(l.accountBurst, l.accountRefillMs);
    std::uint64_t now = 1000;
    for (int i = 0; i < 500; ++i, now += 10000) {
        check(!account.wait("a", now), "a try every 10 s always goes through");
        account.take("a", now);
    }
    // Six at once, then a wait that is short, exact and over by itself.
    now += 3600000;
    for (int i = 0; i < 6; ++i) {
        check(!account.wait("a", now), "six tries at once");
        account.take("a", now);
    }
    check(account.wait("a", now) == 10000, "the seventh waits 10 s");
    check(account.wait("a", now + 9999) == 1 && !account.wait("a", now + 10000), "and is then allowed");
    for (int i = 0; i < 1000; ++i) check(account.wait("a", now) == 10000, "refusals do not add up");
    check(!account.wait("b", now), "another account is not affected");
    check(waitText(9001).find("Wait 10 seconds") != std::string::npos && waitText(1).find("Wait 1 second,") != std::string::npos, "the wait in words");
    check(waitText(1).starts_with("rate-limited: too many login attempts"), "the words launchers know");
    // 96 players of one address within a minute (a restart).
    Allowance address(l.addressBurst, l.addressRefillMs);
    now = 1;
    for (int i = 0; i < 96; ++i, now += 600) {
        check(!address.wait("203.0.113.5", now), "96 within a minute");
        address.take("203.0.113.5", now);
    }
    // Memory stays bounded: keys whose allowance is full again are dropped.
    Allowance many(6, 1000);
    for (int i = 0; i < 20000; ++i) many.take(std::to_string(i), i * 10);
    check(many.size() <= 4097, "old keys are dropped");
    Refused refused;
    refused.add("t", 100, 50);
    check(refused.has("t") && !refused.has("u"), "a token the service refused is remembered");
}

void addresses() {
    for (const char *a : {"", "127.0.0.1", "::1", "10.1.2.3", "192.168.0.5", "172.16.0.1", "172.17.0.1", "172.31.9.9", "169.254.1.1", "100.64.0.1", "::ffff:10.0.0.1", "fd00::1"})
        check(sharedAddress(a), "private, loopback and unknown addresses are not counted");
    for (const char *a : {"203.0.113.5", "172.15.0.1", "172.32.0.1", "192.169.0.1", "100.63.0.1", "100.128.0.1", "::ffff:203.0.113.5", "2001:db8::1", "1.10.0.0"})
        check(!sharedAddress(a), "public addresses are counted");
}

void answers() {
    check(!retryIn(http(200, true), 1, 0, 30000) && !retryIn(http(200), 1, 0, 30000), "an answer is final");
    check(!retryIn(http(0), 1, 0, 30000), "no connection: not repeated here");
    check(!retryIn(http(404), 1, 0, 30000) && !retryIn(http(403), 1, 0, 30000), "a refusal of the request does not change");
    check(retryIn(http(429), 1, 0, 30000) == 2000 && retryIn(http(503), 2, 2000, 30000) == 4000 && retryIn(http(429), 9, 10000, 30000) == 8000, "busy: 2, 4, 8 s");
    check(!retryIn(http(429), 3, 25000, 30000), "not past the longest wait");
    // The whole time a player waits for a busy service stays under the limit.
    std::uint64_t waited = 0;
    unsigned n = 0;
    while (const auto d = retryIn(http(429), ++n, waited, 30000)) waited += *d;
    check(waited < 30000 && n >= 4, "several tries within the longest wait");
    check(accountcheck::playerText(http(429)).starts_with("rate-limited: too many login attempts"), "busy: the player waits a minute");
    check(accountcheck::playerText(http(500)).starts_with("unavailable: this server could not check your SixM account"), "failing: as before");
}

void standing() {
    const auto r = parseStanding(200, " {\"results\": [\"ok\", \"ended\",\"unknown\"]}\n", 3);
    check(r && !(*r)[0] && (*r)[1] && !(*r)[2], "only \"ended\" ends a session");
    // Everything else is no answer, so everybody keeps playing.
    for (const char *body : {"", "{}", "{\"results\":[]}", "{\"results\":[\"ended\"]}", "{\"results\":[\"ended\",\"ended\",]}", "{\"results\":[\"ended\",\"gone\"]}",
                             "{\"results\":[\"ended\",\"ended\",\"ended\"]}", "<html>ended</html>", "{\"results\":[ended,ended]}", "{\"results\":[\"ended\",\"ended\"],\"x\":1}", "]}", "{\"results\":["})
        check(!parseStanding(200, body, 2), "an unexpected answer is no answer");
    for (const int status : {0, 204, 301, 404, 429, 500, 503})
        check(!parseStanding(status, "{\"results\":[\"ended\",\"ended\"]}", 2), "only a 200 counts");
}
} // namespace

int main(int argc, char **argv) try {
    const std::string suite = argc > 1 ? argv[1] : "";
    if (suite == "allowance") allowance();
    else if (suite == "addresses") addresses();
    else if (suite == "answers") answers();
    else if (suite == "standing") standing();
    else throw std::runtime_error("unknown suite " + suite);
    std::cout << suite << " ok\n";
} catch (const std::exception &e) {
    std::cerr << "FAIL " << e.what() << "\n";
    return 1;
}
