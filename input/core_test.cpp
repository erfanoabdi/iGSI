// SPDX-License-Identifier: GPL-3.0-or-later
// core.h's records for made-up devices' events: m igsi_input_test, or any C++17 compiler on
// Linux (c++ -std=c++17 core.cpp core_test.cpp).

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <vector>

#include "core.h"

using namespace igsi::input;

static int gFailed = 0;
#define EXPECT(x) \
    do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); gFailed++; } } while (0)

static uint32_t id(const char* s) {
    uint32_t v;
    memcpy(&v, s, 4);
    return v;
}
static float f(uint32_t u) {
    float v;
    memcpy(&v, &u, 4);
    return v;
}

// The records sent, the times left out.
struct Sink : Host {
    std::vector<std::vector<uint32_t>> records;
    uint32_t led = 99;
    uint16_t strong = 0, weak = 0;
    void send(const void* data, size_t size) override {
        const uint32_t* w = static_cast<const uint32_t*>(data);
        for (size_t i = 0; i < size / 4;) {
            const uint32_t m = w[i];
            size_t n = 5;
            if (m == id("IDKB") || m == id("IDMD") || m == id("IDGD")) n = 47;
            if (m == id("IDMR") || m == id("IDGP")) n = 8;
            if (m != id("IDTM")) records.emplace_back(w + i, w + i + n);
            i += n;
        }
    }
    bool pictureSize(uint32_t* w, uint32_t* h) override { return *w = 1170, *h = 2532, true; }
    bool asleep = false;
    // The picture covers the middle half of the screen's width.
    bool screenToPicture(bool external, float u, float v, float* x, float* y, int* turns,
                         bool* inside) override {
        if (external) u = u * 2 - 0.5f;
        *inside = u >= 0 && u <= 1;
        *x = u < 0 ? 0 : u > 1 ? 1 : u;
        return *y = v, *turns = 0, true;
    }
    bool wakes(uint64_t) override { return asleep; }
    void leds(int, uint32_t mask) override { led = mask; }
    void rumble(int, uint16_t s, uint16_t w, uint16_t) override { strong = s, weak = w; }
    std::vector<std::vector<uint32_t>> take() {
        auto r = records;
        records.clear();
        return r;
    }
};

static void ev(Hub& h, int dev, int type, int code, int value) {
    input_event e = {};
    e.type = type, e.code = code, e.value = value;
    h.event(dev, e);
}
static void syn(Hub& h, int dev) { ev(h, dev, EV_SYN, SYN_REPORT, 0); }

static void range(Caps& c, int code, int min, int max, int value = 0, int res = 0) {
    c.abs[code] = true;
    c.info[code].minimum = min, c.info[code].maximum = max, c.info[code].value = value;
    c.info[code].resolution = res;
}

static Caps keyboard() {
    Caps c;
    c.bus = 3, c.name = "Keys", c.phys = "usb-1/input0";
    for (int k : {KEY_Q, KEY_A, KEY_Z, KEY_C, KEY_LEFTCTRL, KEY_LEFTALT, KEY_CAPSLOCK}) c.keys[k] = true;
    return c;
}
static Caps mouse() {
    Caps c;
    c.bus = 3, c.name = "Mouse", c.phys = "usb-2/input0";
    c.keys[BTN_LEFT] = c.rel[REL_X] = c.rel[REL_Y] = c.rel[REL_WHEEL] = true;
    return c;
}
static Caps pad() {
    Caps c;
    c.bus = 3, c.vendor = 0x045e, c.name = "Pad", c.rumble = true;
    c.keys[BTN_SOUTH] = true;
    range(c, ABS_X, -32768, 32767), range(c, ABS_Y, -32768, 32767);
    range(c, ABS_RX, -32768, 32767), range(c, ABS_RY, -32768, 32767);
    range(c, ABS_Z, 0, 255), range(c, ABS_RZ, 0, 255);
    return c;
}

static void testRoles() {
    EXPECT(roles(keyboard(), "") == kKeyboard);
    EXPECT(roles(mouse(), "mac") == kMouse);
    EXPECT(roles(pad(), "") == kGamepad);
    EXPECT(roles(pad(), "mac") == 0);
    EXPECT(roles(keyboard(), "watch") == 0);
    Caps builtIn = keyboard();
    builtIn.bus = 0x19;
    EXPECT(roles(builtIn, "") == 0);
    Caps touch;  // the phone's screen, which reports a pen too
    touch.keys[BTN_TOOL_PEN] = touch.props[INPUT_PROP_DIRECT] = true;
    range(touch, ABS_X, 0, 100), range(touch, ABS_Y, 0, 100), range(touch, ABS_MT_POSITION_X, 0, 100);
    EXPECT(roles(touch, "") == 0);
    touch.keys[BTN_SOUTH] = true;  // a gesture's code
    EXPECT(roles(touch, "") == 0);
    Caps buttons = pad();
    buttons.bus = 0x19;
    EXPECT(roles(buttons, "") == kGamepad);  // a handheld's own controller
    buttons.keys[KEY_POWER] = true;
    EXPECT(roles(buttons, "") == 0);
}

