// Outbound HTTP for resources: one blocking HTTP/1.1 exchange on a worker thread (never on the
// server tick). The host is resolved first and every address is checked against the allow entry
// before the client connects to one of the checked addresses (no second lookup, so a DNS answer
// cannot change between the check and the connection). https:// always verifies the certificate
// chain (system roots plus an optional operator CA file) and the host name. Redirects are followed
// only to URLs the same allow-list covers, never from https to http, and headers marked sensitive
// are dropped when a redirect leaves the origin.
#pragma once

#include "server/http_policy.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

typedef struct ssl_ctx_st SSL_CTX;

namespace sixm::tls {
class Context;
}

namespace sixm::httpout {

struct Header {
    std::string name, value;
};

struct Request {
    std::string method = "GET";
    Url url;
    std::vector<Header> headers;        ///< validated by the caller (validHeaderName/Value, not forbidden)
    std::vector<std::string> sensitive; ///< lower-case names dropped when a redirect changes the origin
    std::string body;
    bool hasBody = false; ///< send Content-Length (also for an empty body)
    unsigned timeoutMs = 10000;            ///< the whole exchange, redirects included
    std::size_t maxResponseBytes = 512 * 1024;
    int maxRedirects = 3;
    std::string userAgent = "SixM-Server";
};

struct Response {
    int status = 0;              ///< 0 when no response arrived
    std::vector<Header> headers; ///< names in lower case, in order
    std::string body;
    /// Empty on success. Otherwise one of: blocked, dns, connect, tls, timeout, too_large,
    /// redirect_blocked, protocol, cancelled.
    std::string code;
    std::string error;  ///< what happened, for the resource and the server log
    std::string url;    ///< the URL that answered (after redirects)
    int redirects = 0;
};

/// Which allow-list entry covers a URL (the first request and each redirect), or nullptr.
using Authorizer = std::function<const AllowEntry *(const Url &)>;

/// Lets another thread abort a request: the socket in use is shut down, which wakes a blocked
/// connect, send or receive. (A name lookup cannot be interrupted; it ends by itself.)
class Cancel {
  public:
    void cancel();
    bool cancelled() const;
    /// Registers the socket in use; false (and nothing registered) when already cancelled.
    bool attach(std::uint64_t socket);
    void detach();

  private:
    mutable std::mutex m_;
    std::uint64_t socket_ = ~std::uint64_t{0};
    bool cancelled_ = false;
};

/// The client's TLS context: the operating system's trusted roots plus the certificates of `caFile`
/// (PEM, optional), TLS 1.2 or later, peer verification required. Throws std::runtime_error.
std::shared_ptr<tls::Context> makeTrust(const std::string &caFile);

/// Runs one request. Never throws. `trust` may be null when no https:// URL can be allowed.
Response fetch(const Request &request, const Authorizer &authorize, SSL_CTX *trust, Cancel *cancel = nullptr);

} // namespace sixm::httpout
