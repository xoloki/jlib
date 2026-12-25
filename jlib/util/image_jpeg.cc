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

// JPEG: ITU T.81, with its names, and JFIF and Adobe for what the colours are.
//
// Baseline, extended sequential and progressive, by Huffman codes, of eight
// bits. That is every JPEG that is met with on the web.

#include <jlib/util/image.hh>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace jlib {
namespace util {
namespace image {

namespace {

/** Where each coefficient is, in the order they are sent: figure A.6. */
const std::uint8_t ZIGZAG[64] = {
    0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63
};

/**
 * How many scans there may be. A progressive one has ten or so, and each goes
 * over all of the picture, however little is in it.
 */
const int MOST_SCANS = 100;

/** The end of what there is, which is not an error: see jpeg(). */
struct ended {};

/** Annex C, and F.2.2.3. */
struct huffman {
    bool there = false;
    std::uint8_t values[256] = {};
    int least[18] = {}, most[18], at[18] = {};
    std::uint16_t quick[512] = {};      ///< for codes of nine bits: how long, and what

    void make(const std::uint8_t counts[16]) {
        int code = 0, k = 0;

        std::fill(std::begin(quick), std::end(quick), std::uint16_t(0));

        for(int l = 1; l <= 16; l++) {
            const int n = counts[l - 1];

            if(code + n > 1 << l) throw error("a Huffman table with more in it than there is room for");

            least[l] = code;
            most[l] = n ? code + n - 1 : -1;
            at[l] = k;

            for(int i = 0; i < n; i++, code++, k++)
                if(l <= 9)
                    for(int r = code << (9 - l); r < (code + 1) << (9 - l); r++) quick[r] = std::uint16_t(l << 8 | values[k]);

            code <<= 1;
        }

        there = true;
    }
};

struct component {
    int id = 0;
    std::size_t h = 1, v = 1;           ///< sampling factors
    int table = 0;                      ///< for quantization

    std::size_t across = 0, down = 0;   ///< blocks, for as many as there is of it
    std::size_t stride = 0, rows = 0;   ///< and with those that fill the last units

    std::vector<std::int16_t> coefficients;

    // Of the scan that is being read.
    int dc = 0, ac = 0, before = 0;
};

class decoder {
public:
    decoder(std::string_view s, std::size_t most) : m_s(s), m_most(most) {}

    picture run() {
        if(m_s.substr(0, 2) != "\xff\xd8") throw error("not a JPEG");

        m_at = 2;

        try { markers(); }
        catch(ended&) {
            // As much as there was, if there was any.
            if(!m_scans) throw error("it ends too soon");
        }

        if(!m_scans) throw error("there is no picture in it");

        return pixels();
    }

private:
    int byte() {
        if(m_at >= m_s.size()) throw ended();
        return (unsigned char)m_s[m_at++];
    }

    int two() { const int a = byte(); return a << 8 | byte(); }

    /** What is in a segment: B.1.1.4. */
    std::string_view segment() {
        const std::size_t n = std::size_t(two());

        if(n < 2) throw error("a segment that is shorter than its length");
        if(n - 2 > m_s.size() - m_at) throw ended();

        const std::string_view in = m_s.substr(m_at, n - 2);
        m_at += n - 2;

        return in;
    }

    void markers() {
        for(;;) {
            // What is between two of them is nobody's, and is stepped over.
            while(byte() != 0xFF) {}

            int m;
            while((m = byte()) == 0xFF) {}

            if(m == 0 || m == 0x01 || (m >= 0xD0 && m <= 0xD8)) continue;
            if(m == 0xD9) return;

            const std::string_view in = segment();

            if(m == 0xDB) quantization(in);
            else if(m == 0xC4) tables(in);
            else if(m == 0xC0 || m == 0xC1 || m == 0xC2) frame(in, m == 0xC2);
            else if(m >= 0xC3 && m <= 0xCF && m != 0xC8 && m != 0xCC) throw error("a rare kind of JPEG, which is not read here");
            else if(m == 0xDD) { if(in.size() >= 2) m_interval = std::size_t((unsigned char)in[0] << 8 | (unsigned char)in[1]); }
            else if(m == 0xEE) { if(in.size() >= 12 && in.substr(0, 5) == "Adobe") m_adobe = (unsigned char)in[11]; }
            else if(m == 0xDA) {
                scan(in);
                if(++m_scans > MOST_SCANS) throw error("more scans than anybody would make");
            }
        }
    }

