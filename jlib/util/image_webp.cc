/* -*- mode: C++ c-basic-offset: 4 -*-
 *
 * Copyright (c) 2026 Joey Yandle <xoloki@gmail.com>
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

// WebP: RFC 9649, by its sections. The file, what is lossless in one, and how
// much of a lossy one is to be seen. What is lossy is in image_vp8.cc.
//
// libwebp had a hole in the lossless half, which was used against people before
// anybody knew of it (CVE-2023-4863). It had its Huffman tables one after
// another in as much room as the largest that somebody had worked out would
// need, and a code that was not a whole one needed more. Here a table is for
// codes of eight bits at the most, there are none beneath it, each has its own
// room, and a code is looked at for being a whole one before any is made.

#include <jlib/util/image_vp8.hh>

#include <algorithm>
#include <cstdlib>

namespace jlib {
namespace util {
namespace image {

namespace {

typedef std::uint8_t u8;
typedef std::vector<std::uint32_t> pixels;      ///< 0xAARRGGBB

std::size_t number(std::string_view s, std::size_t at, int bytes) {
    std::size_t v = 0;
    while(bytes--) v = v << 8 | u8(s[at + std::size_t(bytes)]);
    return v;
}

/** The end of what there is, which may not be an error: see lossless(). */
struct ended {};

/** Bits, from the lowest of each byte. */
class bits {
public:
    explicit bits(std::string_view s) : m_s(s) {}

    /** The next so many, of which there are nothings after the end. Not more than 24. */
    std::uint32_t peek(int n) {
        while(m_have < n) {
            m_bits |= std::uint64_t(m_at < m_s.size() ? u8(m_s[m_at]) : 0) << m_have;
            m_at++;
            m_have += 8;
        }

        return std::uint32_t(m_bits & ((std::uint64_t(1) << n) - 1));
    }

    void drop(int n) {
        m_bits >>= n;
        m_have -= n;

        // Those that were made up are not there to be used.
        if(m_at - std::size_t(m_have / 8) > m_s.size()) throw ended();
    }

    std::uint32_t take(int n) {
        const std::uint32_t v = peek(n);
        drop(n);
        return v;
    }

private:
    std::string_view m_s;
    std::size_t m_at = 0;
    std::uint64_t m_bits = 0;
    int m_have = 0;
};

/** The most that are in one code: the greens, the lengths, and the largest cache. */
const std::size_t MOST_SYMBOLS = 256 + 24 + (1 << 11);

/** A prefix code, out of how long each symbol's is: 3.7.2.1. */
class code {
public:
    code(const u8* lengths, std::size_t n) {
        std::size_t all = 0, one = 0;

        for(std::size_t i = 0; i < n; i++)
            if(lengths[i]) {
                m_count[lengths[i]]++;
                all++;
                one = i;
            }

        if(!all) throw error("a code with nothing in it");

        // One by itself takes no bits, whatever it says of how long it is.
        if(all == 1) {
            m_only = int(one);
            return;
        }

        int left = 1, longest = 0;

        for(int l = 1; l <= LONGEST; l++) {
            left = left * 2 - m_count[l];
            if(left < 0) throw error("a code with more in it than there is room for");
            if(m_count[l]) longest = l;
        }

        if(left) throw error("a code that is not all there");

        std::uint32_t at[LONGEST + 2] = {}, next[LONGEST + 2] = {};

        for(int l = 1; l <= LONGEST; l++) {
            at[l + 1] = at[l] + m_count[l];
            next[l + 1] = (next[l] + m_count[l]) << 1;
        }

        m_width = std::min(longest, QUICK);
        m_symbols.resize(all);
        m_quick.resize(std::size_t(1) << m_width);

        for(std::size_t i = 0; i < n; i++) {
            const int l = lengths[i];

            if(!l) continue;

            m_symbols[at[l]++] = std::uint16_t(i);

            const std::uint32_t c = next[l]++;

            if(l > m_width) continue;

            // They come with the first bit lowest, the other way round.
            std::uint32_t r = 0;
            for(int b = 0; b < l; b++) r |= ((c >> b) & 1) << (l - 1 - b);

            for(; r < m_quick.size(); r += 1u << l) m_quick[r] = std::uint16_t(i << 4 | std::size_t(l));
        }
    }

