#!/usr/bin/env python3
"""BPS patches (byuu's format, which Floating IPS, ROM Patcher JS and other patchers apply). The release
is one patch from Super Mario 64 (USA) to our ROM, Kaze's hack included, so players need only their
vanilla ROM. `create` copies from the vanilla ROM whatever it can: the ranges at the same place, and
ranges that moved, such as vanilla's font block (tools/patch_rom.py), so the patch carries only what
vanilla doesn't have.

usage: tools/bps.py create SOURCE TARGET PATCH
       tools/bps.py apply SOURCE PATCH OUT
       tools/bps.py test
"""
import struct
import sys
import zlib

SOURCE_READ, TARGET_READ, SOURCE_COPY, TARGET_COPY = range(4)
MIN_SAME_PLACE = 4  # a run at the same offset in the source, worth an action
MIN_COPY = 8  # a source or target copy (it also costs an offset)
INDEX_STRIDE = 4  # source positions indexed for copies
CANDIDATES = 4  # source positions kept per 8-byte key


def encode_number(n):
    out = bytearray()
    while True:
        x = n & 0x7F
        n >>= 7
        if n == 0:
            out.append(0x80 | x)
            return bytes(out)
        out.append(x)
        n -= 1


def decode_number(data, at):
    value, shift = 0, 1
    while True:
        x = data[at]
        at += 1
        value += (x & 0x7F) * shift
        if x & 0x80:
            return value, at
        shift <<= 7
        value += shift


def encode_offset(delta):
    return encode_number(abs(delta) << 1 | (delta < 0))


def apply(source, patch):
    if patch[:4] != b"BPS1":
        raise ValueError("not a BPS patch")
    source_size, at = decode_number(patch, 4)
    target_size, at = decode_number(patch, at)
    metadata_size, at = decode_number(patch, at)
    at += metadata_size
    source_crc, target_crc, patch_crc = struct.unpack("<III", patch[-12:])
    if zlib.crc32(patch[:-4]) != patch_crc:
        raise ValueError("the patch is damaged (CRC32)")
    if len(source) != source_size or zlib.crc32(source) != source_crc:
        raise ValueError("this patch is for another ROM (size or CRC32 differs)")
    out = bytearray(target_size)
    out_at = source_relative = target_relative = 0
    while at < len(patch) - 12:
        data, at = decode_number(patch, at)
        command, length = data & 3, (data >> 2) + 1
        if command == SOURCE_READ:
            out[out_at:out_at + length] = source[out_at:out_at + length]
        elif command == TARGET_READ:
            out[out_at:out_at + length] = patch[at:at + length]
            at += length
        elif command == SOURCE_COPY:
            delta, at = decode_number(patch, at)
            source_relative += -(delta >> 1) if delta & 1 else delta >> 1
            out[out_at:out_at + length] = source[source_relative:source_relative + length]
            source_relative += length
        else:  # TARGET_COPY: byte by byte, as the ranges may overlap
            delta, at = decode_number(patch, at)
            target_relative += -(delta >> 1) if delta & 1 else delta >> 1
            for i in range(length):
                out[out_at + i] = out[target_relative + i]
            target_relative += length
        out_at += length
    if zlib.crc32(out) != target_crc:
        raise ValueError("patching went wrong (target CRC32)")
    return bytes(out)


def match_length(a, a_at, b, b_at, limit):
    n = 0
    while n + 64 <= limit and a[a_at + n:a_at + n + 64] == b[b_at + n:b_at + n + 64]:
        n += 64
    while n < limit and a[a_at + n] == b[b_at + n]:
        n += 1
    return n


