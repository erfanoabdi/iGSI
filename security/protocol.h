// SPDX-License-Identifier: GPL-3.0-or-later
// What ikernel asks igsi-keys (README.md). The same structures are in ikernel's
// kernel/passcode.h (patches/idroid/passcode.patch).
#pragma once
#include <cstddef>
#include <cstdint>

namespace igsi::keys {

constexpr uint32_t kProtocol = 0x314b4749;  // "IGK1"
constexpr size_t kIdSize = 16;
constexpr size_t kSecretSize = 32;
constexpr size_t kMaxPasscode = 128;

enum Op : uint32_t {
    kProbe = 1,   // whether this phone can keep a passcode
    kEnrol = 2,   // next: a new record with a new secret
    kChange = 3,  // passcode, next: the same secret
    kVerify = 4,  // passcode: the secret
    kForget = 5,  // passcode: deletes the record
};

enum Status : uint32_t {
    kOk = 0,
    kWrong = 1,     // the only one that is an attempt
    kWait = 2,      // retry_ms: gatekeeper did not look at the passcode
    kNoRecord = 3,
    kNoHardware = 4,
    kFailed = 5,
};

struct Request {
    uint32_t protocol;
    uint32_t op;
    uint8_t id[kIdSize];
    uint32_t passcode_size, next_size;
    uint8_t passcode[kMaxPasscode], next[kMaxPasscode];
};
static_assert(sizeof(Request) == 288);

struct Reply {
    uint32_t status;
    uint32_t retry_ms;
    uint8_t secret[kSecretSize];
};
static_assert(sizeof(Reply) == 40);

}  // namespace igsi::keys
