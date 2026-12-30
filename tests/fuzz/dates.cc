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

// A date that somebody else wrote, in the four ways that there are.

#include "check.hh"

#include <jlib/util/dates.hh>

#include <cstddef>
#include <cstdint>
#include <string>

namespace dates = jlib::util::dates;

/** One that is read is written, and is the same one then. */
static void again(const std::optional<dates::instant>& t, const std::string& in)
{
    if(!t) return;

    const std::string s = dates::http(*t);
    JLIB_FUZZ_CHECK(s.size() == 29, in);

    const dates::civil c = dates::utc(*t);
    if(dates::when(c) != t) return;          // before the year 0, or after 9999

    JLIB_FUZZ_CHECK(dates::from_http(s) == t && dates::from_mail(s) == t, in);

    // To a cookie the year 97 is 1997, and there is none before 1601.
    if(c.year > 1600) JLIB_FUZZ_CHECK(dates::from_cookie(s) == t, in);
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    if(size > 1024) return 0;

    const std::string in(reinterpret_cast<const char*>(data), size);

    again(dates::from_http(in), in);
    again(dates::from_mail(in), in);
    again(dates::from_cookie(in), in);

    if(const auto c = dates::from_imap(in)) {
        JLIB_FUZZ_CHECK(dates::when(*c).has_value(), in);
        again(dates::when(*c), in);
    }

    return 0;
}
