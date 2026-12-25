// SPDX-License-Identifier: GPL-3.0-or-later
// A decoded picture written straight into the guest's own surface (ikernel's avc::write_surface,
// kernel/video_surface.h), in place of the two copies through the socket. Ported from iDroid's
// VideoFrames.java (GPL-3.0-or-later, https://github.com/tiann/idroid).
//
// After a picture's tag the guest sends a byte: 0, send it through the socket; 2, it keeps no
// picture; 1, with two big-endian offsets (the luma's, then the chroma's from it) and two
// descriptors, a fence and the RAM of the guest's surfaces; 3, the same with a third word, the
// planes' row bytes, where the surface pads its rows. Neither offsets nor descriptors are
// trusted: all are checked for every picture.
#pragma once

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/uio.h>

#include <cstring>

#include "io.h"

namespace igsi::codecs {

class Surfaces {
  public:
    enum class Result { Socket, Discarded, Written, Failed };

    ~Surfaces() {
        if (map_) munmap(map_, size_);
    }

    // `pack(y, uv, stride)` writes the picture's planes, `height` rows and half as many, of
    // `stride` bytes each: `row` where the surface is not padded. Written: the caller still owes
    // the guest its acknowledgement, a big-endian 1.
    template <typename Pack>
    Result deliver(int socket, size_t row, size_t height, Pack pack) {
        uint8_t mode = 0;
        int fds[2] = {-1, -1};
        int count = receive(socket, &mode, fds);
        return answer(socket, mode, count, fds, row, height, pack);
    }

    // The mode byte and the descriptors with it; how many came, or -1.
    static int receive(int socket, uint8_t* mode, int (&fds)[2]) {
        iovec io{mode, 1};
        alignas(cmsghdr) char control[CMSG_SPACE(sizeof(fds))];
        msghdr message{};
        message.msg_iov = &io;
        message.msg_iovlen = 1;
        message.msg_control = control;
        message.msg_controllen = sizeof(control);
        ssize_t n;
        do {
            n = recvmsg(socket, &message, MSG_CMSG_CLOEXEC);
        } while (n < 0 && errno == EINTR);
        if (n != 1) return -1;
        int count = 0;
        for (cmsghdr* h = CMSG_FIRSTHDR(&message); h; h = CMSG_NXTHDR(&message, h)) {
            if (h->cmsg_level != SOL_SOCKET || h->cmsg_type != SCM_RIGHTS) continue;
            size_t got = (h->cmsg_len - CMSG_LEN(0)) / sizeof(int);
            for (size_t i = 0; i < got; i++) {
                int fd;
                memcpy(&fd, CMSG_DATA(h) + i * sizeof(int), sizeof(int));
                if (count < 2)
                    fds[count] = fd;
                else
                    close(fd);
                count++;
            }
        }
        return message.msg_flags & MSG_CTRUNC ? -1 : count;
    }

    // What the guest said after a picture's tag. Owns the descriptors.
    struct Answer {
        uint8_t mode = 0;
        int count = -1;
        int fds[2] = {-1, -1};
        int32_t start = 0, uv = 0, stride = 0;  // stride 0: the rows are not padded

        // The rest of a message `receive` started.
        bool read(int socket) {
            if (count != 2 || (mode != 1 && mode != 3)) return true;
            return readInt(socket, &start) && readInt(socket, &uv) &&
                   (mode == 1 || (readInt(socket, &stride) && stride > 0));
        }
        void close() {
            for (int& fd : fds) {
                if (fd >= 0) ::close(fd);
                fd = -1;
            }
        }
    };

    // deliver()'s second half: `receive` has started the message.
    template <typename Pack>
    Result answer(int socket, uint8_t mode, int count, int (&fds)[2], size_t row, size_t height,
                  Pack pack) {
        Answer a;
        a.mode = mode;
        a.count = count;
        a.fds[0] = fds[0];
        a.fds[1] = fds[1];
        fds[0] = fds[1] = -1;
        if (!a.read(socket)) {
            LOGW("video surface refused or cancelled");
            a.close();
            return Result::Failed;
        }
        return apply(a, row, height, pack);
    }

    // Closes the answer's descriptors.
    template <typename Pack>
    Result apply(Answer& a, size_t row, size_t height, Pack pack) {
        Result result = Result::Failed;
        if (a.count == 0 && a.mode == 0) {
            result = Result::Socket;
        } else if (a.count == 0 && a.mode == 2) {
            result = Result::Discarded;
        } else if (a.count == 2 && (a.mode == 1 || a.mode == 3)) {
            size_t stride = a.mode == 3 ? size_t(a.stride) : row;
            uint8_t claim = 0;
            struct stat fence;
            if (stride >= row && stride - row <= 4096 && !fstat(a.fds[0], &fence) &&
                S_ISFIFO(fence.st_mode) && check(a.fds[1], a.start, a.uv, stride * height) &&
                // The guest takes this byte back if it gives up. Claimed, the read end is held
                // until the last write: the guest waits for that before it reuses the surface.
                ::read(a.fds[0], &claim, 1) == 1 && claim == 1) {
                pack(map_ + a.start, map_ + a.start + a.uv, stride);
                result = Result::Written;
            } else {
                LOGW("video surface refused or cancelled");
            }
        } else {
            LOGW("unexpected surface message %d with %d descriptors", a.mode, a.count);
        }
        a.close();
        return result;
    }

  private:
    // The range lies in the surfaces' RAM, a memfd of our own user's; mapped for the session.
    bool check(int fd, int32_t start, int32_t uv, size_t luma) {
        struct stat st;
        if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_uid != getuid() || st.st_size <= 0 ||
            start < 0 || uv < 0 || size_t(uv) < luma || size_t(uv) > luma + 65536 ||
            uint64_t(start) + uint64_t(uv) + luma / 2 > uint64_t(st.st_size))
            return false;
        if (map_) return st.st_dev == device_ && st.st_ino == inode_ && size_t(st.st_size) == size_;
        char path[32], name[64];
        snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
        ssize_t n = readlink(path, name, sizeof(name) - 1);
        if (n < 0) return false;
        name[n] = 0;
        if (strcmp(name, "/memfd:idroid-surfaces (deleted)")) return false;
        void* map = mmap(nullptr, st.st_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (map == MAP_FAILED) return false;
        map_ = static_cast<uint8_t*>(map);
        size_ = st.st_size;
        device_ = st.st_dev;
        inode_ = st.st_ino;
        return true;
    }

    uint8_t* map_ = nullptr;
    size_t size_ = 0;
    dev_t device_ = 0;
    ino_t inode_ = 0;
};

}  // namespace igsi::codecs
