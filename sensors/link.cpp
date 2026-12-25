// SPDX-License-Identifier: GPL-3.0-or-later
// Derived from iDroid's MotionSensors.java, AmbientLight.java and MotionLink.java
// (https://github.com/tiann/idroid); changed 2026-12: in C++, on the NDK's sensor interface.
//
// The sensors come from Android's sensor service (main.cpp). Each of iOS's sensors has an event
// queue of its own, so that each has its own rate. One more serves iOS's Compass app, which
// iDroid's library in it reads through ikernel from an abstract socket ("idroid.motion.UID").

#define LOG_TAG "igsi-sensors"

#include "sensors.h"

#include <android/binder_ibinder.h>
#include <android/binder_manager.h>
#include <android/looper.h>
#include <android/sensor.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <log/log.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <initializer_list>
#include <mutex>
#include <string>
#include <thread>

#include "motion.h"
#include "watch.h"

namespace igsi::sensors {
namespace {

using namespace igsi::motion;

// hostlink.h's sensors, and the Compass app's.
// (8, proximity, is added by patches/idroid/proximity.patch: an unpatched ikernel never asks.)
// The last is ours: what tells of a move while the CPU sleeps (watch.h).
enum { kAccel = 1, kGyro, kMag, kMotion, kOrientation, kLight, kCompass, kProximity, kSnapshot,
       kTrigger, kStreams };
constexpr int kWake = 100, kAccept = 101;  // looper idents beside the streams' own
constexpr int kFastestUs = 5000;           // faster needs a permission; iOS asks 10000 at most
constexpr int kSnapshotUs = 20000;
constexpr int64_t kSnapshotHoldMs = 3000;  // the Compass app gone: its sensors off after this
constexpr uid_t kKernelUid = 2900;         // ikernel's user (init.igsi.rc)

constexpr uint32_t magic(const char (&s)[5]) {
    return uint32_t(s[0]) | uint32_t(s[1]) << 8 | uint32_t(s[2]) << 16 | uint32_t(s[3]) << 24;
}
struct TimeRecord {
    uint32_t magic, low, high, zero[2];
};
struct SampleRecord {
    uint32_t magic, sensor;
    float v[3];
};
struct MotionRecord {
    uint32_t magic;
    float v[10];  // attitude, rotation rate, user acceleration
    uint32_t zero;
};
struct CompassRecord {
    uint32_t magic;
    float v[18];  // attitude, rate, acceleration, field, bias, heading, its accuracy
    uint32_t flags;
};
static_assert(sizeof(TimeRecord) == 20 && sizeof(SampleRecord) == 20);
static_assert(sizeof(MotionRecord) == 48 && sizeof(CompassRecord) == 80);

// The Compass app's sample (iDroid's guest/panel/Motion.h).
struct Snapshot {
    uint32_t valid;
    int32_t accuracy;
    uint64_t readTime, time[6];
    float values[15];  // acceleration, rate, field, gravity, linear: Android's own units
    float q[4], heading, headingError;
};
static_assert(sizeof(Snapshot) == 152);

std::mutex gLock;
uint32_t gWanted[kSnapshot];  // by sensor, microseconds; guarded by gLock, as the next
bool gScreen = true;
bool gAlwaysOn = false;
int gWake = -1;
std::atomic<bool> gServiceDied;
Send gSend;
int gRotation;

// ---- the thread's own ----

ASensorManager* gManager;
ALooper* gLooper;

struct Stream {
    ASensorEventQueue* queue = nullptr;
    const ASensor* on[6] = {};
    int count = 0;
    uint32_t us = 0;  // what it is on at; 0: off
};
Stream gStreams[kStreams];

// The latest of what a fused sample is made from. `at` is 0 until there is one.
struct Value {
    float v[6] = {};
    int64_t at = 0;
    int status = -1;
    void set(const ASensorEvent& e) {
        memcpy(v, e.data, sizeof v);
        at = e.timestamp;
    }
    bool fresh(int64_t now) const { return at && llabs(now - at) < 500'000'000; }
};
Value gRate, gAcceleration;                           // device motion
Value gCompassRate, gCompassAccel, gCompassField, gCompassCalibrated;
int gHeld;                                            // the orientation sent last
bool gFirstAttitude;
bool gNear;                                           // what proximity said last
Snapshot gSnapshot;
bool gSnapshotNorth;
int64_t gSnapshotUntil;                               // ms; 0: nobody reads it
bool gWatching;                                       // for a move, for StandBy
int64_t gWindowUntil;                                 // ms; 0: no accelerometer for it
watch::Trigger gTrigger = watch::kNone;               // while watching
float gGravity[3];                                    // what the batched accelerometer saw

int64_t clockNs(clockid_t clock) {
    timespec t;
    clock_gettime(clock, &t);
    return t.tv_sec * 1000000000LL + t.tv_nsec;
}

const ASensor* sensor(std::initializer_list<int> types) {
    for (int type : types) {
        if (const ASensor* s = ASensorManager_getDefaultSensor(gManager, type)) return s;
    }
    return nullptr;
}

const ASensor* gyroRaw() {
    return sensor({ASENSOR_TYPE_GYROSCOPE_UNCALIBRATED, ASENSOR_TYPE_GYROSCOPE});
}
const ASensor* magRaw() {
    return sensor({ASENSOR_TYPE_MAGNETIC_FIELD_UNCALIBRATED, ASENSOR_TYPE_MAGNETIC_FIELD});
}

void enable(int index, const ASensor* s, uint32_t us, int64_t latencyUs = 0) {
    Stream& stream = gStreams[index];
    if (!s) return;
    for (int i = 0; i < stream.count; i++) {
        if (stream.on[i] == s) return;
    }
    const int rate = std::max<int>({static_cast<int>(us), kFastestUs, ASensor_getMinDelay(s)});
    const int err = ASensorEventQueue_registerSensor(stream.queue, s, rate, latencyUs);
    if (err) {
        ALOGW("%s: cannot enable: %d", ASensor_getName(s), err);
        return;
    }
    stream.on[stream.count++] = s;
}

// A record after the time it happened: events are stamped on CLOCK_BOOTTIME, the link takes
// CLOCK_MONOTONIC, which stops while the device sleeps.
template <typename R>
void send(int64_t boottime, const R& record) {
    const uint64_t at = boottime - (clockNs(CLOCK_BOOTTIME) - clockNs(CLOCK_MONOTONIC));
    struct __attribute__((packed)) {
        TimeRecord time;
        R record;
    } out = {{magic("IDTM"), uint32_t(at), uint32_t(at >> 32), {}}, record};
    gSend(&out, sizeof out);
}

void sample(int64_t at, uint32_t id, float x, float y, float z) {
    send(at, SampleRecord{magic("IDSN"), id, {x, y, z}});
}

const ASensor* waking(int type) {
    const ASensor* s = ASensorManager_getDefaultSensorEx(gManager, type, true);
    return s && ASensor_isWakeUpSensor(s) ? s : nullptr;
}

// A kernel wake lock that ends by itself (/sys/power/wake_lock).
void stayAwake(const char* name, int ms) {
    char line[64];
    const int n = snprintf(line, sizeof line, "%s %lld", name, ms * 1000000LL);
    const int fd = open("/sys/power/wake_lock", O_WRONLY | O_CLOEXEC);
    if (fd < 0 || write(fd, line, n) != n) ALOGW("wake lock: %s", strerror(errno));
    if (fd >= 0) close(fd);
}

// On a charger or USB, as healthd reads it.
bool externalPower() {
    DIR* dir = opendir("/sys/class/power_supply");
    if (!dir) return false;
    bool found = false;
    while (dirent* e = readdir(dir)) {
        if (e->d_name[0] == '.') continue;
        const std::string supply = std::string("/sys/class/power_supply/") + e->d_name;
        auto first = [&](const char* name) {
            char c = 0;
            const int fd = open((supply + name).c_str(), O_RDONLY | O_CLOEXEC);
            if (fd >= 0) {
                if (read(fd, &c, 1) != 1) c = 0;
                close(fd);
            }
            return c;
        };
        found |= first("/type") != 'B' && first("/online") == '1';  // not the Battery
    }
    closedir(dir);
    return found;
}

// Turns a stream's sensors on at `us`, or all off with 0.
void apply(int index, uint32_t us) {
    Stream& stream = gStreams[index];
    if (stream.us == us) return;
    for (int i = 0; i < stream.count; i++) ASensorEventQueue_disableSensor(stream.queue, stream.on[i]);
    stream.count = 0;
    stream.us = us;
    if (index == kMotion) gRate = gAcceleration = {}, gFirstAttitude = true;
    if (index == kCompass) gCompassRate = gCompassAccel = gCompassField = gCompassCalibrated = {};
    if (index == kOrientation) gHeld = 0;
    // Off while something was near: iOS must not be left believing it.
    if (index == kProximity && !us && gNear) {
        gNear = false;
        sample(clockNs(CLOCK_BOOTTIME), kProximity, 0, 0, 0);
    }
    if (index == kSnapshot) gSnapshot = {}, gSnapshot.heading = gSnapshot.headingError = -1;
    if (!us) return;
    if (!stream.queue) {
        stream.queue = ASensorManager_createEventQueue(gManager, gLooper, index, nullptr, nullptr);
        if (!stream.queue) {
            ALOGE("no event queue");
            stream.us = 0;
            return;
        }
    }
    switch (index) {
        case kAccel:
            enable(index, sensor({ASENSOR_TYPE_ACCELEROMETER}), us);
            break;
        case kGyro:
            enable(index, gyroRaw(), us);
            break;
        case kMag:
            enable(index, magRaw(), us);
            break;
        case kMotion: {
            const ASensor* attitude = sensor({ASENSOR_TYPE_GAME_ROTATION_VECTOR});
            if (!attitude) break;
            // ikernel holds a sample good for 250 ms: never slower than 10 Hz.
            const uint32_t at = std::min(us, 100000u);
            enable(index, attitude, at);
            enable(index, sensor({ASENSOR_TYPE_GYROSCOPE}), at);
            enable(index, sensor({ASENSOR_TYPE_LINEAR_ACCELERATION}), at);
            break;
        }
        case kOrientation:
            enable(index, sensor({ASENSOR_TYPE_ACCELEROMETER}), std::max(us, 200000u));
            break;
        case kLight:
            enable(index, sensor({ASENSOR_TYPE_LIGHT}), std::max(us, 50000u));
            break;
        case kProximity:
            enable(index, sensor({ASENSOR_TYPE_PROXIMITY}), us);
            break;
        case kCompass: {
            const ASensor* attitude = sensor(
                    {ASENSOR_TYPE_ROTATION_VECTOR, ASENSOR_TYPE_GEOMAGNETIC_ROTATION_VECTOR});
            if (!attitude || !magRaw()) break;
            enable(index, attitude, us);
            enable(index, magRaw(), us);
            enable(index, sensor({ASENSOR_TYPE_MAGNETIC_FIELD}), us);  // for its accuracy
            enable(index, sensor({ASENSOR_TYPE_GYROSCOPE}), us);
            enable(index, sensor({ASENSOR_TYPE_LINEAR_ACCELERATION}), us);
            break;
        }
        case kTrigger:
            if (gTrigger == watch::kDetector) {
                for (int type : {watch::kTiltDetector, watch::kDeviceOrientation}) {
                    enable(index, waking(type), us);
                }
            } else {
                gGravity[0] = gGravity[1] = gGravity[2] = 0;
                enable(index, waking(ASENSOR_TYPE_ACCELEROMETER), us, watch::kBatchLatencyUs);
            }
            break;
        case kSnapshot: {
            for (int type : {ASENSOR_TYPE_ACCELEROMETER, ASENSOR_TYPE_GYROSCOPE,
                             ASENSOR_TYPE_MAGNETIC_FIELD, ASENSOR_TYPE_GRAVITY,
                             ASENSOR_TYPE_LINEAR_ACCELERATION}) {
                enable(index, sensor({type}), us);
            }
            const ASensor* north = sensor({ASENSOR_TYPE_ROTATION_VECTOR});
            gSnapshotNorth = north != nullptr;
            enable(index, north ? north : sensor({ASENSOR_TYPE_GAME_ROTATION_VECTOR}), us);
            break;
        }
    }
}

// iOS gets the accelerometer for a while, to see whether the phone now stands on its side.
void openWindow() {
    gWindowUntil = clockNs(CLOCK_MONOTONIC) / 1000000 + watch::kWindowMs;
    stayAwake("igsi-standby", watch::kWindowMs + 1000);
}

// What iOS wants now, as far as the panel's state allows it.
void applyAll() {
    uint32_t wanted[kSnapshot];
    bool screen, alwaysOn;
    {
        std::lock_guard<std::mutex> hold(gLock);
        memcpy(wanted, gWanted, sizeof wanted);
        screen = gScreen;
        alwaysOn = gAlwaysOn;
    }
    // iOS wants the accelerometer with its screen off or Always-On only where StandBy may
    // come: on power (igsi-ambient). The CPU sleeps then, so a wake-up sensor watches.
    const bool watching = (!screen || alwaysOn) && wanted[kAccel] && externalPower();
    if (watching && !gWatching) {
        gTrigger = watch::trigger(waking(watch::kTiltDetector), waking(watch::kDeviceOrientation),
                                  waking(ASENSOR_TYPE_ACCELEROMETER));
        ALOGI("watching for StandBy: %s", gTrigger == watch::kDetector  ? "a wake-up detector"
                                          : gTrigger == watch::kBatched ? "a wake-up accelerometer"
                                                                        : "staying awake");
        openWindow();  // it may be standing already
    } else if (!watching) {
        gWindowUntil = 0;
    }
    gWatching = watching;
    // With nothing to wake the CPU, the window stays open.
    if (watching && gTrigger == watch::kNone) openWindow();
    apply(kTrigger, watching && gTrigger != watch::kNone ? watch::kBatchSampleUs : 0);
    // Proximity stays on with the panel off: iOS turns it off itself because something is near.
    for (int i = kAccel; i < kSnapshot; i++) {
        const bool on = i == kProximity || (screen && (!alwaysOn || i == kLight)) ||
                        (i == kAccel && gWindowUntil);
        apply(i, on ? wanted[i] : 0);
    }
    if (!screen || alwaysOn) gSnapshotUntil = 0;
    apply(kSnapshot, gSnapshotUntil ? kSnapshotUs : 0);
}

// An event of the trigger's: the lock first, as reading it lets go of the sensor service's.
void drainTrigger() {
    stayAwake("igsi-trigger", 1000);
    bool moved = false;
    ASensorEvent e;
    while (ASensorEventQueue_getEvents(gStreams[kTrigger].queue, &e, 1) > 0) {
        if (e.type == ASENSOR_TYPE_ACCELEROMETER) {
            moved |= watch::turned(gGravity, e.data);
        } else if (e.type == watch::kTiltDetector || e.type == watch::kDeviceOrientation) {
            moved = true;
        }
    }
    if (moved && gWatching) {
        openWindow();
        applyAll();
    }
}

void deviceMotion(const ASensorEvent& e) {
    if (e.type == ASENSOR_TYPE_GYROSCOPE) return gRate.set(e);
    if (e.type == ASENSOR_TYPE_LINEAR_ACCELERATION) return gAcceleration.set(e);
    // Some HALs give an exact identity first, before their fusion has started.
    if (gFirstAttitude) {
        gFirstAttitude = false;
        if (!e.data[0] && !e.data[1] && !e.data[2]) return;
    }
    MotionRecord r = {magic("IDDM"), {}, 0};
    remapQuaternion(gRotation, e.data, r.v);
    if (gRate.fresh(e.timestamp)) remap(gRotation, gRate.v, r.v + 4);
    if (gAcceleration.fresh(e.timestamp)) {
        // iOS's is in g, and the acceleration itself (Android's is the force).
        float a[3];
        for (int i = 0; i < 3; i++) a[i] = -gAcceleration.v[i] / kG;
        remap(gRotation, a, r.v + 7);
    }
    send(e.timestamp, r);
}

void compass(const ASensorEvent& e) {
    switch (e.type) {
        case ASENSOR_TYPE_GYROSCOPE:
            return gCompassRate.set(e);
        case ASENSOR_TYPE_LINEAR_ACCELERATION:
            return gCompassAccel.set(e);
        case ASENSOR_TYPE_MAGNETIC_FIELD_UNCALIBRATED:
            return gCompassField.set(e);  // the field, and its bias after it
        case ASENSOR_TYPE_MAGNETIC_FIELD:
            gCompassCalibrated.status = e.magnetic.status;
            // Without an uncalibrated sensor this is the field too, with no bias.
            if (magRaw() == sensor({ASENSOR_TYPE_MAGNETIC_FIELD})) {
                gCompassField.set(e);
                memset(gCompassField.v + 3, 0, 3 * sizeof(float));
            }
            return;
    }
    if (!gCompassField.fresh(e.timestamp)) return;
    float accuracy = 0;
    const int level = compassCalibration(gCompassCalibrated.status, e.data[4], &accuracy);
    if (!level) return;  // no heading worth telling
    CompassRecord r = {magic("IDCM"), {}, uint32_t(level)};
    float enu[4];
    remapQuaternion(gRotation, e.data, enu);
    enuToNwu(enu, r.v);
    if (gCompassRate.fresh(e.timestamp)) {
        remap(gRotation, gCompassRate.v, r.v + 4);
        r.flags |= 0x100;  // the gyro's sample is good
    }
    if (gCompassAccel.fresh(e.timestamp)) {
        float a[3];
        for (int i = 0; i < 3; i++) a[i] = -gCompassAccel.v[i] / kG;
        remap(gRotation, a, r.v + 7);
    }
    remap(gRotation, gCompassField.v, r.v + 10);
    remap(gRotation, gCompassField.v + 3, r.v + 13);
    r.v[16] = heading(enu);
    r.v[17] = accuracy;
    send(e.timestamp, r);
}

void snapshot(const ASensorEvent& e) {
    int i;
    switch (e.type) {
        case ASENSOR_TYPE_ACCELEROMETER: i = 0; break;
        case ASENSOR_TYPE_GYROSCOPE: i = 1; break;
        case ASENSOR_TYPE_MAGNETIC_FIELD:
            i = 2;
            gSnapshot.accuracy = e.magnetic.status;
            break;
        case ASENSOR_TYPE_GRAVITY: i = 3; break;
        case ASENSOR_TYPE_LINEAR_ACCELERATION: i = 4; break;
        default:
            i = 5;
            remapQuaternion(gRotation, e.data, gSnapshot.q);
            gSnapshot.headingError = gSnapshotNorth && e.data[4] >= 0
                                             ? e.data[4] * 180 / static_cast<float>(M_PI)
                                             : -1;
            break;
    }
    if (i < 5) remap(gRotation, e.data, gSnapshot.values + 3 * i);
    gSnapshot.time[i] = e.timestamp;
}

void event(int index, const ASensorEvent& e) {
    float v[3];
    remap(gRotation, e.data, v);
    switch (index) {
        case kAccel:  // m/s^2 holding the device up; iOS's is in g, the other way round
            return sample(e.timestamp, kAccel, -v[0] / kG, -v[1] / kG, -v[2] / kG);
        case kGyro:
        case kMag:
            return sample(e.timestamp, index, v[0], v[1], v[2]);
        case kMotion:
            return deviceMotion(e);
        case kOrientation: {
            const int now = orientation(v, gHeld);
            if (now != gHeld) {
                ALOGI("held as %d (%.1f %.1f %.1f)", now, v[0], v[1], v[2]);
                sample(e.timestamp, kOrientation, now, 0, 0);
            }
            gHeld = now;
            return;
        }
        case kLight:
            lightXyz(std::max(0.f, e.light), v);
            return sample(e.timestamp, kLight, v[0], v[1], v[2]);
        case kCompass:
            return compass(e);
        case kProximity:
            gNear = proximityNear(e.distance, ASensor_getResolution(gStreams[index].on[0]));
            return sample(e.timestamp, kProximity, gNear, 0, 0);
        case kSnapshot:
            return snapshot(e);
    }
}

// The Compass app's socket. ikernel takes only its own user's, judged by who listens: this
// thread is that user meanwhile (the bare system call changes one thread's credentials).
int listenSnapshot() {
    sockaddr_un a{};
    a.sun_family = AF_UNIX;
    const int len = snprintf(a.sun_path + 1, sizeof a.sun_path - 1, "idroid.motion.%u", kKernelUid);
    const uid_t self = geteuid();
    if (syscall(SYS_setresuid, -1, kKernelUid, -1) != 0) return -1;
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    const bool ok = fd >= 0 &&
                    bind(fd, reinterpret_cast<sockaddr*>(&a),
                         offsetof(sockaddr_un, sun_path) + 1 + len) == 0 &&
                    listen(fd, 4) == 0;
    if (syscall(SYS_setresuid, -1, self, -1) != 0) _exit(1);  // init starts us again
    if (ok) return fd;
    ALOGW("compass socket: %s", strerror(errno));
    if (fd >= 0) close(fd);
    return -1;
}

void serveSnapshot(int server) {
    const int fd = accept4(server, nullptr, nullptr, SOCK_CLOEXEC);
    if (fd < 0) return;
    ucred peer{};
    socklen_t len = sizeof peer;
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &len) == 0 && peer.uid == kKernelUid) {
        gSnapshotUntil = clockNs(CLOCK_MONOTONIC) / 1000000 + kSnapshotHoldMs;
        applyAll();
        if (gSnapshotUntil) {  // not with the screen off
            Snapshot s = gSnapshot;
            s.readTime = clockNs(CLOCK_BOOTTIME);
            for (int i = 0; i < 6; i++) {
                if (s.time[i] && s.readTime - s.time[i] <= 1000000000) s.valid |= 1u << i;
            }
            s.heading = -1;
            if (gSnapshotNorth) {
                s.valid |= 1u << 6;
                if (s.time[5]) {  // where the top of the screen points, from north
                    const float x = s.q[0], y = s.q[1], z = s.q[2], w = s.q[3];
                    const float deg = atan2f(2 * (x * y - w * z), 1 - 2 * (x * x + z * z)) * 180 /
                                      static_cast<float>(M_PI);
                    s.heading = deg < 0 ? deg + 360 : deg;
                }
            }
            ::send(fd, &s, sizeof s, MSG_NOSIGNAL | MSG_DONTWAIT);
        }
    }
    close(fd);
}

