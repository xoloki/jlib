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

// The headers of a mail, and what is made of them (#606).

#include "check.hh"

#include <jlib/net/address.hh>
#include <jlib/util/Headers.hh>
#include <jlib/util/encoded_word.hh>
#include <jlib/util/utf8.hh>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

using jlib::util::Headers;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                      std::size_t size)
{
    if(size > 8192) return 0;

    const std::string in(reinterpret_cast<const char*>(data), size);
    const Headers h(in);

    JLIB_FUZZ_CHECK(h.length() <= in.size(), in);

    // Written out they are the same ones, and none has become two.
    const Headers again(h.str());
    JLIB_FUZZ_CHECK(again.size() == h.size(), in);

    auto o = again.begin();
    for(const Headers::field& f : h) {
        JLIB_FUZZ_CHECK(f.name == o->name && f.value() == o->value(), in);
        JLIB_FUZZ_CHECK(f.value().find_first_of(std::string("\r\n\0", 3)) == std::string::npos, in);
        JLIB_FUZZ_CHECK(jlib::util::utf8_valid(f.text()), in);
        ++o;

        // Those that it names are named by what came, and no name has made one.
        try {
            std::size_t signs = 0;
            for(const char c : f.value()) signs += c == '@';

            JLIB_FUZZ_CHECK(jlib::net::mailbox::parse_header(f.value(), jlib::net::lenient()).size() <= signs, in);
        }
        catch(jlib::net::address::exception&) {}

        // Whom it is to is what the grammar says, whatever their names are.
        std::vector<jlib::net::mailbox> plain;
        try { plain = jlib::net::mailbox::parse_list(f.value(), jlib::net::lenient()); }
        catch(jlib::net::address::exception&) { continue; }

        const auto named = jlib::net::mailbox::parse_header(f.value(), jlib::net::lenient());
        JLIB_FUZZ_CHECK(named.size() == plain.size(), in);
        for(std::size_t i = 0; i < plain.size(); i++) JLIB_FUZZ_CHECK(named[i].addr().str() == plain[i].addr().str(), in);
    }

    // What somebody writes comes back, and is one header whatever is in it.
    Headers mine;
    mine.set_text("Subject", in);
    const Headers read(mine.str());

    JLIB_FUZZ_CHECK(read.size() == 1, in);

    if(jlib::util::utf8_valid(in) && in.find_first_of(std::string("\r\n\t \0", 5)) == std::string::npos)
        JLIB_FUZZ_CHECK(read.text("Subject") == in, in);

    // As it is, it goes in if it is one line and not if it is more.
    try {
        Headers raw;
        raw.set("Subject", in);
        JLIB_FUZZ_CHECK(Headers(raw.str()).size() == 1, in);
    }
    catch(Headers::exception&) {
        JLIB_FUZZ_CHECK(in.find_first_of(std::string("\r\n\0", 3)) != std::string::npos, in);
    }

    return 0;
}
