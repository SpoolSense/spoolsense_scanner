#!/usr/bin/env python3
# Re-run with: python3 test/native/gen_bambu_zip_vectors.py  (writes bambu_inflate_vectors.h and bambu_zip_vectors.h next to it)
"""Test vectors for BambuInflate, BambuCrc32 and BambuZip (#388).

CI has no zlib, so the packed streams and small zips are made here and kept
in two headers. Every stream is run through zlib before it is written out: a
good one must unpack to the expected bytes, a bad one must be refused.
"""

import io
import os
import struct
import zipfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))

LENGTH_BASE = [3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27,
               31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258]
LENGTH_EXTRA = [0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0]
DIST_BASE = [1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513,
             769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577]
DIST_EXTRA = [0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
              6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13]
CODE_LENGTH_ORDER = [16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15]

# The pattern numbers and formulas below have twins in test_bambu_inflate.cpp.
PATTERN_NONE, PATTERN_TEXT, PATTERN_RUNS, PATTERN_WINDOW = 0, 1, 2, 3
WINDOW_PERIOD = 32500


def lcg_bytes(seed):
    x = seed
    while True:
        x = (x * 1103515245 + 12345) & 0xFFFFFFFF
        yield (x >> 16) & 0xFF


def pattern_text(n, seed):
    r = lcg_bytes(seed)
    out = bytearray()
    while len(out) < n:
        x = next(r) % 200
        y = next(r) % 200
        e = (next(r) * 256 + next(r)) % 10000
        out += b"G1 X%d Y%d E.%04d\n" % (x, y, e)
    return bytes(out[:n])


def pattern_runs(n, seed):
    third = n // 3
    return bytes(0x61 if i < third else (0x61 + i % 3 if i < 2 * third else 0) for i in range(n))


