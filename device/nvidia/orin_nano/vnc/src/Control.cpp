// SPDX-License-Identifier: GPL-2.0-or-later
// orinvnc: control socket (Control.h).
#define LOG_TAG "orinvnc"

#include "Control.h"

#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <sstream>
#include <vector>

#include <openssl/crypto.h>

#include "Log.h"

namespace orinvnc {

namespace {

constexpr size_t kMaxLine = 4096;

std::vector<std::string> split(const std::string& line) {
    std::vector<std::string> out;
    size_t start = 0;
    while (true) {
        const size_t tab = line.find('\t', start);
        out.push_back(line.substr(start, tab == std::string::npos ? std::string::npos : tab - start));
        if (tab == std::string::npos) break;
        start = tab + 1;
    }
    return out;
}

void sendAll(int fd, const std::string& s) {
    size_t done = 0;
    while (done < s.size()) {
        const ssize_t n = send(fd, s.data() + done, s.size() - done, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return;
        done += static_cast<size_t>(n);
    }
}

// Reads one '\n'-terminated line (without it). False on EOF/error/overlong line.
bool readLine(int fd, std::string* line, std::string* buffer) {
    while (true) {
        const size_t nl = buffer->find('\n');
        if (nl != std::string::npos) {
            *line = buffer->substr(0, nl);
            buffer->erase(0, nl + 1);
            if (!line->empty() && line->back() == '\r') line->pop_back();
            return true;
        }
        if (buffer->size() > kMaxLine) return false;
        char buf[512];
        const ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        buffer->append(buf, static_cast<size_t>(n));
    }
}

void wipe(std::string* s) {
    if (!s->empty()) OPENSSL_cleanse(&(*s)[0], s->size());
    s->clear();
}

}  // namespace

bool Control::start(int listenFd, Config* config, StatusFn status, std::function<void()> onChange) {
    mListenFd = listenFd;
    mConfig = config;
    mStatus = std::move(status);
    mOnChange = std::move(onChange);
    if (listen(mListenFd, 4) != 0 && errno != EINVAL) {
        ALOGE("control socket: listen: %s", strerror(errno));
        return false;
    }
    mThread = std::thread([this] { loop(); });
    mThread.detach();
    return true;
}

bool Control::peerAllowed(int fd) const {
    ucred cred{};
    socklen_t len = sizeof(cred);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0) return false;
#ifdef __ANDROID__
    return cred.uid == 0 || cred.uid == 1000;  // root, system (the settings app)
#else
    return cred.uid == getuid();  // host test build
#endif
}

void Control::notifyChanged() {
    const int fd = mWatchFd.load();
    if (fd >= 0) sendAll(fd, "CHANGED\n");
}

void Control::loop() {
    std::string watchBuffer;
    while (true) {
        pollfd fds[2] = {{mListenFd, POLLIN, 0}, {mWatchFd.load(), POLLIN, 0}};
        if (poll(fds, fds[1].fd >= 0 ? 2 : 1, -1) < 0) {
            if (errno == EINTR) continue;
            ALOGE("control socket: poll: %s", strerror(errno));
            sleep(1);
            continue;
        }
        if (fds[1].fd >= 0 && (fds[1].revents & (POLLIN | POLLHUP | POLLERR))) {
            std::string line;
            bool ok = readLine(fds[1].fd, &line, &watchBuffer);
            while (ok) {
                const std::vector<std::string> f = split(line);
                if (f.size() == 2 && f[0] == "LOCKED" && (f[1] == "0" || f[1] == "1")) {
                    const bool unlocked = f[1] == "0";
                    if (mUnlocked.exchange(unlocked) != unlocked) {
                        ALOGI("device %s", unlocked ? "unlocked" : "locked");
                    }
                }
                if (watchBuffer.find('\n') == std::string::npos) break;
                ok = readLine(fds[1].fd, &line, &watchBuffer);
            }
            if (!ok) {
                ALOGI("settings app disconnected: device counts as locked");
                close(mWatchFd.exchange(-1));
                mUnlocked = false;
                watchBuffer.clear();
            }
        }
        if (fds[0].revents & POLLIN) {
            const int fd = accept4(mListenFd, nullptr, nullptr, SOCK_CLOEXEC);
            if (fd >= 0) handleRequest(fd);
        }
    }
}

void Control::handleRequest(int fd) {
    if (!peerAllowed(fd)) {
        ALOGW("control socket: peer not allowed");
        close(fd);
        return;
    }
    timeval tv{5, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    std::string line, buffer;
    if (!readLine(fd, &line, &buffer)) {
        close(fd);
        return;
    }
    bool watch = false;
    const std::string reply = execute(line, &watch);
    wipe(&line);
    wipe(&buffer);
    sendAll(fd, reply);
    if (!watch) {
        close(fd);
        return;
    }
    timeval none{0, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &none, sizeof(none));
    const int old = mWatchFd.exchange(fd);
    if (old >= 0) close(old);
    mUnlocked = false;  // until the app reports the state
    ALOGI("settings app watching");
}

std::string Control::execute(const std::string& line, bool* watch) {
    std::vector<std::string> f = split(line);
    const std::string& cmd = f[0];
    std::string err;
    bool changed = false;
    if (cmd == "STATUS" && f.size() == 1) {
        const Config::Snapshot s = mConfig->get();
        std::ostringstream out;
        out << "OK\n"
            << "username=" << s.username << "\n"
            << "password_default=" << (s.passwordIsDefault ? 1 : 0) << "\n"
            << "lan=" << (s.lan ? 1 : 0) << "\n"
            << "full=" << (s.full ? 1 : 0) << "\n"
            << "compat=" << (s.compat ? 1 : 0) << "\n"
            << "unlocked_reported=" << (mUnlocked ? 1 : 0) << "\n"
            << (mStatus ? mStatus() : "");
        return out.str();
    } else if (cmd == "WATCH" && f.size() == 1) {
        *watch = true;
        return "OK\n";
    } else if (cmd == "CREDENTIALS" && f.size() == 3) {
        err = mConfig->setCredentials(f[1], f[2]);
        changed = true;
    } else if (cmd == "LAN" && f.size() == 2 && (f[1] == "0" || f[1] == "1")) {
        err = mConfig->setLan(f[1] == "1");
        changed = true;
    } else if (cmd == "FULL" && f.size() == 2 && (f[1] == "0" || f[1] == "1")) {
        err = mConfig->setFull(f[1] == "1");
        changed = true;
    } else if (cmd == "COMPAT" && (f.size() == 2 || f.size() == 3) && (f[1] == "0" || f[1] == "1")) {
        err = mConfig->setCompat(f[1] == "1", f.size() == 3 ? f[2] : "");
        changed = true;
    } else {
        err = "Unknown request.";
    }
    for (std::string& s : f) wipe(&s);
    if (!err.empty()) return "ERR\t" + err + "\n";
    if (changed) {
        if (mOnChange) mOnChange();
        notifyChanged();
    }
    return "OK\n";
}

}  // namespace orinvnc
