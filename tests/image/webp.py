#!/usr/bin/env python3
"""Writes a WebP out of nothing but a number, for util_image_test.

    python3 webp.py lossy|lossless|large|noughts SEED > a.webp

What cwebp writes is what its authors found to be worth writing. This writes
what may be written: any mode anywhere, any of the transforms in any order,
codes of any shape, copies from anywhere, and headers that say anything. It is
noise to look at. What it is to be decoded to is for libwebp to say: webp.c.

A large one is lossy, and as busy as it may be, with every number that is known
beforehand left as it is: a few of them ask for nearly all of the tables. One of
noughts is lossy, and sends little else, often to the end of a block: that is
not the same as to send nothing.
"""

import os
import random
import re
import struct
import sys

# ---------------------------------------------------------------------------
# VP8: RFC 6386. The tables are the decoder's, as a mistake in one of those is
# seen by libwebp not reading this at all.

HERE = os.path.dirname(os.path.abspath(__file__))


def table(name):
    source = open(os.path.join(HERE, '../../jlib/util/image_vp8.cc')).read()
    return [int(n) for n in re.findall(r'\d+', re.search(name + r'\[[^=]*\] = \{(.*?)\};', source, re.S).group(1))]


BAND = [0, 1, 2, 3, 6, 4, 5, 6, 6, 6, 6, 6, 6, 6, 6, 7]
MORE = [[159], [165, 145], [173, 148, 140], [176, 155, 140, 135], [180, 157, 141, 134, 130],
        [254, 254, 243, 230, 196, 177, 153, 140, 133, 130, 129]]
LEAST = [5, 7, 11, 19, 35, 67, 2115]


