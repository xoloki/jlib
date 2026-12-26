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

// PNG against libpng, JPEG against libjpeg, WebP against libwebp, and all of them
// against what somebody might make on purpose. tests/image/README.md says where the pictures are from.

#include <jlib/util/image.hh>
#include <jlib/util/inflate.hh>

#include <openssl/evp.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <string>

namespace image = jlib::util::image;
namespace inflate = jlib::util::inflate;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

static std::string slurp(const std::string& name) {
    const char* const src = std::getenv("srcdir");
    std::ifstream in(std::string(src ? src : "../../tests") + "/image/" + name, std::ios::binary);

    return { std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>() };
}

static std::string sha256(const void* p, std::size_t n) {
    unsigned char out[EVP_MAX_MD_SIZE];
    unsigned int length = 0;
    EVP_Digest(p, n, out, &length, EVP_sha256(), nullptr);

    std::string s;
    char two[3];
    for(unsigned int i = 0; i < length; i++) { std::snprintf(two, sizeof two, "%02x", out[i]); s += two; }

    return s;
}

template<typename F> static std::string error_of(F f) {
    try { f(); }
    catch(std::exception& e) { return e.what(); }

    return "";
}

static std::string of_hex(const std::string& s) {
    std::string out;
    for(std::size_t i = 0; i + 1 < s.size(); i += 2) out += char(std::stoi(s.substr(i, 2), nullptr, 16));
    return out;
}

// ---------------------------------------------------------------------------

static void inflating() {
    std::cout << "\ninflating:\n";

    ok("as it is", inflate::raw(of_hex("010500faff68656c6c6f"), 5) == "hello");
    ok("by the fixed codes", inflate::raw(of_hex("cb48cdc9c90700"), 5) == "hello");
    ok("a run, which is a copy of itself", inflate::raw(of_hex("4b4c1c05c40200"), 300) == std::string(300, 'a'));

    std::string letters;
    for(int i = 0; i < 400; i++) letters += char(i * i % 251 % 17 + 65);
    ok("by codes of its own", inflate::raw(of_hex("cd8fc97104310c036323c54b12cffc93f14c791feb0cfc45a11a68403eb35767f6da73585876525c65d6226782018bd547cc0e68b9925aad94994272086164097643243aa9e8d76fcb65704f58973a6cfba80bcea058ef1749bb0d2ba2f02bf86db88e6f8ba6bb20dd81aff48374d43c4488e6fc190527ac19c955f6dcf2523866727a85bd4876aad7e306e57ec4fe9a22fc47f51f"), 400) == letters);

    ok("with its checksum", inflate::zlib(of_hex("789ccb48cdc9c90700062c0215"), 5) == "hello" && inflate::adler32("hello") == 0x062c0215);

    std::size_t used = 0;
    inflate::raw(of_hex("cb48cdc9c90700ffff"), 5, &used);
    ok("and says how much of it that was", used == 7, std::to_string(used));

    const auto no = [](const std::string& hex, std::size_t most = 1000) {
        return !error_of([&] { inflate::raw(of_hex(hex), most); }).empty();
    };

    ok("no more than it may be, by a copy either", no("4b4c1c05c40200", 299) && no("cb48cdc9c90700", 4) && no("010500faff68656c6c6f", 4));
    ok("what ends too soon", no("") && no("cb48cdc9") && no("010500faff6865") && no("01") && no("05"));
    ok("what is not what it says", no("010500fbff68656c6c6f") && no("07") && no("ff"));
    ok("a copy of what is before the beginning", no("030200"));
    ok("a checksum of something else", !error_of([] { inflate::zlib(of_hex("789ccb48cdc9c90700062c0216"), 5); }).empty() &&
       !error_of([] { inflate::zlib(of_hex("789ccb48cdc9c90700062c02"), 5); }).empty() &&
       !error_of([] { inflate::zlib(of_hex("789dcb48cdc9c90700062c0215"), 5); }).empty() &&
       !error_of([] { inflate::zlib("", 5); }).empty());

    // RFC 1952: as it is, and then with everything in its header that there can be.
    const std::string hello = of_hex("1f8b08000000000002ffcb48cdc9c957c8402701e3513d8d17000000"),
        full = of_hex("1f8b081e00000000000303006100636e006300b1034bccc951c84f53c82c0100727cdabf09000000");

    ok("by gzip", inflate::gzip(hello, 23) == "hello hello hello hello" && inflate::gzip(full, 9) == "all of it" && inflate::crc32("123456789") == 0xCBF43926);
    ok("several of them, and what is after the last", inflate::gzip(hello + full + hello, 55) == "hello hello hello helloall of ithello hello hello hello" &&
       inflate::gzip(hello + std::string(9, '\0'), 23).size() == 23 && inflate::gzip(hello + "\x1f", 23).size() == 23);

    const auto why = [](const std::string& s, std::size_t most = 1000) { return error_of([&] { inflate::gzip(s, most); }); };
    const auto with = [](std::string s, std::size_t at, char c) { s[at] = c; return s; };

    ok("and no more than there may be, of all of them together", why(hello, 22).find("more of it") != std::string::npos &&
       why(hello + full + hello, 54).find("more of it") != std::string::npos && why(hello + hello, 45).find("more of it") != std::string::npos);

    // The second is a copy from one before its own beginning, which is of the first.
    const std::string back = of_hex("1f8b0800000000000003") + of_hex("030200") + std::string(8, '\0');
    ok("one of them has nothing of the one before", why(back).find("before the beginning") != std::string::npos &&
       why(hello + back).find("before the beginning") != std::string::npos, why(hello + back));

    ok("what is not gzip", why(with(hello, 0, 'x')).find("not gzip") != std::string::npos && why(with(hello, 2, 7)).find("not gzip") != std::string::npos &&
       why(with(hello, 3, 32)).find("nobody") != std::string::npos);
    ok("a header that says it is longer than all of it", why(of_hex("1f8b0804000000000003ffff") + hello).find("too soon") != std::string::npos);
    ok("what is after it being of something else", why(with(hello, hello.size() - 5, 1)).find("checksum") != std::string::npos &&
       why(with(hello, hello.size() - 1, 1)).find("length") != std::string::npos && why(with(full, 19, 1)).find("checksum") != std::string::npos);

    int short_of_it = 0;
    for(const std::string& s : { hello, full }) for(std::size_t n = 0; n < s.size(); n++) short_of_it += why(s.substr(0, n)).empty();
    ok("nor any that ends too soon", short_of_it == 0, std::to_string(short_of_it));
}

