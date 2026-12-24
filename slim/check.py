#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What each slimming group takes out of the image, and whether anything kept then misses
a library. Reads a finished build (without IDROID_SLIM) and changes nothing.

    check.py TOP VARS [LIST]     TOP: the Android tree; VARS: check.sh's dumpvars output
                                 LIST: the file_list.txt of a build with IDROID_SLIM, to
                                 check what that build really leaves out

A simulation of the build's module selection, not the build: sizes are of files in the
built image that the group's modules stop installing. PRODUCT_COPY_FILES and init rc files
are not modelled, and dlopen() is not seen.
"""
import collections
import os
import re
import struct
import sys

top, varsfile = sys.argv[1], sys.argv[2]
here = os.path.dirname(os.path.abspath(__file__))
product = 'lineage_gsi_idroid_arm64'
pre = 'out/target/product/generic_arm64/'
out = os.path.join(top, pre)


def modules():
    """name -> installed files, names it needs, names it overrides."""
    mods, cur = {}, {}

    def flush():
        n = cur.get('LOCAL_MODULE')
        if not n or cur.get('host') or cur.get('LOCAL_IS_HOST_MODULE') == 'true':
            return
        if cur.get('second'):
            n += '_32'
        m = mods.setdefault(n, {'files': [], 'req': [], 'over': []})
        dests = [cur.get('LOCAL_SOONG_INSTALLED_MODULE', '')]
        dests += [p.split(':')[-1] for p in cur.get('LOCAL_SOONG_INSTALL_PAIRS', '').split()]
        dests += cur.get('LOCAL_SOONG_INSTALL_SYMLINKS', '').split()
        m['files'] += [d[len(pre):] for d in dests if d.startswith(pre)]
        for k in ('REQUIRED_MODULES', 'SHARED_LIBRARIES', 'DYLIB_LIBRARIES',
                  'SYSTEM_SHARED_LIBRARIES', 'JNI_SHARED_LIBRARIES'):
            m['req'] += cur.get('LOCAL_' + k, '').split()
        m['over'] += cur.get('LOCAL_OVERRIDES_MODULES', '').split()
        m['over'] += cur.get('LOCAL_OVERRIDES_PACKAGES', '').split()

    path = os.path.join(top, 'out/soong/Android-%s.mk' % product)
    with open(path, errors='replace') as f:
        for line in f:
            if line.startswith('include $(CLEAR_VARS)'):
                flush()
                v = line.split('variant:')[-1]
                cur = {'host': 'linux_' in v or 'host' in v,
                       'second': 'android_arm_' in v and 'android_common' not in v}
            elif line.startswith('LOCAL_'):
                k, sep, v = line.partition(':=')
                if not sep:
                    k, sep, v = line.partition('+=')
                k, v = k.strip(), v.strip()
                cur[k] = cur[k] + ' ' + v if k in cur else v
    flush()
    return mods


def makelists(path):
    """NAME := a b \\ lists of a makefile and what it includes."""
    text = open(path).read().replace('\\\n', ' ')
    lists = {}
    for line in text.splitlines():
        m = re.match(r'(\w+)\s*:=(.*)', line)
        if m:
            lists[m.group(1)] = m.group(2).split()
        m = re.match(r'include device/idroid/slim/(\S+)', line)
        if m:
            lists.update(makelists(os.path.join(here, m.group(1))))
    return lists


def needed(path):
    """(is 64-bit, DT_NEEDED) of an ELF file, else None."""
    with open(path, 'rb') as f:
        h = f.read(64)
        if len(h) < 52 or h[:4] != b'\x7fELF':
            return None
        is64 = h[4] == 2
        if is64:
            phoff, = struct.unpack_from('<Q', h, 32)
            size, n = struct.unpack_from('<HH', h, 54)
        else:
            phoff, = struct.unpack_from('<I', h, 28)
            size, n = struct.unpack_from('<HH', h, 42)
        f.seek(phoff)
        ph = f.read(size * n)
        loads, dyn = [], None
        for i in range(n):
            if is64:
                t, _, off, va, _, fsz = struct.unpack_from('<IIQQQQ', ph, i * size)
            else:
                t, off, va, _, fsz = struct.unpack_from('<IIIII', ph, i * size)
            if t == 1:
                loads.append((va, off, fsz))
            elif t == 2:
                dyn = (off, fsz)
        if not dyn:
            return is64, []
        f.seek(dyn[0])
        d = f.read(dyn[1])
        fmt, sz = ('<qQ', 16) if is64 else ('<iI', 8)
        ents = []
        for i in range(0, len(d) - sz + 1, sz):
            tag, val = struct.unpack_from(fmt, d, i)
            if tag == 0:
                break
            ents.append((tag, val))
        strtab = next((v for t, v in ents if t == 5), None)
        for va, off, fsz in loads:
            if strtab is not None and va <= strtab < va + fsz:
                strtab += off - va
                break
        names = []
        for t, v in ents:
            if t == 1:
                f.seek(strtab + v)
                names.append(f.read(256).split(b'\0')[0].decode())
        return is64, names


mods = modules()
V = {}
for line in open(varsfile):
    k, _, v = line.strip().partition('=')
    V[k] = v.strip('\'"').split()
pk = [n for k in V if k.startswith('PRODUCT_PACKAGES') for n in V[k]]
pk += ['com.android.vndk.v%s' % v for v in V.get('PRODUCT_EXTRA_VNDK_VERSIONS', [])]
pk += ['llndk.libraries.txt']
pk = [p for p in pk if not p.startswith('IdroidSlim-') and p != 'IdroidRemovePackages']
apps = makelists(os.path.join(here, '../remove_packages/Android.mk'))['LOCAL_OVERRIDES_PACKAGES']
groups = makelists(os.path.join(here, 'groups.mk'))


def selected(extra):
    over = set(apps) | set(extra)
    roots = []
    for p in pk:
        p = p.replace(':64', '')
        if p.endswith(':32'):
            roots.append(p[:-3] + '_32')
        else:
            roots += [p, p + '_32'] if p + '_32' in mods else [p]
    for p in roots:
        over |= set(mods.get(p, {}).get('over', []))

    def gone(n):
        return n in over or (n.endswith('_32') and n[:-3] in over)

    seen, todo = set(), [p for p in roots if not gone(p)]
    while todo:
        m = todo.pop()
        if m in seen or m not in mods:
            continue
        seen.add(m)
        for r in mods[m]['req']:
            r = r.replace(':64', '')
            if r.endswith(':32'):
                r = r[:-3] + '_32'
            elif m.endswith('_32') and r + '_32' in mods:
                r += '_32'
            if not gone(r):
                todo.append(r)
    return {f for m in seen for f in mods[m]['files']}


listfile = os.path.join(out, 'obj/PACKAGING/system_intermediates/file_list.txt')
image = {'system/' + l.strip() for l in open(listfile) if l.strip()}


def size(rel):
    p = out + rel
    return os.lstat(p).st_size if os.path.lexists(p) else 0


elf = {}
for rel in image:
    p = out + rel
    if os.path.isfile(p) and not os.path.islink(p):
        r = needed(p)
        if r:
            elf[rel] = r
for root, _, names in os.walk(out + 'apex'):
    for n in names:
        p = os.path.join(root, n)
        if not os.path.islink(p):
            r = needed(p)
            if r:
                elf[os.path.relpath(p, out)] = r


def unresolved(gone):
    """Libraries kept files need and nothing kept has."""
    dead = {re.sub(r'\.c?apex$', '', os.path.basename(f)) for f in gone if '/apex/' in f}

    def kept(rel):
        if rel.startswith('apex/'):
            return rel.split('/')[1] not in dead
        return rel not in gone

    have = {(elf[r][0], os.path.basename(r)) for r in elf if kept(r)}
    return {(r, lib) for r, (is64, libs) in elf.items() if kept(r)
            for lib in libs if (is64, lib) not in have}


base = selected([])
base_missing = unresolved(set())
total = sum(map(size, image))
print('image files: %.1f MB; simulation covers %.1f%%' %
      (total / 1e6, 100 * sum(map(size, image & base)) / total))


def report(name, names, show, gone=None):
    if gone is None:
        gone = (base - selected(names)) & image
        gone |= {f + '.fsv_meta' for f in gone} & image
        gone |= {f + '.prof' for f in gone} & image
    broken = unresolved(gone) - base_missing
    # Libraries that lose ART's JNI helpers: only Java ever loads them.
    jni = {(r, lib) for r, lib in broken
           if lib in ('libnativehelper.so', 'libnativeloader.so') and r.endswith('.so')}
    broken -= jni
    print('%-28s %7.1f MB %4d files  %d broken, %d Java-only JNI' %
          (name, sum(map(size, gone)) / 1e6, len(gone), len(broken), len(jni)))
    for rel, lib in sorted(broken)[:40]:
        print('      %s needs %s' % (rel, lib))
    if show:
        for f in sorted(gone, key=size, reverse=True):
            print('      %9d %s' % (size(f), f))


show = os.environ.get('SHOW', '').split()
names = groups['IDROID_SLIM_GROUPS']
for g in names:
    report(g, groups['IDROID_SLIM_' + g], g in show)
default = [g for g in names if g not in ('radios', 'tools')]
acc = []
for g in default:
    acc += groups['IDROID_SLIM_' + g]
    report('  cumulative +' + g, acc, False)
report('all + radios + tools', [m for g in names for m in groups['IDROID_SLIM_' + g]], False)
unknown = [m for g in names for m in groups['IDROID_SLIM_' + g] if m not in pk]
print('listed but not in PRODUCT_PACKAGES:', ' '.join(unknown) or 'none')
if len(sys.argv) > 3:
    with open(sys.argv[3]) as f:
        slim = {'system/' + l.strip() for l in f if l.strip()}
    report('the build in LIST', [], 'list' in show, image - slim)
    print('only in LIST:', ' '.join(sorted(slim - image)) or 'none')
