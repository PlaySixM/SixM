#pragma once
// The account check a server makes at every SixM login when it requires it ([auth] require_online_status, or
// --require-account-status 1, as the community hosting preset does): POST {issuer}/v1/join-token/status, "is this
// sign-in still active?".
//
// 0.2.43 (community server report, 0.2.42 on a VPS: "admit", "join", then "movement_refused: no active character",
// and the game said "The server refused the account login"): when the check failed, the server answered the login
// with "unavailable: account status could not be confirmed" and logged nothing, so the operator saw only the
// movement refusal of a player who never signed in, and the player saw a refusal that blamed the account. Now each
// failed check is logged with why (login_refused, stage account_status), kept in <data>/state/account-status.json
// for the doctor, checked once at startup, and the player is told it is the server's problem.
#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>

namespace sixm::accountcheck {

struct Result {
    int status = 0;     ///< HTTP status; 0: no answer at all
    bool active = false;
    std::string error;  ///< why there was no usable answer (empty when the service answered)
    std::int64_t ms = 0;
};

/// The account service answered with a status (active or not).
inline bool answered(const Result &r) { return r.status == 200 && r.error.empty(); }

/// Reads the service's {"active": true|false}. Anything else is an error, never "active".
inline Result parse(int status, std::string_view body, std::string transportError) {
    Result r;
    r.status = status;
    if (status == 0) {
        r.error = transportError.empty() ? "no answer" : std::move(transportError);
        if (r.error.size() > 200) r.error.resize(200);  // the player's text stays one short record
        return r;
    }
    if (status != 200) {
        r.error = "HTTP " + std::to_string(status);
        return r;
    }
    std::string compact;
    for (char c : body)
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') compact += c;
    if (compact.find("\"active\":true") != std::string::npos)
        r.active = true;
    else if (compact.find("\"active\":false") == std::string::npos)
        r.error = "the answer is not an account status";
    return r;
}

/// One check: IPv4 first (as registration heartbeats: a VPS with a broken IPv6 route must not fail logins), then any
/// address family if IPv4 gave no answer. `request(ipv4Only, timeoutMs)` returns {status, body, error}.
template <class Request> Result query(Request &&request, unsigned timeoutMs) {
    const auto start = std::chrono::steady_clock::now();
    auto [status, body, error] = request(true, timeoutMs);
    if (status == 0) {
        auto [s2, b2, e2] = request(false, timeoutMs);
        if (s2 != 0 || error.empty()) {
            status = s2;
            body = std::move(b2);
            error = std::move(e2);
        }
    }
    Result r = parse(status, body, std::move(error));
    r.ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    return r;
}

/// For the operator (log, account-status.json, doctor).
inline std::string detail(const Result &r, const std::string &issuer) {
    if (answered(r))
        return r.active ? "the account service " + issuer + " confirmed the sign-in"
                        : "the account service " + issuer + " says this sign-in is no longer active (signed out, expired or suspended)";
    if (r.status == 0)
        return "this machine got no answer from the account service " + issuer + " (" + r.error + ")";
    return "the account service " + issuer + " answered " + r.error;
}

/// For the player: a code first (launchers map the codes), then what happened and who can fix it.
inline std::string playerText(const Result &r) {
    if (answered(r))
        return r.active ? std::string()
                        : "not_accepted: your sign-in is no longer active (you signed out, it expired or the account is "
                          "suspended). Join again from the launcher.";
    if (r.status == 429)  // launchers map "too many login attempts" to "wait a minute, then press Join once"
        return "rate-limited: too many login attempts are being checked at the moment. Wait a minute, then press Join once. "
               "Your account is fine.";
    return "unavailable: this server could not check your SixM account with the account service (" + r.error +
           "). It is a problem on the server, not with your account: tell the server's owner (its log shows login_refused).";
}

} // namespace sixm::accountcheck
