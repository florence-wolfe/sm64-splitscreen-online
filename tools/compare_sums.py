#!/usr/bin/env python3
"""Compares the per-tick state hashes ("sum" lines) in two IS-Viewer logs.

Reports how many ticks both logs cover and the first tick whose hashes differ, naming which part
(random seed, Mario states, objects) diverged. Exits 1 on a mismatch.
"""
import re
import sys

SUM = re.compile(r"^sum (\d+) rng=(\w+) mario=(\w+) obj=(\w+) n=(\d+)")


def read_sums(path):
    sums = []
    for line in open(path, errors="replace"):
        m = SUM.match(line)
        if m:
            sums.append((int(m.group(1)), m.group(2), m.group(3), m.group(4), int(m.group(5))))
    return sums


def main():
    a, b = read_sums(sys.argv[1]), read_sums(sys.argv[2])
    common = min(len(a), len(b))
    print(f"{sys.argv[1]}: {len(a)} ticks, {sys.argv[2]}: {len(b)} ticks, comparing {common}")
    if common == 0:
        sys.exit("no ticks to compare")
    for x, y in zip(a, b):
        if x != y:
            parts = [name for name, i in (("tick", 0), ("rng", 1), ("mario", 2), ("objects", 3),
                                          ("active count", 4)) if x[i] != y[i]]
            print(f"first difference at tick {x[0]} (other log: tick {y[0]}): {', '.join(parts)}")
            print(f"  {x}\n  {y}")
            sys.exit(1)
    print(f"identical through tick {a[common - 1][0]}")


if __name__ == "__main__":
    main()