static void testKeyboard() {
    Sink s;
    Hub h("", false, &s);
    h.add(1, keyboard());
    auto r = s.take();
    EXPECT(r.size() == 1 && r[0][0] == id("IDKB") && r[0][1] == 0 && (r[0][4] & 1));
    EXPECT(r[0][4] == (1u | 1u << 8 | 1u << 10 | 1u << 16));  // Ctrl, Alt, Caps
    ev(h, 1, EV_KEY, KEY_A, 1);
    ev(h, 1, EV_KEY, KEY_A, 2);  // repeat: iOS's own
    ev(h, 1, EV_KEY, KEY_A, 0);
    r = s.take();
    EXPECT(r.size() == 2 && r[0][0] == id("IDKK") && r[0][2] == 7 && r[0][3] == 4 && r[0][4] == 1);
    EXPECT(r[1][4] == 0);
    // Unplugged with a chord held: the letter lifts before the modifier, then it detaches.
    ev(h, 1, EV_KEY, KEY_LEFTCTRL, 1);
    ev(h, 1, EV_KEY, KEY_C, 1);
    s.take();
    h.remove(1);
    r = s.take();
    EXPECT(r.size() == 3 && r[0][3] == 6 && r[1][3] == 0xE0 && r[2][0] == id("IDKB") && r[2][2] == 0 &&
           r[2][4] == 0);
}

static void testMacKeyboard() {
    Sink s;
    Hub h("mac", true, &s);
    h.add(1, keyboard());
    Caps second = keyboard();
    second.phys = "usb-3/input0";
    h.add(2, second);
    EXPECT(s.take().empty());  // no inventory on a Mac
    ev(h, 1, EV_KEY, KEY_LEFTALT, 1);  // swapped: Command
    ev(h, 2, EV_KEY, KEY_LEFTALT, 1);
    ev(h, 1, EV_KEY, KEY_LEFTALT, 0);
    auto r = s.take();
    EXPECT(r.size() == 1 && r[0][0] == id("IDKY") && r[0][2] == 0xE3 && r[0][3] == 1);
    ev(h, 2, EV_KEY, KEY_LEFTALT, 0);
    r = s.take();
    EXPECT(r.size() == 1 && r[0][3] == 0);
    const uint32_t lights[4] = {id("IDKL"), 0, 2, 0};
    h.feedback(lights);
    EXPECT(s.led == 2);
}

static void testMouse() {
    Sink s;
    Hub h("", false, &s);
    h.add(1, mouse());
    auto r = s.take();
    EXPECT(r.size() == 1 && r[0][0] == id("IDMD") && (r[0][4] >> 8) == 5 && (r[0][4] & 0x20));
    ev(h, 1, EV_REL, REL_X, 3), ev(h, 1, EV_REL, REL_Y, -2), ev(h, 1, EV_KEY, BTN_LEFT, 1), syn(h, 1);
    r = s.take();
    EXPECT(r.size() == 1 && r[0][0] == id("IDMR") && r[0][2] == 1 && f(r[0][3]) == 3 && f(r[0][4]) == -2);

    Hub mac("mac", false, &s);
    mac.add(1, mouse());
    ev(mac, 1, EV_REL, REL_X, 5), ev(mac, 1, EV_REL, REL_WHEEL, 1), syn(mac, 1);
    r = s.take();
    EXPECT(r.size() == 2 && r[0][0] == id("IDPT") && r[0][2] == 0 && f(r[0][3]) == 5);
    EXPECT(r[1][0] == id("IDCR") && f(r[1][1]) == -3);
}

// A keyboard's own mouse interface appears only when used.
static void testComposite() {
    Sink s;
    Hub h("", false, &s);
    h.add(1, keyboard());
    Caps m = mouse();
    m.phys = "usb-1/input1";
    h.add(2, m);
    EXPECT(s.take().size() == 1);
    ev(h, 2, EV_REL, REL_X, 1), syn(h, 2);
    auto r = s.take();
    EXPECT(r.size() == 2 && r[0][0] == id("IDMD") && r[1][0] == id("IDMR"));
}

