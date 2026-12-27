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

// How often the cache of compressed files packs, by counting.  Asking again
// from inside a packing stands for a second request arriving during it.

#include <jlib/net/packed_cache.hh>

#include <iostream>
#include <stdexcept>

using jlib::net::http::packed_cache;

static int failures = 0;
static int packings = 0;

static void ok(const std::string& what, bool good) {
    if(!good) {
        std::cerr << "FAIL " << what << std::endl;
        ++failures;
    }
}

static packed_cache::value packing(std::size_t size) {
    ++packings;

    return std::make_shared<const std::string>(size, 'x');
}

static packed_cache::key k(long long n) {
    return { n, 0, 0, 0, 0, 0, 0 };
}

/** Whether asking for `n` had to pack it. */
static bool packs(packed_cache& c, long long n) {
    const int before = packings;

    c.get(k(n), []() { return packing(1000); });

    return packings != before;
}

int main() {
    {
        packed_cache c(1 << 20, 2);

        ok("the first asking packs", packs(c, 1));
        ok("the second does not", !packs(c, 1));
        ok("another file does", packs(c, 2));
    }

    {
        packed_cache c(1 << 20, 2);
        packed_cache::value same, second, third;

        c.get(k(1), [&]() {
            same = c.get(k(1), []() { return packing(1); });

            c.get(k(2), [&]() {
                third = c.get(k(3), []() { return packing(1); });

                return packing(1);
            });

            return packing(1);
        });

        ok("one being packed is not packed again", !same);
        ok("no third packing beside two", !third);
        ok("and it is packed later", packs(c, 3));
    }

    {
        // Room for two of 1000 bytes and what each costs beside.
        packed_cache c(3000, 2);

        packs(c, 1);
        packs(c, 2);
        packs(c, 1);
        packs(c, 3);

        ok("the lately used is kept", !packs(c, 1));
        ok("the longest unused is not", packs(c, 2));
    }

    {
        packed_cache c(500, 2);

        packs(c, 1);

        ok("one too big to keep is packed each time", packs(c, 1));
    }

    {
        packed_cache c(1 << 20, 1);

        try {
            c.get(k(1), []() -> packed_cache::value {
                throw std::runtime_error("no memory");
            });

            ok("a throw comes through", false);
        }
        catch(const std::runtime_error&) {}

        ok("and leaves the turn free", packs(c, 1));

        c.get(k(2), []() { return packed_cache::value(); });

        ok("nothing made is nothing kept", packs(c, 2));
    }

    return failures ? 1 : 0;
}
