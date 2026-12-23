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

// Any bytes at all as a page in an encoding nobody has been told (#398).
//
// What is found is an encoding, what comes out is UTF-8, and it comes out:
// the converting is iconv's, and it is asked to go on after every error.

#include "check.hh"

#include <jlib/util/encoding.hh>
#include <jlib/util/encoding_labels.hh>
#include <jlib/util/utf8.hh>

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>

namespace encoding = jlib::util::encoding;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                      std::size_t size)
{
    if(size < 1 || size > 4096) return 0;

    const std::string in(reinterpret_cast<const char*>(data + 1), size - 1);

    const std::string found = encoding::of_page(in);

    JLIB_FUZZ_CHECK(encoding::named(found) == found, in);
    JLIB_FUZZ_CHECK(jlib::util::utf8_valid(encoding::to_utf8(in, found)), in);

    const std::string said = encoding::named(in);

    JLIB_FUZZ_CHECK(said.empty() || encoding::named(said) == said, in);

    // And as whichever the first byte says.
    const std::string name = encoding::LABELS[data[0] % std::size(encoding::LABELS)].name;
    const std::string out = encoding::to_utf8(in, name);

    JLIB_FUZZ_CHECK(jlib::util::utf8_valid(out), in);

    // Three bytes for one that is not anything, and no character is longer
    // than the three, or the four, that its bytes in any of them make.
    JLIB_FUZZ_CHECK(out.size() <= in.size() * 6 + 16, in);

    return 0;
}
