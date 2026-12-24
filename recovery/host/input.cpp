// SPDX-License-Identifier: GPL-3.0-or-later
#include "host.h"

#include <dirent.h>
#include <fcntl.h>
#include <initializer_list>
#include <linux/input.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace idroid_host {

static bool bit(const uint8_t* bits, int n) {
    return bits[n / 8] & (1 << (n % 8));
}

Input::~Input() {
    for (int i = 0; i < mCount; i++) ::close(mDevices[i].fd);
}

void Input::open(int width, int height) {
    mWidth = width;
    mHeight = height;
    for (int i = 0; i < mCount; i++) ::close(mDevices[i].fd);
    mCount = 0;
    DIR* dir = opendir("/dev/input");
    if (!dir) return;
    for (dirent* e; (e = readdir(dir)) && mCount < kMaxDevices;) {
        if (strncmp(e->d_name, "event", 5) != 0) continue;
        char path[280];
        snprintf(path, sizeof(path), "/dev/input/%s", e->d_name);
        int fd = ::open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        Device d;
        d.fd = fd;
        uint8_t abs[(ABS_MAX + 8) / 8] = {}, props[(INPUT_PROP_MAX + 8) / 8] = {};
        ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(abs)), abs);
        ioctl(fd, EVIOCGPROP(sizeof(props)), props);
        input_absinfo x{}, y{};
        if (bit(props, INPUT_PROP_DIRECT) && bit(abs, ABS_MT_POSITION_X) &&
            ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &x) == 0 &&
            ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &y) == 0 && x.maximum > x.minimum &&
            y.maximum > y.minimum) {
            d.touch = true;
            d.slots = bit(abs, ABS_MT_SLOT);
            d.minX = x.minimum;
            d.maxX = x.maximum;
            d.minY = y.minimum;
            d.maxY = y.maximum;
            if (d.slots) {
                for (int code : {ABS_MT_POSITION_X, ABS_MT_POSITION_Y}) {
                    struct { int code, values[kMaxSlots]; } now{code, {}};
                    input_absinfo slot{};
                    int* into = code == ABS_MT_POSITION_X ? d.rawX : d.rawY;
                    if (ioctl(fd, EVIOCGMTSLOTS(sizeof(now)), &now) >= 0) {
                        memcpy(into, now.values, sizeof(now.values));
                    }
                    if (ioctl(fd, EVIOCGABS(ABS_MT_SLOT), &slot) == 0) d.slot = slot.value;
                }
            } else {
                d.rawX[0] = x.value;
                d.rawY[0] = y.value;
            }
        }
        mDevices[mCount++] = d;
    }
    closedir(dir);
}

void Input::event(Device& d, int type, int code, int value) {
    if (type == EV_KEY) {
        if (code < 768 && value == 1) mPressed[code / 8] |= 1 << (code % 8);
        // Devices without slots say when the finger is down with BTN_TOUCH alone.
        if (d.touch && !d.slots && code == BTN_TOUCH) {
            d.down = value != 0;
            d.changed = true;
        }
        return;
    }
    if (!d.touch) return;
    if (type == EV_ABS) {
        // One finger is followed: the first down, until it lifts.
        if (code == ABS_MT_SLOT) {
            d.slot = value;
        } else if (code == ABS_MT_TRACKING_ID) {
            if (value >= 0 && d.activeSlot < 0) {
                d.activeSlot = d.slot;
                d.down = d.changed = true;
            } else if (value < 0 && d.slot == d.activeSlot) {
                d.activeSlot = -1;
                d.down = false;
                d.changed = true;
            }
        } else if (d.slot >= 0 && d.slot < kMaxSlots) {
            if (code == ABS_MT_POSITION_X) d.rawX[d.slot] = value;
            if (code == ABS_MT_POSITION_Y) d.rawY[d.slot] = value;
        }
    } else if (type == EV_SYN && code == SYN_REPORT) {
        if (d.down) {
            const int s = d.slots && d.activeSlot >= 0 && d.activeSlot < kMaxSlots ? d.activeSlot : 0;
            mX = static_cast<int64_t>(d.rawX[s] - d.minX) * (mWidth - 1) / (d.maxX - d.minX);
            mY = static_cast<int64_t>(d.rawY[s] - d.minY) * (mHeight - 1) / (d.maxY - d.minY);
        }
        if (d.changed) {
            if (d.down) mTapped = true;
            mTouching = d.down;
            d.changed = false;
        }
    }
}

void Input::poll(int timeoutMs) {
    pollfd fds[kMaxDevices];
    for (int i = 0; i < mCount; i++) fds[i] = {mDevices[i].fd, POLLIN, 0};
    if (::poll(fds, mCount, timeoutMs) <= 0) return;
    for (int i = 0; i < mCount; i++) {
        if (fds[i].revents & (POLLERR | POLLHUP | POLLNVAL)) {
            // The device has gone: left open, poll would return at once for ever.
            ::close(mDevices[i].fd);
            mDevices[i].fd = -1;
            continue;
        }
        if (!(fds[i].revents & POLLIN)) continue;
        input_event ev[64];
        ssize_t n;
        while ((n = read(mDevices[i].fd, ev, sizeof(ev))) > 0) {
            for (size_t k = 0; k < n / sizeof(ev[0]); k++) {
                event(mDevices[i], ev[k].type, ev[k].code, ev[k].value);
            }
        }
    }
}

bool Input::held(int code) const {
    for (int i = 0; i < mCount; i++) {
        uint8_t keys[(KEY_MAX + 8) / 8] = {};
        if (ioctl(mDevices[i].fd, EVIOCGKEY(sizeof(keys)), keys) >= 0 && bit(keys, code)) {
            return true;
        }
    }
    return false;
}

bool Input::everPressed(int code) const {
    return code < 768 && (mPressed[code / 8] & (1 << (code % 8)));
}

}  // namespace idroid_host
