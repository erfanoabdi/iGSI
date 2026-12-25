#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds igsi-usdz on this computer and runs it on made-up files, and on a BuddyDeviceModel-alt.usdz
given. On a Mac with one given, usdcat also has to find every part of the scene."""
import os, shutil, subprocess, sys, tempfile, zipfile

here = os.path.dirname(os.path.abspath(__file__))
SCENE = os.path.join(here, "model/action-button.usda")
NAME = "TonTpXiIYiwazjS.usdc"


def usdz(path, files, method=zipfile.ZIP_STORED):
    with zipfile.ZipFile(path, "w", method) as z:
        for name, data in files.items():
            info = zipfile.ZipInfo(name)
            info.compress_type = method
            pad = -(z.fp.tell() + 30 + len(name)) % 64
            info.extra = b"\x86\x19" + (pad + 60).to_bytes(2, "little") + bytes(pad + 60) if pad else b""
            z.writestr(info, data)


def check(tool, dir, source, original):
    out = os.path.join(dir, "out.usdz")
    run = lambda *a: subprocess.run([tool, *a], capture_output=True, text=True).returncode
    make = lambda s=source, name=NAME: run(s, SCENE, out, name)
    assert run(out) == 0 and make() == 0
    data = open(out, "rb").read()
    with zipfile.ZipFile(out) as z:
        assert z.testzip() is None
        names = z.namelist()
        assert names[0] == "igsi-scene.usda" and names[1:] == list(original)
        assert z.read(names[0]).rstrip(b"\n") == open(SCENE, "rb").read().rstrip(b"\n")
        assert all(z.read(n) == d for n, d in original.items())
        at = 0  # one behind the other, as USD reads them, each at a multiple of 64
        for i in z.infolist():
            assert i.header_offset == at and i.compress_type == zipfile.ZIP_STORED
            at += 30 + int.from_bytes(data[at + 26:at + 28], "little") + int.from_bytes(data[at + 28:at + 30], "little")
            assert at % 64 == 0
            at += i.file_size
    before = os.stat(out).st_ino
    assert make() == 0 and os.stat(out).st_ino == before  # not written again
    assert make(name="other.usdc") == 1 and not os.path.exists(out)
    assert make(source + ".none") == 1 and not os.path.exists(out)
    shutil.copy(source, out)  # iOS's own is left alone
    assert make() == 0 and run(out) == 0
    assert open(out, "rb").read() == open(source, "rb").read()
    os.unlink(out)
    assert make() == 0 and open(out, "rb").read() == data
    if os.path.exists("/usr/bin/usdcat") and len(sys.argv) > 1 and source == sys.argv[1]:
        flat = subprocess.run(["/usr/bin/usdcat", "--flatten", out], capture_output=True, text=True).stdout
        scene = open(SCENE).read()
        assert flat.count("point3f[] points") == scene.count("def Mesh") > 20, "a part is missing"
    assert run(out) == 0 and not os.path.exists(out) and run(out) == 0


with tempfile.TemporaryDirectory() as dir:
    tool = os.path.join(dir, "igsi-usdz")
    subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                    "-o", tool, os.path.join(here, "usdz.cpp")], check=True)
    made = subprocess.run([sys.executable, os.path.join(here, "model/action-button.py")], capture_output=True, text=True)
    assert made.stdout == open(SCENE).read(), "action-button.usda is not what action-button.py prints"
    source = os.path.join(dir, "in.usdz")
    files = {NAME: b"PXR-USDC" + bytes(1000), "a/b.png": b"x" * 77, "c.jpg": b""}
    usdz(source, files)
    check(tool, dir, source, files)
    data = open(source, "rb").read()
    out = os.path.join(dir, "bad.usdz")
    usdz(source, files, zipfile.ZIP_DEFLATED)
    cases = [open(source, "rb").read()] + [data[:n] for n in (0, 20, 60, len(data) // 2, len(data) - 1)]
    for at in range(len(data) - 22, len(data)):  # a damaged end
        cases.append(data[:at] + bytes([data[at] ^ 0xff]) + data[at + 1:])
    for bad in cases:
        open(source, "wb").write(bad)
        r = subprocess.run([tool, source, SCENE, out, NAME], capture_output=True, text=True)
        assert r.returncode in (0, 1) and "Sanitizer" not in r.stderr, r
        assert r.returncode == 0 or not os.path.exists(out)
        if os.path.exists(out):
            os.unlink(out)
    for path in sys.argv[1:]:
        with zipfile.ZipFile(path) as z:
            check(tool, dir, path, {n: z.read(n) for n in z.namelist()})
print("PASS")
