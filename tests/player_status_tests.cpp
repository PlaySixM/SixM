// SixM Online player list: the ping report on both sides of the connection (no network, no server).
#include "adapters/ui/peek_hotkey.hpp"
#include "client/ping_report.hpp"
#include "server/player_status.hpp"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void check(bool ok, const std::string &why) {
    if (!ok) throw std::runtime_error("FAILED: " + why);
    std::cout << "  [ ok ] " << why << '\n';
}
} // namespace

int main() try {
    using sixm::client::PingReport;
    using sixm::PlayerStatusBook;

    // Parsing the probe line: the plain probe keeps working, a report must be a plain bounded number.
    check(PlayerStatusBook::parse("ping") && !PlayerStatusBook::parse("ping")->report, "plain ping is a probe without a report");
    const auto r = PlayerStatusBook::parse("ping 42");
    check(r && r->report && r->ms == 42, "ping 42 reports 42 ms");
    check(PlayerStatusBook::parse("ping 0") && PlayerStatusBook::parse("ping 60000"), "0 and 60000 ms are accepted");
    for (const char *bad : {"ping 60001", "ping -1", "ping 4.5", "ping ", "ping 42 x", "ping 999999", "pingx", "ping  42", "PING 4"})
        check(!PlayerStatusBook::parse(bad), std::string("refused: '") + bad + "'");

    // The book: newest value per session, unknown when absent, stale or forgotten.
    PlayerStatusBook book;
    check(!book.ping("a", 0), "no report: unknown");
    book.report("a", 80, 1000);
    book.report("a", 35, 3000);
    check(book.ping("a", 3000) == 35, "the newest report wins");
    check(!book.ping("b", 3000), "another session's ping is not shared");
    check(book.ping("a", 3000 + PlayerStatusBook::staleAfterMs) == 35, "still shown at the stale limit");
    check(!book.ping("a", 3001 + PlayerStatusBook::staleAfterMs), "a client that stopped reporting shows unknown");
    book.forget("a");
    check(!book.ping("a", 3000) && book.size() == 0, "a player who left is forgotten");

    // Client side: plain probes until the server's pong accepts reports (version negotiation).
    PingReport client;
    check(client.line(40) == "ping", "before any pong: plain ping (an older server would refuse a number)");
    client.pong(R"({"pong":true,"players":2,"capacity":16})");
    check(!client.accepted() && client.line(40) == "ping", "an older server's pong: keep plain ping");
    client.pong("unknown command: ping");
    check(!client.accepted(), "an error reply does not enable reports");
    client.pong(R"({"pong":true,"players":2,"capacity":16,"ping_report":true})");
    check(client.accepted(), "this server accepts reports");
    check(client.line(-1) == "ping", "no sample yet: plain ping");
    check(client.line(38) == "ping 38", "then the smoothed round trip");
    check(client.line(70000) == "ping 60000", "clamped to the server's limit");
    const auto back = PlayerStatusBook::parse(client.line(123456));
    check(back && back->report && back->ms == 60000, "every line the client sends parses on the server");

    // Typing keys: the game's while you play, the page's while a menu (the chat box) is open.
    using namespace sixm::ui;
    check(hotkey_owned('Z', 'Z', false), "Z opens the player list while playing");
    check(!hotkey_owned('Z', 'Z', true), "Z is typed into the chat box while a menu is open");
    check(hotkey_owned(0x59, 0x59, false), "Y opens the chat box while playing");
    check(!hotkey_owned(0x59, 0x59, true), "Y is typed into the open chat box");
    check(hotkey_owned(0x75, 0x75, true), "F-keys stay game keys");
    check(hotkey_owned(0x21, 0x21, false), "Page Up opens the player list while playing");
    check(!hotkey_owned(0x21, 0x21, true) && !hotkey_owned(0x22, 0x22, true), "Page Up / Down scroll the open chat box");
    check(!hotkey_owned(0, 0, false) && !hotkey_owned('Z', 'X', false), "no hotkey, other key: not owned");
    check(hotkey_name('Z') == "Z" && hotkey_name(0x75) == "F6" && hotkey_name(0x0D) == "key 13", "hotkey names in log lines");
    PeekTimer peek;
    check(!peek.active() && !peek.expire(1'000'000), "an unpressed list never closes anything");
    peek.press(1000);
    check(peek.active() && !peek.expire(1000 + PeekTimer::duration - 1), "shown for 4 s");
    peek.press(3000);
    check(!peek.expire(1000 + PeekTimer::duration), "another press starts the 4 s again");
    check(peek.expire(3000 + PeekTimer::duration) && !peek.active(), "then it closes");
    check(!peek.expire(9'000'000), "and closes only once");
    std::cout << "PLAYER STATUS PASSED\n";
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
