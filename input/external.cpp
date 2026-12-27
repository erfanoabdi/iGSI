// SPDX-License-Identifier: GPL-3.0-or-later

#define LOG_TAG "igsi-input"

#include "external.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/system_properties.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <android/native_window.h>
#include <log/log.h>

#include "core.h"
#include "fit.h"
#include "link.h"

namespace igsi::input {
namespace {

constexpr char kDir[] = "/dev/input";

template <size_t N>
void readBits(int fd, unsigned long request, std::bitset<N>* out) {
    uint8_t bytes[(N + 7) / 8] = {};
    if (ioctl(fd, request, bytes) < 0) return;
    for (size_t i = 0; i < N; i++) (*out)[i] = bytes[i / 8] >> (i % 8) & 1;
}

Caps readCaps(int fd) {
    Caps c;
    readBits(fd, EVIOCGBIT(EV_KEY, (KEY_CNT + 7) / 8), &c.keys);
    readBits(fd, EVIOCGBIT(EV_ABS, (ABS_CNT + 7) / 8), &c.abs);
    readBits(fd, EVIOCGBIT(EV_REL, (REL_CNT + 7) / 8), &c.rel);
    readBits(fd, EVIOCGPROP((INPUT_PROP_CNT + 7) / 8), &c.props);
    std::bitset<FF_CNT> ff;
    readBits(fd, EVIOCGBIT(EV_FF, (FF_CNT + 7) / 8), &ff);
    c.rumble = ff[FF_RUMBLE];
    for (int i = 0; i < ABS_CNT; i++) {
        if (c.abs[i]) ioctl(fd, EVIOCGABS(i), &c.info[i]);
    }
    input_id id{};
    ioctl(fd, EVIOCGID, &id);
    c.bus = id.bustype;
    c.vendor = id.vendor;
    c.product = id.product;
    char text[256] = {};
    if (ioctl(fd, EVIOCGNAME(sizeof text - 1), text) > 0) c.name = text;
    memset(text, 0, sizeof text);
    if (ioctl(fd, EVIOCGUNIQ(sizeof text - 1), text) > 0) c.uniq = text;
    memset(text, 0, sizeof text);
    if (ioctl(fd, EVIOCGPHYS(sizeof text - 1), text) > 0) c.phys = text;
    return c;
}

struct Node {
    int fd = -1;
    int effect = -1;  // the uploaded rumble
};

class Devices : public Host {
  public:
    Devices(const char* system, int width, int height, void (*send)(const void*, size_t),
            uint64_t (*picture)(), bool (*external)(float, float, float*, float*),
            bool (*wakes)(uint64_t))
        : system(system), mWidth(width), mHeight(height), mSend(send), mPicture(picture),
          mExternal(external), mWakes(wakes) {
        char swap[PROP_VALUE_MAX] = "";
        __system_property_get("persist.igsi.swap_alt_cmd", swap);
        hub = std::make_unique<Hub>(system, !strcmp(swap, "1"), this);
    }

    void send(const void* records, size_t size) override { mSend(records, size); }

    bool pictureSize(uint32_t* width, uint32_t* height) override {
        const uint64_t size = mPicture();
        *width = size >> 32;
        *height = uint32_t(size);
        return size != 0;
    }

    // As igsi-display places a finger (host.cpp, sendTouches).
    bool screenToPicture(bool external, float u, float v, float* x, float* y, int* turns,
                         bool* inside) override {
        uint32_t w, h;
        if (!pictureSize(&w, &h)) return false;
        ARect r;
        igsi_fit(w, h, mWidth, mHeight, &r);
        // The external screen mirrors what the picture covers on the phone's (extdisplay/).
        float px, py;
        if (!external || !mExternal(u, v, &px, &py)) {
            px = (u * mWidth - r.left) / (r.right - r.left);
            py = (v * mHeight - r.top) / (r.bottom - r.top);
        }
        *inside = px >= 0 && px <= 1 && py >= 0 && py <= 1;
        px = std::clamp(px, 0.f, 1.f);
        py = std::clamp(py, 0.f, 1.f);
        const int turned = igsi_turns(w, h, mWidth, mHeight);
        igsi_fit_point(turned, px, py, x, y);
        *turns = (4 - turned) % 4;  // back again
        return true;
    }

    bool wakes(uint64_t nanos) override { return mWakes(nanos); }

    void leds(int id, uint32_t mask) override {
        auto it = nodes.find(id);
        if (it == nodes.end()) return;
        input_event e[4] = {};
        for (int i = 0; i < 3; i++) {
            e[i].type = EV_LED;
            e[i].code = i;  // LED_NUML, LED_CAPSL, LED_SCROLLL, as 'IDKL' orders them
            e[i].value = mask >> i & 1;
        }
        e[3].type = EV_SYN;
        if (write(it->second.fd, e, sizeof e) < 0) ALOGW("LEDs: %s", strerror(errno));
    }

