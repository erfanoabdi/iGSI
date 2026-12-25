// SPDX-License-Identifier: GPL-3.0-or-later
// One connection of ikernel's is one IOKit user client, or one asynchronous method of one,
// answered when it completes. A read of a channel waits for what the modem says on it; a
// write is what iOS says. All on one thread.
//
// The log has which services and methods are used and QMI's message numbers, never contents:
// those carry the card's and its user's numbers.

#define LOG_TAG "igsi-modem"

#include "server.h"

#include <errno.h>
#include <log/log.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#include "qmux.h"

namespace igsi::modem {
namespace {

#ifndef IGSI_MODEM_ROOT  // server_test.py builds it for elsewhere
#define IGSI_MODEM_ROOT "/data/igsi/root/private/var"
#endif
constexpr char kDirectory[] = IGSI_MODEM_ROOT "/idroid";
constexpr char kSocket[] = IGSI_MODEM_ROOT "/idroid/modem.sock";

// ikernel's kernel/iokit_package.h.
constexpr uint32_t kMagic = 0x534b4449, kOpen = 1, kMethod = 2;
// A method whose caller does not wait (kernel/modem.h): it is answered when what it asks for
// happens. A registration for notifications is one: answering it at once delivers one.
constexpr uint32_t kAsync = 3;
constexpr uint32_t kMaxScalars = 16, kMaxBytes = 1u << 20;
struct Header {
    uint32_t magic, kind, pid, code, scalars, bytes, scalars_wanted, bytes_wanted;
};

constexpr int32_t kSuccess = 0;
constexpr int32_t kUnsupported = static_cast<int32_t>(0xe00002c7);
constexpr int32_t kAborted = static_cast<int32_t>(0xe00002eb);

// The selectors of the two user clients (iOS's libIOABP).
enum Interface : uint32_t {
    kOpenChannel = 0, kCloseChannel, kWrite, kRead, kSendImage, kReadRegister, kAbort, kStartChannel,
};

struct Client {
    std::string name;  // "Class:service"
    Bytes in;
    bool reading = false;  // a read is waiting on this connection
    uint32_t capacity = 0;
    std::string channel() const {
        const size_t colon = name.find(':');
        return colon == std::string::npos ? "" : name.substr(colon + 1);
    }
};

struct Channel {
    std::deque<Bytes> to_ios;  // what the modem has to say
    Bytes from_ios;            // of a frame not yet whole
    std::deque<int> readers;   // connections whose read waits
};

std::mutex g_identity_lock;
Identity g_identity;

Identity identity() {
    std::lock_guard lock(g_identity_lock);
    return g_identity;
}

class Server {
  public:
    void run(int listener) {
        for (;;) {
            std::vector<pollfd> fds{{listener, POLLIN, 0}};
            for (const auto& [fd, c] : clients_) fds.push_back({fd, POLLIN, 0});
            if (poll(fds.data(), fds.size(), -1) <= 0) continue;
            for (size_t i = 1; i < fds.size(); i++) {
                if (fds[i].revents) receive(fds[i].fd);
            }
            if (fds[0].revents) {
                const int fd = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
                if (fd >= 0) clients_[fd];
            }
        }
    }

  private:
    void drop(int fd) {
        for (auto& [name, ch] : channels_) std::erase(ch.readers, fd);
        clients_.erase(fd);
        close(fd);
    }

    void receive(int fd) {
        Client& c = clients_[fd];
        uint8_t buf[65536];
        const ssize_t n = recv(fd, buf, sizeof(buf), MSG_DONTWAIT);
        if (n <= 0) {
            if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
            return drop(fd);
        }
        c.in.insert(c.in.end(), buf, buf + n);
        while (c.in.size() >= sizeof(Header)) {
            Header h;
            memcpy(&h, c.in.data(), sizeof(h));
            if (h.magic != kMagic || h.scalars > kMaxScalars || h.bytes > kMaxBytes) return drop(fd);
            const size_t size = sizeof(h) + 8 * h.scalars + h.bytes;
            if (c.in.size() < size) return;
            std::vector<uint64_t> scalars(h.scalars);
            memcpy(scalars.data(), c.in.data() + sizeof(h), 8 * h.scalars);
            const Bytes bytes(c.in.begin() + sizeof(h) + 8 * h.scalars, c.in.begin() + size);
            c.in.erase(c.in.begin(), c.in.begin() + size);
            if (h.kind == kOpen) {
                c.name.assign(bytes.begin(), bytes.end());
                answer(fd, kSuccess);
            } else if (h.kind == kMethod || h.kind == kAsync) {
                method(fd, c, h, scalars, bytes);
            } else {
                return drop(fd);
            }
        }
    }

    void answer(int fd, int32_t result, const std::vector<uint64_t>& scalars = {},
                const Bytes& bytes = {}) {
        const uint32_t head[] = {kMagic, static_cast<uint32_t>(result),
                                 static_cast<uint32_t>(scalars.size()),
                                 static_cast<uint32_t>(bytes.size())};
        Bytes b(sizeof(head) + 8 * scalars.size());
        memcpy(b.data(), head, sizeof(head));
        if (!scalars.empty()) memcpy(b.data() + sizeof(head), scalars.data(), 8 * scalars.size());
        b.insert(b.end(), bytes.begin(), bytes.end());
        // A client that does not take it is gone or stuck; its end will say.
        if (send(fd, b.data(), b.size(), MSG_NOSIGNAL) != static_cast<ssize_t>(b.size()))
            shutdown(fd, SHUT_RDWR);
    }

