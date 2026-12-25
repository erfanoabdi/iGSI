// SPDX-License-Identifier: GPL-3.0-or-later
// Derived from iDroid's app (GPL-3.0, https://github.com/tiann/idroid); see core.h.

#include "core.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <vector>

#include "scans.h"

#ifndef BUS_BLUETOOTH
#define BUS_BLUETOOTH 0x05
#endif
#ifndef BTN_GRIPL  // newer than some headers
#define BTN_GRIPL 0x224
#define BTN_GRIPR 0x225
#define BTN_GRIPL2 0x226
#define BTN_GRIPR2 0x227
#endif
#ifndef input_event_sec
#define input_event_sec time.tv_sec
#define input_event_usec time.tv_usec
#endif

namespace igsi::input {
namespace {

constexpr uint32_t magic(const char (&s)[5]) {
    return uint32_t(s[0]) | uint32_t(s[1]) << 8 | uint32_t(s[2]) << 16 | uint32_t(s[3]) << 24;
}
constexpr uint32_t kTime = magic("IDTM"), kTouch = magic("IDTC"), kTrack = magic("IDTP"),
                   kKey = magic("IDKY"), kKeyboardKey = magic("IDKK"), kLeds = magic("IDKL"),
                   kKeyboardDevice = magic("IDKB"), kMouseDevice = magic("IDMD"),
                   kMouseReport = magic("IDMR"), kPointer = magic("IDPT"), kWheel = magic("IDCR"),
                   kPadDevice = magic("IDGD"), kPad = magic("IDGP"), kPadMotors = magic("IDGV"),
                   kPenPose = magic("IDPA"), kPenReport = magic("IDPN");

constexpr uint32_t kKeyboardPage = 0x07, kConsumerPage = 0x0C;
constexpr uint32_t kFn = 0xff0003;  // Apple's vendor top case: Keyboard Fn
constexpr uint32_t kFinger = 4;     // the finger a pen's tip is on an iPhone (ikernel takes 0..4)

enum Kind { kKeyboardSlot, kMouseSlot, kPadSlot, kKinds };
constexpr int kSlotCount[kKinds] = {8, 8, 4};

uint32_t bitsOf(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

// Records of one send: ikernel reads the time and its samples together.
struct Packet {
    std::vector<uint32_t> words;
    Packet() = default;
    explicit Packet(uint64_t nanos) { at(nanos); }
    void at(uint64_t nanos) { put({kTime, uint32_t(nanos), uint32_t(nanos >> 32), 0, 0}); }
    void put(std::initializer_list<uint32_t> w) { words.insert(words.end(), w); }
    void send(Host* host) const {
        if (!words.empty()) host->send(words.data(), words.size() * 4);
    }
};

uint32_t usageOf(int code) {
    for (const ScanUsage& s : kScanUsages) {
        if (s.scan == code) return s.usage;
    }
    return 0;
}

bool anyOf(const Caps& c, int from, int to) {
    for (int i = from; i <= to; i++) {
        if (!c.keys[i]) return false;
    }
    return true;
}

bool external(const Caps& c) {
    return c.bus == BUS_USB || c.bus == BUS_BLUETOOTH;
}

// The node's place without its interface: the same for the parts of one composite device.
std::string sibling(const Caps& c) {
    return c.phys.substr(0, c.phys.rfind("/input"));
}

// GamepadInput.Axis: flat is in the axis's own units and is taken off continuously.
struct Axis {
    int code = -1;
    float min = 0, max = 0, center = 0, flat = 0;

    float magnitude(float distance, float extent) const {
        if (distance <= flat || extent <= flat) return 0;
        return std::min(1.f, (distance - flat) / (extent - flat));
    }
    float stick(int v) const {
        if (code < 0) return 0;
        return v < center ? -magnitude(center - v, center - min) : magnitude(v - center, max - center);
    }
    float trigger(int v) const { return code < 0 ? 0 : magnitude(v - min, max - min); }
};

Axis axis(const Caps& c, int code) {
    Axis a;
    if (!c.abs[code]) return a;
    const input_absinfo& i = c.info[code];
    if (i.maximum <= i.minimum || i.flat >= i.maximum - i.minimum) return a;
    a.code = code;
    a.min = i.minimum;
    a.max = i.maximum;
    a.flat = std::max(i.flat, 0);
    // Signed sticks rest at 0, unsigned ones half way, which Android would normalise too.
    a.center = i.minimum < 0 && i.maximum > 0 ? 0 : i.minimum + (i.maximum - i.minimum) * 0.5f;
    return a;
}

bool resting(const Caps& c, int code) {  // at its low end, as a trigger is
    const input_absinfo& i = c.info[code];
    return i.value - i.minimum <= (i.maximum - i.minimum) / 10;
}

float unit(const input_absinfo& i, int v) {
    return std::clamp(float(v - i.minimum) / float(i.maximum - i.minimum + 1), 0.f, 1.f);
}

// PenState: what a pen means. kPencil on an iPad, kPenMouse on an iPhone or a Mac.
struct PenState {
    static constexpr uint64_t kClickNanos = 600000000;
    uint64_t buttonDownAt = 0;
    bool buttonHeld = false, buttonTouched = false, rightStroke = false;

    // True when this sample completes a click of the pen's button.
    bool button(uint64_t nanos, bool down, bool touching) {
        if (down && !buttonHeld) {
            buttonHeld = true;
            buttonDownAt = nanos;
            buttonTouched = touching;
        } else if (down) {
            buttonTouched |= touching;
        } else if (buttonHeld) {
            buttonHeld = false;
            return !buttonTouched && !touching && nanos - buttonDownAt <= kClickNanos;
        }
        return false;
    }
};

std::string uuidOf(const Caps& c, int kind, int n) {
    std::string key = std::to_string(kind) + '\0' + std::to_string(c.bus) + ':' +
                      std::to_string(c.vendor) + ':' + std::to_string(c.product) + '\0' + c.name +
                      '\0' + c.uniq + '\0' + std::to_string(n);
    uint64_t a = 0xcbf29ce484222325ull, b = 0x9e3779b97f4a7c15ull;  // FNV-1a, two seeds
    for (unsigned char ch : key) {
        a = (a ^ ch) * 0x100000001b3ull;
        b = (b ^ ch) * 0x100000001b3ull;
    }
    char text[40];
    snprintf(text, sizeof text, "%08x-%04x-3%03x-8%03x-%012llx", uint32_t(a >> 32),
             uint32_t(a >> 16) & 0xffff, uint32_t(a) & 0xfff, uint32_t(b >> 48) & 0xfff,
             static_cast<unsigned long long>(b & 0xffffffffffffull));
    return text;
}

}  // namespace

uint32_t roles(const Caps& c, const std::string& system) {
    if (system == "watch") return 0;  // the app gives a watch none of these
    const bool mac = system == "mac";
    // A touchscreen that was plugged in; a TV's remote works by any (igsi-display's own loop).
    const bool screen = c.props[INPUT_PROP_DIRECT] && !c.keys[BTN_TOOL_PEN] &&
                        (c.abs[ABS_MT_POSITION_X] || (c.keys[BTN_TOUCH] && c.abs[ABS_X]));
    if (screen && external(c)) return system == "tv" ? 0 : kTouchscreen;
    // The phone's screen and buttons are never taken, whatever else their node claims to be.
    if (c.props[INPUT_PROP_DIRECT] && c.abs[ABS_MT_POSITION_X]) return 0;
    if (!external(c) &&
        (c.keys[KEY_POWER] || c.keys[KEY_VOLUMEUP] || c.keys[KEY_VOLUMEDOWN])) {
        return 0;
    }
    // A built-in controller or pen digitizer counts too.
    if (c.keys[BTN_SOUTH] && (c.abs[ABS_X] || c.abs[ABS_HAT0X]) &&
        !c.props[INPUT_PROP_ACCELEROMETER]) {
        return mac ? 0 : kGamepad;  // the app gives a Mac no controllers
    }
    if (c.keys[BTN_TOOL_PEN] && c.abs[ABS_X] && c.abs[ABS_Y]) {
        return system == "tv" || system == "homeview" ? 0 : kPen;
    }
    if (!external(c)) return 0;
    uint32_t r = 0;
    if (c.keys[BTN_TOOL_FINGER] && c.abs[ABS_MT_POSITION_X] && c.abs[ABS_MT_POSITION_Y] &&
        c.abs[ABS_MT_SLOT] && !c.props[INPUT_PROP_DIRECT]) {
        // A Sony controller's touchpad is part of the controller, not the system's pointer.
        if (c.vendor == 0x054c) return 0;
        return kTrackpad;
    }
    if (c.keys[KEY_Q] && c.keys[KEY_A] && c.keys[KEY_Z]) r |= kKeyboard;
    if (anyOf(c, KEY_KP7, KEY_KP9) && anyOf(c, KEY_KP4, KEY_KP6) && anyOf(c, KEY_KP1, KEY_KP3) &&
        c.keys[KEY_KP0]) {
        r |= kKeyboard;
    }
    if (c.rel[REL_X] && c.rel[REL_Y] && c.keys[BTN_LEFT]) r |= kMouse;
    if (!(r & kKeyboard) && (c.keys[KEY_VOLUMEUP] || c.keys[KEY_VOLUMEDOWN] ||
                             c.keys[KEY_PLAYPAUSE] || c.keys[KEY_NEXTSONG])) {
        r |= kMedia;
    }
    return r;
}

struct Device {
    int id = 0;
    Caps caps;
    uint32_t roles = 0;
    int slot[kKinds] = {-1, -1, -1};
    std::string uuid[kKinds];
    bool dropped = false;  // SYN_DROPPED: nothing until the next report

