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

#ifndef JLIB_UTIL_INFLATE_HH
#define JLIB_UTIL_INFLATE_HH

#include <cstddef>
#include <exception>
#include <string>
#include <string_view>

namespace jlib {
namespace util {

/**
 * Undoing DEFLATE, RFC 1951, and the zlib wrapping of it, RFC 1950.
 *
 * All at once, with all of it there, and into no more than it is told: a few
 * kilobytes can be made to say a gigabyte, and somebody who reads what a
 * stranger has sent knows how much there ought to be.
 */
namespace inflate {

class error : public std::exception {
public:
    error(const std::string& msg = "") { m_msg = "inflate error: " + msg; }
    virtual ~error() {}
    virtual const char* what() const noexcept { return m_msg.c_str(); }
protected:
    std::string m_msg;
};

/**
 * @param most as much as there may be. More is an error
 * @param used where to say how much of the input that was, or null
 */
std::string raw(std::string_view in, std::size_t most, std::size_t* used = nullptr);

/** With its two bytes before, and its checksum after, which is checked. */
std::string zlib(std::string_view in, std::size_t most);

/** What zlib ends with: RFC 1950, 9. */
unsigned long adler32(std::string_view s);

}
}
}

#endif // JLIB_UTIL_INFLATE_HH
