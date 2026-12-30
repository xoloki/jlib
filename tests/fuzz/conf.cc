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

// A configuration, as jhttpd has one.

#include "check.hh"

#include <jlib/util/conf.hh>
#include <algorithm>
#include <vector>

#include <cstddef>
#include <cstdint>
#include <string>

namespace conf = jlib::util::conf;

static void lines(const std::vector<conf::directive>& all, std::size_t most, const std::string& in)
{
    for(const conf::directive& d : all) {
        JLIB_FUZZ_CHECK(!d.name.empty() && d.line >= 1 && d.line <= most, in);
        JLIB_FUZZ_CHECK(d.blocked || d.block.empty(), in);
        lines(d.block, most, in);
    }
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    if(size > 4096) return 0;

    const std::string in(reinterpret_cast<const char*>(data), size);

    const std::size_t most = std::size_t(std::count(in.begin(), in.end(), '\n')) + 1;

    try { lines(conf::parse(in), most, in); }
    catch(const conf::error& e) { JLIB_FUZZ_CHECK(e.line() <= most, in); }

    return 0;
}
