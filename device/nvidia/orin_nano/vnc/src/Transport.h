// SPDX-License-Identifier: GPL-2.0-or-later
// orinvnc: encrypted transports behind libvncserver's per-client socket hooks (cl->readFromSocket etc.).
// Once a security handler attaches one, every later byte of that client goes through it, as libvncserver's
// rfbReadExact/rfbWriteExact call the hooks. The socket stays non-blocking: read/write follow read(2)/write(2)
// semantics (-1 + EAGAIN when nothing can be done now), which rfbReadExact/rfbWriteExact already handle.
// Threads: libvncserver's input thread reads while its output thread writes (threaded mode).
#pragma once

#include <memory>
#include <mutex>

#include <openssl/ssl.h>

#include "Crypto.h"

typedef struct _rfbClientRec* rfbClientPtr;

namespace orinvnc {

class Transport {
  public:
    virtual ~Transport() = default;
    virtual int read(char* buf, int len) = 0;
    virtual int peek(char* buf, int len) = 0;
    virtual bool pending() = 0;
    virtual int write(const char* buf, int len) = 0;
};

// VeNCrypt: TLS over the client socket. accept() runs the handshake (blocking up to timeoutMs).
class TlsTransport : public Transport {
  public:
    static std::unique_ptr<TlsTransport> accept(SSL_CTX* ctx, int fd, int timeoutMs);
    ~TlsTransport() override;
    int read(char* buf, int len) override;
    int peek(char* buf, int len) override;
    bool pending() override;
    int write(const char* buf, int len) override;

  private:
    explicit TlsTransport(SSL* ssl) : mSsl(ssl) {}
    int result(int ret);  // maps SSL results to read(2)/write(2) semantics; called with mLock held
    SSL* mSsl;
    std::mutex mLock;  // one SSL object: reads and writes must not run concurrently
};

// SSL_CTX for VeNCrypt X509Plain: TLS 1.2+, our self-signed certificate.
SSL_CTX* createTlsContext(const TlsIdentity& identity);

// RSA-AES (RA2): AES-EAX frames "U16 length, ciphertext, 16-byte tag"; the length is the associated data;
// the nonce is a 16-byte little-endian counter per direction, starting at 0.
class EaxTransport : public Transport {
  public:
    static std::unique_ptr<EaxTransport> create(int fd, const uint8_t* sendKey, const uint8_t* recvKey,
                                                size_t keyLen);
    int read(char* buf, int len) override;
    int peek(char* buf, int len) override;
    bool pending() override;
    int write(const char* buf, int len) override;

  private:
    explicit EaxTransport(int fd) : mFd(fd) {}
    bool fill();          // reads what the socket has and decrypts every complete frame; false on error
    bool decodeFrames();  // false if a frame fails authentication
    bool hasCompleteFrame() const;

    const int mFd;
    AesEax mSend;
    AesEax mRecv;
    uint8_t mSendNonce[16] = {};
    uint8_t mRecvNonce[16] = {};
    std::mutex mReadLock;
    std::mutex mWriteLock;
    Bytes mRaw;    // received ciphertext not yet decrypted
    Bytes mPlain;  // decrypted, not yet consumed (from mPlainPos)
    size_t mPlainPos = 0;
    bool mEof = false;
    bool mBroken = false;
    Bytes mOut;
};

// Routes the client's socket hooks through t (owned by the client's state, see Security.h).
void attachTransport(rfbClientPtr cl, Transport* t);

}  // namespace orinvnc