    // The completion's argument of a transfer is its size; a caller that waits in the call
    // wants none.
    static std::vector<uint64_t> size_of(const Header& h, size_t n) {
        return h.scalars_wanted ? std::vector<uint64_t>{n} : std::vector<uint64_t>{};
    }

    void method(int fd, Client& c, const Header& h, const std::vector<uint64_t>& scalars,
                const Bytes& bytes) {
        const std::string channel = c.channel();
        if (c.name.rfind("AppleBasebandPCIInterface:", 0) != 0) {
            ALOGI("%s: method %u (%zu scalars, %zu bytes)", c.name.c_str(), h.code, scalars.size(),
                  bytes.size());
            // Nothing is ever said on these (the control service's log among them).
            if (h.kind == kAsync) return;
            return answer(fd, kSuccess);
        }
        Channel& ch = channels_[channel];
        if (h.code != kRead && h.code != kWrite)
            ALOGI("%s: method %u (%zu scalars, %zu bytes)", channel.c_str(), h.code, scalars.size(),
                  bytes.size());
        switch (h.code) {
            case kRead:
                if (!h.scalars_wanted) return answer(fd, kUnsupported);
                c.capacity = h.bytes_wanted;
                ch.readers.push_back(fd);
                flush(ch);
                return;
            case kWrite:
                answer(fd, kSuccess, size_of(h, bytes.size()));
                return written(channel, ch, bytes);
            case kAbort:
            case kCloseChannel:
                for (int reader : ch.readers) answer(reader, kAborted, {0});
                ch.readers.clear();
                ch.from_ios.clear();
                return answer(fd, kSuccess);
            case kSendImage:
                return answer(fd, kSuccess, h.scalars_wanted ? std::vector<uint64_t>{0, 0}
                                                             : std::vector<uint64_t>{});
            default:
                // Starting and aborting a channel complete at once; time events and the like never do.
                if (h.kind == kAsync && h.code > kStartChannel) return;
                return answer(fd, kSuccess);
        }
    }

    void flush(Channel& ch) {
        while (!ch.readers.empty() && !ch.to_ios.empty()) {
            const int fd = ch.readers.front();
            ch.readers.pop_front();
            Bytes& data = ch.to_ios.front();
            const size_t n = std::min<size_t>(data.size(), clients_[fd].capacity);
            answer(fd, kSuccess, {n}, Bytes(data.begin(), data.begin() + n));
            data.erase(data.begin(), data.begin() + n);
            if (data.empty()) ch.to_ios.pop_front();
        }
    }

    void written(const std::string& channel, Channel& ch, const Bytes& bytes) {
        if (channel != "qmux1" && channel != "qmux2") {
            ALOGI("%s: %zu bytes written", channel.c_str(), bytes.size());
            return;
        }
        ch.from_ios.insert(ch.from_ios.end(), bytes.begin(), bytes.end());
        for (;;) {
            Message m;
            const int n = parse(ch.from_ios, &m);
            if (n == 0) break;
            if (n < 0) {
                ALOGW("%s: not a QMUX frame (%zu bytes)", channel.c_str(), ch.from_ios.size());
                ch.from_ios.clear();
                break;
            }
            ch.from_ios.erase(ch.from_ios.begin(), ch.from_ios.begin() + n);
            ALOGI("%s: QMI service %u client %u message 0x%04x", channel.c_str(), m.service, m.client,
                  m.id);
            Message r;
            if (m.service == kCtl) {
                r = control_.answer(m);
            } else if (m.service == kDms) {
                r = device_.answer(m, identity());
            } else {
                r = m;
                r.tlvs.clear();
                // The position service is taken at its word and never has a fix: positions are
                // Android's (igsi-location). Refused, locationd resets the modem, again and again.
                result(r.tlvs, m.service == kPds ? 0 : kQmiInvalidCommand);
                // Get service state: GPS service enabled, no tracking session.
                if (m.service == kPds && m.id == 0x0020) tlv(r.tlvs, 0x01, {1, 1});
            }
            ch.to_ios.push_back(frame(r));
        }
        flush(ch);
    }

    std::map<int, Client> clients_;
    std::map<std::string, Channel> channels_;
    Control control_;
    DeviceManagement device_;
};

int listen_in_root() {
    sockaddr_un a = {};
    a.sun_family = AF_UNIX;
    strcpy(a.sun_path, kSocket);
    mkdir(kDirectory, 0755);
    unlink(kSocket);
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0 || bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0 || listen(fd, 64) != 0) {
        ALOGE("%s: %s", kSocket, strerror(errno));
        if (fd >= 0) close(fd);
        return -1;
    }
    // iOS's processes are not root: the socket, and the directory when it was made here, go
    // to whoever owns iOS's /private/var.
    struct stat var;
    if (stat(IGSI_MODEM_ROOT, &var) != 0 || chown(kDirectory, var.st_uid, var.st_gid) != 0 ||
        chown(kSocket, var.st_uid, var.st_gid) != 0 || chmod(kSocket, 0660) != 0)
        ALOGE("%s: cannot hand to iOS: %s", kSocket, strerror(errno));
    return fd;
}

}  // namespace

void setIdentity(const Identity& identity) {
    std::lock_guard lock(g_identity_lock);
    g_identity = identity;
}

void start() {
    std::thread([] {
        // A first boot has no iOS yet.
        while (access(IGSI_MODEM_ROOT, F_OK) != 0) sleep(5);
        const int fd = listen_in_root();
        if (fd >= 0) Server().run(fd);
    }).detach();
}

}  // namespace igsi::modem