class Bools:
    """7.3, with the bytes that are written as one large number."""

    def __init__(self):
        self.low, self.range, self.bits = 0, 255, 0

    def put(self, probability, bit):
        split = 1 + ((self.range - 1) * probability >> 8)
        if bit:
            self.low += split
            self.range -= split
        else:
            self.range = split
        while self.range < 128:
            self.range <<= 1
            self.low <<= 1
            self.bits += 1

    def number(self, bits, v):
        for i in reversed(range(bits)):
            self.put(128, v >> i & 1)

    def signed(self, bits, v):
        self.number(bits, abs(v))
        self.put(128, v < 0)

    def maybe(self, bits, v):
        self.put(128, v != 0)
        if v:
            self.signed(bits, v)

    def bytes(self):
        n = self.bits + 8
        low = self.low << (-n % 8)
        return low.to_bytes((n + 7) // 8, 'big') + b'\0\0'


def lossy(r, large=False, noughts=False):
    w, h = [r.randint(100, 180) if large else r.randint(1, 80) for _ in range(2)]
    across, down = (w + 15) // 16, (h + 15) // 16
    modes, update, default = table('MODE_PROBABILITY'), table('UPDATE_PROBABILITY'), table('DEFAULT_PROBABILITY')
    dc_step, ac_step = table('DC_STEP'), table('AC_STEP')

    b = Bools()
    b.number(2, r.randrange(4))

    segments, mapped, instead = large or r.random() < .6, False, False
    quant, level, tree = [0] * 4, [0] * 4, [255] * 3
    base = r.choice([0, 5, 20, 60, 100, 127])
    whole, sharp = r.choice([0, 3, 10, 20, 45, 63]), r.randrange(8)

    b.put(128, segments)
    if segments:
        mapped = r.random() < .8
        b.put(128, mapped)
        some = r.random() < .8
        b.put(128, some)
        if some:
            instead = r.random() < .5
            b.put(128, instead)
            quant = [r.randint(0, 127) if instead else r.randint(-40, 40) for _ in quant]
            # Not further than there is room for, where the decoders are not of one mind.
            level = [r.randint(0, 63) if instead else r.randint(-whole, 63 - whole) for _ in level]
            for v in quant:
                b.maybe(7, v)
            for v in level:
                b.maybe(6, v)
        if mapped:
            tree = [r.choice([255, r.randint(1, 255)]) for _ in tree]
            for v in tree:
                b.put(128, v != 255)
                if v != 255:
                    b.number(8, v)

    b.put(128, r.random() < .3)
    b.number(6, whole)
    b.number(3, sharp)
    deltas = r.random() < .5
    b.put(128, deltas)
    if deltas:
        b.put(128, 1)
        for _ in range(8):
            b.maybe(6, r.choice([0, r.randint(-63, 63)]))

    log = r.randrange(4)
    b.number(2, log)

    b.number(7, base)
    more = [r.choice([0, r.randint(-15, 15)]) for _ in range(5)]
    for v in more:
        b.maybe(4, v)

    b.put(128, r.randrange(2))
    probability = list(default)
    often = 0 if large else r.choice([0, .02, .5])
    for i, p in enumerate(update):
        new = r.random() < often
        b.put(p, new)
        if new:
            probability[i] = r.randint(1, 255)
            b.number(8, probability[i])

    skips = r.randint(1, 255) if r.random() < .7 else 0
    b.put(128, skips != 0)
    if skips:
        b.number(8, skips)

    parts = [Bools() for _ in range(1 << log)]
    above = [{'m': [0] * 4, 'y': [0] * 4, 'u': [0] * 2, 'v': [0] * 2, 'y2': 0} for _ in range(across)]
    likes, busy = (None, .8) if large else (r.choice([None, 0, 1]), r.choice([.1, .5, .9]))

    if noughts:
        busy = .1

    def coefficients(t, plane, first, beside, steps):
        def at(n, c):
            i = (plane * 8 + BAND[n]) * 33 + c * 11
            return probability[i:i + 11]

        n, p = first, at(first, beside)
        while True:
            if r.random() > busy:
                t.put(p[0], 0)
                return n
            t.put(p[0], 1)
            while r.random() < (.95 if noughts else .3):
                t.put(p[1], 0)
                n += 1
                if n == 16:
                    return 16
                p = at(n, 0)
            t.put(p[1], 1)

            # No more than what the transforms have room for in sixteen bits.
            most = max(1, min(2114, 2000 // steps[n > 0]))
            v = min(most, r.choice([1, 1, 2, 3, 4, r.randint(5, 66), r.randint(1, 2114)]))
            t.put(p[2], v > 1)
            if v > 1:
                t.put(p[3], v > 4)
                if v <= 4:
                    t.put(p[4], v > 2)
                    if v > 2:
                        t.put(p[5], v - 3)
                else:
                    kind = next(k for k in range(6) if v < LEAST[k + 1])
                    t.put(p[6], kind > 1)
                    if kind < 2:
                        t.put(p[7], kind)
                    else:
                        t.put(p[8], kind > 3)
                        t.put(p[9 + (kind > 3)], kind & 1)
                    for i, q in enumerate(MORE[kind]):
                        t.put(q, v - LEAST[kind] >> len(MORE[kind]) - 1 - i & 1)
            t.put(128, r.randrange(2))
            n += 1
            if n == 16:
                return 16
            p = at(n, 2 if v > 1 else 1)

    for y in range(down):
        t = parts[y & len(parts) - 1]
        left = {'m': [0] * 4, 'y': [0] * 4, 'u': [0] * 2, 'v': [0] * 2, 'y2': 0}
        for x in range(across):
            a = above[x]
            segment = 0
            if mapped:
                segment = r.randrange(4)
                b.put(tree[0], segment > 1)
                b.put(tree[1 + (segment > 1)], segment & 1)
            skip = False
            if skips:
                skip = r.random() < .3
                b.put(skips, skip)
            whole_one = r.random() < .5 if likes is None else bool(likes)
            b.put(145, whole_one)
            if whole_one:
                m = r.randrange(4)              # DC, TM, V, H
                b.put(156, m in (1, 3))
                b.put(*((128, m == 1) if m in (1, 3) else (163, m == 2)))
                a['m'] = [m] * 4
                left['m'] = [m] * 4
            else:
                for i in range(16):
                    j = (a['m'][i & 3] * 10 + left['m'][i >> 2]) * 9
                    p, m = modes[j:j + 9], r.randrange(10)
                    b.put(p[0], m != 0)
                    if m:
                        b.put(p[1], m != 1)
                    if m > 1:
                        b.put(p[2], m != 2)
                    if m > 2:
                        side = m in (4, 7, 8, 9)
                        b.put(p[3], side)
                        if not side:
                            b.put(p[4], m != 3)
                            if m != 3:
                                b.put(p[5], m == 6)
                        else:
                            b.put(p[6], m != 4)
                            if m != 4:
                                b.put(p[7], m != 7)
                                if m != 7:
                                    b.put(p[8], m == 9)
                    a['m'][i & 3] = left['m'][i >> 2] = m
            m = r.randrange(4)
            b.put(142, m > 0)
            if m:
                b.put(114, m > 1)
                if m > 1:
                    b.put(183, m == 3)

            if skip:
                for s in (a, left):
                    s['y'], s['u'], s['v'] = [0] * 4, [0] * 2, [0] * 2
                    if whole_one:
                        s['y2'] = 0
                continue

            q = (quant[segment] if instead else base + quant[segment]) if segments else base

            def step(of, d):
                return of[max(0, min(127, q + d))]

            first = 0
            if whole_one:
                steps = (step(dc_step, more[1]) * 2, max(8, step(ac_step, more[2]) * 155 // 100))
                a['y2'] = left['y2'] = int(coefficients(t, 1, 0, a['y2'] + left['y2'], steps) > 0)
                first = 1
            steps = (step(dc_step, more[0]), step(ac_step, 0))
            for i in range(16):
                v = coefficients(t, 0 if whole_one else 3, first, a['y'][i & 3] + left['y'][i >> 2], steps)
                a['y'][i & 3] = left['y'][i >> 2] = int(v > first)
            steps = (min(132, step(dc_step, more[3])), step(ac_step, more[4]))
            for k in 'uv':
                for i in range(4):
                    v = coefficients(t, 2, 0, a[k][i & 1] + left[k][i >> 1], steps)
                    a[k][i & 1] = left[k][i >> 1] = int(v > 0)

    first = b.bytes()
    rest = [p.bytes() for p in parts]
    tag = r.randrange(4) << 1 | 1 << 4 | len(first) << 5
    return (struct.pack('<I', tag)[:3] + b'\x9d\x01\x2a' + struct.pack('<HH', w | r.randrange(4) << 14, h) + first +
            b''.join(struct.pack('<I', len(p))[:3] for p in rest[:-1]) + b''.join(rest)), w, h


# ---------------------------------------------------------------------------
# VP8L: RFC 9649, 3.

def near():
    """The first 120 distances, out of the decoder as well."""
    source = open(os.path.join(HERE, '../../jlib/util/image_webp.cc')).read()
    n = [int(v) for v in re.findall(r'-?\d+', re.search(r'NEAR\[120\]\[2\] = \{(.*?)\};', source, re.S).group(1))]
    return list(zip(n[::2], n[1::2]))


class Bits:
    def __init__(self):
        self.v, self.n = 0, 0

    def put(self, bits, v):
        assert 0 <= v < 1 << bits
        self.v |= v << self.n
        self.n += bits

    def bytes(self):
        return self.v.to_bytes((self.n + 7) // 8, 'little')


def shape(r, n, deepest):
    """How long each of n codes is, of one that is whole."""
    leaves = [0]
    while len(leaves) < n:
        i = r.randrange(len(leaves)) if r.random() < .7 else leaves.index(max(leaves))
        if leaves[i] == deepest:
            i = leaves.index(min(leaves))
        leaves[i] += 1
        leaves.append(leaves[i])
    return leaves


class Code:
    """A code for some of the symbols that there are, written as it is made."""

    def __init__(self, r, b, symbols, of):
        symbols = sorted(set(symbols))
        self.symbols, self.codes = symbols, {}

        if len(symbols) <= 2 and symbols[-1] < 256 and r.random() < .7:
            wide = symbols[0] > 1 or r.random() < .5
            b.put(1, 1)
            b.put(1, len(symbols) - 1)
            b.put(1, wide)
            b.put(8 if wide else 1, symbols[0])
            if len(symbols) == 2:
                b.put(8, symbols[1])
            lengths = dict.fromkeys(symbols, 1)
        else:
            some = shape(r, len(symbols), 15) if len(symbols) > 1 else [r.choice([1, 1, 5])]
            r.shuffle(some)
            lengths = dict(zip(symbols, some))
            self.write(r, b, [lengths.get(i, 0) for i in range(of)])

        self.codes = {symbols[0]: (0, 0)} if len(symbols) == 1 else self.canonical(lengths)

    @staticmethod
    def canonical(lengths):
        code, last, out = 0, 0, {}
        for s, n in sorted(lengths.items(), key=lambda e: (e[1], e[0])):
            code <<= n - last
            out[s] = (n, int(format(code, f'0{n}b')[::-1], 2))
            code, last = code + 1, n
        return out

    @staticmethod
    def write(r, b, lengths):
        # In runs, or one by one.
        out, i, before = [], 0, 8
        end = len(lengths)
        if r.random() < .5:
            while end > 2 and lengths[end - 1] == 0:
                end -= 1
        while i < end:
            run = 1
            while i + run < end and lengths[i + run] == lengths[i]:
                run += 1
            if not lengths[i] and run >= 11 and r.random() < .9:
                run = min(run, 138)
                out.append((18, 7, run - 11))
            elif not lengths[i] and run >= 3 and r.random() < .9:
                run = min(run, 10)
                out.append((17, 3, run - 3))
            elif lengths[i] and lengths[i] == before and run >= 3 and r.random() < .9:
                run = min(run, 6)
                out.append((16, 2, run - 3))
            else:
                run = 1
                out.append((lengths[i], 0, 0))
                before = lengths[i] or before
            i += run

        used = sorted({o[0] for o in out})
        some = shape(r, len(used), 7) if len(used) > 1 else [1]
        r.shuffle(some)
        of = dict(zip(used, some))
        codes = Code.canonical(of) if len(used) > 1 else {used[0]: (0, 0)}
        order = [17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15]
        n = max(4, 1 + max(order.index(s) for s in used))

        b.put(1, 0)
        b.put(4, n - 4)
        for s in order[:n]:
            b.put(3, of.get(s, 0))

        if end < len(lengths) or (len(out) >= 2 and r.random() < .3):
            wide = r.randrange(8)
            while len(out) < 2:
                out.append((0, 0, 0)) if 0 in codes else None
            while len(out) - 2 >> 2 + 2 * wide:
                wide += 1
            b.put(1, 1)
            b.put(3, wide)
            b.put(2 + 2 * wide, len(out) - 2)
        else:
            b.put(1, 0)

        for s, more, v in out:
            b.put(*codes[s])
            b.put(more, v)

    def put(self, b, s):
        b.put(*self.codes[s])


def prefix(v):
    """Which one a length or a distance has, and what is after it."""
    if v <= 4:
        return v - 1, 0, 0
    v -= 1
    top = v.bit_length() - 1
    return 2 * top + (v >> top - 1 & 1), top - 1, v & (1 << top - 1) - 1


def image(r, b, w, h, top=False, few=None, distances=near()):
    """Pixels, whatever they are. @return them"""
    cached = r.randint(1, 11) if r.random() < .5 else 0
    b.put(1, cached > 0)
    if cached:
        b.put(4, cached)

    where, wide, groups = None, 0, 1
    if top:
        many = r.random() < .5
        b.put(1, many)
        if many:
            wide = r.randint(2, 5)
            b.put(3, wide - 2)
            groups = r.randint(1, 9)
            across = (w + (1 << wide) - 1) >> wide
            named = [r.randrange(400) for _ in range(groups)]
            where = [p >> 8 & 0xFFFF for p in image(r, b, across, (h + (1 << wide) - 1) >> wide, few=named)]
            groups = max(where) + 1

    n = w * h
    codes = []
    for g in range(groups):
        amount = r.choice([1, 2, 5, 40])
        green = [r.randrange(256) for _ in range(amount)]
        red, blue, alpha = ([r.randrange(256) for _ in range(r.choice([1, 2, 5, 60]))] for _ in range(3))
        if few:
            green, red = [v & 255 for v in few], [v >> 8 for v in few]
        elif g not in (where or [0]):
            green = green[:2]                   # for nowhere
        green += [256 + r.randrange(24) for _ in range(r.choice([0, 3, 12]))]
        if cached:
            green += [280 + r.randrange(1 << cached) for _ in range(r.choice([0, 3, 30]))]
        far = [r.randrange(40) for _ in range(r.choice([1, 2, 12]))]
        codes.append([Code(r, b, s, size) for s, size in ((green, 280 + (1 << cached if cached else 0)), (red, 256), (blue, 256), (alpha, 256), (far, 40))])

    out, cache = [], [0] * (1 << cached)

    def add(p):
        out.append(p)
        if cached:
            cache[(p * 0x1E35A7BD & 0xFFFFFFFF) >> 32 - cached] = p

    while len(out) < n:
        x, y = len(out) % w, len(out) // w
        green, red, blue, alpha, far = codes[where[(y >> wide) * across + (x >> wide)] if where else 0]
        s = r.choice(green.symbols)

        if 256 <= s < 280:
            def some(k):
                if k < 4:
                    return k + 1, 0, 0
                more = k - 2 >> 1
                v = r.randrange(1 << more) if r.random() < .5 else r.randrange(min(1 << more, 8))
                return (2 + (k & 1) << more) + v + 1, more, v

            length, bits1, v1 = some(s - 256)
            t = r.choice(far.symbols)
            code, bits2, v2 = some(t)
            back = code - 120 if code > 120 else max(1, distances[code - 1][0] + distances[code - 1][1] * w)
            if back <= len(out) and length <= n - len(out):
                green.put(b, s)
                b.put(bits1, v1)
                far.put(b, t)
                b.put(bits2, v2)
                for _ in range(length):
                    add(out[-back])
                continue
            s = r.choice([v for v in green.symbols if v < 256])

        green.put(b, s)
        if s < 256:
            c = [r.choice(k.symbols) for k in (red, blue, alpha)]
            for k, v in zip((red, blue, alpha), c):
                k.put(b, v)
            add(c[2] << 24 | c[0] << 16 | s << 8 | c[1])
        else:
            add(cache[s - 280])

    return out


def stream(r, b, w, h):
    """What there is after the header."""
    kinds = [k for k in range(4) if r.random() < .5]
    r.shuffle(kinds)
    for k in kinds:
        b.put(1, 1)
        b.put(2, k)
        if k < 2:
            wide = r.randint(2, 6)
            b.put(3, wide - 2)
            image(r, b, (w + (1 << wide) - 1) >> wide, (h + (1 << wide) - 1) >> wide)
        elif k == 3:
            n = r.choice([1, 2, 3, 4, 5, 16, 17, 200, 256])
            b.put(8, n - 1)
            image(r, b, n, 1)
            wide = 3 if n <= 2 else 2 if n <= 4 else 1 if n <= 16 else 0
            w = (w + (1 << wide) - 1) >> wide
    b.put(1, 0)
    image(r, b, w, h, top=True)


def lossless(r):
    w, h = r.randint(1, 70), r.randint(1, 70)
    b = Bits()
    b.put(8, 0x2F)
    b.put(14, w - 1)
    b.put(14, h - 1)
    b.put(1, r.randrange(2))
    b.put(3, 0)
    stream(r, b, w, h)
    return b.bytes(), w, h


# ---------------------------------------------------------------------------

def chunk(name, data):
    return name + struct.pack('<I', len(data)) + data + b'\0' * (len(data) % 2)


def file(kind, seed):
    r = random.Random(f'{kind} {seed}')

    if kind == 'lossless':
        inside = chunk(b'VP8L', lossless(r)[0])
    else:
        data, w, h = lossy(r, kind == 'large', kind == 'noughts')
        inside = chunk(b'VP8 ', data)
        if kind == 'lossy' and r.random() < .5:
            packed = r.random() < .7
            alpha = bytes([packed | r.randrange(4) << 2 | r.randrange(2) << 4])
            if packed:
                b = Bits()
                stream(r, b, w, h)
                alpha += b.bytes()
            else:
                alpha += r.randbytes(w * h)
            inside = chunk(b'VP8X', struct.pack('<I', 16) + struct.pack('<I', w - 1)[:3] + struct.pack('<I', h - 1)[:3]) + chunk(b'ALPH', alpha) + inside

    return b'RIFF' + struct.pack('<I', 4 + len(inside)) + b'WEBP' + inside


if __name__ == '__main__':
    sys.stdout.buffer.write(file(sys.argv[1], sys.argv[2]))
