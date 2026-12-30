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

// XML: what is read can be written, and is the same when it is read again.

#include "check.hh"

#include <jlib/util/xml.hh>

#include <cstddef>
#include <cstdint>
#include <string>

namespace xml = jlib::util::xml;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    if(size > 8192) return 0;

    const std::string in(reinterpret_cast<const char*>(data), size);

    std::string once;

    try { once = xml::to_string(xml::parse(in)); }
    catch(const xml::error& e) {
        JLIB_FUZZ_CHECK(e.what()[0] != 0, in);
        return 0;
    }

    try { JLIB_FUZZ_CHECK(xml::to_string(xml::parse(once)) == once, in); }
    catch(const xml::error&) { JLIB_FUZZ_CHECK(!"what was written can be read", in); }

    return 0;
}
