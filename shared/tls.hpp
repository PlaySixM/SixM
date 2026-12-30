#pragma once
// A011: TLS 1.3 for SixM connections and HTTPS, on OpenSSL 3 (Windows: MSix's vcpkg build;
// Linux: the system libssl). Servers prove their identity with a certificate; clients trust it
// by public-key pin ("sha256/<base64 of the SHA-256 of the DER SubjectPublicKeyInfo>") or by a
// certificate authority (the system store or a PEM file) with the address checked.
#include <memory>
#include <string>

typedef struct ssl_ctx_st SSL_CTX;
typedef struct ssl_st SSL;
typedef struct x509_st X509;

namespace sixm::tls {

/// Server identity: a PEM certificate and key, or a self-signed key kept in a directory
/// (created on first use, reused afterwards so the pin stays the same).
struct ServerConfig {
    std::string certFile, keyFile;
    std::string selfSignedDir;   ///< used when certFile is empty
    std::string commonName = "sixm-server";
};

/// How a client checks the server. With neither pin nor ca the channel is encrypted but not
/// authenticated: acceptable for public status queries, never for sending a join token.
struct ClientConfig {
    std::string pin;  ///< "sha256/..." of the expected server key
    std::string ca;   ///< "system" or a PEM file of trusted certificates
    std::string host; ///< checked against the certificate when ca is set (IP or DNS name)
};

class Context {
  public:
    ~Context();
    Context(const Context &) = delete;
    Context &operator=(const Context &) = delete;
    SSL_CTX *get() const { return ctx_; }
    bool server() const { return server_; }
    /// Server: its own pin. Client: the pin it requires (may be empty).
    const std::string &pin() const { return pin_; }
    const ClientConfig &client() const { return client_; }

  private:
    friend std::shared_ptr<Context> serverContext(const ServerConfig &);
    friend std::shared_ptr<Context> clientContext(const ClientConfig &);
    Context() = default;
    SSL_CTX *ctx_{};
    bool server_{};
    std::string pin_;
    ClientConfig client_;
};

std::shared_ptr<Context> serverContext(const ServerConfig &config);
std::shared_ptr<Context> clientContext(const ClientConfig &config);

/// "sha256/<base64>" of a certificate's public key.
std::string pinOf(X509 *certificate);
/// Pin of the peer of an established session (empty if it sent no certificate).
std::string peerPin(SSL *ssl);
/// Loads the operating system's trusted roots into a context (Windows: the ROOT store;
/// elsewhere: OpenSSL's default paths).
void useSystemRoots(SSL_CTX *ctx);
/// The last OpenSSL error as text (and clears the queue).
std::string lastError();

} // namespace sixm::tls
