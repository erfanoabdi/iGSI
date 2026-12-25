// SPDX-License-Identifier: GPL-3.0-or-later

// igsi-bluetooth: the phone's Bluetooth controller for iOS. ikernel (--bluetooth-hci,
// patches/idroid) connects while iOS's bluetoothd has its transport open; every message on
// that socket is one H4 packet, which goes to or comes from the Bluetooth HCI HAL (AIDL, else
// HIDL 1.0). The first, one zero byte, tells it that the controller runs; where that does not
// start the connection is closed, and ikernel gives bluetoothd a controller without a radio.
// The host stack is iOS's own. The controller is powered only while connected.
//
// A headset's voice (SCO) is not carried here: the controller's PCM lines take it to the phone's
// audio DSP, and igsi.bluetooth.sco tells igsi-audio-services (audio/) to route to it.
//
//   igsi-bluetooth SOCKET
//   igsi-bluetooth --check    whether the phone has such a HAL (exit status)

#define LOG_TAG "igsi-bluetooth"

#include <aidl/android/hardware/bluetooth/BnBluetoothHciCallbacks.h>
#include <aidl/android/hardware/bluetooth/IBluetoothHci.h>
#include <android-base/file.h>
#include <android-base/properties.h>
#include <android-base/unique_fd.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <android/hardware/bluetooth/1.0/IBluetoothHci.h>
#include <android/hardware/bluetooth/1.0/IBluetoothHciCallbacks.h>
#include <android/hidl/manager/1.0/IServiceManager.h>
#include <hidl/HidlTransportSupport.h>
#include <hidl/ServiceManagement.h>
#include <log/log.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <unistd.h>

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

#include "connections.h"