/** Each of those in a directory against its answers. */
static void against(const std::string& kind, const std::string& whose, int expected, int broken) {
    std::istringstream answers(slurp(kind + "/answers"));
    std::string name, size, sum;
    int all = 0, good = 0, refused = 0;

    while(answers >> name >> size) {
        if(size != "refused") answers >> sum;
        all++;

        const std::string bytes = slurp(kind + "/" + name);
        std::string got = "refused", hash;

        try {
            const image::picture p = image::decode(bytes);
            got = std::to_string(p.width) + "x" + std::to_string(p.height);
            hash = sha256(p.rgba.data(), p.rgba.size()).substr(0, 32);
        }
        catch(image::error&) { refused++; }

        if(got == size && (got == "refused" || hash == sum)) good++;
        else std::cout << "  .. " << name << ": want " << size << ", got " << got << "\n";
    }

    ok("each is what " + whose + " says, to the bit", good == all && all == expected, std::to_string(good) + "/" + std::to_string(all));
    if(broken) ok("and those that are broken are errors", refused == broken, std::to_string(refused));
}

static void png() {
    std::cout << "\nPNG, by PngSuite:\n";

    against("png", "libpng", 175, 14);
}

/** How many rows of one there are, if the rest is not to be seen and what there is is as in the other. */
static int rows_of(const image::picture& p, const image::picture& whole, bool lossy) {
    if(p.width != whole.width || p.height != whole.height || p.rgba.size() != whole.rgba.size()) return -1;

    const std::size_t wide = p.width * 4;
    std::size_t rows = p.height;

    while(rows && std::all_of(&p.rgba[(rows - 1) * wide], &p.rgba[(rows - 1) * wide] + wide, [](std::uint8_t v) { return v == 0; })) rows--;

    // The last of them may yet have been smoothed into the next.
    const std::size_t sure = rows == p.height || !lossy ? rows : rows > 8 ? rows - 8 : 0;

    return std::equal(p.rgba.begin(), p.rgba.begin() + std::ptrdiff_t(sure * wide), whole.rgba.begin()) ? int(rows) : -1;
}

