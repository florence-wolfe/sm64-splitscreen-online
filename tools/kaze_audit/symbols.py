"""Vanilla symbol -> address in Kaze's ROM, from functions o2diff.py found unchanged: each relocation
in the vanilla object pairs with the address Kaze's instruction at the same place uses.
usage: python3 symbols.py DECOMP_DIR [name ...]   (writes DECOMP_DIR/symbols.txt, prints the names given)"""
import sys
from collections import Counter, defaultdict
sys.argv = sys.argv[:2] + [a for a in sys.argv[2:]]
import o2diff

names = set(sys.argv[2:])
results, kins, kaddr = o2diff.match_all()
votes = defaultdict(Counter)
for f, res in results.items():
    for name, ins, toks, calls, hits, pick in res:
        if pick is None:
            continue
        votes[name][kaddr[pick]] += 10
        his = {}
        for k, (a, mn, ops, rel) in enumerate(ins):
            ka, kmn, kops, _ = kins[pick + k]
            if rel is None:
                continue
            typ, sym = rel
            if sym.startswith('.'):
                continue
            if typ == 'R_MIPS_26':
                m = o2diff.TARGET.search(kops)
                if m:
                    votes[sym][int(m.group(1), 16)] += 1
            elif typ == 'R_MIPS_HI16':
                his[kops.split(',')[0]] = int(kops.split(',')[1], 16)
            elif typ == 'R_MIPS_LO16':
                m = o2diff.MEM.match(kops)
                parts = kops.split(',')
                base, lo = (m.group(3), int(m.group(2))) if m else ((parts[1], int(parts[2])) if len(parts) == 3 else (None, None))
                if base in his:
                    votes[sym][((his[base] << 16) + lo) & 0xFFFFFFFF] += 1
out = []
for sym in sorted(votes):
    addr, n = votes[sym].most_common(1)[0]
    alt = len(votes[sym]) > 1
    out.append(f'{sym:40s} {addr:#010x}{"  (also " + ", ".join(hex(a) for a in list(votes[sym])[1:4]) + ")" if alt else ""}')
open(o2diff.D / 'symbols.txt', 'w').write('\n'.join(out) + '\n')
for line in out:
    if not names or line.split()[0] in names:
        print(line)