    unsigned int read(bits& in) const {
        if(m_only >= 0) return unsigned(m_only);

        const std::uint32_t some = in.peek(LONGEST);
        const unsigned int q = m_quick[some & (m_quick.size() - 1)];

        if(q) {
            in.drop(q & 15);
            return q >> 4;
        }

        std::uint32_t c = 0, first = 0, at = 0;

        for(int l = 1; l <= LONGEST; l++) {
            c |= (some >> (l - 1)) & 1;

            const std::uint32_t n = m_count[l];

            if(c - first < n) {
                in.drop(l);
                return m_symbols[at + c - first];
            }

            at += n;
            first = (first + n) << 1;
            c <<= 1;
        }

        // Every code means something, as there was no room left.
        throw error("a code that means nothing");
    }

private:
    static const int LONGEST = 15;
    static constexpr int QUICK = 8;

    int m_only = -1;
    int m_width = 0;
    std::uint16_t m_count[LONGEST + 1] = {};
    std::vector<std::uint16_t> m_symbols;
    std::vector<std::uint16_t> m_quick;         ///< by the next bits: which, and in the lowest four how long
};

/** 3.7.2.1, of one that is of so many symbols. */
code read_code(bits& in, std::size_t symbols) {
    u8 lengths[MOST_SYMBOLS] = {};

    if(in.take(1)) {
        // One or two of the first 256, though there may not be as many as that
        // in this one. Those that there are not are not looked at.
        const bool two = in.take(1), wide = in.take(1);

        lengths[in.take(wide ? 8 : 1)] = 1;
        if(two) lengths[in.take(8)] = 1;

        return code(lengths, symbols);
    }

    static const u8 ORDER[19] = { 17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };

    u8 of_lengths[19] = {};
    const std::size_t n = 4 + in.take(4);

    for(std::size_t i = 0; i < n; i++) of_lengths[ORDER[i]] = u8(in.take(3));

    const code c(of_lengths, 19);

    std::size_t most = symbols;

    if(in.take(1)) {
        const int wide = 2 + 2 * int(in.take(3));

        most = 2 + in.take(wide);
        if(most > symbols) throw error("a code with more in it than there may be");
    }

    u8 before = 8;

    for(std::size_t at = 0; at < symbols && most; most--) {
        const unsigned int s = c.read(in);

        if(s < 16) {
            lengths[at++] = u8(s);
            if(s) before = u8(s);
            continue;
        }

        const std::size_t run = s == 16 ? 3 + in.take(2) : s == 17 ? 3 + in.take(3) : 11 + in.take(7);

        if(run > symbols - at) throw error("a code with more in it than there may be");

        std::fill_n(lengths + at, run, s == 16 ? before : u8(0));
        at += run;
    }

    return code(lengths, symbols);
}

/** The five that a pixel is read by: 3.7.2. In this order, which is the one they come in. */
struct group {
    group(bits& in, std::size_t cache) :
        green(read_code(in, 256 + 24 + cache)), red(read_code(in, 256)), blue(read_code(in, 256)), alpha(read_code(in, 256)),
        distance(read_code(in, 40)) {}

    code green, red, blue, alpha, distance;
};

