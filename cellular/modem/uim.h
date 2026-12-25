// SPDX-License-Identifier: GPL-3.0-or-later
// The card's files, for QMI's UIM service: read over the radio HAL's iccIOForApp, which takes
// the commands of TS 27.007's +CRSM. Only the three that read are ever sent: no PIN, no write.
// Pure: modem/qmux_test.cpp.
//
// What is in the files identifies the card and its user: never logged.
#pragma once
#include "phone.h"

namespace igsi::modem {

constexpr int kReadBinary = 0xb0, kReadRecord = 0xb2, kGetResponse = 0xc0;

// What an EF is, from the card's answer to GET RESPONSE.
struct FileInfo {
    uint16_t size = 0, id = 0, recordSize = 0, records = 0;
    uint8_t type = 0;  // QMI's: 0 transparent, 1 cyclic, 2 linear fixed, 3 a directory
};

// A USIM answers with an FCP template (TS 102 221), a SIM as TS 51.011 has it.
inline bool parseFileInfo(const std::vector<uint8_t>& d, FileInfo* out) {
    FileInfo f;
    if (d.size() >= 2 && d[0] == 0x62) {
        size_t at = 2, end = 2u + d[1];
        if (d[1] == 0x81 && d.size() >= 3) at = 3, end = 3u + d[2];
        if (end > d.size()) return false;
        bool described = false;
        while (at + 2 <= end) {
            const uint8_t tag = d[at];
            const size_t n = d[at + 1];
            if (at + 2 + n > end) return false;
            const uint8_t* v = &d[at + 2];
            if (tag == 0x82 && n >= 1) {
                described = true;
                const uint8_t structure = v[0] & 0x07;
                f.type = (v[0] & 0x38) == 0x38 ? 3 : structure == 2 ? 2 : structure == 6 ? 1 : 0;
                if (n >= 5) f.recordSize = v[2] << 8 | v[3], f.records = v[4];
            } else if (tag == 0x83 && n == 2) {
                f.id = v[0] << 8 | v[1];
            } else if (tag == 0x80 && n == 2) {
                f.size = v[0] << 8 | v[1];
            }
            at += 2 + n;
        }
        if (!described) return false;
    } else {
        if (d.size() < 14) return false;
        f.size = d[2] << 8 | d[3];
        f.id = d[4] << 8 | d[5];
        if (d[6] != 4) {
            f.type = 3;
        } else {
            f.type = d[13] == 1 ? 2 : d[13] == 3 ? 1 : 0;
            if (f.type && d.size() > 14 && d[14]) f.recordSize = d[14], f.records = f.size / d[14];
        }
    }
    *out = f;
    return true;
}

// One of iOS's requests for a file.
struct FileRequest {
    enum What { kTransparent, kRecord, kAttributes } what = kTransparent;
    SimIo io;          // the file and its application; the command is set here
    uint16_t at = 0;   // the offset, or the record's number
    uint16_t length = 0;  // 0: all of it
};

struct FileAnswer {
    bool answered = false;  // the card said something: sw1 and sw2 are its
    uint8_t sw1 = 0, sw2 = 0;
    std::vector<uint8_t> data;
    FileInfo info;
    bool ok() const { return answered && (sw1 == 0x90 || sw1 == 0x91 || sw1 == 0x9f || sw1 == 0x61); }
};

inline FileAnswer command(Backend& backend, int slot, SimIo io, int cmd, int p1, int p2, int p3) {
    io.command = cmd;
    io.p1 = p1;
    io.p2 = p2;
    io.p3 = p3;
    FileAnswer a;
    a.answered = backend.simIo(slot, io, &a.sw1, &a.sw2, &a.data);
    return a;
}

inline FileAnswer readFile(Backend& backend, int slot, const FileRequest& r) {
    FileAnswer info;
    if (r.what == FileRequest::kAttributes || !r.length) {
        info = command(backend, slot, r.io, kGetResponse, 0, 0, 15);
        if (!info.ok()) return info;
        if (!parseFileInfo(info.data, &info.info)) return {};
        if (r.what == FileRequest::kAttributes) return info;
    }
    if (r.what == FileRequest::kRecord) {
        const int length = r.length ? r.length : info.info.recordSize;
        if (!length || length > 255) return {};
        return command(backend, slot, r.io, kReadRecord, r.at, 4 /* this record */, length);
    }
    const int total = r.length ? r.length : info.info.size > r.at ? info.info.size - r.at : 0;
    if (total > 4096 || r.at + total > 0x8000) return {};
    FileAnswer all;
    all.answered = true;
    all.sw1 = 0x90;
    for (int done = 0; done < total;) {
        const int n = total - done < 255 ? total - done : 255, at = r.at + done;
        FileAnswer a = command(backend, slot, r.io, kReadBinary, at >> 8, at & 0xff, n);
        if (!a.ok() || a.data.empty()) return a.ok() ? FileAnswer{} : a;
        done += a.data.size();
        all.data.insert(all.data.end(), a.data.begin(), a.data.end());
        all.sw1 = a.sw1;
        all.sw2 = a.sw2;
    }
    return all;
}

}  // namespace igsi::modem
