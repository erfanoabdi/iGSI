// SPDX-License-Identifier: GPL-3.0-or-later

// igsi-battery: the client end of ikernel's battery link (iDroid's kernel/hostlink.h) without
// the framework. What iDroid's BatteryLink.java takes from Android's BatteryManager comes here
// from where BatteryService takes it: the health HAL (AIDL, else HIDL 2.x through AOSP's shim),
// else AOSP's BatteryMonitor on /sys/class/power_supply.
//
//   igsi-battery [--source aidl|hidl|sysfs] SOCKET
//   igsi-battery [--source aidl|hidl|sysfs] --protect
//
// SOCKET "-" prints the readings instead of sending them. --protect sends nothing: it powers
// the phone off when the battery is empty or too hot (protect.h), which system_server would.
//
// To test that without draining or heating anything (not on user builds):
//   setprop debug.igsi.battery "LEVEL STATUS PLUGGED TENTHS_C MILLIVOLTS"
// replaces the reading, e.g. "0 3 0 300 3400" or "50 2 1 700 4000", and only logs what it
// would do; with a sixth word, "poweroff", it does it.

#define LOG_TAG "igsi-battery"

#include <aidl/android/hardware/health/BnHealthInfoCallback.h>
#include <aidl/android/hardware/health/IHealth.h>
#include <android-base/properties.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <hwbinder/ProcessState.h>
#include <batteryservice/BatteryService.h>
#include <health-shim/shim.h>
#include <healthd/BatteryMonitor.h>
#include <hidl/HidlTransportSupport.h>
#include <log/log.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <time.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>

#include "idroid/kernel/battery.h"
#include "protect.h"
#include "relay.h"
#include "watch.h"

