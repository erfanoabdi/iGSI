// SPDX-License-Identifier: GPL-3.0-or-later
//
// igsi-sleep: CPU suspend while iOS's screen is off, in system_server's place. init holds the
// wake lock "igsi" from boot; this takes it over, starts the suspend service's autosuspend
// (ISuspendControlServiceInternal, which only system_server would call) and lets the lock go
// when nothing needs the CPU. Wake locks of the HALs and drivers hold the phone awake as on
// Android, and if this dies autosuspend ends with it.
//
// iOS stays awake while its screen is on, and after it is off: for a moment; while a charger
// is connected (so adb over USB stays); while adb over Wi-Fi is on; while sound plays or the
// microphone records; while the network is busy (downloads, over Wi-Fi or mobile data); while
// an external screen is connected or the GNSS receiver runs; and around iOS's alarms and
// timers (schedule.h), for which the RTC wakes the phone. A daemon whose work cannot be seen
// from here takes a kernel wake lock of its own, best with a timeout.
//
//   persist.igsi.sleep=0           never suspend
//   persist.igsi.sleep.charging=1  suspend on a charger too
//   persist.igsi.sleep.delay       seconds awake after the screen goes off (10)
//   persist.igsi.sleep.net         KiB/s of traffic that counts as busy (64; 0: none does)

#define LOG_TAG "igsi-sleep"

#include <aidl/android/hardware/power/IPower.h>
#include <android-base/file.h>
#include <android-base/properties.h>
#include <android-base/strings.h>
#include <android/binder_manager.h>
#include <android/system/suspend/internal/ISuspendControlServiceInternal.h>
#include <binder/IServiceManager.h>
#include <binder/ProcessState.h>
#include <dirent.h>
#include <fcntl.h>
#include <gui/SurfaceComposerClient.h>
#include <linux/input.h>
#include <log/log.h>
#include <media/AudioSystem.h>
#include <sys/epoll.h>
#include <sys/ioctl.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <limits>
#include <string>

#include "schedule.h"

using aidl::android::hardware::power::IPower;
using aidl::android::hardware::power::Mode;
using android::sp;
using android::String16;
using android::system::suspend::internal::ISuspendControlServiceInternal;
using android::base::GetIntProperty;
using android::base::GetProperty;

