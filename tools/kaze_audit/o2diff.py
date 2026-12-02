"""Finds what Kaze changed in vanilla SM64's code.

Vanilla's C (n64decomp, US) compiled with IDO -O2 like Kaze's build; each vanilla function's normalised
instructions are looked up in Kaze's code. Functions found unchanged anchor the rest: a function that
isn't found is diffed against Kaze's code between its file neighbours' matches.
Normalised: call targets -> CALL (checked separately), RAM addresses -> ADDR, branch targets -> offsets;
kept: registers, immediates, struct offsets, and float constants loaded from data (by value).
usage: python3 o2diff.py DECOMP_DIR [--semantic] [file ...]   (writes DECOMP_DIR/o2diff[-semantic].txt)
       python3 o2diff.py DECOMP_DIR --functions a,b   (where each is in Kaze's code and what differs)
"""
import difflib, re, struct, sys
from pathlib import Path

D = Path(sys.argv[1])
SEMANTIC = '--semantic' in sys.argv
ONLY = set(x for x in sys.argv[2:] if not x.startswith('--') and ',' not in x)
KAZE_ROM = (D / '../../baserom.z64').resolve().read_bytes()
KAZE_SEGS = [(0x80151000, 0x80222780, 0x1000), (0x80283800, 0x80293C90, 0xD2780)]
INS = re.compile(r'^\s*([0-9a-f]+):\t(\S+)\t?(.*)$')
REL = re.compile(r'^\s+([0-9a-f]+): (R_MIPS_\w+)\s+(\S+)')
FUN = re.compile(r'^([0-9a-f]+) <(.+)>:$')
MEM = re.compile(r'^([^,]+),(-?\d+)\((\w+)\)$')
TARGET = re.compile(r'(?:0x)?([0-9a-f]+)(?: <[^>]*>)?$')
STORES = {'sb', 'sh', 'sw', 'swc1', 'sdc1', 'sd', 'swl', 'swr', 'mtc1', 'dmtc1', 'ctc1', 'mtc0'}  # first operand read
BRANCHY = re.compile(r'^(b|bal|beq|bne|blez|bgtz|bltz|bgez|bc1[tf]|beqz|bnez)(l|al|all)?$')
LINK_ORDER = ['crash_screen', 'main', 'game_init', 'sound_init', 'rumble_init', 'level_update', 'interaction',
              'mario', 'mario_step', 'mario_actions_cutscene', 'mario_actions_automatic', 'mario_actions_stationary',
              'mario_actions_moving', 'mario_actions_airborne', 'mario_actions_submerged', 'mario_actions_object',
              'level_geo', 'mario_misc', 'memory', 'save_file', 'area', 'rendering_graph_node', 'profiler', 'camera',
              'debug_course', 'object_list_processor', 'object_helpers', 'behavior_actions', 'platform_displacement',
              'object_collision', 'spawn_object', 'spawn_sound', 'debug', 'screen_transition', 'shadow', 'skybox',
              'moving_texture', 'geo_misc', 'paintings', 'print', 'ingame_menu', 'envfx_snow', 'envfx_bubbles',
              'macro_special_objects', 'hud', 'obj_behaviors', 'obj_behaviors_2']


def kaze_word(addr, n=4):
    for s, e, o in KAZE_SEGS:
        if s <= addr < e:
            return KAZE_ROM[addr - s + o: addr - s + o + n].hex()
    return None


def sections(hexfile):
    out, cur = {}, None
    for line in hexfile.read_text().splitlines():
        m = re.match(r'^Contents of section (\S+):', line)
        if m:
            cur = out.setdefault(m.group(1), bytearray())
            continue
        m = re.match(r'^ ([0-9a-f]{4,}) ((?:[0-9a-f]{2,8} ?)+)', line)
        if m and cur is not None:
            cur.extend(bytes.fromhex(m.group(2).replace(' ', '')[:32]))
    return out


def s16(v):
    return v - 0x10000 if v & 0x8000 else v