void wake() {
    if (gWake >= 0) eventfd_write(gWake, 1);
}

// Waits for the sensor service, and is told if it dies.
void watchService() {
    static AIBinder_DeathRecipient* recipient = AIBinder_DeathRecipient_new([](void*) {
        gServiceDied = true;
        wake();
    });
    static AIBinder* service;
    if (service) AIBinder_decStrong(service);
    service = AServiceManager_waitForService("sensorservice");
    if (!service || AIBinder_linkToDeath(service, recipient, nullptr) != STATUS_OK) {
        sleep(1);  // died again already
        gServiceDied = true;
        wake();
    }
}

// The service died, and init starts it again: its queues went with it, so all are made anew.
// The screen goes on meanwhile.
void reconnect() {
    ALOGW("the sensor service died");
    for (Stream& stream : gStreams) {
        if (stream.queue) ASensorManager_destroyEventQueue(gManager, stream.queue);
        stream = {};
    }
    gWatching = false;  // the trigger is chosen and registered anew
    watchService();
}

void run() {
    gLooper = ALooper_prepare(ALOOPER_PREPARE_ALLOW_NON_CALLBACKS);
    watchService();
    gManager = ASensorManager_getInstanceForPackage("dev.igsi.sensors");
    ALooper_addFd(gLooper, gWake, kWake, ALOOPER_EVENT_INPUT, nullptr, nullptr);
    const int server = listenSnapshot();
    if (server >= 0) {
        ALooper_addFd(gLooper, server, kAccept, ALOOPER_EVENT_INPUT, nullptr, nullptr);
    }
    applyAll();
    for (;;) {
        int timeout = -1;
        bool expired = false;
        for (int64_t* until : {&gSnapshotUntil, &gWindowUntil}) {
            if (!*until) continue;
            int64_t left = *until - clockNs(CLOCK_MONOTONIC) / 1000000;
            // A window that is never to close is renewed, lock and all, half way.
            if (until == &gWindowUntil && gTrigger == watch::kNone) left -= watch::kWindowMs / 2;
            if (left <= 0) {
                *until = 0;
                expired = true;
            } else if (timeout < 0 || left < timeout) {
                timeout = static_cast<int>(left);
            }
        }
        if (expired) {
            applyAll();
            continue;
        }
        const int ident = ALooper_pollOnce(timeout, nullptr, nullptr, nullptr);
        if (ident == kWake) {
            eventfd_t n;
            eventfd_read(gWake, &n);
            if (gServiceDied.exchange(false)) reconnect();
            applyAll();
        } else if (ident == kAccept) {
            serveSnapshot(server);
        } else if (ident == kTrigger && gStreams[ident].queue) {
            drainTrigger();
        } else if (ident > 0 && ident < kStreams && gStreams[ident].queue) {
            ASensorEvent e;
            while (ASensorEventQueue_getEvents(gStreams[ident].queue, &e, 1) > 0) {
                if (gStreams[ident].us) event(ident, e);  // else: left over from before
            }
        }
    }
}

}  // namespace

void start(int width, int height, Send send) {
    gRotation = portraitRotation(width, height);
    gSend = send;
    gWake = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    std::thread(run).detach();
}

void rate(uint32_t id, uint32_t us) {
    if (id < kAccel || id >= kSnapshot) return;
    {
        std::lock_guard<std::mutex> hold(gLock);
        if (gWanted[id] == us) return;
        gWanted[id] = us;
    }
    ALOGI("iOS wants sensor %u every %u us", id, us);
    wake();
}

void screen(bool on) {
    {
        std::lock_guard<std::mutex> hold(gLock);
        if (gScreen == on) return;
        gScreen = on;
    }
    wake();
}

void alwaysOn(bool on) {
    {
        std::lock_guard<std::mutex> hold(gLock);
        if (gAlwaysOn == on) return;
        gAlwaysOn = on;
    }
    wake();
}

void closed() {
    {
        std::lock_guard<std::mutex> hold(gLock);
        memset(gWanted, 0, sizeof gWanted);
        gScreen = true;
        gAlwaysOn = false;
    }
    wake();
}

}  // namespace igsi::sensors