    /** B.2.4.1. */
    void quantization(std::string_view s) {
        for(std::size_t at = 0; at < s.size(); ) {
            const int what = (unsigned char)s[at++];
            const bool wide = what >> 4;
            const std::size_t n = wide ? 128 : 64;

            if((what & 15) > 3 || what >> 4 > 1 || s.size() - at < n) throw error("a quantization table that is not one");

            for(std::size_t i = 0; i < 64; i++, at += wide ? 2 : 1)
                m_quantization[what & 15][ZIGZAG[i]] = wide ? (unsigned char)s[at] << 8 | (unsigned char)s[at + 1] : (unsigned char)s[at];
        }
    }

    /** B.2.4.2. */
    void tables(std::string_view s) {
        for(std::size_t at = 0; at < s.size(); ) {
            if(s.size() - at < 17) throw error("a Huffman table that is not one");

            const int what = (unsigned char)s[at++];

            if((what & 15) > 3 || what >> 4 > 1) throw error("a Huffman table that is not one");

            std::uint8_t counts[16];
            std::size_t n = 0;

            for(std::size_t i = 0; i < 16; i++) n += counts[i] = (unsigned char)s[at++];

            if(n > 256 || n > s.size() - at) throw error("a Huffman table that is not one");

            huffman& t = (what >> 4 ? m_ac : m_dc)[what & 15];

            for(std::size_t i = 0; i < n; i++) t.values[i] = (unsigned char)s[at++];
            t.make(counts);
        }
    }

    /** B.2.2. */
    void frame(std::string_view s, bool progressive) {
        if(!m_components.empty()) throw error("two pictures in one");
        if(s.size() < 6) throw error("a header that is not one");

        const auto at = [&s](std::size_t i) { return std::size_t((unsigned char)s[i]); };

        m_progressive = progressive;
        m_height = at(1) << 8 | at(2);
        m_width = at(3) << 8 | at(4);

        const std::size_t n = at(5);

        if(at(0) != 8) throw error("a rare kind of JPEG, which is not read here");
        if(!m_width || !m_height) throw error("a picture of no size");
        if(m_width > m_most / m_height) throw error("larger than it may be");
        if((n != 1 && n != 3 && n != 4) || s.size() < 6 + 3 * n) throw error("a header that is not one");

        std::vector<component> all(n);

        for(std::size_t i = 0; i < n; i++) {
            component& c = all[i];

            c.id = int(at(6 + 3 * i));
            c.h = at(7 + 3 * i) >> 4;
            c.v = at(7 + 3 * i) & 15;
            c.table = int(at(8 + 3 * i));

            if(!c.h || c.h > 4 || !c.v || c.v > 4 || c.table > 3) throw error("a header that is not one");

            m_h = std::max(m_h, c.h);
            m_v = std::max(m_v, c.v);
        }

        m_across = (m_width + 8 * m_h - 1) / (8 * m_h);
        m_down = (m_height + 8 * m_v - 1) / (8 * m_v);

        for(component& c : all) {
            // One that is not a whole part of the largest is allowed, and is
            // written by nobody.
            if(m_h % c.h || m_v % c.v) throw error("a rare kind of JPEG, which is not read here");

            c.across = (m_width * c.h + 8 * m_h - 1) / (8 * m_h);
            c.down = (m_height * c.v + 8 * m_v - 1) / (8 * m_v);
            c.stride = m_across * c.h;
            c.rows = m_down * c.v;
            c.coefficients.resize(c.stride * c.rows * 64);
        }

        m_components = std::move(all);
    }

    // -- Bits: F.2.2.5

    int bit() {
        if(!m_have) fill();
        m_have--;
        return int(m_bits >> m_have & 1);
    }

    void fill() {
        while(m_have <= 24) {
            int b = 0;

            if(!m_stopped) {
                if(m_at >= m_s.size()) m_stopped = m_over = true;
                else {
                    b = (unsigned char)m_s[m_at];

                    if(b != 0xFF) m_at++;
                    else if(m_at + 1 >= m_s.size()) { m_stopped = m_over = true; b = 0; }
                    else if(m_s[m_at + 1] == 0) m_at += 2;
                    // A marker, which is where this ends. Nothings from here.
                    else { m_stopped = true; b = 0; }
                }
            }

            if(m_stopped) m_made_up += 8;

            m_bits = m_bits << 8 | std::uint32_t(b);
            m_have += 8;
        }
    }