static void testPad() {
    Sink s;
    Hub h("", false, &s);
    h.add(1, pad());
    auto r = s.take();
    EXPECT(r.size() == 2 && r[0][0] == id("IDGD") && r[1][0] == id("IDGP") && r[1][1] == 0);
    const uint32_t word = r[0][1];
    EXPECT(r[0][4] == (1u | 1u << 9 | 2u << 10));
    ev(h, 1, EV_KEY, BTN_NORTH, 1);  // xpad's BTN_X: the left one
    ev(h, 1, EV_ABS, ABS_Y, -32768), ev(h, 1, EV_ABS, ABS_Z, 255), ev(h, 1, EV_ABS, ABS_HAT0X, -1);
    syn(h, 1);
    r = s.take();
    EXPECT(r.size() == 1 && r[0][1] == (1u << 2 | 1u << 14));
    EXPECT(f(r[0][3]) == 1 && f(r[0][6]) == 1 && f(r[0][7]) == 0);
    const uint32_t shake[4] = {id("IDGV"), 0x80ff, 0, word};
    h.feedback(shake);
    EXPECT(s.strong == 0xffff && s.weak == 0x80 * 257);
    h.disconnected();
    h.connected();
    r = s.take();
    EXPECT(r.size() > 0 && r.back()[0] == id("IDGP") && r.back()[1] == 0 && f(r.back()[3]) == 0);
}

static void testTrackpad() {
    Caps c;
    c.bus = 3, c.name = "Pad";
    c.keys[BTN_TOOL_FINGER] = c.keys[BTN_LEFT] = true;
    range(c, ABS_MT_SLOT, 0, 4), range(c, ABS_MT_POSITION_X, 0, 1600, 0, 10);
    range(c, ABS_MT_POSITION_Y, 0, 1000, 0, 10);
    Sink s;
    Hub h("mac", false, &s);
    h.add(1, c);
    ev(h, 1, EV_ABS, ABS_MT_TRACKING_ID, 7), ev(h, 1, EV_ABS, ABS_MT_POSITION_X, 800),
            ev(h, 1, EV_ABS, ABS_MT_POSITION_Y, 500), syn(h, 1);
    auto r = s.take();
    EXPECT(r.size() == 1 && r[0][0] == id("IDTP") && r[0][1] == 0 && r[0][2] == 0);
    EXPECT(fabsf(f(r[0][3]) - 0.5f) < 0.01f && fabsf(f(r[0][4]) - 0.5f) < 0.01f);
    ev(h, 1, EV_KEY, BTN_LEFT, 1), syn(h, 1);
    r = s.take();
    EXPECT(r.size() == 1 && r[0][0] == id("IDPT") && r[0][1] == 1);
    ev(h, 1, EV_KEY, BTN_LEFT, 0), ev(h, 1, EV_ABS, ABS_MT_TRACKING_ID, -1), syn(h, 1);
    r = s.take();
    EXPECT(r.size() == 2 && r[0][2] == 3 && r[1][1] == 0);  // no tap after a press

    // On iOS too the button is the pointer's that the contacts move.
    Hub ios("", false, &s);
    ios.add(1, c);
    ev(ios, 1, EV_KEY, BTN_LEFT, 1), syn(ios, 1);
    r = s.take();
    EXPECT(r.size() == 2 && r[0][0] == id("IDMD") && r[1][0] == id("IDPT") && r[1][1] == 1);
    ios.remove(1);
    r = s.take();
    EXPECT(r.size() == 2 && r[0][0] == id("IDPT") && r[0][1] == 0 && r[1][0] == id("IDMD"));
}

static void testPen() {
    Caps c;
    c.bus = 3, c.name = "Tablet";
    c.keys[BTN_TOOL_PEN] = c.keys[BTN_TOUCH] = c.keys[BTN_STYLUS] = true;
    range(c, ABS_X, 0, 999), range(c, ABS_Y, 0, 999), range(c, ABS_PRESSURE, 0, 1023);
    Sink s;
    Hub ipad("pad", false, &s);
    ipad.add(1, c);
    ev(ipad, 1, EV_KEY, BTN_TOOL_PEN, 1), ev(ipad, 1, EV_ABS, ABS_X, 500), syn(ipad, 1);
    auto r = s.take();
    EXPECT(r.size() == 2 && r[0][0] == id("IDPA") && r[1][0] == id("IDPN") && r[1][1] == 0 && f(r[1][3]) == 0.5f);
    ev(ipad, 1, EV_KEY, BTN_TOUCH, 1), ev(ipad, 1, EV_ABS, ABS_PRESSURE, 512), syn(ipad, 1);
    r = s.take();
    EXPECT(r.size() == 2 && r[1][1] == 3 && r[1][2] == 3 && f(r[0][1]) == 0.5f);

    Hub phone("", false, &s);
    phone.add(1, c);
    ev(phone, 1, EV_KEY, BTN_TOOL_PEN, 1), ev(phone, 1, EV_KEY, BTN_TOUCH, 1), syn(phone, 1);
    r = s.take();
    EXPECT(r.size() == 2 && r[0][0] == id("IDMD") && r[1][0] == id("IDTC") && r[1][1] == 4 && r[1][2] == 0);
}

