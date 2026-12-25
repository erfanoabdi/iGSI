// igsi-power: what system_server tells the power HAL, for a phone that runs iOS without it.
// Only android.hardware.power is used (AIDL: the vendors this image runs on have no other);
// nothing here knows the vendor.
//
//   igsi-power [--boost] [--hint] [--load-up] [--mode N]... [--proc NAME]... [--active SECONDS]
//
// Always sets the INTERACTIVE mode, as PowerManagerService does. The rest applies while the
// screen is being touched and a while after it (--hold, 3 s), and then for as long as gpuhost
// goes on drawing (a fling, an app opening), at most --cap (5 s) after the last touch:
//   --boost    the INTERACTION and DISPLAY_UPDATE_IMMINENT boosts, repeated
//   --hint     an ADPF session for gpuhost's and iOS's UI threads, reporting late frames
//   --load-up  the session's CPU_LOAD_UP and GPU_LOAD_UP hints (needs --hint)
//   --mode N   holds the Mode numbered N (Mode.aidl)
//   --uclamp N the scheduler's own request, on any vendor: N of 1024 as the least utilisation
//              of gpuhost's, the compositor's and iOS's foreground threads, so that their CPUs
//              are fast from the first frame
// --active SECONDS counts as touched for that long and then exits: for measurements.
#include <aidl/android/hardware/power/IPower.h>
#include <android/binder_manager.h>
#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/sched.h>
#include <linux/sched/types.h>
#include <poll.h>
#include <signal.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>
#include <vector>

using aidl::android::hardware::power::Boost;
using aidl::android::hardware::power::IPower;
using aidl::android::hardware::power::IPowerHintSession;
using aidl::android::hardware::power::Mode;
using aidl::android::hardware::power::SessionHint;
using aidl::android::hardware::power::WorkDuration;

static volatile sig_atomic_t gStop;

static int64_t now_ns() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000000LL + t.tv_nsec;
}

static void check(const char* what, const ndk::ScopedAStatus& s) {
    if (!s.isOk()) fprintf(stderr, "%s: %s\n", what, s.getDescription().c_str());
}

// The phone's power HAL.
struct Power {
    std::shared_ptr<IPower> aidl;

    // False if the vendor has none: a service that is not declared would be waited for forever.
    bool open() {
        const std::string name = std::string(IPower::descriptor) + "/default";
        if (!AServiceManager_isDeclared(name.c_str())) return false;
        aidl = IPower::fromBinder(ndk::SpAIBinder(AServiceManager_waitForService(name.c_str())));
        return aidl != nullptr;
    }

    void setMode(const char* what, Mode mode, bool on) {
        check(what, aidl->setMode(mode, on));
    }

    void setBoost(const char* what, Boost boost, int ms) {
        check(what, aidl->setBoost(boost, ms));
    }
};

// The touchscreens, input devices that report multitouch positions, and mice.
static std::vector<pollfd> touchscreens() {
    std::vector<pollfd> fds;
    DIR* dir = opendir("/dev/input");
    if (!dir) return fds;
    while (dirent* e = readdir(dir)) {
        std::string path = std::string("/dev/input/") + e->d_name;
        int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        unsigned long abs[(ABS_MAX / (8 * sizeof(long))) + 1] = {};
        unsigned long rel[(REL_MAX / (8 * sizeof(long))) + 1] = {};
        const int bits = 8 * sizeof(long);
        ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(abs)), abs);
        ioctl(fd, EVIOCGBIT(EV_REL, sizeof(rel)), rel);
        if (((abs[ABS_MT_POSITION_X / bits] >> (ABS_MT_POSITION_X % bits)) & 1) ||
            ((rel[REL_X / bits] >> (REL_X % bits)) & 1)) {
            fds.push_back({fd, POLLIN, 0});
        } else {
            close(fd);
        }
    }
    closedir(dir);
    return fds;
}

static std::string comm(const std::string& proc) {
    char name[32] = {};
    FILE* f = fopen((proc + "/comm").c_str(), "re");
    if (!f) return "";
    if (fgets(name, sizeof(name), f)) name[strcspn(name, "\n")] = 0;
    fclose(f);
    return name;
}

// Every thread of the processes with these names, and the first one's process and user.
static std::vector<int32_t> threads(const std::vector<std::string>& names, int32_t* tgid,
                                    int32_t* uid) {
    std::vector<int32_t> tids;
    DIR* dir = opendir("/proc");
    if (!dir) return tids;
    while (dirent* e = readdir(dir)) {
        if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
        std::string proc = std::string("/proc/") + e->d_name;
        if (std::find(names.begin(), names.end(), comm(proc)) == names.end()) continue;
        struct stat st;
        if (stat(proc.c_str(), &st) != 0) continue;
        if (tids.empty()) {
            *tgid = atoi(e->d_name);
            *uid = st.st_uid;
        }
        DIR* task = opendir((proc + "/task").c_str());
        if (!task) continue;
        while (dirent* t = readdir(task)) {
            if (t->d_name[0] != '.') tids.push_back(atoi(t->d_name));
        }
        closedir(task);
    }
    closedir(dir);
    return tids;
}