def pattern_window(n, seed):
    """Random start, then filler, and the whole thing again 32500 bytes later,
    so the packer points back almost a full window."""
    r = lcg_bytes(seed)
    out = bytearray(n)
    for i in range(n):
        if i >= WINDOW_PERIOD:
            out[i] = out[i - WINDOW_PERIOD] ^ (1 if i % 4099 == 0 else 0)
        elif i < 400:
            out[i] = next(r)
        else:
            out[i] = (i // 997) & 0xFF
    return bytes(out)


PATTERNS = {PATTERN_TEXT: pattern_text, PATTERN_RUNS: pattern_runs, PATTERN_WINDOW: pattern_window}


def deflate(data, level=6, strategy=zlib.Z_DEFAULT_STRATEGY):
    c = zlib.compressobj(level, zlib.DEFLATED, -15, 9, strategy)
    return c.compress(data) + c.flush()


def inflate(packed):
    d = zlib.decompressobj(-15)
    out = d.decompress(packed) + d.flush()
    if not d.eof or d.unused_data:
        raise zlib.error("stream did not end with its input")
    return out


class Bits:
    """Deflate bit order: fields least significant bit first, Huffman codes
    most significant bit first."""

    def __init__(self):
        self.acc = 0
        self.count = 0
        self.out = bytearray()

    def bits(self, value, count):
        self.acc |= value << self.count
        self.count += count
        while self.count >= 8:
            self.out.append(self.acc & 0xFF)
            self.acc >>= 8
            self.count -= 8

    def code(self, code, length):
        for i in reversed(range(length)):
            self.bits((code >> i) & 1, 1)

    def align(self):
        if self.count:
            self.bits(0, 8 - self.count)

    def done(self):
        self.align()
        return bytes(self.out)


def fixed_code(s):
    """Code and bit count of a literal/length symbol in the fixed code."""
    if s < 144:
        return 0x30 + s, 8
    if s < 256:
        return 0x190 + s - 144, 9
    if s < 280:
        return s - 256, 7
    return 0xC0 + s - 280, 8


class Crafted:
    """Writes stored and fixed-Huffman blocks symbol by symbol and keeps the
    bytes they stand for."""

    def __init__(self):
        self.w = Bits()
        self.out = bytearray()

    def fixed(self, final=True, block_type=1):
        self.w.bits(1 if final else 0, 1)
        self.w.bits(block_type, 2)

    def sym(self, s):
        self.w.code(*fixed_code(s))

    def text(self, data):
        for b in data:
            self.sym(b)
            self.out.append(b)

    def raw_match(self, length_sym, length_extra, dist_sym, dist_extra, simulate=True):
        self.sym(257 + length_sym)
        if length_sym < len(LENGTH_EXTRA):
            self.w.bits(length_extra, LENGTH_EXTRA[length_sym])
        self.w.code(dist_sym, 5)
        if dist_sym < len(DIST_EXTRA):
            self.w.bits(dist_extra, DIST_EXTRA[dist_sym])
        if simulate:
            dist = DIST_BASE[dist_sym] + dist_extra
            for _ in range(LENGTH_BASE[length_sym] + length_extra):
                self.out.append(self.out[-dist])

    def match(self, length, dist, simulate=True):
        ls = max(i for i in range(29) if LENGTH_BASE[i] <= length)
        ds = max(i for i in range(30) if DIST_BASE[i] <= dist)
        self.raw_match(ls, length - LENGTH_BASE[ls], ds, dist - DIST_BASE[ds], simulate)

    def end(self):
        self.sym(256)

    def stored(self, data, final=True, check=None, block_type=0):
        self.w.bits(1 if final else 0, 1)
        self.w.bits(block_type, 2)
        self.w.align()
        self.w.bits(len(data), 16)
        self.w.bits((len(data) ^ 0xFFFF) if check is None else check, 16)
        for b in data:
            self.w.bits(b, 8)
        self.out += data

    def done(self, padding=0):
        return self.w.done() + bytes(padding)


def canonical(lengths):
    codes = {}
    code = 0
    for bits in range(1, 16):
        for symbol, length in enumerate(lengths):
            if length == bits:
                codes[symbol] = (code, bits)
                code += 1
        code <<= 1
    return codes


def lengths_of(used, n):
    out = [0] * n
    for symbol, length in used.items():
        out[symbol] = length
    return out


# Sixteen 4-bit codes: lengths 0..12 and the three repeat symbols.
PLAIN_CODE_LENGTH_CODE = [4] * 13 + [0] * 3 + [4] * 3


def zero_runs(lengths):
    """The lengths as code length symbols, zeros packed into runs."""
    out = []
    i = 0
    while i < len(lengths):
        run = 0
        while i + run < len(lengths) and lengths[i + run] == 0 and run < 138:
            run += 1
        if run >= 11:
            out.append((18, run - 11))
        elif run >= 3:
            out.append((17, run - 3))
        else:
            run = 1
            out.append((lengths[i], 0))
        i += run
    return out


def dynamic(litlen, dist, body=(), final=True, cl=None, cl_syms=None, hlit=None, hdist=None, padding=0,
            block_type=2, w=None, cl_code=None):
    """One dynamic block. body lists ('l', symbol), ('d', symbol) and
    ('x', value, bits). cl_syms replaces the code length symbols that
    zero_runs() would write with other (symbol, extra) pairs. w continues a
    stream; cl_code spells the code length symbols in another code than the
    one the header declares."""
    cl = PLAIN_CODE_LENGTH_CODE if cl is None else cl
    w = Bits() if w is None else w
    w.bits(1 if final else 0, 1)
    w.bits(block_type, 2)
    w.bits((len(litlen) if hlit is None else hlit) - 257, 5)
    w.bits((len(dist) if hdist is None else hdist) - 1, 5)
    w.bits(19 - 4, 4)
    for symbol in CODE_LENGTH_ORDER:
        w.bits(cl[symbol], 3)
    cl_codes = canonical(cl)
    if cl_syms is None:
        cl_syms = zero_runs(litlen + dist)
    for symbol, extra in cl_syms:
        w.code(*(cl_code(symbol) if cl_code else cl_codes[symbol]))
        w.bits(extra, {16: 2, 17: 3, 18: 7}.get(symbol, 0))
    litlen_codes = canonical(litlen)
    dist_codes = canonical(dist)
    for item in body:
        if item[0] == 'l':
            w.code(*litlen_codes[item[1]])
        elif item[0] == 'd':
            w.code(*dist_codes[item[1]])
        else:
            w.bits(item[1], item[2])
    return w.done() + bytes(padding)


GOOD = []  # (name, packed, plain, pattern, seed)
BAD = []   # (name, packed)


def good(name, packed, plain, pattern=PATTERN_NONE, seed=0):
    assert inflate(packed) == plain, name
    if pattern != PATTERN_NONE:
        assert PATTERNS[pattern](len(plain), seed) == plain, name
    GOOD.append((name, packed, plain, pattern, seed))


def bad(name, packed):
    try:
        zlib.decompressobj(-15).decompress(packed)
    except zlib.error:
        BAD.append((name, packed))
        return
    raise AssertionError("zlib accepts " + name)


def block_type(packed):
    return (packed[0] >> 1) & 3


def packed_by_zlib():
    good("empty output", deflate(b""), b"")
    good("one byte", deflate(b"a"), b"a")

    line = b"stored blocks carry the bytes as they are\n"
    packed = deflate(line, 0)
    assert block_type(packed) == 0
    good("level 0, stored block", packed, line)

    noise = bytes(b for b, _ in zip(lcg_bytes(7), range(200)))
    packed = deflate(noise, 6)
    assert block_type(packed) == 0
    good("level 6, noise kept as a stored block", packed, noise)

    short = b"short text, short text, short text\n"
    packed = deflate(short, 6)
    assert block_type(packed) == 1
    good("level 6, fixed Huffman block", packed, short)

    text = pattern_text(1200, 11)
    for level in (1, 6, 9):
        packed = deflate(text, level)
        assert block_type(packed) == 2
        good("level %d, dynamic Huffman block" % level, packed, text, PATTERN_TEXT, 11)
    for label, strategy in (("Huffman only", zlib.Z_HUFFMAN_ONLY), ("run length only", zlib.Z_RLE)):
        good("level 6, " + label, deflate(text[:600], 6, strategy), text[:600], PATTERN_TEXT, 11)
    packed = deflate(text[:600], 6, zlib.Z_FIXED)
    assert block_type(packed) == 1
    good("level 6, fixed code forced on a longer text", packed, text[:600], PATTERN_TEXT, 11)

    runs = pattern_runs(40000, 0)
    for level in (1, 9):
        good("level %d, long runs" % level, deflate(runs, level), runs, PATTERN_RUNS)

    window = pattern_window(70000, 5)
    for level in (1, 6):
        good("level %d, 70 KB reaching back 32500 bytes" % level, deflate(window, level), window,
             PATTERN_WINDOW, 5)

    # Flushes cut the stream into blocks; a sync flush adds an empty stored one.
    c = zlib.compressobj(6, zlib.DEFLATED, -15)
    packed = c.compress(text[:500]) + c.flush(zlib.Z_SYNC_FLUSH)
    packed += c.compress(text[500:520]) + c.flush(zlib.Z_FULL_FLUSH)
    packed += c.compress(text[520:1000]) + c.flush()
    good("several blocks with flushes between", packed, text[:1000], PATTERN_TEXT, 11)


def crafted_fixed_good():
    c = Crafted()
    c.fixed()
    c.text(b"ab")
    c.match(3, 2)
    c.end()
    good("distance equal to the output so far", c.done(), bytes(c.out))

    c = Crafted()
    c.fixed()
    c.text(b"a")
    c.match(258, 1)
    c.text(b"bc")
    c.match(11, 2)
    c.end()
    good("overlapping copies at distance 1 and 2", c.done(), bytes(c.out))

    c = Crafted()
    c.stored(b"hello ", final=False)
    c.stored(b"", final=False)
    c.fixed(final=False)
    c.match(6, 6)
    c.end()
    c.stored(b"!", final=True)
    good("a match that reaches into an earlier stored block", c.done(), bytes(c.out))

    # 32768 bytes, then matches at the largest distance there is.
    c = Crafted()
    c.fixed()
    c.text(b"x")
    for _ in range(127):
        c.match(258, 1)
    c.text(b"y")
    assert len(c.out) == 32768
    c.match(3, 32768)
    c.text(b"z")
    c.match(258, 32768)
    c.end()
    good("window filled exactly, then distance 32768", c.done(), bytes(c.out))

    c = Crafted()
    c.fixed()
    c.text(b"x")
    for _ in range(127):
        c.match(258, 1)
    c.match(3, 32768, simulate=False)
    c.end()
    bad("distance 32768 with 32767 bytes of output", c.done(4))

    # Every length and distance symbol, each with its extra bits all zero and
    # all one. The text before them never repeats with a short period, so a
    # wrong base or bit count changes the output.
    c = Crafted()
    c.fixed()
    counter = 0
    while len(c.out) < 33000:
        c.text(bytes([0x30 + counter % 64, 0x41 + (counter // 64) % 26]))
        c.match(250 + counter % 9, 1 + (counter * 37) % len(c.out))
        counter += 1
    for sym in range(29):
        for extra in (0, (1 << LENGTH_EXTRA[sym]) - 1):
            c.raw_match(sym, extra, 20, 300 + sym)
            c.text(bytes([0x61 + sym % 26]))
    for sym in range(30):
        for extra in (0, (1 << DIST_EXTRA[sym]) - 1):
            c.raw_match(4 + sym % 3, 0, sym, extra)
            c.text(bytes([0x41 + sym % 26]))
    c.end()
    good("every length and distance symbol", c.done(), bytes(c.out))


def crafted_fixed_bad():
    for name, sym in (("length symbol 286", 286), ("length symbol 287", 287)):
        c = Crafted()
        c.fixed()
        c.text(b"abc")
        c.sym(sym)
        c.w.code(0, 5)
        c.end()
        bad(name, c.done(4))
    for dist_sym in (30, 31):
        c = Crafted()
        c.fixed()
        c.text(b"abc")
        c.raw_match(0, 0, dist_sym, 0, simulate=False)
        c.end()
        bad("distance symbol %d" % dist_sym, c.done(4))

    c = Crafted()
    c.fixed()
    c.match(3, 1, simulate=False)
    c.end()
    bad("distance before any output", c.done(4))

    c = Crafted()
    c.fixed()
    c.text(b"ab")
    c.match(3, 3, simulate=False)
    c.end()
    bad("distance one past the output so far", c.done(4))

    # Block type 3 in front of what would be a sound block of each real type.
    c = Crafted()
    c.stored(b"abc", block_type=3)
    bad("block type 3, then the body of a stored block", c.done(4))
    c = Crafted()
    c.fixed(block_type=3)
    c.text(b"abc")
    c.end()
    bad("block type 3, then the body of a fixed block", c.done(4))

    c = Crafted()
    c.stored(b"abc", check=3 ^ 0xFFFE)
    bad("stored length that fails its check", c.done(4))


A_AND_END = lengths_of({97: 1, 256: 1}, 257)
WITH_LENGTH = lengths_of({97: 2, 256: 2, 257: 1}, 258)
ONE_A = [('l', 97), ('l', 256)]
# 97 zeros, a 1, 158 zeros, a 1: the 257 literal/length lengths of A_AND_END.
FILLED = [(18, 86), (1, 0), (18, 127), (18, 9), (1, 0)]


def crafted_dynamic_good():
    good("dynamic block with no distance codes",
         dynamic(A_AND_END, [0], [('l', 97), ('l', 97), ('l', 97), ('l', 256)]), b"aaa")

    good("dynamic block with a single distance code",
         dynamic(WITH_LENGTH, [1], [('l', 97), ('l', 257), ('d', 0), ('l', 256)]), b"aaaa")
    good("dynamic block that holds only its end code",
         dynamic(lengths_of({256: 1}, 257), [0], [('l', 256)]), b"")

    good("a zero run that ends exactly at the end of the lengths",
         dynamic(A_AND_END, [0, 0, 0], ONE_A, cl_syms=FILLED + [(17, 0)]), b"a")
    good("a zero run that goes from the literal lengths into the distance lengths",
         dynamic(lengths_of({97: 1, 256: 1}, 258), [0, 0], [('l', 97), ('l', 256)],
                 cl_syms=FILLED + [(17, 0)]), b"a")
    # Four 2-bit literal codes; the last two and all four distance lengths come
    # from one repeat of the 2 at symbol 255.
    four = lengths_of({97: 2, 255: 2, 256: 2, 257: 2}, 258)
    good("a repeat that goes from the literal lengths into the distance lengths",
         dynamic(four, [2, 2, 2, 2], [('l', 97), ('l', 257), ('d', 0), ('l', 256)],
                 cl_syms=[(18, 86), (2, 0), (18, 127), (18, 8), (2, 0), (16, 3)]), b"aaaa")

    # Codes of 1 to 15 bits in both tables, and a code length code whose
    # lengths differ from one position of the header to the next.
    uneven = [2, 3, 4, 7, 4, 3, 5, 4, 7, 7, 7, 7, 5, 5, 7, 5, 7, 3, 7]
    long_litlen = lengths_of(dict([(97 + i, 1 + i) for i in range(14)] + [(256, 15), (257, 15)]), 258)
    long_dist = list(range(1, 15)) + [15, 15]
    body = [('l', 97 + i) for i in range(14)] + [('l', 97)] * 250
    for d in range(16):
        body += [('l', 257), ('d', d), ('x', (d * 5) % (1 << DIST_EXTRA[d]), DIST_EXTRA[d]), ('l', 98 + d % 13)]
    packed = dynamic(long_litlen, long_dist, body + [('l', 256)], cl=uneven)
    plain = inflate(packed)
    assert len(plain) == 14 + 250 + 16 * 4 and plain.startswith(b"abcdefghijklmn")
    good("codes of 1 to 15 bits, spelled with an uneven code length code", packed, plain)


def crafted_dynamic_bad_tables():
    bad("the unused half of a single distance code",
        dynamic(WITH_LENGTH, [1], [('l', 97), ('l', 257), ('x', 1, 1), ('l', 256)], padding=4))
    bad("a length with no distance codes at all",
        dynamic(WITH_LENGTH, [0], [('l', 97), ('l', 257), ('x', 0, 8), ('x', 0, 8)], padding=4))

    bad("literal lengths over-subscribed",
        dynamic(lengths_of({97: 1, 98: 1, 256: 1}, 257), [0], padding=8))
    bad("literal lengths incomplete",
        dynamic(lengths_of({97: 2, 256: 2}, 257), [0], padding=8))
    bad("literal lengths incomplete, one code of one bit among them",
        dynamic(lengths_of({97: 1, 256: 2}, 257), [0], padding=8))
    bad("distance lengths incomplete, one code of one bit among them",
        dynamic(WITH_LENGTH, [1, 2], [('l', 97), ('l', 257), ('d', 0), ('l', 256)], padding=4))
    bad("a single literal code of two bits",
        dynamic(lengths_of({256: 2}, 257), [0], padding=8))
    bad("no end-of-block code",
        dynamic(lengths_of({97: 1, 98: 1}, 257), [0], padding=8))
    bad("distance lengths over-subscribed", dynamic(A_AND_END, [1, 1, 1], padding=8))
    bad("distance lengths incomplete", dynamic(A_AND_END, [2, 2], padding=8))
    bad("a single distance code of two bits", dynamic(A_AND_END, [2], padding=8))

    bad("code length code over-subscribed", dynamic(A_AND_END, [0], cl=[4] * 19, padding=8))
    # After a fixed block, with its lengths spelled in the fixed code: a
    # decoder that kept the old table would read a sound block here.
    c = Crafted()
    c.fixed(final=False)
    c.text(b"a")
    c.end()
    bad("code length code over-subscribed, lengths spelled in the code of the block before",
        dynamic(A_AND_END, [0], ONE_A, cl=[4] * 19, w=c.w, cl_code=fixed_code, padding=4))
    bad("code length code incomplete",
        dynamic(A_AND_END, [0], cl=[4] * 12 + [0] * 4 + [4] * 3, padding=8))
    # zlib only gives up on this one after it has read all 258 lengths.
    bad("code length code with no codes", dynamic(A_AND_END, [0], cl=[0] * 19, cl_syms=[], padding=40))


def crafted_dynamic_bad_headers():
    bad("block type 3, then the body of a dynamic block", dynamic(A_AND_END, [0], ONE_A, block_type=3, padding=4))

    # Nothing is wrong with these four but the counts in their headers.
    for count in (287, 288):
        bad("%d literal/length codes declared" % count,
            dynamic(lengths_of({97: 1, 256: 1}, count), [0], ONE_A, padding=4))
    for count in (31, 32):
        bad("%d distance codes declared" % count, dynamic(A_AND_END, [0] * count, ONE_A, padding=4))

    # With zeros for the three repeated lengths this would be a sound block.
    bad("repeat with no length before it",
        dynamic(A_AND_END, [0], ONE_A, padding=4,
                cl_syms=[(16, 0), (18, 83), (1, 0), (18, 127), (18, 9), (1, 0), (0, 0)]))
    bad("repeat-previous runs past the lengths",
        dynamic(A_AND_END, [0], cl_syms=FILLED + [(16, 0)], padding=8))
    bad("short zero run goes past the lengths",
        dynamic(A_AND_END, [0], cl_syms=FILLED + [(17, 0)], padding=8))
    bad("long zero run goes past the lengths",
        dynamic(A_AND_END, [0], cl_syms=[(18, 127), (18, 110)], padding=8))


def c_bytes(name, data):
    lines = []
    for i in range(0, len(data), 24):
        lines.append("    " + ",".join(str(b) for b in data[i:i + 24]) + ",")
    return "static const uint8_t %s[] = {\n%s\n};\n" % (name, "\n".join(lines))


def c_string(text):
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"') + '"'


BANNER = "// Generated by gen_bambu_zip_vectors.py for the #388 tests. Do not edit; re-run the script.\n"


def write_inflate_header():
    out = [BANNER, "#ifndef BAMBU_INFLATE_VECTORS_H\n#define BAMBU_INFLATE_VECTORS_H\n\n",
           "#include <cstddef>\n#include <cstdint>\n\n",
           "enum { BAMBU_PATTERN_NONE = 0, BAMBU_PATTERN_TEXT = 1, BAMBU_PATTERN_RUNS = 2, "
           "BAMBU_PATTERN_WINDOW = 3 };\n",
           "enum { BAMBU_PATTERN_WINDOW_PERIOD = %d };\n\n" % WINDOW_PERIOD,
           "// plain is null when the bytes come from `pattern`, or when only the length and\n"
           "// the CRC are kept.\n"
           "struct BambuInflateVector {\n    const char* name;\n    const uint8_t* packed;\n"
           "    size_t packedLen;\n    const uint8_t* plain;\n    size_t plainLen;\n"
           "    uint32_t crc;\n    int pattern;\n    uint32_t seed;\n};\n\n",
           "struct BambuInflateBadVector {\n    const char* name;\n    const uint8_t* packed;\n"
           "    size_t packedLen;\n};\n\n"]
    rows = []
    for i, (name, packed, plain, pattern, seed) in enumerate(GOOD):
        out.append(c_bytes("BAMBU_INFLATE_PACKED_%d" % i, packed))
        plain_ref = "nullptr"
        if pattern == PATTERN_NONE and 0 < len(plain) <= 400:
            out.append(c_bytes("BAMBU_INFLATE_PLAIN_%d" % i, plain))
            plain_ref = "BAMBU_INFLATE_PLAIN_%d" % i
        rows.append("    {%s, BAMBU_INFLATE_PACKED_%d, %d, %s, %d, 0x%08Xu, %d, %d},\n"
                    % (c_string(name), i, len(packed), plain_ref, len(plain), zlib.crc32(plain), pattern, seed))
    out.append("\nstatic const BambuInflateVector BAMBU_INFLATE_GOOD[] = {\n" + "".join(rows) + "};\n\n")
    rows = []
    for i, (name, packed) in enumerate(BAD):
        out.append(c_bytes("BAMBU_INFLATE_BAD_%d" % i, packed))
        rows.append("    {%s, BAMBU_INFLATE_BAD_%d, %d},\n" % (c_string(name), i, len(packed)))
    out.append("\nstatic const BambuInflateBadVector BAMBU_INFLATE_BAD[] = {\n" + "".join(rows) + "};\n\n")
    out.append("#endif // BAMBU_INFLATE_VECTORS_H\n")
    with open(os.path.join(HERE, "bambu_inflate_vectors.h"), "w") as f:
        f.write("".join(out))


GCODE = (b"; filament_density: 1.26,1.26\n; filament_diameter: 1.75,1.75\nM83\nM620 S0A\n"
         b"; CHANGE_LAYER\nG1 X10 Y10 E1.5\nG1 X20 Y10 E1.5\nG1 X20 Y20 E1.5\n"
         b"; CHANGE_LAYER\nM620 S1A\nG1 X10 Y20 E1.5\nG1 X10 Y10 E1.5\n")
CONTENTS = [
    ("Metadata/plate_1.gcode.md5", b"0123456789ABCDEF0123456789ABCDEF"),
    ("Metadata/plate_1", b"a name that is the start of the next one\n"),
    ("Metadata/plate_1.gcode", GCODE),
    ("Metadata/slice_info.config", b"<config><plate><filament id=\"1\" used_g=\"1.38\"/></plate></config>\n"),
    ("empty.txt", b""),
]
STAMP = (2026, 1, 1, 0, 0, 0)


class WriteOnly(io.RawIOBase):
    """A stream with no seek, like a socket: zipfile then sets flag bit 3 and
    puts sizes and CRC after the data, which is how Bambu's files are made."""

    def __init__(self):
        super().__init__()
        self.data = bytearray()

    def writable(self):
        return True

    def write(self, b):
        self.data += b
        return len(b)


def zip_by_zipfile(stream, comment=b""):
    with zipfile.ZipFile(stream, "w") as z:
        for i, (name, data) in enumerate(CONTENTS):
            method = zipfile.ZIP_STORED if i % 2 == 0 else zipfile.ZIP_DEFLATED
            if name.endswith(".gcode"):
                method = zipfile.ZIP_DEFLATED
            z.writestr(zipfile.ZipInfo(name, STAMP), data, method)
        z.comment = comment


def zip_by_hand():
    """Local name and extra lengths that differ from the central ones, entry
    comments, and a data descriptor on one entry only."""
    extra = struct.pack("<HH", 0xCAFE, 4) + b"abcd"
    plan = [
        (CONTENTS[1], 0, 0, extra, b"", b"first"),
        (CONTENTS[2], 8, 8, extra + extra, extra, b""),
        (CONTENTS[0], 0, 0, b"", extra, b"last entry"),
        (CONTENTS[4], 8, 0, b"", b"", b""),
    ]
    out = bytearray()
    central = bytearray()
    for (name, data), method, flags, local_extra, central_extra, comment in plan:
        raw_name = name.encode()
        packed = deflate(data, 9) if method == 8 else data
        crc = zlib.crc32(data)
        offset = len(out)
        sizes = (0, 0, 0) if flags & 8 else (crc, len(packed), len(data))
        out += struct.pack("<IHHHHHIIIHH", 0x04034b50, 20, flags, method, 0, 0x5C21, *sizes,
                           len(raw_name), len(local_extra)) + raw_name + local_extra + packed
        if flags & 8:
            out += struct.pack("<IIII", 0x08074b50, crc, len(packed), len(data))
        central += struct.pack("<IHHHHHHIIIHHHHHII", 0x02014b50, 20, 20, flags, method, 0, 0x5C21, crc,
                               len(packed), len(data), len(raw_name), len(central_extra), len(comment),
                               0, 0, 0, offset) + raw_name + central_extra + comment
    directory = len(out)
    out += central
    out += struct.pack("<IHHHHIIH", 0x06054b50, 0, 0, len(plan), len(plan), len(central), directory, 0)
    return bytes(out)


def write_zip_header():
    seekable = io.BytesIO()
    zip_by_zipfile(seekable, b"SpoolSense test archive")
    streamed = WriteOnly()
    zip_by_zipfile(streamed)
    zips = [("written by zipfile, with an archive comment", seekable.getvalue()),
            ("written to a stream, sizes in data descriptors", bytes(streamed.data)),
            ("written by hand, local and central lengths differ", zip_by_hand())]

    out = [BANNER, "#ifndef BAMBU_ZIP_VECTORS_H\n#define BAMBU_ZIP_VECTORS_H\n\n",
           "#include <cstddef>\n#include <cstdint>\n\n",
           "// What Python's zipfile reads from the archive. dataOffset counts from the local\n"
           "// header. plain is null for an empty entry.\n"
           "struct BambuZipVectorEntry {\n    const char* name;\n    uint16_t method;\n    uint16_t flags;\n"
           "    uint32_t crc;\n    uint32_t compressedSize;\n    uint32_t uncompressedSize;\n"
           "    uint32_t localHeaderOffset;\n    uint32_t dataOffset;\n    const uint8_t* plain;\n};\n\n",
           "struct BambuZipVector {\n    const char* label;\n    const uint8_t* file;\n    size_t fileLen;\n"
           "    uint32_t directoryOffset;\n    uint32_t directorySize;\n    uint16_t entryCount;\n"
           "    uint16_t commentLen;\n    const BambuZipVectorEntry* entries;\n};\n\n"]
    plain_names = {}
    for i, (name, data) in enumerate(CONTENTS):
        if data:
            out.append(c_bytes("BAMBU_ZIP_PLAIN_%d" % i, data))
            plain_names[name] = "BAMBU_ZIP_PLAIN_%d" % i
    rows = []
    for i, (label, blob) in enumerate(zips):
        contents = dict(CONTENTS)
        out.append(c_bytes("BAMBU_ZIP_FILE_%d" % i, blob))
        out.append("static const BambuZipVectorEntry BAMBU_ZIP_ENTRIES_%d[] = {\n" % i)
        with zipfile.ZipFile(io.BytesIO(blob)) as z:
            assert z.testzip() is None, label
            infos = z.infolist()
            for info in infos:
                assert z.read(info.filename) == contents[info.filename], label
                name_len, extra_len = struct.unpack_from("<HH", blob, info.header_offset + 26)
                out.append("    {%s, %d, 0x%04X, 0x%08Xu, %d, %d, %d, %d, %s},\n" % (
                    c_string(info.filename), info.compress_type, info.flag_bits, info.CRC,
                    info.compress_size, info.file_size, info.header_offset, 30 + name_len + extra_len,
                    plain_names.get(info.filename, "nullptr")))
            comment_len = len(z.comment)
            directory_offset = z.start_dir
        out.append("};\n")
        directory_size = len(blob) - 22 - comment_len - directory_offset
        rows.append("    {%s, BAMBU_ZIP_FILE_%d, %d, %d, %d, %d, %d, BAMBU_ZIP_ENTRIES_%d},\n" % (
            c_string(label), i, len(blob), directory_offset, directory_size, len(infos), comment_len, i))
    out.append("\nstatic const BambuZipVector BAMBU_ZIP_VECTORS[] = {\n" + "".join(rows) + "};\n\n")
    out.append("#endif // BAMBU_ZIP_VECTORS_H\n")
    with open(os.path.join(HERE, "bambu_zip_vectors.h"), "w") as f:
        f.write("".join(out))


def main():
    packed_by_zlib()
    crafted_fixed_good()
    crafted_fixed_bad()
    crafted_dynamic_good()
    crafted_dynamic_bad_tables()
    crafted_dynamic_bad_headers()
    write_inflate_header()
    write_zip_header()
    packed = sum(len(v[1]) for v in GOOD) + sum(len(v[1]) for v in BAD)
    print("%d good and %d bad inflate vectors, %d packed bytes" % (len(GOOD), len(BAD), packed))


if __name__ == "__main__":
    main()
