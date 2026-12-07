// SPDX-License-Identifier: GPL-2.0-or-later
// orinvnc: crypto helpers (Crypto.h).
#define LOG_TAG "orinvnc"

#include "Crypto.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <memory>

#include <openssl/bio.h>
#include <openssl/bn.h>
#include <openssl/crypto.h>
#include <openssl/ec.h>
#include <openssl/err.h>
#include <openssl/obj_mac.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <openssl/sha.h>

#include "Log.h"

namespace orinvnc {

namespace {

constexpr int kPbkdf2Iterations = 100000;
constexpr size_t kSaltLen = 16;
constexpr size_t kHashLen = 32;

bool bnToPadded(const BIGNUM* bn, uint8_t* out, size_t len) {
#ifdef OPENSSL_IS_BORINGSSL
    return BN_bn2bin_padded(out, len, bn) == 1;
#else
    return BN_bn2binpad(bn, out, static_cast<int>(len)) == static_cast<int>(len);
#endif
}

bool fromHex(const std::string& s, Bytes* out) {
    if (s.size() % 2 != 0) return false;
    out->clear();
    for (size_t i = 0; i < s.size(); i += 2) {
        int v = 0;
        for (size_t j = i; j < i + 2; ++j) {
            const char c = s[j];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0';
            else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
            else return false;
        }
        out->push_back(static_cast<uint8_t>(v));
    }
    return true;
}

// CMAC subkey doubling in GF(2^128).
void dbl(const uint8_t in[16], uint8_t out[16]) {
    const uint8_t carry = in[0] & 0x80;
    for (int i = 0; i < 15; ++i) out[i] = static_cast<uint8_t>((in[i] << 1) | (in[i + 1] >> 7));
    out[15] = static_cast<uint8_t>(in[15] << 1);
    if (carry) out[15] ^= 0x87;
}

const EVP_CIPHER* aesCipher(size_t keyLen, char mode) {
    if (keyLen == 16) return mode == 'e' ? EVP_aes_128_ecb() : mode == 'b' ? EVP_aes_128_cbc() : EVP_aes_128_ctr();
    return mode == 'e' ? EVP_aes_256_ecb() : mode == 'b' ? EVP_aes_256_cbc() : EVP_aes_256_ctr();
}

}  // namespace

bool randomBytes(uint8_t* out, size_t len) {
    return RAND_bytes(out, static_cast<int>(len)) == 1;
}

bool constantTimeEqual(const uint8_t* a, const uint8_t* b, size_t len) {
    return CRYPTO_memcmp(a, b, len) == 0;
}

Bytes sha1(const Bytes& data) {
    Bytes out(SHA_DIGEST_LENGTH);
    SHA1(data.data(), data.size(), out.data());
    return out;
}

Bytes sha256(const Bytes& data) {
    Bytes out(SHA256_DIGEST_LENGTH);
    SHA256(data.data(), data.size(), out.data());
    return out;
}

std::string hex(const uint8_t* data, size_t len, const char* separator) {
    static const char kDigits[] = "0123456789abcdef";
    std::string s;
    for (size_t i = 0; i < len; ++i) {
        if (i > 0) s += separator;
        s += kDigits[data[i] >> 4];
        s += kDigits[data[i] & 15];
    }
    return s;
}

std::string hashPassword(const std::string& password) {
    uint8_t salt[kSaltLen];
    uint8_t hash[kHashLen];
    if (!randomBytes(salt, sizeof(salt))) return "";
    if (PKCS5_PBKDF2_HMAC(password.data(), static_cast<int>(password.size()), salt, sizeof(salt),
                          kPbkdf2Iterations, EVP_sha256(), sizeof(hash), hash) != 1) {
        return "";
    }
    return "pbkdf2-sha256$" + std::to_string(kPbkdf2Iterations) + "$" + hex(salt, sizeof(salt)) + "$" +
           hex(hash, sizeof(hash));
}

bool verifyPassword(const std::string& password, const std::string& stored) {
    // pbkdf2-sha256$<iterations>$<salt>$<hash>
    const std::string prefix = "pbkdf2-sha256$";
    if (stored.compare(0, prefix.size(), prefix) != 0) return false;
    const size_t a = prefix.size();
    const size_t b = stored.find('$', a);
    if (b == std::string::npos) return false;
    const size_t c = stored.find('$', b + 1);
    if (c == std::string::npos) return false;
    const long iterations = strtol(stored.substr(a, b - a).c_str(), nullptr, 10);
    Bytes salt, expected;
    if (iterations < 1 || iterations > 10000000 || !fromHex(stored.substr(b + 1, c - b - 1), &salt) ||
        !fromHex(stored.substr(c + 1), &expected) || expected.empty() || expected.size() > 64) {
        return false;
    }
    Bytes got(expected.size());
    if (PKCS5_PBKDF2_HMAC(password.data(), static_cast<int>(password.size()), salt.data(), salt.size(),
                          static_cast<int>(iterations), EVP_sha256(), got.size(), got.data()) != 1) {
        return false;
    }
    return constantTimeEqual(got.data(), expected.data(), got.size());
}

// ---- AES-EAX ----

AesEax::~AesEax() {
    EVP_CIPHER_CTX_free(mEcb);
    EVP_CIPHER_CTX_free(mCbc);
    EVP_CIPHER_CTX_free(mCtr);
}

bool AesEax::init(const uint8_t* key, size_t keyLen) {
    if (keyLen != 16 && keyLen != 32) return false;
    mEcb = EVP_CIPHER_CTX_new();
    mCbc = EVP_CIPHER_CTX_new();
    mCtr = EVP_CIPHER_CTX_new();
    if (!mEcb || !mCbc || !mCtr) return false;
    if (EVP_EncryptInit_ex(mEcb, aesCipher(keyLen, 'e'), nullptr, key, nullptr) != 1 ||
        EVP_EncryptInit_ex(mCbc, aesCipher(keyLen, 'b'), nullptr, key, nullptr) != 1 ||
        EVP_EncryptInit_ex(mCtr, aesCipher(keyLen, 'c'), nullptr, key, nullptr) != 1) {
        return false;
    }
    EVP_CIPHER_CTX_set_padding(mEcb, 0);
    EVP_CIPHER_CTX_set_padding(mCbc, 0);
    uint8_t zero[16] = {};
    uint8_t l[16];
    if (!encryptBlock(zero, l)) return false;
    dbl(l, mK1);
    dbl(mK1, mK2);
    return true;
}

bool AesEax::encryptBlock(const uint8_t in[16], uint8_t out[16]) {
    int n = 0;
    return EVP_EncryptUpdate(mEcb, out, &n, in, 16) == 1 && n == 16;
}

// OMAC^t_K(M) = CMAC_K([t]_128 || M): the 16-byte block [t] is never the last block when M is non-empty.
bool AesEax::omac(uint8_t t, const uint8_t* data, size_t len, uint8_t out[16]) {
    uint8_t x[16] = {};
    x[15] = t;
    if (len == 0) {
        for (int i = 0; i < 16; ++i) x[i] ^= mK1[i];
        return encryptBlock(x, out);
    }
    if (!encryptBlock(x, x)) return false;
    const size_t lastLen = len - ((len - 1) / 16) * 16;  // 1..16
    const size_t headLen = len - lastLen;                 // whole blocks before the last one
    if (headLen > 0) {
        // CBC-MAC over the whole blocks: CBC encryption with IV x, keep the last ciphertext block.
        if (EVP_EncryptInit_ex(mCbc, nullptr, nullptr, nullptr, x) != 1) return false;
        uint8_t scratch[4096];
        size_t done = 0;
        while (done < headLen) {
            const size_t chunk = std::min(sizeof(scratch), headLen - done);
            int n = 0;
            if (EVP_EncryptUpdate(mCbc, scratch, &n, data + done, static_cast<int>(chunk)) != 1 ||
                n != static_cast<int>(chunk)) {
                return false;
            }
            memcpy(x, scratch + chunk - 16, 16);
            done += chunk;
        }
    }
    uint8_t last[16] = {};
    memcpy(last, data + headLen, lastLen);
    const uint8_t* k = mK1;
    if (lastLen < 16) {
        last[lastLen] = 0x80;
        k = mK2;
    }
    for (int i = 0; i < 16; ++i) last[i] ^= static_cast<uint8_t>(k[i] ^ x[i]);
    return encryptBlock(last, out);
}

bool AesEax::ctr(const uint8_t iv[16], const uint8_t* in, size_t len, uint8_t* out) {
    if (EVP_EncryptInit_ex(mCtr, nullptr, nullptr, nullptr, iv) != 1) return false;
    size_t done = 0;
    while (done < len) {
        const size_t chunk = std::min<size_t>(1 << 20, len - done);
        int n = 0;
        if (EVP_EncryptUpdate(mCtr, out + done, &n, in + done, static_cast<int>(chunk)) != 1 ||
            n != static_cast<int>(chunk)) {
            return false;
        }
        done += chunk;
    }
    return true;
}

bool AesEax::seal(const uint8_t nonce[16], const uint8_t* aad, size_t aadLen, const uint8_t* in, size_t len,
                  uint8_t* out, uint8_t tag[16]) {
    uint8_t n[16], h[16], c[16];
    if (!omac(0, nonce, 16, n) || !omac(1, aad, aadLen, h) || !ctr(n, in, len, out) || !omac(2, out, len, c)) {
        return false;
    }
    for (int i = 0; i < 16; ++i) tag[i] = static_cast<uint8_t>(n[i] ^ h[i] ^ c[i]);
    return true;
}

bool AesEax::open(const uint8_t nonce[16], const uint8_t* aad, size_t aadLen, const uint8_t* in, size_t len,
                  const uint8_t tag[16], uint8_t* out) {
    uint8_t n[16], h[16], c[16], expected[16];
    if (!omac(0, nonce, 16, n) || !omac(1, aad, aadLen, h) || !omac(2, in, len, c)) return false;
    for (int i = 0; i < 16; ++i) expected[i] = static_cast<uint8_t>(n[i] ^ h[i] ^ c[i]);
    if (!constantTimeEqual(expected, tag, 16)) return false;
    return ctr(n, in, len, out);
}

// ---- RSA ----

RsaKey::~RsaKey() {
    RSA_free(mRsa);
}

bool RsaKey::loadOrCreate(const std::string& path) {
    std::string pem;
    if (readFile(path, &pem)) {
        BIO* bio = BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size()));
        EVP_PKEY* pkey = PEM_read_bio_PrivateKey(bio, nullptr, nullptr, nullptr);
        BIO_free(bio);
        OPENSSL_cleanse(&pem[0], pem.size());
        if (pkey != nullptr) {
            mRsa = EVP_PKEY_get1_RSA(pkey);
            EVP_PKEY_free(pkey);
        }
        if (mRsa == nullptr) ALOGE("RSA key %s unreadable; generating a new one", path.c_str());
    }
    if (mRsa == nullptr) {
        BIGNUM* e = BN_new();
        mRsa = RSA_new();
        if (!e || !mRsa || BN_set_word(e, RSA_F4) != 1 || RSA_generate_key_ex(mRsa, 2048, e, nullptr) != 1) {
            BN_free(e);
            ALOGE("RSA key generation failed");
            return false;
        }
        BN_free(e);
        EVP_PKEY* pkey = EVP_PKEY_new();
        BIO* bio = BIO_new(BIO_s_mem());
        bool ok = pkey && bio && EVP_PKEY_set1_RSA(pkey, mRsa) == 1 &&
                  PEM_write_bio_PrivateKey(bio, pkey, nullptr, nullptr, 0, nullptr, nullptr) == 1;
        if (ok) {
            const uint8_t* data = nullptr;
            size_t len = 0;
#ifdef OPENSSL_IS_BORINGSSL
            ok = BIO_mem_contents(bio, &data, &len) == 1;
#else
            char* p = nullptr;
            len = static_cast<size_t>(BIO_get_mem_data(bio, &p));
            data = reinterpret_cast<const uint8_t*>(p);
#endif
            std::string out(reinterpret_cast<const char*>(data), len);
            ok = ok && writeFileAtomic(path, out);
            OPENSSL_cleanse(&out[0], out.size());
        }
        BIO_free(bio);
        EVP_PKEY_free(pkey);
        if (!ok) ALOGW("could not save the RSA key to %s (it changes at the next start)", path.c_str());
        else ALOGI("generated the RSA-AES host key");
    }

    const BIGNUM *n = nullptr, *e = nullptr;
    RSA_get0_key(mRsa, &n, &e, nullptr);
    const size_t size = RSA_size(mRsa);
    mPublic.assign(4 + 2 * size, 0);
    const uint32_t bits = static_cast<uint32_t>(size * 8);
    mPublic[0] = static_cast<uint8_t>(bits >> 24);
    mPublic[1] = static_cast<uint8_t>(bits >> 16);
    mPublic[2] = static_cast<uint8_t>(bits >> 8);
    mPublic[3] = static_cast<uint8_t>(bits);
    return bnToPadded(n, mPublic.data() + 4, size) && bnToPadded(e, mPublic.data() + 4 + size, size);
}

