#!/usr/bin/env python3
"""Ranks functions by the guest instructions tools/profile/tbprof.c counted between two snapshots.

    tbprof_report.py PROGRAM BEFORE AFTER [--frames N] [--top 40] [--vcpu K]

PROGRAM the host build (its symbols: nm), BEFORE/AFTER two snapshots (PREFIX.0, PREFIX.1). Per guest thread (vcpu):
the instructions, then the functions that executed the most, with their loads/stores and floating-point instructions,
per game frame when --frames gives the frames between the snapshots.
"""
import argparse
import bisect
import subprocess
import sys
from collections import defaultdict


def load(path):
    blocks = {}
    with open(path) as f:
        for line in f:
            p = line.split()
            pc, insns, mem, fp = int(p[0], 16), int(p[1]), int(p[2]), int(p[3])
            counts = [int(x) for x in p[4:]]
            key = (pc, insns)
            if key in blocks:
                old = blocks[key][2]
                counts = [a + b for a, b in zip(counts + [0] * (len(old) - len(counts)), old + [0] * (len(counts) - len(old)))]
            blocks[key] = (mem, fp, counts)
    return blocks


def symbols(program):
    out = subprocess.run(["powerpc-linux-gnu-nm", "-C", "--defined-only", "-n", program], capture_output=True,
                         text=True, check=True).stdout
    addrs, names = [], []
    for line in out.splitlines():
        p = line.split(None, 2)
        if len(p) == 3 and p[1] in "tTwW":
            addrs.append(int(p[0], 16))
            names.append(p[2])
    return addrs, names


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("program")
    ap.add_argument("before")
    ap.add_argument("after")
    ap.add_argument("--frames", type=float, default=0)
    ap.add_argument("--top", type=int, default=40)
    ap.add_argument("--vcpu", type=int, default=-1, help="only this thread (default: every busy one)")
    args = ap.parse_args()
    a, b = load(args.before), load(args.after)
    addrs, names = symbols(args.program)
    per = defaultdict(lambda: defaultdict(lambda: [0, 0, 0]))  # vcpu -> function -> [insns, mem, fp]
    totals = defaultdict(lambda: [0, 0, 0])
    for key, (mem, fp, counts) in b.items():
        before = a.get(key, (0, 0, []))[2]
        pc, insns = key
        i = bisect.bisect_right(addrs, pc) - 1
        name = names[i] if i >= 0 else f"?{pc:08x}"
        for v, c in enumerate(counts):
            d = c - (before[v] if v < len(before) else 0)
            if d <= 0:
                continue
            f = per[v][name]
            f[0] += d * insns
            f[1] += d * mem
            f[2] += d * fp
            t = totals[v]
            t[0] += d * insns
            t[1] += d * mem
            t[2] += d * fp
    scale = 1.0 / args.frames if args.frames else 1.0
    unit = "per frame" if args.frames else "total"
    busy = sorted(totals, key=lambda v: -totals[v][0])
    print(f"threads ({unit}, millions of instructions / loads+stores / floating point):")
    for v in busy:
        t = totals[v]
        if t[0] * scale < 1e4:
            continue
        print(f"  vcpu {v}: {t[0] * scale / 1e6:9.2f} M  mem {t[1] * scale / 1e6:7.2f} M  fp {t[2] * scale / 1e6:7.2f} M")
    for v in busy:
        if args.vcpu >= 0 and v != args.vcpu:
            continue
        t = totals[v]
        if t[0] * scale < 1e5:
            continue
        print(f"\nvcpu {v}: {t[0] * scale / 1e6:.2f} M instructions {unit}")
        fns = sorted(per[v].items(), key=lambda kv: -kv[1][0])
        for name, (n, mem, fp) in fns[:args.top]:
            print(f"  {100.0 * n / t[0]:5.1f}%  {n * scale / 1e6:8.3f} M  mem {100.0 * mem / max(n, 1):3.0f}%  "
                  f"fp {100.0 * fp / max(n, 1):3.0f}%  {name[:110]}")


if __name__ == "__main__":
    sys.exit(main())
