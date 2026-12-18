// SPDX-License-Identifier: GPL-2.0-or-later
// orinvnc: native VNC server for the Orin Nano build (notes: decisions.md 2026-12-03 and 2026-12-06, roadmap
// Phase 5 "First-boot access without adb", findings/first-boot-access.md).
//  - capture: virtual display mirroring the main display (Capture.cpp), only while a client is connected;
//    secure (FLAG_SECURE layers visible) only with full device control
//  - input: uinput touchscreen + keyboard (Input.cpp); in limited mode dropped while the device is locked
//  - authentication: VeNCrypt X509Plain, RSA-AES, VncAuth only in compatibility mode (Security.cpp), with a
//    guessing lockout; settings in /data/misc/orinvnc (Config.cpp), changed through /dev/socket/orinvnc by the
//    Remote access settings app (Control.cpp)
//  - network (Network.cpp): LAN access off = 127.0.0.1 + the Tailscale address; on = also private LAN addresses
// Properties (read at start unless noted):
//  persist.orinvnc.port         TCP port (default 5900, the standard VNC port)
//  persist.orinvnc.interface    Tailscale interface (default: any, 100.64.0.0/10 only; checked every 2 s)
//  persist.orinvnc.scale        framebuffer scale, 0.25-1.0 (default 1.0)
//  persist.orinvnc.max_fps      capture rate, 1-120 (default 30); paced here, SurfaceFlinger is not capped
//  persist.orinvnc.right_button "back" = right click sends BACK (read per click; default: ignored)
// Without init (e.g. started as root by a Magisk service script) orinvnc creates /dev/socket/orinvnc itself.
// `orinvnc control` is a client for that socket: one request per stdin line, replies on stdout; after a WATCH
// line it stays connected, forwards further stdin lines (LOCKED 0|1) and prints notifications (CHANGED).
#define LOG_TAG "orinvnc"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#include <android-base/parsedouble.h>
#include <android-base/properties.h>
#include <binder/ProcessState.h>
#include <cutils/sockets.h>
#include <log/log.h>

#include "Capture.h"
#include "Config.h"
#include "Control.h"
#include "Input.h"  // includes rfb/rfb.h after the Android headers (zconf.h `far`)
extern "C" {
#include <rfb/rfbregion.h>  // sraRgnEmpty (no C++ guard of its own)
}
#include "Network.h"
#include "Security.h"

using namespace orinvnc;
using android::base::GetIntProperty;
using android::base::GetProperty;

