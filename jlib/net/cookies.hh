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

#ifndef JLIB_NET_COOKIES_HH
#define JLIB_NET_COOKIES_HH

#include <jlib/util/http.hh>

#include <cstddef>
#include <ctime>
#include <mutex>
#include <string>
#include <vector>

namespace jlib {
namespace net {

/**
 * What sites have asked to be told again (#398): RFC 6265, as the draft that is
 * to replace it has it, 6265bis, which is what browsers do.
 *
 * In memory, and nowhere else. One may be used by several threads.
 *
 * ## Who may have one
 *
 * A cookie goes back to the host that set it, or if that says so to everything
 * in a domain that it is in. Not to all of `co.uk`: a browser has a list, of
 * some ten thousand names under which anybody can have one of their own.
 *
 * jlib: this has a guess, site(), and not the list. `co.uk` and its like are
 * known by their shape and the largest of the others by name. Where it is wrong
 * somebody could set a cookie for a neighbour, and could not read one.
 */
class cookies {
public:
    /** What a request is, as far as it matters to which cookies go with it. */
    struct asking {
        bool post = false;

        /**
         * The page that led to it, a link's or a form's. Empty for one that
         * somebody typed, or for the site itself. A cookie may say that it is
         * not for requests that come from another site.
         */
        std::string from;
    };

    /** Take what a response from a URL has to give. */
    void take(const std::string& url, const util::http::fields& sent, std::time_t now = std::time(nullptr));

    /** What to say in `Cookie`, or empty. */
    std::string give(const std::string& url, const asking& what, std::time_t now = std::time(nullptr));

    /** Forget them all. @return how many there were */
    std::size_t clear();

    std::size_t size() const;

    /**
     * The part of a host that is one owner's: `example.co.uk` of
     * `www.example.co.uk`. The host itself if it is an address, or has no
     * dots.
     */
    static std::string site(const std::string& host);

    /** 5.1.1, which reads what no grammar would. @return whether it is one */
    static bool date(const std::string& s, std::time_t& out);

private:
    struct cookie {
        enum class same { none, lax, strict };

        std::string name, value;
        std::string domain;             ///< or the host
        std::string path;
        bool host_only = true;
        bool secure = false;
        same site = same::lax;
        bool lasts = false;             ///< whether it has a time to go at
        std::time_t until = 0;
        unsigned long made = 0;         ///< which it was, of all there have been
        unsigned long used = 0;
    };

    void take_one(const std::string& scheme, const std::string& host, const std::string& path,
                  const std::string& s, std::time_t now);
    void make_room();

    mutable std::mutex m_lock;
    std::vector<cookie> m_all;
    unsigned long m_count = 0;
};

}
}

#endif // JLIB_NET_COOKIES_HH
