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

#include <jlib/util/inflate.hh>

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace jlib {
namespace util {
namespace inflate {

namespace {

/** The longest a code may be: 3.2.7. */
const int LONGEST = 15;

/** Codes no longer than this are looked up, and the few that are, worked out. */
const int QUICK = 10;

/** The least significant bit first: 3.1.1. */
class bits {
public:
    explicit bits(std::string_view s) : m_s(s) {}

    /** Have so many to look at, or as many as there are and then nothings. */
    std::uint32_t peek(int n) {
        while(m_have < n) {
            m_bits |= std::uint64_t(m_at < m_s.size() ? (unsigned char)m_s[m_at] : 0) << m_have;
            m_at++;
            m_have += 8;
        }

        return std::uint32_t(m_bits & ((std::uint64_t(1) << n) - 1));
    }

    void drop(int n) {
        m_bits >>= n;
        m_have -= n;

        // Those that were made up are not there to be used.
        if(m_at - std::size_t(m_have / 8) > m_s.size()) throw error("it ends too soon");
    }

    std::uint32_t take(int n) {
        const std::uint32_t v = peek(n);
        drop(n);
        return v;
    }

    /** To the next whole byte, and where that is. */
    std::size_t align() {
        drop(m_have % 8);

        return m_at - std::size_t(m_have / 8);
    }

    /** Go on from a byte. */
    void seek(std::size_t at) {
        m_at = at;
        m_bits = 0;
        m_have = 0;
    }

private:
    std::string_view m_s;
    std::size_t m_at = 0;
    std::uint64_t m_bits = 0;
    int m_have = 0;
};

/** A Huffman code from how long each symbol's is: 3.2.2. */
class code {
public:
    /** @param partial whether it may be that not every code means something */
    code(const std::uint8_t* lengths, std::size_t n, bool partial) : m_quick(1 << QUICK) {
        for(std::size_t i = 0; i < n; i++) m_count[lengths[i]]++;

        m_count[0] = 0;

        int left = 1;

        for(int l = 1; l <= LONGEST; l++) {
            left = left * 2 - m_count[l];
            if(left < 0) throw error("a code with more in it than there is room for");
        }

        if(left > 0 && !partial) throw error("a code that is not all there");

        std::uint32_t first[LONGEST + 2] = {};
        std::uint32_t next[LONGEST + 2] = {};

        for(int l = 1; l <= LONGEST; l++) {
            first[l + 1] = first[l] + std::uint32_t(m_count[l]);
            next[l + 1] = (next[l] + std::uint32_t(m_count[l])) << 1;
        }

        m_symbols.resize(first[LONGEST + 1]);

        for(std::size_t i = 0; i < n; i++) {
            const int l = lengths[i];

            if(!l) continue;

            m_symbols[first[l]++] = std::uint16_t(i);

            const std::uint32_t c = next[l]++;

            if(l > QUICK) continue;

            // They come with the first bit lowest, the other way round.
            std::uint32_t r = 0;
            for(int b = 0; b < l; b++) r |= ((c >> b) & 1) << (l - 1 - b);

            for(; r < (1u << QUICK); r += 1u << l) m_quick[r] = { std::uint16_t(i), std::uint8_t(l) };
        }
    }

    unsigned int read(bits& in) const {
        const std::uint32_t some = in.peek(LONGEST);
        const entry& e = m_quick[some & ((1 << QUICK) - 1)];

        if(e.length) {
            in.drop(e.length);
            return e.symbol;
        }

        std::uint32_t c = 0, first = 0, at = 0;

        for(int l = 1; l <= LONGEST; l++) {
            c |= (some >> (l - 1)) & 1;

            const std::uint32_t n = std::uint32_t(m_count[l]);

            if(c - first < n) {
                in.drop(l);
                return m_symbols[at + c - first];
            }

            at += n;
            first = (first + n) << 1;
            c <<= 1;
        }

        throw error("a code that means nothing");
    }

private:
    struct entry { std::uint16_t symbol = 0; std::uint8_t length = 0; };

    int m_count[LONGEST + 1] = {};
    std::vector<std::uint16_t> m_symbols;
    std::vector<entry> m_quick;
};

/** 3.2.5: what is after the symbols from 257, and after a distance. */
const std::uint16_t LENGTHS[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115,
                                    131, 163, 195, 227, 258 };
const std::uint8_t MORE_LENGTH[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
const std::uint16_t DISTANCES[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537,
                                      2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
const std::uint8_t MORE_DISTANCE[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12,
                                         13, 13 };

/** @param first where this begins in what there is, which no copy may be from before */
void block(bits& in, const code& symbols, const code& distances, std::string& out, std::size_t first, std::size_t most) {
    for(;;) {
        const unsigned int s = symbols.read(in);

        if(s < 256) {
            if(out.size() == most) throw error("there is more of it than there may be");
            out += char(s);
            continue;
        }

        if(s == 256) return;
        if(s > 285) throw error("a length that there is not");

        const std::size_t length = LENGTHS[s - 257] + in.take(MORE_LENGTH[s - 257]);
        const unsigned int d = distances.read(in);

        if(d > 29) throw error("a distance that there is not");

        const std::size_t back = DISTANCES[d] + in.take(MORE_DISTANCE[d]);

        if(back > out.size() - first) throw error("a copy of what is before the beginning");
        if(length > most - out.size()) throw error("there is more of it than there may be");

        // One at a time where it is of itself, which is how a run is written.
        if(back >= length) out.append(out, out.size() - back, length);
        else for(std::size_t i = 0; i < length; i++) out += out[out.size() - back];
    }
}

/** As much room as there can be need of, which is 258 for two bits, so that it does not grow by being copied. */
std::string room(std::string_view in, std::size_t most) {
    std::string out;

    // What is not used of it is not there.
    out.reserve(std::min(most, in.size() * 1032));

    return out;
}

/** One after what there is already, and `most` is for that as well. @return how much of the input it was */
std::size_t append(std::string_view s, std::string& out, std::size_t most) {
    const std::size_t first = out.size();
    bits in(s);

    for(bool last = false; !last; ) {
        last = in.take(1);

        switch(in.take(2)) {
        case 0: {
            const std::size_t at = in.align();

            if(s.size() - at < 4) throw error("it ends too soon");

            const auto byte = [&](std::size_t i) { return std::size_t((unsigned char)s[at + i]); };
            const std::size_t length = byte(0) | byte(1) << 8;

            if((length ^ 0xFFFF) != (byte(2) | byte(3) << 8)) throw error("a length that is not what it says");
            if(length > s.size() - at - 4) throw error("it ends too soon");
            if(length > most - out.size()) throw error("there is more of it than there may be");

            out.append(s, at + 4, length);
            in.seek(at + 4 + length);
            break;
        }

        case 1: {
            static const std::vector<std::uint8_t> FIXED = [] {
                std::vector<std::uint8_t> l(288 + 32, 8);
                std::fill(l.begin() + 144, l.begin() + 256, std::uint8_t(9));
                std::fill(l.begin() + 256, l.begin() + 280, std::uint8_t(7));
                std::fill(l.begin() + 288, l.end(), std::uint8_t(5));
                return l;
            }();

            static const code SYMBOLS(FIXED.data(), 288, false), HOW_FAR(FIXED.data() + 288, 32, false);

            block(in, SYMBOLS, HOW_FAR, out, first, most);
            break;
        }

        case 2: {
            // 3.2.7, whose lengths are themselves in a code.
            static const std::uint8_t ORDER[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };

            const std::size_t symbols = in.take(5) + 257, distances = in.take(5) + 1, n = in.take(4) + 4;

            if(symbols > 286 || distances > 30) throw error("more codes than there are");

            std::uint8_t lengths[286 + 30] = {}, of_lengths[19] = {};

            for(std::size_t i = 0; i < n; i++) of_lengths[ORDER[i]] = std::uint8_t(in.take(3));

            const code how(of_lengths, 19, false);

            for(std::size_t i = 0; i < symbols + distances; ) {
                const unsigned int c = how.read(in);

                if(c < 16) { lengths[i++] = std::uint8_t(c); continue; }

                if(c == 16 && i == 0) throw error("a length again, and there was none");

                const std::uint8_t what = c == 16 ? lengths[i - 1] : std::uint8_t(0);
                const std::size_t times = c == 16 ? 3 + in.take(2) : c == 17 ? 3 + in.take(3) : 11 + in.take(7);

                if(times > symbols + distances - i) throw error("more lengths than there are codes");

                for(std::size_t k = 0; k < times; k++) lengths[i++] = what;
            }

            if(!lengths[256]) throw error("a block that cannot end");

            // One code alone, or none, is let be: 3.2.7 has it for distances.
            block(in, code(lengths, symbols, std::count(lengths, lengths + symbols, 0) + 1 >= long(symbols)),
                  code(lengths + symbols, distances,
                       std::count(lengths + symbols, lengths + symbols + distances, 0) + 1 >= long(distances)), out, first, most);
            break;
        }

        default:
            throw error("a block of no kind that there is");
        }
    }

    return in.align();
}

}

std::string raw(std::string_view s, std::size_t most, std::size_t* used) {
    std::string out = room(s, most);
    const std::size_t end = append(s, out, most);

    if(used) *used = end;

    return out;
}

unsigned long adler32(std::string_view s) {
    std::uint32_t a = 1, b = 0;

    // As many as there can be before either might not fit.
    for(std::size_t at = 0; at < s.size(); ) {
        const std::size_t end = std::min(s.size(), at + 5552);

        for(; at < end; at++) {
            a += (unsigned char)s[at];
            b += a;
        }

        a %= 65521;
        b %= 65521;
    }

    return (unsigned long)b << 16 | a;
}

std::string zlib(std::string_view in, std::size_t most) {
    if(in.size() < 2) throw error("it ends too soon");

    const unsigned int how = (unsigned char)in[0], flags = (unsigned char)in[1];

    if((how & 15) != 8 || how >> 4 > 7 || (how << 8 | flags) % 31) throw error("not zlib");
    if(flags & 32) throw error("it wants a dictionary, and nobody has said which");

    std::size_t used = 0;
    const std::string out = raw(in.substr(2), most, &used);

    if(in.size() - 2 - used < 4) throw error("it ends too soon");

    unsigned long sum = 0;
    for(std::size_t i = 0; i < 4; i++) sum = sum << 8 | (unsigned char)in[2 + used + i];

    if(sum != adler32(out)) throw error("its checksum is of something else");

    return out;
}

unsigned long crc32(std::string_view s) {
    static const std::array<std::uint32_t, 256> TABLE = [] {
        std::array<std::uint32_t, 256> t;

        for(std::uint32_t n = 0; n < 256; n++) {
            std::uint32_t c = n;
            for(int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ c >> 1 : c >> 1;
            t[n] = c;
        }

        return t;
    }();

    std::uint32_t c = 0xFFFFFFFF;
    for(const char x : s) c = TABLE[(c ^ (unsigned char)x) & 0xFF] ^ c >> 8;

    return std::uint32_t(~c);
}

namespace {

/** What there is before it: RFC 1952, 2.3. @return how long that is */
std::size_t gzip_header(std::string_view in) {
    const auto byte = [&in](std::size_t i) { return (unsigned int)(unsigned char)in[i]; };
    const auto need = [&in](std::size_t n) { if(in.size() < n) throw error("it ends too soon"); };

    // What it is before how much, as something short may be something else.
    need(2);
    if(in.substr(0, 2) != "\x1f\x8b") throw error("not gzip");

    need(10);
    if(byte(2) != 8) throw error("not gzip");

    const unsigned int flags = byte(3);
    std::size_t at = 10;

    if(flags & 0xE0) throw error("something in its header that nobody has said the meaning of");

    if(flags & 4) {
        need(at + 2);
        at += 2 + (byte(at) | byte(at + 1) << 8);
        need(at);
    }

    // What it was called, and what somebody had to say of it.
    for(const unsigned int flag : { 8u, 16u })
        if(flags & flag) {
            const std::size_t end = in.find('\0', at);

            if(end == std::string_view::npos) throw error("it ends too soon");
            at = end + 1;
        }

    if(flags & 2) {
        need(at + 2);
        if((byte(at) | byte(at + 1) << 8) != (crc32(in.substr(0, at)) & 0xFFFF)) throw error("its checksum is of something else");
        at += 2;
    }

    return at;
}

}

std::string gzip(std::string_view in, std::size_t most) {
    std::string out = room(in, most);

    do {
        in.remove_prefix(gzip_header(in));

        const std::size_t first = out.size();

        in.remove_prefix(append(in, out, most));

        if(in.size() < 8) throw error("it ends too soon");

        const auto four = [&in](std::size_t at) {
            unsigned long v = 0;
            for(std::size_t i = 4; i-- > 0; ) v = v << 8 | (unsigned char)in[at + i];
            return v;
        };

        const std::string_view made = std::string_view(out).substr(first);

        if(four(0) != crc32(made)) throw error("its checksum is of something else");
        if(four(4) != (made.size() & 0xFFFFFFFF)) throw error("a length that is not what it says");

        in.remove_prefix(8);
    } while(in.substr(0, 2) == "\x1f\x8b");

    return out;
}

}
}
}