/** How far each of the first 120 distances is, along and up: 3.6.2.2.1. */
const signed char NEAR[120][2] = {
    { 0, 1 }, { 1, 0 }, { 1, 1 }, { -1, 1 }, { 0, 2 }, { 2, 0 }, { 1, 2 }, { -1, 2 }, { 2, 1 }, { -2, 1 }, { 2, 2 }, { -2, 2 },
    { 0, 3 }, { 3, 0 }, { 1, 3 }, { -1, 3 }, { 3, 1 }, { -3, 1 }, { 2, 3 }, { -2, 3 }, { 3, 2 }, { -3, 2 }, { 0, 4 }, { 4, 0 },
    { 1, 4 }, { -1, 4 }, { 4, 1 }, { -4, 1 }, { 3, 3 }, { -3, 3 }, { 2, 4 }, { -2, 4 }, { 4, 2 }, { -4, 2 }, { 0, 5 }, { 3, 4 },
    { -3, 4 }, { 4, 3 }, { -4, 3 }, { 5, 0 }, { 1, 5 }, { -1, 5 }, { 5, 1 }, { -5, 1 }, { 2, 5 }, { -2, 5 }, { 5, 2 }, { -5, 2 },
    { 4, 4 }, { -4, 4 }, { 3, 5 }, { -3, 5 }, { 5, 3 }, { -5, 3 }, { 0, 6 }, { 6, 0 }, { 1, 6 }, { -1, 6 }, { 6, 1 }, { -6, 1 },
    { 2, 6 }, { -2, 6 }, { 6, 2 }, { -6, 2 }, { 4, 5 }, { -4, 5 }, { 5, 4 }, { -5, 4 }, { 3, 6 }, { -3, 6 }, { 6, 3 }, { -6, 3 },
    { 0, 7 }, { 7, 0 }, { 1, 7 }, { -1, 7 }, { 5, 5 }, { -5, 5 }, { 7, 1 }, { -7, 1 }, { 4, 6 }, { -4, 6 }, { 6, 4 }, { -6, 4 },
    { 2, 7 }, { -2, 7 }, { 7, 2 }, { -7, 2 }, { 3, 7 }, { -3, 7 }, { 7, 3 }, { -7, 3 }, { 5, 6 }, { -5, 6 }, { 6, 5 }, { -6, 5 },
    { 8, 0 }, { 4, 7 }, { -4, 7 }, { 7, 4 }, { -7, 4 }, { 8, 1 }, { 8, 2 }, { 6, 6 }, { -6, 6 }, { 8, 3 }, { 5, 7 }, { -5, 7 },
    { 7, 5 }, { -7, 5 }, { 8, 4 }, { 6, 7 }, { -6, 7 }, { 7, 6 }, { -7, 6 }, { 8, 5 }, { 7, 7 }, { -7, 7 }, { 8, 6 }, { 8, 7 }
};

/** A length or a distance, by its prefix: 3.6.2.2. */
std::size_t value(bits& in, unsigned int prefix) {
    if(prefix < 4) return prefix + 1;

    const int more = int(prefix - 2) >> 1;

    return (std::size_t(2 + (prefix & 1)) << more) + in.take(more) + 1;
}

/** How many blocks of so many bits there are along so many pixels. */
std::size_t blocks(std::size_t n, int wide) { return (n + (std::size_t(1) << wide) - 1) >> wide; }

/**
 * Pixels, as they are sent: 3.6 to 3.7.
 *
 * @param done how many there were before it ended, for the picture itself. One
 *        that is there for the sake of the picture may not end too soon, and
 *        has no picture of its own that says which codes are where.
 */
