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

// What a page is written in, against html5lib-tests, and making it UTF-8.

#include <jlib/util/encoding.hh>
#include <jlib/util/utf8.hh>

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace encoding = jlib::util::encoding;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

static void one_file(const std::string& name, int& ran) {
    const char* const src = std::getenv("srcdir");
    std::ifstream in(std::string(src ? src : "../../tests") + "/html5lib/encoding/" + name, std::ios::binary);

    std::ostringstream o;
    o << in.rdbuf();

    const std::string all = "\n" + o.str() + "\n";

    int good = 0, here = 0;

    for(std::size_t at = 0; (at = all.find("\n#data\n", at)) != std::string::npos; ) {
        at += 7;

        const std::size_t end = all.find("\n#encoding\n", at);
        const std::size_t line = all.find('\n', end + 11);

        const std::string page = all.substr(at, end - at);
        const std::string want = encoding::named(all.substr(end + 11, line - end - 11));

        // It gives what a browser in the west falls back to, where there is
        // nothing to go by.
        std::string have = encoding::declared(page);
        if(have.empty()) have = "windows-1252";

        here++;

        if(have == want) good++;
        else std::cout << "  .. want " << want << ", got " << have << " for\n" << page.substr(0, 200) << "\n";

        at = line - 1;
    }

    ok(name, here > 0 && good == here, std::to_string(good) + "/" + std::to_string(here));
    ran += here;
}

static void what_it_is_in() {
    std::cout << "\nwhat it is in:\n";

    int ran = 0;

    for(const char* const f : { "tests1.dat", "tests2.dat", "test-yahoo-jp.dat" }) one_file(f, ran);

    ok("all of them were run", ran == 82, std::to_string(ran));

    ok("latin1 is not what it says", encoding::named(" Latin1 ") == "windows-1252");
    ok("and what is not a name is none", encoding::named("latin") == "" && encoding::named("") == "");

    const std::string says = "<meta charset=koi8-r>";

    ok("a mark comes first", encoding::of_page("\xef\xbb\xbf" + says, "big5") == "UTF-8");
    ok("then what it was sent as", encoding::of_page(says, "Big5") == "Big5");
    ok("unless that is nothing", encoding::of_page(says, "x-nope") == "KOI8-R");
    ok("then whether it could be UTF-8", encoding::of_page("caf\xc3\xa9") == "UTF-8" &&
       encoding::of_page("caf\xe9") == "windows-1252");
}

static void making_it_utf8() {
    std::cout << "\nmaking it UTF-8:\n";

    const auto is = [](const std::string& name, const std::string& in, const std::string& want) {
        const std::string got = encoding::to_utf8(in, name);
        ok(name, got == want, got);
    };

    is("windows-1252", "\x93" "caf\xe9\x94 \x80", "“café” €");
    is("ISO-8859-2", "\xb1\xe6\xea", "ąćę");
    is("KOI8-R", "\xf0\xd2\xc9\xd7\xc5\xd4", "Привет");
    is("windows-1251", "\xcf\xf0\xe8\xe2\xe5\xf2", "Привет");
    is("Shift_JIS", "\x93\xfa\x96{\x8c\xea \x87\x40", "日本語 ①");
    is("EUC-JP", "\xc6\xfc\xcb\xdc\xb8\xec", "日本語");
    is("ISO-2022-JP", "\x1b$BF|K\\8l\x1b(B.", "日本語.");
    is("GBK", "\xc4\xe3\xba\xc3 \x80", "你好 €");
    is("gb18030", "\xc4\xe3\xba\xc3\x81\x30\x81\x30", "你好\xc2\x80");
    is("Big5", "\xa7\x41\xa6\x6e", "你好");
    is("EUC-KR", "\xb0\xa1\xb3\xaa\x8c\x63", "가나똠");
    is("UTF-16LE", std::string("\xff\xfe\x60\x4f=\xd8\xa9\xdc", 8), "你💩");
    is("UTF-16BE", std::string("\0a\0b", 4), "ab");
    is("UTF-8", "\xef\xbb\xbf" "a\xff" "b", "a\xef\xbf\xbd" "b");

    ok("half a character is one that is not", encoding::to_utf8("\xc4", "GBK") == "\xef\xbf\xbd");
    ok("and what follows a bad one is not lost", encoding::to_utf8("\xff" "abc", "EUC-JP") == "\xef\xbf\xbd" "abc");
    ok("one nobody has heard of is all but its ASCII",
       encoding::to_utf8("a\xe9" "b", "x-nope") == "a\xef\xbf\xbd" "b");

    std::string every, bad;
    for(int i = 0; i < 256; i++) every += std::string(1, char(i)) + char(255 - i) + char(i * 7);

    // By each of the standard's names, with this machine's iconv.
    for(const char* const name : { "UTF-8", "IBM866", "ISO-8859-2", "ISO-8859-3", "ISO-8859-4", "ISO-8859-5",
                                   "ISO-8859-6", "ISO-8859-7", "ISO-8859-8", "ISO-8859-8-I", "ISO-8859-10",
                                   "ISO-8859-13", "ISO-8859-14", "ISO-8859-15", "ISO-8859-16", "KOI8-R", "KOI8-U",
                                   "macintosh", "windows-874", "windows-1250", "windows-1251", "windows-1252",
                                   "windows-1253", "windows-1254", "windows-1255", "windows-1256", "windows-1257",
                                   "windows-1258", "x-mac-cyrillic", "GBK", "gb18030", "Big5", "EUC-JP",
                                   "ISO-2022-JP", "Shift_JIS", "EUC-KR", "UTF-16BE", "UTF-16LE" }) {
        if(!jlib::util::utf8_valid(encoding::to_utf8(every, name))) bad += std::string(name) + " not UTF-8, ";

        // An e with an accent, or whatever has its place, is something.
        const std::string one = encoding::to_utf8("\xc0\xe1\xc0\xe1", name);
        if(std::string(name) != "UTF-8" && std::string(name) != "ISO-2022-JP" && one.find("\xef\xbf\xbd") == 0 &&
           one.size() == 12 && std::string(name).compare(0, 10, "ISO-8859-8") != 0)
            bad += std::string(name) + " cannot be read, ";
    }

    ok("every encoding there is can be read here", bad.empty(), bad);
}

int main() {
    std::cout << std::unitbuf;

    what_it_is_in();
    making_it_utf8();

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    return failures ? 1 : 0;
}
