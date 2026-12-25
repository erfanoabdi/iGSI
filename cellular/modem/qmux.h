// SPDX-License-Identifier: GPL-3.0-or-later
// QMI in QMUX frames, as iOS's CommCenter speaks to a Qualcomm modem, and the answers of the
// control service. Pure: modem/qmux_test.cpp.
#pragma once
#include <bitset>
#include <stddef.h>
#include <stdint.h>

#include <vector>

namespace igsi::modem {

using Bytes = std::vector<uint8_t>;

constexpr uint8_t kCtl = 0, kWds = 1, kDms = 2, kNas = 3, kWms = 5, kPds = 6, kVoice = 9, kUim = 11, kDsd = 42;
constexpr uint8_t kAudio = 0xe1;  // Apple's (audio.h)
// Error numbers of QMI's result TLV.
constexpr uint16_t kQmiClientIdsExhausted = 5, kQmiInvalidArgument = 48, kQmiInvalidCommand = 71, kQmiInformationUnavailable = 74;

struct Message {
    uint8_t service = 0, client = 0;
    uint16_t transaction = 0, id = 0;
    Bytes tlvs;
};

inline void put16(Bytes& b, uint16_t v) {
    b.push_back(v & 0xff);
    b.push_back(v >> 8);
}
inline uint16_t get16(const uint8_t* p) { return p[0] | p[1] << 8; }

// One request off the front of `in`: its size, 0 while incomplete, -1 if this is no frame.
inline int parse(const Bytes& in, Message* out) {
    if (in.size() < 3) return 0;
    if (in[0] != 1) return -1;
    const size_t size = 1u + get16(&in[1]);
    if (size < 12) return -1;
    if (in.size() < size) return 0;
    out->service = in[4];
    out->client = in[5];
    // The control service's transaction number is one byte, the others' two.
    size_t at = 7;
    if (out->service == kCtl) {
        out->transaction = in[at];
        at += 1;
    } else {
        if (size < 13) return -1;
        out->transaction = get16(&in[at]);
        at += 2;
    }
    out->id = get16(&in[at]);
    const size_t length = get16(&in[at + 2]);
    if (at + 4 + length != size) return -1;
    out->tlvs.assign(in.begin() + at + 4, in.begin() + size);
    return static_cast<int>(size);
}

// A frame from the modem: a response to `m`, or with `indication` a message of its own.
inline Bytes frame(const Message& m, bool indication = false) {
    Bytes b{1, 0, 0, 0x80, m.service, m.client};
    if (m.service == kCtl) {
        b.push_back(indication ? 2 : 1);
        b.push_back(m.transaction);
    } else {
        b.push_back(indication ? 4 : 2);
        put16(b, m.transaction);
    }
    put16(b, m.id);
    put16(b, m.tlvs.size());
    b.insert(b.end(), m.tlvs.begin(), m.tlvs.end());
    b[1] = (b.size() - 1) & 0xff;
    b[2] = (b.size() - 1) >> 8;
    return b;
}

inline void tlv(Bytes& b, uint8_t type, const Bytes& value) {
    b.push_back(type);
    put16(b, value.size());
    b.insert(b.end(), value.begin(), value.end());
}

// The value of the request's TLV, or empty.
inline Bytes find(const Bytes& tlvs, uint8_t type) {
    for (size_t i = 0; i + 3 <= tlvs.size();) {
        const size_t n = get16(&tlvs[i + 1]);
        if (i + 3 + n > tlvs.size()) break;
        if (tlvs[i] == type) return Bytes(tlvs.begin() + i + 3, tlvs.begin() + i + 3 + n);
        i += 3 + n;
    }
    return {};
}

inline void result(Bytes& b, uint16_t error = 0) {
    tlv(b, 0x02, {static_cast<uint8_t>(error ? 1 : 0), 0, static_cast<uint8_t>(error & 0xff),
                  static_cast<uint8_t>(error >> 8)});
}

// The control service: the versions of the services there are, and the clients' numbers.
class Control {
  public:
    Message answer(const Message& request) {
        Message r = request;
        r.tlvs.clear();
        switch (request.id) {
            case 0x0021: {  // get version info
                result(r.tlvs);
                Bytes list{0};
                for (uint8_t s : {kCtl, kWds, kDms, kNas, kWms, kVoice, kUim, kAudio}) {
                    list.push_back(s);
                    put16(list, 1);
                    put16(list, s == kCtl ? 5 : 67);
                    list[0]++;
                }
                tlv(r.tlvs, 0x01, list);
                break;
            }
            case 0x0022: {  // get client id
                const Bytes service = find(request.tlvs, 0x01);
                if (service.size() != 1) {
                    result(r.tlvs, kQmiInvalidArgument);
                    break;
                }
                // The lowest id the service has free; 0 and 255 are not clients'.
                uint8_t id = 1;
                while (id < 255 && clients_[service[0]][id]) id++;
                if (id == 255) {
                    result(r.tlvs, kQmiClientIdsExhausted);
                    break;
                }
                clients_[service[0]].set(id);
                result(r.tlvs);
                tlv(r.tlvs, 0x01, {service[0], id});
                break;
            }
            case 0x0023: {  // release client id
                result(r.tlvs);
                const Bytes id = find(request.tlvs, 0x01);
                if (id.size() == 2) clients_[id[0]].reset(id[1]);
                if (!id.empty()) tlv(r.tlvs, 0x01, id);
                break;
            }
            case 0x0027:  // sync: the host starts over, with no clients
                for (auto& service : clients_) service.reset();
                result(r.tlvs);
                break;
            case 0x0026:  // set data format
            case 0x0028:  // set event report
            case 0x0029:  // set power save configuration
            case 0x002a:  // set power save mode
                result(r.tlvs);
                break;
            default:
                result(r.tlvs, kQmiInvalidCommand);
        }
        return r;
    }

  private:
    std::bitset<256> clients_[256];
};

}  // namespace igsi::modem
