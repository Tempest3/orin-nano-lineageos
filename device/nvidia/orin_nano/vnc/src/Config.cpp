// SPDX-License-Identifier: GPL-2.0-or-later
// orinvnc: remote-access settings (Config.h).
#define LOG_TAG "orinvnc"

#include "Config.h"

#include <unistd.h>

#include <sstream>

#include <openssl/crypto.h>

#include "Crypto.h"
#include "Log.h"

namespace orinvnc {

namespace {

constexpr size_t kMinPassword = 8;
constexpr size_t kMaxField = 255;  // RSA-AES sends U8 lengths

bool hasControlChars(const std::string& s) {
    for (unsigned char c : s) {
        if (c < 0x20 || c == 0x7f) return true;
    }
    return false;
}

std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    const size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

void wipe(std::string* s) {
    if (!s->empty()) OPENSSL_cleanse(&(*s)[0], s->size());
    s->clear();
}

}  // namespace

bool Config::load(const std::string& dir) {
    std::lock_guard<std::mutex> lock(mLock);
    mDir = dir;
    std::string text;
    if (readFile(dir + "/config", &text)) {
        std::istringstream in(text);
        std::string line;
        while (std::getline(in, line)) {
            const size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            const std::string key = line.substr(0, eq);
            const std::string value = line.substr(eq + 1);
            if (key == "username") mState.username = value;
            else if (key == "password_hash") mHash = value;
            else if (key == "password_default") mState.passwordIsDefault = value == "1";
            else if (key == "lan") mState.lan = value == "1";
            else if (key == "full") mState.full = value == "1";
            else if (key == "compat") mState.compat = value == "1";
        }
        // Never trust a hand-edited file to break the rules.
        if (mState.full && (mState.passwordIsDefault || mState.lan)) mState.full = false;
        if (mState.compat && readFile(dir + "/vncauth", &mVncAuth)) {
            mVncAuth = mVncAuth.substr(0, 8);
        } else {
            mState.compat = false;
            mVncAuth.clear();
        }
        if (!mState.username.empty() && !mHash.empty()) return true;
        ALOGE("config incomplete; resetting to the defaults");
    }

    std::string legacy;
    if (readFile(dir + "/password", &legacy) && !trim(legacy).empty()) {
        std::string pw = trim(legacy);
        wipe(&legacy);
        mState = Snapshot{};
        mState.username = kDefaultUsername;
        mState.passwordIsDefault = pw == kDefaultPassword;
        mState.lan = false;
        mState.full = !mState.passwordIsDefault;
        mState.compat = true;
        mHash = hashPassword(pw);
        mVncAuth = pw.substr(0, 8);
        wipe(&pw);
        if (mHash.empty() || !saveLocked()) return false;
        unlink((dir + "/password").c_str());
        ALOGI("migrated the old password file: LAN access off, full control, compatibility mode on");
        return true;
    }

    mState = Snapshot{};
    mState.username = kDefaultUsername;
    mHash = hashPassword(kDefaultPassword);
    if (mHash.empty()) return false;
    if (!saveLocked()) ALOGW("could not save the default settings (kept in memory)");
    ALOGI("first start: default credentials, LAN access on, limited control");
    return true;
}

bool Config::saveLocked() {
    std::ostringstream out;
    out << "username=" << mState.username << "\n"
        << "password_hash=" << mHash << "\n"
        << "password_default=" << (mState.passwordIsDefault ? 1 : 0) << "\n"
        << "lan=" << (mState.lan ? 1 : 0) << "\n"
        << "full=" << (mState.full ? 1 : 0) << "\n"
        << "compat=" << (mState.compat ? 1 : 0) << "\n";
    if (mState.compat) {
        if (!writeFileAtomic(mDir + "/vncauth", mVncAuth)) return false;
    } else {
        unlink((mDir + "/vncauth").c_str());
    }
    return writeFileAtomic(mDir + "/config", out.str());
}

Config::Snapshot Config::get() const {
    std::lock_guard<std::mutex> lock(mLock);
    return mState;
}

uint64_t Config::generation() const {
    std::lock_guard<std::mutex> lock(mLock);
    return mGeneration;
}

uint64_t Config::credentialsVersion() const {
    std::lock_guard<std::mutex> lock(mLock);
    return mCredentialsVersion;
}

bool Config::checkCredentials(const std::string& username, const std::string& password) const {
    std::string hash, user;
    {
        std::lock_guard<std::mutex> lock(mLock);
        hash = mHash;
        user = mState.username;
    }
    // Always run the (slow) hash, so a wrong username takes as long as a wrong password.
    const bool passwordOk = verifyPassword(password, hash);
    return passwordOk && username == user;
}

std::string Config::vncAuthPassword() const {
    std::lock_guard<std::mutex> lock(mLock);
    return mState.compat ? mVncAuth : "";
}

std::string Config::setCredentials(const std::string& username, const std::string& password) {
    if (username.empty() || username.size() > 64 || hasControlChars(username)) {
        return "The username must be 1 to 64 characters.";
    }
    if (password.size() < kMinPassword || password.size() > kMaxField || hasControlChars(password)) {
        return "The password must be 8 to 255 characters.";
    }
    if (password == kDefaultPassword) return "Choose a password other than the default one.";
    const std::string hash = hashPassword(password);
    if (hash.empty()) return "Internal error (hash).";
    std::lock_guard<std::mutex> lock(mLock);
    const Snapshot old = mState;
    const std::string oldHash = mHash, oldVncAuth = mVncAuth;
    mState.username = username;
    mState.passwordIsDefault = false;
    mHash = hash;
    if (mState.compat) mVncAuth = password.substr(0, 8);
    if (!saveLocked()) {
        mState = old;
        mHash = oldHash;
        mVncAuth = oldVncAuth;
        return "Could not save the settings.";
    }
    ++mGeneration;
    ++mCredentialsVersion;
    ALOGI("credentials changed");
    return "";
}

std::string Config::setLan(bool on) {
    std::lock_guard<std::mutex> lock(mLock);
    const Snapshot old = mState;
    mState.lan = on;
    if (on) mState.full = false;  // limited mode while LAN access is on
    if (!saveLocked()) {
        mState = old;
        return "Could not save the settings.";
    }
    ++mGeneration;
    ALOGI("LAN access %s%s", on ? "on" : "off", on && old.full ? " (full device control turned off)" : "");
    return "";
}

std::string Config::setFull(bool on) {
    std::lock_guard<std::mutex> lock(mLock);
    if (on && mState.passwordIsDefault) return "Change the default password first.";
    if (on && mState.lan) return "Turn off LAN access first (connect over Tailscale).";
    const Snapshot old = mState;
    mState.full = on;
    if (!saveLocked()) {
        mState = old;
        return "Could not save the settings.";
    }
    ++mGeneration;
    ALOGI("full device control %s", on ? "on" : "off");
    return "";
}

std::string Config::setCompat(bool on, const std::string& password) {
    if (on && !checkCredentials(get().username, password)) return "Wrong password.";
    std::lock_guard<std::mutex> lock(mLock);
    const Snapshot old = mState;
    const std::string oldVncAuth = mVncAuth;
    mState.compat = on;
    mVncAuth = on ? password.substr(0, 8) : "";
    if (!saveLocked()) {
        mState = old;
        mVncAuth = oldVncAuth;
        return "Could not save the settings.";
    }
    ++mGeneration;
    ALOGI("compatibility mode %s", on ? "on" : "off");
    return "";
}

}  // namespace orinvnc
