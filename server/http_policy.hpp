// Outbound HTTP for resources (msix.http.*, docs/HTTP_API.md): the rules, without any
// network. A strict URL parser, the operator's allow-list, the address classes the SSRF check uses and
// request header validation. Everything here is pure and is tested in tests/http_api_tests.cpp.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct sockaddr;

namespace sixm::httpout {

/// An absolute http(s) URL in the one form the client sends: lower-case scheme and host, an explicit
/// port and a path that starts with '/' (with the query, never a fragment).
struct Url {
    std::string scheme; ///< "http" or "https"
    std::string host;   ///< lower case; an IPv6 literal without brackets
    bool ipLiteral = false;
    unsigned port = 0;
    std::string target = "/"; ///< path and query, as sent in the request line

    bool https() const { return scheme == "https"; }
    std::string path() const { return target.substr(0, target.find('?')); }
    /// "https://host[:port]" (the port only when it is not the scheme's default).
    std::string origin() const;
    /// The Host header: host[:port], IPv6 in brackets.
    std::string hostHeader() const;
    std::string text() const { return origin() + target; }
};

/// Parses a URL. Refuses (nullopt, with the reason in `why`) everything a backend or the resolver
/// could read differently from this parser: user info, fragments, spaces and control bytes,
/// backslashes, numeric hosts other than a plain dotted quad (127.1, 0x7f.0.0.1, 2130706433),
/// dot segments and encoded '/', '\' or NUL in the path, and URLs over 2048 bytes.
std::optional<Url> parseUrl(std::string_view text, std::string *why = nullptr);

/// Where a destination address is. The SSRF check resolves the host and checks every address
/// before it connects to one of them.
enum class AddressClass : std::uint8_t {
    Public,
    Loopback,    ///< 127/8, ::1
    Private,     ///< RFC 1918, 100.64/10 (CGNAT), fc00::/7 (ULA)
    LinkLocal,   ///< 169.254/16, fe80::/10
    Metadata,    ///< cloud instance metadata: 169.254.169.254, 100.100.100.200, fd00:ec2::254
    Unspecified, ///< 0/8, ::
    Multicast,   ///< 224/4, ff00::/8
    Reserved,    ///< documentation, benchmarking, 240/4, broadcast, Teredo, site-local and the like
};
const char *toString(AddressClass c);
AddressClass classifyV4(std::uint32_t address); ///< host byte order
AddressClass classifyV6(const std::uint8_t (&bytes)[16]);
AddressClass classify(const sockaddr *address);
/// "1.2.3.4" or "2001:db8::1" for a resolved address (empty when it is neither).
std::string addressText(const sockaddr *address);

/// One operator allow-list entry: a URL prefix.
///   "https://api.example.com"            any path on that origin
///   "https://api.example.com/v1/"        paths below /v1/
///   "https://api.example.com/v1"         /v1 itself and paths below /v1/ (not /v10)
/// Plain http:// is accepted only for targets the operator names as private: "localhost", a loopback
/// or private IP literal, or a host name with `private = true`. A loopback or private IP literal and
/// "localhost" are private by naming them; any other name needs `private = true` to reach a private
/// address. A link-local or metadata address is reachable only through an entry that is that exact
/// IP literal.
struct AllowEntry {
    Url url;
    bool anyPath = true;
    bool privateOk = false; ///< loopback and private addresses are allowed for this entry
    std::string text;       ///< as the operator wrote it (logs, errors)
};
std::optional<AllowEntry> parseAllowEntry(std::string_view text, bool privateOk, std::string *why = nullptr);
/// Whether `entry` covers `url` (scheme, host and port exactly; the path by prefix).
bool allows(const AllowEntry &entry, const Url &url);
/// The first entry that covers `url`, or nullptr.
const AllowEntry *findAllowed(const std::vector<AllowEntry> &entries, const Url &url);

/// Whether a request for `url` under `entry` may connect to an address of class `c`; `exact` is
/// true when the address is the entry's own IP literal. `why` receives the refusal.
bool addressAllowed(const AllowEntry &entry, const Url &url, AddressClass c, bool exact, std::string *why);

/// Request headers from a resource: names are RFC 9110 tokens (at most 64 bytes), values at most
/// 4096 bytes without CR, LF or NUL. The client sets Host, Content-Length, Connection and the
/// framing itself; resources cannot set those or hop-by-hop and proxy headers.
bool validHeaderName(std::string_view name);
bool validHeaderValue(std::string_view value);
bool forbiddenHeader(std::string_view name);
std::string lower(std::string_view s);

/// GET, HEAD, POST, PUT, PATCH, DELETE, OPTIONS (upper case).
bool validMethod(std::string_view method);

/// Resolves a redirect's Location against the URL that answered (absolute, scheme-relative,
/// absolute-path or relative). nullopt when the result is not a valid URL.
std::optional<Url> resolveLocation(const Url &base, std::string_view location, std::string *why = nullptr);

} // namespace sixm::httpout