pixels read_pixels(bits& in, std::size_t width, std::size_t height, std::size_t* done = nullptr) {
    const int wide = in.take(1) ? int(in.take(4)) : -1;

    if(wide == 0 || wide > 11) throw error("a cache of colours of no size there is");

    pixels cache(wide > 0 ? std::size_t(1) << wide : 0);

    // Which group is where, by the block: 3.7.2.2. There may be 65536 of them,
    // of which only those that are for somewhere are kept.
    pixels where;
    int block = 31;
    std::size_t across = 1, groups = 1;
    std::vector<int> place(1, 0);

    if(done && in.take(1)) {
        block = int(in.take(3)) + 2;
        across = blocks(width, block);
        where = read_pixels(in, across, blocks(height, block));

        for(std::uint32_t& w : where) {
            w = w >> 8 & 0xFFFF;
            groups = std::max(groups, std::size_t(w) + 1);
        }

        place.assign(groups, -1);
        for(const std::uint32_t w : where) place[w] = 0;
    }

    std::vector<group> all;

    for(std::size_t i = 0; i < groups; i++) {
        group g(in, cache.size());

        if(place[i] < 0) continue;

        place[i] = int(all.size());
        all.push_back(std::move(g));
    }

    const std::size_t n = width * height, mask = (std::size_t(1) << block) - 1;

    pixels out(n);
    std::size_t at = 0, x = 0, y = 0;
    const group* g = &all[0];

    const auto put = [&](std::uint32_t p) {
        out[at++] = p;
        if(!cache.empty()) cache[p * 0x1E35A7BDu >> (32 - wide)] = p;
    };

    const auto choose = [&] { if(!where.empty()) g = &all[std::size_t(place[where[(y >> block) * across + (x >> block)]])]; };

    try {
        while(at < n) {
            if(!(x & mask)) choose();

            const unsigned int s = g->green.read(in);

            if(s < 256) {
                const std::uint32_t red = g->red.read(in), blue = g->blue.read(in), alpha = g->alpha.read(in);
                put(alpha << 24 | red << 16 | s << 8 | blue);
            }
            else if(s < 256 + 24) {
                const std::size_t length = value(in, s - 256), d = value(in, g->distance.read(in));

                std::ptrdiff_t back = std::ptrdiff_t(d) - 120;
                if(d <= 120) back = std::max<std::ptrdiff_t>(1, NEAR[d - 1][0] + NEAR[d - 1][1] * std::ptrdiff_t(width));

                if(std::size_t(back) > at) throw error("a copy of what is before the beginning");
                if(length > n - at) throw error("more of it than it says");

                for(std::size_t i = 0; i < length; i++) put(out[at - std::size_t(back)]);

                x += length;
                if(x >= width) {
                    y += x / width;
                    x %= width;
                }

                if(at < n) choose();
                continue;
            }
            else put(cache[s - 256 - 24]);

            if(++x == width) {
                x = 0;
                y++;
            }
        }
    }
    catch(ended&) {
        if(!done) throw;
    }

    if(done) *done = at;

    return out;
}

// -- Undoing what was done to it: 3.5

/** Each of the four by itself, and what is more than 255 of one is lost. */
std::uint32_t plus(std::uint32_t a, std::uint32_t b) {
    return (((a & 0xFF00FF00) + (b & 0xFF00FF00)) & 0xFF00FF00) | (((a & 0x00FF00FF) + (b & 0x00FF00FF)) & 0x00FF00FF);
}

std::uint32_t half(std::uint32_t a, std::uint32_t b) { return ((a ^ b) & 0xFEFEFEFE) / 2 + (a & b); }

int part(std::uint32_t p, int k) { return int(p >> (8 * k) & 0xFF); }

template<typename F> std::uint32_t each(F f) {
    std::uint32_t p = 0;
    for(int k = 0; k < 4; k++) p |= std::uint32_t(std::clamp(f(k), 0, 255)) << (8 * k);
    return p;
}

std::uint32_t select(std::uint32_t l, std::uint32_t t, std::uint32_t tl) {
    // Which of them is nearer to l + t - tl, which is how far the other is from tl.
    int left = 0, top = 0;

    for(int k = 0; k < 4; k++) {
        left += std::abs(part(t, k) - part(tl, k));
        top += std::abs(part(l, k) - part(tl, k));
    }

    return left < top ? l : t;
}

