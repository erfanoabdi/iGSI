// SPDX-License-Identifier: GPL-3.0-or-later
// igsi-codecs DIR: the phone's hardware video codecs for iOS, in place of the iDroid app.
// Listens on DIR/avc.sock (decoding) and DIR/encoder.sock (encoding; ikernel connects there
// with patches/idroid/codecs.patch), for ikernel's own user only.

#include <android/binder_process.h>
#include <hidl/HidlTransportSupport.h>
#include <hwbinder/ProcessState.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/un.h>

#include <atomic>
#include <string>
#include <thread>

#include "io.h"

using namespace igsi::codecs;

namespace {

int listenOn(const std::string& path) {
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof(address.sun_path)) return -1;
    path.copy(address.sun_path, path.size());
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    unlink(path.c_str());
    if (fd < 0 || bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) ||
        chmod(path.c_str(), 0600) || listen(fd, 4)) {
        LOGW("cannot listen on %s: %s", path.c_str(), strerror(errno));
        return -1;
    }
    return fd;
}

// The next client of ikernel's user, or -1.
int acceptOwn(int listener) {
    int fd = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
    if (fd < 0) return -1;
    ucred peer{};
    socklen_t size = sizeof(peer);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) || peer.uid != getuid()) {
        close(fd);
        return -1;
    }
    return fd;
}

void encoders(int listener) {
    for (;;) {
        int fd = acceptOwn(listener);
        if (fd < 0) continue;
        std::thread([fd] {
            // ikernel names the encoder first: 8 AVC, 9 HEVC.
            uint8_t mode;
            timeouts(fd, 5, 5);
            if (readAll(fd, &mode, 1) && (mode == 8 || mode == 9)) serveEncoder(fd, mode == 9);
            close(fd);
        }).detach();
    }
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    signal(SIGPIPE, SIG_IGN);
    // The codecs call back over binder, AIDL or HIDL as the vendor's HAL is.
    ABinderProcess_setThreadPoolMaxThreadCount(8);
    ABinderProcess_startThreadPool();
    android::hardware::configureRpcThreadpool(4, false);
    android::hardware::ProcessState::self()->startThreadPool();

    std::string dir = argv[1];
    int decode = listenOn(dir + "/avc.sock");
    int encode = listenOn(dir + "/encoder.sock");
    if (decode < 0 || encode < 0) return 1;
    std::thread(encoders, encode).detach();

    // One decoder session at a time, as upstream: a second is turned away, and iOS keeps its
    // own decoder for it.
    static std::atomic<bool> busy{false};
    for (;;) {
        int fd = acceptOwn(decode);
        if (fd < 0) continue;
        if (busy.exchange(true)) {
            close(fd);
            continue;
        }
        std::thread([fd] {
            serveDecoder(fd);
            // Free before the guest sees the end and opens its next session.
            busy = false;
            close(fd);
        }).detach();
    }
}
