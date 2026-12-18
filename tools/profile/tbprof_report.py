#!/usr/bin/env python3
"""Ranks functions by the guest instructions tools/profile/tbprof.c counted between two snapshots.

    tbprof_report.py PROGRAM BEFORE AFTER [--frames N] [--top 40] [--vcpu K]

PROGRAM the host build (its symbols: nm), BEFORE/AFTER two snapshots (PREFIX.0, PREFIX.1). Per guest thread (vcpu):
the instructions, then the functions that executed the most, with their loads/stores and floating-point instructions,
per game frame when --frames gives the frames between the snapshots. Snapshots made with lhs=1 also give the modelled
load-hit-stores; --lhs-cost N (default 20) ranks the functions by instructions + N * load-hit-stores (about 40 cycles
each, at an in-order core's half an instruction a cycle).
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
            rest = p[4:]
            lhs = []
            if ";" in rest:
                k = rest.index(";")
                rest, lhs = rest[:k], [int(x) for x in rest[k + 1:]]
            counts = [int(x) for x in rest]
            key = (pc, insns)
            if key in blocks:
                old, oldl = blocks[key][2], blocks[key][3]
                counts = add(counts, old)
                lhs = add(lhs, oldl)
            blocks[key] = (mem, fp, counts, lhs)
    return blocks


def add(a, b):
    n = max(len(a), len(b))
    return [(a[i] if i < len(a) else 0) + (b[i] if i < len(b) else 0) for i in range(n)]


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
    ap.add_argument("--lhs-cost", type=float, default=20)
    args = ap.parse_args()
    a, b = load(args.before), load(args.after)
    addrs, names = symbols(args.program)
    per = defaultdict(lambda: defaultdict(lambda: [0, 0, 0, 0]))  # vcpu -> function -> [insns, mem, fp, lhs]
    totals = defaultdict(lambda: [0, 0, 0, 0])
    for key, (mem, fp, counts, lhs) in b.items():
        old = a.get(key, (0, 0, [], []))
        pc, insns = key
        i = bisect.bisect_right(addrs, pc) - 1
        name = names[i] if i >= 0 else f"?{pc:08x}"
        for v in range(max(len(counts), len(lhs))):
            d = (counts[v] if v < len(counts) else 0) - (old[2][v] if v < len(old[2]) else 0)
            dl = (lhs[v] if v < len(lhs) else 0) - (old[3][v] if v < len(old[3]) else 0)
            if d <= 0 and dl <= 0:
                continue
            for acc in (per[v][name], totals[v]):
                acc[0] += d * insns
                acc[1] += d * mem
                acc[2] += d * fp
                acc[3] += dl
    scale = 1.0 / args.frames if args.frames else 1.0
    unit = "per frame" if args.frames else "total"
    cost = lambda t: t[0] + args.lhs_cost * t[3]
    busy = sorted(totals, key=lambda v: -cost(totals[v]))
    print(f"threads ({unit}, millions: instructions / loads+stores / floating point / load-hit-stores / "
          f"cost = instructions + {args.lhs_cost:g} x load-hit-stores):")
    for v in busy:
        t = totals[v]
        if t[0] * scale < 1e4:
            continue
        print(f"  vcpu {v}: {t[0] * scale / 1e6:9.2f} M  mem {t[1] * scale / 1e6:7.2f} M  fp {t[2] * scale / 1e6:7.2f} M"
              f"  lhs {t[3] * scale / 1e6:7.3f} M  cost {cost(t) * scale / 1e6:9.2f} M")
    for v in busy:
        if args.vcpu >= 0 and v != args.vcpu:
            continue
        t = totals[v]
        if t[0] * scale < 1e5:
            continue
        print(f"\nvcpu {v}: {t[0] * scale / 1e6:.2f} M instructions, {t[3] * scale / 1e6:.3f} M load-hit-stores, "
              f"cost {cost(t) * scale / 1e6:.2f} M {unit}")
        fns = sorted(per[v].items(), key=lambda kv: -cost(kv[1]))
        for name, f in fns[:args.top]:
            n, mem, fp, lhs = f
            print(f"  {100.0 * cost(f) / max(cost(t), 1):5.1f}%  cost {cost(f) * scale / 1e6:8.3f} M  insns "
                  f"{n * scale / 1e6:7.3f} M  lhs {lhs * scale / 1e3:7.1f} K  mem {100.0 * mem / max(n, 1):3.0f}%  "
                  f"fp {100.0 * fp / max(n, 1):3.0f}%  {name[:100]}")

if __name__ == "__main__":
    sys.exit(main())
