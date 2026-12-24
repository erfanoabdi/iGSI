// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <errno.h>
#include <log/log.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <string>

namespace idroid {

// ikernel's links (iDroid kernel/hostlink.h).
constexpr uint32_t kAudioMagic = 0x55414449;         // 'IDAU'
constexpr uint32_t kVolumeMagic = 0x4C564449;        // 'IDVL'
constexpr uint32_t kVolumeReplayMagic = 0x52564449;  // 'IDVR'

// A connected Unix stream socket, or -1.
inline int connectUnix(const std::string& path) {
    sockaddr_un sa{};
    sa.sun_family = AF_UNIX;
    if (path.size() >= sizeof sa.sun_path) return -1;
    strcpy(sa.sun_path, path.c_str());
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd >= 0 && connect(fd, reinterpret_cast<sockaddr*>(&sa), sizeof sa) != 0) {
        close(fd);
        fd = -1;
    }
    return fd;
}

inline bool readFully(int fd, void* data, size_t size) {
    auto* p = static_cast<uint8_t*>(data);
    while (size > 0) {
        const ssize_t n = read(fd, p, size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        size -= n;
    }
    return true;
}

}  // namespace idroid
