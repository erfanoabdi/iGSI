// SPDX-License-Identifier: GPL-3.0-or-later
#define LOG_TAG "idroid-recovery"

#include "adb.h"

#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <vector>

#include <android-base/properties.h>
#include <android-base/unique_fd.h>
#include <cutils/sockets.h>
#include <log/log.h>
#include <openssl/base64.h>
#include <openssl/md5.h>
#include <private/android_filesystem_config.h>

using android::base::GetProperty;
using android::base::SetProperty;

namespace idroid::adb {
namespace {

// Where adbd looks for approved keys, besides the image's /adb_keys.
constexpr char kKeys[] = "/data/misc/adb/adb_keys";

// adbd reads its port and whether to be root when it starts.
void restart() {
    if (enabled() && GetProperty("init.svc.adbd", "") == "running") SetProperty("ctl.restart", "adbd");
}

// The MD5 of the key, as Android's own question shows it.
std::string fingerprint(const std::string& key) {
    const std::string base64 = key.substr(0, key.find_first_of(" \t"));
    std::vector<uint8_t> raw(base64.size());
    size_t n = 0;
    if (!EVP_DecodeBase64(raw.data(), &n, raw.size(),
                          reinterpret_cast<const uint8_t*>(base64.data()), base64.size())) {
        return "unreadable key";
    }
    uint8_t digest[MD5_DIGEST_LENGTH];
    MD5(raw.data(), n, digest);
    std::string out;
    for (int i = 0; i < MD5_DIGEST_LENGTH; i++) {
        char hex[4];
        snprintf(hex, sizeof(hex), "%02X", digest[i]);
        if (i) out += i == MD5_DIGEST_LENGTH / 2 ? "\n" : ":";
        out += hex;
    }
    return out;
}

bool remember(const std::string& key) {
    android::base::unique_fd fd(
            open(kKeys, O_WRONLY | O_APPEND | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0640));
    if (fd < 0) return false;
    const std::string line = key + "\n";
    if (write(fd.get(), line.data(), line.size()) != static_cast<ssize_t>(line.size())) return false;
    // As system_server leaves it.
    return fchown(fd.get(), AID_SYSTEM, AID_SHELL) == 0 && fchmod(fd.get(), 0640) == 0;
}

}  // namespace

bool enabled() {
    const std::string set = GetProperty("persist.idroid.adb", "");
    return (set.empty() ? GetProperty("ro.idroid.adb.default", "1") : set) == "1";
}

bool wifi() {
    return GetProperty("persist.idroid.adb.wifi", "") == "1";
}

bool root() {
    const std::string set = GetProperty("persist.idroid.adb.root", "");
    return set.empty() ? GetProperty("ro.secure", "1") == "0" : set == "1";
}

bool authRequired() {
    return GetProperty("ro.adb.secure", "1") == "1";
}

void setEnabled(bool on) {
    SetProperty("persist.idroid.adb", on ? "1" : "0");
}

// Each is set for init to apply at boot, and applied here: init's trigger could come after
// the restart.
void setWifi(bool on) {
    SetProperty("persist.idroid.adb.wifi", on ? "1" : "0");
    SetProperty("service.adb.tcp.port", on ? "5555" : "0");
    restart();
}

void setRoot(bool on) {
    SetProperty("persist.idroid.adb.root", on ? "1" : "0");
    SetProperty("service.adb.root", on ? "1" : "0");
    restart();
}

void forgetComputers() {
    unlink(kKeys);
    restart();  // drops whoever is connected
}

Approver::~Approver() {
    if (mFd >= 0) close(mFd);
}

std::string Approver::poll() {
    if (mFd < 0) {
        mKey.clear();
        mFd = socket_local_client("adbd", ANDROID_SOCKET_NAMESPACE_RESERVED, SOCK_SEQPACKET);
        if (mFd < 0) return "";  // adbd is not up
    }
    char buf[4096];
    for (;;) {
        const ssize_t n = recv(mFd, buf, sizeof(buf), MSG_DONTWAIT);
        if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
            close(mFd);
            mFd = -1;
            mKey.clear();
            return "";
        }
        if (n < 0) break;
        // PK<key> asks; the other packets are news system_server would show.
        if (n > 2 && buf[0] == 'P' && buf[1] == 'K') {
            mKey.assign(buf + 2, n - 2);
            mKey.resize(strnlen(mKey.data(), mKey.size()));
            // One line, so that nothing else gets into the file with it.
            mKey.resize(std::min(mKey.size(), mKey.find_first_of("\r\n")));
        }
    }
    if (mKey.empty()) return "";
    const size_t space = mKey.find_first_of(" \t");
    const std::string name = space == std::string::npos ? "A computer" : mKey.substr(space + 1);
    return name + "\n" + fingerprint(mKey);
}

void Approver::answer(bool allow) {
    if (mFd < 0 || mKey.empty()) return;
    if (allow && !remember(mKey)) {
        ALOGE("cannot save the computer's key: %m");
        allow = false;
    }
    if (send(mFd, allow ? "OK" : "NO", 2, MSG_NOSIGNAL) != 2) ALOGW("answering adbd: %m");
    mKey.clear();
}

}  // namespace idroid::adb
