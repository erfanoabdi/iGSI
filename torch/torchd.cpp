// SPDX-License-Identifier: GPL-3.0-or-later
// Derived from iDroid's TorchLink.java (https://github.com/tiann/idroid); changed 2026-12.
//
// igsi-torch: iOS's flashlight on the device's camera LED, without the framework. A client of
// ikernel's torch socket: iOS's requests go to cameraserver's torch mode (which needs no camera
// permission and no system_server, and works with AIDL and HIDL camera HALs alike), and the
// torch's state comes back. cameraserver puts the LED out if this process dies.
//
//   igsi-torch SOCKET

#define LOG_TAG "igsi-torch"

#include <android/content/AttributionSourceState.h>
#include <android/content/res/CameraCompatibilityInfo.h>
#include <android/hardware/BnCameraServiceListener.h>
#include <android/hardware/ICameraService.h>
#include <binder/Binder.h>
#include <binder/IServiceManager.h>
#include <binder/ProcessState.h>
#include <camera/CameraMetadata.h>
#include <log/log.h>
#include <poll.h>
#include <stdlib.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <system/camera_metadata.h>
#include <unistd.h>

#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "camera_link.h"
#include "state.h"

using android::sp;
using android::String16;
using android::binder::Status;
using android::content::AttributionSourceState;
using android::hardware::ICameraService;
using namespace igsi::torch;

namespace {

std::mutex gLock;  // gState, gCamera, gCameras, gSeen
State gState;
std::string gCamera;  // the camera with the LED
std::map<std::string, int32_t> gSeen;  // until that is known: each camera's torch, as reported
std::set<std::string> gCameras;
int gWake = -1;
int gStream = -1;  // igsi-camera's connection while it streams that camera (camera_link.h)

void publish() {
    const uint64_t one = 1;
    if (write(gWake, &one, sizeof(one)) < 0) ALOGE("eventfd: %s", strerror(errno));
}

// gLock held. false: a late report, not to be passed on.
bool reported(int32_t status) {
    using android::hardware::ICameraServiceListener;
    if (status != ICameraServiceListener::TORCH_STATUS_NOT_AVAILABLE) {
        return gState.changed(status == ICameraServiceListener::TORCH_STATUS_AVAILABLE_ON);
    }
    gState.unavailable();
    return true;
}

class Listener : public android::hardware::BnCameraServiceListener {
    Status onTorchStatusChanged(int32_t status, const std::string& id, int32_t) override {
        {
            std::lock_guard<std::mutex> lock(gLock);
            if (gCamera.empty()) gSeen[id] = status;
            if (id != gCamera || !reported(status)) return Status::ok();
        }
        publish();
        return Status::ok();
    }

    Status onTorchStrengthLevelChanged(const std::string& id, int32_t strength, int32_t) override {
        {
            std::lock_guard<std::mutex> lock(gLock);
            if (id != gCamera) return Status::ok();
            gState.strengthChanged(strength);
        }
        publish();
        return Status::ok();
    }

