// A011: join-token verification (server/auth.cpp). Every refusal code, the clock-skew edges,
// the replay cache, and a real token from the SixM account service (Better Auth, B005/B008).
#include "server/auth.hpp"
#include "tools/auth-dev/jwt_dev.hpp"

#include <fstream>
#include <functional>
#include <map>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using namespace sixm;

namespace {
int failures = 0, checks = 0;
void check(bool ok, const std::string &what) {
    ++checks;
    if (!ok) {
        ++failures;
        std::cout << "FAIL: " << what << "\n";
    }
}
std::string readAll(const std::string &p) {
    std::ifstream in(p, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}
std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' '))
        s.pop_back();
    return s;
}

const std::string kIss = "https://auth.example.test";
// A server accepts only its own TLS key as the audience (A011 follow-up).
const std::string kPin = "pin:sha256/LWBX9tsCDN4zz3/cg+4f0aqhrHyFahHulO0psy3WELU=";
const std::string kOtherPin = "pin:sha256/fkyQKEYqFElMLMY/SiIE8SbVFRDnO8iIHRpVxrthDrQ=";
const std::int64_t kNow = 1800000000;

struct Fixture {
    authdev::Key key = authdev::Key::generate("key-one");
    auth::Verifier verifier;
    int jti = 0;
    Fixture() : verifier(config()) { verifier.loadJwks("{\"keys\":[" + key.jwk() + "]}"); }
    static auth::Config config() {
        auth::Config c;
        c.issuer = kIss;
        c.audiences = {kPin};
        return c;
    }
    authdev::Claims claims() {
        authdev::Claims c;
        c.iss = kIss;
        c.aud = kPin;
        c.iat = kNow - 10;
        c.exp = c.iat + 300;
        c.jti = "jti-" + std::to_string(++jti) + "-abcdefgh";
        return c;
    }
    auth::Outcome verify(const authdev::Claims &c, std::int64_t at = kNow) { return verifier.verify(authdev::joinToken(key, c), at); }
};

std::string code(const auth::Outcome &o) { return o.ok ? "ok" : o.code; }
} // namespace

