// SPDX-License-Identifier: GPL-2.0-or-later
// orinvnc: native VNC server for the Orin Nano build (notes: decisions.md 2026-12-03, roadmap Phase 4).
//  - capture: secure virtual display mirroring the main display (Capture.cpp), only while a client is connected
//  - input: uinput touchscreen + keyboard (Input.cpp)
//  - network: listens on 127.0.0.1 and the Tailscale interface's IPv4 address only (never the LAN), VNC password
//    from a root-only file. Re-binds when the Tailscale address appears or changes.
// Properties (read at start unless noted):
//  persist.orinvnc.port         TCP port (default 5901 while testing side by side with droidVNC-NG)
//  persist.orinvnc.interface    Tailscale interface (default tun1; checked every 2 s)
//  persist.orinvnc.scale        framebuffer scale, 0.25-1.0 (default 1.0)
//  persist.orinvnc.max_fps      capture rate cap (default 30)
//  persist.orinvnc.right_button "back" = right click sends BACK (read per click; default: ignored)
#define LOG_TAG "orinvnc"

#include <arpa/inet.h>
#include <fcntl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdarg>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <android-base/file.h>
#include <android-base/parsedouble.h>
#include <android-base/properties.h>
#include <android-base/strings.h>
#include <binder/ProcessState.h>
#include <log/log.h>

#include "Capture.h"
#include "Input.h"  // includes rfb/rfb.h after the Android headers (zconf.h `far`)

using namespace orinvnc;
using android::base::GetIntProperty;
using android::base::GetProperty;

