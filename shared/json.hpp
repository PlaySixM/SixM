#pragma once
#include <cstdio>
#include <string>
#include <string_view>
namespace sixm {
/// Escapes text for the JSON event lines the server and client print.
inline std::string jsonEscape(std::string_view text) {
    std::string out;
    for (unsigned char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", c);
                out += buf;
            } else
                out += static_cast<char>(c);
        }
    }
    return out;
}
} // namespace sixm