int main(int argc, char **argv) {
    const std::string fixtures = argc > 1 ? argv[1] : "tests/fixtures/better-auth";

    { // a valid token, and the identity it gives
        Fixture f;
        auto o = f.verify(f.claims());
        check(o.ok && o.player.sub == "sxm_abc123def4" && o.player.name == "Tester", "valid token accepted with sub and name");
    }
    { // single use
        Fixture f;
        auto c = f.claims();
        auto signedToken = authdev::joinToken(f.key, c);
        check(f.verifier.inspect(signedToken, kNow).ok && f.verifier.inspect(signedToken, kNow).ok, "preflight does not consume a token");
        check(f.verify(c).ok, "first use accepted");
        check(code(f.verify(c)) == "replayed", "the same token again is replayed");
        check(code(f.verify(c, c.exp + 61)) == "expired", "an expired replay is refused as expired");
    }
    { // lifetime and clock skew
        Fixture f;
        auto c = f.claims();
        check(code(f.verify(c, c.exp)) == "expired", "expiry is exclusive even with clock skew");
        c = f.claims();
        check(code(f.verify(c, c.exp + 61)) == "expired", "61 s after exp is expired");
        c = f.claims();
        c.iat = kNow + 60;
        c.exp = c.iat + 300;
        check(f.verify(c).ok, "iat 60 s in the future is inside the skew");
        c = f.claims();
        c.iat = kNow + 61;
        c.exp = c.iat + 300;
        check(code(f.verify(c)) == "not_yet_valid", "iat 61 s in the future is not yet valid");
        c = f.claims();
        c.exp = c.iat + 601;
        check(code(f.verify(c)) == "malformed", "a lifetime over 600 s is refused");
        c = f.claims();
        c.exp = c.iat;
        check(code(f.verify(c)) == "malformed", "exp equal to iat is refused");
    }
    { // issuer and audience
        Fixture f;
        auto c = f.claims();
        c.iss = kIss + "/";
        check(code(f.verify(c)) == "wrong_issuer", "the issuer is compared exactly (trailing slash)");
        c = f.claims();
        c.iss = "https://evil.example.test";
        check(code(f.verify(c)) == "wrong_issuer", "another issuer is refused");
        c = f.claims();
        c.aud = kOtherPin;
        check(code(f.verify(c)) == "wrong_audience", "a token bound to another server's key is refused (B008-1)");
        c = f.claims();
        c.aud = "sixm-test-server";
        check(code(f.verify(c)) == "wrong_audience", "a server_id audience is no longer accepted");
        c = f.claims();
        c.aud = "addr:203.0.113.7:30120";
        check(code(f.verify(c)) == "wrong_audience", "an addr:host:port audience is no longer accepted");
        c = f.claims();
        c.aud = "PIN:" + kPin.substr(4);
        check(code(f.verify(c)) == "wrong_audience", "the pin audience is compared exactly");
        auto t = authdev::token(f.key, "{\"alg\":\"EdDSA\",\"kid\":\"key-one\"}",
                                "{\"iss\":\"" + kIss + "\",\"sub\":\"sxm_abc123def4\",\"name\":\"T\",\"aud\":[\"x\",\"" + kPin + "\"],\"iat\":" +
                                    std::to_string(kNow) + ",\"exp\":" + std::to_string(kNow + 300) + ",\"jti\":\"array-aud-1\"}");
        check(f.verifier.verify(t, kNow).ok, "an audience array containing this server's pin is accepted");
        auth::Verifier unbound(Fixture::config());
        unbound.setAudiences({});
        unbound.loadJwks("{\"keys\":[" + f.key.jwk() + "]}");
        check(code(unbound.verify(authdev::joinToken(f.key, f.claims()), kNow)) == "wrong_audience",
              "a server that has not bound its key accepts no token");
    }
    { // persistent single use: a token used before a restart is refused after it
        std::map<std::string, std::int64_t> store; // stands in for the server's database table
        auto consumer = [&store](const std::string &jti, std::int64_t exp, std::int64_t) { return store.emplace(jti, exp).second ? 1 : 0; };
        Fixture f;
        f.verifier.setConsumer(consumer);
        auto c = f.claims();
        check(f.verify(c).ok, "first use recorded in the persistent store");
        auth::Verifier restarted(Fixture::config());
        restarted.setConsumer(consumer);
        restarted.loadJwks("{\"keys\":[" + f.key.jwk() + "]}");
        check(code(restarted.verify(authdev::joinToken(f.key, c), kNow)) == "replayed", "after a restart the same token is replayed");
        restarted.setConsumer([](const std::string &, std::int64_t, std::int64_t) { return -1; });
        check(code(restarted.verify(authdev::joinToken(f.key, f.claims()), kNow)) == "unavailable",
              "a store that cannot record refuses the login (fails closed)");
    }
    { // signatures and algorithms
        Fixture f;
        auto c = f.claims();
        auto t = authdev::joinToken(f.key, c);
        const auto d1 = t.find('.'), d2 = t.find('.', d1 + 1);
        auto evil = c;
        evil.sub = "sxm_attacker01";
        check(code(f.verifier.verify(t.substr(0, d1 + 1) + authdev::b64url(authdev::payload(evil)) + t.substr(d2), kNow)) == "bad_signature",
              "changed claims with the old signature are refused");
        auto other = authdev::Key::generate("key-one"); // same kid, different key
        check(code(f.verifier.verify(authdev::joinToken(other, f.claims()), kNow)) == "bad_signature", "a token signed by another key is refused");
        const std::string body = authdev::b64url(authdev::payload(f.claims()));
        check(code(f.verifier.verify(authdev::b64url("{\"alg\":\"none\",\"kid\":\"key-one\"}") + "." + body + ".", kNow)) != "ok",
              "alg none is refused");
        check(code(f.verifier.verify(authdev::token(f.key, "{\"alg\":\"HS256\",\"kid\":\"key-one\"}", authdev::payload(f.claims())), kNow)) ==
                  "bad_signature",
              "HS256 is refused");
        check(code(f.verifier.verify(authdev::token(f.key, "{\"alg\":\"EdDSA\",\"kid\":\"key-one\",\"crit\":[\"x\"]}", authdev::payload(f.claims())), kNow)) ==
                  "malformed",
              "critical header extensions are refused");
    }
    { // unknown key, then rotation
        Fixture f;
        auto rotated = authdev::Key::generate("key-two");
        check(code(f.verifier.verify(authdev::joinToken(rotated, f.claims()), kNow)) == "unknown_key", "an unknown kid is unknown_key (retryable)");
        f.verifier.loadJwks("{\"keys\":[" + f.key.jwk() + "," + rotated.jwk() + "]}");
        check(f.verifier.verify(authdev::joinToken(rotated, f.claims()), kNow).ok, "after the JWKS refresh the new key works");
        check(auth::retryable("unknown_key") && !auth::retryable("expired"), "unknown_key is retryable, expired is not");
    }
    { // claims shape
        Fixture f;
        auto c = f.claims();
        c.sub = "sxm_ABC123DEF4";
        check(code(f.verify(c)) == "malformed", "upper-case player ids are refused");
        c = f.claims();
        c.sub = "steam:123";
        check(code(f.verify(c)) == "malformed", "non-SixM subjects are refused");
        c = f.claims();
        c.name = "\xC3\x89lodie \xE5\xB1\xB1\xE7\x94\xB0 \xD0\x90\xD0\xBD\xD0\xBD\xD0\xB0"; // Élodie 山田 Анна (14 code points)
        check(f.verify(c).ok, "a Unicode display name is accepted");
        c = f.claims();
        c.name = std::string(24, 'a');
        check(f.verify(c).ok, "a 24-character name is accepted");
        c = f.claims();
        c.name = std::string(25, 'a');
        check(code(f.verify(c)) == "malformed", "a 25-character name is refused");
        c = f.claims();
        c.name = "bad\\u0001name";
        check(code(f.verify(c)) == "malformed", "control characters in the name are refused");
        c = f.claims();
        c.jti = "short";
        check(code(f.verify(c)) == "malformed", "a jti shorter than 8 characters is refused");
        check(code(f.verifier.verify("abc.def", kNow)) == "malformed", "two parts are malformed");
        check(code(f.verifier.verify("a+b.c/d.e=f", kNow)) == "malformed", "standard base64 is malformed");
        check(code(f.verifier.verify(std::string(5000, 'a'), kNow)) == "malformed", "oversized tokens are malformed");
    }
    { // the optional claim "perks": understood or ignored, never a reason to refuse
        Fixture f;
        const auto with = [&](const std::string &extra) {
            std::string body = authdev::payload(f.claims());
            body.insert(body.size() - 1, extra);
            return f.verifier.verify(authdev::token(f.key, "{\"alg\":\"EdDSA\",\"kid\":\"key-one\"}", body), kNow);
        };
        const auto since = [&](const std::string &perks) {
            const auto o = with(",\"perks\":" + perks);
            return o.ok ? o.player.perks.holder : -1;
        };
        auto o = with("");
        check(o.ok && o.player.perks.holder == 0 && o.player.perks.badge, "no perks claim: joins, no perks");
        o = with(",\"perks\":{\"holder\":1798370000}");
        check(o.ok && o.player.perks.holder == 1798370000 && o.player.perks.badge && o.player.sub == "sxm_abc123def4", "a holder since then");
        o = with(",\"perks\":{\"badge\":false,\"later\":[{\"x\":1}],\"holder\":1798370000}");
        check(o.ok && o.player.perks.holder == 1798370000 && !o.player.perks.badge, "the hidden badge; unknown keys are ignored");
        o = with(",\"perks\":{\"holder\":1798370000,\"badge\":\"no\"}");
        check(o.ok && o.player.perks.badge, "a badge of a wrong type is ignored");
        for (const char *odd : {"null", "true", "1798370000", "\"holder\"", "[]", "[1798370000]", "{}", "{\"holder\":null}", "{\"holder\":true}",
                                "{\"holder\":\"1798370000\"}", "{\"holder\":1798370000.5}", "{\"holder\":{}}", "{\"holder\":[1798370000]}",
                                "{\"holder\":0}", "{\"holder\":1}", "{\"holder\":-1798370000}", "{\"holder\":-9223372036854775808}",
                                "{\"holder\":9223372036854775807}", "{\"holder\":99999999999999999999999999}", "{\"holder\":1e300}",
                                "{\"holder\":1798370000000}", "{\"HOLDER\":1798370000}"})
            check(since(odd) == 0, std::string("joins without perks: ") + odd);
        check(since("{\"holder\":" + std::to_string(kNow + 60) + "}") == kNow + 60, "a clock a little ahead is inside the skew");
        check(since("{\"holder\":" + std::to_string(kNow + 61) + "}") == 0, "a time in the future is ignored");
        o = with(",\"holder\":1798370000");
        check(o.ok && o.player.perks.holder == 0, "only inside perks");
    }
    { // the replay cache is bounded and forgets expired tokens
        auth::Config cfg = Fixture::config();
        cfg.maxRecentTokens = 2;
        auth::Verifier v(cfg);
        auto key = authdev::Key::generate("k");
        v.loadJwks("{\"keys\":[" + key.jwk() + "]}");
        auto make = [&](const std::string &jti, std::int64_t iat) {
            authdev::Claims c;
            c.iss = kIss;
            c.aud = kPin;
            c.iat = iat;
            c.exp = iat + 300;
            c.jti = jti;
            return authdev::joinToken(key, c);
        };
        check(v.verify(make("first-token", kNow), kNow).ok && v.verify(make("second-token", kNow), kNow).ok, "two tokens fill the cache");
        check(code(v.verify(make("third-token", kNow), kNow)) == "unavailable", "a full cache refuses (fails closed)");
        check(v.verify(make("fourth-token", kNow + 400), kNow + 400).ok, "expired entries are forgotten");
    }
    { // a real token from the SixM account service (Better Auth 1.7.30, the UI library's fixture)
        const std::string jwks = readAll(fixtures + "/jwks.json"), token = trim(readAll(fixtures + "/token.txt"));
        const std::int64_t iat = std::stoll(trim(readAll(fixtures + "/iat.txt")));
        auth::Config cfg;
        cfg.issuer = "http://127.0.0.1:8787";
        cfg.audiences = {"sixm-a011-test"};
        auth::Verifier v(cfg);
        check(v.loadJwks(jwks) == 1, "the account service's JWKS has one Ed25519 key");
        auto o = v.verify(token, iat + 5);
        check(o.ok && o.player.sub == "sxm_dkt75jc65t" && o.player.name == "Fixture 9ggfam",
              "the account service's join token verifies (" + code(o) + ")");
        check(code(v.verify(token, iat + 5)) == "replayed", "and only once");
        auth::Verifier late(cfg);
        late.loadJwks(jwks);
        check(code(late.verify(token, iat + 300 + 61)) == "expired", "and expires 5 minutes after issue");
        cfg.audiences = {"another-server"};
        auth::Verifier other(cfg);
        other.loadJwks(jwks);
        check(code(other.verify(token, iat + 5)) == "wrong_audience", "and is refused by another server");
    }
    { // a real key-bound token from the account service (the UI library, B009): aud = "pin:<server key>"
        const std::string dir = fixtures + "-pin";
        const std::string jwks = readAll(dir + "/jwks.json"), token = trim(readAll(dir + "/token.txt"));
        const std::int64_t iat = std::stoll(trim(readAll(dir + "/iat.txt")));
        const std::string pin = "pin:sha256/AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA="; // the fixture's test-only server key
        auth::Config cfg;
        cfg.issuer = "http://127.0.0.1:8787";
        cfg.audiences = {pin};
        auth::Verifier v(cfg);
        check(v.loadJwks(jwks) == 1, "the key-bound fixture's JWKS has one Ed25519 key");
        auto o = v.verify(token, iat + 5);
        check(o.ok && o.player.sub == "sxm_8dfrheh4kh" && o.player.name == "Fixture pf28gl",
              "the account service's key-bound join token verifies at the server with that key (" + code(o) + ")");
        check(code(v.verify(token, iat + 5)) == "replayed", "and only once");
        auth::Verifier other(cfg);
        other.setAudiences({kPin}); // a server with another key
        other.loadJwks(jwks);
        check(code(other.verify(token, iat + 5)) == "wrong_audience", "and is refused by a server with another key");
        auth::Verifier byId(cfg);
        byId.setAudiences({"sixm-a011-test"}); // a server that would trust a claimed server_id
        byId.loadJwks(jwks);
        check(code(byId.verify(token, iat + 5)) == "wrong_audience", "a pin audience never matches a server_id");
        auth::Verifier late(cfg);
        late.loadJwks(jwks);
        check(code(late.verify(token, iat + 300 + 61)) == "expired", "and expires 5 minutes after issue");
    }
    std::cout << (failures ? "AUTH TESTS FAILED " : "AUTH TESTS PASSED ") << (checks - failures) << "/" << checks << "\n";
    return failures ? 1 : 0;
}
