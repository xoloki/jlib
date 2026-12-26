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

// Which picture is which, PNG, and making one smaller. JPEG is in
// image_jpeg.cc, and WebP in image_webp.cc and image_vp8.cc.

#include <jlib/util/image.hh>
#include <jlib/util/inflate.hh>

#include <algorithm>
#include <array>

namespace jlib {
namespace util {
namespace image {

namespace {

const std::string_view SIGNATURE("\x89PNG\r\n\x1a\n", 8);

std::uint32_t four(std::string_view s, std::size_t at) {
    std::uint32_t v = 0;
    for(std::size_t i = 0; i < 4; i++) v = v << 8 | (unsigned char)s[at + i];
    return v;
}

/** Of a chunk's name and what is in it: 5.5, and ISO 3309. */
std::uint32_t crc32(std::string_view s) {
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

    return ~c;
}

/** What IHDR says: 11.2.2. */
struct header {
    std::size_t width, height;
    int depth, type;
    bool interlaced;

    int channels() const { return type == 2 ? 3 : type == 4 ? 2 : type == 6 ? 4 : 1; }
    std::size_t bits() const { return std::size_t(channels() * depth); }

    /** Of a row so wide, without the byte that says how it is filtered. */
    std::size_t bytes(std::size_t wide) const { return (wide * bits() + 7) / 8; }
};

header read_header(std::string_view s, std::size_t most) {
    if(s.size() != 13) throw error("a header that is not one");

    header h;

    h.width = four(s, 0);
    h.height = four(s, 4);
    h.depth = (unsigned char)s[8];
    h.type = (unsigned char)s[9];
    h.interlaced = s[12] == 1;

    const auto is = [&h](std::initializer_list<int> depths) {
        return std::find(depths.begin(), depths.end(), h.depth) != depths.end();
    };

    const bool good = h.type == 0 ? is({ 1, 2, 4, 8, 16 }) : h.type == 3 ? is({ 1, 2, 4, 8 }) :
        (h.type == 2 || h.type == 4 || h.type == 6) && is({ 8, 16 });

    if(!good || s[10] || s[11] || (unsigned char)s[12] > 1) throw error("a kind of PNG that there is not");
    if(!h.width || !h.height || h.width >> 31 || h.height >> 31) throw error("a picture of no size");
    if(h.width > most / h.height) throw error("larger than it may be");

    return h;
}

/** Undo a row's filter: 9.2. */
void unfilter(int how, std::uint8_t* row, const std::uint8_t* above, std::size_t n, std::size_t pixel) {
    for(std::size_t i = 0; i < n; i++) {
        const int a = i >= pixel ? row[i - pixel] : 0, b = above ? above[i] : 0, c = above && i >= pixel ? above[i - pixel] : 0;

        int guess = 0;

        switch(how) {
        case 0: return;
        case 1: guess = a; break;
        case 2: guess = b; break;
        case 3: guess = (a + b) / 2; break;
        case 4: {
            const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
            guess = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
            break;
        }
        default: throw error("a filter that there is not");
        }

        row[i] = std::uint8_t(row[i] + guess);
    }
}

}

std::string kind(std::string_view s) {
    const auto begins = [&s](std::string_view with, std::size_t at = 0) { return s.size() >= at && s.substr(at, with.size()) == with; };

    if(begins(SIGNATURE)) return "png";
    if(begins("\xff\xd8\xff")) return "jpeg";
    if(begins("GIF8")) return "gif";
    if(begins("RIFF") && begins("WEBP", 8)) return "webp";
    if(begins("ftypavif", 4) || begins("ftypavis", 4)) return "avif";
    if(begins("<svg") || (begins("<?xml") && s.substr(0, 1024).find("<svg") != std::string_view::npos)) return "svg";

    return "";
}

picture decode(std::string_view bytes, std::size_t most) {
    const std::string k = kind(bytes);

    if(k == "png") return png(bytes, most);
    if(k == "jpeg") return jpeg(bytes, most);
    if(k == "webp") return webp(bytes, most);

    throw error(k.empty() ? "not a picture" : k + ", which there is no decoder for here");
}

picture png(std::string_view s, std::size_t most) {
    if(s.substr(0, 8) != SIGNATURE) throw error("not a PNG");

    header h = {};
    std::string data, palette, transparent;
    bool started = false, ended = false;

    for(std::size_t at = 8; !ended; ) {
        if(s.size() - at < 12) throw error("it ends too soon");

        const std::size_t length = four(s, at);

        if(length > s.size() - at - 12) throw error("it ends too soon");

        const std::string_view name = s.substr(at + 4, 4), in = s.substr(at + 8, length);

        // One that has a small letter first is not needed, and is not looked at.
        const bool needed = !(name[0] & 0x20);

        if((needed || name == "tRNS") && crc32(s.substr(at + 4, length + 4)) != four(s, at + 8 + length))
            throw error("a checksum that is of something else");

        at += length + 12;

        if(!started && name != "IHDR") throw error("one that does not begin with its header");

        if(name == "IHDR") {
            if(started) throw error("two headers");
            h = read_header(in, most);
            started = true;
        }
        else if(name == "PLTE") {
            if(length % 3 || !length || length > 768) throw error("a palette that is not one");
            palette = in;
        }
        else if(name == "tRNS") transparent = in;
        else if(name == "IDAT") data += in;
        else if(name == "IEND") ended = true;
        else if(needed) throw error("something it needs that is not known here");
    }

    if(h.type == 3 && palette.empty()) throw error("no palette");

    // 8.2: one picture, or seven smaller ones that are put together.
    struct pass { std::size_t x, y, across, down; };

    static const pass ADAM7[7] = { { 0, 0, 8, 8 }, { 4, 0, 8, 8 }, { 0, 4, 4, 8 }, { 2, 0, 4, 4 }, { 0, 2, 2, 4 }, { 1, 0, 2, 2 }, { 0, 1, 1, 2 } };
    static const pass WHOLE = { 0, 0, 1, 1 };

    const pass* const passes = h.interlaced ? ADAM7 : &WHOLE;
    const int n = h.interlaced ? 7 : 1;

    const auto wide = [&h](const pass& p) { return h.width > p.x ? (h.width - p.x + p.across - 1) / p.across : 0; };
    const auto tall = [&h](const pass& p) { return h.height > p.y ? (h.height - p.y + p.down - 1) / p.down : 0; };

    std::size_t expected = 0;

    for(int i = 0; i < n; i++) if(wide(passes[i])) expected += tall(passes[i]) * (h.bytes(wide(passes[i])) + 1);

    std::string raw;

    try { raw = inflate::zlib(data, expected); }
    catch(inflate::error& e) { throw error(e.what()); }

    if(raw.size() != expected) throw error("less of it than it says");

    picture out;

    out.width = h.width;
    out.height = h.height;
    out.rgba.resize(h.width * h.height * 4);

    // A colour that is nothing, for a kind that has no say about each pixel.
    const auto two = [&transparent](std::size_t at) {
        return transparent.size() >= at + 2 ? int((unsigned char)transparent[at] << 8 | (unsigned char)transparent[at + 1]) : -1;
    };

    const int clear[3] = { two(0), two(2), two(4) };

    const int highest = (1 << h.depth) - 1;
    const std::size_t pixel = std::max<std::size_t>(1, h.bits() / 8);

    const auto eight = [&](int v) { return std::uint8_t(h.depth == 8 ? v : (v * 255 + highest / 2) / highest); };

    std::uint8_t* row = reinterpret_cast<std::uint8_t*>(raw.data());

    for(int i = 0; i < n; i++) {
        const pass& p = passes[i];
        const std::size_t w = wide(p), t = w ? tall(p) : 0, bytes = h.bytes(w);
        const std::uint8_t* above = nullptr;

        for(std::size_t y = 0; y < t; y++) {
            const int filter = *row++;
            unfilter(filter, row, above, bytes, pixel);

            // The number at a place in the row, whatever its size.
            const auto sample = [&](std::size_t k) -> int {
                if(h.depth == 8) return row[k];
                if(h.depth == 16) return row[2 * k] << 8 | row[2 * k + 1];

                const std::size_t bit = k * std::size_t(h.depth);
                return row[bit / 8] >> (8 - h.depth - int(bit % 8)) & highest;
            };

            for(std::size_t x = 0; x < w; x++) {
                std::uint8_t* const to = &out.rgba[((p.y + y * p.down) * h.width + p.x + x * p.across) * 4];

                if(h.type == 3) {
                    const std::size_t c = std::size_t(sample(x));

                    if(c * 3 >= palette.size()) throw error("a colour that is not in its palette");

                    for(std::size_t k = 0; k < 3; k++) to[k] = std::uint8_t(palette[c * 3 + k]);
                    to[3] = c < transparent.size() ? std::uint8_t(transparent[c]) : 255;
                }
                else if(h.type == 0 || h.type == 4) {
                    const std::size_t at = h.type == 4 ? x * 2 : x;
                    const int g = sample(at);

                    to[0] = to[1] = to[2] = eight(g);
                    to[3] = h.type == 4 ? eight(sample(at + 1)) : g == clear[0] ? 0 : 255;
                }
                else {
                    const std::size_t at = x * (h.type == 6 ? 4 : 3);
                    const int c[3] = { sample(at), sample(at + 1), sample(at + 2) };

                    for(std::size_t k = 0; k < 3; k++) to[k] = eight(c[k]);
                    to[3] = h.type == 6 ? eight(sample(at + 3)) : c[0] == clear[0] && c[1] == clear[1] && c[2] == clear[2] ? 0 : 255;
                }
            }

            above = row;
            row += bytes;
        }
    }

    return out;
}

picture smaller(const picture& p, std::size_t width, std::size_t height) {
    if(width >= p.width && height >= p.height) return p;

    picture out;

    out.width = std::min(p.width, std::max<std::size_t>(width, 1));
    out.height = std::min(p.height, std::max<std::size_t>(height, 1));
    out.rgba.resize(out.width * out.height * 4);

    for(std::size_t y = 0; y < out.height; y++) {
        const std::size_t top = y * p.height / out.height, bottom = (y + 1) * p.height / out.height;

        for(std::size_t x = 0; x < out.width; x++) {
            const std::size_t left = x * p.width / out.width, right = (x + 1) * p.width / out.width;

            // Each as much as there is of it, or what is not to be seen would
            // darken what is beside it.
            std::uint64_t sum[3] = {}, there = 0;

            for(std::size_t v = top; v < bottom; v++) {
                const std::uint8_t* at = &p.rgba[(v * p.width + left) * 4];

                for(std::size_t u = left; u < right; u++, at += 4) {
                    for(std::size_t k = 0; k < 3; k++) sum[k] += std::uint64_t(at[k]) * at[3];
                    there += at[3];
                }
            }

            const std::uint64_t n = (bottom - top) * (right - left);
            std::uint8_t* const to = &out.rgba[(y * out.width + x) * 4];

            for(std::size_t k = 0; k < 3; k++) to[k] = there ? std::uint8_t((sum[k] + there / 2) / there) : 0;
            to[3] = std::uint8_t((there + n / 2) / n);
        }
    }

    return out;
}

}
}
}
