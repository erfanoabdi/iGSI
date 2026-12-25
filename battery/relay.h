// SPDX-License-Identifier: GPL-3.0-or-later
// ikernel's battery link takes one client, and carries more than the battery (kernel/hostlink.h).
// igsi-battery is that client, and passes on what other programs send it: one whole record a
// datagram to the abstract socket "@igsi.link". The latest of each kind is kept for the next
// system's ikernel. Only root and our own user are heard.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <map>
#include <string>

namespace igsi {

constexpr char kLinkName[] = "igsi.link";
constexpr uint32_t kLocationRecord = 0x434c4449;  // 'IDLC', 44 bytes of body
constexpr uint32_t kSimRecord = 0x4c434449;       // 'IDCL', 128

// The abstract socket's address, and its length.
inline socklen_t linkAddress(sockaddr_un* a) {
    *a = {};
    a->sun_family = AF_UNIX;
    memcpy(a->sun_path + 1, kLinkName, sizeof(kLinkName) - 1);
    return offsetof(sockaddr_un, sun_path) + sizeof(kLinkName);
}

class Relay {
  public:
    Relay() {
        sockaddr_un a;
        const socklen_t len = linkAddress(&a);
        const int on = 1;
        fd_ = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        if (fd_ >= 0 && (setsockopt(fd_, SOL_SOCKET, SO_PASSCRED, &on, sizeof(on)) != 0 ||
                         bind(fd_, reinterpret_cast<sockaddr*>(&a), len) != 0)) {
            close(fd_);
            fd_ = -1;  // another instance has it
        }
    }
    int fd() const { return fd_; }

    // Takes what has arrived, and sends it to `link` (-1: none yet). False: the link failed.
    // A bounded number at a time: a flood must not keep the battery's readings back.
    bool receive(int link) {
        char data[256];
        for (int i = 0; i < 64; i++) {
            alignas(cmsghdr) char control[CMSG_SPACE(sizeof(ucred))];
            iovec iov = {data, sizeof(data)};
            msghdr m = {};
            m.msg_iov = &iov;
            m.msg_iovlen = 1;
            m.msg_control = control;
            m.msg_controllen = sizeof(control);
            const ssize_t n = recvmsg(fd_, &m, 0);
            if (n < 0) return true;
            const cmsghdr* c = CMSG_FIRSTHDR(&m);
            if (!c || c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_CREDENTIALS) continue;
            ucred from;
            memcpy(&from, CMSG_DATA(c), sizeof(from));
            if (from.uid != 0 && from.uid != getuid()) continue;
            uint32_t magic = 0;
            if (n >= 4) memcpy(&magic, data, 4);
            // ikernel ends the connection over a record it cannot tell the length of.
            if (!((magic == kLocationRecord && n == 48) || (magic == kSimRecord && n == 132)))
                continue;
            const std::string& r = latest_[magic] = std::string(data, n);
            if (link >= 0 && !put(link, r)) return false;
        }
        return true;
    }

    // All that is kept, to a new link.
    bool replay(int link) const {
        for (const auto& [magic, r] : latest_) {
            if (!put(link, r)) return false;
        }
        return true;
    }

  private:
    static bool put(int link, const std::string& r) {
        return send(link, r.data(), r.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(r.size());
    }
    int fd_;
    std::map<uint32_t, std::string> latest_;
};

}  // namespace igsi
