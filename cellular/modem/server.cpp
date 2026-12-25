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
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#include "audio.h"
#include "data.h"
#include "pds.h"
#include "qmux.h"
#include "services.h"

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

class Server;
Backend* g_backend;
std::function<void(bool)> g_mute_listener;
std::function<void()> g_wake;
std::mutex g_wish_lock;
DataWish g_wish;

void wake() {
    if (g_wake) g_wake();
}

void publishWish(const DataWish& wish) {
    {
        std::lock_guard lock(g_wish_lock);
        if (g_wish == wish) return;
        for (int i = 0; i < kSlots; i++)
            if (wish.enabled[i] != g_wish.enabled[i])
                ALOGI("Cellular Data, SIM %d: %s", i + 1,
                      !wish.enabled[i] ? "not said" : *wish.enabled[i] ? "on" : "off");
        if (wish.line != g_wish.line) ALOGI("iOS's data line: SIM %d", wish.line + 1);
        g_wish = wish;
    }
    wake();
}

// Work for the server's thread from any other.
struct Inbox {
    std::mutex lock;
    std::deque<std::function<void(Server&)>> jobs;
    const int fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    void post(std::function<void(Server&)> job) {
        std::lock_guard guard(lock);
        jobs.push_back(std::move(job));
        const uint64_t one = 1;
        (void)!write(fd, &one, sizeof(one));
    }
} g_inbox;

// The radio takes seconds, and iOS is not to wait on the rest meanwhile: one thread of its own,
// in the order asked.
class Worker {
  public:
    void post(std::function<void()> job) {
        std::lock_guard guard(lock_);
        if (!started_) {
            started_ = true;
            std::thread([this] { run(); }).detach();
        }
        jobs_.push_back(std::move(job));
        ready_.notify_one();
    }

  private:
    void run() {
        for (;;) {
            std::unique_lock guard(lock_);
            ready_.wait(guard, [this] { return !jobs_.empty(); });
            auto job = std::move(jobs_.front());
            jobs_.pop_front();
            guard.unlock();
            job();
        }
    }
    std::mutex lock_;
    std::condition_variable ready_;
    std::deque<std::function<void()>> jobs_;
    bool started_ = false;
} g_worker;

Outcome perform(const Action& a) {
    Outcome o;
    if (!g_backend) return o;
    int index = 0;
    switch (a.kind) {
        case Action::kSendSms: o.ok = g_backend->sendSms(a.slot, a.pdu, &o.ref); break;
        case Action::kAckSms: o.ok = g_backend->ackSms(a.slot, a.stored); break;
        case Action::kDial:
            o.ok = g_backend->dial(a.slot, a.number, &index);
            o.ref = index;
            break;
        case Action::kAnswer: o.ok = g_backend->answerCall(a.slot); break;
        case Action::kHangup: o.ok = g_backend->hangup(a.slot, a.index); break;
        case Action::kFile:
            o.file = readFile(*g_backend, a.slot, a.file);
            o.ok = o.file.ok();
            break;
        case Action::kPin:
            o.pin = g_backend->pin(a.slot, a.pin);
            o.ok = o.pin.answered && !o.pin.error;
            break;
        case Action::kNone: break;
    }
    return o;
}

class Server {
  public:
    void run(int listener) {
        for (;;) {
            std::vector<pollfd> fds{{listener, POLLIN, 0}, {g_inbox.fd, POLLIN, 0}};
            for (const auto& [fd, c] : clients_) fds.push_back({fd, POLLIN, 0});
            if (poll(fds.data(), fds.size(), -1) <= 0) continue;
            if (fds[1].revents) work();
            for (size_t i = 2; i < fds.size(); i++) {
                if (fds[i].revents) receive(fds[i].fd);
            }
            if (fds[0].revents) {
                const int fd = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
                if (fd >= 0) clients_[fd];
            }
        }
    }

    void phone(const Phone& now) {
        const Phone before = phone_;
        phone_ = now;
        for (auto& [channel, m] : services_.changed(before, phone_)) say(channel, m, true);
        tell(data_.changed(before, phone_));
        publishWish(data_.wish());
    }

    void incoming(int slot, const Bytes& pdu) {
        const auto out = services_.incoming(slot, pdu);
        ALOGI("a message from the network, %s", out.empty() ? "which iOS does not take yet" : "told");
        for (auto& [channel, m] : out) say(channel, m, true);
    }

