#pragma once
// SixM Online: why a session failed, in a sentence for the player (the session card in game and in the CEF HUD).
// The client's own error text is kept as the detail: "couldn't join" alone never helps anyone fix it.
#include <string>
#include <string_view>

namespace sixm::client {

/// A refusal's reason code (protocol/codec.hpp Reason) as the player reads it.
inline std::string rejectReasonText(unsigned long long reason) {
    switch (reason) {
    case 1: return "This server runs a different SixM version. Update SixM, or pick another server.";
    case 2: return "This server needs features your SixM client doesn't have. Update SixM.";
    case 3: return "Your game content doesn't match this server's.";
    case 4: case 5: return "The server didn't accept the join (protocol error). Update SixM and try again.";
    case 6: return "The server waited too long for your game. Try joining again.";
    case 7: return "The server is full.";
    case 8: return "You were removed from the server.";
    case 9: return "This server only accepts secure connections.";
    case 10: return "The server is restarting. Reconnect in a minute.";
    default: return "The server refused the join (reason " + std::to_string(reason) + ").";
    }
}

/// The client's exception text (`what`) as a message for the session card. `wasConnected`: the player had been in.
inline std::string failureText(std::string_view what, bool wasConnected) {
    auto has = [&](std::string_view s) { return what.find(s) != std::string_view::npos; };
    std::string out;
    if (what.rfind("join rejected: ", 0) == 0) {
        std::string_view rest = what.substr(15);
        bool digits = !rest.empty() && rest.size() < 20;
        unsigned long long n = 0;
        for (char c : rest) {
            if (c < '0' || c > '9') { digits = false; break; }
            n = n * 10 + unsigned(c - '0');
        }
        if (digits) return rejectReasonText(n);
        if (has("requires TLS")) return rejectReasonText(9);
        out.assign(rest);  // the server's own compatibility explanation
        if (!out.empty()) out[0] = char(out[0] >= 'a' && out[0] <= 'z' ? out[0] - 32 : out[0]);
        return out.size() > 150 ? out.substr(0, 147) + "..." : out;
    }
    if (has("account login") || has("refused the account")) return "The server refused your account login. Sign in again in the launcher.";
    if (has("does not match the pin")) return "The server's identity changed (TLS key mismatch). Check the server address.";
    if (has("connection refused")) return "Couldn't reach the server: nobody answered at its address. It may be offline.";
    if (has("timed out")) return wasConnected ? "The connection to the server timed out." : "The server didn't answer in time. It may be offline or busy.";
    if (has("does not offer gameplay")) return "This server doesn't run SixM Online gameplay.";
    if (has("TLS:")) return "A secure connection to the server couldn't be made.";
    if (has("connection closed")) return wasConnected ? "The server closed the connection." : "The server closed the connection while you were joining.";
    out = wasConnected ? "The connection to the server was lost" : "Couldn't join the server";
    if (!what.empty()) {
        std::string detail(what.substr(0, 100));
        for (char &c : detail)
            if (static_cast<unsigned char>(c) < 32) c = ' ';
        out += " (" + detail + ")";
    }
    return out + ".";
}

}  // namespace sixm::client
