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

// Any bytes at all as a picture (#398).
//
// It is one, of the size that it says and no more than it may be, or an error.
// The first byte says whether it is begun for it, so that what is after the
// first few bytes is got to.

#include "check.hh"

#include <jlib/util/image.hh>
#include <jlib/util/inflate.hh>

#include <cstddef>
#include <cstdint>
#include <string>

namespace image = jlib::util::image;
namespace inflate = jlib::util::inflate;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                      std::size_t size)
{
    if(size < 1 || size > 16384) return 0;

    const std::string in(reinterpret_cast<const char*>(data + 1), size - 1);

    if(data[0] % 4 == 1) {
        try { JLIB_FUZZ_CHECK(inflate::raw(in, 100000).size() <= 100000, in); }
        catch(inflate::error&) {}
        return 0;
    }

    if(data[0] % 4 == 2) {
        try { JLIB_FUZZ_CHECK(inflate::gzip(in, 100000).size() <= 100000, in); }
        catch(inflate::error&) {}
        return 0;
    }

    try {
        const image::picture p = image::decode(in, 1 << 18);

        JLIB_FUZZ_CHECK(p.width && p.height && p.width * p.height <= 1 << 18, in);
        JLIB_FUZZ_CHECK(p.rgba.size() == p.width * p.height * 4, in);

        const image::picture s = image::smaller(p, 1 + data[0] / 4, 7);

        JLIB_FUZZ_CHECK(s.width <= p.width && s.height <= p.height && s.rgba.size() == s.width * s.height * 4, in);
    }
    catch(image::error&) {}

    return 0;
}
