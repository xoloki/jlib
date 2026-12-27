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

// What deflate packs, our inflate and the system's gzip both have to unpack.

#include <jlib/util/deflate.hh>
#include <jlib/util/inflate.hh>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <string>

#include <unistd.h>

using namespace jlib::util;

static int failures = 0;

static void ok(const std::string& what, bool good) {
    if(good) return;

    std::cerr << "FAIL " << what << std::endl;
    failures++;
}

static std::string gunzip(const std::string& packed) {
    char name[] = "deflate-test-XXXXXX";
    const int fd = ::mkstemp(name);

    if(fd < 0) return "no temporary file";

    ::close(fd);
    std::ofstream(name, std::ios::binary) << packed;

    std::string out;
    FILE* p = ::popen(("gzip -dc < " + std::string(name)).c_str(), "r");

    if(p) {
        char block[4096];
        std::size_t n;

        while((n = std::fread(block, 1, sizeof block, p)) > 0) out.append(block, n);

        if(::pclose(p) != 0) out = "gzip refused it";
    }

    ::unlink(name);

    return out;
}

static std::size_t round_trip(const std::string& what, const std::string& in) {
    const std::string packed = deflate::gzip(in);

    try {
        ok(what + ": inflate", inflate::gzip(packed, in.size()) == in);
    } catch(const std::exception& e) {
        ok(what + ": " + e.what(), false);
    }

    ok(what + ": gzip", gunzip(packed) == in);

    return packed.size();
}

int main() {
    std::mt19937 random(1);

    std::string noise(200000, 0);
    for(char& c : noise) c = static_cast<char>(random());

    std::string page;
    for(int i = 0; i < 3000; i++) page += "<li><a href=\"/item/" + std::to_string(i) + "\">item</a></li>\n";

    // a repeat from exactly as far back as may be said, and one from further
    // Seven bits each, so that packing them is not already longer than they are.
    std::string low = noise;
    for(char& c : low) c &= 127;

    const std::string edge = low.substr(0, 32768) + low.substr(0, 1000);
    const std::string beyond = low.substr(0, 32769) + low.substr(0, 1000);

    round_trip("nothing", "");
    round_trip("one byte", "a");
    round_trip("two bytes", "ab");
    round_trip("every byte", noise.substr(0, 700));
    ok("one long run is small", round_trip("one long run", std::string(100000, 'x')) < 1000);
    ok("a page shrinks", round_trip("a page", page) < page.size() / 3);
    ok("noise grows very little", round_trip("noise", noise) <= noise.size() + 18 + 5 * 4);
    ok("a repeat at the window's edge is used", round_trip("edge", edge) < edge.size() - 500);
    round_trip("beyond the window", beyond);
    round_trip("noise then page", noise.substr(0, 70000) + page);

    // every length of repeat, and lengths that end where the input does
    for(int n = 1; n < 600; n++) round_trip("a run of " + std::to_string(n), std::string(n, 'y'));

    return failures ? 1 : 0;
}
