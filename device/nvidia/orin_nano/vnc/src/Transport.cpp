// SPDX-License-Identifier: GPL-2.0-or-later
// orinvnc: encrypted transports (Transport.h).
#define LOG_TAG "orinvnc"

#include "Transport.h"

#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>

#include <openssl/err.h>

#include "Log.h"
#include "Security.h"

#include <rfb/rfb.h>

namespace orinvnc {

namespace {

constexpr size_t kMaxSendPayload = 8192;  // TigerVNC and neatvnc send at most this per frame
constexpr int kWriteTimeoutMs = 20000;

void increment(uint8_t nonce[16]) {
    for (int i = 0; i < 16; ++i) {
        if (++nonce[i] != 0) break;
    }
}

bool waitFd(int fd, short events, int timeoutMs) {
    pollfd p{fd, events, 0};
    while (true) {
        const int n = poll(&p, 1, timeoutMs);
        if (n < 0 && errno == EINTR) continue;
        return n > 0;
    }
}

Transport* transportOf(rfbClientPtr cl) {
    ClientState* s = clientState(cl);
    return s ? s->transport.get() : nullptr;
}

int hookRead(rfbClientPtr cl, char* buf, int len) {
    Transport* t = transportOf(cl);
    if (!t) {
        errno = EBADF;
        return -1;
    }
    return t->read(buf, len);
}

int hookPeek(rfbClientPtr cl, char* buf, int len) {
    Transport* t = transportOf(cl);
    if (!t) {
        errno = EBADF;
        return -1;
    }
    return t->peek(buf, len);
}

rfbBool hookPending(rfbClientPtr cl) {
    Transport* t = transportOf(cl);
    return t && t->pending() ? TRUE : FALSE;
}

int hookWrite(rfbClientPtr cl, const char* buf, int len) {
    Transport* t = transportOf(cl);
    if (!t) {
        errno = EBADF;
        return -1;
    }
    return t->write(buf, len);
}

}  // namespace

void attachTransport(rfbClientPtr cl, Transport* t) {
    (void)t;  // owned by ClientState::transport; the hooks look it up there
    cl->readFromSocket = hookRead;
    cl->peekAtSocket = hookPeek;
    cl->hasPendingOnSocket = hookPending;
    cl->writeToSocket = hookWrite;
}

// ---- TLS ----

SSL_CTX* createTlsContext(const TlsIdentity& identity) {
    SSL_CTX* ctx = SSL_CTX_new(TLS_server_method());
    if (ctx == nullptr) return nullptr;
    SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
    SSL_CTX_set_mode(ctx, SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
    if (SSL_CTX_use_certificate(ctx, identity.cert) != 1 || SSL_CTX_use_PrivateKey(ctx, identity.key) != 1) {
        ALOGE("TLS: certificate/key rejected");
        SSL_CTX_free(ctx);
        return nullptr;
    }
    return ctx;
}

std::unique_ptr<TlsTransport> TlsTransport::accept(SSL_CTX* ctx, int fd, int timeoutMs) {
    SSL* ssl = SSL_new(ctx);
    if (ssl == nullptr || SSL_set_fd(ssl, fd) != 1) {
        SSL_free(ssl);
        return nullptr;
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (true) {
        ERR_clear_error();
        const int r = SSL_accept(ssl);
        if (r == 1) break;
        const int err = SSL_get_error(ssl, r);
        const int left = static_cast<int>(
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now())
                        .count());
        if ((err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) && left > 0 &&
            waitFd(fd, err == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT, left)) {
            continue;
        }
        char reason[160] = "timeout";
        if (err != SSL_ERROR_WANT_READ && err != SSL_ERROR_WANT_WRITE) {
            ERR_error_string_n(ERR_peek_last_error(), reason, sizeof(reason));
        }
        ALOGW("TLS handshake failed: %s", reason);
        SSL_free(ssl);
        return nullptr;
    }
    ALOGI("TLS: %s, %s", SSL_get_version(ssl), SSL_CIPHER_get_name(SSL_get_current_cipher(ssl)));
    return std::unique_ptr<TlsTransport>(new TlsTransport(ssl));
}

TlsTransport::~TlsTransport() {
    SSL_free(mSsl);  // no close_notify: libvncserver has already closed the socket
}

int TlsTransport::result(int ret) {
    if (ret > 0) return ret;
    const int err = SSL_get_error(mSsl, ret);
    switch (err) {
        case SSL_ERROR_WANT_READ:
        case SSL_ERROR_WANT_WRITE:
            errno = EAGAIN;
            return -1;
        case SSL_ERROR_ZERO_RETURN:
            return 0;
        case SSL_ERROR_SYSCALL:
            if (errno == 0) errno = ECONNRESET;
            return -1;
        default:
            errno = EPROTO;
            return -1;
    }
}

int TlsTransport::read(char* buf, int len) {
    std::lock_guard<std::mutex> lock(mLock);
    ERR_clear_error();
    return result(SSL_read(mSsl, buf, len));
}

int TlsTransport::peek(char* buf, int len) {
    std::lock_guard<std::mutex> lock(mLock);
    ERR_clear_error();
    return result(SSL_peek(mSsl, buf, len));
}

bool TlsTransport::pending() {
    std::lock_guard<std::mutex> lock(mLock);
    return SSL_pending(mSsl) > 0;
}

int TlsTransport::write(const char* buf, int len) {
    std::lock_guard<std::mutex> lock(mLock);
    ERR_clear_error();
    return result(SSL_write(mSsl, buf, len));
}

// ---- AES-EAX ----

std::unique_ptr<EaxTransport> EaxTransport::create(int fd, const uint8_t* sendKey, const uint8_t* recvKey,
                                                   size_t keyLen) {
    std::unique_ptr<EaxTransport> t(new EaxTransport(fd));
    if (!t->mSend.init(sendKey, keyLen) || !t->mRecv.init(recvKey, keyLen)) return nullptr;
    return t;
}

bool EaxTransport::hasCompleteFrame() const {
    if (mRaw.size() < 2) return false;
    const size_t len = (static_cast<size_t>(mRaw[0]) << 8) | mRaw[1];
    return mRaw.size() >= 2 + len + 16;
}

bool EaxTransport::decodeFrames() {
    size_t pos = 0;
    while (mRaw.size() - pos >= 2) {
        const size_t len = (static_cast<size_t>(mRaw[pos]) << 8) | mRaw[pos + 1];
        if (mRaw.size() - pos < 2 + len + 16) break;
        if (mPlainPos == mPlain.size()) {
            mPlain.clear();
            mPlainPos = 0;
        }
        const size_t at = mPlain.size();
        mPlain.resize(at + len);
        if (!mRecv.open(mRecvNonce, &mRaw[pos], 2, &mRaw[pos + 2], len, &mRaw[pos + 2 + len], mPlain.data() + at)) {
            ALOGW("RSA-AES: message authentication failed; closing");
            mPlain.resize(at);
            return false;
        }
        increment(mRecvNonce);
        pos += 2 + len + 16;
    }
    mRaw.erase(mRaw.begin(), mRaw.begin() + static_cast<ptrdiff_t>(pos));
    return true;
}

bool EaxTransport::fill() {
    uint8_t buf[65536];
    while (true) {
        const ssize_t n = ::recv(mFd, buf, sizeof(buf), MSG_DONTWAIT);
        if (n > 0) {
            mRaw.insert(mRaw.end(), buf, buf + n);
            if (static_cast<size_t>(n) < sizeof(buf)) break;
            continue;
        }
        if (n == 0) {
            mEof = true;
            break;
        }
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) break;
        return false;
    }
    return decodeFrames();
}

int EaxTransport::read(char* buf, int len) {
    std::lock_guard<std::mutex> lock(mReadLock);
    if (mBroken) {
        errno = EPROTO;
        return -1;
    }
    if (mPlainPos == mPlain.size()) {
        const int savedErrno = errno;
        if (!fill()) {
            mBroken = true;
            errno = EPROTO;
            return -1;
        }
        errno = savedErrno;
    }
    const size_t avail = mPlain.size() - mPlainPos;
    if (avail == 0) {
        if (mEof) return 0;
        errno = EAGAIN;
        return -1;
    }
    const size_t n = std::min(avail, static_cast<size_t>(len));
    memcpy(buf, mPlain.data() + mPlainPos, n);
    mPlainPos += n;
    return static_cast<int>(n);
}

int EaxTransport::peek(char* buf, int len) {
    std::lock_guard<std::mutex> lock(mReadLock);
    if (mPlainPos == mPlain.size() && !mBroken && !fill()) mBroken = true;
    if (mBroken) {
        errno = EPROTO;
        return -1;
    }
    const size_t avail = mPlain.size() - mPlainPos;
    if (avail == 0) {
        if (mEof) return 0;
        errno = EAGAIN;
        return -1;
    }
    const size_t n = std::min(avail, static_cast<size_t>(len));
    memcpy(buf, mPlain.data() + mPlainPos, n);
    return static_cast<int>(n);
}

bool EaxTransport::pending() {
    std::lock_guard<std::mutex> lock(mReadLock);
    return mPlainPos < mPlain.size() || hasCompleteFrame();
}

// Encrypts all of buf and sends it before returning (waits for the socket while the client is slow): a frame
// must never be left half-sent, as no later write might come to finish it.
int EaxTransport::write(const char* buf, int len) {
    std::lock_guard<std::mutex> lock(mWriteLock);
    size_t done = 0;
    const size_t total = static_cast<size_t>(len);
    while (done < total) {
        const size_t chunk = std::min(kMaxSendPayload, total - done);
        mOut.resize(2 + chunk + 16);
        mOut[0] = static_cast<uint8_t>(chunk >> 8);
        mOut[1] = static_cast<uint8_t>(chunk);
        if (!mSend.seal(mSendNonce, mOut.data(), 2, reinterpret_cast<const uint8_t*>(buf) + done, chunk,
                        mOut.data() + 2, mOut.data() + 2 + chunk)) {
            errno = EPROTO;
            return -1;
        }
        increment(mSendNonce);
        size_t sent = 0;
        while (sent < mOut.size()) {
            const ssize_t n = ::send(mFd, mOut.data() + sent, mOut.size() - sent, MSG_DONTWAIT | MSG_NOSIGNAL);
            if (n > 0) {
                sent += static_cast<size_t>(n);
                continue;
            }
            if (n < 0 && errno == EINTR) continue;
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && waitFd(mFd, POLLOUT, kWriteTimeoutMs)) {
                continue;
            }
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) errno = ETIMEDOUT;
            return -1;
        }
        done += chunk;
    }
    return len;
}

}  // namespace orinvnc
