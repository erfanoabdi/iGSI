// SPDX-License-Identifier: GPL-3.0-or-later
//
// wired.h: the jack's switches from the input devices, USB sound cards from /dev/snd.

#define LOG_TAG "igsi-audio-services"

#include "wired.h"

#include <android-base/properties.h>
#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <log/log.h>
#include <poll.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <map>
#include <thread>
#include <vector>

namespace igsi::audio {

namespace {

constexpr char kInput[] = "/dev/input";
constexpr char kSound[] = "/dev/snd";

bool bit(const unsigned char* bits, int i) {
    return bits[i / 8] & (1 << (i % 8));
}

// The input devices that have a jack's switches, by name in /dev/input.
void findJacks(std::map<std::string, int>* jacks) {
    DIR* dir = opendir(kInput);
    if (dir == nullptr) return;
    while (const dirent* e = readdir(dir)) {
        if (strncmp(e->d_name, "event", 5) != 0 || jacks->count(e->d_name)) continue;
        const int fd = open((std::string(kInput) + "/" + e->d_name).c_str(),
                            O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        unsigned char sw[(SW_MAX + 8) / 8] = {};
        if (ioctl(fd, EVIOCGBIT(EV_SW, sizeof sw), sw) >= 0 &&
            (bit(sw, SW_HEADPHONE_INSERT) || bit(sw, SW_LINEOUT_INSERT))) {
            (*jacks)[e->d_name] = fd;
        } else {
            close(fd);
        }
    }
    closedir(dir);
}

Wired scan(const std::map<std::string, int>& jacks) {
    bool headphone = false, microphone = false, lineOut = false;
    for (const auto& [name, fd] : jacks) {
        unsigned char sw[(SW_MAX + 8) / 8] = {};
        if (ioctl(fd, EVIOCGSW(sizeof sw), sw) < 0) continue;
        headphone |= bit(sw, SW_HEADPHONE_INSERT);
        microphone |= bit(sw, SW_MICROPHONE_INSERT);
        lineOut |= bit(sw, SW_LINEOUT_INSERT);
    }
    Wired w;
    w.jack = jackOf(headphone, microphone, lineOut);

    // The USB card plugged in last: the highest number with a playback device.
    DIR* dir = opendir(kSound);
    if (dir == nullptr) return w;
    std::vector<int> captures;
    while (const dirent* e = readdir(dir)) {
        int card, device;
        bool capture;
        if (!parsePcm(e->d_name, &card, &device, &capture)) continue;
        const std::string usb = "/proc/asound/card" + std::to_string(card) + "/usbid";
        if (access(usb.c_str(), F_OK) != 0) continue;
        if (capture) {
            captures.push_back(card);
        } else if (card > w.card || (card == w.card && device < w.device)) {
            w.card = card;
            w.device = device;
        }
    }
    closedir(dir);
    for (int card : captures) w.usbMic |= card == w.card;
    return w;
}

void watch() {
    const int notify = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (notify < 0 || inotify_add_watch(notify, kSound, IN_CREATE | IN_DELETE) < 0 ||
        inotify_add_watch(notify, kInput, IN_CREATE | IN_DELETE) < 0) {
        ALOGE("cannot watch for headphones: %s", strerror(errno));
    }
    std::map<std::string, int> jacks;
    Wired last;
    bool told = false;
    for (;;) {
        findJacks(&jacks);
        const Wired now = scan(jacks);
        if (!told || now != last) {
            ALOGI("plugged in: jack %d, USB card %d", now.jack, now.card);
            android::base::SetProperty(kWiredProperty, formatWired(now));
            last = now;
            told = true;
        }
        std::vector<pollfd> fds = {{notify, POLLIN, 0}};
        for (const auto& [name, fd] : jacks) fds.push_back({fd, POLLIN, 0});
        // Without a watch, look again after a while.
        if (poll(fds.data(), fds.size(), notify < 0 ? 2000 : -1) < 0) continue;
        input_event events[16];
        char names[4096];
        for (const pollfd& p : fds) {
            if (p.revents & POLLIN) {
                while (read(p.fd, p.fd == notify ? static_cast<void*>(names) : events,
                            p.fd == notify ? sizeof names : sizeof events) > 0) {
                }
            }
        }
        // A jack's device that went.
        for (auto it = jacks.begin(); it != jacks.end();) {
            bool gone = false;
            for (const pollfd& p : fds) gone |= p.fd == it->second && (p.revents & (POLLERR | POLLHUP));
            if (gone) {
                close(it->second);
                it = jacks.erase(it);
            } else {
                ++it;
            }
        }
        // A new card's nodes and a jack's switches come one by one.
        usleep(200 * 1000);
    }
}

}  // namespace

void watchWired() {
    std::thread(watch).detach();
}

}  // namespace igsi::audio
