// SPDX-License-Identifier: GPL-2.0-or-later
// orinvnc: listening sockets and who may connect (Network.h).
#define LOG_TAG "orinvnc"

#include "Network.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

#include "Log.h"

namespace orinvnc {

namespace {

bool inNet(in_addr_t a, uint32_t net, int bits) {
    const uint32_t mask = bits == 0 ? 0 : 0xffffffffu << (32 - bits);
    return (ntohl(a) & mask) == net;
}

}  // namespace

bool isLoopback(in_addr_t a) {
    return inNet(a, 0x7f000000u, 8);
}

bool isTailscale(in_addr_t a) {
    return inNet(a, 0x64400000u, 10);  // 100.64.0.0/10 (CGNAT range Tailscale uses)
}

bool isPrivateLan(in_addr_t a) {
    return inNet(a, 0x0a000000u, 8) || inNet(a, 0xac100000u, 12) || inNet(a, 0xc0a80000u, 16) ||
           inNet(a, 0xa9fe0000u, 16);
}

std::string ipString(in_addr_t a) {
    char ip[INET_ADDRSTRLEN] = "?";
    in_addr addr{a};
    inet_ntop(AF_INET, &addr, ip, sizeof(ip));
    return ip;
}

in_addr_t tailscaleAddress(const std::string& interface) {
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) return 0;
    in_addr_t addr = 0;
    for (ifaddrs* i = list; i != nullptr && addr == 0; i = i->ifa_next) {
        if (i->ifa_addr == nullptr || i->ifa_addr->sa_family != AF_INET) continue;
        if (!interface.empty() && interface != i->ifa_name) continue;
        const in_addr_t a = reinterpret_cast<sockaddr_in*>(i->ifa_addr)->sin_addr.s_addr;
        if (isTailscale(a)) addr = a;
    }
    freeifaddrs(list);
    return addr;
}

std::vector<std::string> lanAddresses() {
    std::vector<std::string> out;
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) return out;
    for (ifaddrs* i = list; i != nullptr; i = i->ifa_next) {
        if (i->ifa_addr == nullptr || i->ifa_addr->sa_family != AF_INET || !(i->ifa_flags & IFF_UP)) continue;
        const in_addr_t a = reinterpret_cast<sockaddr_in*>(i->ifa_addr)->sin_addr.s_addr;
        if (isPrivateLan(a)) out.push_back(std::string(i->ifa_name) + "=" + ipString(a));
    }
    freeifaddrs(list);
    return out;
}

int listenOn(in_addr_t addr, int port) {
    const int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_port = htons(static_cast<uint16_t>(port));
    sa.sin_addr.s_addr = addr;
    if (bind(fd, reinterpret_cast<sockaddr*>(&sa), sizeof(sa)) < 0 || listen(fd, 4) < 0) {
        ALOGE("listen %s:%d: %s", ipString(addr).c_str(), port, strerror(errno));
        close(fd);
        return -1;
    }
    return fd;
}

bool classifyConnection(int fd, bool lanOn, Origin* origin, in_addr_t* peer) {
    sockaddr_in local{}, remote{};
    socklen_t ll = sizeof(local), rl = sizeof(remote);
    if (getsockname(fd, reinterpret_cast<sockaddr*>(&local), &ll) != 0 ||
        getpeername(fd, reinterpret_cast<sockaddr*>(&remote), &rl) != 0 || local.sin_family != AF_INET ||
        remote.sin_family != AF_INET) {
        return false;
    }
    const in_addr_t l = local.sin_addr.s_addr, r = remote.sin_addr.s_addr;
    *peer = r;
    if (isLoopback(r) && isLoopback(l)) {
        *origin = Origin::Loopback;
        return true;
    }
    if (isTailscale(r) && isTailscale(l)) {
        *origin = Origin::Tailscale;
        return true;
    }
    if (lanOn && isPrivateLan(r) && isPrivateLan(l)) {
        *origin = Origin::Lan;
        return true;
    }
    ALOGW("refused %s -> %s (%s)", ipString(r).c_str(), ipString(l).c_str(),
          lanOn ? "not a private or Tailscale address" : "LAN access is off");
    return false;
}

}  // namespace orinvnc
