"""Procedure names and .text offsets from an IDO object's .mdebug (ECOFF symbolic) section, statics
included: IDO -O2 leaves static functions out of the ELF symbol table."""
import struct


def procedures(path):
    data = open(path, 'rb').read()
    # ELF32 big-endian section headers.
    shoff, = struct.unpack('>I', data[0x20:0x24])
    shentsize, shnum, shstrndx = struct.unpack('>HHH', data[0x2E:0x34])
    secs = [struct.unpack('>IIIIIIIIII', data[shoff + i * shentsize: shoff + i * shentsize + 40]) for i in range(shnum)]
    names_off = secs[shstrndx][4]
    md = None
    for s in secs:
        name = data[names_off + s[0]: data.index(b'\0', names_off + s[0])].decode()
        if name == '.mdebug':
            md = s[4]
    if md is None:
        return []
    h = struct.unpack('>hhI' + 'I' * 22, data[md: md + 96])
    magic = h[0]
    assert magic == 0x7009, hex(magic)
    (ilineMax, cbLine, cbLineOffset, idnMax, cbDnOffset, ipdMax, cbPdOffset, isymMax, cbSymOffset, ioptMax,
     cbOptOffset, iauxMax, cbAuxOffset, issMax, cbSsOffset, issExtMax, cbSsExtOffset, ifdMax, cbFdOffset,
     crfd, cbRfdOffset, iextMax) = h[2:24]
    procs = []
    for f in range(ifdMax):
        fd = data[cbFdOffset + f * 72: cbFdOffset + (f + 1) * 72]
        adr, rss, issBase, cbSs, isymBase, csym = struct.unpack('>IiiiiI', fd[:24])
        for k in range(csym):
            o = cbSymOffset + (isymBase + k) * 12
            iss, value, bits = struct.unpack('>iII', data[o:o + 12])
            st, sc = bits >> 26, (bits >> 21) & 0x1F
            if st in (6, 14) and sc == 1:  # stProc / stStaticProc in scText
                so = cbSsOffset + issBase + iss
                procs.append((value, data[so: data.index(b'\0', so)].decode()))
    return sorted(set(procs))


if __name__ == '__main__':
    import sys
    for v, n in procedures(sys.argv[1]):
        print(f'{v:#07x} {n}')