def tokenize(ins, vanilla_sections=None):
    """ins: [(addr, mn, ops, reloc)] where reloc is (type, sym) for vanilla."""
    toks, calls = [], []
    hi = {}  # reg -> [symbol or None, hi value, token index, indexed]
    pending = {}  # branch target -> [(reg, entry)]: a lui in the branch's delay slot holds there too
    for i, (a, mn, ops, rel) in enumerate(ins):
        for reg, entry in pending.pop(a, []):
            hi.setdefault(reg, entry)
        parts = ops.split(',') if ops else []
        if mn in ('jal', 'j'):
            if rel:
                calls.append(rel[1])
            else:
                m = TARGET.search(ops)
                calls.append(int(m.group(1), 16) if m else None)
            toks.append(mn)
            continue
        if BRANCHY.match(mn):
            m = TARGET.search(ops)
            if m:
                rel_off = int(m.group(1), 16) - a
                toks.append(f'{mn} {",".join(parts[:-1])} {rel_off:+d}')
                continue
        if mn == 'lui':
            reg, v = parts[0], int(parts[1], 16)
            hi[reg] = [rel[1] if rel else None, v, len(toks), False]
            if i > 0 and BRANCHY.match(ins[i - 1][1]):
                m = TARGET.search(ins[i - 1][2])
                if m:
                    pending.setdefault(int(m.group(1), 16), []).append((reg, hi[reg]))
            ram = vanilla_sections is None and 0x8001 <= v <= 0x80FF
            toks.append(f'lui {reg} ADDR' if rel or ram else f'lui {reg} {v:#x}')
            continue
        if mn == 'addu' and len(parts) == 3 and parts[0] in hi and parts[0] in parts[1:]:
            hi[parts[0]][3] = True  # base + index: a table
            toks.append(f'{mn} {ops}')
            continue
        m = MEM.match(ops)
        base = m.group(3) if m else (parts[1] if mn == 'addiu' and len(parts) == 3 else None)
        tracked = base in hi
        if (rel and rel[0] == 'R_MIPS_LO16') or (vanilla_sections is None and tracked):
            if tracked:
                toks[hi[base][2]] = f'lui {base} ADDR'
            val = None
            if mn in ('lwc1', 'ldc1') and m and not (tracked and hi[base][3]):
                n = 4 if mn == 'lwc1' else 8
                if rel and vanilla_sections is not None:
                    sec = vanilla_sections.get(rel[1].split('+')[0]) if rel[1].startswith('.') else None
                    hh = hi.get(base, (None, 0))[1]
                    off = (hh << 16) + int(m.group(2))
                    if sec is not None and 0 <= off < len(sec):
                        val = sec[off:off + n].hex()
                elif tracked:
                    val = kaze_word(((hi[base][1] << 16) + int(m.group(2))) & 0xFFFFFFFF, n)
            if val is not None:
                toks.append(f'{mn} {m.group(1)} ={val}')
            else:
                toks.append(f'{mn} {parts[0]} ADDR')
            continue
        if parts and mn not in STORES and parts[0] in hi:
            hi.pop(parts[0], None)
        toks.append(f'{mn} {ops}')
    return toks, calls


REGS = re.compile(r'\$f\d+|\b(?:t\d|s[0-8]|v[01]|a[0-3]|at)\b')


def semantic(toks):
    """Registers and branch distances left out: what remains is what the code does."""
    out = []
    for t in toks:
        t = REGS.sub('R', t)
        t = re.sub(r' [+-]\d+$', '', t) if BRANCHY.match(t.split(' ')[0]) else t
        if t.startswith('nop') or t == 'move R,R':
            continue
        out.append(t)
    return out


def noise(tag, a, b):
    """Differences that aren't Kaze's edits: padding, and cameraToObject moving from +0x54 to +0x260."""
    if all(t.startswith('nop') for t in a + b):
        return True
    if tag == 'replace' and len(a) == len(b):
        return all(x == y or (x.endswith(',84') and y.endswith(',608') and x[:-3] == y[:-4]) for x, y in zip(a, b))
    return False


def load_vanilla(dis, hexf):
    secs = sections(hexf)
    funcs, cur, in_text = [], None, False
    for line in dis.read_text().splitlines():
        if line.startswith('Disassembly of section'):
            in_text = '.text' in line
            continue
        if not in_text:
            continue
        m = FUN.match(line)
        if m:
            cur = [m.group(2), []]
            funcs.append(cur)
            continue
        m = REL.match(line)
        if m and cur and cur[1]:
            a, mn, ops, _ = cur[1][-1]
            cur[1][-1] = (a, mn, ops, (m.group(2), m.group(3)))
            continue
        m = INS.match(line)
        if m and cur is not None:
            cur[1].append((int(m.group(1), 16), m.group(2), m.group(3).strip(), None))
    # IDO -O2 leaves static functions out of the symbol table; .mdebug has them all.
    import mdebug
    procs = mdebug.procedures(str(dis).replace('.dis', '.o'))
    if procs:
        allins = [x for _, ins in funcs for x in ins]
        starts = [v for v, _ in procs]
        funcs = []
        for k, (v, n) in enumerate(procs):
            end = starts[k + 1] if k + 1 < len(starts) else 1 << 30
            funcs.append([n, [x for x in allins if v <= x[0] < end]])
    out = []
    for name, ins in funcs:
        if not ins:
            continue
        while ins and ins[-1][1] == 'nop' and len(ins) > 2 and ins[-3][1] != 'jr':
            ins.pop()
        toks, calls = tokenize(ins, secs)
        out.append((name, ins, toks, calls))
    return out


