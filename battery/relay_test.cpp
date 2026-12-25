// SPDX-License-Identifier: GPL-3.0-or-later
// relay.h, over real sockets: m igsi_battery_relay_test, or with any C++17 compiler on Linux.
#include <stdio.h>

#include "relay.h"

static int gFailed = 0;
#define EXPECT(x) \
    do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); gFailed++; } } while (0)

static bool tell(uint32_t magic, size_t size, char fill) {
    std::string r(size, fill);
    memcpy(&r[0], &magic, 4);
    sockaddr_un a;
    const socklen_t len = igsi::linkAddress(&a);
    const int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    const bool ok = sendto(fd, r.data(), r.size(), MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&a),
                           len) == static_cast<ssize_t>(size);
    close(fd);
    return ok;
}

int main() {
    int link[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, link) != 0) return 2;
    char got[1024];
    igsi::Relay relay;
    EXPECT(relay.fd() >= 0);
    EXPECT(igsi::Relay().fd() < 0);  // one at a time

    // Whole records of the two kinds pass, nothing else does: ikernel would hang up.
    EXPECT(tell(igsi::kLocationRecord, 48, 1) && tell(igsi::kSimRecord, 132, 2));
    EXPECT(tell(igsi::kLocationRecord, 52, 3) && tell(igsi::kSimRecord, 131, 3));
    EXPECT(tell(0x54424449 /* IDBT */, 40, 3) && tell(igsi::kSimRecord, 1000, 3));
    EXPECT(relay.receive(link[0]));
    EXPECT(recv(link[1], got, sizeof(got), 0) == 48 + 132 && got[4] == 1 && got[48 + 4] == 2);

    // With no link the latest is kept, for the next one.
    EXPECT(tell(igsi::kLocationRecord, 48, 4) && tell(igsi::kLocationRecord, 48, 5));
    EXPECT(relay.receive(-1));
    EXPECT(relay.replay(link[0]));
    const ssize_t n = recv(link[1], got, sizeof(got), 0);
    EXPECT(n == 48 + 132 && got[4] == 5 && got[48 + 4] == 2);

    // A link that has gone is reported.
    close(link[1]);
    EXPECT(tell(igsi::kSimRecord, 132, 6));
    EXPECT(!relay.receive(link[0]));

    printf(gFailed ? "%d failed\n" : "all passed\n", gFailed);
    return gFailed != 0;
}
