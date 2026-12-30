#include "server/auth.hpp"
#include "shared/http.hpp"

#include <msix/server/json.hpp>
#include <openssl/err.h>
#include <openssl/evp.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>

namespace sixm::auth {
namespace srv = msix::server;
namespace {

using Clock = std::chrono::steady_clock;

struct KeyFree {
    void operator()(EVP_PKEY *k) const { EVP_PKEY_free(k); }
};
using Key = std::unique_ptr<EVP_PKEY, KeyFree>;

bool base64urlDecode(std::string_view in, std::string &out) {
    out.clear();
    if (in.empty() || in.size() % 4 == 1)
        return false;
    std::uint32_t acc = 0;
    int bits = 0;
    for (char c : in) {
        int v;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '-') v = 62;
        else if (c == '_') v = 63;
        else return false; // no padding, no standard alphabet
        acc = (acc << 6) | static_cast<std::uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((acc >> bits) & 0xff));
        }
    }
    return true;
}

const srv::Json *member(const srv::Json &o, std::string_view k) { return o.is_object() ? o.find(k) : nullptr; }
std::string str(const srv::Json &o, std::string_view k) {
    const srv::Json *v = member(o, k);
    return v && v->is_string() ? v->as_string() : std::string();
}
bool integer(const srv::Json &o, std::string_view k, std::int64_t &out) {
    const srv::Json *v = member(o, k);
    if (!v || !v->is_number())
        return false;
    out = v->as_int();
    return true;
}

/// Count of UTF-8 code points, or -1 if the text is not valid UTF-8 or has control characters.
long codePoints(std::string_view s) {
    long n = 0;
    for (size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        size_t len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (len == 0 || i + len > s.size())
            return -1;
        if (len == 1 && (c < 0x20 || c == 0x7f))
            return -1;
        for (size_t k = 1; k < len; ++k)
            if ((static_cast<unsigned char>(s[i + k]) & 0xc0) != 0x80)
                return -1;
        i += len;
        ++n;
    }
    return n;
}

bool validSub(std::string_view s) {
    if (s.size() < 10 || s.size() > 36 || s.substr(0, 4) != "sxm_")
        return false;
    return std::all_of(s.begin() + 4, s.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); });
}
bool validJti(std::string_view s) {
    return s.size() >= 8 && s.size() <= 128 &&
           std::all_of(s.begin(), s.end(), [](char c) { return c > 0x20 && c < 0x7f; });
}

/// The claim "perks", leniently: a wrong type, a time before 2001 or in the future, and unknown keys are ignored.
Perks perksOf(const srv::Json &claims, std::int64_t now, std::int64_t skewS) {
    Perks out;
    const srv::Json *perks = member(claims, "perks");
    if (!perks) return out;
    if (const srv::Json *holder = member(*perks, "holder"); holder && holder->is_int())
        if (const auto since = holder->as_int(); since >= 1000000000 && since <= now + skewS) out.holder = since;
    if (const srv::Json *badge = member(*perks, "badge"); badge && badge->is_bool()) out.badge = badge->as_bool();
    return out;
}

Outcome refuse(std::string code, std::string message) {
    Outcome o;
    o.code = std::move(code);
    o.message = std::move(message);
    return o;
}

} // namespace

struct Verifier::Impl {
    Config cfg;
    mutable std::mutex keysMutex;
    std::map<std::string, Key> keys; // kid -> Ed25519 public key
    std::string lastFetchError;
    std::mutex recentMutex;
    std::map<std::string, std::int64_t> recent; // jti -> exp (in-memory fallback)
    Consume consume;
    // Background JWKS refresh.
    std::mutex wakeMutex;
    std::condition_variable wake;
    bool stopping = false, refreshWanted = false;
    Clock::time_point lastForced{};
    std::thread fetcher;