namespace {

constexpr char kLock[] = "igsi";  // init.igsi.rc takes it at boot
constexpr time_t kWakeEarly = 10;     // before an alarm or timer
constexpr time_t kRingFor = 60;       // awake after it, until iOS has the screen on
constexpr int64_t kKeyHold = 10000;   // ms, after the power key
constexpr int64_t kWakeHold = 5000;   // ms, after any other resume
constexpr int64_t kSoundLinger = 30000, kNetLinger = 30000, kNetSample = 5000;
constexpr time_t kChores = 30 * 60;   // wakes for the battery guard, which cannot set its own

int64_t clockMs(clockid_t id) {
    timespec t{};
    clock_gettime(id, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}
int64_t nowMs() { return clockMs(CLOCK_BOOTTIME); }
// How long the phone has slept since it booted.
int64_t sleptMs() { return clockMs(CLOCK_BOOTTIME) - clockMs(CLOCK_MONOTONIC); }

std::string readFile(const std::string& path) {
    std::string s;
    android::base::ReadFileToString(path, &s);
    return s;
}

void wakeLock(bool hold) {
    const char* file = hold ? "/sys/power/wake_lock" : "/sys/power/wake_unlock";
    if (!android::base::WriteStringToFile(kLock, file)) ALOGE("%s: %s", file, strerror(errno));
}

// Charger chips report "online" whether or not one is plugged in under the type Unknown.
bool charging() {
    DIR* dir = opendir("/sys/class/power_supply");
    if (!dir) return false;
    bool found = false;
    while (dirent* e = readdir(dir)) {
        if (e->d_name[0] == '.') continue;
        const std::string p = std::string("/sys/class/power_supply/") + e->d_name + "/";
        const std::string type = android::base::Trim(readFile(p + "type"));
        if (!android::base::StartsWith(type, "USB") && type != "Mains" && type != "Wireless" &&
            type != "Dock") {
            continue;
        }
        const std::string online = android::base::Trim(readFile(p + "online"));
        found |= !online.empty() && online != "0";
    }
    closedir(dir);
    return found;
}

// Sound, in or out, now or within the last half minute, as AudioFlinger's policy knows it.
bool sound() {
    // Without the service, AudioSystem would wait for it.
    if (android::defaultServiceManager()->checkService(String16("media.audio_policy")) == nullptr) {
        return false;
    }
    for (audio_stream_type_t stream :
         {AUDIO_STREAM_MUSIC, AUDIO_STREAM_VOICE_CALL, AUDIO_STREAM_RING, AUDIO_STREAM_ALARM,
          AUDIO_STREAM_NOTIFICATION, AUDIO_STREAM_SYSTEM}) {
        bool active = false;
        if (android::AudioSystem::isStreamActive(stream, &active, kSoundLinger) == android::OK &&
            active) {
            return true;
        }
    }
    bool recording = false;
    android::AudioSystem::isSourceActive(AUDIO_SOURCE_VOICE_RECOGNITION, &recording);
    return recording;
}

// A second screen, unless the user has turned its use off (extdisplay/).
bool externalScreen() {
    if (GetProperty("persist.igsi.extdisplay", "") == "0") return false;
    // Without the service, the client would wait for it.
    if (android::defaultServiceManager()->checkService(String16("SurfaceFlingerAIDL")) == nullptr) {
        return false;
    }
    return android::SurfaceComposerClient::getPhysicalDisplayIds().size() > 1;
}

uint64_t networkBytes() {
    uint64_t total = 0;
    for (const std::string& line : android::base::Split(readFile("/proc/net/dev"), "\n")) {
        const size_t colon = line.find(':');
        if (colon == std::string::npos || android::base::Trim(line.substr(0, colon)) == "lo") continue;
        unsigned long long rx = 0, tx = 0;
        if (sscanf(line.c_str() + colon + 1, "%llu %*u %*u %*u %*u %*u %*u %*u %llu", &rx, &tx) == 2) {
            total += rx + tx;
        }
    }
    return total;
}

// Traffic over the last sample above the threshold, or within the linger after that.
bool networkBusy() {
    static uint64_t bytes;
    static int64_t at, busyUntil;
    const int64_t now = nowMs(), span = now - at;
    if (span >= kNetSample) {
        const uint64_t total = networkBytes();
        const uint64_t limit = GetIntProperty("persist.igsi.sleep.net", 64);
        // A first or stale sample says nothing about now.
        if (limit && at && span < 3 * kNetSample && total > bytes &&
            (total - bytes) * 1000 / span >= limit * 1024) {
            busyUntil = now + kNetLinger;
        }
        bytes = total;
        at = now;
    }
    return now < busyUntil;
}

// When the running system next needs the CPU (schedule.h); 0: never.
time_t nextEvent(time_t now) {
    const std::string system = GetProperty("persist.igsi.system", "");
    const std::string root =
            "/data/igsi/" + (system.empty() ? "" : system + "/") + "root/private/var/";
    // The guest's zone: its localtime links into its zoneinfo.
    std::string zone;
    if (android::base::Readlink(root + "db/timezone/localtime", &zone)) {
        const size_t at = zone.find("zoneinfo/");
        setenv("TZ", at == std::string::npos ? "UTC" : zone.c_str() + at + 9, 1);
        tzset();
    }
    time_t best = igsi::schedule::kNever;
    for (const char* name : {"com.apple.AutoWake.plist", "com.apple.AutoWake.xml"}) {
        const auto v = igsi::plist::parse(readFile(root + "preferences/SystemConfiguration/" + name));
        const time_t at = igsi::schedule::autoWake(v, now);
        if (at) igsi::schedule::earliest(&best, at, now);
    }
    const time_t at = igsi::schedule::clockApp(
            igsi::plist::parse(readFile(root + "mobile/Library/Preferences/com.apple.mobiletimerd.plist")),
            now);
    if (at) igsi::schedule::earliest(&best, at, now);
    return best;
}

void arm(int fd, time_t at, int flags = TFD_TIMER_ABSTIME) {
    itimerspec t{};
    t.it_value.tv_sec = at;  // 0: disarmed
    if (timerfd_settime(fd, flags, &t, nullptr) != 0) ALOGE("timerfd_settime: %s", strerror(errno));
}

// Watched with EPOLLWAKEUP: the kernel stays awake from the event until the next epoll_wait.
void watch(int epoll, int fd) {
    epoll_event e{};
    e.events = EPOLLIN | EPOLLWAKEUP;
    e.data.fd = fd;
    if (epoll_ctl(epoll, EPOLL_CTL_ADD, fd, &e) != 0) ALOGE("epoll_ctl: %s", strerror(errno));
}

// The devices with a power key.
void watchPowerKeys(int epoll) {
    DIR* dir = opendir("/dev/input");
    if (!dir) return;
    while (dirent* e = readdir(dir)) {
        if (strncmp(e->d_name, "event", 5) != 0) continue;
        const int fd = open((std::string("/dev/input/") + e->d_name).c_str(),
                            O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        uint8_t keys[(KEY_MAX + 8) / 8] = {};
        ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys);
        if (keys[KEY_POWER / 8] & (1 << (KEY_POWER % 8))) {
            watch(epoll, fd);
        } else {
            close(fd);
        }
    }
    closedir(dir);
}

// Starts autosuspend. The service asks after the token's life: hence the thread pool.
bool startAutosuspend() {
    static const sp<android::IBinder> token = sp<android::BBinder>::make();
    auto control = android::interface_cast<ISuspendControlServiceInternal>(
            android::defaultServiceManager()->checkService(String16("suspend_control_internal")));
    if (control == nullptr) return false;
    bool started = false;  // false also where it already runs
    const auto status = control->enableAutosuspend(token, &started);
    if (!status.isOk()) ALOGE("enableAutosuspend: %s", status.toString8().c_str());
    else ALOGI("autosuspend %s", started ? "started" : "was already on");
    return status.isOk();
}

void setInteractive(bool on) {
    static const std::string name = std::string(IPower::descriptor) + "/default";
    if (!AServiceManager_isDeclared(name.c_str())) return;
    auto power = IPower::fromBinder(ndk::SpAIBinder(AServiceManager_checkService(name.c_str())));
    if (power) power->setMode(Mode::INTERACTIVE, on);
}

}  // namespace

int main() {
    wakeLock(true);
    android::ProcessState::self()->startThreadPool();

    const int epoll = epoll_create1(EPOLL_CLOEXEC);
    // The RTC's wake-ups, and a timer that the kernel cancels when the clock jumps, which it
    // does at every resume.
    const int alarm = timerfd_create(CLOCK_REALTIME_ALARM, TFD_NONBLOCK | TFD_CLOEXEC);
    const int chores = timerfd_create(CLOCK_BOOTTIME_ALARM, TFD_NONBLOCK | TFD_CLOEXEC);
    const int jump = timerfd_create(CLOCK_REALTIME, TFD_NONBLOCK | TFD_CLOEXEC);
    if (epoll < 0 || alarm < 0 || chores < 0 || jump < 0) {
        ALOGE("cannot make the timers, staying awake: %s", strerror(errno));
        for (;;) pause();  // the lock stays held
    }
    watch(epoll, alarm);
    watch(epoll, chores);
    watch(epoll, jump);
    watchPowerKeys(epoll);
    const time_t farAway = std::numeric_limits<int32_t>::max();
    arm(jump, farAway, TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET);

    bool held = true, screen = true, autosuspend = false;
    int64_t holdUntil = 0, screenOffAt = 0, slept = sleptMs();
    time_t armed = 0, nextChores = 0;
    std::string last;
    for (;;) {
        epoll_event events[8];
        const int n = epoll_wait(epoll, events, 8, 1000);
        const int64_t now = nowMs();
        auto hold = [&](int64_t ms) { holdUntil = std::max(holdUntil, now + ms); };
        for (int i = 0; i < n; i++) {
            const int fd = events[i].data.fd;
            if (fd == alarm || fd == chores || fd == jump) {
                uint64_t count;
                const ssize_t got = read(fd, &count, sizeof count);
                if (fd == jump) {
                    arm(jump, farAway, TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET);
                } else if (got == sizeof count) {
                    if (fd == alarm) {
                        ALOGI("waking for an alarm or timer of iOS's");
                        hold((kWakeEarly + kRingFor) * 1000);
                    } else {
                        hold(kWakeHold);
                    }
                }
            } else {
                input_event keys[16];
                ssize_t got;
                while ((got = read(fd, keys, sizeof keys)) > 0) {
                    for (size_t k = 0; k < got / sizeof keys[0]; k++) {
                        if (keys[k].type == EV_KEY && keys[k].code == KEY_POWER) hold(kKeyHold);
                    }
                }
                if (got < 0 && errno == ENODEV) close(fd);  // the device went
            }
        }
        if (sleptMs() - slept > 100) {
            slept = sleptMs();
            hold(kWakeHold);
        }

        // igsi-display says what iOS does with its panel; nothing said means on.
        const bool on = GetProperty("igsi.screen", "1") != "0";
        if (on != screen) {
            screen = on;
            screenOffAt = now;
            setInteractive(on);
        }

        std::string why;
        time_t event = 0;
        const time_t wall = time(nullptr);
        if (GetProperty("persist.igsi.sleep", "1") == "0") {
            why = "persist.igsi.sleep=0";
        } else if (GetProperty("init.svc.igsi-recovery", "") == "running") {
            why = "Recovery";
        } else if (screen) {
            why = "screen on";
        } else if (now - screenOffAt < GetIntProperty("persist.igsi.sleep.delay", 10) * 1000) {
            why = "screen just off";
        } else if (now < holdUntil) {
            why = "just woken";
        } else if (GetProperty("persist.igsi.adb.wifi", "") == "1" &&
                   GetProperty("igsi.adb", "") == "1") {
            why = "adb over Wi-Fi";
        } else if (GetProperty("persist.igsi.sleep.charging", "") != "1" && charging()) {
            why = "charging";
        } else if (sound()) {
            why = "sound";
        } else if (GetProperty("igsi.location.running", "") == "1") {
            // igsi-location stops it with the screen, unless persist.igsi.location=always.
            why = "location";
        } else if (externalScreen()) {
            why = "external screen";
        } else if (networkBusy()) {
            why = "network busy";
        } else {
            event = nextEvent(wall);
            if (event && event - wall <= 3 * kWakeEarly) {
                holdUntil = std::max(holdUntil, now + (event - wall + kRingFor) * 1000);
                why = "alarm or timer due";
            }
        }

        if (why.empty()) {
            // Armed before the lock goes: the phone may be asleep within a tenth of a second.
            const time_t at = event ? event - kWakeEarly : 0;
            if (at != armed) {
                arm(alarm, at);
                armed = at;
                if (at) ALOGI("next alarm or timer of iOS's in %lld s", (long long)(event - wall));
            }
            const time_t boot = now / 1000;
            if (nextChores <= boot) {
                nextChores = boot + kChores;
                arm(chores, nextChores);
            }
            if (!autosuspend) autosuspend = startAutosuspend();
        }
        const bool want = !why.empty() || !autosuspend;
        if (want != held) {
            wakeLock(want);
            held = want;
        }
        if (why != last) {
            ALOGI("%s%s", why.empty() ? "may sleep" : "awake: ", why.c_str());
            last = why;
        }
    }
}