namespace {

namespace aidlbt = aidl::android::hardware::bluetooth;
namespace hidlbt = android::hardware::bluetooth::V1_0;
using android::sp;
using android::hardware::hidl_vec;
using android::hardware::Return;
using android::hardware::Void;

// H4 packet types.
constexpr uint8_t kCommand = 1, kAcl = 2, kEvent = 4;

// ikernel waits a second longer.
constexpr std::chrono::seconds kStart(5);
// How long a controller that did not start is left alone.
constexpr std::chrono::seconds kRest(60);

// What the HAL's callbacks, on binder threads, share with the main thread.
std::mutex g_lock;
std::condition_variable g_initialized;
int g_client = -1;
int g_status = -1;  // the controller's start: -1 not yet, 0 failed, 1 done
igsi::bluetooth::Connections g_connections;

// A connection (sound, input, a transfer) keeps the CPU from suspending (sleep/): iOS is what
// answers it. The wake lock is renewed while there is one, and ends by itself if this does.
constexpr int kAwakeMs = 5000;
void stayAwake() {
    if (!android::base::WriteStringToFile("igsi-bluetooth 15000000000", "/sys/power/wake_lock"))
        ALOGE("wake lock: %s", strerror(errno));
}

void initialized(bool ok) {
    std::lock_guard<std::mutex> hold(g_lock);
    g_status = ok;
    g_initialized.notify_all();
}

// Under g_lock. For audio/.
void publishSco() {
    static std::string said;
    if (g_connections.sco() == said) return;
    said = g_connections.sco();
    if (!android::base::SetProperty("igsi.bluetooth.sco", said)) ALOGE("cannot say the voice link");
}

// A controller that sends voice here instead has no path to the DSP: that would have to be built.
void voiceData() {
    static bool said;
    if (!said) ALOGW("the controller sends a headset's voice over HCI: not carried");
    said = true;
}

// One packet from the controller, to ikernel.
void deliver(uint8_t type, const uint8_t* p, size_t n) {
    std::lock_guard<std::mutex> hold(g_lock);
    if (g_client < 0) return;
    if (type == kEvent) {
        const bool before = g_connections.any();
        g_connections.event(p, n);
        publishSco();
        if (!before && g_connections.any()) stayAwake();
    }
    iovec parts[] = {{&type, 1}, {const_cast<uint8_t*>(p), n}};
    msghdr message = {};
    message.msg_iov = parts;
    message.msg_iovlen = 2;
    // A full socket loses an advertising report, never anything else.
    bool report = type == kEvent && n > 2 && p[0] == 0x3e && (p[2] == 0x02 || p[2] == 0x0d);
    if (sendmsg(g_client, &message, MSG_NOSIGNAL | (report ? MSG_DONTWAIT : 0)) < 0 && !report) {
        ALOGE("ikernel is not reading: %s", strerror(errno));
        shutdown(g_client, SHUT_RDWR);
    }
}

// The HAL ending leaves iOS with a controller that is gone: start over with the service.
void halDied() {
    ALOGE("the Bluetooth HAL died");
    _exit(1);
}

class AidlCallbacks : public aidlbt::BnBluetoothHciCallbacks {
    ndk::ScopedAStatus initializationComplete(aidlbt::Status status) override {
        initialized(status == aidlbt::Status::SUCCESS);
        return ndk::ScopedAStatus::ok();
    }
    ndk::ScopedAStatus hciEventReceived(const std::vector<uint8_t>& p) override {
        deliver(kEvent, p.data(), p.size());
        return ndk::ScopedAStatus::ok();
    }
    ndk::ScopedAStatus aclDataReceived(const std::vector<uint8_t>& p) override {
        deliver(kAcl, p.data(), p.size());
        return ndk::ScopedAStatus::ok();
    }
    ndk::ScopedAStatus scoDataReceived(const std::vector<uint8_t>&) override {
        voiceData();
        return ndk::ScopedAStatus::ok();
    }
    ndk::ScopedAStatus isoDataReceived(const std::vector<uint8_t>&) override {
        return ndk::ScopedAStatus::ok();
    }
};

class HidlCallbacks : public hidlbt::IBluetoothHciCallbacks {
    Return<void> initializationComplete(hidlbt::Status status) override {
        initialized(status == hidlbt::Status::SUCCESS);
        return Void();
    }
    Return<void> hciEventReceived(const hidl_vec<uint8_t>& p) override {
        deliver(kEvent, p.data(), p.size());
        return Void();
    }
    Return<void> aclDataReceived(const hidl_vec<uint8_t>& p) override {
        deliver(kAcl, p.data(), p.size());
        return Void();
    }
    Return<void> scoDataReceived(const hidl_vec<uint8_t>&) override {
        voiceData();
        return Void();
    }
};

struct HidlDeath : android::hardware::hidl_death_recipient {
    void serviceDied(uint64_t, const android::wp<android::hidl::base::V1_0::IBase>&) override {
        halDied();
    }
};

std::string aidlName() {
    return std::string(aidlbt::IBluetoothHci::descriptor) + "/default";
}

// Whether the vendor has either, without waiting for it to start.
bool declared() {
    if (AServiceManager_isDeclared(aidlName().c_str())) return true;
    using android::hidl::manager::V1_0::IServiceManager;
    const auto manager = android::hardware::defaultServiceManager();
    if (manager == nullptr) return false;
    // One of version 1.1 counts as 1.0 as well.
    return manager->getTransport(hidlbt::IBluetoothHci::descriptor, "default")
                   .withDefault(IServiceManager::Transport::EMPTY) !=
           IServiceManager::Transport::EMPTY;
}

// Whichever of the two the vendor has.
struct Hal {
    std::shared_ptr<aidlbt::IBluetoothHci> aidl;
    std::shared_ptr<AidlCallbacks> aidlCallbacks = ndk::SharedRefBase::make<AidlCallbacks>();
    sp<hidlbt::IBluetoothHci> hidl;
    sp<HidlCallbacks> hidlCallbacks = new HidlCallbacks;

    bool find() {
        const std::string name = aidlName();
        if (AServiceManager_isDeclared(name.c_str())) {
            ndk::SpAIBinder binder(AServiceManager_waitForService(name.c_str()));
            aidl = aidlbt::IBluetoothHci::fromBinder(binder);
            if (!aidl) return false;
            static AIBinder_DeathRecipient* death =
                    AIBinder_DeathRecipient_new([](void*) { halDied(); });
            AIBinder_linkToDeath(binder.get(), death, nullptr);
            return true;
        }
        hidl = hidlbt::IBluetoothHci::getService();
        if (hidl == nullptr) return false;
        static sp<HidlDeath> death = new HidlDeath;
        hidl->linkToDeath(death, 0).isOk();
        return true;
    }

    bool initialize() {
        if (aidl) return aidl->initialize(aidlCallbacks).isOk();
        return hidl->initialize(hidlCallbacks).isOk();
    }

    bool send(uint8_t type, const uint8_t* p, size_t n) {
        if (aidl) {
            std::vector<uint8_t> packet(p, p + n);
            return type == kCommand ? aidl->sendHciCommand(packet).isOk()
                                    : aidl->sendAclData(packet).isOk();
        }
        hidl_vec<uint8_t> packet;
        packet.setToExternal(const_cast<uint8_t*>(p), n);
        return type == kCommand ? hidl->sendHciCommand(packet).isOk()
                                : hidl->sendAclData(packet).isOk();
    }

