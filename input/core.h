// SPDX-License-Identifier: GPL-3.0-or-later
//
// External keyboards, mice, trackpads, pens and game controllers: what their evdev events
// mean to iOS and macOS, as records of the panel link (iDroid's kernel/hostlink.h). The
// logic is iDroid's app's (Keyboard.java, MouseState.java, PenState.java, GamepadInput.java,
// Gamepad.java, ExternalTrackpad.java), restated for evdev, which Android's input stack
// would otherwise have cooked. No device is opened here (external.cpp does), so this is
// tested on the host (core_test.cpp).
#pragma once
#include <linux/input.h>
#include <stddef.h>
#include <stdint.h>

#include <bitset>
#include <map>
#include <memory>
#include <string>

namespace igsi::input {

// What a device's evdev node says about it.
struct Caps {
    std::bitset<KEY_CNT> keys;
    std::bitset<ABS_CNT> abs;
    std::bitset<REL_CNT> rel;
    std::bitset<INPUT_PROP_CNT> props;
    bool rumble = false;
    input_absinfo info[ABS_CNT] = {};
    uint16_t bus = 0, vendor = 0, product = 0;
    std::string name, uniq, phys;
};

enum Role : uint32_t {
    kKeyboard = 1,
    kMouse = 2,
    kTrackpad = 4,
    kGamepad = 8,
    kPen = 16,
    kMedia = 32,  // a node with media keys only: a keyboard's second interface, a headset
};

// What this module does with a node, under the system that runs (persist.igsi.system);
// 0: nothing, and it is igsi-display's own (the phone's screen and buttons).
uint32_t roles(const Caps& caps, const std::string& system);

// What the translation needs of its surroundings.
class Host {
  public:
    virtual ~Host() = default;
    // Whole records, to the panel link; dropped where there is none.
    virtual void send(const void* records, size_t size) = 0;
    // iOS's picture, in its own pixels; false before there is one.
    virtual bool pictureSize(uint32_t* width, uint32_t* height) = 0;
    // A point of the screen (0..1 each way) on iOS's picture; `turns`: the quarter turns
    // between them, as iDroid's PanelView counts them.
    virtual bool screenToPicture(float u, float v, float* x, float* y, int* turns) = 0;
    virtual void leds(int device, uint32_t mask) {}
    // A controller's motors, 0..0xffff each; both 0: stop. `ms` 0: until told otherwise.
    virtual void rumble(int device, uint16_t strong, uint16_t weak, uint16_t ms) {}
};

struct Device;

// Every external device. Not thread safe: external.cpp locks it.
class Hub {
  public:
    Hub(std::string system, bool swapAltCmd, Host* host);
    ~Hub();

    void add(int id, const Caps& caps);
    void remove(int id);
    void event(int id, const input_event& e);
    // A panel link has begun, or ended.
    void connected();
    void disconnected();
    // A 16-byte header from the link: keyboard LEDs or controller vibration.
    void feedback(const uint32_t header[4]);

  private:
    bool mac() const { return mSystem == "mac"; }
    bool claimSlot(Device& d, int kind);
    void announce(int kind, int slot, const Device* d);
    void publishMouse(Device& d);
    void key(Device& d, int code, bool down, uint64_t nanos);
    void hidKey(Device& d, uint32_t usage, bool down, uint64_t nanos);
    void releaseKeys(Device& d);
    void buttons(Device& d, uint32_t buttons, float dx, float dy, float sx, float sy,
                 uint64_t nanos);
    void mouseSync(Device& d, uint64_t nanos);
    void trackpadSync(Device& d, uint64_t nanos);
    void trackpadCancel(Device& d);
    void padSync(Device& d, uint64_t nanos, bool force);
    void padReset(Device& d);
    void penSync(Device& d, uint64_t nanos);
    void penCancel(Device& d);
    void penPointer(Device& d, uint32_t buttons, float x, float y, uint64_t nanos);
    void drop(Device& d);  // lets go of everything the device holds

    std::string mSystem;
    bool mSwapAltCmd;
    Host* mHost;
    std::map<int, std::unique_ptr<Device>> mDevices;
    std::map<uint32_t, int> mShared;  // keys sent as 'IDKY' (a Mac's, media): holders
    uint32_t mPointerSent = 0;        // a Mac's buttons as last sent
    uint32_t mGeneration = 0;
};

}  // namespace igsi::input
