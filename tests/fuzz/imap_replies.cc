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

// What an IMAP server says, literals and all.

#include "check.hh"

#include <jlib/net/imap_response.hh>
#include <sstream>

#include <cstddef>
#include <cstdint>
#include <string>

namespace imap = jlib::net::imap;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    if(size > 8192) return 0;

    const std::string in(reinterpret_cast<const char*>(data), size);

    // Off the wire: as much of it as is one reply, with its literals, and no more.
    std::istringstream is(in);

    try {
        for(std::size_t at = 0; at < in.size(); ) {
            const std::string one = imap::read(is);

            JLIB_FUZZ_CHECK(!one.empty() && in.compare(at, one.size(), one) == 0, in);
            at += one.size();

            bool read = true;
            try { imap::response::parse(one); }
            catch(const imap::error&) { read = false; }

            JLIB_FUZZ_CHECK(imap::response::valid(one) == read, in);
        }
    }
    catch(const imap::error&) {}

    try { imap::response::parse(in); }
    catch(const imap::error&) {}

    std::size_t n = 0;
    if(imap::literal_size(in, n)) JLIB_FUZZ_CHECK(n <= 2147483647, in);

    return 0;
}