size_t RsaKey::size() const {
    return mRsa ? RSA_size(mRsa) : 0;
}

int RsaKey::decrypt(const uint8_t* in, size_t len, uint8_t* out, size_t outLen) const {
    if (mRsa == nullptr || len != size() || outLen < size()) return -1;
    return RSA_private_decrypt(static_cast<int>(len), in, out, mRsa, RSA_PKCS1_PADDING);
}

std::string RsaKey::fingerprint() const {
    const Bytes digest = sha1(mPublic);
    return hex(digest.data(), 8, "-");
}

RsaPublicKey::~RsaPublicKey() {
    RSA_free(mRsa);
}

bool RsaPublicKey::set(const uint8_t* n, const uint8_t* e, size_t size) {
    BIGNUM* bn = BN_bin2bn(n, static_cast<int>(size), nullptr);
    BIGNUM* be = BN_bin2bn(e, static_cast<int>(size), nullptr);
    mRsa = RSA_new();
    if (!bn || !be || !mRsa || RSA_set0_key(mRsa, bn, be, nullptr) != 1) {
        BN_free(bn);
        BN_free(be);
        RSA_free(mRsa);
        mRsa = nullptr;
        return false;
    }
    // The modulus must use its full size (no leading zero byte) and be odd; e odd and > 1.
    if (static_cast<size_t>(RSA_size(mRsa)) != size || !BN_is_odd(bn) || !BN_is_odd(be) || BN_is_one(be)) {
        RSA_free(mRsa);
        mRsa = nullptr;
        return false;
    }
    return true;
}