static void webp() {
    std::cout << "\nWebP, by libwebp:\n";

    against("webp", "libwebp", 78, 0);

    // As much as there is, and the rest not to be seen.
    // The last of these has its coefficients in eight parts.
    for(const char* const k : { "photo", "exact", "photo-clear", "lossy-567" }) {
        const std::string whole = slurp(std::string("webp/") + k + ".webp");
        const image::picture p = image::webp(whole);

        int most = 0, before = 0;
        bool good = true;

        for(std::size_t n = 0; n < whole.size(); n++) {
            image::picture part;

            try { part = image::webp(whole.substr(0, n)); }
            catch(image::error&) {
                good = good && !before;
                continue;
            }

            const int rows = rows_of(part, p, k != std::string("exact"));

            good = good && rows >= before;
            before = rows;
            most += rows > 0 && std::size_t(rows) < p.height;
        }

        ok(std::string("one that ends too soon has the rows there are of it, ") + k, good && most > 20, std::to_string(most) + " lengths, " + std::to_string(before));
    }

    const std::string photo = slurp("webp/photo.webp");
    ok("what is after the end of it is not looked at", image::webp(photo + "more").rgba == image::webp(photo).rgba);

    const auto with = [](std::string s, std::size_t at, const std::string& in) { return s.replace(at, in.size(), in); };

    const std::size_t less = photo.size() - 200;
    ok("nor what is after the end that it says it has", image::webp(with(photo, 4, { char(less), char(less >> 8) })).rgba == image::webp(photo.substr(0, less + 8)).rgba);

    // In how large it says it is: at 26 in a lossy one, and in the first bits of the other.
    std::string big = photo;
    big.replace(26, 4, "\xff\x3f\xff\x3f");
    std::string exact = slurp("webp/exact.webp");
    exact.replace(21, 4, "\xff\xff\xff\x0f");
    std::string canvas = slurp("webp/moves.webp");
    canvas.replace(24, 6, "\xff\xff\xff\xff\xff\xff");

    const auto why = [](const std::string& s) { return error_of([&] { image::webp(s); }); };

    ok("a small file that says it is a large picture", why(big).find("larger") != std::string::npos && why(exact).find("larger") != std::string::npos &&
       why(canvas).find("larger") != std::string::npos, why(big) + ", " + why(exact) + ", " + why(canvas));

    std::string other = slurp("webp/photo-clear.webp"), outside = slurp("webp/moves.webp");
    other[24] = char(other[24] + 1);
    const std::size_t frame = outside.find("ANMF");
    const std::string wrong = with(outside, frame + 14, std::string(1, char(19)));

    outside[frame + 8] = 24;                // 48 across, with 21 of 67 to go
    ok("one that is two sizes, or outside of itself", why(other).find("two sizes") != std::string::npos && why(outside).find("outside") != std::string::npos &&
       why(wrong).find("two sizes") != std::string::npos, why(other) + ", " + why(outside) + ", " + why(wrong));

    // Its header is of sixteen bytes, and here it is of thirteen.
    ok("one that moves and hardly begins", why(with(outside, frame + 4, "\x0d")).find("too soon") != std::string::npos);

    // 9.1: what kind of frame, which of four versions, and whether it is to be seen; and no width.
    const char tag = photo[20];
    ok("a lossy one that is not one", why(with(photo, 20, { char(tag | 1) })).find("header") != std::string::npos && why(with(photo, 20, { char(tag | 8) })).find("header") != std::string::npos &&
       why(with(photo, 20, { char(tag & ~16) })).find("header") != std::string::npos && why(with(photo, 26, std::string(2, '\0'))).find("no size") != std::string::npos);

    // How much there is of each pixel, which is by itself: 38 is where that is.
    const std::string clear = slurp("webp/photo-clear.webp");
    const auto hardly = [&clear](char how) {
        const std::size_t n = (unsigned char)clear[34] | std::size_t((unsigned char)clear[35]) << 8;
        std::string s = clear;
        s.replace(34, 4 + n, std::string("\x0c\0\0\0", 4) + how + clear.substr(39, 11));
        return n % 2 ? s.erase(50, 1) : s;
    };
    ok("less of how much there is than there is of it", why(hardly(0)).find("less of its transparency") != std::string::npos &&
       why(hardly(1)).find("less of its transparency") != std::string::npos && why(hardly(2)).find("not one") != std::string::npos, why(hardly(0)) + ", " + why(hardly(1)));
}

