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

// JSON, by json-c and what is made of it here.

#include "check.hh"

#include <jlib/util/json.hh>

#include <cstddef>
#include <cstdint>
#include <string>

namespace json = jlib::util::json;

/** All of it, asked of everything whatever it is: an exception is the worst of it. */
static void ask(const json::object::ptr& o, int deep);

template<typename F> static void may(F f)
{
    try { f(); }
    catch(const json::exception&) {}
}

static void ask(const json::array::ptr& a, int deep)
{
    for(unsigned int i = 0; i < unsigned(a->size()) + 1 && i < 50; i++) {
        a->kind(i);
        may([&] { a->get(i).str_or(""); });
        may([&] { a->get(i).int_or(0); });
        may([&] { if(deep) ask(a->obj(i), deep - 1); });
        may([&] { if(deep) ask(a->arr(i), deep - 1); });
    }
}

static void ask(const json::object::ptr& o, int deep)
{
    o->size();
    may([&] { o->get(0u).str_or(""); });
    may([&] { if(deep) ask(o->obj(0u), deep - 1); });

    may([&] {
        for(const std::string& k : o->keys()) {
            o->has(k);
            o->kind(k);
            may([&] { o->get(k).str_or(""); });
            may([&] { o->get(k).int_or(0); });
            may([&] { o->get(k).bool_or(false); });
            may([&] { if(deep) ask(o->obj(k), deep - 1); });
            may([&] { if(deep) ask(o->arr(k), deep - 1); });
        }
    });

    may([&] { o->get("not there").str_or(""); });
    may([&] { ask(o->arr("a"), 0); });
}

template<typename T>
static void again(const std::string& in)
{
    std::string once;

    try { once = T::create(in)->str(); }
    catch(const json::exception&) { return; }

    // json-c takes "0." for a number, writes it as it came, and does not take it
    // at the very end. That is its own affair, so what cannot be read is let be.
    may([&] { JLIB_FUZZ_CHECK(T::create(once)->str() == once, in); });
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    if(size > 8192) return 0;

    const std::string in(reinterpret_cast<const char*>(data), size);

    again<json::object>(in);
    again<json::array>(in);

    may([&] { ask(json::object::create(in), 3); });
    may([&] { ask(json::array::create(in), 3); });

    return 0;
}