namespace {

using aidl::android::hardware::health::BatteryStatus;
using aidl::android::hardware::health::BnHealthInfoCallback;
using aidl::android::hardware::health::HealthInfo;
using aidl::android::hardware::health::HealthShim;
using aidl::android::hardware::health::IHealth;
using idroid::battery::Report;

constexpr uint32_t kMagic = 0x54424449;  // 'IDBT'
struct Record {
    uint32_t magic;
    Report report;
};
static_assert(sizeof(Record) == 40);

// ikernel waits 2 s for the first reading from when it serves the socket.
constexpr int kRetryMs = 200;
// Between readings: a HAL also calls back when the battery changes, sysfs does not.
constexpr int kHalPollMs = 30000, kSysfsPollMs = 5000;
constexpr int kProtectPollMs = 5000;

std::shared_ptr<IHealth> g_health;  // null: sysfs
android::BatteryMonitor g_monitor;
healthd_config g_config = {};
int g_changed = -1;  // eventfd: the HAL has a new reading

class Changed : public BnHealthInfoCallback {
    ndk::ScopedAStatus healthInfoChanged(const HealthInfo&) override {
        eventfd_write(g_changed, 1);
        return ndk::ScopedAStatus::ok();
    }
};

std::shared_ptr<IHealth> aidlHealth() {
    const std::string name = std::string(IHealth::descriptor) + "/default";
    if (!AServiceManager_isDeclared(name.c_str())) return nullptr;
    return IHealth::fromBinder(ndk::SpAIBinder(AServiceManager_waitForService(name.c_str())));
}

std::shared_ptr<IHealth> hidlHealth() {
    auto hidl = android::hardware::health::V2_0::IHealth::getService();
    if (hidl == nullptr) return nullptr;
    return ndk::SharedRefBase::make<HealthShim>(hidl);
}

const char* openSource(const char* only) {
    auto wanted = [only](const char* s) { return !only || !strcmp(only, s); };
    const char* source = nullptr;
    if (wanted("aidl") && (g_health = aidlHealth())) source = "health AIDL";
    else if (wanted("hidl") && (g_health = hidlHealth())) source = "health HIDL";
    else if (wanted("sysfs")) {
        g_monitor.init(&g_config);
        return "sysfs";
    }
    if (source) {
        ABinderProcess_setThreadPoolMaxThreadCount(0);
        ABinderProcess_startThreadPool();
        android::hardware::configureRpcThreadpool(1, false /* callerWillJoin */);
        android::hardware::ProcessState::self()->startThreadPool();  // or no callback arrives
        auto status = g_health->registerCallback(ndk::SharedRefBase::make<Changed>());
        if (!status.isOk()) ALOGW("no change callback: %s", status.getDescription().c_str());
    }
    return source;
}

// One reading, mapped as BatteryLink.publish() maps BatteryManager's.
bool readReport(Report* out) {
    HealthInfo info;
    int32_t microamps = 0, microampHours = 0;
    if (g_health) {
        auto status = g_health->getHealthInfo(&info);
        if (!status.isOk()) {
            ALOGE("getHealthInfo: %s", status.getDescription().c_str());
            return false;
        }
        // BatteryManager's properties, not the HealthInfo fields: some HALs leave those 0.
        if (!g_health->getCurrentNowMicroamps(&microamps).isOk())
            microamps = info.batteryCurrentMicroamps;
        if (!g_health->getChargeCounterUah(&microampHours).isOk())
            microampHours = info.batteryChargeCounterUah;
    } else {
        g_monitor.updateValues();
        info = g_monitor.getHealthInfo();
        android::BatteryProperty p;
        if (g_monitor.getProperty(android::BATTERY_PROP_CURRENT_NOW, &p) == android::OK)
            microamps = static_cast<int32_t>(p.valueInt64);
        if (g_monitor.getProperty(android::BATTERY_PROP_CHARGE_COUNTER, &p) == android::OK)
            microampHours = static_cast<int32_t>(p.valueInt64);
    }

    Report r = {};
    r.percent = std::clamp(info.batteryLevel, 0, 100);
    // The HAL's values are BatteryManager's.
    r.status = static_cast<int32_t>(info.batteryStatus);
    if (r.status < 1 || r.status > idroid::battery::kStatusFull)
        r.status = static_cast<int32_t>(BatteryStatus::UNKNOWN);
    // BatteryManager.BATTERY_PLUGGED_*
    r.plugged = (info.chargerAcOnline ? 1 : 0) | (info.chargerUsbOnline ? 2 : 0) |
                (info.chargerWirelessOnline ? 4 : 0) | (info.chargerDockOnline ? 8 : 0);
    r.present = info.batteryPresent ? 1 : 0;
    r.temperature = info.batteryTemperatureTenthsCelsius;
    r.voltage = info.batteryVoltageMillivolts;
    // The sign differs between vendors, the charging status does not.
    r.current = abs(microamps / 1000);
    if (r.status != idroid::battery::kStatusCharging) r.current = -r.current;
    r.charge = microampHours > 0 ? microampHours / 1000 : -1;
    r.cycles = info.batteryCycleCount > 0 ? info.batteryCycleCount : -1;
    *out = r;
    return true;
}

// ikernel serves as our own user; anyone else on its path is not it.
int connectLink(const char* path) {
    sockaddr_un addr = {};
    addr.sun_family = AF_UNIX;
    if (strlcpy(addr.sun_path, path, sizeof(addr.sun_path)) >= sizeof(addr.sun_path)) exit(2);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    ucred peer = {};
    socklen_t len = sizeof(peer);
    if (fd >= 0 && connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0 &&
        getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &len) == 0 && peer.uid == getuid())
        return fd;
    if (fd >= 0) close(fd);
    return -1;
}

namespace protect = igsi::protect;

// The reading to judge. False if there is none.
bool readProtect(protect::Reading* out) {
    HealthInfo info;
    protect::Reading r;
    if (g_health) {
        auto status = g_health->getHealthInfo(&info);
        if (!status.isOk()) {
            ALOGE("getHealthInfo: %s", status.getDescription().c_str());
            return false;
        }
        r.levelKnown = true;
    } else {
        g_monitor.updateValues();
        info = g_monitor.getHealthInfo();
        // Without the file the level stays 0.
        r.levelKnown = !g_config.batteryCapacityPath.empty();
    }
    r.present = info.batteryPresent;
    r.level = info.batteryLevel;
    r.status = static_cast<int>(info.batteryStatus);
    r.plugged = info.chargerAcOnline || info.chargerUsbOnline || info.chargerWirelessOnline ||
                info.chargerDockOnline;
    r.temperature = info.batteryTemperatureTenthsCelsius;
    r.millivolts = info.batteryVoltageMillivolts;
    r.capacityLevel = static_cast<int>(info.batteryCapacityLevel);
    *out = r;
    return true;
}

// The test's reading in place of the real one (see the top). True if there is one.
bool fakeReading(protect::Reading* r, bool* poweroff) {
    if (!android::base::GetBoolProperty("ro.debuggable", false)) return false;
    const std::string s = android::base::GetProperty("debug.igsi.battery", "");
    int level, status, plugged, temperature, millivolts;
    char word[16] = "";
    if (sscanf(s.c_str(), "%d %d %d %d %d %15s", &level, &status, &plugged, &temperature,
               &millivolts, word) < 5) {
        return false;
    }
    *r = {true, true, level, status, plugged != 0, temperature, millivolts,
          protect::kLevelUnsupported};
    *poweroff = !strcmp(word, "poweroff");
    return true;
}

