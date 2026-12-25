#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The modem's socket, spoken as ikernel speaks it. Linux: server_test.py, with c++ about."""
import pathlib
import socket
import struct
import subprocess
import tempfile
import time

MAGIC, OPEN, METHOD = 0x534b4449, 1, 2
here = pathlib.Path(__file__).resolve().parent
tmp = pathlib.Path(tempfile.mkdtemp())
(tmp / "log").mkdir()
(tmp / "log/log.h").write_text("#include <stdio.h>\n" + "".join(
    f'#define ALOG{k}(...) (fprintf(stderr, __VA_ARGS__), fputc(10, stderr))\n' for k in "IWE"))
(tmp / "main.cpp").write_text(r"""
#include <unistd.h>
#include "server.h"
using namespace igsi::modem;
struct Fake : Backend {
    bool sendSms(int, const std::vector<uint8_t>&, uint16_t* ref) override {
        sleep(1);
        *ref = 7;
        return true;
    }
    PinResult pin(int, const PinRequest& p) override { return {true, p.value == "0000" ? 0 : 3, 2}; }
};
int main() {
    static Fake fake;
    setBackend(&fake);
    static Phone phone;
    phone.slots[0].known = phone.slots[1].known = true;
    phone.slots[0].present = phone.slots[0].registered = phone.slots[0].data = true;
    phone.slots[0].rat = 14;
    phone.slots[0].apps = {{2, 5, 1, 1, false, {0xa0}}};
    phone.slots[0].gsmApp = 0;
    // As main.cpp: what iOS asks of mobile data is done, and said with the phone's state.
    setWake([] {
        const DataWish wish = dataWish();
        phone.data = {wish.seq, wish.held, wish.slot, "a", 0xc0000202, 0xc0000201, {}, 30, 1400};
        setPhone(phone);
    });
    start();
    sleep(2);
    setPhone(phone);
    pause();
}
""")
subprocess.run(["c++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                "-pthread", f'-DIGSI_MODEM_ROOT="{tmp}"', f"-I{tmp}", f"-I{here}",
                str(here / "server.cpp"), str(tmp / "main.cpp"), "-o", str(tmp / "modem")], check=True)
daemon = subprocess.Popen([str(tmp / "modem")])


def take(s, n):
    data = b""
    while len(data) < n:
        got = s.recv(n - len(data))
        assert got, "closed"
        data += got
    return data


def send(s, kind, code, data=b"", scalars=(), wanted=0, capacity=0):
    s.sendall(struct.pack("<8I", MAGIC, kind, 1, code, len(scalars), len(data), wanted, capacity)
              + struct.pack(f"<{len(scalars)}Q", *scalars) + data)


def answer(s):
    magic, result, n, size = struct.unpack("<IiII", take(s, 16))
    assert magic == MAGIC
    return result, struct.unpack(f"<{n}Q", take(s, 8 * n)), take(s, size)


def client(name):
    s = socket.socket(socket.AF_UNIX)
    s.settimeout(5)
    s.connect(str(tmp / "idroid/modem.sock"))
    send(s, OPEN, 0, name)
    assert answer(s)[0] == 0
    return s


try:
    for _ in range(100):
        if (tmp / "idroid/modem.sock").exists():
            break
        time.sleep(0.05)
    name = b"AppleBasebandPCIInterface:qmux1"
    reader, writer = client(name), client(name)
    # An asynchronous read of 4096 bytes waits.
    send(reader, METHOD, 3, scalars=(0x1000, 4096), wanted=16, capacity=4096)
    reader.settimeout(0.2)
    try:
        reader.recv(1)
        raise AssertionError("an answer before anything was said")
    except TimeoutError:
        pass
    reader.settimeout(5)
    # The control service's sync, written by a call that waits.
    sync = bytes([1, 0x0b, 0, 0, 0, 0, 0, 7, 0x27, 0, 0, 0])
    send(writer, METHOD, 2, sync, scalars=(0, 0))
    assert answer(writer) == (0, (), b"")
    result, args, data = answer(reader)
    assert result == 0 and args == (len(data),), (result, args)
    assert data == bytes([1, 0x12, 0, 0x80, 0, 0, 1, 7, 0x27, 0, 7, 0, 2, 4, 0, 0, 0, 0, 0]), data.hex()
    # An abort ends the reads that wait.
    reader = client(name)
    send(reader, METHOD, 3, scalars=(0x1000, 4096), wanted=16, capacity=4096)
    time.sleep(0.2)  # the read first: they come over two connections
    send(writer, METHOD, 6, scalars=(1,))
    assert answer(writer)[0] == 0
    assert answer(reader)[0] != 0
    # A registration that nothing happens to is never completed; asked and waited for, it is.
    events = client(b"AppleIPAppender:appender")
    send(events, 3, 20, scalars=(1, 2), wanted=16)
    events.settimeout(0.2)
    try:
        events.recv(1)
        raise AssertionError("a notification nobody sent")
    except TimeoutError:
        pass
    other = client(b"AppleIPAppender:appender")
    send(other, METHOD, 6)
    assert answer(other)[0] == 0
    # Starting a channel is asked without waiting too, and is done at once.
    start = client(name)
    send(start, 3, 7, scalars=(1,), wanted=16)
    assert answer(start)[0] == 0
    # A send takes the radio a while: the reads go on meanwhile, and its answer comes after.
    reader = client(name)

    def frame():
        send(reader, METHOD, 3, scalars=(0x1000, 4096), wanted=16, capacity=4096)
        result, _, data = answer(reader)
        assert result == 0
        return data

    # TLV 1: format 6 (GSM/WCDMA), a PDU of 3 bytes.
    tlvs = bytes([1, 6, 0, 6, 3, 0, 0, 0x11, 0x22])
    body = bytes([0, 5, 1, 0, 1, 0, 0x20, 0, len(tlvs), 0]) + tlvs
    message = bytes([1, len(body) + 2, 0]) + body
    send(writer, METHOD, 2, message, scalars=(0, 0))
    assert answer(writer) == (0, (), b"")
    data = frame()
    assert data[4] == 5 and data[9:11] == bytes([0x20, 0]), data.hex()
    assert data.endswith(bytes([1, 2, 0, 7, 0])), data.hex()
    def request(service, message, tlvs=b""):
        body = bytes([0, service, 1, 0, 2, 0]) + struct.pack("<HH", message, len(tlvs)) + tlvs
        send(writer, METHOD, 2, bytes([1]) + struct.pack("<H", len(body) + 2) + body, scalars=(0, 0))
        assert answer(writer) == (0, (), b"")

    def reply(service, message):
        data = frame()
        assert data[4] == service and struct.unpack_from("<H", data, 9)[0] == message, data.hex()
        return data

    time.sleep(2)  # until the fake radio has said what is in the slots
    # A connection is answered when it is there, then said to be.
    request(1, 0x20, bytes([0x14, 1, 0]) + b"a")
    data = reply(1, 0x20)
    assert data[6] == 2 and bytes([2, 4, 0, 0, 0, 0, 0, 1, 4, 0, 1, 0, 0, 0]) in data, data.hex()
    assert reply(1, 0x22)[6] == 4
    # A wrong PIN (a made-up one): 12, "incorrect PIN", and the tries the radio says are left.
    request(11, 0x26, bytes([1, 2, 0, 6, 0, 2, 6, 0, 1, 4]) + b"1234")
    data = reply(11, 0x26)
    assert bytes([2, 4, 0, 1, 0, 12, 0, 0x10, 2, 0, 2, 10]) in data, data.hex()
    print("ok")
finally:
    daemon.kill()