namespace {

constexpr const char* kPasswordFile = "/data/misc/orinvnc/password";

struct Listener {
    std::string label;
    in_addr_t addr = 0;
    int fd = -1;
};

volatile sig_atomic_t gStop = 0;
rfbScreenInfoPtr gScreen = nullptr;
Capture gCapture;
Input gInput;
DisplayGeometry gGeometry;
std::vector<uint8_t> gFramebuffer;
int gClients = 0;
float gScale = 1.0f;
float gMaxFps = 30.0f;
char* gPasswords[2] = {nullptr, nullptr};

void onSignal(int) {
    gStop = 1;
}

// libvncserver's rfbLog/rfbErr go to logcat (they never contain the password).
void toLogcat(const char* format, ...) {
    va_list args;
    va_start(args, format);
    LOG_PRI_VA(ANDROID_LOG_INFO, LOG_TAG, format, args);
    va_end(args);
}

bool readPassword() {
    std::string pw;
    if (!android::base::ReadFileToString(kPasswordFile, &pw)) {
        ALOGE("no password file %s (create it as root: mode 0600, owner graphics); not serving", kPasswordFile);
        return false;
    }
    pw = android::base::Trim(pw);
    if (pw.empty()) {
        ALOGE("password file is empty; not serving");
        return false;
    }
    if (pw.size() > 8) ALOGW("VNC authentication uses only the first 8 characters of the password");
    gPasswords[0] = strdup(pw.c_str());
    std::fill(pw.begin(), pw.end(), '\0');
    return true;
}

uint32_t evenScaled(uint32_t v) {
    return std::max<uint32_t>(2, static_cast<uint32_t>(std::lround(v * gScale)) & ~1u);
}

void fbSize(const DisplayGeometry& g, uint32_t* w, uint32_t* h) {
    *w = evenScaled(g.logicalWidth);
    *h = evenScaled(g.logicalHeight);
}

void startCapture() {
    uint32_t w, h;
    fbSize(gGeometry, &w, &h);
    if (!gCapture.start(gGeometry, w, h, gMaxFps)) return;
    gInput.setGeometry(gGeometry, w, h);
}

// Display rotated or mode changed: new framebuffer size for the clients, new capture.
void applyGeometry(const DisplayGeometry& g) {
    uint32_t w, h;
    fbSize(g, &w, &h);
    gGeometry = g;
    gFramebuffer.assign(static_cast<size_t>(w) * h * 4, 0);
    rfbNewFramebuffer(gScreen, reinterpret_cast<char*>(gFramebuffer.data()), w, h, 8, 3, 4);
    gScreen->serverFormat.redShift = 0;  // CpuConsumer RGBA_8888: bytes R,G,B,A (little endian)
    gScreen->serverFormat.greenShift = 8;
    gScreen->serverFormat.blueShift = 16;
    gInput.setGeometry(g, w, h);
    if (gCapture.running()) startCapture();
    ALOGI("framebuffer %ux%u (display %ux%u, rotation %d)", w, h, g.logicalWidth, g.logicalHeight,
          static_cast<int>(g.orientation));
}

void clientGone(rfbClientPtr cl) {
    gInput.releaseAll();
    if (--gClients <= 0) {
        gClients = 0;
        gCapture.stop();
    }
    ALOGI("client %s disconnected (%d left)", cl->host ? cl->host : "?", gClients);
}

enum rfbNewClientAction newClient(rfbClientPtr cl) {
    cl->clientGoneHook = clientGone;
    ++gClients;
    ALOGI("client %s connected (%d)", cl->host ? cl->host : "?", gClients);
    if (!gCapture.running()) startCapture();
    return RFB_CLIENT_ACCEPT;
}

void pointerEvent(int buttonMask, int x, int y, rfbClientPtr cl) {
    gInput.pointer(buttonMask, x, y);
    rfbDefaultPtrAddEvent(buttonMask, x, y, cl);
}

void keyEvent(rfbBool down, rfbKeySym keysym, rfbClientPtr) {
    gInput.key(down, keysym);
}

in_addr_t interfaceAddress(const std::string& name) {
    int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (s < 0) return 0;
    ifreq ifr{};
    strlcpy(ifr.ifr_name, name.c_str(), sizeof(ifr.ifr_name));
    in_addr_t addr = 0;
    if (ioctl(s, SIOCGIFADDR, &ifr) == 0) {
        addr = reinterpret_cast<sockaddr_in*>(&ifr.ifr_addr)->sin_addr.s_addr;
    }
    close(s);
    return addr;
}

int listenOn(in_addr_t addr, int port) {
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_port = htons(static_cast<uint16_t>(port));
    sa.sin_addr.s_addr = addr;
    if (bind(fd, reinterpret_cast<sockaddr*>(&sa), sizeof(sa)) < 0 || listen(fd, 4) < 0) {
        char ip[INET_ADDRSTRLEN] = "?";
        inet_ntop(AF_INET, &sa.sin_addr, ip, sizeof(ip));
        ALOGE("listen %s:%d: %s", ip, port, strerror(errno));
        close(fd);
        return -1;
    }
    return fd;
}

void updateListener(Listener* l, in_addr_t addr, int port) {
    if (l->fd >= 0 && l->addr == addr) return;
    if (l->fd >= 0) {
        close(l->fd);
        l->fd = -1;
        ALOGI("%s: address gone or changed, stopped listening", l->label.c_str());
    }
    l->addr = addr;
    if (addr == 0) return;
    l->fd = listenOn(addr, port);
    if (l->fd >= 0) {
        char ip[INET_ADDRSTRLEN];
        in_addr a{addr};
        inet_ntop(AF_INET, &a, ip, sizeof(ip));
        ALOGI("%s: listening on %s:%d", l->label.c_str(), ip, port);
    }
}

void acceptFrom(Listener* l) {
    if (l->fd < 0) return;
    while (true) {
        int fd = accept4(l->fd, nullptr, nullptr, SOCK_CLOEXEC);
        if (fd < 0) return;
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        rfbNewClient(gScreen, fd);  // libvncserver owns the socket from here (closes it on disconnect)
    }
}

}  // namespace

