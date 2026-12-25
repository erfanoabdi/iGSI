// SPDX-License-Identifier: GPL-3.0-or-later
// QMI's device management service: what the modem is, from the radio HAL. Message numbers and
// the subscription's values as iOS 27.2's libCommCenterMCommandDrivers has them; the TLVs as
// libqmi documents them. Pure: modem/qmux_test.cpp.
//
// The IMEIs are the phone's own. Nothing here logs them.
#pragma once
#include <string>

#include "qmux.h"

namespace igsi::modem {

// Of each SIM slot, as the radio HAL names them. Empty: not known.
struct Identity {
    std::string firmware;
    std::string imei[2], svn[2];
};

class DeviceManagement {
  public:
    Message answer(const Message& request, const Identity& identity) {
        Message r = request;
        r.tlvs.clear();
        // A client says which SIM's it asks about (1 or 2) before it asks.
        const int sub = subscription_[request.client] == 2 ? 1 : 0;
        auto text = [&](uint8_t type, const std::string& s) {
            if (!s.empty()) tlv(r.tlvs, type, Bytes(s.begin(), s.end()));
        };
        switch (request.id) {
            case 0x0001:  // set event report
            case 0x0003:  // register indications
            case 0x002e:  // set operating mode: the radio is Android's to switch
                result(r.tlvs);
                break;
            case 0x0021:  // get manufacturer
                result(r.tlvs);
                text(0x01, "QUALCOMM INCORPORATED");
                break;
            case 0x0022:  // get model
                result(r.tlvs);
                text(0x01, "0");
                break;
            case 0x0023:  // get revision
                if (identity.firmware.empty()) {
                    result(r.tlvs, kQmiInformationUnavailable);
                    break;
                }
                result(r.tlvs);
                text(0x01, identity.firmware);
                break;
            case 0x0025:  // get serial numbers
                if (identity.imei[sub].empty()) {
                    result(r.tlvs, kQmiInformationUnavailable);
                    break;
                }
                result(r.tlvs);
                text(0x11, identity.imei[sub]);
                // A phone's MEID is the start of its IMEI.
                text(0x12, identity.imei[sub].substr(0, 14));
                text(0x13, identity.svn[sub]);
                break;
            case 0x002d:  // get operating mode
                result(r.tlvs);
                tlv(r.tlvs, 0x01, {0});  // online
                break;
            case 0x0054: {  // bind subscription
                const Bytes value = find(request.tlvs, 0x01);
                if (value.empty() || value[0] < 1 || value[0] > 2) {
                    result(r.tlvs, kQmiInvalidArgument);
                    break;
                }
                subscription_[request.client] = value[0];
                result(r.tlvs);
                break;
            }
            default:
                result(r.tlvs, kQmiInvalidCommand);
        }
        return r;
    }

  private:
    uint8_t subscription_[256] = {};
};

}  // namespace igsi::modem