def load_kaze():
    ins = []
    for f in ('main.dis', 'engine.dis'):
        for line in (D / 'kaze' / f).read_text().splitlines():
            m = INS.match(line)
            if m:
                ins.append((int(m.group(1), 16), m.group(2), m.group(3).strip(), None))
    toks, calls = [], []
    # Tokenise in chunks ending at each jr ra + delay slot, so lui tracking stays within a function.
    start = 0
    for i, (a, mn, ops, _) in enumerate(ins):
        if (mn == 'jr' and ops == 'ra') or i == len(ins) - 1:
            end = min(i + 2, len(ins))
            t, c = tokenize(ins[start:end])
            toks += t
            start = end
    return ins, toks


def match_all():
    """[(file, [[name, ins, toks, calls, hits, pick]])], Kaze's instructions and token stream."""
    kins, ktoks = load_kaze()
    kaddr = [a for a, *_ in kins]
    index = {}
    K = 6
    for i in range(len(ktoks) - K):
        index.setdefault(tuple(ktoks[i:i + K]), []).append(i)
    files = [f for f in LINK_ORDER if (D / 'o2/game' / f'{f}.dis').exists()]
    files += sorted(p.stem for p in (D / 'o2/engine').glob('*.dis'))
    results = {}
    for f in files:
        sub = 'game' if (D / 'o2/game' / f'{f}.dis').exists() else 'engine'
        res = []
        last = None
        for name, ins, toks, calls in load_vanilla(D / f'o2/{sub}/{f}.dis', D / f'o2/{sub}/{f}.hex'):
            hits = [p for p in index.get(tuple(toks[:K]), []) if ktoks[p:p + len(toks)] == toks] if len(toks) >= K else []
            pick = hits[0] if len(hits) == 1 else next((h for h in hits if last is None or h > last), hits[0] if hits else None)
            if pick is not None:
                last = pick + len(toks)
            res.append([name, ins, toks, calls, hits, pick])
        results[f] = res
    return results, kins, kaddr


def main():
    kins, ktoks = load_kaze()
    kaddr = [a for a, *_ in kins]
    index = {}
    K = 6
    for i in range(len(ktoks) - K):
        index.setdefault(tuple(ktoks[i:i + K]), []).append(i)
    files = [f for f in LINK_ORDER if (D / 'o2/game' / f'{f}.dis').exists()]
    files += sorted(p.stem for p in (D / 'o2/engine').glob('*.dis'))
    report = []
    totals = [0, 0, 0]
    name_at = {}
    results = {}
    for f in files:
        sub = 'game' if (D / 'o2/game' / f'{f}.dis').exists() else 'engine'
        funcs = load_vanilla(D / f'o2/{sub}/{f}.dis', D / f'o2/{sub}/{f}.hex')
        res = []
        for name, ins, toks, calls in funcs:
            hits = []
            if len(toks) >= K:
                for p in index.get(tuple(toks[:K]), []):
                    if ktoks[p:p + len(toks)] == toks:
                        hits.append(p)
            res.append([name, ins, toks, calls, hits])
        # Resolve: unique hits first; ambiguous ones by being after the previous match.
        last = None
        for r in res:
            hits = r[4]
            pick = None
            if len(hits) == 1:
                pick = hits[0]
            elif len(hits) > 1:
                after = [h for h in hits if last is None or h > last]
                pick = after[0] if after else hits[0]
            r.append(pick)
            if pick is not None:
                last = pick + len(r[2])
                name_at[kaddr[pick]] = r[0]
        results[f] = res
    # Second pass: report.
    out = []
    for f, res in results.items():
        if ONLY and f not in ONLY:
            continue
        matched = [r for r in res if r[5] is not None]
        totals[0] += len(res)
        totals[1] += len(matched)
        lines = []
        i = 0
        while i < len(res):
            if res[i][5] is not None:
                # Check calls in matched functions.
                name, ins, toks, calls, hits, pick = res[i]
                kcalls = [c for c in tokenize(kins[pick:pick + len(toks)])[1]]
                for vc, kc in zip(calls, kcalls):
                    kn = name_at.get(kc, f'{kc:#x}' if isinstance(kc, int) else kc)
                    if isinstance(vc, str) and not vc.startswith('.') and kn != vc and isinstance(kc, int) and kc in name_at:
                        lines.append(f'  CALL CHANGED in {name} (kaze {kaddr[pick]:#x}): vanilla calls {vc}, kaze calls {kn}')
                i += 1
                continue
            j = i
            while j < len(res) and res[j][5] is None:
                j += 1
            prev_end = None
            for k in range(i - 1, -1, -1):
                if res[k][5] is not None:
                    prev_end = res[k][5] + len(res[k][2])
                    break
            nxt = next((res[k][5] for k in range(j, len(res)) if res[k][5] is not None), None)
            names = [r[0] for r in res[i:j]]
            vt = [t for r in res[i:j] for t in r[2]]
            vins = [x for r in res[i:j] for x in r[1]]
            if prev_end is None or nxt is None or nxt <= prev_end or nxt - prev_end > 4 * len(vt) + 400:
                lines.append(f'  NOT LOCATED: {", ".join(names)} ({len(vt)} instructions)')
                totals[2] += len(names)
                i = j
                continue
            kt = ktoks[prev_end:nxt]
            if SEMANTIC:
                vt, kt = semantic(vt), semantic(kt)
                vins = [(0, '', '', None)] * len(vt)
                kaddr_map = None
            sm = difflib.SequenceMatcher(None, vt, kt, autojunk=False)
            lines.append(f'  CHANGED: {", ".join(names)}  vanilla {len(vt)} / kaze {len(kt)} instructions at '
                         f'{kaddr[prev_end]:#x}-{kaddr[nxt]:#x}  similarity {sm.ratio():.2f}')
            hunks = [o for o in sm.get_opcodes() if o[0] != 'equal' and not noise(o[0], vt[o[1]:o[2]], kt[o[3]:o[4]])]
            if not hunks:
                lines.pop()
                totals[1] += len(names)
                i = j
                continue
            for tag, i1, i2, j1, j2 in hunks:
                va = f'v+{vins[i1][0]:#x}' if i1 < len(vins) else ''
                ka = f'{kaddr[prev_end]:#x}+' if SEMANTIC else (f'{kaddr[prev_end + j1]:#x}' if prev_end + j1 < len(kaddr) else '')
                lines.append(f'    {tag} {va} kaze {ka}: {vt[i1:i2][:12]} -> {kt[j1:j2][:12]}')
            i = j
        if lines:
            out.append(f'== {f}: {len(matched)}/{len(res)} functions identical')
            out += lines
    (D / ('o2diff-semantic.txt' if SEMANTIC else 'o2diff.txt')).write_text('\n'.join(out) + '\n')
    print(f'functions: {totals[0]}, identical or only multiplayer offsets: {totals[1]}, changed or not found: {totals[0]-totals[1]}')