    int take(int n) {
        if(!n) return 0;
        if(m_have < n) fill();

        m_have -= n;
        return int(m_bits >> m_have & ((1u << n) - 1));
    }

    /** F.2.2.1, a number of so many bits, the half of them less than none. */
    int number(int n) {
        const int v = take(n);
        return n && v < 1 << (n - 1) ? v - (1 << n) + 1 : v;
    }

    int symbol(const huffman& t) {
        if(m_have < 16) fill();

        const std::uint16_t q = t.quick[m_bits >> (m_have - 9) & 511];

        if(q) {
            m_have -= q >> 8;
            return q & 255;
        }

        int c = int(m_bits >> (m_have - 9) & 511);

        for(int l = 10; l <= 16; l++) {
            c = int(m_bits >> (m_have - l) & ((1u << l) - 1));

            if(t.most[l] >= 0 && c <= t.most[l] && c >= t.least[l]) {
                m_have -= l;
                return t.values[t.at[l] + c - t.least[l]];
            }
        }

        // Not one that means anything: what is left of this is not to be had.
        throw broken();
    }

    /** Something is wrong, up to where it begins again. */
    struct broken {};

    // -- Blocks

    /** Annex G and F.2, of whichever kind this scan is. */
    void block(component& c, std::int16_t* to) {
        if(m_progressive) {
            if(m_first == 0) m_high ? dc_refine(to) : dc_first(c, to);
            else m_high ? ac_refine(c, to) : ac_first(c, to);
            return;
        }

        c.before += number(symbol(m_dc[c.dc]) & 15);
        to[0] = std::int16_t(c.before);

        for(int k = 1; k < 64; k++) {
            const int s = symbol(m_ac[c.ac]);
            const int run = s >> 4, size = s & 15;

            if(!size) {
                if(run < 15) break;
                k += 15;
                continue;
            }

            k += run;
            if(k > 63) throw broken();
            to[ZIGZAG[k]] = std::int16_t(number(size));
        }
    }

    void dc_first(component& c, std::int16_t* to) {
        c.before += number(symbol(m_dc[c.dc]) & 15);
        to[0] = std::int16_t(c.before * (1 << m_low));
    }

    void dc_refine(std::int16_t* to) { if(bit()) to[0] = std::int16_t(to[0] | 1 << m_low); }

    void ac_first(component& c, std::int16_t* to) {
        if(m_run) { m_run--; return; }

        for(int k = m_first; k <= m_last; k++) {
            const int s = symbol(m_ac[c.ac]);
            const int run = s >> 4, size = s & 15;

            if(!size) {
                if(run < 15) {
                    m_run = (1u << run) - 1 + std::uint32_t(take(run));
                    return;
                }
                k += 15;
                continue;
            }

            k += run;
            if(k > 63) throw broken();
            to[ZIGZAG[k]] = std::int16_t(number(size) * (1 << m_low));
        }
    }

    void ac_refine(component& c, std::int16_t* to) {
        const int more = 1 << m_low;

        // One that is something already has a bit to say whether it is further
        // from nothing.
        const auto correct = [&](std::int16_t& v) {
            if(bit() && !(std::abs(int(v)) & more)) v = std::int16_t(v + (v > 0 ? more : -more));
        };

        int k = m_first;

        if(!m_run) {
            for(; k <= m_last; k++) {
                const int s = symbol(m_ac[c.ac]);
                int run = s >> 4;
                int fresh = 0;

                if(s & 15) fresh = bit() ? more : -more;
                else if(run < 15) {
                    m_run = (1u << run) + std::uint32_t(take(run));
                    break;
                }

                for(; k <= m_last; k++) {
                    std::int16_t& v = to[ZIGZAG[k]];

                    if(v) correct(v);
                    else if(run-- == 0) {
                        if(fresh) v = std::int16_t(fresh);
                        break;
                    }
                }
            }
        }

        if(m_run) {
            for(; k <= m_last; k++) if(std::int16_t& v = to[ZIGZAG[k]]; v) correct(v);
            m_run--;
        }
    }