int protectLoop() {
    protect::Debounce debounce;
    bool said = false;
    while (true) {
        protect::Reading r;
        bool poweroff = true;
        if (!fakeReading(&r, &poweroff) && !readProtect(&r)) return 1;  // init starts us again
        timespec t;
        clock_gettime(CLOCK_BOOTTIME, &t);
        const protect::Reason now = protect::judge(r);
        const protect::Reason due = debounce.update(now, t.tv_sec * 1000LL + t.tv_nsec / 1000000);
        if (due == protect::Reason::kNone) {
            said = false;
        } else if (!said) {
            const bool hot = due == protect::Reason::kHot;
            ALOGW("%s: %d%%, status %d, %d.%d C, %d mV: %s", hot ? "too hot" : "battery empty",
                  r.level, r.status, r.temperature / 10, abs(r.temperature % 10), r.millivolts,
                  poweroff ? "powering off" : "would power off (test)");
            // BatteryService's reasons; init ends the services and unmounts /data.
            if (poweroff) {
                android::base::SetProperty("sys.powerctl",
                                           hot ? "shutdown,thermal,battery" : "shutdown,battery");
            }
            said = true;
        }
        pollfd fd = {g_changed, POLLIN, 0};
        poll(&fd, 1, kProtectPollMs);
        eventfd_t n;
        if (fd.revents) eventfd_read(g_changed, &n);
    }
}

}  // namespace

int main(int argc, char** argv) {
    const char* only = nullptr;
    const char* path = nullptr;
    bool guard = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--source") && i + 1 < argc) only = argv[++i];
        else if (!strcmp(argv[i], "--protect")) guard = true;
        else path = argv[i];
    }
    if (!path && !guard) {
        fprintf(stderr, "usage: igsi-battery [--source aidl|hidl|sysfs] SOCKET|-|--protect\n");
        return 2;
    }
    const bool print = path && !strcmp(path, "-");

    g_changed = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    const char* source = openSource(only);
    if (!source) {
        ALOGE("no battery source");
        return 1;
    }
    ALOGI("battery from %s", source);
    if (guard) return protectLoop();
    if (print) printf("source: %s\n", source);

    // Records of other programs for the same link (relay.h).
    std::unique_ptr<igsi::Relay> relay;
    if (!print) relay = std::make_unique<igsi::Relay>();

    int link = -1;
    bool sent = false;
    Record last = {kMagic, {}};
    while (true) {
        if (!print && link < 0) {
            link = connectLink(path);
            if (link < 0) {
                relay->receive(-1);  // or its queue fills with what is old by the time we send it
                usleep(kRetryMs * 1000);
                continue;
            }
            sent = false;  // a new system has a new gauge
        }

        Record record = {kMagic, {}};
        // A HAL that died: init starts us again, and we find the new one.
        if (!readReport(&record.report)) return 1;
        // Read each time: this starts with ikernel, but another system may come next.
        if (!print && android::base::GetProperty("persist.igsi.system", "") == "watch") {
            igsi::onItsBattery(&record.report);
        }
        if (!sent || memcmp(&record, &last, sizeof(record))) {
            const Report& r = record.report;
            if (print) {
                printf("%d%% status %d plugged %d present %d temp %d %d mV %d mA %d mAh %d cycles\n",
                       r.percent, r.status, r.plugged, r.present, r.temperature, r.voltage,
                       r.current, r.charge, r.cycles);
                fflush(stdout);
                sent = true;
            } else if (send(link, &record, sizeof(record), MSG_NOSIGNAL) == sizeof(record)) {
                if (!sent) {
                    ALOGI("connected: %d%%, status %d", r.percent, r.status);
                    relay->replay(link);
                }
                sent = true;
            } else {
                close(link);
                link = -1;
                continue;
            }
            last = record;
        }

        // ikernel never writes: the link is readable only when its system has ended.
        pollfd fds[] = {{g_changed, POLLIN, 0}, {link, POLLIN, 0},
                        {relay ? relay->fd() : -1, POLLIN, 0}};
        poll(fds, 3, g_health ? kHalPollMs : kSysfsPollMs);
        eventfd_t n;
        if (fds[0].revents) eventfd_read(g_changed, &n);
        if (fds[1].revents || (fds[2].revents && !relay->receive(link))) {
            close(link);
            link = -1;
        }
    }
}