/** Bits, from the lowest, for a lossless WebP that nobody would write. */
struct packed {
    std::string bytes;
    int have = 0;

    packed& put(int n, unsigned int v) {
        for(int i = 0; i < n; i++, have++) {
            if(have % 8 == 0) bytes += '\0';
            bytes.back() = char((unsigned char)bytes.back() | (v >> i & 1) << (have % 8));
        }
        return *this;
    }

    /** Of so many pixels, and nothing done to it before. */
    static packed of(unsigned int width, unsigned int height) { return packed().put(8, 0x2F).put(14, width - 1).put(14, height - 1).put(4, 0); }

    /** A code of one symbol, that takes no bits. */
    packed& one(unsigned int symbol) { return put(3, 5).put(8, symbol); }

    /** How long the codes of the codes are, and then how long each of two and more are by them. */
    packed& code(std::initializer_list<int> lengths) {
        put(1, 0).put(4, unsigned(lengths.size()) - 4);
        for(const int l : lengths) put(3, unsigned(l));
        return *this;
    }

    std::string file() const {
        const auto four_of = [](std::size_t n) { return std::string({ char(n), char(n >> 8), char(n >> 16), char(n >> 24) }); };
        const std::string s = "WEBPVP8L" + four_of(bytes.size()) + bytes + std::string(bytes.size() % 2, '\0');

        return "RIFF" + four_of(s.size()) + s;
    }
};

static void lossless_on_purpose() {
    std::cout << "\na lossless WebP that is made on purpose:\n";

    const auto why = [](const packed& p) { return error_of([&] { image::webp(p.file()); }); };
    const auto has = [&why](const packed& p, const char* what) { return why(p).find(what) != std::string::npos; };

    // No transforms, no cache, one group: and in that green, red, blue, how much, and how far.
    const auto plain = [](unsigned int w = 4, unsigned int h = 4) { return packed::of(w, h).put(3, 0); };

    const image::picture p = image::webp(plain().one(7).one(1).one(9).one(255).one(0).file());
    ok("one that is made here is one, of sixteen pixels in no bits", p.width == 4 && p.height == 4 && p.rgba.size() == 64 && p.rgba[60] == 1 &&
       p.rgba[61] == 7 && p.rgba[62] == 9 && p.rgba[63] == 255);

    // CVE-2023-4863 was of these: codes that are not whole, in a table that was
    // as large as whole ones need. Three of one bit; one of two; and none.
    ok("codes with more in them than there is room for", has(plain().code({ 0, 0, 1, 1, 1 }), "room for"));
    ok("codes that are not all there", has(plain().code({ 0, 0, 2, 1, 0 }), "not all there") && has(plain().code({ 0, 0, 7, 7, 7 }), "not all there"));
    ok("codes with nothing in them", has(plain().code({ 0, 0, 0, 0, 0 }), "nothing in it"));

    // The same of the codes that the pixels are by: every length is one, or 15, or none.
    const auto all_of = [&plain](int length) {
        packed s = plain().code({ 0, 0, length == 0, length == 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, length == 15 });
        return s.put(1, 0);
    };
    ok("or the codes after those", has(all_of(1), "room for") && has(all_of(15), "not all there") && has(all_of(0), "nothing in it"),
       why(all_of(1)) + ", " + why(all_of(15)) + ", " + why(all_of(0)));

    // 16 is the last again, and eight if there is none: 42 times six of them,
    // and four. That is a code for red of all there are, and they are in order.
    packed again = plain(1, 1).one(7).code({ 0, 0, 0, 0, 0, 0, 0, 0, 1 }).put(1, 0);
    for(int i = 0; i < 42; i++) again.put(2, 3);
    again.put(2, 1).one(9).one(255).one(0).put(8, 0x80);
    ok("a run of the last that there was, of which there is none", image::webp(again.file()).rgba == std::vector<std::uint8_t>({ 1, 7, 9, 255 }), why(again));

    // By 18, which is as many as 138 at once, twice, and then once more.
    packed over = plain().code({ 0, 1, 0, 0 });
    over.put(1, 0).put(7, 127).put(7, 127).put(7, 127);
    ok("a run that goes past the end of them", has(over, "more in it than there may be"), why(over));
    ok("and more of them than there are", has(plain().code({ 0, 1, 0, 0 }).put(1, 1).put(3, 7).put(16, 65535), "more in it than there may be"));

    // A code of one symbol that there is not, as there are forty distances.
    ok("a distance that there is not", has(plain().one(7).one(1).one(9).one(255).one(40), "nothing in it"));

    ok("a cache of no size, or of too large a one", has(packed::of(4, 4).put(1, 0).put(1, 1).put(4, 0), "cache") && has(packed::of(4, 4).put(1, 0).put(1, 1).put(4, 12), "cache"));
    ok("the same done to it twice", has(packed::of(4, 4).put(1, 1).put(2, 2).put(1, 1).put(2, 2), "twice"));
    ok("a header of another kind", has(packed::of(4, 4).put(3, 0), "too soon") && has(packed().put(8, 0x2F).put(28, 0).put(1, 0).put(3, 1), "header"));

    // Green by one bit: 20, or a length. How long those codes are is by one bit
    // as well: one, or a run of nones.
    const auto copies = [&plain](unsigned int length, unsigned int far) {
        packed c = plain().code({ 0, 1, 0, 1 }).put(1, 0);
        const auto nones = [&c](unsigned int n) { c.put(1, 1).put(7, n - 11); };

        nones(20);
        c.put(1, 0);
        nones(138);
        nones(97 + length);
        c.put(1, 0);
        nones(23 - length);

        return c.one(1).one(9).one(255).one(far);
    };

    // Four, and then twelve of the one before each.
    const image::picture q = image::webp(copies(6, 1).put(4, 0).put(1, 1).put(2, 3).file());
    ok("a copy of what was before", q.rgba.size() == 64 && q.rgba[61] == 20 && q.rgba[63] == 255);
    ok("or of what is before the beginning", has(copies(0, 0).put(3, 0).put(1, 1), "before the beginning"));
    ok("or of more than there is room for", has(copies(6, 1).put(5, 0).put(1, 1).put(2, 3), "more of it than it says"));
}

