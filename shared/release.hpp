#pragma once
// The SixM release this client belongs to, and the "update required" rule of servers (0.2.41.1).
//
// The client names its release in its hello (protocol tag 10). A server with a minimum client version (gameplay.toml
// [gameplay] min_client_version, or --min-client-version) refuses an older client, or one that names no release
// (0.2.41 and older), with Reason::version and the sentence below in tag 8. Its status reply lists the minimum, so the
// launcher says "Update required" before it starts the game. Bump `clientRelease` with every release a server may
// require (silent hotfixes included: 0.2.41.1 keeps the launcher's visible 0.2.41). Both package builders refuse another
// number than the release's: the published 0.2.48 still says 0.2.47 here, so a server that asks for 0.2.48 refuses everybody.
#include <string>
#include <string_view>

namespace sixm::release {

inline constexpr const char *clientRelease = "0.2.49";

/// 1..32 of digits and dots, at most 4 numbers of at most 9 digits each ("0.2.41.2").
inline bool valid(std::string_view r) {
    if (r.empty() || r.size() > 32 || r.front() == '.' || r.back() == '.') return false;
    int parts = 1;
    std::size_t digits = 0;
    for (char c : r) {
        if (c == '.') {
            if (!digits || ++parts > 4) return false;
            digits = 0;
        } else if (c >= '0' && c <= '9') {
            if (++digits > 9) return false;
        } else {
            return false;
        }
    }
    return digits > 0;
}

/// Compares two valid releases number by number; a missing number is 0 (0.2.41 == 0.2.41.0 < 0.2.41.1).
inline int compare(std::string_view a, std::string_view b) {
    std::size_t i = 0, j = 0;
    while (i < a.size() || j < b.size()) {
        unsigned long x = 0, y = 0;
        while (i < a.size() && a[i] != '.') x = x * 10 + unsigned(a[i++] - '0');
        while (j < b.size() && b[j] != '.') y = y * 10 + unsigned(b[j++] - '0');
        if (x != y) return x < y ? -1 : 1;
        if (i < a.size()) ++i;
        if (j < b.size()) ++j;
    }
    return 0;
}

/// True when a client naming `client` ("" = none) may join a server whose minimum is `minimum` ("" = none).
inline bool admitted(std::string_view client, std::string_view minimum) {
    if (minimum.empty()) return true;
    return valid(client) && compare(client, minimum) >= 0;
}

/// The refusal players read (printable ASCII, under 256 bytes: it travels in protocol tag 8). The launcher and the
/// join controller look for "Update required" to offer "Restart to update".
inline std::string updateRequiredText(std::string_view minimum) {
    return "Update required: this server needs SixM " + std::string(minimum) + " or newer. Restart SixM to update.";
}

}  // namespace sixm::release
