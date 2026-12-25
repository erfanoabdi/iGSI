// SPDX-License-Identifier: GPL-3.0-or-later
// igsi-gestalt CACHE STATE [always-on] [action-button]: features iOS has only on some iPhones, in
// the user's own installed iOS. Those named are turned on, the others put back.
//
// iOS asks MobileGestalt whether the phone has them. MobileGestalt answers from its cache, and the
// answers are set there, by the keys that Nugget (github.com/leminlimez/Nugget) sets. STATE
// keeps what the cache had, one "KEY VALUE" or "KEY absent" a line. A cache iOS or ikernel has
// made anew in between has iOS's own answers already and is left alone.
//
// Runs before iOS starts. With no cache yet (the first boot), it does nothing: iOS makes it, and
// the next boot finds it.

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>

#include "gestalt.h"

using igsi::gestalt::Cache;

// A key is base64(md5("MGCopyAnswer" + the question)), without its padding.
constexpr struct {
    const char *feature, *key;
} kAnswers[] = {
        {"always-on", "j8/Omm6s1lsmTDFsXjsBfA"},      // DeviceSupportsAlwaysOnTime
        {"always-on", "2OOJf1VhaM7NxfRok3HbWQ"},      // DeviceSupportsAlwaysOnDisplay
        {"action-button", "cT44WE1EohiwRzhsZ8xEsw"},  // RingerButtonCapability
};

static bool readFile(const std::string& path, std::string* out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out->assign(std::istreambuf_iterator<char>(in), {});
    return !in.bad();
}

// The guest's owner of a file is in its extended attributes (ikernel).
static bool copyAttributes([[maybe_unused]] int from, [[maybe_unused]] int to) {
#ifdef __APPLE__
    return true;  // the test on a Mac
#else
    char names[4096], value[4096];
    const ssize_t size = flistxattr(from, names, sizeof names);
    if (size < 0) return errno == ENOTSUP;
    for (const char* n = names; n < names + size; n += strlen(n) + 1) {
        if (strncmp(n, "user.", 5) != 0) continue;
        const ssize_t got = fgetxattr(from, n, value, sizeof value);
        if (got < 0 || fsetxattr(to, n, value, got, 0) != 0) return false;
    }
    return true;
#endif
}

// Whole or not at all. `like`: the file whose mode and attributes it gets, or none.
static bool writeFile(const std::string& path, const std::string& data, const char* like) {
    const std::string part = path + ".igsi";
    unlink(part.c_str());
    const int fd = open(part.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    bool ok = write(fd, data.data(), data.size()) == ssize_t(data.size());
    if (ok && like) {
        struct stat st;
        const int from = open(like, O_RDONLY | O_CLOEXEC);
        ok = from >= 0 && fstat(from, &st) == 0 && fchmod(fd, st.st_mode & 07777) == 0 &&
             copyAttributes(from, fd);
        if (from >= 0) close(from);
    }
    ok = fsync(fd) == 0 && ok;
    ok = close(fd) == 0 && ok;
    if (ok && rename(part.c_str(), path.c_str()) == 0) return true;
    unlink(part.c_str());
    return false;
}

int main(int argc, char** argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: igsi-gestalt CACHE STATE [always-on] [action-button]\n");
        return 2;
    }
    const std::string path = argv[1], state = argv[2];
    const std::set<std::string> wanted(argv + 3, argv + argc);

    std::map<std::string, std::optional<uint8_t>> had;
    std::string text;
    readFile(state, &text);
    std::istringstream lines(text);
    for (std::string key, value; lines >> key >> value;) {
        if (value == "absent") had[key] = std::nullopt;
        else had[key] = uint8_t(atoi(value.c_str()));
    }
    if (wanted.empty() && had.empty()) return 0;

    struct stat st = {};
    std::string file;
    if (lstat(path.c_str(), &st) != 0 && errno == ENOENT) {
        fprintf(stderr, "igsi-gestalt: no cache yet\n");
        unlink(state.c_str());
        return 0;
    }
    Cache cache;
    // Only a regular file: iOS could have left a link there.
    if (!S_ISREG(st.st_mode) || !readFile(path, &file) || !cache.parse(file)) {
        fprintf(stderr, "igsi-gestalt: cannot read %s\n", path.c_str());
        return 1;
    }

    bool changed = false;
    auto left = had;  // what is still to be put back after this
    for (const auto& [feature, key] : kAnswers) {
        uint64_t value = 0;
        const Cache::State is = cache.get(key, &value);
        const bool yes = is == Cache::kNumber && value;
        if (wanted.count(feature)) {
            if (yes) continue;  // set already, or iOS's own answer
            if (is == Cache::kOther) {
                fprintf(stderr, "igsi-gestalt: %s is not a number\n", key);
                continue;
            }
            had[key] = left[key] = is == Cache::kAbsent ? std::nullopt : std::optional<uint8_t>(0);
            cache.set(key, 1);
        } else {
            const auto it = had.find(key);
            if (it == had.end()) continue;
            left.erase(key);
            if (!yes) continue;
            cache.set(key, it->second);
        }
        changed = true;
        printf("igsi-gestalt: %s (%s) %s\n", feature, key, wanted.count(feature) ? "on" : "off");
    }
    const auto keep = [&](const auto& answers) {
        std::string out;
        for (const auto& [key, value] : answers) {
            out += key + (value ? " " + std::to_string(*value) : " absent") + "\n";
        }
        if (writeFile(state, out, nullptr)) return true;
        fprintf(stderr, "igsi-gestalt: cannot write %s\n", state.c_str());
        return false;
    };
    // `had` first, so that no change is ever without its way back.
    if (changed && !keep(had)) return 1;
    if (changed && !writeFile(path, cache.write(), path.c_str())) {
        fprintf(stderr, "igsi-gestalt: cannot write %s\n", path.c_str());
        return 1;
    }
    if (left.empty()) unlink(state.c_str());
    else if (left != had && !keep(left)) return 1;
    return 0;
}
