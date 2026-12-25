// SPDX-License-Identifier: GPL-3.0-or-later
// Whole reads and writes on ikernel's sockets, and time.
#pragma once

#include <errno.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <cstddef>
#include <cstdint>

#include <android/log.h>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "igsi-codecs", __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, "igsi-codecs", __VA_ARGS__)

namespace igsi::codecs {

inline bool readAll(int fd, void* data, size_t size) {
    auto* p = static_cast<uint8_t*>(data);
    while (size) {
        ssize_t n = recv(fd, p, size, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        size -= n;
    }
    return true;
}

inline bool writeAll(int fd, const void* data, size_t size) {
    auto* p = static_cast<const uint8_t*>(data);
    while (size) {
        ssize_t n = send(fd, p, size, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        size -= n;
    }
    return true;
}

inline bool readInt(int fd, int32_t* value) {
    uint8_t b[4];
    if (!readAll(fd, b, 4)) return false;
    *value = static_cast<int32_t>(uint32_t{b[0]} << 24 | b[1] << 16 | b[2] << 8 | b[3]);
    return true;
}

inline bool writeInt(int fd, int32_t value) {
    uint32_t v = static_cast<uint32_t>(value);
    uint8_t b[4] = {uint8_t(v >> 24), uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v)};
    return writeAll(fd, b, 4);
}

// 0: no limit.
inline void timeouts(int fd, int receiveSeconds, int sendSeconds) {
    timeval in{receiveSeconds, 0}, out{sendSeconds, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &in, sizeof(in));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &out, sizeof(out));
}

inline int64_t nowMs() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

// Asks Android for its decoders, which can take longer than a guest waits.
void findDecoders();

// A session, on a connected socket that the caller closes. True where the guest still waits for
// the last reply, a 0: the codec is released by then, and the guest can open its next session as
// soon as it reads it.
bool serveDecoder(int fd);

}  // namespace igsi::codecs