/** Some of a row, by one of the ways of guessing: 3.5.1. What is above is the row before it, and so what is above the end is its beginning. */
void unpredict(unsigned int mode, std::uint32_t* p, const std::uint32_t* end, std::size_t width) {
    const auto by = [&](auto guess) {
        for(; p != end; p++) {
            const std::uint32_t* const t = p - width;
            *p = plus(*p, guess(p[-1], t[0], t[1], t[-1]));
        }
    };

    typedef std::uint32_t u;

    switch(mode) {
    case 1: return by([](u l, u, u, u) { return l; });
    case 2: return by([](u, u t, u, u) { return t; });
    case 3: return by([](u, u, u tr, u) { return tr; });
    case 4: return by([](u, u, u, u tl) { return tl; });
    case 5: return by([](u l, u t, u tr, u) { return half(half(l, tr), t); });
    case 6: return by([](u l, u, u, u tl) { return half(l, tl); });
    case 7: return by([](u l, u t, u, u) { return half(l, t); });
    case 8: return by([](u, u t, u, u tl) { return half(tl, t); });
    case 9: return by([](u, u t, u tr, u) { return half(t, tr); });
    case 10: return by([](u l, u t, u tr, u tl) { return half(half(l, tl), half(t, tr)); });
    case 11: return by([](u l, u t, u, u tl) { return select(l, t, tl); });
    case 12: return by([](u l, u t, u, u tl) { return each([=](int k) { return part(l, k) + part(t, k) - part(tl, k); }); });
    case 13: return by([](u l, u t, u, u tl) {
        const u a = half(l, t);
        return each([=](int k) { return part(a, k) + (part(a, k) - part(tl, k)) / 2; });
    });
    // There are two more that nobody has, and libwebp has them be as the first.
    default: return by([](u, u, u, u) { return 0xFF000000u; });
    }
}

struct transform {
    enum { PREDICTOR, COLOUR, GREEN, INDEX } kind;
    int wide = 0;                   ///< bits of a block, or for an index how many are in one is 1 << wide
    std::size_t width = 0;          ///< of the picture as it is after this is undone
    pixels data;

    void undo(pixels& all, std::size_t rows) const {
        const std::size_t across = blocks(width, wide);

        if(kind == INDEX) return colours(all, across, rows);

        for(std::size_t y = 0; y < rows; y++) {
            std::uint32_t* const row = &all[y * width];
            const std::uint32_t* const by = kind == GREEN ? nullptr : &data[(y >> wide) * across];

            if(kind == GREEN) for(std::size_t x = 0; x < width; x++) row[x] = plus(row[x], (row[x] >> 8 & 0xFF) * 0x10001);
            else if(kind == PREDICTOR) predictor(row, by, y);
            else for(std::size_t x = 0; x < width; x++) row[x] = colour(row[x], by[x >> wide]);
        }
    }

private:
    void predictor(std::uint32_t* row, const std::uint32_t* by, std::size_t y) const {
        if(!y) {
            row[0] = plus(row[0], 0xFF000000);
            for(std::size_t x = 1; x < width; x++) row[x] = plus(row[x], row[x - 1]);
            return;
        }

        row[0] = plus(row[0], *(row - width));

        for(std::size_t x = 1; x < width; ) {
            const std::size_t end = std::min(width, ((x >> wide) + 1) << wide);

            unpredict(by[x >> wide] >> 8 & 15, row + x, row + end, width);
            x = end;
        }
    }

    /** 3.5.2. */
    static std::uint32_t colour(std::uint32_t p, std::uint32_t by) {
        const auto of = [](int t, int c) { return int((signed char)t) * int((signed char)c) >> 5; };

        const int green = part(p, 1), red = (part(p, 2) + of(part(by, 0), green)) & 0xFF;
        const int blue = (part(p, 0) + of(part(by, 1), green) + of(part(by, 2), red)) & 0xFF;

        return (p & 0xFF00FF00) | std::uint32_t(red) << 16 | std::uint32_t(blue);
    }