static const char* const KINDS[] = { "444", "420", "422", "440", "411", "grey", "rgb", "worst", "optimized", "restarts", "restarts-blocks",
                                     "progressive", "progressive-444", "progressive-grey", "progressive-restarts", "ink" };

static void jpeg() {
    std::cout << "\nJPEG, by libjpeg:\n";

    int good = 0;
    std::string bad;

    for(const char* const k : KINDS) {
        try {
            const image::picture a = image::decode(slurp(std::string("jpeg/") + k + ".jpg"));
            const image::picture b = image::decode(slurp(std::string("jpeg/") + k + ".png"));

            int most = a.width == 67 && a.height == 45 && a.rgba.size() == b.rgba.size() ? 0 : 999;

            for(std::size_t i = 0; most != 999 && i < a.rgba.size(); i++) most = std::max(most, std::abs(int(a.rgba[i]) - int(b.rgba[i])));

            // The standard lets each be off by one before the colours are made
            // of them. Ink is by ImageMagick, which rounds in other places.
            if(most <= (std::string(k) == "ink" ? 3 : 2)) good++;
            else bad += std::string(k) + " by " + std::to_string(most) + ", ";
        }
        catch(std::exception& e) { bad += std::string(k) + " " + e.what() + ", "; }
    }

    ok("sixteen kinds are within two of what it says", good == 16, bad);

    // As a page has it that is still being fetched.
    for(const char* const k : { "420", "progressive", "restarts" }) {
        const std::string whole = slurp(std::string("jpeg/") + k + ".jpg");
        const image::picture a = image::jpeg(whole), b = image::jpeg(std::string_view(whole).substr(0, whole.size() * 2 / 3));

        std::size_t same = 0;
        for(std::size_t i = 0; i < a.rgba.size() / 4; i++) same += std::abs(int(a.rgba[i * 4]) - int(b.rgba[i * 4])) < 60;

        ok(std::string("one that ends too soon has what there is of it, ") + k, b.width == 67 && same > a.rgba.size() / 4 / 2,
           std::to_string(same) + " of " + std::to_string(a.rgba.size() / 4));
    }

    // Something wrong in the middle is wrong up to where it begins again.
    std::string hurt = slurp("jpeg/restarts.jpg");
    for(std::size_t i = hurt.size() / 2; i < hurt.size() / 2 + 6; i++) hurt[i] = char(0x55);

    const image::picture a = image::jpeg(slurp("jpeg/restarts.jpg")), b = image::jpeg(hurt);
    std::size_t rows = 0;
    for(std::size_t y = 0; y < a.height; y++) rows += std::equal(&a.rgba[y * 67 * 4], &a.rgba[y * 67 * 4] + 67 * 4, &b.rgba[y * 67 * 4]);
    ok("one that is damaged is good again after the next restart", rows >= 45 / 2 && rows < 45, std::to_string(rows) + " rows of 45");
}

