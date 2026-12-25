// SPDX-License-Identifier: GPL-3.0-or-later
// Whole reads and writes on the guest's sockets.
#pragma once

#include <errno.h>
#include <stdint.h>
#include <sys/socket.h>
#include <unistd.h>

namespace igsi {

inline bool read_full(int fd, void* out, size_t length) {
    auto* p = static_cast<uint8_t*>(out);
    while (length > 0) {
        const ssize_t n = read(fd, p, length);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        length -= n;
    }
    return true;
}

inline bool write_full(int fd, const void* data, size_t length) {
    auto* p = static_cast<const uint8_t*>(data);
    while (length > 0) {
        const ssize_t n = send(fd, p, length, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        length -= n;
    }
    return true;
}

}  // namespace igsi
