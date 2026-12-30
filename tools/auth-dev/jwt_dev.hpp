#pragma once
// A011 test support: an Ed25519 key, its JWKS and signed join tokens, shaped like the SixM
// account service's (Better Auth: header {"alg":"EdDSA","kid":...}, no typ). Tests and the
// sixm-auth-dev tool only; never part of a server or client.
#include <openssl/evp.h>
#include <openssl/pem.h>

#include <cstdint>
#include <stdexcept>
#include <string>

namespace sixm::authdev {

inline std::string b64url(const std::string &in) {
    static const char *t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    std::uint32_t acc = 0;
    int bits = 0;
    for (unsigned char c : in) {
        acc = (acc << 8) | c;
        bits += 8;
        while (bits >= 6) {
            bits -= 6;
            out.push_back(t[(acc >> bits) & 63]);
        }
    }
    if (bits > 0)
        out.push_back(t[(acc << (6 - bits)) & 63]);
    return out;
}

struct Key {
    EVP_PKEY *pkey = nullptr;
    std::string kid;
    Key() = default;
    Key(const Key &) = delete;
    Key &operator=(const Key &) = delete;
    Key(Key &&o) noexcept : pkey(o.pkey), kid(std::move(o.kid)) { o.pkey = nullptr; }
    ~Key() { EVP_PKEY_free(pkey); }

    static Key generate(std::string kid) {
        Key k;
        k.pkey = EVP_PKEY_Q_keygen(nullptr, nullptr, "ED25519");
        if (!k.pkey)
            throw std::runtime_error("cannot generate an Ed25519 key");
        k.kid = std::move(kid);
        return k;
    }
    static Key fromPem(const std::string &pem, std::string kid) {
        Key k;
        BIO *b = BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size()));
        k.pkey = PEM_read_bio_PrivateKey(b, nullptr, nullptr, nullptr);
        BIO_free(b);
        if (!k.pkey)
            throw std::runtime_error("not an Ed25519 private key");
        k.kid = std::move(kid);
        return k;
    }
    std::string pem() const {
        BIO *b = BIO_new(BIO_s_mem());
        PEM_write_bio_PrivateKey(b, pkey, nullptr, nullptr, 0, nullptr, nullptr);
        char *data = nullptr;
        const long n = BIO_get_mem_data(b, &data);
        std::string s(data, static_cast<size_t>(n));
        BIO_free(b);
        return s;
    }
    /// {"kty":"OKP","crv":"Ed25519","x":...,"kid":...,"alg":"EdDSA"}
    std::string jwk() const {
        unsigned char raw[32];
        size_t len = sizeof raw;
        EVP_PKEY_get_raw_public_key(pkey, raw, &len);
        return "{\"alg\":\"EdDSA\",\"kty\":\"OKP\",\"crv\":\"Ed25519\",\"x\":\"" +
               b64url(std::string(reinterpret_cast<char *>(raw), len)) + "\",\"kid\":\"" + kid + "\"}";
    }
    std::string sign(const std::string &input) const {
        EVP_MD_CTX *ctx = EVP_MD_CTX_new();
        unsigned char sig[64];
        size_t len = sizeof sig;
        const bool ok = EVP_DigestSignInit(ctx, nullptr, nullptr, nullptr, pkey) == 1 &&
                        EVP_DigestSign(ctx, sig, &len, reinterpret_cast<const unsigned char *>(input.data()), input.size()) == 1;
        EVP_MD_CTX_free(ctx);
        if (!ok)
            throw std::runtime_error("signing failed");
        return std::string(reinterpret_cast<char *>(sig), len);
    }
};

/// A compact JWS over the given header and payload JSON.
inline std::string token(const Key &key, const std::string &header, const std::string &payload) {
    const std::string input = b64url(header) + "." + b64url(payload);
    return input + "." + b64url(key.sign(input));
}

struct Claims {
    std::string iss, aud, sub = "sxm_abc123def4", name = "Tester", jti;
    std::int64_t iat = 0, exp = 0;
};
inline std::string payload(const Claims &c) {
    return "{\"iss\":\"" + c.iss + "\",\"sub\":\"" + c.sub + "\",\"name\":\"" + c.name + "\",\"aud\":\"" + c.aud +
           "\",\"iat\":" + std::to_string(c.iat) + ",\"exp\":" + std::to_string(c.exp) + ",\"jti\":\"" + c.jti + "\"}";
}
inline std::string joinToken(const Key &key, const Claims &c) {
    return token(key, "{\"alg\":\"EdDSA\",\"kid\":\"" + key.kid + "\"}", payload(c));
}

} // namespace sixm::authdev