static std::vector<int32_t> tasks(const std::string& proc) {
    std::vector<int32_t> tids;
    DIR* dir = opendir((proc + "/task").c_str());
    if (!dir) return tids;
    while (dirent* t = readdir(dir)) {
        if (t->d_name[0] != '.') tids.push_back(atoi(t->d_name));
    }
    closedir(dir);
    return tids;
}

// gpuhost's and the compositor's every thread, and iOS's processes', which run as the named
// ones' user: with `all`, every thread of them, else the foreground ones' main threads.
static std::vector<int32_t> drawing(const std::vector<std::string>& names, bool all) {
    std::vector<int32_t> tids, others;
    uid_t guest = 0;
    DIR* dir = opendir("/proc");
    if (!dir) return tids;
    while (dirent* e = readdir(dir)) {
        if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
        std::string proc = std::string("/proc/") + e->d_name;
        struct stat st;
        if (stat(proc.c_str(), &st) != 0) continue;
        if (std::find(names.begin(), names.end(), comm(proc)) != names.end()) {
            if (st.st_uid) guest = st.st_uid;
            std::vector<int32_t> part = tasks(proc);
            tids.insert(tids.end(), part.begin(), part.end());
        } else if (st.st_uid) {
            others.push_back(atoi(e->d_name));
        }
    }
    closedir(dir);
    for (int32_t pid : others) {
        const std::string proc = "/proc/" + std::to_string(pid);
        struct stat st;
        if (!guest || stat(proc.c_str(), &st) != 0 || st.st_uid != guest) continue;
        if (all) {
            std::vector<int32_t> part = tasks(proc);
            tids.insert(tids.end(), part.begin(), part.end());
            continue;
        }
        errno = 0;
        if (getpriority(PRIO_PROCESS, pid) <= 0 && errno == 0) tids.push_back(pid);
    }
    return tids;
}

// The CPU time a process has used, in clock ticks; 0 if it is gone.
static int64_t cpuTicks(int32_t pid) {
    char line[512] = {};
    FILE* f = fopen(("/proc/" + std::to_string(pid) + "/stat").c_str(), "re");
    if (!f) return 0;
    const char* end = fgets(line, sizeof(line), f) ? strrchr(line, ')') : nullptr;
    fclose(f);
    long long user = 0, system = 0;
    if (!end || sscanf(end + 1, " %*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lld %lld", &user,
                       &system) != 2) {
        return 0;
    }
    return user + system;
}

// Whether gpuhost is drawing: it used a fifth of a CPU or more over the last quarter second.
// Frames cost it CPU time on every vendor's driver; an idle screen's do not add up to that.
struct Drawing {
    int32_t pid = 0;
    int64_t at = 0, ticks = 0;
    bool busy = false;

    void start(int64_t now) {
        int32_t uid = 0;
        pid = 0;
        threads({"gpuhost"}, &pid, &uid);
        at = now;
        ticks = cpuTicks(pid);
        busy = false;
    }

    // True each quarter second, when `busy` has a new answer.
    bool sample(int64_t now) {
        if (now - at < 250000000LL) return false;
        const int64_t used = cpuTicks(pid);
        busy = (used - ticks) * 1000000000LL / sysconf(_SC_CLK_TCK) >= (now - at) / 5;
        at = now;
        ticks = used;
        return true;
    }
};

// The least utilisation the scheduler is to count a thread with; -1: the default again.
static void uclamp(const std::vector<int32_t>& tids, int min) {
    sched_attr attr = {};
    attr.size = sizeof(attr);
    attr.sched_flags = SCHED_FLAG_KEEP_POLICY | SCHED_FLAG_KEEP_PARAMS | SCHED_FLAG_UTIL_CLAMP_MIN;
    attr.sched_util_min = min;
    for (int32_t tid : tids) syscall(__NR_sched_setattr, tid, &attr, 0);
}

