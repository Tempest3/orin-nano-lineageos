// SPDX-License-Identifier: GPL-2.0-or-later
// orinvnc: control socket for the Remote access settings app (/dev/socket/orinvnc, from init; peer must be
// uid system or root). One request line per connection, tab-separated fields, one reply ("OK" + lines, or
// "ERR\t<reason>"):
//   STATUS                         OK, then key=value lines
//   CREDENTIALS\t<user>\t<password>
//   LAN\t0|1    FULL\t0|1    COMPAT\t0|1[\t<password>]
//   WATCH                          keeps the connection open: the app sends "LOCKED\t0|1" lines (device locked
//                                  state, KeyguardManager.isDeviceLocked) and receives "CHANGED" lines. While no
//                                  WATCH connection is open the device counts as locked (limited mode fails closed).
#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <thread>

#include "Config.h"

namespace orinvnc {

class Control {
  public:
    using StatusFn = std::function<std::string()>;  // extra key=value lines (addresses, clients, ...)

    // listenFd: a listening unix stream socket. onChange runs on the control thread after a setting changed.
    bool start(int listenFd, Config* config, StatusFn status, std::function<void()> onChange);
    // true only while a WATCH connection reports the device unlocked.
    bool deviceUnlocked() const { return mUnlocked.load(); }
    void notifyChanged();  // tells the watching app to refresh

  private:
    void loop();
    void handleRequest(int fd);
    std::string execute(const std::string& line, bool* watch);
    bool peerAllowed(int fd) const;

    int mListenFd = -1;
    std::atomic<int> mWatchFd{-1};
    Config* mConfig = nullptr;
    StatusFn mStatus;
    std::function<void()> mOnChange;
    std::atomic<bool> mUnlocked{false};
    std::thread mThread;
};

}  // namespace orinvnc
