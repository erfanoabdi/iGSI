// SPDX-License-Identifier: GPL-3.0-or-later
// The screen and the input devices without the Android framework: one full-screen
// SurfaceFlinger layer, and evdev. Knows nothing about what is drawn on it, so that
// another program can put something else on screen through it.
#pragma once

#include <stdint.h>

struct ANativeWindow;

namespace igsi_host {

class Display {
public:
    // Waits for SurfaceFlinger and makes an opaque full-screen layer at `z`.
    bool open(const char* name, int32_t z);
    int width() const { return mWidth; }
    int height() const { return mHeight; }
    // For EGL, Vulkan or ANativeWindow_lock users.
    ANativeWindow* window() const;
    // Copies a whole frame of BGRA pixels (little-endian ARGB words) and shows it.
    bool present(const uint32_t* argb, int stridePixels);
    void close();

private:
    struct Impl;
    Impl* mImpl = nullptr;
    int mWidth = 0, mHeight = 0;
};

class Input {
public:
    ~Input();
    // Opens every /dev/input/event* device. Touch positions are scaled to width x height.
    void open(int width, int height);
    // Waits up to timeoutMs for events and takes all that are there.
    void poll(int timeoutMs);
    bool touching() const { return mTouching; }
    int touchX() const { return mX; }
    int touchY() const { return mY; }
    // True if a tap began and ended between two calls: it must not be lost.
    bool takeTap() {
        bool t = mTapped;
        mTapped = false;
        return t;
    }
    // Whether a key (KEY_*) is held now, or was pressed since the devices were opened.
    bool held(int code) const;
    bool everPressed(int code) const;
    // Whether it was pressed since the last asking.
    bool takePress(int code) {
        const bool pressed = everPressed(code);
        if (pressed) mPressed[code / 8] &= ~(1 << (code % 8));
        return pressed;
    }

private:
    static constexpr int kMaxDevices = 32, kMaxSlots = 16;
    struct Device {
        int fd = -1;
        bool touch = false, slots = false;
        int minX = 0, maxX = 1, minY = 0, maxY = 1;
        int slot = 0, activeSlot = -1;
        // By slot: the kernel reports a coordinate only when it differs from the slot's last,
        // so each starts from what the device holds and is kept whoever's finger is followed.
        int rawX[kMaxSlots] = {}, rawY[kMaxSlots] = {};
        bool down = false, changed = false;
    };
    void event(Device& d, int type, int code, int value);

    Device mDevices[kMaxDevices];
    int mCount = 0, mWidth = 0, mHeight = 0;
    int mX = 0, mY = 0;
    bool mTouching = false, mTapped = false;
    uint8_t mPressed[96] = {};
};

}  // namespace igsi_host