static void which() {
    std::cout << "\nwhich it is:\n";

    std::string got;
    for(const std::string& s : { std::string("\x89PNG\r\n\x1a\n"), std::string("\xff\xd8\xff\xe0"), std::string("GIF89a"), std::string("RIFF\0\0\0\0WEBP", 12),
                                 std::string("\0\0\0\x20" "ftypavif", 12), std::string("<svg>"), std::string("<?xml?><svg>"), std::string("<html>"), std::string() })
        got += image::kind(s) + ",";

    ok("by how it begins", got == "png,jpeg,gif,webp,avif,svg,svg,,,", got);
    ok("and what is not read here says what it is", error_of([] { image::decode("GIF89a"); }).find("gif") != std::string::npos &&
       error_of([] { image::decode("<html>"); }).find("not a picture") != std::string::npos);
}

static void smaller() {
    std::cout << "\nsmaller:\n";

    image::picture p;
    p.width = 4;
    p.height = 2;
    p.rgba = { 0, 0, 0, 255, 100, 0, 0, 255, 10, 20, 30, 255, 200, 200, 200, 0,
               0, 0, 0, 255, 100, 0, 0, 255, 10, 20, 30, 255, 200, 200, 200, 0 };

    const image::picture s = image::smaller(p, 2, 1);

    ok("each out of all that it is in place of, and not of what is not to be seen", s.width == 2 && s.height == 1 &&
       s.rgba == std::vector<std::uint8_t>({ 50, 0, 0, 255, 10, 20, 30, 128 }));
    ok("and never larger", image::smaller(p, 100, 100).rgba == p.rgba && image::smaller(p, 0, 0).rgba.size() == 4);
}

static std::string number(unsigned long v, int bytes) {
    std::string s;
    while(bytes--) s += char(v >> (8 * bytes) & 255);
    return s;
}