size_t RsaPublicKey::size() const {
    return mRsa ? RSA_size(mRsa) : 0;
}

bool RsaPublicKey::encrypt(const uint8_t* in, size_t len, Bytes* out) const {
    if (mRsa == nullptr) return false;
    out->assign(size(), 0);
    return RSA_public_encrypt(static_cast<int>(len), in, out->data(), mRsa, RSA_PKCS1_PADDING) ==
           static_cast<int>(size());
}

// ---- TLS identity ----

TlsIdentity::~TlsIdentity() {
    X509_free(cert);
    EVP_PKEY_free(key);
}

bool TlsIdentity::loadOrCreate(const std::string& keyPath, const std::string& certPath,
                               const std::string& commonName) {
    std::string keyPem, certPem;
    if (readFile(keyPath, &keyPem) && readFile(certPath, &certPem)) {
        BIO* kb = BIO_new_mem_buf(keyPem.data(), static_cast<int>(keyPem.size()));
        BIO* cb = BIO_new_mem_buf(certPem.data(), static_cast<int>(certPem.size()));
        key = PEM_read_bio_PrivateKey(kb, nullptr, nullptr, nullptr);
        cert = PEM_read_bio_X509(cb, nullptr, nullptr, nullptr);
        BIO_free(kb);
        BIO_free(cb);
        OPENSSL_cleanse(&keyPem[0], keyPem.size());
        if (key && cert && X509_check_private_key(cert, key) == 1) return true;
        ALOGE("TLS key/certificate unreadable or mismatched; generating new ones");
        X509_free(cert);
        EVP_PKEY_free(key);
        cert = nullptr;
        key = nullptr;
    }

    EVP_PKEY_CTX* kctx = EVP_PKEY_CTX_new_id(EVP_PKEY_EC, nullptr);
    bool ok = kctx && EVP_PKEY_keygen_init(kctx) == 1 &&
              EVP_PKEY_CTX_set_ec_paramgen_curve_nid(kctx, NID_X9_62_prime256v1) == 1 &&
              EVP_PKEY_keygen(kctx, &key) == 1;
    EVP_PKEY_CTX_free(kctx);
    if (!ok) {
        ALOGE("TLS key generation failed");
        return false;
    }

    cert = X509_new();
    uint8_t serial[8];
    randomBytes(serial, sizeof(serial));
    serial[0] &= 0x7f;
    BIGNUM* sbn = BN_bin2bn(serial, sizeof(serial), nullptr);
    X509_NAME* name = X509_NAME_new();
    ok = cert && sbn && name && X509_set_version(cert, 2) == 1 &&
         BN_to_ASN1_INTEGER(sbn, X509_get_serialNumber(cert)) != nullptr &&
         X509_gmtime_adj(X509_getm_notBefore(cert), -86400) != nullptr &&
         X509_gmtime_adj(X509_getm_notAfter(cert), 10L * 365 * 86400) != nullptr &&
         X509_set_pubkey(cert, key) == 1 &&
         X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC,
                                    reinterpret_cast<const unsigned char*>(commonName.c_str()), -1, -1, 0) == 1 &&
         X509_set_subject_name(cert, name) == 1 && X509_set_issuer_name(cert, name) == 1 &&
         X509_sign(cert, key, EVP_sha256()) > 0;
    X509_NAME_free(name);
    BN_free(sbn);
    if (!ok) {
        ALOGE("TLS certificate creation failed");
        return false;
    }

    BIO* kb = BIO_new(BIO_s_mem());
    BIO* cb = BIO_new(BIO_s_mem());
    bool saved = kb && cb && PEM_write_bio_PrivateKey(kb, key, nullptr, nullptr, 0, nullptr, nullptr) == 1 &&
                 PEM_write_bio_X509(cb, cert) == 1;
    if (saved) {
        char* kp = nullptr;
        char* cp = nullptr;
        const long kl = BIO_get_mem_data(kb, &kp);
        const long cl = BIO_get_mem_data(cb, &cp);
        std::string k(kp, static_cast<size_t>(kl));
        saved = writeFileAtomic(keyPath, k) && writeFileAtomic(certPath, std::string(cp, static_cast<size_t>(cl)));
        OPENSSL_cleanse(&k[0], k.size());
    }
    BIO_free(kb);
    BIO_free(cb);
    if (!saved) ALOGW("could not save the TLS identity (it changes at the next start)");
    else ALOGI("generated the VeNCrypt TLS certificate");
    return true;
}