def create(source, target):
    """Greedy: at each target position the longest of a same-place run, a copy from anywhere in the
    source, or a copy from earlier in the target (data the hack repeats, runs of one byte); otherwise
    a literal byte."""
    index = {}
    for p in range(0, len(source) - 7, INDEX_STRIDE):
        found = index.setdefault(source[p:p + 8], [])
        if len(found) < CANDIDATES:
            found.append(p)
    target_index = {}  # filled in as the target is written
    indexed = 0

    out = bytearray(b"BPS1")
    out += encode_number(len(source)) + encode_number(len(target)) + encode_number(0)
    stats = {"same place": 0, "source copies": 0, "target copies": 0, "literals": 0}
    literal_from = None
    source_relative = target_relative = 0

    def action(command, length):
        out.extend(encode_number((length - 1) << 2 | command))

    def flush_literals(end):
        nonlocal literal_from
        if literal_from is not None:
            action(TARGET_READ, end - literal_from)
            out.extend(target[literal_from:end])
            stats["literals"] += end - literal_from
            literal_from = None

    i, n = 0, len(target)
    while i < n:
        while indexed + 8 <= i:
            found = target_index.setdefault(target[indexed:indexed + 8], [])
            if len(found) < CANDIDATES:
                found.append(indexed)
            indexed += INDEX_STRIDE
        same = match_length(source, i, target, i, min(n, len(source)) - i) if i < len(source) else 0
        run, run_at = (match_length(target, i - 1, target, i, n - i), i - 1) if i > 0 else (0, 0)
        if i + 8 <= n:
            for p in target_index.get(target[i:i + 8], ()):
                length = match_length(target, p, target, i, n - i)
                if length > run:
                    run, run_at = length, p
        best_at, best = None, 0
        if i + 8 <= n:
            candidates = list(index.get(target[i:i + 8], ()))
            if source_relative + 8 <= len(source):
                candidates.append(source_relative)  # carrying on from the last copy costs least
            for p in candidates:
                length = match_length(source, p, target, i, min(n - i, len(source) - p))
                if length > best:
                    best_at, best = p, length
        if same >= MIN_SAME_PLACE and same >= best and same >= run:
            flush_literals(i)
            action(SOURCE_READ, same)
            stats["same place"] += same
            i += same
        elif best >= MIN_COPY and best >= run:
            flush_literals(i)
            action(SOURCE_COPY, best)
            out.extend(encode_offset(best_at - source_relative))
            source_relative = best_at + best
            stats["source copies"] += best
            i += best
        elif run >= MIN_COPY:
            flush_literals(i)
            action(TARGET_COPY, run)
            out.extend(encode_offset(run_at - target_relative))
            target_relative = run_at + run
            stats["target copies"] += run
            i += run
        else:
            if literal_from is None:
                literal_from = i
            i += 1
    flush_literals(n)
    out += struct.pack("<II", zlib.crc32(source), zlib.crc32(target))
    out += struct.pack("<I", zlib.crc32(out))
    return bytes(out), stats


def test():
    for n in (0, 1, 127, 128, 129, 16511, 16512, 2**32):
        assert decode_number(encode_number(n), 0) == (n, len(encode_number(n))), n
    source = bytes(range(256)) * 8 + b"\xff" * 300
    target = bytearray(source)
    target[100:110] = b"0123456789"  # literals
    target[500:600] = source[1500:1600]  # moved: a source copy
    target[1600:1700] = b"\x00" * 100  # a run: a target copy
    target += b"\x55" * 40  # longer than the source
    patch, stats = create(source, bytes(target))
    assert apply(source, patch) == target
    assert stats["literals"] < 20 and stats["source copies"] >= 100, stats
    print("bps.py: ok")


def main():
    if sys.argv[1:2] == ["test"]:
        return test()
    if len(sys.argv) != 5 or sys.argv[1] not in ("create", "apply"):
        sys.exit(__doc__)
    first, second = (open(path, "rb").read() for path in sys.argv[2:4])
    if sys.argv[1] == "apply":
        open(sys.argv[4], "wb").write(apply(first, second))
        return
    patch, stats = create(first, second)
    if apply(first, patch) != second:
        sys.exit("bps.py: the patch doesn't reproduce the target")
    open(sys.argv[4], "wb").write(patch)
    print(f"wrote {sys.argv[4]}: {len(patch)} bytes; " + ", ".join(f"{k} {v}" for k, v in stats.items()))


if __name__ == "__main__":
    main()