// A monitor's touch controller, as an ELAN reports itself: four nodes of one interface.
static Caps screen() {
    Caps c;
    c.bus = 3, c.vendor = 0x04f3, c.name = "Screen", c.phys = "usb-3.4/input0";
    c.keys[BTN_TOUCH] = c.props[INPUT_PROP_DIRECT] = true;
    range(c, ABS_X, 0, 999), range(c, ABS_Y, 0, 999), range(c, ABS_MT_SLOT, 0, 9);
    range(c, ABS_MT_POSITION_X, 0, 999), range(c, ABS_MT_POSITION_Y, 0, 999);
    range(c, ABS_MT_TRACKING_ID, 0, 65535);
    return c;
}

static void finger(Hub& h, int slot, int tracking, int x = -1, int y = -1) {
    ev(h, 1, EV_ABS, ABS_MT_SLOT, slot);
    if (tracking != -2) ev(h, 1, EV_ABS, ABS_MT_TRACKING_ID, tracking);
    if (x >= 0) ev(h, 1, EV_ABS, ABS_MT_POSITION_X, x);
    if (y >= 0) ev(h, 1, EV_ABS, ABS_MT_POSITION_Y, y);
    syn(h, 1);
}

static void testTouchscreen() {
    Caps panel = screen();
    panel.bus = 0x1c, panel.phys = "panel_ts/input0";
    EXPECT(roles(screen(), "") == kTouchscreen && roles(panel, "") == 0);
    EXPECT(roles(screen(), "tv") == 0 && roles(screen(), "watch") == 0);

    Sink s;
    Hub h("", false, &s);
    h.add(1, screen());
    finger(h, 0, 7, 500, 250);
    auto r = s.take();
    EXPECT(r.size() == 1 && r[0][0] == id("IDTC") && r[0][1] == 3 && r[0][2] == 0);
    EXPECT(f(r[0][3]) == 0.5f && f(r[0][4]) == 0.25f);
    // A second finger; the first drifts into the bar and stays at the picture's edge.
    finger(h, 1, 8, 500, 500), finger(h, 0, -2, 10);
    r = s.take();
    EXPECT(r.size() == 2 && r[0][1] == 2 && r[0][2] == 0 && r[1][1] == 3 && r[1][2] == 1);
    EXPECT(f(r[1][3]) == 0);
    finger(h, 0, -1), finger(h, 1, -1);
    r = s.take();
    EXPECT(r.size() == 2 && r[0][2] == 2 && r[1][2] == 2);
    // Beside the picture: nothing, also once it moves onto it.
    finger(h, 0, 9, 10, 10), finger(h, 0, -2, 500), finger(h, 0, -1);
    EXPECT(s.take().empty());
    // Unplugged while down: cancelled.
    finger(h, 0, 10, 500);
    s.take();
    h.remove(1);
    r = s.take();
    EXPECT(r.size() == 1 && r[0][0] == id("IDTC") && r[0][2] == 3);

    // On the Always-On display a touch only wakes.
    h.add(1, screen());
    s.asleep = true;
    finger(h, 0, 11, 500, 500), finger(h, 0, -2, 600), finger(h, 0, -1);
    EXPECT(s.take().empty());
    s.asleep = false;

    // Events lost: the finger is let go, and nothing until the next report.
    finger(h, 0, 12, 500, 500);
    s.take();
    ev(h, 1, EV_SYN, SYN_DROPPED, 0), syn(h, 1);
    r = s.take();
    EXPECT(r.size() == 1 && r[0][2] == 3);
}

// The keyboard of a touch controller's is one only once it types.
static void testScreenKeyboard() {
    Caps k = keyboard();
    k.phys = screen().phys;
    for (int screenFirst = 0; screenFirst < 2; screenFirst++) {
        Sink s;
        Hub h("", false, &s);
        if (screenFirst) h.add(1, screen());
        h.add(2, k);
        if (!screenFirst) h.add(1, screen());
        auto r = s.take();
        // Never announced, or announced and taken back.
        EXPECT(screenFirst ? r.empty() : r.size() == 2 && r[1][2] == 0 && r[1][3] == 0);
        ev(h, 2, EV_KEY, KEY_A, 1);
        r = s.take();
        EXPECT(r.size() == 2 && r[0][0] == id("IDKB") && r[1][0] == id("IDKK"));
    }
}

int main() {
    testRoles();
    testKeyboard();
    testMacKeyboard();
    testMouse();
    testComposite();
    testPad();
    testTrackpad();
    testPen();
    testTouchscreen();
    testScreenKeyboard();
    printf(gFailed ? "%d failed\n" : "all passed\n", gFailed);
    return gFailed != 0;
}