int main() {
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, onSignal);
    signal(SIGINT, onSignal);
    rfbLog = toLogcat;
    rfbErr = toLogcat;

    // No password, no server. Wait instead of exiting: init would restart us in a loop.
    while (!readPassword()) {
        if (gStop) return 0;
        sleep(30);
    }

    const int port = GetIntProperty("persist.orinvnc.port", 5901, 1, 65535);
    const std::string tsInterface = GetProperty("persist.orinvnc.interface", "tun1");
    if (!android::base::ParseFloat(GetProperty("persist.orinvnc.scale", "1.0"), &gScale, 0.25f, 1.0f)) gScale = 1.0f;
    gMaxFps = static_cast<float>(GetIntProperty("persist.orinvnc.max_fps", 30, 1, 120));

    android::ProcessState::self()->startThreadPool();  // BufferQueue callbacks arrive over binder

    DisplayGeometry geometry;
    while (!Capture::queryGeometry(&geometry)) {
        if (gStop) return 0;
        ALOGW("waiting for a display");
        sleep(2);
    }
    if (!gInput.open(geometry.naturalWidth, geometry.naturalHeight)) return 1;

    uint32_t w, h;
    fbSize(geometry, &w, &h);
    gScreen = rfbGetScreen(nullptr, nullptr, static_cast<int>(w), static_cast<int>(h), 8, 3, 4);
    if (gScreen == nullptr) return 1;
    gScreen->desktopName = "Orin Nano";
    gScreen->port = 0;       // libvncserver must not open its own listeners (it would bind 0.0.0.0)
    gScreen->ipv6port = 0;
    gScreen->httpPort = 0;
    gScreen->autoPort = FALSE;
    gScreen->alwaysShared = TRUE;
    gScreen->authPasswdData = gPasswords;
    gScreen->passwordCheck = rfbCheckPasswordByList;
    gScreen->newClientHook = newClient;
    gScreen->ptrAddEvent = pointerEvent;
    gScreen->kbdAddEvent = keyEvent;
    gScreen->deferUpdateTime = 5;
    gScreen->handleEventsEagerly = TRUE;
    gFramebuffer.assign(static_cast<size_t>(w) * h * 4, 0);
    gScreen->frameBuffer = reinterpret_cast<char*>(gFramebuffer.data());
    rfbInitServer(gScreen);
    applyGeometry(geometry);

    Listener loopback{"localhost"};
    Listener tailscale{tsInterface};
    updateListener(&loopback, htonl(INADDR_LOOPBACK), port);

    auto nextCheck = std::chrono::steady_clock::time_point{};
    while (!gStop) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= nextCheck) {
            nextCheck = now + std::chrono::seconds(2);
            updateListener(&tailscale, interfaceAddress(tsInterface), port);
            if (loopback.fd < 0) updateListener(&loopback, htonl(INADDR_LOOPBACK), port);
            DisplayGeometry g;
            if (Capture::queryGeometry(&g) && g != gGeometry) applyGeometry(g);
        }

        pollfd fds[2] = {{loopback.fd, POLLIN, 0}, {tailscale.fd, POLLIN, 0}};
        if (poll(fds, 2, 0) > 0) {
            if (fds[0].revents & POLLIN) acceptFrom(&loopback);
            if (fds[1].revents & POLLIN) acceptFrom(&tailscale);
        }

        // Client I/O; waits up to 10 ms when idle (the capture flag is checked after each round).
        rfbProcessEvents(gScreen, gClients > 0 ? 10000 : 200000);
        if (gClients > 0) {
            gCapture.update(gFramebuffer.data(), [](uint32_t x1, uint32_t y1, uint32_t x2, uint32_t y2) {
                rfbMarkRectAsModified(gScreen, static_cast<int>(x1), static_cast<int>(y1), static_cast<int>(x2),
                                      static_cast<int>(y2));
            });
        }
    }

    ALOGI("stopping");
    gCapture.stop();
    gInput.close();
    rfbShutdownServer(gScreen, TRUE);
    rfbScreenCleanup(gScreen);
    for (Listener* l : {&loopback, &tailscale}) {
        if (l->fd >= 0) close(l->fd);
    }
    return 0;
}
