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

// Any bytes at all, as a page and as part of one (#398).
//
// It may not throw, and what comes back has to be a tree: every node in it
// once, joined to its parent and its siblings from both sides, and no more of
// them than the input can account for.

#include "check.hh"

#include <jlib/util/html.hh>

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace html = jlib::util::html;

static void sound(const html::document& d, const std::string& in)
{
    std::vector<const html::node*> todo = { &d.root() };
    std::size_t seen = 0;

    while(!todo.empty()) {
        const html::node* const n = todo.back();

        todo.pop_back();

        JLIB_FUZZ_CHECK(++seen <= d.size(), in);
        JLIB_FUZZ_CHECK(!n->first == !n->last, in);
        JLIB_FUZZ_CHECK(!n->first || !n->first->previous, in);

        for(const html::node* c = n->first; c; c = c->next) {
            JLIB_FUZZ_CHECK(c->parent == n, in);
            JLIB_FUZZ_CHECK(c->next ? c->next->previous == c : n->last == c, in);

            todo.push_back(c);
        }

        if(n->content) {
            JLIB_FUZZ_CHECK(!n->first && !n->content->parent, in);

            todo.push_back(n->content);
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                      std::size_t size)
{
    if(size < 1 || size > 16384) return 0;

    static const struct { const char* name; html::space in; } CONTEXTS[] = {
        { "body", html::space::html },     { "table", html::space::html },
        { "tr", html::space::html },       { "td", html::space::html },
        { "colgroup", html::space::html }, { "select", html::space::html },
        { "template", html::space::html }, { "frameset", html::space::html },
        { "html", html::space::html },     { "head", html::space::html },
        { "title", html::space::html },    { "svg", html::space::svg },
        { "foreignObject", html::space::svg }, { "math", html::space::math },
        { "annotation-xml", html::space::math }
    };

    const std::string in(reinterpret_cast<const char*>(data + 1), size - 1);

    html::options o;
    o.scripting = (data[0] & 0x80) != 0;

    const std::size_t which = data[0] & 0x1f;

    if(which >= sizeof CONTEXTS / sizeof CONTEXTS[0]) {
        const html::document d = html::parse(in, o);

        const html::node* h = d.root().first;
        while(h && !h->is("html")) h = h->next;

        JLIB_FUZZ_CHECK(h && h->first, in);
        sound(d, in);

        return 0;
    }

    html::node context;
    context.name = CONTEXTS[which].name;
    context.in = CONTEXTS[which].in;

    sound(html::parse_fragment(in, context, o), in);

    return 0;
}