    /** 3.5.4. What there is no colour for is nothing at all. */
    void colours(pixels& all, std::size_t across, std::size_t rows) const {
        if(!wide) {
            for(std::uint32_t& p : all) p = data[p >> 8 & 0xFF];
            return;
        }

        const int size = 8 >> wide;
        const std::size_t mask = (std::size_t(1) << wide) - 1;
        pixels out(all.size() / across * width);

        for(std::size_t y = 0; y < rows; y++)
            for(std::size_t x = 0; x < width; x++)
                out[y * width + x] = data[all[y * across + (x >> wide)] >> 8 >> (std::size_t(size) * (x & mask)) & ((1u << size) - 1)];

        all = std::move(out);
    }
};

/**
 * What is lossless, after its header: 3.8.
 *
 * @param rows how many there were before it ended, if it did
 */
pixels lossless(bits& in, std::size_t width, std::size_t height, std::size_t& rows) {
    std::vector<transform> all;

    while(in.take(1)) {
        transform t;

        t.kind = decltype(t.kind)(in.take(2));
        t.width = width;

        if(std::any_of(all.begin(), all.end(), [&t](const transform& o) { return o.kind == t.kind; })) throw error("the same done to it twice");

        if(t.kind == transform::PREDICTOR || t.kind == transform::COLOUR) {
            t.wide = int(in.take(3)) + 2;
            t.data = read_pixels(in, blocks(width, t.wide), blocks(height, t.wide));
        }
        else if(t.kind == transform::INDEX) {
            const std::size_t n = in.take(8) + 1;

            t.wide = n <= 2 ? 3 : n <= 4 ? 2 : n <= 16 ? 1 : 0;
            t.data = read_pixels(in, n, 1);

            for(std::size_t i = 1; i < n; i++) t.data[i] = plus(t.data[i], t.data[i - 1]);

            // As many as may be asked for, whatever it said.
            t.data.resize(std::size_t(1) << (8 >> t.wide));
            width = blocks(width, t.wide);
        }

        all.push_back(std::move(t));
    }

    std::size_t done = 0;
    pixels out = read_pixels(in, width, height, &done);

    rows = done / width;

    for(std::size_t i = all.size(); i-- > 0; ) all[i].undo(out, rows);

    return out;
}

picture vp8l(std::string_view s, std::size_t most) {
    if(s.size() < 5) throw error("it ends too soon");

    const std::size_t head = number(s, 1, 4);

    picture out;

    out.width = (head & 0x3FFF) + 1;
    out.height = (head >> 14 & 0x3FFF) + 1;

    if(s[0] != 0x2F || head >> 29) throw error("a header that is not one");
    if(out.width > most / out.height) throw error("larger than it may be");

    bits in(s.substr(5));
    std::size_t rows = 0;
    pixels all;

    try { all = lossless(in, out.width, out.height, rows); }
    catch(ended&) {}

    if(!rows) throw error("it ends too soon");

    out.rgba.resize(out.width * out.height * 4);

    u8* to = out.rgba.data();

    for(std::size_t i = 0; i < rows * out.width; i++, to += 4) {
        const std::uint32_t p = all[i];

        to[0] = u8(p >> 16);
        to[1] = u8(p >> 8);
        to[2] = u8(p);
        to[3] = u8(p >> 24);
    }

    return out;
}

/** How much there is of each pixel of a lossy one: 2.7.1.2. */
std::vector<u8> read_alpha(std::string_view s, std::size_t width, std::size_t height) {
    const std::size_t n = width * height;

    if(s.empty()) throw error("a transparency that is not one");

    const int how = u8(s[0]) & 3, filter = u8(s[0]) >> 2 & 3;

    s.remove_prefix(1);

    std::vector<u8> out;

    if(how == 0) {
        if(s.size() < n) throw error("less of its transparency than it says");
        out.assign(s.begin(), s.begin() + std::ptrdiff_t(n));
    }
    else if(how == 1) {
        bits in(s);
        std::size_t rows = 0;
        pixels all;

        try { all = lossless(in, width, height, rows); }
        catch(ended&) {}

        if(rows < height) throw error("less of its transparency than it says");

        out.resize(n);
        for(std::size_t i = 0; i < n; i++) out[i] = u8(all[i] >> 8);
    }
    else throw error("a transparency that is not one");

    if(!filter) return out;

    for(std::size_t y = 0, i = 0; y < height; y++)
        for(std::size_t x = 0; x < width; x++, i++) {
            const int a = x ? out[i - 1] : 0, b = y ? out[i - width] : 0;
            int guess;

            if(!x || !y) guess = x ? a : b;
            else guess = filter == 1 ? a : filter == 2 ? b : std::clamp(a + b - out[i - width - 1], 0, 255);

            out[i] = u8(out[i] + guess);
        }

    return out;
}

