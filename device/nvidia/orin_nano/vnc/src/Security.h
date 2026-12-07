// SPDX-License-Identifier: GPL-2.0-or-later
// orinvnc: authentication (notes: findings/first-boot-access.md).
//  - VeNCrypt (19) sub-type X509Plain (262): TLS with our self-signed certificate, then username + password.
//  - RSA-AES (5: AES-128-EAX/SHA-1, 129: AES-256-EAX/SHA-256): RSA key exchange, everything after it encrypted,
//    then username + password. The unencrypted "ne" variants (6/130) are not offered.
//  - VncAuth (2): only in compatibility mode (8-character password, no encryption).
// Registered as libvncserver *channel* security handlers: libvncserver then sends only our list and never falls
// back to its own None/VncAuth logic. Each handler runs the whole exchange on the client's input thread and ends
// with the SecurityResult.
#pragma once

#include <netinet/in.h>

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <deque>

#include "Config.h"
#include "Transport.h"

typedef struct _rfbClientRec* rfbClientPtr;

namespace orinvnc {

// Where a connection comes from (decided when it is accepted, main.cpp).
enum class Origin { Loopback, Tailscale, Lan };

// Per-client state, in cl->clientData (created in newClient, freed in clientGone after libvncserver joined the
// client's threads).
struct ClientState {
    Origin origin = Origin::Loopback;
    in_addr_t peer = 0;
    bool authenticated = false;
    std::unique_ptr<Transport> transport;
};

ClientState* clientState(rfbClientPtr cl);

// Failed logins: per source address, a growing block after a few failures; plus a global limit against guessing
// from many addresses. Loopback (adb forward) only has the per-address limit.
class Lockout {
  public:
    // Seconds the address must still wait (0 = allowed).
    int blockedFor(in_addr_t addr, bool loopback);
    void failure(in_addr_t addr, bool loopback);
    void success(in_addr_t addr);

  private:
    struct Entry {
        int failures = 0;
        std::chrono::steady_clock::time_point until;
        std::chrono::steady_clock::time_point last;
    };
    std::mutex mLock;
    std::map<in_addr_t, Entry> mEntries;
    std::deque<std::chrono::steady_clock::time_point> mRecent;  // non-loopback failures, last 10 minutes
    std::chrono::steady_clock::time_point mGlobalUntil;
};

struct SecurityInfo {
    std::string tlsFingerprint;  // SHA-256 of the certificate, XX:XX:...
    std::string rsaFingerprint;  // RealVNC style, xx-xx-... (8 bytes)
};

// Loads or creates the TLS identity and RSA key in dataDir and registers the handlers.
bool securityInit(Config* config, Lockout* lockout, const std::string& dataDir, SecurityInfo* info);
// Re-registers the handler list (compatibility mode on/off).
void securityUpdate();

}  // namespace orinvnc
