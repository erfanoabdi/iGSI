// SPDX-License-Identifier: GPL-3.0-or-later
//
// Which connections the controller has, read from the events it sends. Plain C++, so that
// connections_test.cpp runs anywhere.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <set>

namespace igsi::bluetooth {

class Connections {
  public:
    // One HCI event, without its H4 type.
    void event(const uint8_t* p, size_t n) {
        if (n < 2 || p[1] + 2u > n) return;
        if (p[0] == 0x03 && n >= 5) {  // Connection Complete
            opened(p + 2);
        } else if (p[0] == 0x05 && n >= 5) {  // Disconnection Complete
            if (!p[2]) mHandles.erase(handle(p + 3));
        } else if (p[0] == 0x0e && n >= 6 && p[3] == 0x03 && p[4] == 0x0c) {  // Reset, done
            if (!p[5]) mHandles.clear();
        } else if (p[0] == 0x3e && n >= 6 && (p[2] == 0x01 || p[2] == 0x0a || p[2] == 0x29)) {
            opened(p + 3);  // LE Connection Complete, and the Enhanced ones
        }
    }

    bool any() const { return !mHandles.empty(); }
    void clear() { mHandles.clear(); }

  private:
    static uint16_t handle(const uint8_t* p) { return (p[0] | p[1] << 8) & 0x0fff; }
    void opened(const uint8_t* status) {
        if (!status[0]) mHandles.insert(handle(status + 1));
    }

    std::set<uint16_t> mHandles;
};

}  // namespace igsi::bluetooth