    Status onStatusChanged(int32_t status, const std::string& id, int32_t) override {
        std::lock_guard<std::mutex> lock(gLock);
        if (status == STATUS_PRESENT) gCameras.insert(id);
        return Status::ok();
    }
    Status onPhysicalCameraStatusChanged(int32_t, const std::string&, const std::string&,
                                         int32_t) override {
        return Status::ok();
    }
    Status onCameraAccessPrioritiesChanged() override { return Status::ok(); }
    Status onCameraOpened(const std::string&, const std::string&, int32_t) override {
        return Status::ok();
    }
    Status onCameraOpenedInSharedMode(const std::string&, const std::string&, int32_t,
                                      bool) override {
        return Status::ok();
    }
    Status onCameraClosed(const std::string&, int32_t) override { return Status::ok(); }
};

struct CameraGone : android::IBinder::DeathRecipient {
    void binderDied(const android::wp<android::IBinder>&) override {
        ALOGE("cameraserver died");
        _exit(1);  // init starts us anew
    }
};

AttributionSourceState attribution() {
    AttributionSourceState a;
    a.uid = ICameraService::USE_CALLING_UID;
    a.pid = ICameraService::USE_CALLING_PID;
    return a;
}

// The back camera with a flash, else any with one. Its strength levels; 0: no flash anywhere.
int findFlash(const sp<ICameraService>& service, std::string* id) {
    std::set<std::string> cameras;
    {
        std::lock_guard<std::mutex> lock(gLock);
        cameras = gCameras;
    }
    int found = 0;
    for (const std::string& camera : cameras) {
        android::CameraMetadata m;
        const Status s = service->getCameraCharacteristics(
                camera, __ANDROID_API_FUTURE__,
                android::content::res::CameraCompatibilityInfo(), attribution(), 0, &m);
        if (!s.isOk()) continue;
        const auto flash = m.find(ANDROID_FLASH_INFO_AVAILABLE);
        if (flash.count == 0 || flash.data.u8[0] != ANDROID_FLASH_INFO_AVAILABLE_TRUE) continue;
        const auto facing = m.find(ANDROID_LENS_FACING);
        const bool back = facing.count && facing.data.u8[0] == ANDROID_LENS_FACING_BACK;
        if (found && !back) continue;
        const auto levels = m.find(ANDROID_FLASH_INFO_STRENGTH_MAXIMUM_LEVEL);
        found = levels.count && levels.data.i32[0] > 1 ? levels.data.i32[0] : 1;
        *id = camera;
        if (back) break;
    }
    return found;
}

class Torch {
  public:
    explicit Torch(sp<ICameraService> service) : mService(std::move(service)) {}

    void apply(const Request& r) {
        std::string camera;
        int strength, max;
        bool owned;
        {
            std::lock_guard<std::mutex> lock(gLock);
            if (gStream >= 0) {
                // The stream's requests have the LED; it answers with what they do.
                const uint8_t on = r.op == kRequestOn;
                if (send(gStream, &on, 1, MSG_NOSIGNAL | MSG_DONTWAIT) != 1) {
                    ALOGW("camera stream: %s", strerror(errno));
                }
                return;
            }
            camera = gCamera;
            max = gState.maxStrength();
            strength = gState.strengthFor(r.level);
            owned = gState.owned();
            if (max > 0 && (r.op == kRequestOff || (r.op == kRequestRelease && owned))) {
                gState.localOff();
            }
        }
        if (max > 0 && (r.op != kRequestRelease || owned)) {
            Status s;
            if (r.op != kRequestOn) {
                s = mService->setTorchMode(camera, false, mToken, attribution(), 0);
            } else if (max > 1) {
                s = mService->turnOnTorchWithStrengthLevel(camera, strength, mToken,
                                                           attribution(), 0);
            } else {
                s = mService->setTorchMode(camera, true, mToken, attribution(), 0);
            }
            std::lock_guard<std::mutex> lock(gLock);
            if (!s.isOk()) {
                // Such as while the camera is in use.
                ALOGW("torch %u: %s", r.op, s.toString8().c_str());
                gState.failed();
            } else if (r.op == kRequestOn) {
                gState.localOn(strength);
            }
        }
        publish();
    }

  private:
    sp<ICameraService> mService;
    sp<android::IBinder> mToken = sp<android::BBinder>::make();  // whose torch it is
};

// One stream of igsi-camera's, until it closes.
void serveStream(int fd) {
    ucred peer = {};
    socklen_t len = sizeof(peer);
    uint8_t length = 0;
    char id[255];
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &len) != 0 || peer.uid != getuid() ||
        recv(fd, &length, 1, MSG_WAITALL) != 1 || recv(fd, id, length, MSG_WAITALL) != length) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(gLock);
        if (gCamera != std::string(id, length)) return;
        gStream = fd;
        gState.setCamera(true);
    }
    publish();
    uint8_t on;
    while (recv(fd, &on, 1, 0) == 1) {
        {
            std::lock_guard<std::mutex> lock(gLock);
            gState.setCameraOn(on != 0);
        }
        publish();
    }
    {
        std::lock_guard<std::mutex> lock(gLock);
        gStream = -1;
        gState.setCamera(false);
    }
    publish();
}