/** A PNG with these chunks in it, of which what is packed is not packed. */
static std::string a_png(std::size_t width, std::size_t height, int depth, int type, const std::string& palette, const std::string& rows) {
    const auto chunk = [](const std::string& name, const std::string& in) {
        const std::string s = name + in;
        std::uint32_t c = 0xFFFFFFFF;

        for(const char x : s) {
            c ^= (unsigned char)x;
            for(int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ c >> 1 : c >> 1;
        }

        return number(in.size(), 4) + s + number(~c & 0xFFFFFFFF, 4);
    };

    const std::string size = { char(rows.size()), char(rows.size() >> 8) }, not_size = { char(~rows.size()), char(~rows.size() >> 8) };

    return "\x89PNG\r\n\x1a\n" + chunk("IHDR", number(width, 4) + number(height, 4) + char(depth) + char(type) + std::string(3, '\0')) +
        (palette.empty() ? "" : chunk("PLTE", palette)) + chunk("IDAT", "\x78\x01\x01" + size + not_size + rows + number(inflate::adler32(rows), 4)) +
        chunk("IEND", "");
}

static void on_purpose() {
    std::cout << "\nmade on purpose:\n";

    const std::string none(1, '\0');

    ok("a PNG that is made here is one", image::png(a_png(2, 1, 8, 0, "", none + "\x01\xff")).rgba ==
       std::vector<std::uint8_t>({ 1, 1, 1, 255, 255, 255, 255, 255 }));
    ok("a colour that is past the end of its palette", error_of([&] { image::png(a_png(1, 1, 8, 3, "abcdef", none + "\x02")); }).find("palette") != std::string::npos &&
       image::png(a_png(1, 1, 8, 3, "abcdef", none + "\x01")).rgba[0] == 'd');
    ok("less of it than it says, or more", error_of([&] { image::png(a_png(4, 2, 8, 0, "", none + "abcd")); }).find("less of it") != std::string::npos &&
       !error_of([&] { image::png(a_png(4, 1, 8, 0, "", none + "abcde")); }).empty());

    // A table that has three codes of one bit, of which there are two.
    const std::string good = slurp("jpeg/444.jpg");
    std::string full = good;
    full.insert(2, "\xff\xc4" + number(2 + 17 + 3, 2) + none + "\x03" + std::string(15, '\0') + "abc");
    ok("a table with more in it than there is room for", error_of([&] { image::jpeg(full); }).find("room for") != std::string::npos);

    // The same scan again and again: from its marker to the end of the picture.
    const std::size_t scan = good.find("\xff\xda"), end = good.rfind("\xff\xd9");
    std::string over = good.substr(0, end);
    for(int i = 0; i < 100; i++) over += good.substr(scan, end - scan);
    ok("more scans than anybody would make", error_of([&] { image::jpeg(over + "\xff\xd9"); }).find("scans") != std::string::npos);

    // Red, green and blue by their names, with nobody to say so.
    std::string named = slurp("jpeg/rgb.jpg");
    const std::size_t adobe = named.find("\xff\xee");
    named.erase(adobe, 2 + std::size_t((unsigned char)named[adobe + 2] << 8 | (unsigned char)named[adobe + 3]));
    ok("colours that say what they are by their names", image::jpeg(named).rgba == image::jpeg(slurp("jpeg/rgb.jpg")).rgba);

    // One that says it is enormous, in a few bytes.
    std::string big = slurp("jpeg/grey.jpg");
    const std::size_t at = big.find("\xff\xc0");
    big.replace(at + 5, 4, "\xff\xff\xff\xff");

    ok("a small file that says it is a large picture", error_of([&] { image::jpeg(big); }).find("larger") != std::string::npos &&
       error_of([] { image::png(slurp("png/basn2c08.png"), 1023); }).find("larger") != std::string::npos &&
       image::png(slurp("png/basn2c08.png"), 1024).width == 32);

    // Damaged in every way, and either a picture or an error comes of it.
    std::mt19937 random(398);
    int pictures = 0, errors = 0, wrong = 0;

    std::vector<std::string> all;
    for(const char* const k : KINDS) all.push_back(slurp(std::string("jpeg/") + k + ".jpg"));
    for(const char* const k : { "basi6a16", "basn3p04", "tbbn3p08", "f99n0g04", "oi9n2c16", "s39i3p04" }) all.push_back(slurp(std::string("png/") + k + ".png"));
    for(const char* const k : { "photo", "photo-clear", "exact", "exact-clear", "moves", "lossy-96", "lossy-582", "lossy-2428", "lossy-1603", "lossless-2",
                                "lossless-3", "lossless-16", "lossless-27", "lossless-51" }) all.push_back(slurp(std::string("webp/") + k + ".webp"));

    const auto start = std::chrono::steady_clock::now();

    for(int i = 0; i < 10000; i++) {
        std::string s = all[random() % all.size()];

        for(unsigned int n = 1 + random() % 8; n > 0 && !s.empty(); n--) {
            const std::size_t p = random() % s.size();

            switch(random() % 4) {
            case 0: s[p] = char(random()); break;
            case 1: s.erase(p, random() % 20); break;
            case 2: s.insert(p, s.substr(random() % s.size(), random() % 40)); break;
            case 3: s.resize(p + 1); break;
            }
        }

        try {
            const image::picture p = image::decode(s, 1 << 20);
            pictures++;
            wrong += p.rgba.size() != p.width * p.height * 4 || !p.width || !p.height;
        }
        catch(image::error&) { errors++; }
    }

    const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();

    ok("ten thousand that are damaged are each a picture or an error", wrong == 0 && pictures > 500 && errors > 500 && took < 60,
       std::to_string(pictures) + " and " + std::to_string(errors) + " in " + std::to_string(took));
}

int main() {
    std::cout << std::unitbuf;

    inflating();
    png();
    jpeg();
    webp();
    lossless_on_purpose();
    which();
    smaller();
    on_purpose();

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    return failures ? 1 : 0;
}