std::string TlsIdentity::fingerprint() const {
    if (cert == nullptr) return "";
    uint8_t* der = nullptr;
    const int len = i2d_X509(cert, &der);
    if (len <= 0) return "";
    const Bytes digest = sha256(Bytes(der, der + len));
    OPENSSL_free(der);
    std::string s = hex(digest.data(), digest.size(), ":");
    for (char& c : s) c = static_cast<char>(toupper(c));
    return s;
}

// ---- files ----

bool writeFileAtomic(const std::string& path, const std::string& data) {
    const std::string tmp = path + ".tmp";
    const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) {
        ALOGE("write %s: %s", tmp.c_str(), strerror(errno));
        return false;
    }
    size_t done = 0;
    while (done < data.size()) {
        const ssize_t n = write(fd, data.data() + done, data.size() - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            ALOGE("write %s: %s", tmp.c_str(), strerror(errno));
            close(fd);
            unlink(tmp.c_str());
            return false;
        }
        done += static_cast<size_t>(n);
    }
    fsync(fd);
    close(fd);
    if (rename(tmp.c_str(), path.c_str()) != 0) {
        ALOGE("rename %s: %s", path.c_str(), strerror(errno));
        unlink(tmp.c_str());
        return false;
    }
    const size_t slash = path.rfind('/');
    if (slash != std::string::npos) {
        const int dfd = open(path.substr(0, slash).c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (dfd >= 0) {
            fsync(dfd);
            close(dfd);
        }
    }
    return true;
}

bool readFile(const std::string& path, std::string* data) {
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return false;
    data->clear();
    char buf[4096];
    while (true) {
        const ssize_t n = read(fd, buf, sizeof(buf));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) {
            close(fd);
            return false;
        }
        if (n == 0) break;
        data->append(buf, static_cast<size_t>(n));
        if (data->size() > (1 << 20)) break;
    }
    close(fd);
    return true;
}

}  // namespace orinvnc
