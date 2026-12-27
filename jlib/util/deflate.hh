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

#ifndef JLIB_UTIL_DEFLATE_HH
#define JLIB_UTIL_DEFLATE_HH

#include <string>
#include <string_view>

namespace jlib {
namespace util {

/**
 * DEFLATE, RFC 1951, and the gzip wrapping of it, RFC 1952. inflate.hh undoes
 * both.
 *
 * Simple on purpose: repeats are found and written with the fixed codes, or
 * the bytes are stored as they are where that is shorter. zlib makes its own
 * codes and so does better.
 */
namespace deflate {

std::string raw(std::string_view in);

std::string gzip(std::string_view in);

}
}
}

#endif // JLIB_UTIL_DEFLATE_HH
