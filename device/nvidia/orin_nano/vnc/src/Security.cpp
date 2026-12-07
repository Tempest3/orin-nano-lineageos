// SPDX-License-Identifier: GPL-2.0-or-later
// orinvnc: authentication (Security.h). Wire formats: notes findings/first-boot-access.md.
#define LOG_TAG "orinvnc"

#include "Security.h"

#include <arpa/inet.h>
#include <unistd.h>

#include <cstring>
#include <thread>

#include <openssl/crypto.h>

#include "Crypto.h"
#include "Log.h"
#include "Transport.h"

#include <rfb/rfb.h>

namespace orinvnc {

namespace {

constexpr uint32_t kVeNCryptX509Plain = 262;
constexpr size_t kMaxCredential = 1024;  // VeNCrypt sends U32 lengths; ours are at most 255
constexpr int kTlsTimeoutMs = 20000;
constexpr size_t kMinClientKeyBits = 1024;  // TigerVNC's limits
constexpr size_t kMaxClientKeyBits = 8192;

Config* gConfig = nullptr;
Lockout* gLockout = nullptr;
RsaKey gRsa;
TlsIdentity gTls;
SSL_CTX* gTlsCtx = nullptr;
std::mutex gRegisterLock;

const char* peerName(rfbClientPtr cl) {
    return cl->host ? cl->host : "?";
}

// rfbReadExact/rfbWriteExact go through the client's transport once one is attached.
bool readExact(rfbClientPtr cl, void* buf, size_t len) {
    if (len == 0) return true;
    const int n = rfbReadExact(cl, static_cast<char*>(buf), static_cast<int>(len));
    if (n <= 0) {
        ALOGW("%s: %s during authentication", peerName(cl), n == 0 ? "client closed" : "read error");
        return false;
    }
    return true;
}

bool writeExact(rfbClientPtr cl, const void* buf, size_t len) {
    if (rfbWriteExact(cl, static_cast<const char*>(buf), static_cast<int>(len)) < 0) {
        ALOGW("%s: write error during authentication", peerName(cl));
        return false;
    }
    return true;
}

bool readU8(rfbClientPtr cl, uint8_t* v) {
    return readExact(cl, v, 1);
}

bool readU16(rfbClientPtr cl, uint16_t* v) {
    uint8_t b[2];
    if (!readExact(cl, b, 2)) return false;
    *v = static_cast<uint16_t>((b[0] << 8) | b[1]);
    return true;
}

bool readU32(rfbClientPtr cl, uint32_t* v) {
    uint8_t b[4];
    if (!readExact(cl, b, 4)) return false;
    *v = (static_cast<uint32_t>(b[0]) << 24) | (static_cast<uint32_t>(b[1]) << 16) |
         (static_cast<uint32_t>(b[2]) << 8) | b[3];
    return true;
}

void putU16(Bytes* out, uint16_t v) {
    out->push_back(static_cast<uint8_t>(v >> 8));
    out->push_back(static_cast<uint8_t>(v));
}

void putU32(Bytes* out, uint32_t v) {
    for (int s = 24; s >= 0; s -= 8) out->push_back(static_cast<uint8_t>(v >> s));
}

void wipe(std::string* s) {
    if (!s->empty()) OPENSSL_cleanse(&(*s)[0], s->size());
    s->clear();
}

void fail(rfbClientPtr cl) {
    rfbCloseClient(cl);
}

// SecurityResult (U32 0 = OK, 1 = failed; RFB 3.8 adds a reason). Ends the handshake either way.
void finish(rfbClientPtr cl, bool ok, const char* method) {
    ClientState* s = clientState(cl);
    const bool loopback = s && s->origin == Origin::Loopback;
    const in_addr_t peer = s ? s->peer : 0;
    if (!ok) {
        gLockout->failure(peer, loopback);
        std::this_thread::sleep_for(std::chrono::seconds(1));  // slows guessing down
    } else {
        gLockout->success(peer);
    }
    Bytes msg;
    putU32(&msg, ok ? 0 : 1);
    if (!ok && cl->protocolMinorVersion >= 8) {
        static const char kReason[] = "Authentication failed";
        putU32(&msg, sizeof(kReason) - 1);
        msg.insert(msg.end(), kReason, kReason + sizeof(kReason) - 1);
    }
    if (!writeExact(cl, msg.data(), msg.size()) || !ok) {
        ALOGW("%s: %s login failed", peerName(cl), method);
        fail(cl);
        return;
    }
    ALOGI("%s: %s login OK", peerName(cl), method);
    if (s) s->authenticated = true;
    cl->state = rfbClientRec::RFB_INITIALISATION;
}

// A source that is still blocked is refused before any password check.
bool blocked(rfbClientPtr cl) {
    ClientState* s = clientState(cl);
    if (!s) return true;
    const int wait = gLockout->blockedFor(s->peer, s->origin == Origin::Loopback);
    if (wait > 0) {
        ALOGW("%s: blocked for %d s after failed logins", peerName(cl), wait);
        return true;
    }
    return false;
}

// ---- VeNCrypt X509Plain ----

void handleVeNCrypt(rfbClientPtr cl) {
    ClientState* s = clientState(cl);
    const uint8_t version[2] = {0, 2};
    uint8_t clientVersion[2];
    if (!s || !writeExact(cl, version, 2) || !readExact(cl, clientVersion, 2)) return fail(cl);
    const bool versionOk = clientVersion[0] == 0 && clientVersion[1] == 2;
    const uint8_t status = versionOk ? 0 : 1;
    if (!writeExact(cl, &status, 1) || !versionOk) {
        ALOGW("%s: VeNCrypt version %u.%u not supported", peerName(cl), clientVersion[0], clientVersion[1]);
        return fail(cl);
    }
    Bytes list;
    list.push_back(1);
    putU32(&list, kVeNCryptX509Plain);
    uint32_t chosen = 0;
    if (!writeExact(cl, list.data(), list.size()) || !readU32(cl, &chosen)) return fail(cl);
    const uint8_t accept = chosen == kVeNCryptX509Plain ? 1 : 0;
    if (!writeExact(cl, &accept, 1) || !accept) {
        ALOGW("%s: VeNCrypt sub-type %u not offered", peerName(cl), chosen);
        return fail(cl);
    }

    s->transport = TlsTransport::accept(gTlsCtx, cl->sock, kTlsTimeoutMs);
    if (!s->transport) return fail(cl);
    attachTransport(cl, s->transport.get());

    uint32_t ulen = 0, plen = 0;
    if (!readU32(cl, &ulen) || !readU32(cl, &plen) || ulen > kMaxCredential || plen > kMaxCredential) {
        return fail(cl);
    }
    std::string user(ulen, '\0'), pass(plen, '\0');
    if (!readExact(cl, &user[0], ulen) || !readExact(cl, &pass[0], plen)) return fail(cl);
    const bool ok = !blocked(cl) && gConfig->checkCredentials(user, pass);
    wipe(&pass);
    finish(cl, ok, "VeNCrypt");
}

// ---- RSA-AES ----

void handleRsaAes(rfbClientPtr cl, bool aes256) {
    ClientState* s = clientState(cl);
    if (!s) return fail(cl);
    const size_t keyLen = aes256 ? 32 : 16;
    auto hash = [aes256](const Bytes& data) { return aes256 ? sha256(data) : sha1(data); };

    const Bytes& serverMsg = gRsa.publicMessage();
    uint32_t bits = 0;
    if (!writeExact(cl, serverMsg.data(), serverMsg.size()) || !readU32(cl, &bits)) return fail(cl);
    if (bits < kMinClientKeyBits || bits > kMaxClientKeyBits) {
        ALOGW("%s: RSA-AES client key of %u bits refused", peerName(cl), bits);
        return fail(cl);
    }
    const size_t size = (bits + 7) / 8;
    Bytes clientMsg;
    putU32(&clientMsg, bits);
    clientMsg.resize(4 + 2 * size);
    if (!readExact(cl, clientMsg.data() + 4, 2 * size)) return fail(cl);
    RsaPublicKey clientKey;
    if (!clientKey.set(clientMsg.data() + 4, clientMsg.data() + 4 + size, size)) {
        ALOGW("%s: RSA-AES client key invalid", peerName(cl));
        return fail(cl);
    }

    uint8_t serverRandom[32], clientRandom[32];
    Bytes encrypted;
    if (!randomBytes(serverRandom, keyLen) || !clientKey.encrypt(serverRandom, keyLen, &encrypted)) return fail(cl);
    Bytes msg;
    putU16(&msg, static_cast<uint16_t>(encrypted.size()));
    msg.insert(msg.end(), encrypted.begin(), encrypted.end());
    uint16_t len = 0;
    if (!writeExact(cl, msg.data(), msg.size()) || !readU16(cl, &len)) return fail(cl);
    if (len != gRsa.size()) {
        ALOGW("%s: RSA-AES random of %u bytes refused", peerName(cl), len);
        return fail(cl);
    }
    Bytes in(len), plain(gRsa.size());
    if (!readExact(cl, in.data(), len)) return fail(cl);
    const int got = gRsa.decrypt(in.data(), in.size(), plain.data(), plain.size());
    if (got != static_cast<int>(keyLen)) {
        ALOGW("%s: RSA-AES random could not be decrypted", peerName(cl));
        return fail(cl);
    }
    memcpy(clientRandom, plain.data(), keyLen);
    OPENSSL_cleanse(plain.data(), plain.size());

    // Send key = H(clientRandom || serverRandom), receive key = H(serverRandom || clientRandom).
    Bytes cs(clientRandom, clientRandom + keyLen), sc(serverRandom, serverRandom + keyLen);
    cs.insert(cs.end(), serverRandom, serverRandom + keyLen);
    sc.insert(sc.end(), clientRandom, clientRandom + keyLen);
    Bytes sendKey = hash(cs), recvKey = hash(sc);
    s->transport = EaxTransport::create(cl->sock, sendKey.data(), recvKey.data(), keyLen);
    OPENSSL_cleanse(sendKey.data(), sendKey.size());
    OPENSSL_cleanse(recvKey.data(), recvKey.size());
    OPENSSL_cleanse(serverRandom, sizeof(serverRandom));
    OPENSSL_cleanse(clientRandom, sizeof(clientRandom));
    OPENSSL_cleanse(cs.data(), cs.size());
    OPENSSL_cleanse(sc.data(), sc.size());
    if (!s->transport) return fail(cl);
    attachTransport(cl, s->transport.get());

    // Both sides prove they saw the same two public keys.
    Bytes ours(serverMsg), theirs(clientMsg);
    ours.insert(ours.end(), clientMsg.begin(), clientMsg.end());
    theirs.insert(theirs.end(), serverMsg.begin(), serverMsg.end());
    const Bytes serverHash = hash(ours), expected = hash(theirs);
    Bytes clientHash(expected.size());
    if (!writeExact(cl, serverHash.data(), serverHash.size()) ||
        !readExact(cl, clientHash.data(), clientHash.size())) {
        return fail(cl);
    }
    if (!constantTimeEqual(clientHash.data(), expected.data(), expected.size())) {
        ALOGW("%s: RSA-AES key hash mismatch", peerName(cl));
        return fail(cl);
    }

    const uint8_t subtype = 1;  // username + password
    uint8_t ulen = 0, plen = 0;
    if (!writeExact(cl, &subtype, 1) || !readU8(cl, &ulen)) return fail(cl);
    std::string user(ulen, '\0');
    if (!readExact(cl, &user[0], ulen) || !readU8(cl, &plen)) return fail(cl);
    std::string pass(plen, '\0');
    if (!readExact(cl, &pass[0], plen)) return fail(cl);
    const bool ok = !blocked(cl) && gConfig->checkCredentials(user, pass);
    wipe(&pass);
    finish(cl, ok, aes256 ? "RSA-AES-256" : "RSA-AES");
}

void handleRsaAes128(rfbClientPtr cl) {
    handleRsaAes(cl, false);
}

void handleRsaAes256(rfbClientPtr cl) {
    handleRsaAes(cl, true);
}

// ---- VncAuth (compatibility mode) ----

void handleVncAuth(rfbClientPtr cl) {
    std::string password = gConfig->vncAuthPassword();
    if (password.empty()) return fail(cl);  // turned off since the list was sent
    uint8_t challenge[16], expected[16], response[16];
    rfbRandomBytes(challenge);
    memcpy(expected, challenge, sizeof(expected));
    rfbEncryptBytes(expected, &password[0]);
    wipe(&password);
    if (!writeExact(cl, challenge, sizeof(challenge)) || !readExact(cl, response, sizeof(response))) {
        return fail(cl);
    }
    const bool ok = !blocked(cl) && constantTimeEqual(response, expected, sizeof(expected));
    finish(cl, ok, "VncAuth");
}

rfbSecurityHandler gVeNCrypt = {rfbVeNCrypt, handleVeNCrypt, nullptr, RFB_SECURITY_TAG_NONE};
rfbSecurityHandler gRsaAes256 = {129, handleRsaAes256, nullptr, RFB_SECURITY_TAG_NONE};
rfbSecurityHandler gRsaAes128 = {rfbRA2, handleRsaAes128, nullptr, RFB_SECURITY_TAG_NONE};
rfbSecurityHandler gVncAuth = {rfbSecTypeVncAuth, handleVncAuth, nullptr, RFB_SECURITY_TAG_NONE};

}  // namespace

ClientState* clientState(rfbClientPtr cl) {
    return cl ? static_cast<ClientState*>(cl->clientData) : nullptr;
}

// ---- Lockout ----

int Lockout::blockedFor(in_addr_t addr, bool loopback) {
    using namespace std::chrono;
    std::lock_guard<std::mutex> lock(mLock);
    const auto now = steady_clock::now();
    for (auto it = mEntries.begin(); it != mEntries.end();) {
        it = now - it->second.last > hours(24) ? mEntries.erase(it) : std::next(it);
    }
    auto left = seconds(0);
    if (!loopback && now < mGlobalUntil) left = duration_cast<seconds>(mGlobalUntil - now) + seconds(1);
    auto it = mEntries.find(addr);
    if (it != mEntries.end() && now < it->second.until) {
        left = std::max(left, duration_cast<seconds>(it->second.until - now) + seconds(1));
    }
    return static_cast<int>(left.count());
}

void Lockout::failure(in_addr_t addr, bool loopback) {
    using namespace std::chrono;
    std::lock_guard<std::mutex> lock(mLock);
    const auto now = steady_clock::now();
    Entry& e = mEntries[addr];
    e.failures++;
    e.last = now;
    char ip[INET_ADDRSTRLEN] = "?";
    in_addr a{addr};
    inet_ntop(AF_INET, &a, ip, sizeof(ip));
    if (e.failures >= 3) {
        // 30 s after the 3rd failure, doubling with each further one, at most an hour.
        const auto block = std::min<seconds>(seconds(30) * (1 << std::min(e.failures - 3, 7)), hours(1));
        e.until = now + block;
        ALOGW("%s: %d failed logins, blocked for %lld s", ip, e.failures, static_cast<long long>(block.count()));
    }
    if (loopback) return;
    mRecent.push_back(now);
    while (!mRecent.empty() && now - mRecent.front() > minutes(10)) mRecent.pop_front();
    if (mRecent.size() >= 20 && now >= mGlobalUntil) {
        mGlobalUntil = now + minutes(5);
        ALOGW("%zu failed logins in 10 minutes: refusing all network logins for 5 minutes", mRecent.size());
    }
}

void Lockout::success(in_addr_t addr) {
    std::lock_guard<std::mutex> lock(mLock);
    mEntries.erase(addr);
}

// ---- setup ----

bool securityInit(Config* config, Lockout* lockout, const std::string& dataDir, SecurityInfo* info) {
    gConfig = config;
    gLockout = lockout;
    if (!gTls.loadOrCreate(dataDir + "/tls.key", dataDir + "/tls.crt", "Orin Nano") ||
        !gRsa.loadOrCreate(dataDir + "/rsa.key")) {
        return false;
    }
    gTlsCtx = createTlsContext(gTls);
    if (gTlsCtx == nullptr) return false;
    info->tlsFingerprint = gTls.fingerprint();
    info->rsaFingerprint = gRsa.fingerprint();
    ALOGI("VeNCrypt certificate SHA-256 %s", info->tlsFingerprint.c_str());
    ALOGI("RSA-AES host key %s", info->rsaFingerprint.c_str());
    securityUpdate();
    return true;
}

void securityUpdate() {
    std::lock_guard<std::mutex> lock(gRegisterLock);
    // libvncserver's (un)register follows each handler's next pointer, so rebuild the whole list: remove all,
    // clear the links, then register in reverse order (each registration goes to the front).
    for (rfbSecurityHandler* h : {&gVeNCrypt, &gRsaAes256, &gRsaAes128, &gVncAuth}) {
        rfbUnregisterChannelSecurityHandler(h);
    }
    for (rfbSecurityHandler* h : {&gVeNCrypt, &gRsaAes256, &gRsaAes128, &gVncAuth}) h->next = nullptr;
    const bool compat = !gConfig->vncAuthPassword().empty();
    if (compat) rfbRegisterChannelSecurityHandler(&gVncAuth);
    rfbRegisterChannelSecurityHandler(&gRsaAes128);
    rfbRegisterChannelSecurityHandler(&gRsaAes256);
    rfbRegisterChannelSecurityHandler(&gVeNCrypt);
    ALOGI("security types: VeNCrypt X509Plain, RSA-AES-256, RSA-AES%s", compat ? ", VncAuth (compatibility)" : "");
}

}  // namespace orinvnc
