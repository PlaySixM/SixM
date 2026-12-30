#pragma once
// A011: SixM account join tokens (contract with the UI library, docs/ui/ACCOUNTS.md in MSix).
// A join token is a JWT signed by the account service with Ed25519 ("EdDSA", key id in the
// header); its public keys are a JWKS at {issuer}/api/auth/jwks. The server accepts a token
// only if the signature, issuer, audience, lifetime and the single-use token id (jti) all check
// out; the player is then "sixm:<sub>", permanently. A011 follow-up: the audience binds the token
// to the server's TLS key ("pin:sha256/..."), so a token a player gave one server is useless at
// any other, and token ids are consumed persistently (a restart does not reopen replays).
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::auth {

struct Config {
    std::string issuer;                  ///< exact, e.g. "https://accounts.example.com" (no trailing slash)
    std::string jwksUrl;                 ///< default {issuer}/api/auth/jwks
    std::string jwksFile;                ///< a fixed JWKS instead of fetching (offline, tests)
    std::vector<std::string> audiences;  ///< accepted aud values; a server accepts only "pin:<its TLS key pin>"
    std::int64_t skewS = 60;             ///< clock skew allowed on iat and nbf; expiry is strict
    std::int64_t maxLifetimeS = 600;     ///< exp - iat at most (the service issues 300)
    unsigned refreshS = 600;             ///< JWKS refresh interval
    std::size_t maxRecentTokens = 100000;
};

/// The optional claim "perks": what the account service says this account may be given on this server, for example
/// {"holder": 1798370000, "badge": false}. Only the network's own servers get it. It decides nothing about the login:
/// anything not understood counts as absent.
struct Perks {
    std::int64_t holder = 0;  ///< Unix seconds: since when the account has been a holder without a break; 0: it is not
    bool badge = true;        ///< false: the player does not want to be shown as one
};

struct Player {
    std::string sub, name, jti;
    std::int64_t iat = 0, exp = 0;
    Perks perks;
};

/// Persistent single use (A011 follow-up): records a token id until `exp`, atomically.
/// Returns 1 if this is its first use, 0 if it was used before, -1 if it cannot be recorded
/// (the login is then refused: fail closed). Without one, an in-memory cache is used.
using Consume = std::function<int(const std::string &jti, std::int64_t exp, std::int64_t now)>;

/// Refusal: `code` is one of malformed, bad_signature, unknown_key, wrong_issuer,
/// wrong_audience, expired, not_yet_valid, replayed, unavailable.
struct Outcome {
    bool ok = false;
    std::string code, message;
    Player player;
};

class Verifier {
  public:
    explicit Verifier(Config config);
    ~Verifier();
    Verifier(const Verifier &) = delete;
    Verifier &operator=(const Verifier &) = delete;
    /// Loads the JWKS file, or fetches the JWKS once now and then in the background.
    void start();
    /// Verifies a token at `nowS` (Unix seconds). A token that passes is remembered (jti)
    /// until it expires, so the same token is refused the second time.
    Outcome verify(std::string_view token, std::int64_t nowS);
    /// Local preflight before asynchronous issuer status checks. Does not consume the ticket.
    Outcome inspect(std::string_view token, std::int64_t nowS);
    /// Replaces the keys from JWKS JSON (also used by tests). Returns the number of usable keys.
    std::size_t loadJwks(std::string_view json);
    /// The audiences accepted from now on (set before players can join).
    void setAudiences(std::vector<std::string> audiences);
    /// Where token ids are consumed (default: in memory, lost on restart).
    void setConsumer(Consume consume);
    std::size_t keyCount() const;
    const Config &config() const;
    /// The last JWKS fetch error ("" when the last fetch worked).
    std::string fetchError() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// Codes a client may retry (the keys were just refreshed).
inline bool retryable(std::string_view code) { return code == "unknown_key" || code == "unavailable"; }

} // namespace sixm::auth