namespace {

constexpr const char* kDataDir = "/data/misc/orinvnc";
constexpr const char* kControlPath = "/dev/socket/orinvnc";  // where init puts the "orinvnc" socket
constexpr int kMaxUnauthenticated = 8;  // connections still in the handshake (each holds a thread)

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
std::atomic<int> gClients{0};
std::mutex gInputLock;
float gScale = 1.0f;
float gMaxFps = 30.0f;
std::chrono::steady_clock::time_point gNextFrameAt;  // capture pacing: the next frame is used at or after this
// Last forwarded input (steady_clock ticks; client threads write it). For kInputActive after input the capture
// looks at the full rate even on an unchanged picture (an app answers a tap a few frames later), instead of the
// 100 ms idle backoff that made taps feel laggy over VNC (Pi 5, 2026-12-17).
std::atomic<int64_t> gInputAt{0};
constexpr std::chrono::milliseconds kInputActive{1000};

void noteInput() {
    gInputAt.store(std::chrono::steady_clock::now().time_since_epoch().count(), std::memory_order_relaxed);
}
int gKickPhase = 0;
std::chrono::steady_clock::time_point gKickAt;
int gPort = 5900;

Config gConfig;
Lockout gLockout;
Control gControl;
SecurityInfo gSecurityInfo;
std::atomic<bool> gFull{false};
std::atomic<bool> gLan{false};
// Set by acceptFrom right before rfbNewClient, which calls newClient synchronously (main thread only).
Origin gPendingOrigin = Origin::Loopback;
in_addr_t gPendingPeer = 0;

void onSignal(int) {
    gStop = 1;
}

// libvncserver's rfbLog/rfbErr go to logcat (they never contain a password).
void toLogcat(const char* format, ...) {
    va_list args;
    va_start(args, format);
    LOG_PRI_VA(ANDROID_LOG_INFO, LOG_TAG, format, args);
    va_end(args);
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
    if (!gCapture.start(gGeometry, w, h, gFull)) return;
    gInput.setGeometry(gGeometry, w, h);
    gKickPhase = 1;
    gKickAt = std::chrono::steady_clock::now() + std::chrono::milliseconds(150);
}

// Forced redraw after a capture start (Capture::kick): nudge, then restore in a later round.
void runKick() {
    if (gKickPhase == 0 || std::chrono::steady_clock::now() < gKickAt) return;
    gCapture.kick(gKickPhase == 1);
    gKickPhase = gKickPhase == 1 ? 2 : 0;
    gKickAt = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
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

// Full device control, or limited mode with the device reported unlocked by the settings app.
bool inputAllowed() {
    return gFull || gControl.deviceUnlocked();
}

// Threaded mode (as droidVNC-NG): each client has an input and an output thread, so touches are injected the
// moment they arrive instead of waiting behind an encode in a single loop (input lag, boot 63). Hooks below run
// on client threads, except newClient (main thread, from rfbNewClient). The main thread owns capture.
// clientGone runs after libvncserver joined the client's threads, so the state can go.
void clientGone(rfbClientPtr cl) {
    {
        std::lock_guard<std::mutex> lock(gInputLock);
        gInput.releaseAll();
    }
    delete clientState(cl);
    cl->clientData = nullptr;
    const int left = std::max(0, --gClients);
    ALOGI("client %s disconnected (%d left)", cl->host ? cl->host : "?", left);
}

enum rfbNewClientAction newClient(rfbClientPtr cl) {
    auto* state = new ClientState;
    state->origin = gPendingOrigin;
    state->peer = gPendingPeer;
    cl->clientData = state;
    cl->clientGoneHook = clientGone;
    const int n = ++gClients;
    static const char* const kOrigin[] = {"localhost", "Tailscale", "LAN"};
    ALOGI("client %s connected via %s (%d)", cl->host ? cl->host : "?", kOrigin[static_cast<int>(state->origin)], n);
    if (!gCapture.running()) {
        // The first client of a capture must not see the previous session's last picture (a stale image looks
        // like a frozen screen if the capture fails to deliver): black until the first frame.
        std::fill(gFramebuffer.begin(), gFramebuffer.end(), 0);
        startCapture();
    }
    return RFB_CLIENT_ACCEPT;
}

void pointerEvent(int buttonMask, int x, int y, rfbClientPtr cl) {
    {
        std::lock_guard<std::mutex> lock(gInputLock);
        if (inputAllowed()) {
            gInput.pointer(buttonMask, x, y);
            noteInput();
        } else {
            gInput.releaseAll();
        }
    }
    rfbDefaultPtrAddEvent(buttonMask, x, y, cl);
}

void keyEvent(rfbBool down, rfbKeySym keysym, rfbClientPtr) {
    std::lock_guard<std::mutex> lock(gInputLock);
    if (inputAllowed()) {
        gInput.key(down, keysym);
        noteInput();
    } else {
        gInput.releaseAll();
    }
}

void closeListener(Listener* l) {
    if (l->fd < 0) return;
    close(l->fd);
    l->fd = -1;
    l->addr = 0;
    ALOGI("%s: stopped listening", l->label.c_str());
}

void updateListener(Listener* l, in_addr_t addr) {
    if (l->fd >= 0 && l->addr == addr) return;
    if (l->fd >= 0) closeListener(l);
    if (addr == 0 && l->label != "LAN") return;
    l->addr = addr;
    l->fd = listenOn(addr, gPort);
    if (l->fd >= 0) ALOGI("%s: listening on %s:%d", l->label.c_str(), ipString(addr).c_str(), gPort);
}

int unauthenticatedClients() {
    int n = 0;
    rfbClientIteratorPtr it = rfbGetClientIterator(gScreen);
    while (rfbClientPtr cl = rfbClientIteratorNext(it)) {
        ClientState* s = clientState(cl);
        if (s && !s->authenticated) ++n;
    }
    rfbReleaseClientIterator(it);
    return n;
}

// True if a logged-in client needs a new frame: it waits for an update (a FramebufferUpdateRequest that no update
// has answered yet: libvncserver adds to requestedRegion on a request and empties it when it sends), or it has
// been sent everything captured so far (modifiedRegion empty: libvncserver removes what it sends), so the next
// frame is captured while the viewer still draws the last one. At most one unsent frame is captured ahead, so
// SurfaceFlinger composes the VNC picture at the viewer's pace (RealVNC/ZRLE ~5/s), not at max_fps.
// Capturing only on request made every frame wait for capture (Pi 5 under a game: ~39 ms), encoding (~7 ms) and
// the viewer (~20 ms) in a row: 12 frames/s at AVNC (atrace 2026-12-18).
bool clientNeedsFrame() {
    bool want = false;
    rfbClientIteratorPtr it = rfbGetClientIterator(gScreen);
    while (rfbClientPtr cl = rfbClientIteratorNext(it)) {
        ClientState* s = clientState(cl);
        if (!s || !s->authenticated) continue;
        LOCK(cl->updateMutex);
        if (!sraRgnEmpty(cl->requestedRegion) || sraRgnEmpty(cl->modifiedRegion)) want = true;
        UNLOCK(cl->updateMutex);
    }
    rfbReleaseClientIterator(it);
    return want;
}

void acceptFrom(Listener* l) {
    if (l->fd < 0) return;
    while (true) {
        const int fd = accept4(l->fd, nullptr, nullptr, SOCK_CLOEXEC);
        if (fd < 0) return;
        Origin origin;
        in_addr_t peer;
        if (!classifyConnection(fd, gLan, &origin, &peer)) {
            close(fd);
            continue;
        }
        const int wait = gLockout.blockedFor(peer, origin == Origin::Loopback);
        if (wait > 0) {
            ALOGW("%s: refused, blocked for %d s after failed logins", ipString(peer).c_str(), wait);
            close(fd);
            continue;
        }
        if (unauthenticatedClients() >= kMaxUnauthenticated) {
            ALOGW("%s: refused, too many connections still logging in", ipString(peer).c_str());
            close(fd);
            continue;
        }
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        gPendingOrigin = origin;
        gPendingPeer = peer;
        // libvncserver owns the socket from here (closes it on disconnect); starts the client's threads.
        rfbClientPtr cl = rfbNewClient(gScreen, fd);
        if (cl != nullptr && !cl->onHold) rfbStartOnHoldClient(cl);
    }
}

// Closes connections the new settings no longer allow: all of them after a credentials change, LAN ones when
// LAN access goes off.
void disconnectClients(bool all, bool lan) {
    rfbClientIteratorPtr it = rfbGetClientIterator(gScreen);
    while (rfbClientPtr cl = rfbClientIteratorNext(it)) {
        ClientState* s = clientState(cl);
        if (all || (lan && s && s->origin == Origin::Lan)) {
            ALOGI("disconnecting %s (settings changed)", cl->host ? cl->host : "?");
            rfbCloseClient(cl);
        }
    }
    rfbReleaseClientIterator(it);
}

std::string statusLines() {
    std::ostringstream out;
    out << "port=" << gPort << "\n";
    const in_addr_t ts = tailscaleAddress(GetProperty("persist.orinvnc.interface", ""));
    out << "tailscale=" << (ts ? ipString(ts) : "") << "\n";
    std::string lan;
    for (const std::string& a : lanAddresses()) lan += (lan.empty() ? "" : ",") + a;
    out << "lan_addresses=" << lan << "\n";
    out << "clients=" << gClients.load() << "\n";
    out << "tls_sha256=" << gSecurityInfo.tlsFingerprint << "\n";
    out << "rsa_fingerprint=" << gSecurityInfo.rsaFingerprint << "\n";
    return out.str();
}

}  // namespace

namespace {

// The control socket when init didn't create one: only when running as root (no init service), mode 0660
// root:system like the init socket. Control::peerAllowed still admits only root and system.
int ownControlSocket() {
    if (getuid() != 0) return -1;
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    strlcpy(addr.sun_path, kControlPath, sizeof(addr.sun_path));
    unlink(kControlPath);
    const mode_t old = umask(0177);
    const bool bound = bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0;
    umask(old);
    if (!bound || chown(kControlPath, 0, 1000) != 0 || chmod(kControlPath, 0660) != 0) {
        ALOGE("control socket %s: %s", kControlPath, strerror(errno));
        close(fd);
        return -1;
    }
    ALOGI("no init socket: created %s", kControlPath);
    return fd;
}

int connectControl() {
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    strlcpy(addr.sun_path, kControlPath, sizeof(addr.sun_path));
    if (fd < 0 || connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        fprintf(stderr, "orinvnc control: %s: %s\n", kControlPath, strerror(errno));
        if (fd >= 0) close(fd);
        return -1;
    }
    return fd;
}

bool sendLine(int fd, const std::string& line) {
    const std::string s = line + "\n";
    return send(fd, s.data(), s.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(s.size());
}

void copyReplies(int fd) {
    char buf[512];
    ssize_t n;
    while ((n = recv(fd, buf, sizeof(buf), 0)) > 0) fwrite(buf, 1, static_cast<size_t>(n), stdout);
    fflush(stdout);
}

int controlClient() {
    std::string line;
    char buf[1024];
    while (fgets(buf, sizeof(buf), stdin)) {
        line = buf;
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        if (line.empty()) continue;
        const int fd = connectControl();
        if (fd < 0) return 1;
        if (!sendLine(fd, line)) {
            close(fd);
            return 1;
        }
        if (line != "WATCH") {
            copyReplies(fd);
            close(fd);
            continue;
        }
        // WATCH: forward stdin to the socket and the socket to stdout until either side ends.
        pollfd fds[2] = {{STDIN_FILENO, POLLIN, 0}, {fd, POLLIN, 0}};
        while (poll(fds, 2, -1) >= 0) {
            if (fds[1].revents & (POLLIN | POLLHUP | POLLERR)) {
                const ssize_t n = recv(fd, buf, sizeof(buf), 0);
                if (n <= 0) break;
                fwrite(buf, 1, static_cast<size_t>(n), stdout);
                fflush(stdout);
            }
            if (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
                const ssize_t n = read(STDIN_FILENO, buf, sizeof(buf));
                if (n <= 0 || send(fd, buf, static_cast<size_t>(n), MSG_NOSIGNAL) != n) break;
            }
        }
        close(fd);
        return 0;
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && strcmp(argv[1], "control") == 0) return controlClient();
    if (argc != 1) {
        fprintf(stderr, "usage: orinvnc [control]\n");
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, onSignal);
    signal(SIGINT, onSignal);
    rfbLog = toLogcat;
    rfbErr = toLogcat;

    // Without settings or keys there is nothing safe to serve. Wait instead of exiting: init would restart us in
    // a loop.
    while (!gConfig.load(kDataDir) || !securityInit(&gConfig, &gLockout, kDataDir, &gSecurityInfo)) {
        if (gStop) return 0;
        ALOGE("settings or keys unusable in %s; retrying in 30 s", kDataDir);
        sleep(30);
    }
    Config::Snapshot settings = gConfig.get();
    gFull = settings.full;
    gLan = settings.lan;
    uint64_t generation = gConfig.generation();
    uint64_t credentials = gConfig.credentialsVersion();
    ALOGI("LAN access %s, %s, %s", settings.lan ? "on" : "off", settings.full ? "full device control" : "limited mode",
          settings.passwordIsDefault ? "DEFAULT PASSWORD" : "password changed");

    gPort = GetIntProperty("persist.orinvnc.port", 5900, 1, 65535);
    const std::string tsInterface = GetProperty("persist.orinvnc.interface", "");
    if (!android::base::ParseFloat(GetProperty("persist.orinvnc.scale", "1.0"), &gScale, 0.25f, 1.0f)) gScale = 1.0f;
    gMaxFps = static_cast<float>(GetIntProperty("persist.orinvnc.max_fps", 30, 1, 120));
    ALOGI("capture rate: up to %.0f fps", gMaxFps);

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
    gScreen->port = 0;  // libvncserver must not open its own listeners (it would bind 0.0.0.0)
    gScreen->ipv6port = 0;
    gScreen->httpPort = 0;
    gScreen->autoPort = FALSE;
    gScreen->alwaysShared = TRUE;
    gScreen->newClientHook = newClient;
    gScreen->ptrAddEvent = pointerEvent;
    gScreen->kbdAddEvent = keyEvent;
    gScreen->deferUpdateTime = 0;  // send as soon as the client asks; frames are already paced by the capture
    gScreen->handleEventsEagerly = TRUE;
    gFramebuffer.assign(static_cast<size_t>(w) * h * 4, 0);
    gScreen->frameBuffer = reinterpret_cast<char*>(gFramebuffer.data());
    rfbInitServer(gScreen);
    gScreen->backgroundLoop = TRUE;  // per-client threads (rfbStartOnHoldClient); our own listeners stay here
    applyGeometry(geometry);

    int controlFd = android_get_control_socket("orinvnc");
    if (controlFd < 0) controlFd = ownControlSocket();
    if (controlFd < 0 || !gControl.start(controlFd, &gConfig, statusLines, [] {})) {
        ALOGW("no control socket: settings cannot be changed, limited mode treats the device as locked");
    }

    Listener loopback{"localhost"};
    Listener tailscale{"tailscale"};
    Listener any{"LAN"};

    auto nextCheck = std::chrono::steady_clock::time_point{};
    while (!gStop) {
        const auto now = std::chrono::steady_clock::now();
        if (gConfig.generation() != generation) {
            generation = gConfig.generation();
            const Config::Snapshot old = settings;
            settings = gConfig.get();
            gFull = settings.full;
            gLan = settings.lan;
            securityUpdate();
            const bool newCredentials = gConfig.credentialsVersion() != credentials;
            credentials = gConfig.credentialsVersion();
            disconnectClients(newCredentials, old.lan && !settings.lan);
            if (gCapture.running() && gCapture.secure() != settings.full) startCapture();
            nextCheck = now;  // listeners follow LAN access right away
        }
        if (now >= nextCheck) {
            nextCheck = now + std::chrono::seconds(2);
            if (settings.lan) {
                closeListener(&loopback);
                closeListener(&tailscale);
                if (any.fd < 0) updateListener(&any, htonl(INADDR_ANY));
            } else {
                closeListener(&any);
                updateListener(&tailscale, tailscaleAddress(tsInterface));
                if (loopback.fd < 0) updateListener(&loopback, htonl(INADDR_LOOPBACK));
            }
            DisplayGeometry g;
            if (Capture::queryGeometry(&g) && g != gGeometry) applyGeometry(g);
        }

        // New connections; client I/O runs on the clients' own threads. 4 ms ticks while serving (new frames are
        // picked up within one tick), 200 ms when idle.
        pollfd fds[3] = {{loopback.fd, POLLIN, 0}, {tailscale.fd, POLLIN, 0}, {any.fd, POLLIN, 0}};
        if (poll(fds, 3, gClients > 0 ? 4 : 200) > 0) {
            if (fds[0].revents & POLLIN) acceptFrom(&loopback);
            if (fds[1].revents & POLLIN) acceptFrom(&tailscale);
            if (fds[2].revents & POLLIN) acceptFrom(&any);
        }
        if (gClients == 0 && gCapture.running()) gCapture.stop();
        runKick();
        // Frames are taken off the queue every tick (SurfaceFlinger must never wait for a buffer). A frame is asked
        // for only while a client waits for an update, at most gMaxFps times a second (Capture::requestFrame:
        // SurfaceFlinger composes the VNC picture only then, so a game keeps its frame rate); it arrives a vsync
        // later and is compared, copied and sent.
        gCapture.drain();
        // New input: look now rather than after a pending idle backoff.
        static int64_t inputSeen = 0;
        const int64_t inputAt = gInputAt.load(std::memory_order_relaxed);
        if (inputAt != inputSeen) {
            inputSeen = inputAt;
            if (gNextFrameAt > now) gNextFrameAt = now;
        }
        const bool inputActive =
            now - std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(inputAt)) < kInputActive;
        // The max_fps interval counts from the request: from the capture it added the request-to-capture time (Pi 5
        // under a game: ~30 ms, as the GPU composition finishes late), one frame per 4-5 vsyncs (atrace 2026-12-18).
        static std::chrono::steady_clock::time_point requestedAt;
        if (gClients > 0 && now >= gNextFrameAt) {
            if (clientNeedsFrame() && gCapture.requestFrame()) requestedAt = now;
            // One bounding box per frame: per-tile rects made Tight encode hundreds of tiny JPEGs per scrolled
            // frame (sluggish vs droidVNC-NG, which marks the whole screen; boot 63).
            uint32_t bx1 = UINT32_MAX, by1 = UINT32_MAX, bx2 = 0, by2 = 0;
            const bool got = gCapture.update(gFramebuffer.data(), [&](uint32_t x1, uint32_t y1, uint32_t x2, uint32_t y2) {
                bx1 = std::min(bx1, x1);
                by1 = std::min(by1, y1);
                bx2 = std::max(bx2, x2);
                by2 = std::max(by2, y2);
            });
            if (got && bx2 > bx1) {
                rfbMarkRectAsModified(gScreen, static_cast<int>(bx1), static_cast<int>(by1), static_cast<int>(bx2),
                                      static_cast<int>(by2));
            }
            if (got) {
                // Unchanged picture: the client's request stays open, so look again only after 100 ms (each look
                // costs SurfaceFlinger two compositions; a static screen needs none). Not right after input.
                const auto interval = std::chrono::microseconds(static_cast<int64_t>(1e6f / gMaxFps));
                gNextFrameAt = bx2 > bx1 || inputActive
                                   ? requestedAt + interval
                                   : now + std::max<std::chrono::microseconds>(interval,
                                                                               std::chrono::milliseconds(100));
            }
        }
    }

    ALOGI("stopping");
    gCapture.stop();
    gInput.close();
    rfbShutdownServer(gScreen, TRUE);
    rfbScreenCleanup(gScreen);
    for (Listener* l : {&loopback, &tailscale, &any}) closeListener(l);
    return 0;
}
