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

#ifndef JLIB_TESTS_UNSTUFF_HH
#define JLIB_TESTS_UNSTUFF_HH

#include <string>

namespace jlib {
namespace tests {

/**
 * What net::on_the_wire() does to a mail, undone, as the server does that gets
 * it: RFC 5321 4.5.2 has a line that begins with a "." begin with two. Without
 * the "." at the end, which is not part of it.
 */
inline std::string dot_unstuff(std::string data) {
    for(std::size_t at = 0; at < data.size(); ) {
        if(data[at] == '.') data.erase(at, 1);

        const std::size_t end = data.find("\r\n", at);
        if(end == std::string::npos) break;

        at = end + 2;
    }

    return data;
}

}
}

#endif // JLIB_TESTS_UNSTUFF_HH