    void close() {
        if (aidl) {
            aidl->close();
        } else {
            hidl->close().isOk();
        }
    }
};

// One connection of ikernel's: the controller is on for as long as it lasts. False if it did
// not start.
bool serve(Hal& hal, int client) {
    {
        std::lock_guard<std::mutex> hold(g_lock);
        g_status = -1;
        g_connections.clear();
        publishSco();
    }
    bool ok = hal.initialize();
    if (ok) {
        // The vendor loads the controller's firmware here.
        std::unique_lock<std::mutex> hold(g_lock);
        ok = g_initialized.wait_for(hold, kStart, [] { return g_status >= 0; }) &&
             g_status == 1;
    }
    if (ok) {
        ALOGI("controller on");
        send(client, "", 1, MSG_NOSIGNAL);
        {
            std::lock_guard<std::mutex> hold(g_lock);
            g_client = client;
        }
        // A type byte and the longest ACL packet ikernel passes on.
        uint8_t packet[1 + 4 + 2048];
        for (;;) {
            pollfd p = {client, POLLIN, 0};
            const int ready = poll(&p, 1, kAwakeMs);
            if (ready < 0 && errno != EINTR) break;
            {
                static int64_t renewed;
                timespec t = {};
                clock_gettime(CLOCK_BOOTTIME, &t);
                std::lock_guard<std::mutex> hold(g_lock);
                if (g_connections.any() && t.tv_sec - renewed >= kAwakeMs / 1000) {
                    renewed = t.tv_sec;
                    stayAwake();
                }
            }
            if (ready <= 0) continue;
            const ssize_t n = recv(client, packet, sizeof packet, MSG_TRUNC);
            if (n < 2 || n > static_cast<ssize_t>(sizeof packet) ||
                (packet[0] != kCommand && packet[0] != kAcl) ||
                !hal.send(packet[0], packet + 1, n - 1))
                break;
        }
    } else {
        ALOGE("the controller did not start");
        shutdown(client, SHUT_RDWR);  // before close(), which may take long
    }
    {
        // Not held over close(): the HAL may wait for a callback that is in deliver().
        std::lock_guard<std::mutex> hold(g_lock);
        g_client = -1;
        g_connections.clear();
        publishSco();
    }
    hal.close();
    ALOGI("controller off");
    return ok;
}

// ikernel checks that the listener is its own user's.
int listenOn(const char* path) {
    sockaddr_un addr = {};
    addr.sun_family = AF_UNIX;
    if (strlcpy(addr.sun_path, path, sizeof(addr.sun_path)) >= sizeof(addr.sun_path)) return -1;
    unlink(path);
    android::base::unique_fd fd(socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0));
    if (fd < 0 || bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) || listen(fd, 1))
        return -1;
    return fd.release();
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s SOCKET|--check\n", argv[0]);
        return 2;
    }
    if (!strcmp(argv[1], "--check")) return declared() ? 0 : 1;
    ABinderProcess_setThreadPoolMaxThreadCount(1);
    ABinderProcess_startThreadPool();
    android::hardware::configureRpcThreadpool(1, true /* callerWillJoin */);
    std::thread([] { android::hardware::joinRpcThreadpool(); }).detach();

    // Listen first: ikernel connects as soon as bluetoothd starts.
    android::base::unique_fd listener(listenOn(argv[1]));
    if (listener < 0) {
        ALOGE("cannot listen on %s: %s", argv[1], strerror(errno));
        return 1;
    }
    Hal hal;
    if (!hal.find()) {
        ALOGI("no Bluetooth HCI HAL");
        listener.reset();  // ikernel's connections are refused, not left waiting
        pause();  // nothing to do, and no reason to be started again and again
        return 0;
    }
    std::chrono::steady_clock::time_point rest;
    for (;;) {
        android::base::unique_fd client(accept4(listener, nullptr, nullptr, SOCK_CLOEXEC));
        if (client < 0) continue;
        ucred peer = {};
        socklen_t size = sizeof(peer);
        if (getsockopt(client, SOL_SOCKET, SO_PEERCRED, &peer, &size) || peer.uid != getuid())
            continue;
        timeval timeout = {5, 0};
        setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
        if (std::chrono::steady_clock::now() < rest) continue;
        if (!serve(hal, client)) rest = std::chrono::steady_clock::now() + kRest;
    }
}
