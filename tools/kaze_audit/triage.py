"""Meaningful differences (registers, branch distances and Kaze's direct gCurrentObject loads ignored) of
the named vanilla functions against Kaze's code. usage: python3 triage.py DECOMP_DIR name,name,..."""
import sys, difflib
names = set(sys.argv[2].split(','))
sys.argv = sys.argv[:2]
import o2diff
results, kins, kaddr = o2diff.match_all()
_, ktoks = o2diff.load_kaze()
index = {}
for i in range(len(ktoks) - 6):
    index.setdefault(tuple(ktoks[i:i + 6]), []).append(i)
quirk = lambda t: 'lw R ADDR' if t == 'lw R,0(R)' else t
for f, res in results.items():
    for name, ins, toks, calls, hits, pick in res:
        if name not in names:
            continue
        at, n = o2diff.locate(toks, ktoks, index)
        if pick is not None or at is None:
            print(f'== {name}: {"same" if pick is not None else "not found"}'); continue
        at = max(at, 0); end = at
        while end < len(ktoks) and end < at + 3 * len(toks) + 200 and not (kins[end][1] == 'jr' and kins[end][2] == 'ra' and end - at >= len(toks) // 2):
            end += 1
        vt = [quirk(t) for t in o2diff.semantic(toks)]
        kt = [quirk(t) for t in o2diff.semantic(ktoks[at:end + 2])]
        sm = difflib.SequenceMatcher(None, vt, kt, autojunk=False)
        vcalls = [c for c in calls if isinstance(c, str)]
        kc = [o2diff.TARGET.search(ops) for a, mn, ops, _ in kins[at:end + 2] if mn == 'jal']
        print(f'== {name} kaze {kaddr[at]:#x}-{kaddr[end + 1]:#x} sim {sm.ratio():.2f}\n   vanilla calls {vcalls}\n   kaze calls {[m.group(1) for m in kc if m]}')
        for tag, i1, i2, j1, j2 in sm.get_opcodes():
            if tag != 'equal':
                print(f'   {tag}: {vt[i1:i2][:10]} -> {kt[j1:j2][:10]}')
