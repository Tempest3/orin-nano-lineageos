// SPDX-License-Identifier: GPL-2.0-or-later
// orinvnc: crypto helpers on BoringSSL (Android) or OpenSSL (host test build).
//  - AES-EAX for RSA-AES (RA2): BoringSSL has no EAX mode, so it is built here from AES-ECB/CBC/CTR (CMAC/OMAC).
//  - RSA host key (RA2), EC P-256 key + self-signed certificate (VeNCrypt TLS), PBKDF2 password hashes.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <openssl/evp.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>

namespace orinvnc {

using Bytes = std::vector<uint8_t>;

bool randomBytes(uint8_t* out, size_t len);
bool constantTimeEqual(const uint8_t* a, const uint8_t* b, size_t len);
Bytes sha1(const Bytes& data);
Bytes sha256(const Bytes& data);
std::string hex(const uint8_t* data, size_t len, const char* separator = "");

// PBKDF2-HMAC-SHA256. Stored as "pbkdf2-sha256$<iterations>$<salt hex>$<hash hex>".
std::string hashPassword(const std::string& password);
bool verifyPassword(const std::string& password, const std::string& stored);

// AES-EAX (Bellare, Rogaway, Wagner) with a 16-byte nonce and a 16-byte tag, AES-128 or AES-256.
class AesEax {
  public:
    AesEax() = default;
    ~AesEax();
    AesEax(const AesEax&) = delete;
    AesEax& operator=(const AesEax&) = delete;

    bool init(const uint8_t* key, size_t keyLen);
    bool seal(const uint8_t nonce[16], const uint8_t* aad, size_t aadLen, const uint8_t* in, size_t len, uint8_t* out,
              uint8_t tag[16]);
    // Checks the tag before decrypting; false (and out untouched) if it does not match.
    bool open(const uint8_t nonce[16], const uint8_t* aad, size_t aadLen, const uint8_t* in, size_t len,
              const uint8_t tag[16], uint8_t* out);

  private:
    bool encryptBlock(const uint8_t in[16], uint8_t out[16]);
    bool omac(uint8_t t, const uint8_t* data, size_t len, uint8_t out[16]);
    bool ctr(const uint8_t iv[16], const uint8_t* in, size_t len, uint8_t* out);

    EVP_CIPHER_CTX* mEcb = nullptr;
    EVP_CIPHER_CTX* mCbc = nullptr;
    EVP_CIPHER_CTX* mCtr = nullptr;
    uint8_t mK1[16] = {};
    uint8_t mK2[16] = {};
};

// RA2 server key. The wire form of a public key is U32 bits, N, E (big-endian, both padded to the modulus size).
class RsaKey {
  public:
    RsaKey() = default;
    ~RsaKey();
    RsaKey(const RsaKey&) = delete;
    RsaKey& operator=(const RsaKey&) = delete;

    // Loads the PEM private key at path, or generates a 2048-bit key and writes it (mode 0600).
    bool loadOrCreate(const std::string& path);
    const Bytes& publicMessage() const { return mPublic; }
    size_t size() const;  // modulus bytes
    // PKCS#1 v1.5. Returns the plaintext length, or -1.
    int decrypt(const uint8_t* in, size_t len, uint8_t* out, size_t outLen) const;
    // RealVNC-style fingerprint: SHA-1 of the public message, first 8 bytes, "xx-xx-...".
    std::string fingerprint() const;

  private:
    RSA* mRsa = nullptr;
    Bytes mPublic;
};

// A peer's RSA public key from its RA2 wire form. size() == 0 if invalid.
class RsaPublicKey {
  public:
    RsaPublicKey() = default;
    ~RsaPublicKey();
    RsaPublicKey(const RsaPublicKey&) = delete;
    RsaPublicKey& operator=(const RsaPublicKey&) = delete;

    bool set(const uint8_t* n, const uint8_t* e, size_t size);
    size_t size() const;
    // PKCS#1 v1.5; out gets size() bytes.
    bool encrypt(const uint8_t* in, size_t len, Bytes* out) const;

  private:
    RSA* mRsa = nullptr;
};

// VeNCrypt TLS identity: EC P-256 key + self-signed certificate (10 years), created on first start.
struct TlsIdentity {
    EVP_PKEY* key = nullptr;
    X509* cert = nullptr;
    ~TlsIdentity();
    bool loadOrCreate(const std::string& keyPath, const std::string& certPath, const std::string& commonName);
    std::string fingerprint() const;  // SHA-256 of the DER certificate, "XX:XX:..."
};

// Writes data to path via a temporary file + rename (mode 0600).
bool writeFileAtomic(const std::string& path, const std::string& data);
bool readFile(const std::string& path, std::string* data);

}  // namespace orinvnc
