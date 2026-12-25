// igsi-power: what system_server tells the power HAL, for a phone that runs iOS without it.
// Only android.hardware.power is used (AIDL, else HIDL 1.0-1.3 through AOSP's libpowermanager);
// nothing here knows the vendor.
//
//   igsi-power [--boost] [--hint] [--load-up] [--mode N]... [--proc NAME]... [--active SECONDS]
//
// Always sets the INTERACTIVE mode, as PowerManagerService does. The rest applies while the
// screen is being touched and a second after it:
//   --boost    the INTERACTION and DISPLAY_UPDATE_IMMINENT boosts, repeated
//   --hint     an ADPF session for gpuhost's and iOS's UI threads, reporting late frames
//   --load-up  the session's CPU_LOAD_UP and GPU_LOAD_UP hints (needs --hint)
//   --mode N   holds the Mode numbered N (Mode.aidl)
// A HIDL HAL takes INTERACTIVE, INTERACTION and a few modes (LAUNCH, SUSTAINED_PERFORMANCE,
// EXPENSIVE_RENDERING...); what it has no hint for is not sent, and it has no sessions.
// --active SECONDS counts as touched for that long and then exits: for measurements.
#include <aidl/android/hardware/power/IPower.h>
#include <android/binder_manager.h>
#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <powermanager/PowerHalController.h>
#include <powermanager/PowerHalLoader.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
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
    std::unique_ptr<android::power::PowerHalController> hidl;

    // False if the vendor has none: a service that is not declared would be waited for forever.
    bool open() {
        const std::string name = std::string(IPower::descriptor) + "/default";
        if (AServiceManager_isDeclared(name.c_str())) {
            aidl = IPower::fromBinder(
                    ndk::SpAIBinder(AServiceManager_waitForService(name.c_str())));
            return aidl != nullptr;
        }
        if (android::power::PowerHalLoader::loadHidlV1_0() == nullptr) return false;
        hidl = std::make_unique<android::power::PowerHalController>();
        return true;
    }

    void setMode(const char* what, Mode mode, bool on) {
        if (aidl) check(what, aidl->setMode(mode, on));
        else hidl->setMode(mode, on);  // logs its failures, and finds a HAL that died again
    }

    void setBoost(const char* what, Boost boost, int ms) {
        if (aidl) check(what, aidl->setBoost(boost, ms));
        else hidl->setBoost(boost, ms);
    }
};

// The touchscreens: input devices that report multitouch positions.
static std::vector<pollfd> touchscreens() {
    std::vector<pollfd> fds;
    DIR* dir = opendir("/dev/input");
    if (!dir) return fds;
    while (dirent* e = readdir(dir)) {
        std::string path = std::string("/dev/input/") + e->d_name;
        int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        unsigned long abs[(ABS_MAX / (8 * sizeof(long))) + 1] = {};
        const int bits = 8 * sizeof(long);
        if (ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(abs)), abs) > 0 &&
            (abs[ABS_MT_POSITION_X / bits] >> (ABS_MT_POSITION_X % bits)) & 1) {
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

int main(int argc, char** argv) {
    bool boost = false, hint = false, loadUp = false;
    double forced = 0;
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
    // twice over: the way to say "go faster" that every HAL with sessions understands.
    int64_t rate = 0;
    const bool sessions = hint && power.aidl && power.aidl->getHintSessionPreferredRate(&rate).isOk();
    const int64_t target = 8000000;

    std::vector<pollfd> touch = touchscreens();
    std::vector<std::shared_ptr<IPowerHintSession>> running;
    const int64_t started = now_ns();
    int64_t touched = 0;
    bool active = false;
    int reports = 0, failed = 0;
    while (!gStop && !(forced && now_ns() - started > forced * 1e9)) {
        poll(touch.data(), touch.size(), active || forced ? 16 : -1);
        for (pollfd& p : touch) {
            input_event ev[64];
            while (read(p.fd, ev, sizeof(ev)) > 0) touched = now_ns();
        }
        const bool was = active;
        active = forced || (touched && now_ns() - touched < 1000000000LL);
        if (active != was) {
            for (Mode m : modes) power.setMode("mode", m, active);
        }
        if (active && !was && sessions) {
            int32_t tgid = 0, uid = 0;
            std::vector<int32_t> tids = threads(names, &tgid, &uid);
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
            fprintf(stderr, "%zu hint sessions of %zu threads\n", running.size(), tids.size());
        }
        if (active && boost) {
            power.setBoost("INTERACTION", Boost::INTERACTION, 200);
            power.setBoost("DISPLAY_UPDATE_IMMINENT", Boost::DISPLAY_UPDATE_IMMINENT, 0);
        }
        for (auto& session : active ? running : std::vector<std::shared_ptr<IPowerHintSession>>{}) {
            WorkDuration d;
            d.timeStampNanos = now_ns();
            d.durationNanos = 2 * target;
            reports++;
            if (!session->reportActualWorkDuration({d}).isOk()) failed++;
        }
        if (!active) {
            for (auto& session : running) session->close();
            running.clear();
        }
    }
    for (auto& session : running) session->close();
    for (Mode m : modes) power.setMode("mode", m, false);
    fprintf(stderr, "preferred rate %lld ns, %d reports, %d failed\n",
            static_cast<long long>(rate), reports, failed);
    return 0;
}
