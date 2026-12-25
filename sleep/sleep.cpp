// SPDX-License-Identifier: GPL-3.0-or-later
//
// igsi-sleep: CPU suspend while iOS's screen is off, in system_server's place. init holds the
// wake lock "igsi" from boot; this takes it over, starts the suspend service's autosuspend
// (ISuspendControlServiceInternal, which only system_server would call) and lets the lock go
// when nothing needs the CPU. Wake locks of the HALs and drivers hold the phone awake as on
// Android, and if this dies autosuspend ends with it.
//
// The phone stays awake in Recovery (its downloads too); while iOS starts; while its screen is
// on, and for a moment after; while a charger or a computer with adb is connected; while adb
// over Wi-Fi is on; while sound plays or the microphone records; while the network is busy
// (downloads, over Wi-Fi or mobile data); while an external screen is connected or the GNSS
// receiver runs; and around iOS's alarms and timers (schedule.h, clockstore.h), for which the
// RTC wakes the phone. So it does whenever something here cannot be found out. A daemon whose
// work cannot be seen from here takes a kernel wake lock of its own, with a timeout so that it
// ends with the daemon (bluetooth/).
//
//   persist.igsi.sleep=0           never suspend
//   igsi.sleep=0                   the same until the next boot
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
#include <powermanager/PowerHalController.h>
#include <powermanager/PowerHalLoader.h>
#include <sys/epoll.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/timerfd.h>
#include <time.h>
#include <ui/StaticDisplayInfo.h>
#include <unistd.h>

#include <algorithm>
#include <condition_variable>
#include <limits>
#include <mutex>
#include <string>
#include <thread>

#include "clockstore.h"
#include "counter.h"
#include "schedule.h"

using aidl::android::hardware::power::IPower;
using aidl::android::hardware::power::Mode;
using android::sp;
using android::String16;
using android::system::suspend::internal::ISuspendControlServiceInternal;
using android::base::GetIntProperty;
using android::base::GetProperty;
using android::base::SetProperty;

