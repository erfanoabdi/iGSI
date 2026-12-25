// SPDX-License-Identifier: GPL-3.0-or-later
// QMI's position service (PDS). Positions are Android's (igsi-location), so the modem's takes
// what it is told and never has a fix; but locationd resets the modem when it is refused, or
// when the state it reads is not the one it set. Pure: modem/qmux_test.cpp.
#pragma once
#include "qmux.h"

namespace igsi::modem {

class Position {
  public:
    Message answer(const Message& request) {
        Message r = request;
        r.tlvs.clear();
        result(r.tlvs);
        if (request.id == 0x0021) {  // set service state: 1 starts tracking
            const Bytes on = find(request.tlvs, 0x01);
            if (on.size() == 1) tracking_ = on[0] != 0;
        }
        // Get service state: GPS enabled, and the tracking session inactive (1) or active (2).
        if (request.id == 0x0020) tlv(r.tlvs, 0x01, {1, static_cast<uint8_t>(tracking_ ? 2 : 1)});
        return r;
    }

  private:
    bool tracking_ = false;
};

}  // namespace igsi::modem
