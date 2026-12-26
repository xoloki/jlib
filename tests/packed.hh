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

#ifndef JLIB_TESTS_PACKED_HH
#define JLIB_TESTS_PACKED_HH

#include <jlib/util/inflate.hh>

#include <cstddef>
#include <string>

namespace tests {

/** As gzip has it, RFC 1952, but with nothing made any smaller. For no more than 65535. */
inline std::string packed(const std::string& s) {
    const auto number = [](unsigned long v, int bytes) {
        std::string n;
        for(; bytes; bytes--, v >>= 8) n += char(v & 0xFF);
        return n;
    };

    return std::string("\x1f\x8b\x08\0\0\0\0\0\0\x03\x01", 11) + number(s.size(), 2) + number(~s.size(), 2) + s +
        number(jlib::util::inflate::crc32(s), 4) + number(s.size(), 4);
}

/** A hundred thousand times "a", by gzip, in 133 bytes. */
inline std::string a_great_deal() {
    return std::string("\x1f\x8b\x08\0\0\0\0\0\x02\xff\xed\xc1\x31\x01\0\0\0\xc2\xa0\xac\xeb\x5f\xc2\x1a\x1e\x40\x01", 27) + std::string(96, '\0') +
        std::string("\xaf\x06\x87\xfa\xe2\x1b\xa0\x86\x01\0", 10);
}

}

#endif // JLIB_TESTS_PACKED_HH
