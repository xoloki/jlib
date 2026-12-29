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

#ifndef JLIB_NET_AUTHENTICATION_HH
#define JLIB_NET_AUTHENTICATION_HH

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace jlib {
namespace net {

/**
 * An Authentication-Results header, RFC 8601: what a server found when it
 * looked into whether a mail is from whom it says, by SPF, DKIM and DMARC.
 *
 * **Anybody can write one.** It is worth what `by` is worth, and that only if
 * the server of that name takes away those that came with its name on them,
 * which 5 says it must.
 */
struct authentication {
    struct result {
        std::string method;     ///< "dkim", in lower case
        std::string value;      ///< "pass", in lower case

        /** What it was about: "header.from", in lower case, and what that was, as it came. */
        std::map<std::string, std::string> about;
    };

    std::string by;             ///< who says so, in lower case

    std::vector<result> results;

    /**
     * Read what is after the colon, in one line or more.
     *
     * More is taken than 2.2 has, since more is written: a "/" or a "=" in a
     * value without quotes, or nothing at all.
     *
     * @return whether that is what it was. All of it, or there is nothing: a
     *         part of one might say something else than the whole
     */
    static bool parse(std::string_view s, authentication& to);
};

}
}

#endif // JLIB_NET_AUTHENTICATION_HH