namespace {

constexpr char kLock[] = "igsi";  // init.igsi.rc takes it at boot
constexpr time_t kWakeEarly = 10;     // before an alarm or timer
constexpr time_t kRingFor = 60;       // awake after it, until iOS has the screen on
constexpr int64_t kKeyHold = 10000;   // ms, after the power key
constexpr int64_t kWakeHold = 5000;   // ms, after any other resume
constexpr int64_t kStarting = 180000;  // ms that iOS gets to start
constexpr int64_t kSoundLinger = 30000, kNetLinger = 30000, kNetSample = 5000;
// Wakes for the battery guard and Wi-Fi's lease, which cannot set their own, and long enough
// for the guard to be sure of an empty battery (battery/protect.h).
constexpr time_t kChores = 30 * 60;
constexpr int64_t kChoresHold = 25000;
constexpr char kCopy[] = "/dev/igsi-sleep";  // of iOS's alarms (clockstore.h); root's own

int64_t clockNs(clockid_t id) {
    timespec t{};
    clock_gettime(id, &t);
    return t.tv_sec * 1000000000LL + t.tv_nsec;
}
int64_t nowMs() { return clockNs(CLOCK_BOOTTIME) / 1000000; }
// How long the phone has slept since it booted.
int64_t sleptMs() { return (clockNs(CLOCK_BOOTTIME) - clockNs(CLOCK_MONOTONIC)) / 1000000; }

igsi::counter::Sample sample() {
    igsi::counter::Sample s;
    asm volatile("isb; mrs %0, cntvct_el0" : "=r"(s.ticks));
    s.awake = clockNs(CLOCK_MONOTONIC);
    s.boot = clockNs(CLOCK_BOOTTIME);
    return s;
}

bool wanted() {
    return GetProperty("persist.igsi.sleep", "") != "0" && GetProperty("igsi.sleep", "") != "0";
}

std::string readFile(const std::string& path) {
    std::string s;
    android::base::ReadFileToString(path, &s);
    return s;
}

bool wakeLock(bool hold) {
    const char* file = hold ? "/sys/power/wake_lock" : "/sys/power/wake_unlock";
    if (android::base::WriteStringToFile(kLock, file)) return true;
    ALOGE("%s: %s", file, strerror(errno));
    return false;
}

// iOS from its start until its Home Screen has been up for a while: it is not to be stopped in
// the middle of that, and only a running iOS and igsi-display can turn the screen on again.
bool starting(int64_t now) {
    static std::string running;
    static int64_t since = now;
    const std::string pid = GetProperty("init.svc_debug_pid.igsi-kernel", "");
    if (pid != running) {
        running = pid;
        since = now;
    }
    for (const char* service : {"igsi-kernel", "igsi-gpu", "igsi-display"}) {
        if (GetProperty(std::string("init.svc.") + service, "") != "running") since = now;
    }
    if (now - since < kStarting) return true;
    // iOS's own word for it (igsi-boot removes the last boot's); the other systems have none.
    return GetProperty("persist.igsi.system", "").empty() &&
           access("/data/igsi/root/private/var/idroid/home-ready", F_OK) != 0;
}

// A computer on the USB port that adb serves: only some phones tell of one as a charger.
bool usbAdb() {
    if (GetProperty("igsi.adb", "") != "1") return false;
    DIR* dir = opendir("/sys/class/udc");
    if (!dir) return false;
    bool found = false;
    while (dirent* e = readdir(dir)) {
        if (e->d_name[0] == '.') continue;
        found |= android::base::Trim(readFile(std::string("/sys/class/udc/") + e->d_name +
                                              "/state")) == "configured";
    }
    closedir(dir);
    return found;
}

// Charger chips report "online" whether or not one is plugged in under the type Unknown.
bool charging() {
    DIR* dir = opendir("/sys/class/power_supply");
    if (!dir) return true;  // who knows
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
    // Not a foldable's second one.
    for (const auto id : android::SurfaceComposerClient::getPhysicalDisplayIds()) {
        android::ui::StaticDisplayInfo info;
        if (android::SurfaceComposerClient::getStaticDisplayInfo(static_cast<int64_t>(id.value),
                                                                 &info) == android::OK &&
            info.connectionType == android::ui::DisplayConnectionType::External) {
            return true;
        }
    }
    return false;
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

// Traffic over the last sample above the threshold, or within the linger after that. Called
// all the time, or there would be no sample to go by when it matters.
bool networkBusy() {
    static uint64_t bytes;
    static int64_t at, busyUntil;
    static bool known;
    const int64_t now = nowMs(), span = now - at;
    const uint64_t limit = GetIntProperty("persist.igsi.sleep.net", 64);
    if (span >= kNetSample) {
        const uint64_t total = networkBytes();
        // A first or stale sample says nothing about now.
        known = at && span < 3 * kNetSample;
        if (known && total > bytes && (total - bytes) * 1000 / span >= limit * 1024) {
            busyUntil = now + kNetLinger;
        }
        bytes = total;
        at = now;
    }
    return limit && (!known || now < busyUntil);
}

// When the running system next needs the CPU (schedule.h); 0: never. *error: it is not known.
time_t nextEvent(time_t now, const char** error) {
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
    static std::string db, copied;
    const std::string copy = std::string(kCopy) + "/clock.sqlite";
    if (access(db.c_str(), F_OK) != 0 || !android::base::StartsWith(db, root)) {
        db = igsi::clockstore::find(root);
        copied.clear();
    }
    if (db.empty()) *error = "iOS's alarms are not there";
    else if (!igsi::clockstore::refresh(db, copy, &copied)) *error = "iOS's alarms are changing";
    else *error = igsi::clockstore::next(copy, now, &best);
    return best;
}

bool arm(int fd, time_t at, int flags = TFD_TIMER_ABSTIME) {
    itimerspec t{};
    t.it_value.tv_sec = at;  // 0: disarmed
    if (timerfd_settime(fd, flags, &t, nullptr) == 0) return true;
    ALOGE("timerfd_settime: %s", strerror(errno));
    return false;
}

// Watched with EPOLLWAKEUP: the kernel stays awake from the event until the next epoll_wait.
bool watch(int epoll, int fd) {
    epoll_event e{};
    e.events = EPOLLIN | EPOLLWAKEUP;
    e.data.fd = fd;
    if (epoll_ctl(epoll, EPOLL_CTL_ADD, fd, &e) == 0) return true;
    ALOGE("epoll_ctl: %s", strerror(errno));
    return false;
}

// The devices with a power key; how many.
int watchPowerKeys(int epoll) {
    int found = 0;
    DIR* dir = opendir("/dev/input");
    if (!dir) return found;
    while (dirent* e = readdir(dir)) {
        if (strncmp(e->d_name, "event", 5) != 0) continue;
        const int fd = open((std::string("/dev/input/") + e->d_name).c_str(),
                            O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        uint8_t keys[(KEY_MAX + 8) / 8] = {};
        ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys);
        if ((keys[KEY_POWER / 8] & (1 << (KEY_POWER % 8))) && watch(epoll, fd)) {
            found++;
        } else {
            close(fd);
        }
    }
    closedir(dir);
    return found;
}

// Autosuspend, started if it is not: it ends with the service. The service asks after the
// token's life: hence the thread pool.
bool startAutosuspend() {
    static const sp<android::IBinder> token = sp<android::BBinder>::make();
    static sp<ISuspendControlServiceInternal> control;
    if (control != nullptr &&
        android::IInterface::asBinder(control)->pingBinder() == android::OK) {
        return true;
    }
    control = android::interface_cast<ISuspendControlServiceInternal>(
            android::defaultServiceManager()->checkService(String16("suspend_control_internal")));
    if (control == nullptr) return false;
    bool started = false;  // false also where it already runs
    const auto status = control->enableAutosuspend(token, &started);
    if (!status.isOk()) ALOGE("enableAutosuspend: %s", status.toString8().c_str());
    else ALOGI("autosuspend %s", started ? "started" : "was already on");
    if (!status.isOk()) control = nullptr;
    return control != nullptr;
}

// The screen's state for a HIDL power HAL. Its calls wait for an answer, and finding it for its
// start, so they have a thread of their own: the main loop, which holds the phone awake and arms
// its alarms, never waits for the vendor.
class HidlPower {
  public:
    void set(bool on) {
        {
            std::lock_guard<std::mutex> hold(mLock);
            if (!mStarted) std::thread(&HidlPower::run, this).detach();
            mStarted = mNews = true;
            mOn = on;
        }
        mChanged.notify_one();
    }

  private:
    void run() {
        if (android::power::PowerHalLoader::loadHidlV1_0() == nullptr) return;  // it has none
        android::power::PowerHalController hal;
        for (;;) {
            bool on;
            {
                std::unique_lock<std::mutex> hold(mLock);
                mChanged.wait(hold, [this] { return mNews; });
                mNews = false;
                on = mOn;
            }
            hal.setMode(Mode::INTERACTIVE, on);
        }
    }

    std::mutex mLock;
    std::condition_variable mChanged;
    bool mStarted = false, mNews = false, mOn = true;  // guarded by mLock
};

void setInteractive(bool on) {
    static const std::string name = std::string(IPower::descriptor) + "/default";
    if (!AServiceManager_isDeclared(name.c_str())) {
        static HidlPower& hidl = *new HidlPower;  // never destroyed: its thread has no end
        hidl.set(on);
        return;
    }
    auto power = IPower::fromBinder(ndk::SpAIBinder(AServiceManager_checkService(name.c_str())));
    if (power) power->setMode(Mode::INTERACTIVE, on);
}

}  // namespace

int main() {
    const bool locks = wakeLock(true);
    umask(077);
    mkdir(kCopy, 0700);
    android::ProcessState::self()->startThreadPool();

    const int epoll = epoll_create1(EPOLL_CLOEXEC);
    // The RTC's wake-ups, and a timer that the kernel cancels when the clock jumps, which it
    // does at every resume.
    const int alarm = timerfd_create(CLOCK_REALTIME_ALARM, TFD_NONBLOCK | TFD_CLOEXEC);
    const int chores = timerfd_create(CLOCK_BOOTTIME_ALARM, TFD_NONBLOCK | TFD_CLOEXEC);
    const int jump = timerfd_create(CLOCK_REALTIME, TFD_NONBLOCK | TFD_CLOEXEC);
    const time_t farAway = std::numeric_limits<int32_t>::max();
    // Without any one of these the phone might not wake.
    if (!locks || epoll < 0 || alarm < 0 || chores < 0 || jump < 0 || !watch(epoll, alarm) ||
        !watch(epoll, chores) || !watch(epoll, jump) ||
        !arm(jump, farAway, TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET)) {
        ALOGE("no wake lock or timers, staying awake: %s", strerror(errno));
        for (;;) pause();  // autosuspend was never started
    }
    int powerKeys = watchPowerKeys(epoll);

    bool held = true, screen = true;
    int64_t holdUntil = 0, screenOffAt = 0, slept = sleptMs();
    time_t armed = 0, nextChores = 0;
    igsi::counter::Sample before = sample();
    double rate = 0;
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
                        armed = 0;  // the same time may come again, if the clock is set back
                        hold((kWakeEarly + kRingFor) * 1000);
                    } else {
                        hold(kChoresHold);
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
                if (got < 0 && errno == ENODEV) {  // the device went
                    close(fd);
                    powerKeys--;
                }
            }
        }
        const igsi::counter::Sample after = sample();
        if (sleptMs() - slept > 100) {
            slept = sleptMs();
            hold(kWakeHold);
            if (igsi::counter::stopped(before, after, rate)) {
                ALOGE("the CPU's counter stops while suspended, and iOS's clocks with it: sleep "
                      "is off now (persist.igsi.sleep); restart for the right time");
                SetProperty("persist.igsi.sleep", "0");
            }
            before = after;
        } else if (after.awake - before.awake >= 5000000000) {
            rate = igsi::counter::rate(before, after);
            before = after;
        }

        // igsi-display says what iOS does with its panel; nothing said means on.
        const bool on = GetProperty("igsi.screen", "1") != "0";
        if (on != screen) {
            screen = on;
            screenOffAt = now;
            setInteractive(on);
        }
        const bool boot = starting(now), busy = networkBusy();

        std::string why;
        time_t event = 0;
        const time_t wall = time(nullptr);
        if (!wanted()) {
            why = "sleep is off (persist.igsi.sleep)";
        } else if (GetProperty("init.svc.igsi-recovery", "") != "stopped") {
            why = "Recovery";
        } else if (!GetProperty("sys.powerctl", "").empty()) {
            why = "shutting down";
        } else if (powerKeys < 1) {
            why = "no power key to wake it";
        } else if (boot) {
            why = "iOS is starting";
        } else if (screen) {
            why = "screen on";
        } else if (now - screenOffAt < GetIntProperty("persist.igsi.sleep.delay", 10) * 1000) {
            why = "screen just off";
        } else if (now < holdUntil) {
            why = "just woken";
        } else if (GetProperty("persist.igsi.adb.wifi", "") == "1" &&
                   GetProperty("igsi.adb", "") == "1") {
            why = "adb over Wi-Fi";
        } else if (usbAdb()) {
            why = "adb over USB";
        } else if (GetProperty("persist.igsi.sleep.charging", "") != "1" && charging()) {
            why = "charging";
        } else if (sound()) {
            why = "sound";
        } else if (GetProperty("igsi.location.running", "") == "1") {
            // igsi-location stops it with the screen, unless persist.igsi.location=always.
            why = "location";
        } else if (externalScreen()) {
            why = "external screen";
        } else if (busy) {
            why = "network busy";
        } else {
            const char* error = nullptr;
            event = nextEvent(wall, &error);
            if (error) {
                why = error;
            } else if (event && event - wall <= 3 * kWakeEarly) {
                holdUntil = std::max(holdUntil, now + (event - wall + kRingFor) * 1000);
                why = "alarm or timer due";
            }
        }

        if (why.empty()) {
            // Armed before the lock goes: the phone may be asleep within a tenth of a second.
            const time_t at = event ? event - kWakeEarly : 0, sinceBoot = now / 1000;
            if (at != armed) {
                if (arm(alarm, at)) armed = at;
                else why = "the alarm cannot be set";
                if (at) ALOGI("next alarm or timer of iOS's in %lld s", (long long)(event - wall));
            }
            if (nextChores <= sinceBoot) {
                if (arm(chores, sinceBoot + kChores)) nextChores = sinceBoot + kChores;
                else why = "the timer cannot be set";
            }
            if (why.empty() && held && !startAutosuspend()) why = "no suspend service";
        }
        const bool want = !why.empty();
        if (want != held && wakeLock(want)) held = want;
        if (why != last) {
            ALOGI("%s%s", want ? "awake: " : "may sleep", why.c_str());
            last = why;
        }
    }
}
