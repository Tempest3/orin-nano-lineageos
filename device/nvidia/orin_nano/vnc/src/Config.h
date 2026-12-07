// SPDX-License-Identifier: GPL-2.0-or-later
// orinvnc: remote-access settings, kept by orinvnc itself in its data dir (/data/misc/orinvnc) and changed only
// through the control socket (Control.h). orinvnc enforces the rules here, not the settings app:
//  - Full device control only with a changed password AND LAN access off (decisions.md 2026-12-06).
//  - Turning LAN access on turns full device control off.
//  - The default password cannot be set again; compatibility mode (8-character VncAuth) needs the password.
// First start: username tempest3, password Orin-Lineage-VNC, LAN access on, limited control ("setup mode").
// Upgrade from the old password file (no config yet): that password, LAN off, full control, compatibility mode on
// (existing viewers used VncAuth), i.e. today's behavior.
#pragma once

#include <cstdint>
#include <mutex>
#include <string>

namespace orinvnc {

class Config {
  public:
    struct Snapshot {
        std::string username;
        bool passwordIsDefault = true;
        bool lan = true;
        bool full = false;
        bool compat = false;
    };

    static constexpr const char* kDefaultUsername = "tempest3";
    static constexpr const char* kDefaultPassword = "Orin-Lineage-VNC";

    // Loads dir/config, migrating or creating the defaults. False only if nothing usable exists.
    bool load(const std::string& dir);
    Snapshot get() const;
    uint64_t generation() const;  // changes with every setting change
    uint64_t credentialsVersion() const;  // changes when the username/password change (viewers are disconnected)

    // VeNCrypt Plain / RSA-AES: username + password.
    bool checkCredentials(const std::string& username, const std::string& password) const;
    // Compatibility mode: the 8-character VncAuth password ("" when compatibility mode is off).
    std::string vncAuthPassword() const;

    // Setters return "" on success, else the reason for the user.
    std::string setCredentials(const std::string& username, const std::string& password);
    std::string setLan(bool on);
    std::string setFull(bool on);
    std::string setCompat(bool on, const std::string& password);

  private:
    bool saveLocked();
    std::string mDir;
    mutable std::mutex mLock;
    Snapshot mState;
    std::string mHash;
    std::string mVncAuth;
    uint64_t mGeneration = 1;
    uint64_t mCredentialsVersion = 1;
};

}  // namespace orinvnc