    /** B.2.3, and E.2.3 and after. */
    void scan(std::string_view s) {
        if(m_components.empty()) throw error("a scan of nothing");

        const std::size_t n = s.empty() ? 0 : (unsigned char)s[0];

        if(!n || n > 4 || s.size() < 4 + 2 * n) throw error("a scan that is not one");

        std::vector<component*> all;

        for(std::size_t i = 0; i < n; i++) {
            const int id = (unsigned char)s[1 + 2 * i], tables = (unsigned char)s[2 + 2 * i];

            const auto c = std::find_if(m_components.begin(), m_components.end(), [id](const component& x) { return x.id == id; });

            if(c == m_components.end() || std::find(all.begin(), all.end(), &*c) != all.end() || (tables >> 4) > 3 || (tables & 15) > 3)
                throw error("a scan that is not one");

            c->dc = tables >> 4;
            c->ac = tables & 15;
            all.push_back(&*c);
        }

        m_first = (unsigned char)s[1 + 2 * n];
        m_last = (unsigned char)s[2 + 2 * n];
        m_high = (unsigned char)s[3 + 2 * n] >> 4;
        m_low = (unsigned char)s[3 + 2 * n] & 15;

        if(m_progressive &&
           (m_first > m_last || m_last > 63 || m_low > 13 || (m_first == 0 && m_last != 0) || (m_first > 0 && n > 1)))
            throw error("a scan that is not one");

        for(const component* const c : all) {
            const bool dc = !m_progressive || (m_first == 0 && !m_high), ac = !m_progressive || m_first > 0;

            if((dc && !m_dc[c->dc].there) || (ac && !m_ac[c->ac].there)) throw error("a scan without its tables");
        }

        // A.2: one by itself is only as many blocks as there is of it, and
        // several together are in units with some of each.
        const bool alone = n == 1;
        const std::size_t across = alone ? all[0]->across : m_across, down = alone ? all[0]->down : m_down;
        const std::size_t units = across * down;

        begin();

        bool lost = false;

        for(std::size_t u = 0; u < units; u++) {
            if(m_interval && u && u % m_interval == 0) {
                if(!restart()) break;
                lost = false;
            }

            // After something wrong, up to where it begins again.
            if(lost) {
                if(!m_interval) break;
                continue;
            }

            const std::size_t x = u % across, y = u / across;

            try {
                if(alone) block(*all[0], &all[0]->coefficients[(y * all[0]->stride + x) * 64]);
                else
                    for(component* const c : all)
                        for(std::size_t v = 0; v < c->v; v++)
                            for(std::size_t h = 0; h < c->h; h++)
                                block(*c, &c->coefficients[((y * c->v + v) * c->stride + x * c->h + h) * 64]);
            }
            catch(broken&) { lost = true; }

            // Nothing but what was made up, for some while.
            if(m_made_up > 256) {
                if(m_over) { m_scans++; throw ended(); }
                lost = true;
            }
        }
    }

    void begin() {
        m_bits = 0;
        m_have = m_made_up = 0;
        m_stopped = false;
        m_run = 0;
        for(component& c : m_components) c.before = 0;
    }

    /** To after the next restart marker. @return false if there is none */
    bool restart() {
        while(m_at + 1 < m_s.size()) {
            const int a = (unsigned char)m_s[m_at], b = (unsigned char)m_s[m_at + 1];

            if(a == 0xFF && b >= 0xD0 && b <= 0xD7) {
                m_at += 2;
                begin();
                return true;
            }

            // Some other, which is for whoever reads those.
            if(a == 0xFF && b != 0 && b != 0xFF) return false;

            m_at++;
        }

        return false;
    }

    // -- Pixels

    /** A.3.3, the rows and then the columns. */
    static void inverse(const std::int16_t* in, const int* by, std::uint8_t* to, std::size_t stride) {
        static const struct cosines {
            float c[8][8];

            cosines() {
                for(int x = 0; x < 8; x++)
                    for(int u = 0; u < 8; u++)
                        c[x][u] = float((u ? 1.0 : std::sqrt(0.5)) * 0.5 * std::cos((2 * x + 1) * u * std::acos(-1.0) / 16));
            }
        } COS;

        float some[64];

        for(int v = 0; v < 8; v++) {
            float row[8];
            bool any = false;

            for(int u = 0; u < 8; u++) {
                row[u] = float(in[v * 8 + u] * by[v * 8 + u]);
                any = any || (u && row[u] != 0);
            }

            for(int x = 0; x < 8; x++) {
                float s = row[0] * COS.c[x][0];
                if(any) for(int u = 1; u < 8; u++) s += row[u] * COS.c[x][u];
                some[v * 8 + x] = s;
            }
        }

        for(int x = 0; x < 8; x++)
            for(int y = 0; y < 8; y++) {
                float s = 128.5f;
                for(int v = 0; v < 8; v++) s += some[v * 8 + x] * COS.c[y][v];

                to[std::size_t(y) * stride + std::size_t(x)] = s <= 0 ? 0 : s >= 255 ? 255 : std::uint8_t(s);
            }
    }

