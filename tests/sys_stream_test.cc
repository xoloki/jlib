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

/**
 * Reading streams that have failed, and the temporary files sys::run() reads
 * its output back from.
 */

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include <jlib/sys/sys.hh>
#include <jlib/sys/tfstream.hh>

namespace sys = jlib::sys;

static int failures = 0;

static void ok(const std::string& what, bool good) {
    if(!good) {
        std::cerr << "sys_stream_test: " << what << "\n";
        ++failures;
    }
}

template<class F>
static bool refuses(F f) {
    try {
        f();
    }
    catch(sys::io_exception&) {
        return true;
    }

    return false;
}

int main() {
    // What is being tested for is a loop that never ends.
    alarm(60);

    std::string s;
    char c[8];

    ok("a file that did not open is not refused", refuses([&] {
        std::ifstream in("/nonexistent/sys_stream_test");
        sys::getstring(in, s);
    }));
    ok("nor into a buffer", refuses([&] {
        std::ifstream in("/nonexistent/sys_stream_test");
        sys::read(in, c, sizeof(c));
    }));
    ok("a stream that failed earlier is not refused", refuses([&] {
        std::istringstream in("abc");
        in.setstate(std::ios::failbit);
        sys::getstring(in, s);
    }));

    // Reaching the end is not a failure.
    const std::string text(5000, 'x');
    std::istringstream in(text);

    sys::getstring(in, s, 10);
    ok("a counted read", s == text.substr(0, 10));
    sys::getstring(in, s);
    ok("the rest", s == text.substr(10));
    sys::getstring(in, s);
    ok("and nothing after the end", s.empty());

    std::istringstream brief("abc");
    sys::getstring(brief, s, 100);
    ok("a count past the end", s == "abc");

    // A umask that takes the owner's bits from new files.
    const mode_t mask = umask(0677);
    std::string out, err;

    try {
        const int status = sys::run({ "echo", "hi" }, out, err);
        ok("run() under a tight umask", status == 0 && out == "hi\n");
    }
    catch(std::exception& e) {
        ok(std::string("run() under a tight umask: ") + e.what(), false);
    }

    umask(mask);

    // The names do not come from rand(), which a program may not have seeded.
    std::string first, second;
    std::srand(1);
    {
        sys::tfstream f;
        first = f.get_path();
    }
    std::srand(1);
    {
        sys::tfstream f;
        second = f.get_path();
    }
    ok("the same seed gave the same name", first != second);

    const char* tmp = std::getenv("TMPDIR");
    const std::string was_tmp = tmp ? tmp : "";

    setenv("TMPDIR", "/nonexistent/sys_stream_test", 1);

    std::string why;
    try {
        sys::tfstream f;
    }
    catch(sys::tfstream::exception& e) {
        why = e.what();
    }
    ok("a missing TMPDIR is not named as the reason: " + why,
       why.find(std::strerror(ENOENT)) != std::string::npos);

    if(tmp)
        setenv("TMPDIR", was_tmp.c_str(), 1);
    else
        unsetenv("TMPDIR");

    // With no descriptor to be had, the file cannot be opened.
    rlimit was = {};
    getrlimit(RLIMIT_NOFILE, &was);
    rlimit none = was;
    none.rlim_cur = 3;

    bool refused = false;

    if(!setrlimit(RLIMIT_NOFILE, &none)) {
        try {
            sys::tfstream f;
        }
        catch(sys::tfstream::exception&) {
            refused = true;
        }

        setrlimit(RLIMIT_NOFILE, &was);
        ok("a tfstream that could not open did not say so", refused);
    }

    return failures ? 1 : 0;
}
