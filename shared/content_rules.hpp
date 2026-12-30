#pragma once
// Server content rules shared by the server (what it agrees to send) and the client (what it agrees
// to store and show): docs/developers/CLIENT_CONTENT.md.
#include "shared/page_rules.hpp"

#include <openssl/evp.h>

#include <algorithm>
#include <array>
#include <stdexcept>
#include <string>
#include <string_view>

namespace sixm::content {

/// A path component: 1-64 of A-Z a-z 0-9 . _ -, not starting with '.' (no hidden files, no "..").
inline bool validComponent(std::string_view c) {
    if (c.empty() || c.size() > 64 || c.front() == '.' || c.back() == '.')
        return false;
    // Windows device names (con, prn, aux, nul, com1-9, lpt1-9), with or without an extension, alias a device in a
    // cache folder on Windows clients.
    std::string stem(c.substr(0, c.find('.')));
    for (auto &ch : stem) ch = static_cast<char>(ch >= 'A' && ch <= 'Z' ? ch + 32 : ch);
    if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul" ||
        (stem.size() == 4 && (stem.rfind("com", 0) == 0 || stem.rfind("lpt", 0) == 0) && stem[3] >= '1' && stem[3] <= '9'))
        return false;
    return std::all_of(c.begin(), c.end(), [](char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '.' || ch == '_' || ch == '-';
    });
}

/// A relative '/'-separated path of valid components, at most 8 deep and 200 characters.
inline bool validRelative(std::string_view p) {
    if (p.empty() || p.size() > 200 || p.front() == '/' || p.back() == '/')
        return false;
    std::size_t depth = 0, start = 0;
    while (start <= p.size()) {
        const auto end = std::min(p.find('/', start), p.size());
        if (!validComponent(p.substr(start, end - start)) || ++depth > 8)
            return false;
        start = end + 1;
    }
    return true;
}

/// 64 lower-case hex digits.
inline bool validHash(std::string_view h) {
    return h.size() == 64 && std::all_of(h.begin(), h.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

/// SHA-256 of `bytes` as 64 lower-case hex digits.
inline std::string sha256Hex(std::string_view bytes) {
    std::array<unsigned char, EVP_MAX_MD_SIZE> hash{};
    unsigned int len = 0;
    if (!EVP_Digest(bytes.data(), bytes.size(), hash.data(), &len, EVP_sha256(), nullptr) || len != 32)
        throw std::runtime_error("SHA-256 is unavailable");
    static constexpr char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (unsigned i = 0; i < len; ++i) {
        out += digits[hash[i] >> 4];
        out += digits[hash[i] & 15];
    }
    return out;
}

} // namespace sixm::content