    // Keys held: evdev code -> the usage sent for it.
    std::map<int, uint32_t> held;

    // Mice.
    bool mousePublished = false;
    uint32_t mouseKeys = 0, mouseSent = 0, buttonCount = 5;
    int dx = 0, dy = 0, wheel = 0, hwheel = 0;

    // Trackpads and touchscreens: the node's contacts, and which of ikernel's each is (two of
    // a trackpad's, five of a screen's).
    struct Contact {
        bool down = false, changed = false;
        bool ignored = false;  // a screen's: it began beside the picture, or only woke iOS
        int x = 0, y = 0;
        int finger = -1;
        float nx = 0, ny = 0;
    } contacts[10];
    int mtSlot = 0;
    bool clickHeld = false, clicked = false;
    uint32_t click = 0;

    // Controllers.
    Axis lx, ly, rx, ry, lt, rt;
    int raw[ABS_CNT] = {};
    uint32_t padKeys = 0;
    bool l2 = false, r2 = false;
    uint32_t feedbackId = 0;
    uint32_t report[7] = {};

    // Pens.
    PenState pen;
    bool toolPen = false, toolRubber = false, tip = false, stylusButton = false;
    bool inRange = false, touching = false;
    float penX = 0, penY = 0;
};

Hub::Hub(std::string system, bool swapAltCmd, Host* host)
    : mSystem(std::move(system)), mSwapAltCmd(swapAltCmd), mHost(host) {}
Hub::~Hub() = default;

// ---- inventory ----

bool Hub::claimSlot(Device& d, int kind) {
    if (d.slot[kind] >= 0) return true;
    for (int s = 0; s < kSlotCount[kind]; s++) {
        bool used = false;
        for (auto& [id, other] : mDevices) used |= other->slot[kind] == s;
        if (used) continue;
        for (int n = 0;; n++) {
            d.uuid[kind] = uuidOf(d.caps, kind, n);
            bool taken = false;
            for (auto& [id, other] : mDevices) {
                taken |= other.get() != &d && other->slot[kind] >= 0 &&
                         other->uuid[kind] == d.uuid[kind];
            }
            if (!taken) break;
        }
        d.slot[kind] = s;
        return true;
    }
    return false;
}

// 'IDKB', 'IDMD' or 'IDGD': slot, DeviceInfo; all zero for a detach.
void Hub::announce(int kind, int slot, const Device* d) {
    if (mac()) return;  // macOS has the one keyboard of igsi-boot's, and a plain pointer
    struct {
        uint32_t magic, slot, vendor, product, flags;
        char uuid[40], name[128];
    } r = {};
    static_assert(sizeof r == 188);
    r.magic = kind == kKeyboardSlot ? kKeyboardDevice : kind == kMouseSlot ? kMouseDevice : kPadDevice;
    r.slot = slot;
    if (d) {
        const Caps& c = d->caps;
        r.vendor = c.vendor;
        r.product = c.product;
        if (kind == kKeyboardSlot) {
            static constexpr int kModifiers[] = {KEY_LEFTCTRL,  KEY_LEFTSHIFT,  KEY_LEFTALT,
                                                 KEY_LEFTMETA,  KEY_RIGHTCTRL,  KEY_RIGHTSHIFT,
                                                 KEY_RIGHTALT,  KEY_RIGHTMETA,  KEY_CAPSLOCK,
                                                 KEY_FN};
            r.flags = c.keys[KEY_LANGUAGE] ? 3 : 1;
            for (int i = 0; i < 10; i++) {
                if (c.keys[kModifiers[i]]) r.flags |= 1u << (8 + i);
            }
        } else if (kind == kMouseSlot) {
            const bool pad = d->roles & (kTrackpad | kPen);
            r.flags = 1 | (c.rel[REL_WHEEL] || pad ? 0x20 : 0) |
                      (c.rel[REL_HWHEEL] || pad ? 0x40 : 0) | d->buttonCount << 8;
        } else {
            r.slot = d->feedbackId;
            const bool paddles = c.keys[BTN_GRIPL] || c.keys[BTN_GRIPR] ||
                                 (c.vendor == 0x045e && c.keys[BTN_TRIGGER_HAPPY5]);
            r.flags = 1 | (paddles ? 1 << 5 : 0) | 1 << 9 | (c.rumble ? 2 : 0) << 10;
        }
        snprintf(r.uuid, sizeof r.uuid, "%s", d->uuid[kind].c_str());
        size_t n = std::min(c.name.size(), sizeof r.name - 1);
        while (n && (c.name.c_str()[n] & 0xc0) == 0x80) n--;  // no split characters
        memcpy(r.name, c.name.data(), n);
    }
    mHost->send(&r, sizeof r);
}

void Hub::publishMouse(Device& d) {
    if (d.mousePublished || mac() || !claimSlot(d, kMouseSlot)) return;
    d.mousePublished = true;
    announce(kMouseSlot, d.slot[kMouseSlot], &d);
}

void Hub::add(int id, const Caps& caps) {
    remove(id);
    auto owned = std::make_unique<Device>();
    Device& d = *owned;
    d.id = id;
    d.caps = caps;
    d.roles = roles(caps, mSystem);
    if (!d.roles) return;
    for (int i = 0; i < ABS_CNT; i++) d.raw[i] = caps.info[i].value;
    d.mtSlot = caps.info[ABS_MT_SLOT].value;  // the slot the next events are about
    mDevices.emplace(id, std::move(owned));

    // A touch controller's HID descriptor often has a keyboard nobody types on: announced, iOS
    // would take away the on-screen keyboard. So one that is part of a touchscreen is a
    // keyboard from its first key on (hidKey).
    auto together = [](const Device& a, const Device& b) {
        return !a.caps.phys.empty() && sibling(a.caps) == sibling(b.caps);
    };
    if (d.roles & kTouchscreen) {
        for (auto& [other, o] : mDevices) {
            if (!(o->roles & kKeyboard) || o->slot[kKeyboardSlot] < 0 || !together(d, *o)) continue;
            releaseKeys(*o);
            announce(kKeyboardSlot, o->slot[kKeyboardSlot], nullptr);
            o->slot[kKeyboardSlot] = -1;
        }
    }
    if (d.roles & kKeyboard) {
        bool screen = false;
        for (auto& [other, o] : mDevices) screen |= (o->roles & kTouchscreen) && together(d, *o);
        if (!screen && !mac() && claimSlot(d, kKeyboardSlot)) {
            announce(kKeyboardSlot, d.slot[kKeyboardSlot], &d);
        }
    }
    if (d.roles & (kMouse | kTrackpad)) {
        // A typing keyboard's mouse interface appears to iOS only once it is used.
        bool macros = d.roles & kKeyboard;
        for (auto& [other, o] : mDevices) {
            macros |= (o->roles & kKeyboard) && !d.caps.phys.empty() &&
                      sibling(o->caps) == sibling(d.caps);
        }
        if (!macros) publishMouse(d);
    }
    if ((d.roles & kGamepad) && claimSlot(d, kPadSlot)) {
        d.feedbackId = ++mGeneration << 8 | d.slot[kPadSlot];
        d.lx = axis(caps, ABS_X);
        d.ly = axis(caps, ABS_Y);
        const bool z = caps.abs[ABS_Z] && caps.abs[ABS_RZ], r = caps.abs[ABS_RX] && caps.abs[ABS_RY];
        int rx = -1, ry = -1, lt = -1, rt = -1;
        if (caps.abs[ABS_BRAKE] && caps.abs[ABS_GAS]) {
            lt = ABS_BRAKE, rt = ABS_GAS;
            rx = z ? ABS_Z : ABS_RX, ry = z ? ABS_RZ : ABS_RY;
        } else if (z && r) {
            // Linux's layout (xpad, hid-playstation): RX/RY the stick, Z/RZ the triggers.
            // A plain HID DualShock is the other way round; triggers rest at their low end.
            const bool swapped = resting(caps, ABS_RX) && resting(caps, ABS_RY) &&
                                 !(resting(caps, ABS_Z) && resting(caps, ABS_RZ));
            rx = swapped ? ABS_Z : ABS_RX, ry = swapped ? ABS_RZ : ABS_RY;
            lt = swapped ? ABS_RX : ABS_Z, rt = swapped ? ABS_RY : ABS_RZ;
        } else if (z || r) {
            rx = z ? ABS_Z : ABS_RX, ry = z ? ABS_RZ : ABS_RY;
        }
        if (rx >= 0) d.rx = axis(caps, rx), d.ry = axis(caps, ry);
        if (lt >= 0) d.lt = axis(caps, lt), d.rt = axis(caps, rt);
        announce(kPadSlot, d.slot[kPadSlot], &d);
        padSync(d, 0, true);
    }
}

void Hub::remove(int id) {
    auto it = mDevices.find(id);
    if (it == mDevices.end()) return;
    drop(*it->second);
    std::unique_ptr<Device> gone = std::move(it->second);
    mDevices.erase(it);
    for (int kind = 0; kind < kKinds; kind++) {
        if (gone->slot[kind] < 0) continue;
        announce(kind, kind == kPadSlot ? gone->feedbackId : gone->slot[kind], nullptr);
    }
}

void Hub::connected() {
    for (int kind = 0; kind < kKinds; kind++) {
        for (int s = 0; s < kSlotCount[kind]; s++) {
            const Device* d = nullptr;
            for (auto& [id, o] : mDevices) {
                if (o->slot[kind] == s && (kind != kMouseSlot || o->mousePublished)) d = o.get();
            }
            // Empty slots too: a device may have gone while there was no link.
            announce(kind, kind == kPadSlot && d ? d->feedbackId : s, d);
        }
    }
    for (auto& [id, d] : mDevices) {
        if (d->slot[kPadSlot] >= 0) padSync(*d, 0, true);
    }
}

void Hub::disconnected() {
    for (auto& [id, d] : mDevices) {
        d->held.clear();
        d->mouseKeys = d->mouseSent = d->click = 0;
        d->clickHeld = d->clicked = d->inRange = d->touching = false;
        for (auto& c : d->contacts) {
            c.finger = -1;
            c.changed = c.down;
            c.ignored = c.down && (d->roles & kTouchscreen);  // its down went to the old link
        }
        padReset(*d);
        if (d->roles & kGamepad) mHost->rumble(id, 0, 0, 0);
    }
    mShared.clear();
    mPointerSent = 0;
}

void Hub::drop(Device& d) {
    releaseKeys(d);
    if (!(d.roles & kPen) && (d.mouseSent || d.click)) {
        d.mouseKeys = d.click = 0;
        buttons(d, 0, 0, 0, 0, 0, 0);
    }
    if (d.roles & kTrackpad) trackpadCancel(d);
    if (d.roles & kTouchscreen) touchCancel(d);
    if (d.roles & kPen) penCancel(d);
    if (d.slot[kPadSlot] >= 0) {
        padReset(d);
        padSync(d, 0, true);
    }
}

void Hub::feedback(const uint32_t h[4]) {
    if (h[0] == kLeds) {
        for (auto& [id, d] : mDevices) {
            // A Mac's indicators are its one keyboard's: every keyboard shows them.
            if ((d->roles & kKeyboard) && (mac() ? h[1] == 0 : d->slot[kKeyboardSlot] == int(h[1]))) {
                mHost->leds(id, h[2] & 7);
            }
        }
    } else if (h[0] == kPadMotors) {
        for (auto& [id, d] : mDevices) {
            if (d->slot[kPadSlot] < 0 || d->feedbackId != h[3] || !d->caps.rumble) continue;
            // Motors: 0 left handle (the strong one), 1 right, 2 and 3 the triggers'.
            uint16_t level[2] = {uint16_t((h[1] & 0xff) * 257), uint16_t((h[1] >> 8 & 0xff) * 257)};
            uint16_t ms = 0;
            if (h[2] && !level[0] && !level[1]) {  // a pulse with nothing sustained
                const uint16_t amplitude = (h[2] & 0xff) * 257;
                level[(h[2] >> 8) & 1] = amplitude;
                ms = 35;
            }
            mHost->rumble(id, level[0], level[1], ms);
        }
    }
}

// ---- keys ----

// A key of a keyboard's, to iOS as that keyboard's, to macOS as its own.
void Hub::hidKey(Device& d, uint32_t usage, bool down, uint64_t nanos) {
    const uint32_t page = usage >> 16, id = usage & 0xffff;
    if (!mac() && down && (d.roles & kKeyboard) && d.slot[kKeyboardSlot] < 0 &&
        claimSlot(d, kKeyboardSlot)) {
        announce(kKeyboardSlot, d.slot[kKeyboardSlot], &d);
    }
    if (!mac() && d.slot[kKeyboardSlot] >= 0) {
        Packet p(nanos);
        p.put({kKeyboardKey, uint32_t(d.slot[kKeyboardSlot]), page, id, down});
        p.send(mHost);
        return;
    }
    if (page != kKeyboardPage && page != kConsumerPage) return;  // 'IDKY' knows no other
    int& holders = mShared[usage];
    if (down ? holders++ > 0 : --holders > 0) return;
    Packet p;
    p.put({kKey, page, id, down, 0});
    p.send(mHost);
}

void Hub::key(Device& d, int code, bool down, uint64_t nanos) {
    if (down) {
        if (d.held.count(code)) return;
        uint32_t usage = usageOf(code);
        // Media nodes have no keyboard behind them: only their media keys are taken.
        if (!usage || (!(d.roles & kKeyboard) && usage >> 16 != kConsumerPage)) return;
        if (mac() && mSwapAltCmd) {
            static constexpr uint32_t kSwap[][2] = {{0xE2, 0xE3}, {0xE6, 0xE7}};
            for (const auto& s : kSwap) {
                const uint32_t alt = kKeyboardPage << 16 | s[0], cmd = kKeyboardPage << 16 | s[1];
                if (usage == alt) usage = cmd;
                else if (usage == cmd) usage = alt;
            }
        }
        bool duplicate = false;  // two keys of one usage: one press
        for (const auto& [c, u] : d.held) duplicate |= u == usage;
        d.held[code] = usage;
        if (!duplicate) hidKey(d, usage, true, nanos);
    } else {
        auto it = d.held.find(code);
        if (it == d.held.end()) return;
        const uint32_t usage = it->second;
        d.held.erase(it);
        for (const auto& [c, u] : d.held) {
            if (u == usage) return;
        }
        hidKey(d, usage, false, nanos);
    }
}

void Hub::releaseKeys(Device& d) {
    // Chords end before their modifiers.
    for (int pass = 0; pass < 2; pass++) {
        std::vector<int> codes;
        for (const auto& [code, usage] : d.held) {
            const bool modifier = usage == kFn || (usage >= (kKeyboardPage << 16 | 0xE0) &&
                                                   usage <= (kKeyboardPage << 16 | 0xE7));
            if (pass || !modifier) codes.push_back(code);
        }
        for (int code : codes) key(d, code, false, 0);
    }
}

// ---- mice ----

// A mouse's state and movement: right and down, the wheels right and up.
void Hub::buttons(Device& d, uint32_t mask, float dx, float dy, float sx, float sy,
                  uint64_t nanos) {
    // A trackpad's button goes where its movement ('IDTP') does, or no drag would hold it.
    if (mac() || (d.roles & kTrackpad)) {
        d.mouseSent = mask;
        uint32_t all = 0;
        for (auto& [id, o] : mDevices) {
            if (mac() || (o->roles & kTrackpad)) all |= o->mouseSent;
        }
        all &= 31;
        if (all != mPointerSent || dx || dy) {
            mPointerSent = all;
            Packet p(nanos);
            p.put({kPointer, all, 0, bitsOf(dx), bitsOf(dy)});  // relative panel pixels
            p.send(mHost);
        }
        if (sx || sy) {
            Packet p;  // macOS's wheel is positive down and right (PanelView, not "natural")
            p.put({kWheel, bitsOf(-3 * sy), bitsOf(3 * sx), 0, 0});
            p.send(mHost);
        }
        return;
    }
    if (mask == d.mouseSent && !dx && !dy && !sx && !sy) return;
    const uint32_t count = mask ? 32 - __builtin_clz(mask) : 0;
    const bool grew = count > d.buttonCount;
    d.buttonCount = std::max(d.buttonCount, count);
    if (!d.mousePublished) publishMouse(d);
    else if (grew) announce(kMouseSlot, d.slot[kMouseSlot], &d);
    if (d.slot[kMouseSlot] < 0) return;
    d.mouseSent = mask;
    Packet p(nanos);
    p.put({kMouseReport, uint32_t(d.slot[kMouseSlot]), mask, bitsOf(dx), bitsOf(dy), bitsOf(sx),
           bitsOf(sy), 0});
    p.send(mHost);
}

void Hub::mouseSync(Device& d, uint64_t nanos) {
    buttons(d, d.mouseKeys, d.dx, d.dy, d.hwheel, d.wheel, nanos);
    d.dx = d.dy = d.wheel = d.hwheel = 0;
}

// ---- trackpads ----
//
// ikernel has a trackpad of its own ('IDTP': two contacts, 0..1 across it), with tap to
// click, two fingers to scroll and tap to drag. Only the pad's own button is added here.

void Hub::trackpadSync(Device& d, uint64_t nanos) {
    uint32_t width = 0, height = 0;
    if (!mHost->pictureSize(&width, &height) || !width || !height) return;
    // ExternalTrackpad: equal distances across and down move the pointer equally.
    const input_absinfo &ax = d.caps.info[ABS_MT_POSITION_X], &ay = d.caps.info[ABS_MT_POSITION_Y];
    const float vw = float(ax.maximum - ax.minimum) / std::max(ax.resolution, 1);
    const float vh = float(ay.maximum - ay.minimum) / std::max(ay.resolution, 1);
    if (vw <= 0 || vh <= 0) return;
    const float aspect = float(width) / height;
    const float k = std::min(aspect / vw, 1 / vh);

    publishMouse(d);
    int down = 0;
    for (const auto& c : d.contacts) down += c.down;
    if (d.clickHeld && !d.click) {
        d.click = down >= 2 ? 2 : 1;  // two fingers on the pad: the secondary button
        d.clicked = true;
    } else if (!d.clickHeld) {
        d.click = 0;
    }

    Packet p(nanos);
    bool any = false;
    for (auto& c : d.contacts) {
        if (!c.changed) continue;
        c.changed = false;
        int phase = 1;
        if (c.down && c.finger < 0) {
            bool used[2] = {};
            for (const auto& o : d.contacts) {
                if (o.finger >= 0) used[o.finger] = true;
            }
            c.finger = !used[0] ? 0 : !used[1] ? 1 : -1;
            phase = 0;
        } else if (!c.down) {
            // A press of the pad was its click: this lift is no tap.
            phase = d.clicked ? 3 : 2;
        }
        if (c.finger < 0) continue;
        const float px = float(c.x - ax.minimum) / std::max(ax.resolution, 1);
        const float py = float(c.y - ay.minimum) / std::max(ay.resolution, 1);
        c.nx = std::clamp(0.5f + (px - vw / 2) * (k / aspect), 0.f, 1.f);
        c.ny = std::clamp(0.5f + (py - vh / 2) * k, 0.f, 1.f);
        p.put({kTrack, uint32_t(c.finger), uint32_t(phase), bitsOf(c.nx), bitsOf(c.ny)});
        any = true;
        if (!c.down) c.finger = -1;
    }
    if (any) p.send(mHost);
    buttons(d, d.click, 0, 0, 0, 0, nanos);
    if (!down && !d.clickHeld) d.clicked = false;
}

void Hub::trackpadCancel(Device& d) {
    Packet p;
    for (auto& c : d.contacts) {
        if (c.finger >= 0) p.put({kTrack, uint32_t(c.finger), 3, bitsOf(c.nx), bitsOf(c.ny)});
        c.down = c.changed = false;  // x and y stay: evdev reports only what changes
        c.finger = -1;
    }
    p.send(mHost);
}

// ---- touchscreens ----
//
// One that was plugged in: its touches are iOS's own ('IDTC'), placed where the external screen
// shows iOS's picture. An iPhone takes five fingers, and its own screen counts from 0 up.

int Hub::freeFinger() const {
    for (int finger : {3, 2, 1, 0, 4}) {  // 4 is also a pen's tip
        bool used = false;
        for (const auto& [id, o] : mDevices) {
            used |= finger == int(kFinger) && (o->roles & kPen) && o->touching;
            if (!(o->roles & kTouchscreen)) continue;
            for (const auto& c : o->contacts) used |= c.finger == finger;
        }
        if (!used) return finger;
    }
    return -1;
}

void Hub::touchSync(Device& d, uint64_t nanos) {
    const Caps& caps = d.caps;
    const bool mt = caps.abs[ABS_MT_POSITION_X];
    const input_absinfo& ax = caps.info[mt ? ABS_MT_POSITION_X : ABS_X];
    const input_absinfo& ay = caps.info[mt ? ABS_MT_POSITION_Y : ABS_Y];
    if (ax.maximum <= ax.minimum || ay.maximum <= ay.minimum) return;
    Packet p(nanos);
    bool any = false;
    for (auto& c : d.contacts) {
        if (!c.changed) continue;
        c.changed = false;
        const bool starts = c.down && c.finger < 0 && !c.ignored;
        if (starts && !mac() && mHost->wakes(nanos)) c.ignored = true;
        if (c.ignored || (!c.down && c.finger < 0)) {
            c.ignored &= c.down;
            continue;
        }
        float x = c.nx, y = c.ny;
        int turns = 0;
        bool inside = false;
        const bool placed = mHost->screenToPicture(true, unit(ax, c.x), unit(ay, c.y), &x, &y,
                                                   &turns, &inside);
        uint32_t phase = 1;
        if (starts) {
            if (placed && inside) c.finger = freeFinger();
            if (c.finger < 0) {
                c.ignored = true;
                continue;
            }
            phase = 0;
        } else if (!c.down) {
            phase = 2;
        }
        if (placed) c.nx = x, c.ny = y;
        if (mac()) {  // macOS has no touchscreen: the first finger is its pointer, held down
            if (c.finger == 3) penPointer(d, c.down ? 1 : 0, c.nx, c.ny, nanos);
        } else {
            p.put({kTouch, uint32_t(c.finger), phase, bitsOf(c.nx), bitsOf(c.ny)});
            any = true;
        }
        if (!c.down) c.finger = -1;
    }
    if (any) p.send(mHost);
}

void Hub::touchCancel(Device& d) {
    Packet p;
    for (auto& c : d.contacts) {
        if (c.finger >= 0 && !mac()) {
            p.put({kTouch, uint32_t(c.finger), 3, bitsOf(c.nx), bitsOf(c.ny)});
        }
        c.down = c.changed = c.ignored = false;
        c.finger = -1;
    }
    p.send(mHost);
    if (mac() && d.mouseSent) penPointer(d, 0, d.penX, d.penY, 0);
}

// ---- controllers ----

void Hub::padReset(Device& d) {
    d.padKeys = 0;
    d.l2 = d.r2 = false;
    for (const Axis* a : {&d.lx, &d.ly, &d.rx, &d.ry}) {
        if (a->code >= 0) d.raw[a->code] = int(a->center);
    }
    for (const Axis* a : {&d.lt, &d.rt}) {
        if (a->code >= 0) d.raw[a->code] = int(a->min);
    }
    d.raw[ABS_HAT0X] = d.raw[ABS_HAT0Y] = 0;
}

void Hub::padSync(Device& d, uint64_t nanos, bool force) {
    auto value = [&](const Axis& a) { return a.code < 0 ? 0 : d.raw[a.code]; };
    uint32_t mask = d.padKeys;
    if (d.raw[ABS_HAT0X] < 0) mask |= 1 << 14;
    if (d.raw[ABS_HAT0X] > 0) mask |= 1 << 15;
    if (d.raw[ABS_HAT0Y] < 0) mask |= 1 << 12;
    if (d.raw[ABS_HAT0Y] > 0) mask |= 1 << 13;
    // Some pads report a trigger both ways: the button counts only without the axis.
    const float lt = d.lt.code >= 0 ? d.lt.trigger(value(d.lt)) : d.l2;
    const float rt = d.rt.code >= 0 ? d.rt.trigger(value(d.rt)) : d.r2;
    const uint32_t report[7] = {mask,
                                bitsOf(d.lx.stick(value(d.lx))),
                                bitsOf(-d.ly.stick(value(d.ly)) + 0.f),  // no -0
                                bitsOf(d.rx.stick(value(d.rx))),
                                bitsOf(-d.ry.stick(value(d.ry)) + 0.f),
                                bitsOf(lt),
                                bitsOf(rt)};
    if (!force && !memcmp(report, d.report, sizeof report)) return;
    memcpy(d.report, report, sizeof report);
    Packet p(nanos);
    p.put({kPad, uint32_t(d.slot[kPadSlot]) << 24 | report[0], report[1], report[2], report[3],
           report[4], report[5], report[6]});
    p.send(mHost);
}

namespace {

uint32_t padButton(const Caps& c, int code) {
    // Positions, not labels. hid-playstation and hid-nintendo say where a button is; xpad
    // and plain HID pads name BTN_X (= BTN_NORTH) the one on the left.
    const bool positional = c.vendor == 0x054c || c.vendor == 0x057e;
    switch (code) {
        case BTN_SOUTH: return 1;
        case BTN_EAST: return 1 << 1;
        case BTN_NORTH: return positional ? 1 << 3 : 1 << 2;
        case BTN_WEST: return positional ? 1 << 2 : 1 << 3;
        case BTN_TL: return 1 << 4;
        case BTN_TR: return 1 << 5;
        case BTN_THUMBL: return 1 << 8;
        case BTN_THUMBR: return 1 << 9;
        case BTN_DPAD_UP: return 1 << 12;
        case BTN_DPAD_DOWN: return 1 << 13;
        case BTN_DPAD_LEFT: return 1 << 14;
        case BTN_DPAD_RIGHT: return 1 << 15;
        case BTN_START: return 1 << 16;
        case BTN_SELECT:
        case KEY_BACK: return 1 << 17;
        case BTN_MODE:
        case KEY_HOMEPAGE: return 1 << 18;
        case KEY_RECORD: return 1 << 19;
        case BTN_Z: return c.vendor == 0x057e ? 1 << 19 : 0;  // Capture
        // Paddles (GamepadInput.paddle).
        case BTN_GRIPR: return 1 << 20;
        case BTN_GRIPR2: return 1 << 21;
        case BTN_GRIPL: return 1 << 22;
        case BTN_GRIPL2: return 1 << 23;
    }
    if (c.vendor == 0x045e && code >= BTN_TRIGGER_HAPPY5 && code <= BTN_TRIGGER_HAPPY8) {
        return 1 << (20 + code - BTN_TRIGGER_HAPPY5);
    }
    // xpad's D-pad on pads that report it as buttons.
    switch (code) {
        case BTN_TRIGGER_HAPPY1: return 1 << 14;
        case BTN_TRIGGER_HAPPY2: return 1 << 15;
        case BTN_TRIGGER_HAPPY3: return 1 << 12;
        case BTN_TRIGGER_HAPPY4: return 1 << 13;
    }
    return 0;
}

}  // namespace

// ---- pens ----

// An absolute pointer report, 0..1 across iOS's picture.
void Hub::penPointer(Device& d, uint32_t mask, float x, float y, uint64_t nanos) {
    Packet p(nanos);
    p.put({kPointer, mask, 1, bitsOf(x), bitsOf(y)});
    p.send(mHost);
    d.mouseSent = mask;
}

void Hub::penSync(Device& d, uint64_t nanos) {
    const Caps& c = d.caps;
    const bool range = d.toolPen || d.toolRubber || d.tip;
    const bool touch = range && d.tip;
    float x = d.penX, y = d.penY;
    int turns = 0;
    if (range) {
        x = unit(c.info[ABS_X], d.raw[ABS_X]);
        y = unit(c.info[ABS_Y], d.raw[ABS_Y]);
        // A pen on the screen is where it looks; a tablet of its own spans iOS's picture.
        bool inside;
        if (c.props[INPUT_PROP_DIRECT] &&
            !mHost->screenToPicture(external(c), x, y, &x, &y, &turns, &inside)) {
            return;
        }
    }
    const bool click = d.pen.button(nanos, d.stylusButton, touch);
    const bool enter = range && !d.inRange, down = touch && !d.touching;
    const bool up = !touch && d.touching, exit = !range && d.inRange;

    if (mSystem == "pad") {
        // Android's tilt and orientation of the two tilt axes, in degrees.
        float tilt = 0, azimuth = 0;
        if (c.abs[ABS_TILT_X] && c.abs[ABS_TILT_Y]) {
            auto angle = [&](int code) {
                const input_absinfo& i = c.info[code];
                return (d.raw[code] - (i.minimum + i.maximum) / 2.f) * float(M_PI / 180);
            };
            const float tx = angle(ABS_TILT_X), ty = angle(ABS_TILT_Y);
            tilt = std::min(float(M_PI / 2), acosf(cosf(tx) * cosf(ty)));
            azimuth = fmodf(atan2f(-sinf(tx), sinf(ty)) + (1 + turns) * float(M_PI / 2) +
                                    float(2 * M_PI),
                            float(2 * M_PI));
        }
        const float pressure = !touch ? 0 : c.abs[ABS_PRESSURE]
                                       ? unit(c.info[ABS_PRESSURE], d.raw[ABS_PRESSURE])
                                       : 1;
        auto stylus = [&](uint32_t phase, uint32_t flags) {
            if (d.toolRubber) flags |= 4;
            Packet p(nanos);
            p.put({kPenPose, bitsOf(pressure), bitsOf(tilt), bitsOf(azimuth), flags});
            p.put({kPenReport, phase, flags, bitsOf(x), bitsOf(y)});
            p.send(mHost);
        };
        if (enter && !touch) stylus(0, 1);
        if (down) stylus(3, 3);
        else if (touch) stylus(4, 3);
        else if (up) stylus(5, range ? 1 : 0);
        else if (range && !enter) stylus(1, 1);
        if (exit) stylus(2, 0);
        if (click) {
            Packet p(nanos);  // the Pencil's double-tap
            p.put({kPenReport, 7, 0, bitsOf(x), bitsOf(y)});
            p.send(mHost);
        }
    } else {
        // A mouse, on an iPhone or a Mac, which take no Pencil.
        if (range) publishMouse(d);  // iOS draws a pointer only for a connected mouse
        if (down) d.pen.rightStroke = d.stylusButton;
        const bool right = d.pen.rightStroke;
        if (mac()) {
            if (range || up) penPointer(d, touch ? (right ? 2 : 1) : 0, x, y, nanos);
        } else if (right && (touch || up)) {
            penPointer(d, touch ? 2 : 0, x, y, nanos);
        } else if (touch || up) {  // the tip is a finger
            Packet p(nanos);
            p.put({kTouch, kFinger, uint32_t(down ? 0 : up ? 2 : 1), bitsOf(x), bitsOf(y)});
            p.send(mHost);
        } else if (range) {
            penPointer(d, 0, x, y, nanos);
        }
        if (up) d.pen.rightStroke = false;
        if (click) {
            penPointer(d, 2, x, y, nanos);
            penPointer(d, 0, x, y, nanos);
        }
    }
    d.inRange = range;
    d.touching = touch;
    d.penX = x;
    d.penY = y;
}

void Hub::penCancel(Device& d) {
    if (mSystem == "pad") {
        if (d.inRange) {
            Packet p;
            p.put({kPenReport, uint32_t(d.touching ? 6 : 2), 0, bitsOf(d.penX), bitsOf(d.penY)});
            p.send(mHost);
        }
    } else {
        if (d.touching && !mac() && !d.pen.rightStroke) {
            Packet p;
            p.put({kTouch, kFinger, 3, bitsOf(d.penX), bitsOf(d.penY)});
            p.send(mHost);
        }
        if (d.mouseSent) penPointer(d, 0, d.penX, d.penY, 0);
    }
    d.inRange = d.touching = false;
    d.pen = {};
}

// ---- events ----

void Hub::event(int id, const input_event& e) {
    auto it = mDevices.find(id);
    if (it == mDevices.end()) return;
    Device& d = *it->second;
    const uint64_t nanos = uint64_t(e.input_event_sec) * 1000000000ull +
                           e.input_event_usec * 1000ull;
    if (d.dropped) {
        if (e.type == EV_SYN && e.code == SYN_REPORT) d.dropped = false;
        return;
    }
    if (e.type == EV_SYN && e.code == SYN_DROPPED) {
        drop(d);  // releases may be lost: let go of everything
        d.dx = d.dy = d.wheel = d.hwheel = 0;
        d.toolPen = d.toolRubber = d.tip = d.stylusButton = d.clickHeld = false;
        d.dropped = true;
        return;
    }
    if (e.type == EV_KEY) {
        if (e.value > 1) return;  // auto-repeat: iOS repeats for itself
        const bool down = e.value;
        if (d.roles & kGamepad) {
            if (e.code == BTN_TL2) d.l2 = down;
            else if (e.code == BTN_TR2) d.r2 = down;
            else if (const uint32_t bit = padButton(d.caps, e.code)) {
                d.padKeys = down ? d.padKeys | bit : d.padKeys & ~bit;
            }
        } else if (d.roles & kPen) {
            if (e.code == BTN_TOOL_PEN) d.toolPen = down;
            else if (e.code == BTN_TOOL_RUBBER) d.toolRubber = down;
            else if (e.code == BTN_TOUCH) d.tip = down;
            else if (e.code == BTN_STYLUS || e.code == BTN_STYLUS2) d.stylusButton = down;
        } else if (d.roles & kTrackpad) {
            if (e.code == BTN_LEFT) d.clickHeld = down;
        } else if (d.roles & kTouchscreen) {
            // A screen without multitouch says when its one finger is down with BTN_TOUCH.
            if (e.code == BTN_TOUCH && !d.caps.abs[ABS_MT_POSITION_X]) {
                d.contacts[0].down = down;
                d.contacts[0].changed = true;
            }
        } else if ((d.roles & kMouse) && e.code >= BTN_LEFT && e.code <= BTN_TASK) {
            const uint32_t bit = 1u << (e.code - BTN_LEFT);
            d.mouseKeys = down ? d.mouseKeys | bit : d.mouseKeys & ~bit;
        } else if (d.roles & (kKeyboard | kMedia)) {
            key(d, e.code, down, nanos);
        }
    } else if (e.type == EV_REL) {
        if (!(d.roles & kMouse)) return;
        if (e.code == REL_X) d.dx += e.value;
        else if (e.code == REL_Y) d.dy += e.value;
        else if (e.code == REL_WHEEL) d.wheel += e.value;
        else if (e.code == REL_HWHEEL) d.hwheel += e.value;
    } else if (e.type == EV_ABS && e.code < ABS_CNT) {
        d.raw[e.code] = e.value;
        if (!(d.roles & (kTrackpad | kTouchscreen))) return;
        if ((d.roles & kTouchscreen) && !d.caps.abs[ABS_MT_POSITION_X]) {
            if (e.code != ABS_X && e.code != ABS_Y) return;
            (e.code == ABS_X ? d.contacts[0].x : d.contacts[0].y) = e.value;
            d.contacts[0].changed = true;
            return;
        }
        if (e.code == ABS_MT_SLOT) {
            d.mtSlot = e.value;
            return;
        }
        if (d.mtSlot < 0 || d.mtSlot >= 10) return;
        auto& c = d.contacts[d.mtSlot];
        if (e.code == ABS_MT_TRACKING_ID) c.down = e.value >= 0;
        else if (e.code == ABS_MT_POSITION_X) c.x = e.value;
        else if (e.code == ABS_MT_POSITION_Y) c.y = e.value;
        else return;
        c.changed = true;
    } else if (e.type == EV_SYN && e.code == SYN_REPORT) {
        if (d.roles & kMouse) mouseSync(d, nanos);
        if (d.roles & kTrackpad) trackpadSync(d, nanos);
        if (d.roles & kTouchscreen) touchSync(d, nanos);
        if (d.slot[kPadSlot] >= 0) padSync(d, nanos, false);
        if (d.roles & kPen) penSync(d, nanos);
    }
}

}  // namespace igsi::input
