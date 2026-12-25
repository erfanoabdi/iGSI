// SPDX-License-Identifier: GPL-3.0-or-later
// Derived from iDroid (https://github.com/tiann/idroid); changed 2026-12.
// The rules are iDroid v0.12.0's: Setup.java (CPU, kernel), SetupActivity.java (memory) and
// Gpu.java (the probe).
#define LOG_TAG "igsi-recovery"

#include "checks.h"

#include <fcntl.h>
#include <grp.h>
#include <signal.h>
#include <stdio.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

#include <filesystem>

#include <android-base/file.h>
#include <android-base/properties.h>
#include <android-base/strings.h>
#include <log/log.h>

namespace igsi {
namespace {

constexpr uid_t kIdroidUid = 2900;
constexpr gid_t kInetGid = 3003;

std::string read(const std::string& path) {
    std::string s;
    android::base::ReadFileToString(path, &s);
    return s;
}

bool kernelAtLeast(const std::string& release, int major, int minor) {
    int a = 0, b = 0;
    if (sscanf(release.c_str(), "%d.%d", &a, &b) != 2) return true;
    return a > major || (a == major && b >= minor);
}

long long firmwareBytes(const std::string& dir) {
    long long total = 0;
    std::error_code e;
    for (std::filesystem::directory_iterator i(dir + "/firmware", e), end; !e && i != end;
         i.increment(e)) {
        struct stat st;
        if (stat(i->path().c_str(), &st) == 0) total += st.st_blocks * 512LL;
    }
    return total;
}

}  // namespace

Firmware installedFirmware(const std::string& dir) {
    Firmware f;
    const std::string plist = read(dir + "/root/System/Library/CoreServices/SystemVersion.plist");
    auto value = [&](const std::string& key) -> std::string {
        size_t at = plist.find("<key>" + key + "</key>");
        if (at == std::string::npos) return "";
        at = plist.find("<string>", at);
        const size_t end = plist.find("</string>", at);
        if (at == std::string::npos || end == std::string::npos) return "";
        return plist.substr(at + 8, end - at - 8);
    };
    f.version = value("ProductVersion");
    f.build = value("ProductBuildVersion");
    return f;
}

long long availableFor(const std::string& data, const std::string& dir) {
    std::error_code e;
    const auto space = std::filesystem::space(data, e);
    return e ? 0 : static_cast<long long>(space.available) + firmwareBytes(dir);
}

std::vector<Check> phoneChecks(const std::string& data, const std::string& dir, long long needed) {
    std::vector<Check> checks;

    // The processor. LSE atomics are a must; the others are done in software.
    std::vector<std::string> have;
    for (const auto& line : android::base::Split(read("/proc/cpuinfo"), "\n")) {
        if (!android::base::StartsWith(line, "Features")) continue;
        have = android::base::Tokenize(line.substr(line.find(':') + 1), " \t");
        break;
    }
    auto has = [&](const char* feature) {
        for (const auto& f : have) {
            if (f == feature) return true;
        }
        return false;
    };
    std::string emulated;
    for (const char* f : {"lrcpc", "jscvt", "paca", "pacg", "sha3"}) {
        if (!has(f)) emulated += (emulated.empty() ? "" : ", ") + std::string(f);
    }
#if !defined(__aarch64__)
    checks.push_back({"Processor", "Not a 64-bit ARM processor", Level::kFail});
#else
    if (!have.empty() && !has("atomics")) {
        checks.push_back({"Processor", "No LSE atomics", Level::kFail});
    } else if (!have.empty() && !emulated.empty()) {
        checks.push_back({"Processor", "Slower: without " + emulated, Level::kWarn});
    } else {
        checks.push_back({"Processor", "Supported", Level::kOk});
    }
#endif

    // The kernel. With pointer authentication its keys must be controllable (5.13, or the
    // prctl backported); without, 4.19 will do.
    utsname u{};
    uname(&u);
    const std::string release = u.release, brief = release.substr(0, release.find('-'));
    bool kernel;
    const bool pauth = has("paca");
    if (!have.empty() && !pauth) {
        kernel = kernelAtLeast(release, 4, 19);
    } else {
        // No key is selected, so nothing changes.
        kernel = prctl(60 /* PR_PAC_SET_ENABLED_KEYS */, 0, 0, 0, 0) == 0 ||
                 (have.empty() && kernelAtLeast(release, 5, 13));
    }
    checks.push_back({"Kernel", kernel ? brief + " is supported"
                                       : pauth ? brief + " cannot turn off PAC keys"
                                               : brief + " is older than 4.19",
                      kernel ? Level::kOk : Level::kFail});

    // Memory, by the size it was sold as. Advice only.
    struct sysinfo si {};
    sysinfo(&si);
    const double gib = static_cast<double>(si.totalram) * si.mem_unit / (1 << 30);
    int sold = 2;
    for (int size : {3, 4, 6, 8, 12, 16, 18, 24, 32}) {
        if (gib > sold) sold = size;
    }
    checks.push_back({"Memory", std::to_string(sold) + " GB" +
                                        (sold >= 6 ? "" : ", less than iOS wants"),
                      sold >= 6 ? Level::kOk : Level::kWarn});

    // Storage, for an install.
    std::error_code e;
    const auto space = std::filesystem::space(data, e);
    if (!e) {
        char text[64];
        snprintf(text, sizeof(text), "%.0f GB free", space.available / 1e9);
        const bool installed = access((dir + "/root/sbin/launchd").c_str(), F_OK) == 0;
        // An unfinished install takes room that igsi-setup frees, and it checks again:
        // adding up its files here would take too long.
        const bool leftover = access((dir + "/root.new").c_str(), F_OK) == 0 ||
                              access((dir + "/root.old").c_str(), F_OK) == 0;
        const bool enough = installed || leftover ||
                            static_cast<long long>(space.available) + firmwareBytes(dir) >=
                                    needed;
        const std::string more = ", " + std::to_string(needed / 1000000000) + " GB needed";
        checks.push_back({"Storage", enough ? text : text + more,
                          enough ? Level::kOk : Level::kFail});
    }
    return checks;
}

namespace {

// What igsi-gpuhost --attempts says.
std::vector<std::string> attempts(const std::string& bin, const std::string& choice) {
    const std::string command = bin + "/../igsi-gpuhost --attempts '" +
                                (choice == "system" || choice == "turnip" || choice == "panvk"
                                         ? choice
                                         : "auto") +
                                "'";
    std::string said;
    if (FILE* p = popen(command.c_str(), "r")) {
        char buffer[256];
        while (fgets(buffer, sizeof(buffer), p)) said += buffer;
        pclose(p);
    }
    auto found = android::base::Tokenize(said, " \n");
    if (found.empty()) found.push_back("system");
    return found;
}

// What the runtime says the driver lacks, a line each; empty where it did not say.
std::string lacking(const std::string& said) {
    size_t at = said.find("below the runtime");
    if (at == std::string::npos) return "";
    at = said.find("it lacks ", at);
    if (at == std::string::npos) return "";
    at += 9;
    std::string line = said.substr(at, said.find('\n', at) - at);
    // The line goes on: "…); refused (rt-refused-no-device), the first of its kind".
    line = line.substr(0, line.find("); refused ("));
    std::string out;
    for (auto item : android::base::Split(line, ";")) {
        item = android::base::Trim(item);
        // VkPhysicalDeviceVulkan12Features.shaderOutputLayer: the member says it.
        const size_t dot = item.find("Features.");
        if (dot != std::string::npos) item = item.substr(dot + 9);
        if (!item.empty()) out += "\n• " + item;
    }
    return out;
}

// As Gpu.java's probe: the host is started on a socket of its own, and can draw if it comes to
// listen there. -1: it could not be run.
int probe(const std::string& work, const std::string& bin, const std::string& driver,
          std::string* said) {
    static int count = 0;
    const std::string program = bin + "/../igsi-gpuhost", log = work + "/gpu-probe-" + driver + ".log",
                      socket = "@igsi.gpu-probe." + std::to_string(getpid()) + "." +
                               std::to_string(++count);
    unlink(log.c_str());
    const pid_t pid = fork();
    if (pid == 0) {
        const gid_t groups[] = {kInetGid};
        if (setgroups(1, groups) != 0 || setgid(kIdroidUid) != 0 || setuid(kIdroidUid) != 0 ||
            chdir(work.c_str()) != 0) {
            _exit(126);
        }
        prctl(PR_SET_PDEATHSIG, SIGKILL);  // after setuid, which clears it
        const int fd = open(log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        dup2(fd, STDOUT_FILENO);
        dup2(fd, STDERR_FILENO);
        setenv("HOME", work.c_str(), 1);
        setenv("TMPDIR", work.c_str(), 1);
        setenv("XDG_CACHE_HOME", (work + "/.cache").c_str(), 1);
        setenv("LD_LIBRARY_PATH", "/system_ext/lib64", 1);
        setenv("IGSI_BIN", bin.c_str(), 1);
        execl("/system/bin/sh", "sh", program.c_str(), driver.c_str(), "-v", socket.c_str(),
              nullptr);
        _exit(127);
    }
    if (pid < 0) return -1;
    bool up = false, ended = false;
    for (int i = 0; i < 200 && !up && !ended; i++) {
        usleep(100'000);
        up = read("/proc/net/unix").find(socket) != std::string::npos;
        ended = waitpid(pid, nullptr, WNOHANG) == pid;
    }
    if (!ended) {
        kill(pid, SIGKILL);
        waitpid(pid, nullptr, 0);
    }
    *said = read(log);
    if (!up) {
        ALOGW("the GPU check of %s failed: %s", driver.c_str(),
              said->substr(said->size() > 900 ? said->size() - 900 : 0).c_str());
    }
    return up;
}

}  // namespace

std::vector<std::string> gpuDrivers(const std::string& bin) {
    std::vector<std::string> drivers = {"auto", "system"};
    for (const char* d : {"turnip", "panvk"}) {
        if (attempts(bin, d).front() == d) drivers.push_back(d);
    }
    return drivers;
}

std::string gpuDriverName(const std::string& driver) {
    if (driver == "system") return "Phone's Own";
    if (driver == "turnip") return "Turnip";
    if (driver == "panvk" || driver == "panvk-small") return "PanVK";
    return "Automatic";
}

Check gpuCheck(const std::string& dir, const std::string& bin) {
    const std::string work = dir + "/tmp", record = dir + "/gpu-driver";
    mkdir(work.c_str(), 0770);
    lchown(work.c_str(), kIdroidUid, kIdroidUid);  // we are root: a link is not followed
    unlink(record.c_str());
    const std::string choice = android::base::GetProperty("persist.igsi.gpu_driver", "");
    std::string missing;
    std::string tried;
    for (const auto& driver : attempts(bin, choice)) {
        std::string said;
        const int up = probe(work, bin, driver, &said);
        if (up < 0) return {"Graphics", "The check could not be run", Level::kFail, ""};
        if (up) {
            const std::string text =
                    driver + "\n" +
                    android::base::GetProperty("ro.vendor.build.fingerprint", "") + "\n";
            unlink(record.c_str());
            if (android::base::WriteStringToFile(text, record)) {
                lchown(record.c_str(), kIdroidUid, kIdroidUid);
            }
            const std::string with =
                    driver == "system" ? "" : " with " + gpuDriverName(driver);
            return {"Graphics", "The GPU can draw for iOS" + with, Level::kOk, ""};
        }
        std::string lacks = lacking(said);
        // Where Turnip does not load, the phone's own driver answers in its place, and its
        // gaps are not Turnip's. Turnip's GPUs are named "Turnip Adreno (TM) …".
        if (driver == "turnip" && !lacks.empty() && said.find("(Turnip ") == std::string::npos) {
            if (!missing.empty()) missing += "\n\n";
            missing += "Turnip did not load.";
            break;
        }
        // Only a driver below what iOS needs has the next one tried, as at boot.
        if (lacks.empty()) {
            if (missing.empty()) {
                return {"Graphics", "The GPU's host did not start", Level::kFail, ""};
            }
            missing += "\n\n" + gpuDriverName(driver) + " did not start.";
            break;
        }
        if (driver != tried) {
            tried = driver;
            if (driver != "panvk-small") {
                if (!missing.empty()) missing += "\n\n";
                missing += (driver == "system" ? std::string("The phone's own driver")
                                               : gpuDriverName(driver)) +
                           " lacks:" + lacks;
            }
        }
    }
    return {"Graphics", "This GPU cannot draw for iOS", Level::kFail, missing};
}

}  // namespace igsi