    std::size_t load(std::string_view json) {
        auto doc = srv::Json::parse(json);
        if (!doc || !doc.value().is_object())
            return 0;
        const srv::Json *list = doc.value().find("keys");
        if (!list || !list->is_array())
            return 0;
        std::map<std::string, Key> fresh;
        for (const srv::Json &k : list->as_array()) {
            // Ed25519 signing keys only; other entries (other curves, encryption keys) are ignored.
            if (str(k, "kty") != "OKP" || str(k, "crv") != "Ed25519")
                continue;
            if (const auto use = str(k, "use"); !use.empty() && use != "sig")
                continue;
            if (const auto alg = str(k, "alg"); !alg.empty() && alg != "EdDSA")
                continue;
            const std::string kid = str(k, "kid");
            std::string x;
            if (kid.empty() || kid.size() > 256 || !base64urlDecode(str(k, "x"), x) || x.size() != 32)
                continue;
            Key key(EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr,
                                                reinterpret_cast<const unsigned char *>(x.data()), x.size()));
            if (key)
                fresh[kid] = std::move(key);
        }
        if (fresh.empty())
            return 0;
        std::lock_guard lock(keysMutex);
        keys = std::move(fresh);
        return keys.size();
    }

    std::string jwksUrl() const { return cfg.jwksUrl.empty() ? cfg.issuer + "/api/auth/jwks" : cfg.jwksUrl; }

    void fetchOnce() {
        std::string error;
        try {
            const auto url = http::parseUrl(jwksUrl());
            auto r = http::request(url, "GET", "", {"Accept: application/json"}, "", 5000, true);
            if (r.status == 200) {
                if (load(r.body) == 0)
                    error = "no Ed25519 signing keys in the JWKS";
            } else
                error = r.error.empty() ? "JWKS request returned HTTP " + std::to_string(r.status) : r.error;
        } catch (const std::exception &e) {
            error = e.what();
        }
        std::lock_guard lock(keysMutex);
        lastFetchError = error;
    }

    void run() {
        std::unique_lock lock(wakeMutex);
        while (!stopping) {
            wake.wait_for(lock, std::chrono::seconds(cfg.refreshS), [&] { return stopping || refreshWanted; });
            if (stopping)
                break;
            refreshWanted = false;
            lock.unlock();
            fetchOnce();
            lock.lock();
        }
    }

    /// An unknown kid may mean the keys were rotated: refresh in the background, at most once
    /// every 30 s, so random kids cannot make the server hammer the account service.
    void requestRefresh() {
        if (!cfg.jwksFile.empty())
            return;
        std::lock_guard lock(wakeMutex);
        const auto now = Clock::now();
        if (lastForced != Clock::time_point{} && now - lastForced < std::chrono::seconds(30))
            return;
        lastForced = now;
        refreshWanted = true;
        wake.notify_all();
    }

    /// Remembers a jti until its token expires; 0 if it was seen already, -1 if it cannot be kept.
    int remember(const std::string &jti, std::int64_t exp, std::int64_t now) {
        if (consume)
            return consume(jti, exp, now);
        std::lock_guard lock(recentMutex);
        for (auto it = recent.begin(); it != recent.end();)
            it = it->second + cfg.skewS < now ? recent.erase(it) : std::next(it);
        if (recent.count(jti))
            return 0;
        if (recent.size() >= cfg.maxRecentTokens)
            return -1;
        recent.emplace(jti, exp);
        return 1;
    }
};

Verifier::Verifier(Config config) : impl_(std::make_unique<Impl>()) {
    impl_->cfg = std::move(config);
    while (!impl_->cfg.issuer.empty() && impl_->cfg.issuer.back() == '/')
        impl_->cfg.issuer.pop_back();
}

Verifier::~Verifier() {
    {
        std::lock_guard lock(impl_->wakeMutex);
        impl_->stopping = true;
    }
    impl_->wake.notify_all();
    if (impl_->fetcher.joinable())
        impl_->fetcher.join();
}

const Config &Verifier::config() const { return impl_->cfg; }
std::size_t Verifier::loadJwks(std::string_view json) { return impl_->load(json); }
void Verifier::setAudiences(std::vector<std::string> audiences) { impl_->cfg.audiences = std::move(audiences); }
void Verifier::setConsumer(Consume consume) { impl_->consume = std::move(consume); }
std::size_t Verifier::keyCount() const {
    std::lock_guard lock(impl_->keysMutex);
    return impl_->keys.size();
}
std::string Verifier::fetchError() const {
    std::lock_guard lock(impl_->keysMutex);
    return impl_->lastFetchError;
}

