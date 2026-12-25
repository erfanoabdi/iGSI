#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds igsi-gestalt on this computer and runs it on made-up caches, and on any given."""
import os, plistlib, subprocess, sys, tempfile

here = os.path.dirname(os.path.abspath(__file__))
AOD = ["j8/Omm6s1lsmTDFsXjsBfA", "2OOJf1VhaM7NxfRok3HbWQ"]
BUTTON = ["cT44WE1EohiwRzhsZ8xEsw"]
KEYS = AOD + BUTTON


def check(tool, dir, original):
    cache, state = os.path.join(dir, "cache"), os.path.join(dir, "state")
    if os.path.exists(state):
        os.unlink(state)

    def run(what):
        features = {"on": ["always-on", "action-button"], "off": []}.get(what, [what])
        r = subprocess.run([tool, cache, state, *features], capture_output=True, text=True)
        assert r.returncode == 0, r
        return plistlib.load(open(cache, "rb"))

    def write(d):
        plistlib.dump(d, open(cache, "wb"), fmt=plistlib.FMT_BINARY)

    write(original)
    os.chmod(cache, 0o640)
    having = lambda keys: {**original, "CacheExtra": {**original["CacheExtra"], **{k: 1 for k in keys}}}
    wanted = having(KEYS)
    assert run("off") == original
    assert run("on") == wanted
    assert run("on") == wanted
    assert os.stat(cache).st_mode & 0o777 == 0o640
    size = os.path.getsize(cache)
    assert run("off") == original
    assert not os.path.exists(state)
    for _ in range(3):
        run("on")
        assert os.path.getsize(cache) == size  # on and off again does not grow it
        assert run("off") == original
    # Each by itself, and one turned off while the other stays.
    assert run("always-on") == having(AOD)
    assert run("on") == wanted
    assert run("action-button") == having(BUTTON)
    assert run("always-on") == having(AOD)
    assert run("off") == original and not os.path.exists(state)
    # iOS made its cache anew while it was on.
    run("on")
    write(original)
    assert run("off") == original and not os.path.exists(state)
    run("on")
    write(original)
    assert run("on") == wanted and run("off") == original
    if os.stat(cache).st_size:
        for cut in (0, 7, 39, size // 2):  # damaged: refused, untouched
            data = open(cache, "rb").read()[:cut]
            open(cache + ".cut", "wb").write(data)
            r = subprocess.run([tool, cache + ".cut", state + ".cut", "always-on"], capture_output=True)
            assert r.returncode == 1 and open(cache + ".cut", "rb").read() == data


with tempfile.TemporaryDirectory() as dir:
    tool = os.path.join(dir, "igsi-gestalt")
    subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                    "-o", tool, os.path.join(here, "gestalt.cpp")], check=True)
    extra = {"a": True, "b": 1, "c": "x" * 40, "d": {"e": [1, 2.5, "\u00e9"]}}
    top = {"CacheData": bytes(6480), "CacheVersion": "1", "CacheUUID": "u"}
    check(tool, dir, {**top, "CacheExtra": extra})
    check(tool, dir, {**top, "CacheExtra": {}})
    check(tool, dir, {**top, "CacheExtra": {**extra, KEYS[0]: 0}})
    for n in (13, 14, 240, 252, 253, 254, 255, 300):  # counts and references grow a size
        check(tool, dir, {**top, "CacheExtra": {f"k{i}": f"v{i}" for i in range(n // 2)}})
    for path in sys.argv[1:]:
        check(tool, dir, plistlib.load(open(path, "rb")))
    missing = subprocess.run([tool, dir + "/none", dir + "/s", "always-on"], capture_output=True)
    assert missing.returncode == 0 and not os.path.exists(dir + "/s")
print("PASS")
