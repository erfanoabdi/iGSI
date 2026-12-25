// SPDX-License-Identifier: GPL-3.0-or-later
// igsi-codecs DIR: the phone's hardware video decoders for iOS, in place of the iDroid app.
// Listens on DIR/avc.sock, for ikernel's own user only. Encoding is on camera.sock, not here.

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
    if (decode < 0) return 1;
    findDecoders();

    // Several sessions at once, as on an iPhone: a paused H.264 player keeps its session, and
    // with one at a time the HEVC video opened next was decoded in software. Beyond the limit, or
    // where the phone's codec has no room, iOS keeps its own decoder for a session.
    constexpr int kMaxSessions = 8;
    static std::atomic<int> sessions{0};
    for (;;) {
        int fd = acceptOwn(decode);
        if (fd < 0) continue;
        if (sessions.fetch_add(1) >= kMaxSessions) {
            sessions--;
            close(fd);
            continue;
        }
        std::thread([fd] {
            const bool drained = serveDecoder(fd);
            // Free before the guest sees the end and opens its next session.
            sessions--;
            if (drained) writeInt(fd, 0);
            close(fd);
        }).detach();
    }
}