void Verifier::start() {
    if (!impl_->cfg.jwksFile.empty()) {
        std::ifstream in(impl_->cfg.jwksFile, std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        if (!in || impl_->load(ss.str()) == 0)
            throw std::runtime_error("auth: no Ed25519 keys in " + impl_->cfg.jwksFile);
        return;
    }
    impl_->fetchOnce(); // the first fetch happens before players can join
    impl_->fetcher = std::thread([this] { impl_->run(); });
}

Outcome Verifier::inspect(std::string_view token, std::int64_t now) {
    const Config &cfg = impl_->cfg;
    if (token.size() > 4000)
        return refuse("malformed", "the join token is too long");
    const auto d1 = token.find('.');
    const auto d2 = d1 == std::string_view::npos ? d1 : token.find('.', d1 + 1);
    if (d1 == std::string_view::npos || d2 == std::string_view::npos || token.find('.', d2 + 1) != std::string_view::npos)
        return refuse("malformed", "a join token has three parts");
    std::string headerText, payloadText, signature;
    if (!base64urlDecode(token.substr(0, d1), headerText) || !base64urlDecode(token.substr(d1 + 1, d2 - d1 - 1), payloadText) ||
        !base64urlDecode(token.substr(d2 + 1), signature))
        return refuse("malformed", "the join token is not base64url");
    auto header = srv::Json::parse(headerText);
    if (!header || !header.value().is_object())
        return refuse("malformed", "the join token header is not JSON");
    // Only EdDSA: "none", HMAC and every other algorithm are refused before anything else.
    if (str(header.value(), "alg") != "EdDSA")
        return refuse("bad_signature", "join tokens must be signed with EdDSA");
    if (member(header.value(), "crit"))
        return refuse("malformed", "critical header extensions are not supported");
    const std::string kid = str(header.value(), "kid");
    if (signature.size() != 64)
        return refuse("bad_signature", "an Ed25519 signature has 64 bytes");

    // ---- signature (before any claim is trusted) ------------------------------------------
    bool known = false, valid = false;
    {
        std::lock_guard lock(impl_->keysMutex);
        if (auto it = impl_->keys.find(kid); it != impl_->keys.end()) {
            known = true;
            EVP_MD_CTX *ctx = EVP_MD_CTX_new();
            const std::string_view signedPart = token.substr(0, d2);
            valid = ctx && EVP_DigestVerifyInit(ctx, nullptr, nullptr, nullptr, it->second.get()) == 1 &&
                    EVP_DigestVerify(ctx, reinterpret_cast<const unsigned char *>(signature.data()), signature.size(),
                                     reinterpret_cast<const unsigned char *>(signedPart.data()), signedPart.size()) == 1;
            EVP_MD_CTX_free(ctx);
            ERR_clear_error(); // a failed check must not leave errors for TLS calls on this thread
        }
    }
    if (!known) {
        impl_->requestRefresh();
        return refuse("unknown_key", "the server does not know this signing key yet; try again in a few seconds");
    }
    if (!valid)
        return refuse("bad_signature", "the join token signature is invalid");

    // ---- claims ------------------------------------------------------------------------------
    auto payload = srv::Json::parse(payloadText);
    if (!payload || !payload.value().is_object())
        return refuse("malformed", "the join token claims are not JSON");
    const srv::Json &c = payload.value();
    if (str(c, "iss") != cfg.issuer)
        return refuse("wrong_issuer", "the join token was issued by another account service");
    bool forUs = false;
    if (const srv::Json *aud = member(c, "aud")) {
        auto match = [&](const srv::Json &a) {
            return a.is_string() && std::find(cfg.audiences.begin(), cfg.audiences.end(), a.as_string()) != cfg.audiences.end();
        };
        if (aud->is_array()) {
            for (const auto &a : aud->as_array())
                forUs = forUs || match(a);
        } else
            forUs = match(*aud);
    }
    if (!forUs)
        return refuse("wrong_audience", "the join token is bound to another server's key");
    Player p;
    std::int64_t nbf = 0;
    if (!integer(c, "exp", p.exp) || !integer(c, "iat", p.iat))
        return refuse("malformed", "the join token has no exp or iat");
    if (p.iat < 0 || p.exp <= p.iat || p.exp - p.iat > cfg.maxLifetimeS)
        return refuse("malformed", "the join token lifetime is not allowed");
    if (now >= p.exp)
        return refuse("expired", "the join token has expired; get a new one");
    if (p.iat > now + cfg.skewS || (integer(c, "nbf", nbf) && nbf > now + cfg.skewS))
        return refuse("not_yet_valid", "the join token is not valid yet (check the clock)");
    p.sub = str(c, "sub");
    if (!validSub(p.sub))
        return refuse("malformed", "the join token has no valid player id");
    p.name = str(c, "name");
    if (const long n = codePoints(p.name); n < 1 || n > 24)
        return refuse("malformed", "the join token has no valid display name");
    p.jti = str(c, "jti");
    if (!validJti(p.jti))
        return refuse("malformed", "the join token has no valid token id");
    p.perks = perksOf(c, now, cfg.skewS);
    return {true, {}, {}, std::move(p)};
}

Outcome Verifier::verify(std::string_view token, std::int64_t now) {
    auto outcome = inspect(token, now);
    if (!outcome.ok) return outcome;
    const Player &p = outcome.player;
    const int fresh = impl_->remember(p.jti, p.exp, now);
    if (fresh == 0)
        return refuse("replayed", "this join token was already used; get a new one");
    if (fresh < 0)
        return refuse("unavailable", "too many recent logins; try again shortly");
    return outcome;
}

} // namespace sixm::auth