void acceptStreams() {
    sockaddr_un addr = {};
    addr.sun_family = AF_UNIX;
    strlcpy(addr.sun_path, kCameraSocket, sizeof(addr.sun_path));
    unlink(kCameraSocket);
    const int listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (listener < 0 || bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        listen(listener, 2) != 0) {
        ALOGE("%s: %s", kCameraSocket, strerror(errno));
        return;
    }
    for (;;) {
        const int fd = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
        if (fd < 0) continue;
        serveStream(fd);
        close(fd);
    }
}

int connectTo(const char* path) {
    sockaddr_un addr = {};
    addr.sun_family = AF_UNIX;
    strlcpy(addr.sun_path, path, sizeof(addr.sun_path));
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    ucred peer = {};
    socklen_t len = sizeof(peer);
    if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &len) != 0 || peer.uid != getuid()) {
        close(fd);
        return -1;
    }
    return fd;
}

bool sendStatus(int fd) {
    Record s;
    {
        std::lock_guard<std::mutex> lock(gLock);
        s = gState.status();
    }
    return send(fd, &s, sizeof(s), MSG_NOSIGNAL) == sizeof(s);
}

// One connection to ikernel, until it ends.
void serve(int fd, Torch* torch) {
    uint8_t record[sizeof(Request)];
    size_t have = 0;
    if (!sendStatus(fd)) return;
    for (;;) {
        pollfd p[] = {{fd, POLLIN, 0}, {gWake, POLLIN, 0}};
        if (poll(p, 2, -1) < 0) continue;
        if (p[1].revents) {
            uint64_t n;
            if (read(gWake, &n, sizeof(n)) < 0 || !sendStatus(fd)) return;
        }
        if (!p[0].revents) continue;
        const ssize_t got = recv(fd, record + have, sizeof(record) - have, 0);
        if (got <= 0) return;
        have += got;
        if (have < sizeof(record)) continue;
        have = 0;
        Request r;
        if (!parse(record, sizeof(record), &r)) return;
        torch->apply(r);
    }
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    gWake = eventfd(0, EFD_CLOEXEC);
    android::ProcessState::self()->setThreadPoolMaxThreadCount(1);
    android::ProcessState::self()->startThreadPool();

    const sp<android::IBinder> binder =
            android::defaultServiceManager()->waitForService(String16("media.camera"));
    if (binder == nullptr) return 1;
    const auto gone = sp<CameraGone>::make();  // binder keeps only a weak reference
    binder->linkToDeath(gone);
    const auto service = android::interface_cast<ICameraService>(binder);

    std::vector<android::hardware::CameraStatus> cameras;
    const sp<Listener> listener = sp<Listener>::make();
    const Status added = service->addListener(listener, &cameras);
    if (!added.isOk()) {
        ALOGE("addListener: %s", added.toString8().c_str());
        return 1;
    }
    {
        std::lock_guard<std::mutex> lock(gLock);
        for (const auto& c : cameras) gCameras.insert(c.cameraId);
    }
    // cameraserver may not have the HAL's cameras yet.
    std::string camera;
    int max = findFlash(service, &camera);
    for (int i = 0; max == 0 && i < 20; i++) {
        sleep(1);
        max = findFlash(service, &camera);
    }
    {
        std::lock_guard<std::mutex> lock(gLock);
        gCamera = camera;
        gState.configure(max);
        if (const auto seen = gSeen.find(camera); seen != gSeen.end()) reported(seen->second);
    }
    ALOGI("flash: camera \"%s\", %d levels", camera.c_str(), max);
    std::thread(acceptStreams).detach();

    Torch torch(service);
    for (;;) {
        const int fd = connectTo(argv[1]);
        if (fd < 0) {
            sleep(1);
            continue;
        }
        serve(fd, &torch);
        close(fd);
        // iOS is gone: its torch goes out.
        torch.apply({kRequestMagic, kRequestRelease, 0.f});
        sleep(1);
    }
}
