// SPDX-License-Identifier: GPL-2.0-or-later
// orinvnc host test server: orinvnc's authentication, settings and control socket (src/Config, Control, Crypto,
// Network, Security, Transport) on the build host with a synthetic framebuffer, to test the handshakes with real
// viewers (TigerVNC vncviewer) and hosttest/client_test.py before a device build.
//   hostserver <data dir> <port> <control socket path> [lan]
// Listens on 127.0.0.1 (and with "lan", on 0.0.0.0 with orinvnc's LAN rules). No capture, no input.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <vector>

#include "../src/Config.h"
#include "../src/Control.h"
#include "../src/Log.h"
#include "../src/Network.h"
#include "../src/Security.h"

#include <rfb/rfb.h>

using namespace orinvnc;

namespace {

volatile sig_atomic_t gStop = 0;
Config gConfig;
Lockout gLockout;
Control gControl;
SecurityInfo gInfo;
Origin gPendingOrigin = Origin::Loopback;
in_addr_t gPendingPeer = 0;
std::atomic<int> gClients{0};
std::atomic<int> gKeys{0};

void clientGone(rfbClientPtr cl) {
    delete clientState(cl);
    cl->clientData = nullptr;
    --gClients;
    ALOGI("client gone");
}

rfbNewClientAction newClient(rfbClientPtr cl) {
    auto* s = new ClientState;
    s->origin = gPendingOrigin;
    s->peer = gPendingPeer;
    cl->clientData = s;
    cl->clientGoneHook = clientGone;
    ++gClients;
    return RFB_CLIENT_ACCEPT;
}

void keyEvent(rfbBool down, rfbKeySym keysym, rfbClientPtr) {
    ++gKeys;
    ALOGI("key %s 0x%x (input %s)", down ? "down" : "up", keysym,
          gConfig.get().full || gControl.deviceUnlocked() ? "allowed" : "dropped");
}

int controlSocket(const char* path) {
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_un sa{};
    sa.sun_family = AF_UNIX;
    strncpy(sa.sun_path, path, sizeof(sa.sun_path) - 1);
    unlink(path);
    if (fd < 0 || bind(fd, reinterpret_cast<sockaddr*>(&sa), sizeof(sa)) != 0) return -1;
    return fd;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 4) {
        fprintf(stderr, "usage: %s <data dir> <port> <control socket> [lan]\n", argv[0]);
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, [](int) { gStop = 1; });
    signal(SIGINT, [](int) { gStop = 1; });
    const std::string dir = argv[1];
    const int port = atoi(argv[2]);
    const bool lanListener = argc > 4 && strcmp(argv[4], "lan") == 0;
    mkdir(dir.c_str(), 0700);
    if (!gConfig.load(dir) || !securityInit(&gConfig, &gLockout, dir, &gInfo)) return 1;

    const int w = 640, h = 480;
    std::vector<uint8_t> fb(w * h * 4);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            uint8_t* p = &fb[(y * w + x) * 4];
            p[0] = static_cast<uint8_t>(x * 255 / w);
            p[1] = static_cast<uint8_t>(y * 255 / h);
            p[2] = 128;
            p[3] = 255;
        }
    }
    rfbScreenInfoPtr screen = rfbGetScreen(&argc, argv, w, h, 8, 3, 4);
    screen->desktopName = "orinvnc host test";
    screen->port = 0;
    screen->ipv6port = 0;
    screen->httpPort = 0;
    screen->autoPort = FALSE;
    screen->alwaysShared = TRUE;
    screen->newClientHook = newClient;
    screen->kbdAddEvent = keyEvent;
    screen->frameBuffer = reinterpret_cast<char*>(fb.data());
    rfbInitServer(screen);
    screen->backgroundLoop = TRUE;

    const int ctl = controlSocket(argv[3]);
    gControl.start(ctl, &gConfig, [&] {
        std::ostringstream o;
        o << "port=" << port << "\nclients=" << gClients.load() << "\nkeys=" << gKeys.load()
          << "\ntls_sha256=" << gInfo.tlsFingerprint << "\nrsa_fingerprint=" << gInfo.rsaFingerprint << "\n";
        return o.str();
    }, [] {});

    const int lfd = listenOn(lanListener ? htonl(INADDR_ANY) : htonl(INADDR_LOOPBACK), port);
    if (lfd < 0) return 1;
    ALOGI("host test server on port %d, control %s", port, argv[3]);
    uint64_t generation = gConfig.generation();
    while (!gStop) {
        if (gConfig.generation() != generation) {
            generation = gConfig.generation();
            securityUpdate();
        }
        pollfd p{lfd, POLLIN, 0};
        if (poll(&p, 1, 200) <= 0) continue;
        const int fd = accept4(lfd, nullptr, nullptr, SOCK_CLOEXEC);
        if (fd < 0) continue;
        Origin origin;
        in_addr_t peer;
        if (!classifyConnection(fd, gConfig.get().lan, &origin, &peer) ||
            gLockout.blockedFor(peer, origin == Origin::Loopback) > 0) {
            ALOGW("connection refused");
            close(fd);
            continue;
        }
        gPendingOrigin = origin;
        gPendingPeer = peer;
        rfbClientPtr cl = rfbNewClient(screen, fd);
        if (cl != nullptr && !cl->onHold) rfbStartOnHoldClient(cl);
    }
    rfbShutdownServer(screen, TRUE);
    rfbScreenCleanup(screen);
    return 0;
}