    picture pixels() {
        const std::size_t n = m_components.size();
        std::vector<std::vector<std::uint8_t> > planes(n);

        for(std::size_t i = 0; i < n; i++) {
            component& c = m_components[i];
            const std::size_t stride = c.stride * 8;

            planes[i].resize(stride * c.rows * 8);

            for(std::size_t y = 0; y < c.rows; y++)
                for(std::size_t x = 0; x < c.stride; x++)
                    inverse(&c.coefficients[(y * c.stride + x) * 64], m_quantization[c.table], &planes[i][y * 8 * stride + x * 8], stride);

            std::vector<std::int16_t>().swap(c.coefficients);
        }

        // What the numbers are of: Adobe says, and if it does not, three are
        // YCbCr unless they are called R, G and B, and four are ink.
        const bool named = n == 3 && m_components[0].id == 'R' && m_components[1].id == 'G' && m_components[2].id == 'B';
        const bool ycc = m_adobe >= 0 ? m_adobe != 0 : n == 3 && !named;

        picture out;

        out.width = m_width;
        out.height = m_height;
        out.rgba.resize(m_width * m_height * 4);

        const auto to8 = [](float v) { return v <= 0 ? std::uint8_t(0) : v >= 254.5f ? std::uint8_t(255) : std::uint8_t(v + 0.5f); };

        for(std::size_t y = 0; y < m_height; y++) {
            const std::uint8_t* rows[4] = {};
            std::size_t over[4] = {};

            for(std::size_t i = 0; i < n; i++) {
                const component& c = m_components[i];

                rows[i] = &planes[i][y * c.v / m_v * c.stride * 8];
                over[i] = m_h / c.h;
            }

            std::uint8_t* to = &out.rgba[y * m_width * 4];

            for(std::size_t x = 0; x < m_width; x++, to += 4) {
                std::uint8_t v[4] = {};

                for(std::size_t i = 0; i < n; i++) v[i] = rows[i][x / over[i]];

                if(n == 1) v[1] = v[2] = v[0];
                else if(ycc) {
                    const float l = v[0], b = float(v[1]) - 128, r = float(v[2]) - 128;

                    v[0] = to8(l + 1.402f * r);
                    v[1] = to8(l - 0.344136286f * b - 0.714136286f * r);
                    v[2] = to8(l + 1.772f * b);

                    // With four of them it is of ink, the other way round.
                    if(n == 4) for(std::size_t k = 0; k < 3; k++) v[k] = std::uint8_t(255 - v[k]);
                }

                // Ink, which Adobe writes as how much of it there is not.
                if(n == 4)
                    for(std::size_t k = 0; k < 3; k++) {
                        const int c = m_adobe >= 0 ? v[k] : 255 - v[k], dark = m_adobe >= 0 ? v[3] : 255 - v[3];
                        v[k] = std::uint8_t((c * dark + 127) / 255);
                    }

                for(std::size_t k = 0; k < 3; k++) to[k] = v[k];
                to[3] = 255;
            }
        }

        return out;
    }

    std::string_view m_s;
    const std::size_t m_most;
    std::size_t m_at = 0;

    int m_quantization[4][64] = {};
    huffman m_dc[4], m_ac[4];
    std::vector<component> m_components;

    std::size_t m_width = 0, m_height = 0;
    std::size_t m_h = 1, m_v = 1;               ///< the largest sampling factors
    std::size_t m_across = 0, m_down = 0;       ///< in units
    std::size_t m_interval = 0;
    bool m_progressive = false;
    int m_adobe = -1;
    int m_scans = 0;

    // Of a scan.
    int m_first = 0, m_last = 63, m_high = 0, m_low = 0;
    std::uint32_t m_run = 0;                    ///< blocks that have nothing more
    std::uint64_t m_bits = 0;
    int m_have = 0, m_made_up = 0;
    bool m_stopped = false, m_over = false;
};

}

picture jpeg(std::string_view s, std::size_t most) { return decoder(s, most).run(); }

}
}
}
