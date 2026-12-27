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

#include <jlib/util/deflate.hh>
#include <jlib/util/inflate.hh>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace jlib {
namespace util {
namespace deflate {

namespace {

const std::size_t WINDOW = 32768;
const std::size_t SHORTEST = 3;
const std::size_t LONGEST = 258;
/** How many earlier places are tried for one match. */
const int TRIES = 128;
const std::size_t STORED_MOST = 65535;

const unsigned LENGTH_BASE[] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
const int LENGTH_EXTRA[] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
                             3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
const unsigned DISTANCE_BASE[] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129,
                                   193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097,
                                   6145, 8193, 12289, 16385, 24577 };
const int DISTANCE_EXTRA[] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
                               7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };

/** Bits go into a byte from the bottom: RFC 1951, 3.1.1. */
class bits {
public:
    void put(std::uint32_t value, int count) {
        m_held |= value << m_count;
        m_count += count;

        while(m_count >= 8) {
            m_out += static_cast<char>(m_held & 0xff);
            m_held >>= 8;
            m_count -= 8;
        }
    }

    /** A Huffman code, which unlike everything else goes from its top. */
    void code(std::uint32_t value, int count) {
        std::uint32_t turned = 0;

        for(int i = 0; i < count; i++) turned |= ((value >> i) & 1) << (count - 1 - i);

        put(turned, count);
    }

    /** A literal, a length or the end, by the fixed code: RFC 1951, 3.2.6. */
    void symbol(unsigned v) {
        if(v < 144)      code(0x30 + v, 8);
        else if(v < 256) code(0x190 + v - 144, 9);
        else if(v < 280) code(v - 256, 7);
        else             code(0xc0 + v - 280, 8);
    }

    std::string finish() {
        if(m_count) put(0, 8 - m_count);

        return std::move(m_out);
    }

private:
    std::string m_out;
    std::uint32_t m_held = 0;
    int m_count = 0;
};

std::size_t hash(std::string_view in, std::size_t at) {
    const std::uint32_t three = static_cast<unsigned char>(in[at]) |
        static_cast<unsigned char>(in[at + 1]) << 8 |
        static_cast<unsigned char>(in[at + 2]) << 16;

    return (three * 2654435761u) >> 17;
}

std::string fixed(std::string_view in) {
    bits out;

    // the last block, with the fixed codes
    out.put(1, 1);
    out.put(1, 2);

    // the last place each hash was seen, and the one before each place
    std::vector<std::ptrdiff_t> head(WINDOW, -1);
    std::vector<std::ptrdiff_t> prev(WINDOW, -1);

    const auto note = [&](std::size_t at) {
        if(at + SHORTEST > in.size()) return;

        const std::size_t h = hash(in, at);

        prev[at % WINDOW] = head[h];
        head[h] = static_cast<std::ptrdiff_t>(at);
    };

    std::size_t at = 0;

    while(at < in.size()) {
        std::size_t best = 0;
        std::size_t back = 0;

        if(at + SHORTEST <= in.size()) {
            const std::size_t most = std::min(LONGEST, in.size() - at);
            std::ptrdiff_t from = head[hash(in, at)];

            for(int i = 0; i < TRIES && from >= 0 && at - from <= WINDOW; i++) {
                std::size_t n = 0;

                while(n < most && in[from + n] == in[at + n]) n++;

                if(n > best) {
                    best = n;
                    back = at - from;

                    if(n == most) break;
                }

                const std::ptrdiff_t older = prev[from % WINDOW];

                // a place that has since been written over
                if(older >= from) break;

                from = older;
            }
        }

        if(best < SHORTEST) {
            out.symbol(static_cast<unsigned char>(in[at]));
            note(at++);

            continue;
        }

        int length = 28;
        while(LENGTH_BASE[length] > best) length--;

        out.symbol(257 + length);
        out.put(best - LENGTH_BASE[length], LENGTH_EXTRA[length]);

        int distance = 29;
        while(DISTANCE_BASE[distance] > back) distance--;

        out.code(distance, 5);
        out.put(back - DISTANCE_BASE[distance], DISTANCE_EXTRA[distance]);

        for(std::size_t i = 0; i < best; i++) note(at++);
    }

    out.symbol(256);

    return out.finish();
}

/** The bytes as they are, five more for every 65535: RFC 1951, 3.2.4. */
std::string stored(std::string_view in) {
    std::string out;
    std::size_t at = 0;

    do {
        const std::size_t n = std::min(STORED_MOST, in.size() - at);

        out += static_cast<char>(at + n == in.size() ? 1 : 0);
        out += static_cast<char>(n & 0xff);
        out += static_cast<char>(n >> 8);
        out += static_cast<char>(~n & 0xff);
        out += static_cast<char>((~n >> 8) & 0xff);
        out.append(in.substr(at, n));

        at += n;
    } while(at < in.size());

    return out;
}

}

std::string raw(std::string_view in) {
    std::string packed = fixed(in);
    const std::size_t blocks = in.empty() ? 1 : (in.size() + STORED_MOST - 1) / STORED_MOST;

    if(packed.size() > in.size() + 5 * blocks) return stored(in);

    return packed;
}

std::string gzip(std::string_view in) {
    // no name and no time, and nothing said of the system it was made on
    static const char HEADER[] = { '\x1f', '\x8b', 8, 0, 0, 0, 0, 0, 0, '\xff' };

    std::string out(HEADER, sizeof HEADER);

    out += raw(in);

    for(const std::uint32_t v : { static_cast<std::uint32_t>(inflate::crc32(in)),
                                  static_cast<std::uint32_t>(in.size()) }) {
        for(int i = 0; i < 4; i++) out += static_cast<char>((v >> (8 * i)) & 0xff);
    }

    return out;
}

}
}
}
