#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Sums up igsi-touchbench's output: report.py FILE...

For each mark, over the windows from each finger-down (WINDOWS): frames shown, the
rate, the gaps between frames (a gap past 1.5 refreshes is a missed frame), the time from the
finger to the first new frame, and the clocks. Frames of several files of one mark are pooled.
"""
import sys

# How long after finger-down a gesture moves: later frames are what idles on screen (the Clock
# icon's hand, at 30 a second) and would count as missed.
WINDOWS = {"launch": .7e9, "scroll": 1.3e9, "close": .7e9, "pages": .65e9}
REFRESH = 1e9 / 120


def pct(v, p):
    v = sorted(v)
    return v[min(len(v) - 1, int(p * len(v)))] if v else float("nan")


def load(path, marks):
    frames, touches, clocks, mark = [], [], [], "?"
    for line in open(path):
        f = line.split()
        if not f:
            continue
        if f[0] == "mark":
            mark = f[1]
        elif f[0] == "touch":
            touches.append((mark, int(f[1])))
        elif f[0] == "frame":
            frames.append(int(f[2]))
        elif f[0] == "clk":
            clocks.append([int(x or 0) for x in f[1:]])
    frames.sort()
    for i, (mark, t) in enumerate(touches):
        end = t + WINDOWS.get(mark, 1e9)
        if i + 1 < len(touches):
            end = min(end, touches[i + 1][1])
        m = marks.setdefault(mark, {"gaps": [], "n": 0, "span": 0, "first": [], "clk": []})
        here = [p for p in frames if t <= p < end]
        if here:
            m["first"].append((here[0] - t) / 1e6)
        # Gaps inside the motion only: the list coming to rest is not a dropped frame.
        for a, b in zip(here, here[1:]):
            if b - a < 250e6:
                m["gaps"].append((b - a) / 1e6)
                m["span"] += b - a
                m["n"] += 1
        m["clk"] += [c for c in clocks if t <= c[0] < end]


marks = {}
for path in sys.argv[1:]:
    load(path, marks)
print(f"{'mark':14}{'frames':>7}{'fps':>7}{'p50':>7}{'p90':>7}{'p99':>7}{'>12ms':>7}{'>25ms':>7}"
      f"{'first':>7}{'gpuMHz':>8}{'busy':>6}{'cpu4MHz':>8}")
for name, m in marks.items():
    if name == "?":
        continue
    g, c = m["gaps"], m["clk"]
    avg = lambda i: sum(x[i] for x in c) / len(c) if c else 0
    late = lambda ms: f"{100 * sum(x > ms for x in g) / len(g):.1f}%" if g else "-"
    print(f"{name:14}{m['n']:7}{m['n'] / (m['span'] / 1e9) if m['span'] else 0:7.1f}"
          f"{pct(g, .5):7.1f}{pct(g, .9):7.1f}{pct(g, .99):7.1f}{late(12.5):>7}{late(25):>7}"
          f"{pct(m['first'], .5):7.0f}{avg(1) / 1000:8.0f}{avg(2):6.0f}{avg(4) / 1000:8.0f}")
