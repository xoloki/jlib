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

// PNG against libpng, JPEG against libjpeg, and both against what somebody
// might make on purpose. tests/image/README.md says where the pictures are from.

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
}

static void png() {
    std::cout << "\nPNG, by PngSuite:\n";

    std::istringstream answers(slurp("png/answers"));
    std::string name, size, sum;
    int all = 0, good = 0, refused = 0;

    while(answers >> name >> size) {
        if(size != "refused") answers >> sum;
        all++;

        const std::string bytes = slurp("png/" + name);
        std::string got = "refused", hash;

        try {
            const image::picture p = image::png(bytes);
            got = std::to_string(p.width) + "x" + std::to_string(p.height);
            hash = sha256(p.rgba.data(), p.rgba.size()).substr(0, 32);
        }
        catch(image::error&) { refused++; }

        if(got == size && (got == "refused" || hash == sum)) good++;
        else std::cout << "  .. " << name << ": want " << size << ", got " << got << "\n";
    }

    ok("each is what libpng says, to the bit", good == all && all == 175, std::to_string(good) + "/" + std::to_string(all));
    ok("and those that are broken are errors", refused == 14, std::to_string(refused));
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

    const auto start = std::chrono::steady_clock::now();

    for(int i = 0; i < 6000; i++) {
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

    ok("six thousand that are damaged are each a picture or an error", wrong == 0 && pictures > 500 && errors > 500 && took < 60,
       std::to_string(pictures) + " and " + std::to_string(errors) + " in " + std::to_string(took));
}

int main() {
    std::cout << std::unitbuf;

    inflating();
    png();
    jpeg();
    which();
    smaller();
    on_purpose();

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    return failures ? 1 : 0;
}
