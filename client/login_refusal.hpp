#pragma once
// What the player is told when the server refuses the account login (request 0's result), from the server's own
// reason. 0.2.42 showed "The server refused the account login." for every refusal, so a community server whose
// account check could not reach the account service looked like a problem with the player's account (0.2.43).
//
// The texts are matched by tools/diagnostics/errors.json (SIXM-AUTH-1002, -1006, -1007); keep them in step.
#include <string>
#include <string_view>

namespace sixm::client {

inline std::string loginRefusal(std::string_view server) {
    const auto starts = [&](std::string_view p) { return server.substr(0, p.size()) == p; };
    if (starts("character_unavailable:"))
        return "SixM Online could not load your character. Try joining again. If it happens again, contact support.";
    // The server could not check the account: 0.2.42 ("account status could not be confirmed", "secure account
    // admission unavailable") and 0.2.43 ("this server could not check your SixM account"). Not the player's fault.
    if (starts("unavailable: account status") || starts("unavailable: this server could not check") ||
        starts("unavailable: secure account admission"))
        return "This server could not check your SixM account with the account service, so it refused the login. Your "
               "account is fine: the problem is on the server. Tell the server's owner (sixm doctor on the server shows why).";
    if (starts("unknown_key"))
        return "This server could not check your SixM account: it does not have the account service's signing key yet. Try "
               "again in a minute; if it keeps happening, tell the server's owner.";
    if (starts("expired") || starts("not_yet_valid"))
        return "The server refused your sign-in as expired or not yet valid: the clock on this PC or on the server is "
               "wrong. Check this PC's clock and join again; if it happens on one server only, tell its owner.";
    if (starts("not_accepted: credential is no longer active") || starts("not_accepted: your sign-in is no longer active"))
        return "The server refused the account login: your sign-in is no longer active (you signed out, it expired or the "
               "account is suspended). Sign out and in again in the launcher, then join.";
    if (starts("wrong_audience"))
        return "The server refused the account login: your sign-in was made for a different server key. Refresh the "
               "server list and join again; if it keeps happening, the server's owner should check its TLS key.";
    // Too many sign-ins in a short time (server/login_checks.hpp): the server says how long to wait. Nothing was refused
    // for good. "too many login attempts" stays in the text (SIXM-AUTH-1004).
    if (starts("rate-limited: too many login attempts ")) {
        std::string wait(server.substr(std::string_view("rate-limited: t").size(), 300));
        for (char &c : wait)
            if (static_cast<unsigned char>(c) < 0x20) c = ' ';
        return "T" + wait;
    }
    std::string reason(server.substr(0, 300));
    for (char &c : reason)
        if (static_cast<unsigned char>(c) < 0x20) c = ' ';
    return reason.empty() ? "The server refused the account login." : "The server refused the account login: " + reason;
}

} // namespace sixm::client