int main(int argc, char** argv) {
    bool boost = false, hint = false, loadUp = false;
    double forced = 0;
    int64_t hold = 3000000000LL, cap = 5000000000LL;
    int clamp = 0;
    std::vector<Mode> modes;
    std::vector<std::string> names = {"gpuhost", "backboardd", "SpringBoard"};
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        const char* v = i + 1 < argc ? argv[i + 1] : "";
        if (a == "--boost") boost = true;
        else if (a == "--hint") hint = true;
        else if (a == "--load-up") loadUp = true;
        else if (a == "--mode") modes.push_back(static_cast<Mode>(atoi(v))), i++;
        else if (a == "--proc") names.push_back(v), i++;
        else if (a == "--hold") hold = atoi(v) * 1000000LL, i++;
        else if (a == "--cap") cap = atoi(v) * 1000000LL, i++;
        else if (a == "--uclamp") clamp = atoi(v), i++;
        else if (a == "--active") forced = atof(v), i++;
        else return fprintf(stderr, "unknown option %s\n", argv[i]), 2;
    }

    Power power;
    if (!power.open()) {
        fprintf(stderr, "no power HAL\n");
        if (forced) return 1;
        for (;;) pause();  // not to be started again and again
    }
    power.setMode("INTERACTIVE", Mode::INTERACTIVE, true);

    signal(SIGINT, [](int) { gStop = 1; });
    signal(SIGTERM, [](int) { gStop = 1; });
    signal(SIGHUP, [](int) { gStop = 1; });

    // Ask for half the fastest rate the HAL wants to hear about, and report missing it
    // by half: the way to say "go faster" that every HAL with sessions understands.
    int64_t rate = 0;
    const bool sessions = hint && power.aidl->getHintSessionPreferredRate(&rate).isOk();
    const int64_t target = 8000000;

    // They come and go (a monitor's touchscreen, a mouse): the last one polled says when.
    const int devices = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    inotify_add_watch(devices, "/dev/input", IN_CREATE | IN_DELETE);
    std::vector<pollfd> touch = touchscreens();
    touch.push_back({devices, POLLIN, 0});
    std::vector<std::shared_ptr<IPowerHintSession>> running;
    std::set<int32_t> clamped;
    Drawing gpu;
    // A run that was killed left its floor behind.
    if (clamp > 0) uclamp(drawing(names, true), -1);
    const int64_t started = now_ns();
    int64_t touched = 0;
    bool active = false;
    int reports = 0, failed = 0;
    while (!gStop && !(forced && now_ns() - started > forced * 1e9)) {
        poll(touch.data(), touch.size(), active || forced ? 16 : -1);
        bool changed = false;
        for (pollfd& p : touch) {
            if (p.fd == devices) {
                char events[4096];
                while (read(p.fd, events, sizeof(events)) > 0) changed = true;
                continue;
            }
            input_event ev[64];
            while (read(p.fd, ev, sizeof(ev)) > 0) touched = now_ns();
            // One that went would make every poll return at once.
            if (p.revents & (POLLERR | POLLHUP | POLLNVAL)) changed = true;
        }
        if (changed) {
            for (const pollfd& p : touch) {
                if (p.fd != devices) close(p.fd);
            }
            touch = touchscreens();
            touch.push_back({devices, POLLIN, 0});
        }
        const bool was = active;
        const int64_t now = now_ns();
        const bool sampled = was && gpu.sample(now);
        active = forced || (touched && (now - touched < hold ||
                                        (was && gpu.busy && now - touched < cap)));
        if (active && !was) gpu.start(now);
        if (active != was) {
            for (Mode m : modes) power.setMode("mode", m, active);
        }
        if (active && !was && sessions) {
            // A session is one process's threads.
            for (const std::string& name : names) {
                int32_t tgid = 0, uid = 0;
                std::vector<int32_t> tids = threads({name}, &tgid, &uid);
                // HALs bound a session's threads (to 31 here): as many sessions as it takes.
                for (size_t i = 0; i < tids.size(); i += 31) {
                    std::vector<int32_t> part(tids.begin() + i,
                                              tids.begin() + std::min(i + 31, tids.size()));
                    std::shared_ptr<IPowerHintSession> session;
                    check("createHintSession",
                          power.aidl->createHintSession(tgid, uid, part, target, &session));
                    if (!session) break;
                    if (loadUp) {
                        check("CPU_LOAD_UP", session->sendHint(SessionHint::CPU_LOAD_UP));
                        check("GPU_LOAD_UP", session->sendHint(SessionHint::GPU_LOAD_UP));
                    }
                    running.push_back(session);
                }
            }
        }
        // Again while it lasts: an app that is opening starts after the touch.
        if (active && (!was || sampled) && clamp > 0) {
            std::vector<int32_t> fresh;
            for (int32_t tid : drawing(names, false)) {
                if (clamped.insert(tid).second) fresh.push_back(tid);
            }
            uclamp(fresh, clamp);
        }
        if (!active && was && clamp > 0) {
            // Threads and processes started meanwhile took the floor over from their parents:
            // all of them, not only the ones it was set on.
            uclamp(drawing(names, true), -1);
            clamped.clear();
        }
        if (active && boost) {
            power.setBoost("INTERACTION", Boost::INTERACTION, 200);
            power.setBoost("DISPLAY_UPDATE_IMMINENT", Boost::DISPLAY_UPDATE_IMMINENT, 0);
        }
        for (auto& session : active ? running : std::vector<std::shared_ptr<IPowerHintSession>>{}) {
            WorkDuration d;
            d.timeStampNanos = now_ns();
            d.durationNanos = target * 3 / 2;
            reports++;
            if (!session->reportActualWorkDuration({d}).isOk()) failed++;
        }
        if (!active) {
            for (auto& session : running) session->close();
            running.clear();
        }
    }
    for (auto& session : running) session->close();
    if (clamp > 0) uclamp(drawing(names, true), -1);
    for (Mode m : modes) power.setMode("mode", m, false);
    fprintf(stderr, "preferred rate %lld ns, %d reports, %d failed\n",
            static_cast<long long>(rate), reports, failed);
    return 0;
}