  private:
    void work() {
        uint64_t n;
        (void)!read(g_inbox.fd, &n, sizeof(n));
        std::deque<std::function<void(Server&)>> jobs;
        {
            std::lock_guard guard(g_inbox.lock);
            jobs.swap(g_inbox.jobs);
        }
        for (auto& job : jobs) job(*this);
    }

    void say(int channel, const Message& m, bool indication) {
        Channel& ch = channels_["qmux" + std::to_string(channel)];
        ch.to_ios.push_back(frame(m, indication));
        flush(ch);
    }

    void tell(const std::vector<Told>& all) {
        for (const Told& t : all) say(t.channel, t.message, t.indication);
    }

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
            const int number = channel == "qmux1" ? 1 : 2;
            if (m.service == kCtl) {
                r = control_.answer(m);
                const Bytes id = find(m.tlvs, 0x01);
                if (m.id == 0x0023 && id.size() == 2) {
                    services_.release(id[0], id[1]);
                    data_.release(id[0], id[1]);
                }
                if (m.id == 0x0027) {
                    services_.releaseAll();
                    data_.releaseAll();
                }
                publishWish(data_.wish());
            } else if (m.service == kDms) {
                r = device_.answer(m, identity());
            } else if (m.service == kPds) {
                r = position_.answer(m);
            } else if (m.service == kAudio) {
                std::optional<bool> mute;
                r = answerAudio(m, &mute);
                if (m.id == kAudioSetPath) {
                    const Bytes a = find(m.tlvs, 0x10), b = find(m.tlvs, 0x11);
                    ALOGI("audio path: 0x10 %d, 0x11 %d", a.empty() ? -1 : a[0],
                          b.empty() ? -1 : b[0]);
                }
                if (mute) {
                    // For the card that has the call: this client names none.
                    const int slot = phone_.slots[0].calls.empty() && !phone_.slots[1].calls.empty();
                    g_worker.post([slot, muted = *mute] {
                        if (g_mute_listener) g_mute_listener(muted);
                        const bool ok = g_backend && g_backend->setMute(slot, muted);
                        ALOGI("%s: %s", muted ? "mute" : "unmute", ok ? "done" : "failed");
                    });
                }
            } else if (DataService::handles(m.service)) {
                std::vector<Told> more;
                const bool answered = data_.answer(number, m, phone_, &r, &more);
                // The response first, then what follows from it.
                if (answered) ch.to_ios.push_back(frame(r));
                tell(more);
                publishWish(data_.wish());
                continue;
            } else if (Services::handles(m.service)) {
                Action action;
                if (!services_.answer(number, m, phone_, &r, &action)) {
                    g_worker.post([number, m, action] {
                        const Outcome o = perform(action);
                        ALOGI("radio request %d: %s", action.kind, o.ok ? "done" : "failed");
                        g_inbox.post([number, m, action, o](Server& s) {
                            s.say(number, s.services_.completed(m, action, o), false);
                            if (action.kind != Action::kPin) return;
                            // After a failure the counts have changed. After success the
                            // status here is still the locked one: the radio tells anew.
                            if (!o.ok)
                                for (auto& [channel, told] : s.services_.cardChanged(s.phone_))
                                    s.say(channel, told, true);
                            wake();
                        });
                    });
                    continue;
                }
            } else {
                r = m;
                r.tlvs.clear();
                result(r.tlvs, kQmiInvalidCommand);
            }
            ch.to_ios.push_back(frame(r));
        }
        flush(ch);
    }

    std::map<int, Client> clients_;
    std::map<std::string, Channel> channels_;
    Control control_;
    DeviceManagement device_;
    Position position_;
    Services services_;
    DataService data_;
    Phone phone_;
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

void setPhone(const Phone& phone) {
    g_inbox.post([phone](Server& s) { s.phone(phone); });
}

void incomingSms(int slot, std::vector<uint8_t> pdu) {
    if (slot < 0 || slot >= kSlots) return;
    g_inbox.post([slot, pdu = std::move(pdu)](Server& s) { s.incoming(slot, pdu); });
}

void setMuteListener(std::function<void(bool)> listener) {
    g_mute_listener = std::move(listener);
}

void setBackend(Backend* backend) { g_backend = backend; }

void setWake(std::function<void()> wake) { g_wake = std::move(wake); }

DataWish dataWish() {
    std::lock_guard lock(g_wish_lock);
    return g_wish;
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
