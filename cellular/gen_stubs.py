#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Writes stubs_aidl.h and stubs_hidl.h: the radio HAL's callbacks, doing nothing.

A client of the radio HAL has to implement every method of its response and indication
interfaces, a few hundred in all, of which cellular/ reads a handful. Each stub tells only that
a response came (onInfo) or an indication (onType), which wants acknowledging.

  gen_stubs.py DIR   # DIR: headers made by aidl --lang=ndk (frozen version 4) and hidl-gen -Lc++-headers
"""
import pathlib
import re
import sys

AIDL = {"sim": "Sim", "network": "Network", "modem": "Modem", "data": "Data",
        "voice": "Voice", "messaging": "Messaging"}
HEAD = "// SPDX-License-Identifier: GPL-3.0-or-later\n// Made by gen_stubs.py; do not edit.\n#pragma once\n"


def pure(path):
    """(name, parameters) of the header's pure virtual methods."""
    found = re.findall(r"virtual\s+([\w:<>]+)\s+(\w+)\((.*)\)\s*(?:override\s*)?= 0;",
                       re.sub(r'\s*__attribute__\(\(deprecated\("[^"]*"\)\)\)', "", path.read_text()))
    return [(n, p) for _, n, p in found if not n.startswith("getInterface")]


def split(params):
    out, depth, cur = [], 0, ""
    for c in params:
        depth += c == "<"
        depth -= c == ">"
        if c == "," and not depth:
            out.append(cur.strip())
            cur = ""
        else:
            cur += c
    return out + [cur.strip()] if cur.strip() else out


def method(ret, done, name, params):
    args = split(params)
    first = args[0].rsplit(" ", 1) if args else ["", ""]
    hook = ""
    if "RadioResponseInfo" in first[0]:
        hook = f"onInfo({first[1]}); "
    elif "RadioIndicationType" in first[0]:
        hook = f"onType({first[1]}); "
    # Only the first parameter is used: the others go without their names.
    decl = [a if i == 0 and hook else a.rsplit(" ", 1)[0] for i, a in enumerate(args)]
    return f"    {ret} {name}({', '.join(decl)}) override {{ {hook}return {done}; }}\n"


def aidl(root):
    out = HEAD
    for module, title in AIDL.items():
        for kind in ("Response", "Indication"):
            iface = f"IRadio{title}{kind}"
            out += f"#include <aidl/android/hardware/radio/{module}/BnRadio{title}{kind}.h>\n"
    out += "\nnamespace igsi::stubs {\n"
    for module, title in AIDL.items():
        ns = f"::aidl::android::hardware::radio::{module}"
        for kind, what, hook, type_ in (
                ("Response", "Response", "onInfo", "::aidl::android::hardware::radio::RadioResponseInfo"),
                ("Indication", "Indication", "onType", "::aidl::android::hardware::radio::RadioIndicationType")):
            iface = f"IRadio{title}{kind}"
            header = next(root.glob(f"**/radio/{module}/{iface}.h"))
            arg = f"const {type_}&" if kind == "Response" else type_
            out += f"\nclass {title}{what} : public {ns}::BnRadio{title}{kind} {{\n  public:\n"
            out += f"    virtual void {hook}({arg}) {{}}\n"
            for name, params in pure(header):
                out += method("::ndk::ScopedAStatus", "::ndk::ScopedAStatus::ok()", name, params)
            out += "};\n"
    return out + "\n}  // namespace igsi::stubs\n"


def hidl(root):
    # IRadio 1.5 and 1.6 (radio_hidl.cpp): answers in any version up to 1.6, whose header lists
    # the older methods too; the indications it reads have not changed since 1.0.
    radio = "::android::hardware::radio"
    out = HEAD
    out += "#include <android/hardware/radio/1.6/IRadioResponse.h>\n"
    out += "#include <android/hardware/radio/1.0/IRadioIndication.h>\n"
    out += "\nnamespace igsi::stubs {\n"
    for kind, version, hook, args in (
            ("Response", "1.6", "onInfo",
             [f"const {radio}::V1_0::RadioResponseInfo&", f"const {radio}::V1_6::RadioResponseInfo&"]),
            ("Indication", "1.0", "onType", [f"{radio}::V1_0::RadioIndicationType"])):
        header = next(root.glob(f"**/radio/{version}/IRadio{kind}.h"))
        ns = f"{radio}::V{version.replace('.', '_')}"
        out += f"\nclass Hidl{kind} : public {ns}::IRadio{kind} {{\n  public:\n"
        for arg in args:
            out += f"    virtual void {hook}({arg}) {{}}\n"
        for name, params in pure(header):
            out += method("::android::hardware::Return<void>", "::android::hardware::Void()", name, params)
        out += "};\n"
    return out + "\n}  // namespace igsi::stubs\n"


if __name__ == "__main__":
    root = pathlib.Path(sys.argv[1])
    here = pathlib.Path(__file__).parent
    (here / "stubs_aidl.h").write_text(aidl(root))
    (here / "stubs_hidl.h").write_text(hidl(root))
