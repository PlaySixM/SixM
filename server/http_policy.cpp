#include "server/http_policy.hpp"
#include "shared/socket_compat.hpp"

#include <algorithm>
#include <cstring>

namespace sixm::httpout {

namespace {

bool digit(char c) { return c >= '0' && c <= '9'; }
bool hex(char c) { return digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
bool alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
int hexValue(char c) { return digit(c) ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : c - 'A' + 10; }

bool fail(std::string *why, std::string text) {
    if (why)
        *why = std::move(text);
    return false;
}

/// A strict dotted quad: four decimal parts 0-255 without leading zeros.
bool dottedQuad(std::string_view s) {
    int parts = 0;
    std::size_t i = 0;
    while (i <= s.size()) {
        std::size_t j = i;
        while (j < s.size() && digit(s[j]))
            ++j;
        const std::size_t n = j - i;
        if (n == 0 || n > 3 || (n > 1 && s[i] == '0'))
            return false;
        int v = 0;
        for (std::size_t k = i; k < j; ++k)
            v = v * 10 + (s[k] - '0');
        if (v > 255)
            return false;
        ++parts;
        if (j == s.size())
            break;
        if (s[j] != '.')
            return false;
        i = j + 1;
    }
    return parts == 4;
}

/// A DNS host name: labels of [a-z0-9-] (1-63 bytes, no '-' at either end), at most 253 bytes.
bool hostName(std::string_view s) {
    if (s.empty() || s.size() > 253)
        return false;
    std::size_t start = 0;
    while (start <= s.size()) {
        std::size_t end = s.find('.', start);
        if (end == std::string_view::npos)
            end = s.size();
        const std::string_view label = s.substr(start, end - start);
        if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-')
            return false;
        if (!std::all_of(label.begin(), label.end(), [](char c) { return (c >= 'a' && c <= 'z') || digit(c) || c == '-'; }))
            return false;
        if (end == s.size())
            break;
        start = end + 1;
    }
    return true;
}

/// Characters of a request target (RFC 3986 pchar, '/', '?' and '%').
bool targetChar(char c) {
    return alpha(c) || digit(c) || std::strchr("-._~!$&'()*+,;=:@/?%", c) != nullptr;
}

bool parseLiteral(const std::string &host, std::uint8_t (&v6)[16], std::uint32_t &v4, bool &isV4) {
    in_addr a4{};
    if (inet_pton(AF_INET, host.c_str(), &a4) == 1) {
        v4 = ntohl(a4.s_addr);
        isV4 = true;
        return true;
    }
    in6_addr a6{};
    if (inet_pton(AF_INET6, host.c_str(), &a6) == 1) {
        std::memcpy(v6, &a6, 16);
        isV4 = false;
        return true;
    }
    return false;
}

AddressClass classifyLiteral(const std::string &host) {
    std::uint8_t v6[16]{};
    std::uint32_t v4 = 0;
    bool isV4 = false;
    if (!parseLiteral(host, v6, v4, isV4))
        return AddressClass::Reserved;
    return isV4 ? classifyV4(v4) : classifyV6(v6);
}

bool inV4(std::uint32_t a, std::uint32_t net, int bits) { return bits == 0 || (a >> (32 - bits)) == (net >> (32 - bits)); }

} // namespace

std::string lower(std::string_view s) {
    std::string out(s);
    for (char &c : out)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    return out;
}

std::string Url::hostHeader() const {
    const std::string h = host.find(':') != std::string::npos ? "[" + host + "]" : host;
    const bool defaultPort = (scheme == "https" && port == 443) || (scheme == "http" && port == 80);
    return defaultPort ? h : h + ":" + std::to_string(port);
}
std::string Url::origin() const { return scheme + "://" + hostHeader(); }

std::optional<Url> parseUrl(std::string_view text, std::string *why) {
    auto refuse = [&](std::string reason) -> std::optional<Url> {
        fail(why, std::move(reason));
        return std::nullopt;
    };
    if (text.empty() || text.size() > 2048)
        return refuse("a URL is 1-2048 bytes");
    for (char c : text)
        if (static_cast<unsigned char>(c) <= 0x20 || static_cast<unsigned char>(c) >= 0x7F)
            return refuse("the URL contains a space, a control byte or a non-ASCII byte (percent-encode it)");
    if (text.find('\\') != std::string_view::npos)
        return refuse("the URL contains a backslash");
    if (text.find('#') != std::string_view::npos)
        return refuse("the URL has a fragment (#...), which is never sent to a server");
    const auto sep = text.find("://");
    if (sep == std::string_view::npos)
        return refuse("the URL must start with https:// (or http:// for a private target)");
    Url u;
    u.scheme = lower(text.substr(0, sep));
    if (u.scheme != "https" && u.scheme != "http")
        return refuse("only https:// and http:// URLs are supported");
    std::string_view rest = text.substr(sep + 3);
    const auto authEnd = rest.find_first_of("/?");
    const std::string_view authority = rest.substr(0, authEnd);
    std::string_view target = authEnd == std::string_view::npos ? std::string_view{} : rest.substr(authEnd);
    if (authority.find('@') != std::string_view::npos)
        return refuse("the URL has user info (user@host); send credentials in a header instead");
    std::string_view hostPart, portPart;
    bool hasPort = false;
    if (!authority.empty() && authority.front() == '[') {
        const auto close = authority.find(']');
        if (close == std::string_view::npos)
            return refuse("an IPv6 address needs a closing ]");
        hostPart = authority.substr(1, close - 1);
        const std::string_view after = authority.substr(close + 1);
        if (!after.empty()) {
            if (after.front() != ':')
                return refuse("unexpected text after the IPv6 address");
            portPart = after.substr(1);
            hasPort = true;
        }
        if (hostPart.find('%') != std::string_view::npos)
            return refuse("IPv6 zone ids (%...) are not supported");
        in6_addr a6{};
        const std::string h(hostPart);
        if (inet_pton(AF_INET6, h.c_str(), &a6) != 1)
            return refuse("invalid IPv6 address");
        char buf[INET6_ADDRSTRLEN] = {};
        inet_ntop(AF_INET6, &a6, buf, sizeof buf); // one canonical spelling for comparisons
        u.host = buf;
        u.ipLiteral = true;
    } else {
        const auto colon = authority.find(':');
        hostPart = authority.substr(0, colon);
        if (colon != std::string_view::npos) {
            portPart = authority.substr(colon + 1);
            hasPort = true;
        }
        u.host = lower(hostPart);
        if (u.host.empty())
            return refuse("the URL has no host");
        // Anything that looks numeric must be a plain dotted quad: resolvers also read 127.1,
        // 0x7f.0.0.1, 017700000001 or 2130706433 as addresses, and an allow-list entry would not.
        const auto lastDot = u.host.rfind('.');
        const std::string last = lastDot == std::string::npos ? u.host : u.host.substr(lastDot + 1);
        const bool numeric = !last.empty() && (std::all_of(last.begin(), last.end(), digit) || last.rfind("0x", 0) == 0);
        if (numeric) {
            if (!dottedQuad(u.host))
                return refuse("ambiguous numeric host '" + u.host.substr(0, 64) + "': write an IPv4 address as four decimal numbers (127.0.0.1)");
            u.ipLiteral = true;
        } else if (!hostName(u.host))
            return refuse("invalid host name '" + u.host.substr(0, 64) + "'");
    }
    if (hasPort) {
        if (portPart.empty() || portPart.size() > 5 || !std::all_of(portPart.begin(), portPart.end(), digit))
            return refuse("the port must be a number from 1 to 65535");
        unsigned p = 0;
        for (char c : portPart)
            p = p * 10 + static_cast<unsigned>(c - '0');
        if (p == 0 || p > 65535)
            return refuse("the port must be a number from 1 to 65535");
        u.port = p;
    } else
        u.port = u.scheme == "https" ? 443 : 80;
    // The target: path (and query).
    std::string t(target);
    if (t.empty() || t.front() == '?')
        t = "/" + t;
    for (std::size_t i = 0; i < t.size(); ++i) {
        if (!targetChar(t[i]))
            return refuse(std::string("the URL path contains '") + t[i] + "' (percent-encode it)");
        if (t[i] == '%' && (i + 2 >= t.size() || !hex(t[i + 1]) || !hex(t[i + 2])))
            return refuse("the URL has a '%' that is not followed by two hex digits");
    }
    const std::string path = t.substr(0, t.find('?'));
    // Dot segments and encoded separators: a backend that normalises them could leave the path
    // prefix the operator allowed.
    for (std::size_t i = 0; i + 2 < path.size(); ++i)
        if (path[i] == '%') {
            const int v = hexValue(path[i + 1]) * 16 + hexValue(path[i + 2]);
            if (v == '/' || v == '\\' || v == 0)
                return refuse("the URL path contains an encoded '/', '\\' or NUL");
        }
    std::size_t start = 1;
    while (start <= path.size()) {
        std::size_t end = path.find('/', start);
        if (end == std::string::npos)
            end = path.size();
        std::string seg = lower(path.substr(start, end - start));
        for (std::size_t p; (p = seg.find("%2e")) != std::string::npos;)
            seg.replace(p, 3, ".");
        if (seg == "." || seg == "..")
            return refuse("the URL path contains a '.' or '..' segment");
        start = end + 1;
    }
    u.target = std::move(t);
    return u;
}

const char *toString(AddressClass c) {
    switch (c) {
    case AddressClass::Public: return "public";
    case AddressClass::Loopback: return "loopback";
    case AddressClass::Private: return "private";
    case AddressClass::LinkLocal: return "link-local";
    case AddressClass::Metadata: return "cloud metadata";
    case AddressClass::Unspecified: return "unspecified";
    case AddressClass::Multicast: return "multicast";
    case AddressClass::Reserved: return "reserved";
    }
    return "reserved";
}

AddressClass classifyV4(std::uint32_t a) {
    if (a == 0xA9FEA9FEu || a == 0x646464C8u) // 169.254.169.254, 100.100.100.200
        return AddressClass::Metadata;
    if (inV4(a, 0x00000000u, 8))
        return AddressClass::Unspecified;
    if (inV4(a, 0x7F000000u, 8))
        return AddressClass::Loopback;
    if (inV4(a, 0x0A000000u, 8) || inV4(a, 0xAC100000u, 12) || inV4(a, 0xC0A80000u, 16) || inV4(a, 0x64400000u, 10))
        return AddressClass::Private;
    if (inV4(a, 0xA9FE0000u, 16))
        return AddressClass::LinkLocal;
    if (inV4(a, 0xE0000000u, 4))
        return AddressClass::Multicast;
    if (inV4(a, 0xC0000000u, 24) || inV4(a, 0xC0000200u, 24) || inV4(a, 0xC0586300u, 24) || inV4(a, 0xC6120000u, 15) ||
        inV4(a, 0xC6336400u, 24) || inV4(a, 0xCB007100u, 24) || inV4(a, 0xF0000000u, 4))
        return AddressClass::Reserved; // 192.0.0/24, 192.0.2/24, 192.88.99/24, 198.18/15, 198.51.100/24, 203.0.113/24, 240/4
    return AddressClass::Public;
}

AddressClass classifyV6(const std::uint8_t (&b)[16]) {
    auto zero = [&](int from, int to) {
        for (int i = from; i < to; ++i)
            if (b[i])
                return false;
        return true;
    };
    auto v4At = [&](int i) {
        return (std::uint32_t(b[i]) << 24) | (std::uint32_t(b[i + 1]) << 16) | (std::uint32_t(b[i + 2]) << 8) | std::uint32_t(b[i + 3]);
    };
    if (zero(0, 16))
        return AddressClass::Unspecified;
    if (zero(0, 15) && b[15] == 1)
        return AddressClass::Loopback;
    if (zero(0, 10) && b[10] == 0xFF && b[11] == 0xFF) // ::ffff:a.b.c.d
        return classifyV4(v4At(12));
    if (zero(0, 12)) // ::a.b.c.d (deprecated IPv4-compatible)
        return AddressClass::Reserved;
    if (b[0] == 0x00 && b[1] == 0x64 && b[2] == 0xFF && b[3] == 0x9B && zero(4, 12)) // 64:ff9b::/96 NAT64
        return classifyV4(v4At(12));
    if (b[0] == 0x20 && b[1] == 0x02) // 2002::/16 6to4
        return classifyV4(v4At(2));
    if (b[0] == 0xFD && b[1] == 0x00 && b[2] == 0x0E && b[3] == 0xC2 && zero(4, 14) && b[14] == 0x02 && b[15] == 0x54) // fd00:ec2::254
        return AddressClass::Metadata;
    if ((b[0] & 0xFE) == 0xFC)
        return AddressClass::Private;
    if (b[0] == 0xFE && (b[1] & 0xC0) == 0x80)
        return AddressClass::LinkLocal;
    if (b[0] == 0xFE && (b[1] & 0xC0) == 0xC0) // fec0::/10 site-local (deprecated)
        return AddressClass::Reserved;
    if (b[0] == 0xFF)
        return AddressClass::Multicast;
    if (b[0] == 0x20 && b[1] == 0x01 && b[2] == 0x00 && b[3] == 0x00) // 2001::/32 Teredo
        return AddressClass::Reserved;
    if (b[0] == 0x20 && b[1] == 0x01 && b[2] == 0x0D && b[3] == 0xB8) // 2001:db8::/32 documentation
        return AddressClass::Reserved;
    if (b[0] == 0x20 && b[1] == 0x01 && b[2] == 0x00 && (b[3] & 0xE0) == 0x00) // 2001::/23 IETF protocol assignments
        return AddressClass::Reserved;
    if (b[0] == 0x01 && b[1] == 0x00 && zero(2, 8)) // 100::/64 discard
        return AddressClass::Reserved;
    if ((b[0] & 0xE0) != 0x20) // outside 2000::/3 global unicast
        return AddressClass::Reserved;
    return AddressClass::Public;
}

AddressClass classify(const sockaddr *address) {
    if (!address)
        return AddressClass::Reserved;
    if (address->sa_family == AF_INET) {
        sockaddr_in a{};
        std::memcpy(&a, address, sizeof a);
        return classifyV4(ntohl(a.sin_addr.s_addr));
    }
    if (address->sa_family == AF_INET6) {
        sockaddr_in6 a{};
        std::memcpy(&a, address, sizeof a);
        std::uint8_t b[16];
        std::memcpy(b, &a.sin6_addr, 16);
        return classifyV6(b);
    }
    return AddressClass::Reserved;
}

std::string addressText(const sockaddr *address) {
    char buf[INET6_ADDRSTRLEN] = {};
    if (address && address->sa_family == AF_INET) {
        sockaddr_in a{};
        std::memcpy(&a, address, sizeof a);
        inet_ntop(AF_INET, &a.sin_addr, buf, sizeof buf);
    } else if (address && address->sa_family == AF_INET6) {
        sockaddr_in6 a{};
        std::memcpy(&a, address, sizeof a);
        inet_ntop(AF_INET6, &a.sin6_addr, buf, sizeof buf);
    }
    return buf;
}

std::optional<AllowEntry> parseAllowEntry(std::string_view text, bool privateOk, std::string *why) {
    std::string reason;
    auto u = parseUrl(text, &reason);
    if (!u) {
        fail(why, reason);
        return std::nullopt;
    }
    if (u->target.find('?') != std::string::npos) {
        fail(why, "an allow-list entry has no query (?...)");
        return std::nullopt;
    }
    AllowEntry e;
    e.text = std::string(text);
    e.privateOk = privateOk;
    if (u->ipLiteral) {
        const AddressClass c = classifyLiteral(u->host);
        if (c == AddressClass::Unspecified || c == AddressClass::Multicast || c == AddressClass::Reserved) {
            fail(why, "'" + u->host + "' is a " + toString(c) + " address, which is never reachable");
            return std::nullopt;
        }
        if (c != AddressClass::Public)
            e.privateOk = true; // naming a non-public address is the operator's explicit choice
    } else if (u->host == "localhost")
        e.privateOk = true;
    if (!u->https() && !e.privateOk) {
        fail(why, "plain http:// is only for private targets (localhost, a private IP address, or a host name with private = true); use https://");
        return std::nullopt;
    }
    e.anyPath = u->target == "/";
    e.url = std::move(*u);
    return e;
}

bool allows(const AllowEntry &entry, const Url &url) {
    if (entry.url.scheme != url.scheme || entry.url.host != url.host || entry.url.port != url.port)
        return false;
    if (entry.anyPath)
        return true;
    const std::string path = url.path(), prefix = entry.url.path();
    if (!prefix.empty() && prefix.back() == '/')
        return path.compare(0, prefix.size(), prefix) == 0;
    return path == prefix || (path.size() > prefix.size() && path.compare(0, prefix.size(), prefix) == 0 && path[prefix.size()] == '/');
}

const AllowEntry *findAllowed(const std::vector<AllowEntry> &entries, const Url &url) {
    for (const auto &e : entries)
        if (allows(e, url))
            return &e;
    return nullptr;
}

bool addressAllowed(const AllowEntry &entry, const Url &url, AddressClass c, bool exact, std::string *why) {
    switch (c) {
    case AddressClass::Public:
        if (!url.https())
            return fail(why, url.host + " resolves to a public address: plain http:// is only for private targets; use https://");
        return true;
    case AddressClass::Loopback:
    case AddressClass::Private:
        if (entry.privateOk || exact)
            return true;
        return fail(why, url.host + " resolves to a " + std::string(toString(c)) + " address; the operator allows that with private = true on the [http] allow entry");
    case AddressClass::LinkLocal:
    case AddressClass::Metadata:
        if (exact)
            return true;
        return fail(why, url.host + " resolves to a " + std::string(toString(c)) + " address, reachable only through an allow entry that is that exact IP address");
    default:
        return fail(why, url.host + " resolves to a " + std::string(toString(c)) + " address, which is never reachable");
    }
}

bool validHeaderName(std::string_view name) {
    if (name.empty() || name.size() > 64)
        return false;
    return std::all_of(name.begin(), name.end(), [](char c) { return alpha(c) || digit(c) || std::strchr("!#$%&'*+-.^_`|~", c) != nullptr; });
}
bool validHeaderValue(std::string_view value) {
    if (value.size() > 4096)
        return false;
    return std::none_of(value.begin(), value.end(), [](char c) { return c == '\r' || c == '\n' || c == '\0'; });
}
bool forbiddenHeader(std::string_view name) {
    const std::string n = lower(name);
    static const char *const fixed[] = {"host", "content-length", "transfer-encoding", "connection", "keep-alive", "upgrade",
                                        "te",   "trailer",        "expect",            "http2-settings"};
    return std::any_of(std::begin(fixed), std::end(fixed), [&](const char *f) { return n == f; }) || n.rfind("proxy-", 0) == 0;
}

bool validMethod(std::string_view m) {
    static const char *const methods[] = {"GET", "HEAD", "POST", "PUT", "PATCH", "DELETE", "OPTIONS"};
    return std::any_of(std::begin(methods), std::end(methods), [&](const char *x) { return m == x; });
}

std::optional<Url> resolveLocation(const Url &base, std::string_view location, std::string *why) {
    while (!location.empty() && (location.front() == ' ' || location.front() == '\t'))
        location.remove_prefix(1);
    while (!location.empty() && (location.back() == ' ' || location.back() == '\t'))
        location.remove_suffix(1);
    if (location.empty()) {
        fail(why, "the redirect has an empty Location");
        return std::nullopt;
    }
    std::string absolute;
    // RFC 3986: a scheme is ALPHA *(ALPHA / DIGIT / "+" / "-" / ".") followed by ':'.
    std::size_t schemeEnd = 0;
    if (alpha(location.front())) {
        schemeEnd = 1;
        while (schemeEnd < location.size() &&
               (alpha(location[schemeEnd]) || digit(location[schemeEnd]) || location[schemeEnd] == '+' || location[schemeEnd] == '-' || location[schemeEnd] == '.'))
            ++schemeEnd;
        if (schemeEnd >= location.size() || location[schemeEnd] != ':')
            schemeEnd = 0;
    }
    if (location.rfind("//", 0) == 0)
        absolute = base.scheme + ":" + std::string(location);
    else if (schemeEnd > 0)
        absolute = std::string(location); // parseUrl refuses every scheme but http and https
    else if (location.front() == '/')
        absolute = base.origin() + std::string(location);
    else if (location.front() == '?')
        absolute = base.origin() + base.path() + std::string(location);
    else {
        const std::string path = base.path();
        absolute = base.origin() + path.substr(0, path.rfind('/') + 1) + std::string(location);
    }
    // A fragment on a Location is dropped (it is never sent).
    if (const auto hash = absolute.find('#'); hash != std::string::npos)
        absolute.resize(hash);
    return parseUrl(absolute, why);
}

} // namespace sixm::httpout
