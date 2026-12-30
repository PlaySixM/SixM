#pragma once
// Minimal blocking HTTP/1.1 client and URL helpers for the server directory (A009) and the
// account service's keys (A011). https:// (with SIXM_WITH_TLS) verifies the certificate against
// the system's trusted roots and the host name.
#include <string>
#include <utility>
#include <vector>

namespace sixm::http {

struct Url {
    std::string host;
    unsigned port = 80;
    std::string path = "/";
    bool https = false;
    bool ipv4Only = false;  ///< resolve and connect over IPv4 only
};
/// Parses "http(s)://host[:port][/path]". Throws on anything else.
Url parseUrl(const std::string &url);

struct Response {
    int status = 0;  // 0: no connection or no valid response
    std::string body;
    std::string error;
};
/// One request (Connection: close). `headers` are "Name: value" lines without CRLF.
Response request(const Url &base, const std::string &method, const std::string &path,
                 const std::vector<std::string> &headers, const std::string &body, unsigned timeoutMs, bool http10 = false);

} // namespace sixm::http
