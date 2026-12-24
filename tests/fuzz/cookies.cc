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

// Any bytes at all as cookies (#398).
//
// What a site says is told back to it in a header, so nothing may be in it that
// would end one, and what is for one site is told to no other.

#include "check.hh"

#include <jlib/net/cookies.hh>

#include <cstddef>
#include <cstdint>
#include <string>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                      std::size_t size)
{
    if(size > 4096) return 0;

    const std::string in(reinterpret_cast<const char*>(data), size);

    jlib::net::cookies jar;

    // A line of it is a cookie.
    for(std::size_t at = 0; at < in.size(); ) {
        const std::size_t end = std::min(in.size(), in.find('\n', at));

        jlib::util::http::fields f;
        f.add("Set-Cookie", in.substr(at, end - at));
        jar.take(at % 2 ? "http://www.example.co.uk/a/b" : "https://www.example.co.uk/a/b", f, 1800000000);
        at = end + 1;
    }

    const std::string all = jar.give("https://www.example.co.uk/a/b/c", {}, 1800000000);

    for(const char c : all) JLIB_FUZZ_CHECK(((unsigned char)c >= 0x20 || c == '\t') && c != 0x7F, in);

    JLIB_FUZZ_CHECK(jar.give("https://other.co.uk/a/b/c", {}, 1800000000).empty(), in);
    JLIB_FUZZ_CHECK(jar.give("https://co.uk/a/b/c", {}, 1800000000).empty(), in);

    std::time_t t;
    jlib::net::cookies::date(in, t);
    jlib::net::cookies::site(in);

    return 0;
}