    void rumble(int id, uint16_t strong, uint16_t weak, uint16_t ms) override {
        auto it = nodes.find(id);
        if (it == nodes.end()) return;
        Node& n = it->second;
        input_event play{};
        play.type = EV_FF;
        if (strong || weak) {
            ff_effect effect{};
            effect.type = FF_RUMBLE;
            effect.id = n.effect;
            effect.replay.length = ms;
            effect.u.rumble.strong_magnitude = strong;
            effect.u.rumble.weak_magnitude = weak;
            if (ioctl(n.fd, EVIOCSFF, &effect) != 0) return;
            n.effect = effect.id;
            play.value = 1;
        } else if (n.effect < 0) {
            return;
        }
        play.code = n.effect;
        if (write(n.fd, &play, sizeof play) < 0) ALOGW("rumble: %s", strerror(errno));
    }

    void open(const char* name) {
        if (strncmp(name, "event", 5) != 0) return;
        const int id = atoi(name + 5);
        std::lock_guard<std::mutex> hold(lock);
        if (nodes.count(id)) return;
        const std::string path = std::string(kDir) + "/" + name;
        int fd = ::open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);  // LEDs, rumble
        if (fd < 0) fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) return;
        const Caps caps = readCaps(fd);
        const uint32_t r = roles(caps, system);
        if (!r) {
            close(fd);
            return;
        }
        const int clock = CLOCK_MONOTONIC;  // the clock 'IDTM' is in
        ioctl(fd, EVIOCSCLOCKID, &clock);
        ALOGI("%s: %s (%04x:%04x), roles 0x%x", name, caps.name.c_str(), caps.vendor, caps.product,
              r);
        nodes[id] = Node{fd};
        hub->add(id, caps);
    }

    // Lock held.
    void gone(int id) {
        auto it = nodes.find(id);
        if (it == nodes.end()) return;
        ALOGI("event%d is gone", id);
        hub->remove(id);
        close(it->second.fd);
        nodes.erase(it);
    }

    void run() {
        const int watch = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
        if (watch < 0 || inotify_add_watch(watch, kDir, IN_CREATE | IN_ATTRIB | IN_DELETE) < 0) {
            ALOGE("no hotplug: %s", strerror(errno));
        }
        if (DIR* dir = opendir(kDir)) {  // after the watch: nothing falls between them
            while (dirent* e = readdir(dir)) open(e->d_name);
            closedir(dir);
        }
        std::vector<pollfd> fds;
        std::vector<int> ids;
        for (;;) {
            fds.assign(1, {watch, POLLIN, 0});
            ids.clear();
            {
                std::lock_guard<std::mutex> hold(lock);
                for (const auto& [id, n] : nodes) {
                    fds.push_back({n.fd, POLLIN, 0});
                    ids.push_back(id);
                }
            }
            if (poll(fds.data(), fds.size(), -1) < 0) continue;
            for (size_t i = 1; i < fds.size(); i++) {
                if (!fds[i].revents) continue;
                std::lock_guard<std::mutex> hold(lock);
                input_event events[64];
                ssize_t n;
                while ((n = read(fds[i].fd, events, sizeof events)) > 0) {
                    for (size_t k = 0; k < n / sizeof events[0]; k++) hub->event(ids[i - 1], events[k]);
                }
                if ((fds[i].revents & (POLLERR | POLLHUP | POLLNVAL)) ||
                    (n < 0 && errno != EAGAIN && errno != EINTR)) {
                    gone(ids[i - 1]);
                }
            }
            // Last: a new node may take the number of one that just went.
            if (fds[0].revents & POLLIN) {
                alignas(inotify_event) char buffer[4096];
                ssize_t n;
                while ((n = read(watch, buffer, sizeof buffer)) > 0) {
                    for (char* p = buffer; p < buffer + n;) {
                        const auto* e = reinterpret_cast<inotify_event*>(p);
                        if (e->len && (e->mask & IN_DELETE)) {
                            // Its number may be the next device's at once.
                            if (!strncmp(e->name, "event", 5)) {
                                std::lock_guard<std::mutex> hold(lock);
                                gone(atoi(e->name + 5));
                            }
                        } else if (e->len) {
                            open(e->name);
                        }
                        p += sizeof *e + e->len;
                    }
                }
            }
        }
    }

    const std::string system;
    std::mutex lock;  // guards hub and nodes
    std::unique_ptr<Hub> hub;
    std::map<int, Node> nodes;

  private:
    const int mWidth, mHeight;
    void (*const mSend)(const void*, size_t);
    uint64_t (*const mPicture)();
    bool (*const mExternal)(float, float, float*, float*);
    bool (*const mWakes)(uint64_t);
};

Devices* gDevices;  // never freed: its thread runs for good

}  // namespace

bool claims(int fd, const char* system) {
    return roles(readCaps(fd), system) != 0;
}

void start(const char* system, int screenWidth, int screenHeight,
           void (*send)(const void*, size_t), uint64_t (*picture)(),
           bool (*external)(float, float, float*, float*), bool (*wakes)(uint64_t)) {
    gDevices = new Devices(system, screenWidth, screenHeight, send, picture, external, wakes);
    std::thread([] { gDevices->run(); }).detach();
}

void connected() {
    std::lock_guard<std::mutex> hold(gDevices->lock);
    gDevices->hub->connected();
}

void closed() {
    std::lock_guard<std::mutex> hold(gDevices->lock);
    gDevices->hub->disconnected();
}

void feedback(const uint32_t header[4]) {
    std::lock_guard<std::mutex> hold(gDevices->lock);
    gDevices->hub->feedback(header);
}

}  // namespace igsi::input
