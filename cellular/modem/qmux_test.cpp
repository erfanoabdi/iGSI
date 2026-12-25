// SPDX-License-Identifier: GPL-3.0-or-later
#include <assert.h>
#include <stdio.h>

#include "dms.h"
#include "pds.h"
#include "qmux.h"

using namespace igsi::modem;

int main() {
    // CTL get client id for DMS, transaction 3.
    const Bytes request{1, 0x0f, 0, 0, 0, 0, 0, 3, 0x22, 0, 4, 0, 1, 1, 0, 2};
    Message m;
    assert(parse(Bytes(request.begin(), request.begin() + 5), &m) == 0);
    assert(parse(request, &m) == 16);
    assert(m.service == kCtl && m.transaction == 3 && m.id == 0x22);
    assert(find(m.tlvs, 1) == Bytes{2});
    Control control;
    const Bytes answer = frame(control.answer(m));
    const Bytes want{1,    0x17, 0, 0x80, 0, 0, 1, 3, 0x22, 0, 12, 0,
                     2,    4,    0, 0,    0, 0, 0,  // result
                     1,    2,    0, 2,    1};
    assert(answer == want);
    // A service's request has a two-byte transaction.
    const Bytes dms{1, 0x0c, 0, 0, kDms, 1, 0, 0x34, 0x12, 0x25, 0, 0, 0};
    assert(parse(dms, &m) == 13);
    assert(m.transaction == 0x1234 && m.id == 0x25 && m.tlvs.empty());
    assert(parse(Bytes{2, 0, 0}, &m) == -1);
    // Each client gets the IMEI of the SIM it bound to (made-up numbers).
    Identity identity{"FW1", {"000000000000001", "000000000000002"}, {"01", "02"}};
    DeviceManagement device;
    auto ask = [&](uint16_t id, Bytes tlvs = {}) {
        Message request;
        request.service = kDms;
        request.client = 4;
        request.id = id;
        request.tlvs = tlvs;
        return device.answer(request, identity).tlvs;
    };
    assert(find(ask(0x25), 0x11).back() == '1');
    assert(find(ask(0x54, {1, 4, 0, 2, 0, 0, 0}), 0x02) == (Bytes{0, 0, 0, 0}));
    assert(find(ask(0x25), 0x11).back() == '2');
    assert(find(ask(0x23), 0x01) == (Bytes{'F', 'W', '1'}));
    assert(find(ask(0x24), 0x02)[0] == 1);
    // The position service reads back the tracking it was set to.
    Position position;
    auto pds = [&](uint16_t id, Bytes tlvs = {}) {
        Message request;
        request.service = kPds;
        request.id = id;
        request.tlvs = tlvs;
        return position.answer(request).tlvs;
    };
    assert(find(pds(0x20), 0x01) == (Bytes{1, 1}));
    pds(0x21, {1, 1, 0, 1});
    assert(find(pds(0x20), 0x01) == (Bytes{1, 2}));
    pds(0x21, {1, 1, 0, 0});
    assert(find(pds(0x20), 0x01) == (Bytes{1, 1}));
    printf("ok\n");
}