/** One after another: 2.3. */
struct chunks {
    std::string_view left, name, in;

    /** @return false if there is not another. The last of them may be less than it says. */
    bool next() {
        if(left.size() < 8) return false;

        const std::size_t n = number(left, 4, 4);

        name = left.substr(0, 4);
        in = left.substr(8, n);
        left.remove_prefix(std::min(left.size(), 8 + n + n % 2));

        return true;
    }
};

/** One picture, and how much there is of each pixel if that is by itself: 2.7. @param extended whether that may be */
picture one(chunks all, std::size_t most, bool extended) {
    std::string_view alpha;
    bool some = false;

    while(all.next()) {
        if(all.name == "ALPH" && extended) {
            alpha = all.in;
            some = true;
        }
        else if(all.name == "VP8L") return vp8l(all.in, most);
        else if(all.name == "VP8 ") {
            std::size_t rows = 0;
            picture p = vp8(all.in, most, rows);

            if(some) {
                const std::vector<u8> a = read_alpha(alpha, p.width, p.height);
                for(std::size_t i = 0; i < rows * p.width; i++) p.rgba[i * 4 + 3] = a[i];
            }

            return p;
        }
    }

    throw error("there is no picture in it");
}

}

picture webp(std::string_view s, std::size_t most) {
    if(kind(s) != "webp") throw error("not a WebP");

    // What is after the end that it says it has is not of it: 2.4.
    s = s.substr(0, 8 + number(s, 4, 4));

    if(s.size() < 12) throw error("it ends too soon");

    chunks all = { s.substr(12), {}, {} };
    chunks first = all;

    if(!first.next()) throw error("it ends too soon");
    if(first.name != "VP8X") return one(all, most, false);

    // 2.7
    if(first.in.size() < 10) throw error("a header that is not one");

    const std::size_t width = number(first.in, 4, 3) + 1, height = number(first.in, 7, 3) + 1;

    if(width > most / height) throw error("larger than it may be");

    if(!(u8(first.in[0]) & 2)) {
        picture p = one(first, most, true);

        if(p.width != width || p.height != height) throw error("two sizes for the same picture");

        return p;
    }

    // One that moves, of which there is the first picture: 2.7.1.1. It may be
    // smaller than the rest of them are together, and somewhere in that.
    while(first.next()) {
        if(first.name != "ANMF") continue;
        if(first.in.size() < 16) throw error("it ends too soon");

        const std::size_t x = number(first.in, 0, 3) * 2, y = number(first.in, 3, 3) * 2;
        const std::size_t w = number(first.in, 6, 3) + 1, h = number(first.in, 9, 3) + 1;

        if(x + w > width || y + h > height) throw error("a picture that is outside of itself");

        const picture p = one({ first.in.substr(16), {}, {} }, most, true);

        if(p.width != w || p.height != h) throw error("two sizes for the same picture");

        picture out;

        out.width = width;
        out.height = height;
        out.rgba.resize(width * height * 4);

        for(std::size_t v = 0; v < h; v++) std::copy_n(&p.rgba[v * w * 4], w * 4, &out.rgba[((y + v) * width + x) * 4]);

        return out;
    }

    throw error("there is no picture in it");
}

}
}
}
