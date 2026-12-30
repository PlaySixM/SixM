#include "shared/tls.hpp"

#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#include <wincrypt.h>
#pragma comment(lib, "crypt32.lib")
#else
#include <sys/stat.h>
#endif

namespace fs = std::filesystem;

namespace sixm::tls {
namespace {

[[noreturn]] void fail(const std::string &what) { throw std::runtime_error("TLS: " + what + lastError()); }

std::string base64(const unsigned char *data, size_t n) {
    std::string out(4 * ((n + 2) / 3) + 1, '\0');
    const int len = EVP_EncodeBlock(reinterpret_cast<unsigned char *>(out.data()), data, static_cast<int>(n));
    out.resize(len > 0 ? static_cast<size_t>(len) : 0);
    return out;
}

/// Reads a PEM file into memory (handles non-ASCII Windows paths, unlike fopen).
std::string readFile(const fs::path &p) {
    std::FILE *f = nullptr;
#if defined(_WIN32)
    _wfopen_s(&f, p.c_str(), L"rb");
#else
    f = std::fopen(p.c_str(), "rb");
#endif
    if (!f)
        throw std::runtime_error("TLS: cannot read " + p.string());
    std::string data;
    char buf[4096];
    for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;)
        data.append(buf, n);
    std::fclose(f);
    if (data.size() > 1 << 20)
        throw std::runtime_error("TLS: " + p.string() + " is too large");
    return data;
}

void writeFile(const fs::path &p, const std::string &data, bool secret) {
    const fs::path tmp = p.string() + ".tmp";
    std::FILE *f = nullptr;
#if defined(_WIN32)
    (void)secret; // the key inherits the ACL of the server's data folder (the service account's)
    _wfopen_s(&f, tmp.c_str(), L"wb");
#else
    // The key is created readable by the owner only.
    const mode_t old = umask(secret ? 077 : 022);
    f = std::fopen(tmp.c_str(), "wb");
    umask(old);
#endif
    if (!f || std::fwrite(data.data(), 1, data.size(), f) != data.size()) {
        if (f)
            std::fclose(f);
        throw std::runtime_error("TLS: cannot write " + p.string());
    }
    std::fclose(f);
    fs::rename(tmp, p);
}

std::string pemOf(EVP_PKEY *key) {
    BIO *b = BIO_new(BIO_s_mem());
    PEM_write_bio_PrivateKey(b, key, nullptr, nullptr, 0, nullptr, nullptr);
    char *data = nullptr;
    const long n = BIO_get_mem_data(b, &data);
    std::string s(data, static_cast<size_t>(n));
    BIO_free(b);
    return s;
}
std::string pemOf(X509 *cert) {
    BIO *b = BIO_new(BIO_s_mem());
    PEM_write_bio_X509(b, cert);
    char *data = nullptr;
    const long n = BIO_get_mem_data(b, &data);
    std::string s(data, static_cast<size_t>(n));
    BIO_free(b);
    return s;
}

/// A self-signed ECDSA P-256 certificate, valid ten years (clients pin the key, not a CA).
void createSelfSigned(const fs::path &certFile, const fs::path &keyFile, const std::string &cn) {
    EVP_PKEY *key = EVP_EC_gen("P-256");
    if (!key)
        fail("cannot generate a key: ");
    X509 *x = X509_new();
    X509_set_version(x, 2);
    unsigned char serial[16];
    RAND_bytes(serial, sizeof serial);
    serial[0] &= 0x7f;
    BIGNUM *bn = BN_bin2bn(serial, sizeof serial, nullptr);
    BN_to_ASN1_INTEGER(bn, X509_get_serialNumber(x));
    BN_free(bn);
    X509_gmtime_adj(X509_getm_notBefore(x), -3600);
    X509_gmtime_adj(X509_getm_notAfter(x), 10L * 365 * 24 * 3600);
    X509_set_pubkey(x, key);
    X509_NAME *name = X509_get_subject_name(x);
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_UTF8, reinterpret_cast<const unsigned char *>(cn.c_str()), -1, -1, 0);
    X509_set_issuer_name(x, name);
    if (!X509_sign(x, key, EVP_sha256()))
        fail("cannot sign the certificate: ");
    std::error_code ec;
    fs::create_directories(keyFile.parent_path(), ec);
    writeFile(keyFile, pemOf(key), true);
    writeFile(certFile, pemOf(x), false);
    X509_free(x);
    EVP_PKEY_free(key);
}

} // namespace

std::string lastError() {
    std::string out;
    for (unsigned long e; (e = ERR_get_error()) != 0;) {
        char buf[256];
        ERR_error_string_n(e, buf, sizeof buf);
        if (!out.empty())
            out += "; ";
        out += buf;
    }
    return out;
}

Context::~Context() {
    if (ctx_)
        SSL_CTX_free(ctx_);
}

std::string pinOf(X509 *certificate) {
    if (!certificate)
        return {};
    unsigned char *der = nullptr;
    const int len = i2d_PUBKEY(X509_get0_pubkey(certificate), &der);
    if (len <= 0)
        return {};
    unsigned char hash[32];
    unsigned int hlen = 0;
    EVP_Digest(der, static_cast<size_t>(len), hash, &hlen, EVP_sha256(), nullptr);
    OPENSSL_free(der);
    return "sha256/" + base64(hash, hlen);
}