def locate(vt, ktoks, index, K=6):
    """Kaze token index where vanilla tokens vt best align, by votes of shared K-grams, and the votes."""
    from collections import Counter
    votes = Counter()
    for i in range(len(vt) - K + 1):
        for p in index.get(tuple(vt[i:i + K]), [])[:50]:
            votes[p - i] += 1
    if not votes:
        return None, 0
    return votes.most_common(1)[0]


def report_functions(names):
    """Each named vanilla function: where it sits in Kaze's code and what differs (registers ignored)."""
    results, kins, kaddr = match_all()
    kins2, ktoks = load_kaze()
    index = {}
    K = 6
    for i in range(len(ktoks) - K):
        index.setdefault(tuple(ktoks[i:i + K]), []).append(i)
    out = []
    for f, res in results.items():
        for name, ins, toks, calls, hits, pick in res:
            if name not in names:
                continue
            if pick is not None:
                out.append(f'== {name} ({f}): identical at {kaddr[pick]:#x}')
                continue
            at, n = locate(toks, ktoks, index)
            if at is None:
                out.append(f'== {name} ({f}): not found')
                continue
            at = max(at, 0)
            # Kaze's function runs to its jr ra + delay slot; allow growth.
            end = at
            limit = min(len(ktoks), at + 3 * len(toks) + 200)
            while end < limit and not (kins[end][1] == 'jr' and kins[end][2] == 'ra' and end - at >= len(toks) // 2):
                end += 1
            end = min(end + 2, len(ktoks))
            vt, kt = semantic(toks), semantic(ktoks[at:end])
            sm = difflib.SequenceMatcher(None, vt, kt, autojunk=False)
            out.append(f'== {name} ({f}): kaze {kaddr[at]:#x}-{kaddr[end - 1]:#x}, {n} votes, similarity {sm.ratio():.2f}')
            for tag, i1, i2, j1, j2 in sm.get_opcodes():
                if tag != 'equal':
                    out.append(f'    {tag}: {vt[i1:i2][:14]} -> {kt[j1:j2][:14]}')
    print('\n'.join(out))


if __name__ == "__main__":
    if '--functions' in sys.argv:
        report_functions(set(sys.argv[sys.argv.index('--functions') + 1].split(',')))
    else:
        main()
