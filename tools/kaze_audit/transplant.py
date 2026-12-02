"""Vanilla SM64 functions, as IDO -O2 compiled them from the decomp, relocated to run in Kaze's ROM.

Kaze built the decomp's C with IDO -O2, so a vanilla function compiled the same way is the code he
started from. This takes named functions out of those objects and resolves every relocation against
Kaze's ROM: calls and globals from symbols.txt (symbols.py) or from Kaze's matching instructions, file
statics (.data/.bss) from Kaze's matching instructions, constants and jump tables copied along. The
result runs at a fixed address; Kaze's function starts jump to it.
usage: python3 transplant.py DECOMP_DIR RAM ROM OUT_PREFIX name,name,...   (writes OUT.bin, OUT.json)
"""
import difflib, json, struct, sys
from pathlib import Path

D = Path(sys.argv[1])
RAM = int(sys.argv[2], 0)
ROM = int(sys.argv[3], 0)
OUT = sys.argv[4]
WANT = []
FORCED = {}  # name -> Kaze address, for functions found by hand (name@0xADDR)
for w in sys.argv[5].split(','):
    name, _, addr = w.partition('@')
    WANT.append(name)
    if addr:
        FORCED[name] = int(addr, 16)
sys.argv = sys.argv[:2]
import o2diff, mdebug

R_32, R_26, R_HI16, R_LO16 = 2, 4, 5, 6


class NeedFunction(Exception):
    """A vanilla function Kaze dropped: bring it along too."""


def u32(d, o):
    return struct.unpack('>I', d[o:o + 4])[0]


def s16(v):
    v &= 0xFFFF
    return v - 0x10000 if v & 0x8000 else v


