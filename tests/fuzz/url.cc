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

// A URL, and a link in a page that somebody else wrote.

#include "check.hh"

#include <jlib/util/URL.hh>
#include <string_view>

#include <cstddef>
#include <cstdint>
#include <string>

using jlib::util::URL;

static bool plain(const std::string& s)
{
    for(const char c : s) if((unsigned char)c <= 0x20 || (unsigned char)c >= 0x7F) return false;
    return true;
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    if(size > 2048) return 0;

    const std::string in(reinterpret_cast<const char*>(data), size);

    try {
        const URL u(in);

        // Who is asked is one name, and nothing in it is another's.
        JLIB_FUZZ_CHECK(!u.relative() && u.get_host().find_first_of("/?#@\\ \r\n") == std::string::npos, in);

        const std::string s = u();
        JLIB_FUZZ_CHECK(plain(s), in);

        const URL again(s);
        JLIB_FUZZ_CHECK(again() == s && again.get_host() == u.get_host() && again.get_port() == u.get_port() && again.get_user() == u.get_user() && again.get_path() == u.get_path(), in);
    }
    catch(const URL::exception&) { JLIB_FUZZ_CHECK(!URL::valid(in), in); }

    // A link does not throw, and what comes of it goes where it says.
    const std::string to = URL::resolve("https://a.example/b/c?d#e", in);

    if(URL::valid(to)) {
        JLIB_FUZZ_CHECK(plain(to), in);
        JLIB_FUZZ_CHECK(URL::resolve("https://other.example/", to) == to, in);
    }

    URL::parse_qs(in);

    return 0;
}