std::string peerPin(SSL *ssl) {
    X509 *peer = SSL_get1_peer_certificate(ssl);
    std::string pin = pinOf(peer);
    X509_free(peer);
    return pin;
}

void useSystemRoots(SSL_CTX *ctx) {
#if defined(_WIN32)
    X509_STORE *store = SSL_CTX_get_cert_store(ctx);
    for (const wchar_t *name : {L"ROOT", L"CA"}) {
        HCERTSTORE sys = CertOpenSystemStoreW(0, name);
        if (!sys)
            continue;
        for (PCCERT_CONTEXT c = nullptr; (c = CertEnumCertificatesInStore(sys, c)) != nullptr;) {
            const unsigned char *p = c->pbCertEncoded;
            if (X509 *x = d2i_X509(nullptr, &p, static_cast<long>(c->cbCertEncoded))) {
                X509_STORE_add_cert(store, x); // duplicates are ignored
                X509_free(x);
            }
        }
        CertCloseStore(sys, 0);
    }
    ERR_clear_error();
#else
    SSL_CTX_set_default_verify_paths(ctx);
#endif
}

std::shared_ptr<Context> serverContext(const ServerConfig &config) {
    fs::path certFile = config.certFile, keyFile = config.keyFile;
    if (certFile.empty()) {
        if (config.selfSignedDir.empty())
            throw std::runtime_error("TLS: a certificate (--tls-cert/--tls-key) or a self-signed key directory is needed");
        certFile = fs::path(config.selfSignedDir) / "server.crt";
        keyFile = fs::path(config.selfSignedDir) / "server.key";
        if (!fs::exists(certFile) || !fs::exists(keyFile))
            createSelfSigned(certFile, keyFile, config.commonName);
    } else if (keyFile.empty())
        throw std::runtime_error("TLS: --tls-key is required with --tls-cert");
    std::shared_ptr<Context> c(new Context);
    c->server_ = true;
    c->ctx_ = SSL_CTX_new(TLS_server_method());
    if (!c->ctx_)
        fail("cannot create a context: ");
    SSL_CTX_set_min_proto_version(c->ctx_, TLS1_3_VERSION);
    SSL_CTX_set_mode(c->ctx_, SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
    SSL_CTX_set_session_cache_mode(c->ctx_, SSL_SESS_CACHE_OFF);
    SSL_CTX_set_num_tickets(c->ctx_, 0);
    // Certificate (chain) and key from memory, so Windows paths with any characters work.
    const std::string certPem = readFile(certFile), keyPem = readFile(keyFile);
    BIO *cb = BIO_new_mem_buf(certPem.data(), static_cast<int>(certPem.size()));
    X509 *leaf = PEM_read_bio_X509(cb, nullptr, nullptr, nullptr);
    if (!leaf || SSL_CTX_use_certificate(c->ctx_, leaf) != 1)
        fail("cannot use the certificate " + certFile.string() + ": ");
    while (X509 *extra = PEM_read_bio_X509(cb, nullptr, nullptr, nullptr))
        SSL_CTX_add0_chain_cert(c->ctx_, extra);
    ERR_clear_error(); // end of the chain
    BIO_free(cb);
    BIO *kb = BIO_new_mem_buf(keyPem.data(), static_cast<int>(keyPem.size()));
    EVP_PKEY *key = PEM_read_bio_PrivateKey(kb, nullptr, nullptr, nullptr);
    BIO_free(kb);
    if (!key || SSL_CTX_use_PrivateKey(c->ctx_, key) != 1 || SSL_CTX_check_private_key(c->ctx_) != 1)
        fail("the key " + keyFile.string() + " does not match the certificate: ");
    EVP_PKEY_free(key);
    c->pin_ = pinOf(leaf);
    X509_free(leaf);
    return c;
}

std::shared_ptr<Context> clientContext(const ClientConfig &config) {
    if (!config.pin.empty() && config.pin.rfind("sha256/", 0) != 0)
        throw std::runtime_error("TLS: a pin looks like sha256/<base64> (the server prints it as \"pin\")");
    std::shared_ptr<Context> c(new Context);
    c->client_ = config;
    c->pin_ = config.pin;
    c->ctx_ = SSL_CTX_new(TLS_client_method());
    if (!c->ctx_)
        fail("cannot create a context: ");
    SSL_CTX_set_min_proto_version(c->ctx_, TLS1_3_VERSION);
    SSL_CTX_set_mode(c->ctx_, SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
    if (!config.ca.empty()) {
        if (config.ca == "system")
            useSystemRoots(c->ctx_);
        else {
            const std::string pem = readFile(config.ca);
            BIO *b = BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size()));
            int n = 0;
            while (X509 *x = PEM_read_bio_X509(b, nullptr, nullptr, nullptr)) {
                X509_STORE_add_cert(SSL_CTX_get_cert_store(c->ctx_), x);
                X509_free(x);
                ++n;
            }
            BIO_free(b);
            ERR_clear_error();
            if (n == 0)
                throw std::runtime_error("TLS: no certificates in " + config.ca);
        }
        SSL_CTX_set_verify(c->ctx_, SSL_VERIFY_PEER, nullptr);
    } else
        SSL_CTX_set_verify(c->ctx_, SSL_VERIFY_NONE, nullptr); // the pin is checked after the handshake
    return c;
}

} // namespace sixm::tls