class Obj:
    def __init__(self, path):
        d = self.data = open(path, 'rb').read()
        shoff = u32(d, 0x20)
        shentsize, shnum, shstrndx = struct.unpack('>HHH', d[0x2E:0x34])
        self.secs = []
        for i in range(shnum):
            f = struct.unpack('>IIIIIIIIII', d[shoff + i * shentsize: shoff + i * shentsize + 40])
            self.secs.append(dict(name=f[0], type=f[1], offset=f[4], size=f[5], link=f[6], info=f[7]))
        names = self.secs[shstrndx]['offset']
        for s in self.secs:
            s['name'] = d[names + s['name']: d.index(b'\0', names + s['name'])].decode()
        self.byname = {s['name']: i for i, s in enumerate(self.secs)}
        self.syms = []
        for s in self.secs:
            if s['type'] == 2:
                strs = self.secs[s['link']]['offset']
                for k in range(s['size'] // 16):
                    nm, val, size, info, other, shndx = struct.unpack('>IIIBBH', d[s['offset'] + 16 * k: s['offset'] + 16 * k + 16])
                    self.syms.append(dict(name=d[strs + nm: d.index(b'\0', strs + nm)].decode(), value=val,
                                          type=info & 0xF, shndx=shndx))
        self.rels = {}
        for s in self.secs:
            if s['type'] == 9:
                target = self.secs[s['info']]['name']
                self.rels[target] = [(u32(d, s['offset'] + 8 * k), u32(d, s['offset'] + 8 * k + 4) >> 8,
                                      u32(d, s['offset'] + 8 * k + 4) & 0xFF) for k in range(s['size'] // 8)]
        self.procs = mdebug.procedures(path)

    def section(self, name):
        s = self.secs[self.byname[name]]
        return bytearray(self.data[s['offset']: s['offset'] + s['size']]) if s['type'] != 8 else bytearray(s['size'])

    def proc_range(self, name):
        starts = [v for v, _ in self.procs]
        for k, (v, n) in enumerate(self.procs):
            if n == name:
                end = starts[k + 1] if k + 1 < len(starts) else len(self.section('.text'))
                return v, end
        return None

    def proc_at(self, offset):
        for v, n in self.procs:
            if v == offset:
                return n
        return None


def norm(toks):
    """One token per instruction, registers and branch distances left out, Kaze's direct gCurrentObject
    loads made to look like vanilla's: for lining code up."""
    out = []
    for t in toks:
        t = o2diff.REGS.sub('R', t)
        if o2diff.BRANCHY.match(t.split(' ')[0]):
            t = t.split(' ')[0]
        out.append('lw R ADDR' if t == 'lw R,0(R)' else t)
    return out


def align(vtoks, ktoks_window):
    return difflib.SequenceMatcher(None, norm(vtoks), norm(ktoks_window), autojunk=False)


def kaze_symbols():
    m = {}
    for line in open(D / 'symbols.txt'):
        parts = line.split()
        if len(parts) >= 2:
            m[parts[0]] = int(parts[1], 16)
    return m


class Votes(dict):
    """key -> {address: weight}; the heaviest address is the answer."""

    def add(self, key, addr, weight=1):
        c = self.setdefault(key, {})
        c[addr] = c.get(addr, 0) + weight

    def best(self, key):
        c = self.get(key)
        return max(c, key=c.get) if c else None


BEHAVIOR_SEGMENT_ROM = 0x229320  # Kaze's segment 0x13 (behavior scripts), found from a known script


def plausible(name, addr):
    """A behavior script starts with BEGIN (command 0x00)."""
    if name.startswith('bhv') and (addr >> 24) == 0x13:
        rom = o2diff.KAZE_ROM
        off = BEHAVIOR_SEGMENT_ROM + (addr & 0xFFFFFF)
        return rom[off] == 0x00
    return True


CACHE = {}


def main():
    KSYM = kaze_symbols()
    if not CACHE:
        CACHE['match'] = o2diff.match_all()
        CACHE['ktoks'] = o2diff.load_kaze()[1]
        index = {}
        for i in range(len(CACHE['ktoks']) - 6):
            index.setdefault(tuple(CACHE['ktoks'][i:i + 6]), []).append(i)
        CACHE['index'] = index
        CACHE['harvested'] = Votes()
        CACHE['harvested_objects'] = set()
        CACHE['objs'] = {}
    results, kins, kaddr = CACHE['match']
    ktoks, index = CACHE['ktoks'], CACHE['index']

    # Which object holds each wanted function, and Kaze's copy of it.
    objs = CACHE['objs']
    where = {}
    for f, res in results.items():
        sub = 'game' if (D / 'o2/game' / f'{f}.o').exists() else 'engine'
        for name, ins, toks, calls, hits, pick in res:
            if name in WANT:
                where[name] = (f, sub, ins, toks, pick)
    missing = [n for n in WANT if n not in where]
    if missing:
        sys.exit(f'not in any object: {missing}')

    def obj(f, sub):
        if f not in objs:
            objs[f] = Obj(str(D / f'o2/{sub}/{f}.o'))
        return objs[f]

    # Harvest: (object, symbol key, addend) -> Kaze address, from instructions that line up. Exact matches
    # line up one for one; the wanted functions line up where they agree with Kaze's version.
    harvested = CACHE['harvested']

    KAZE_CODE = [(0x80151000, 0x80215000), (0x80283800, 0x80293C90)]

    def kaze_effective(lo, hi):
        """Addresses Kaze's instructions lo..hi form: lui/addiu/ori followed through registers, the
        address of each load, store and addiu where it's known."""
        regs, eff = {}, {}
        for k in range(lo, hi + 1):
            a, mn, ops, _ = kins[k]
            parts = ops.split(',') if ops else []
            m = o2diff.MEM.match(ops)
            if mn == 'lui':
                regs[parts[0]] = int(parts[1], 16) << 16
                continue
            if mn in ('addiu', 'ori') and len(parts) == 3:
                base = parts[1]
                if base in regs:
                    v = (regs[base] + int(parts[2], 0)) if mn == 'addiu' else (regs[base] | int(parts[2], 0))
                    regs[parts[0]] = v & 0xFFFFFFFF
                    eff[k] = regs[parts[0]]
                else:
                    regs.pop(parts[0], None)
                continue
            if m and m.group(3) in regs:
                eff[k] = (regs[m.group(3)] + int(m.group(2))) & 0xFFFFFFFF
            if parts and mn not in o2diff.STORES and not o2diff.BRANCHY.match(mn):
                regs.pop(parts[0], None)
        return eff

    def harvest(f, sub, ins, pairs, weight=1):
        o = obj(f, sub)
        rels = {off: (sym, typ) for off, sym, typ in o.rels.get('.text', [])}
        if not pairs:
            return
        eff = kaze_effective(min(k for _, k in pairs), max(k for _, k in pairs))
        his = {}
        for vi, ki in pairs:
            a, mn, ops, _ = ins[vi]
            if a not in rels:
                continue
            sym, typ = rels[a]
            s = o.syms[sym]
            key = s['name'] if s['type'] != 3 else (f, o.secs[s['shndx']]['name'])
            ka, kmn, kops, _ = kins[ki]
            if typ == R_26:
                m = o2diff.TARGET.search(kops)
                if m and s['type'] == 3:
                    vm = o2diff.TARGET.search(ops)
                    if vm:
                        harvested.add((key, int(vm.group(1), 16)), int(m.group(1), 16), weight)
                elif m:
                    harvested.add((key, 0), int(m.group(1), 16), weight)
            elif typ == R_HI16:
                his[ops.split(',')[0]] = int(ops.split(',')[1], 16)
            elif typ == R_LO16 and ki in eff:
                mm = o2diff.MEM.match(ops)
                vb, vlo = (mm.group(3), int(mm.group(2))) if mm else (ops.split(',')[1], int(ops.split(',')[2]))
                if vb not in his:
                    continue
                addr = eff[ki]
                is_code = s['type'] == 3 and o.secs[s['shndx']]['name'] == '.text'
                if not is_code and any(lo_ <= addr < hi_ for lo_, hi_ in KAZE_CODE):
                    continue  # a data address can't be in code: the pairing is wrong
                if isinstance(key, str) and not plausible(key, addr):
                    continue
                harvested.add((key, (his[vb] << 16) + vlo), addr, weight)

    if not CACHE['harvested_objects']:
        for f, res in results.items():
            sub = 'game' if (D / 'o2/game' / f'{f}.o').exists() else 'engine'
            for name, ins, toks, calls, hits, pick in res:
                if pick is not None:
                    harvest(f, sub, ins, [(k, pick + k) for k in range(len(ins))], 10)
        CACHE['harvested_objects'].add('(exact)')
    # Functions that differ line up only in part; in the objects we take code from, harvest those too
    # (a function Kaze rewrote past recognition is still found through its callers' calls).
    for f in sorted({w[0] for w in where.values()}):
        sub = 'game' if (D / 'o2/game' / f'{f}.o').exists() else 'engine'
        o = obj(f, sub)
        wanted_starts = {o.proc_range(n)[0] for n, w in where.items() if w[0] == f}
        for name, ins, toks, calls, hits, pick in results[f]:
            if pick is not None or len(toks) < 8 or (f, name) in CACHE['harvested_objects']:
                continue
            # Only callers of what we take: they lead to Kaze's copies of it.
            calls_here = {c for c in calls if isinstance(c, str)} & set(where)
            local = any(mn == 'jal' and rel and rel[1] == '.text' and o2diff.TARGET.search(ops)
                        and int(o2diff.TARGET.search(ops).group(1), 16) in wanted_starts
                        for a, mn, ops, rel in ins)
            if not calls_here and not local:
                continue
            CACHE['harvested_objects'].add((f, name))
            at, n = o2diff.locate(toks, ktoks, index)
            if at is None or n < 3:
                continue
            at = max(at, 0)
            sm = align(toks, ktoks[at: at + 3 * len(toks) + 200])
            if sum(b.size for b in sm.get_matching_blocks()) < 0.5 * len(toks):
                continue
            harvest(f, sub, ins, [(b.a + k, at + b.b + k) for b in sm.get_matching_blocks() for k in range(b.size)])

    def through_table(f, o_, name, start_):
        """Kaze's copy of a function reached through a table of pointers (interaction handlers, action
        tables): the table's address from code that uses it, then Kaze's entry at the same place."""
        for sec in ('.data', '.rodata'):
            for off, sym, typ in o_.rels.get(sec, []):
                s_ = o_.syms[sym]
                if typ != R_32:
                    continue
                if s_['type'] == 3:
                    if o_.secs[s_['shndx']]['name'] != '.text' or u32(o_.section(sec), off) != start_:
                        continue
                elif s_['name'] != name:
                    continue
                if not any(key == (f, sec) and t <= off for (key, t) in harvested):
                    harvest_section_users(f, sec)
                bases = [t for (key, t) in harvested if key == (f, sec) and t <= off]
                if bases:
                    base = max(bases)
                    k = int(o2diff.kaze_word(harvested.best(((f, sec), base)) + off - base), 16)
                    if k in kaddr_index:
                        return kaddr_index[k]
        return None

    def harvest_section_users(f, sec):
        sub2 = 'game' if (D / 'o2/game' / f'{f}.o').exists() else 'engine'
        o2 = obj(f, sub2)
        for n2, ins2, toks2, calls2, hits2, pick2 in results[f]:
            if not any(r and r[1] == sec for a, mn, ops, r in ins2):
                continue
            at, n = (pick2, len(toks2)) if pick2 is not None else o2diff.locate(toks2, ktoks, index)
            if at is None or n < 3:
                continue
            at = max(at, 0)
            sm = align(toks2, ktoks[at: at + 3 * len(toks2) + 200])
            harvest(f, sub2, ins2, [(b.a + k, at + b.b + k) for b in sm.get_matching_blocks() for k in range(b.size)])

    kaddr_index = {a: i for i, a in enumerate(kaddr)}

    def entry_like(k):
        """Kaze instruction k starts a function: right after the previous function's return (jr ra and
        its delay slot, then any padding)."""
        j = k - 1
        while j >= 0 and kins[j][1] == 'nop':
            j -= 1
        return any(kins[i][1] == 'jr' and kins[i][2] == 'ra' for i in (j - 1, j) if i >= 0)

    starts = {}  # name -> Kaze instruction index of the function we replace (absent: nothing to replace)
    for name, (f, sub, ins, toks, pick) in where.items():
        o_ = obj(f, sub)
        start_, _ = o_.proc_range(name)
        if name in FORCED:
            starts[name] = kaddr.index(FORCED[name])
            how = 'given'
        elif pick is not None:
            starts[name] = pick
            how = 'unchanged'
        elif ((f, '.text'), start_) in harvested or (name, 0) in harvested or name in KSYM:
            k = harvested.best(((f, '.text'), start_)) or harvested.best((name, 0)) or KSYM[name]
            starts[name] = kaddr.index(k)
            how = "Kaze's callers call it"
        else:
            at, n = o2diff.locate(toks, ktoks, index)
            table = through_table(f, o_, name, start_)
            if table is not None:
                starts[name] = table
                how = 'through a table of function pointers'
            elif at is not None and n >= max(5, len(toks) // 10) and entry_like(max(at, 0)):
                starts[name] = max(at, 0)
                how = f'{n} votes'
            else:
                print(f'{name}: no Kaze version to replace (only ours call it)')
                continue
        k0 = starts[name]
        print(f'{name}: Kaze version {kaddr[k0]:#x} ({how})')
        sm = align(toks, ktoks[k0: k0 + 3 * len(toks) + 200])
        harvest(f, sub, ins, [(b.a + k, k0 + b.b + k) for b in sm.get_matching_blocks() for k in range(b.size)])

    # Lay out code, then each object's constants.
    out = bytearray()
    placed = {}  # (object, text offset) -> new address, per wanted function
    funcs = []
    for name in WANT:
        f, sub, ins, toks, pick = where[name]
        o = obj(f, sub)
        start, end = o.proc_range(name)
        while len(out) % 8:
            out += b'\0'
        placed[(f, start)] = (RAM + len(out), end - start)
        funcs.append((name, f, start, end, RAM + len(out)))
        out += o.section('.text')[start:end]
    placed_names = {name: addr for name, f, start, end, addr in funcs}
    rodata = {}
    for f in sorted({w[0] for w in where.values()}):
        o = objs[f]
        for sec in ('.rodata', '.lit4', '.lit8'):
            if sec in o.byname:
                while len(out) % 16:
                    out += b'\0'
                rodata[(f, sec)] = RAM + len(out)
                out += o.section(sec)

    def new_text(f, offset):
        for (ff, start), (addr, size) in placed.items():
            if ff == f and start <= offset < start + size:
                return addr + offset - start
        return None

    def resolve(f, symidx, addend, what):
        o = objs[f]
        s = o.syms[symidx]
        if s['type'] == 3:  # section
            sec = o.secs[s['shndx']]['name']
            if sec == '.text':
                t = new_text(f, addend)
                if t is not None:
                    return t
                name = o.proc_at(addend)
                if name in KSYM:
                    return KSYM[name]
                if ((f, '.text'), addend) in harvested:
                    return harvested.best(((f, '.text'), addend))
                if name is not None:
                    raise NeedFunction(name)
                sys.exit(f'{what}: call to {hex(addend)} in {f}, which has no Kaze address')
            if (f, sec) in rodata:
                return rodata[(f, sec)] + addend
            if ((f, sec), addend) in harvested:
                return harvested.best(((f, sec), addend))
            near = [t for (key, t) in harvested if key == (f, sec) and 0 <= addend - t <= 0x100]
            if near:
                base = max(near)
                t = harvested.best(((f, sec), base)) + addend - base
                print(f'  {what}: {f} {sec}+{addend:#x} taken as {t:#x} ({sec}+{base:#x} is {harvested.best(((f, sec), base)):#x})')
                return t
            sys.exit(f'{what}: {f} {sec}+{addend:#x} has no Kaze address')
        name = s['name']
        if s['shndx'] != 0 and o.secs[s['shndx']]['name'] == '.text':
            t = new_text(f, s['value'] + addend)
            if t is not None:
                return t
        if name in placed_names:
            return placed_names[name] + addend
        if name in KSYM:
            return KSYM[name] + addend
        if (name, addend) in harvested:
            return harvested.best((name, addend))
        if (name, 0) in harvested:
            return harvested.best((name, 0)) + addend
        if harvest_users(name):
            if (name, addend) in harvested:
                return harvested.best((name, addend))
            if (name, 0) in harvested:
                return harvested.best((name, 0)) + addend
        k = find_function(name)
        if k is not None:
            print(f'  {what}: {name} taken as {kaddr[k]:#x} (found by its code)')
            return kaddr[k] + addend
        if any(n2 == name for res in results.values() for n2, *_ in res):
            raise NeedFunction(name)
        sys.exit(f'{what}: {name}+{addend:#x} has no Kaze address')

    def harvest_users(name):
        """Line up the vanilla functions that use a global with Kaze's, to read its address."""
        if ('users', name) in CACHE['harvested_objects']:
            return False
        CACHE['harvested_objects'].add(('users', name))
        found = False
        for f2, res in results.items():
            sub2 = 'game' if (D / 'o2/game' / f'{f2}.o').exists() else 'engine'
            for n2, ins2, toks2, calls2, hits2, pick2 in res:
                if not any(r and r[1] == name for a, mn, ops, r in ins2):
                    continue
                at, n = (pick2, len(toks2)) if pick2 is not None else o2diff.locate(toks2, ktoks, index)
                if at is None or n < 3:
                    continue
                at = max(at, 0)
                sm = align(toks2, ktoks[at: at + 3 * len(toks2) + 200])
                harvest(f2, sub2, ins2, [(b.a + k, at + b.b + k) for b in sm.get_matching_blocks() for k in range(b.size)])
                found = True
        return found

    def find_function(name):
        """Kaze's copy of a vanilla function nothing else locates: by votes, at a function entry."""
        for f2, res in results.items():
            for n2, ins2, toks2, calls2, hits2, pick2 in res:
                if n2 != name:
                    continue
                if pick2 is not None:
                    return pick2
                at, n = o2diff.locate(toks2, ktoks, index)
                if at is None or n < max(4, len(toks2) // 10):
                    return None
                for d in sorted(range(-8, 9), key=abs):
                    if 0 <= at + d < len(kins) and entry_like(at + d):
                        return at + d
        return None

    # Relocate code.
    resolved = []
    for name, f, start, end, addr in funcs:
        o = objs[f]
        base = addr - RAM
        rels = [(off, sym, typ) for off, sym, typ in o.rels.get('.text', []) if start <= off < end]
        for k, (off, sym, typ) in enumerate(rels):
            p = base + off - start
            insn = u32(out, p)
            what = f'{name}+{off - start:#x}'
            if typ == R_26:
                addend = (insn & 0x3FFFFFF) << 2 if o.syms[sym]['type'] == 3 else 0
                t = resolve(f, sym, addend, what)
                resolved.append([what, o.syms[sym]['name'] or o.proc_at(addend) or '.text', f'{t:#x}'])
                out[p:p + 4] = struct.pack('>I', (insn & 0xFC000000) | ((t >> 2) & 0x3FFFFFF))
            elif typ == R_HI16:
                lo = next(((o2, ty2) for o2, s2, ty2 in rels[k + 1:] if s2 == sym and ty2 == R_LO16), None)
                if lo is None:
                    sys.exit(f'{what}: HI16 without LO16')
                lo_insn = u32(o.section('.text'), lo[0])
                t = resolve(f, sym, ((insn & 0xFFFF) << 16) + s16(lo_insn), what)
                out[p:p + 4] = struct.pack('>I', (insn & 0xFFFF0000) | (((t + 0x8000) >> 16) & 0xFFFF))
                sname = o.syms[sym]['name'] or o.secs[o.syms[sym]['shndx']]['name']
                resolved.append([what, sname, f'{t:#x}'])
            elif typ == R_LO16:
                hi = next(((o2, ty2) for o2, s2, ty2 in reversed(rels[:k]) if s2 == sym and ty2 == R_HI16), None)
                hi_imm = (u32(o.section('.text'), hi[0]) & 0xFFFF) if hi else 0
                t = resolve(f, sym, (hi_imm << 16) + s16(insn), what)
                out[p:p + 4] = struct.pack('>I', (insn & 0xFFFF0000) | (t & 0xFFFF))
                if hi is not None:
                    hp = base + hi[0] - start
                    if (u32(out, hp) & 0xFFFF) != (((t + 0x8000) >> 16) & 0xFFFF):
                        sys.exit(f'{what}: LO16 target {t:#x} disagrees with its HI16')
            else:
                sys.exit(f'{what}: relocation type {typ}')
    # Relocate jump tables (R_MIPS_32 in constants that point at code we moved).
    for (f, sec), base in rodata.items():
        o = objs[f]
        for off, sym, typ in o.rels.get(sec, []):
            if typ != R_32:
                continue
            s = o.syms[sym]
            val = u32(out, base - RAM + off)
            target = s['value'] + val if s['type'] != 3 else val
            if s['type'] == 3 and o.secs[s['shndx']]['name'] == '.text':
                t = new_text(f, target)
                out[base - RAM + off: base - RAM + off + 4] = struct.pack('>I', t if t is not None else 0)
            else:
                out[base - RAM + off: base - RAM + off + 4] = struct.pack('>I', resolve(f, sym, val, f'{sec}+{off:#x}'))

    entries = []
    for name, f, start, end, addr in funcs:
        if name not in starts:
            continue
        k = kaddr[starts[name]]
        entries.append(dict(name=name, kaze=k, kaze_words=[int(o2diff.kaze_word(k), 16), int(o2diff.kaze_word(k + 4), 16)],
                            entry=addr))
    Path(OUT + '.bin').write_bytes(bytes(out))
    Path(OUT + '.json').write_text(json.dumps(dict(ram=RAM, rom=ROM, size=len(out), functions=entries,
                                                   resolved=resolved), indent=1))
    for e in entries:
        print(f"{e['name']:42s} kaze {e['kaze']:#x} -> {e['entry']:#x}")
    print(f'{len(out)} bytes')


while True:
    try:
        main()
        break
    except NeedFunction as e:
        print(f'bringing along {e.args[0]}, which Kaze dropped')
        WANT.append(e.args[0])
