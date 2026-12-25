// SPDX-License-Identifier: GPL-3.0-or-later
//
// connections.h: m igsi-bluetooth-test, or with any C++17 compiler on its own.
#include "connections.h"

#include <assert.h>
#include <stdio.h>

#include <memory>
#include <vector>

int main() {
    igsi::bluetooth::Connections c;
    auto event = [&](std::vector<uint8_t> e) {
        // On the heap at its exact size, for the address sanitizer.
        std::unique_ptr<uint8_t[]> p(new uint8_t[e.size()]);
        for (size_t i = 0; i < e.size(); i++) p[i] = e[i];
        c.event(p.get(), e.size());
        return c.any();
    };
    assert(!event({0x03, 11, 4, 0x01, 0, 1, 2, 3, 4, 5, 6, 1, 0}));  // failed: page timeout
    assert(event({0x03, 11, 0, 0x01, 0, 1, 2, 3, 4, 5, 6, 1, 0}));
    assert(event({0x3e, 19, 0x01, 0, 0x40, 0, 0, 1, 1, 2, 3, 4, 5, 6, 0x18, 0, 0, 0, 0x2a, 0, 0}));
    assert(event({0x05, 4, 0, 0x01, 0, 0x13}));     // the LE one is left
    assert(event({0x05, 4, 0x0c, 0x40, 0, 0x13}));  // not disconnected
    assert(!event({0x05, 4, 0, 0x40, 0, 0x13}));
    assert(event({0x3e, 31, 0x0a, 0, 0x41, 0, 0, 1, 1, 2, 3, 4, 5, 6, 0, 0, 0, 0, 0, 0, 0, 0,
                  0, 0, 0, 0, 0x18, 0, 0, 0, 0x2a, 0, 0}));
    assert(event({0x0e, 4, 1, 0x03, 0x0c, 1}));  // a reset that failed
    assert(!event({0x0e, 4, 1, 0x03, 0x0c, 0}));
    // A headset's voice link: CVSD, then transparent data.
    auto sync = [&](uint8_t status, uint8_t handle, uint8_t air) {
        event({0x2c, 17, status, handle, 0, 6, 5, 4, 3, 2, 0xa1, 2, 12, 2, 60, 0, 60, 0, air});
        return c.sco();
    };
    assert(sync(0x10, 0x50, 2).empty());  // failed
    assert(sync(0, 0x50, 2) == "A1:02:03:04:05:06 nb" && c.any());
    event({0x05, 4, 0, 0x41, 0, 0x13});  // another link
    assert(!c.sco().empty());
    event({0x05, 4, 0, 0x50, 0, 0x13});
    assert(c.sco().empty() && !c.any());
    assert(sync(0, 0x51, 3) == "A1:02:03:04:05:06 wb");
    event({0x0e, 4, 1, 0x03, 0x0c, 0});  // a reset ends it
    assert(c.sco().empty());
    // Cut short.
    event({0x2c, 5, 0, 0x50, 0, 1, 2});
    assert(c.sco().empty());
    // Advertising reports are none; cut events are not read past their end.
    assert(!event({0x3e, 4, 0x02, 0, 0x40, 0}));
    for (uint8_t code : {0x03, 0x05, 0x0e, 0x2c, 0x3e}) {
        for (size_t n = 0; n < 6; n++) {
            std::vector<uint8_t> e(n, 0);
            if (n) e[0] = code;
            if (n > 1) e[1] = static_cast<uint8_t>(n - 2);
            if (n > 2 && code == 0x3e) e[2] = 0x01;
            event(e);
            if (n > 1) e[1] = 200;
            event(e);
        }
    }
    puts("ok");
}
