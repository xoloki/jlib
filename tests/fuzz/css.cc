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

// Any bytes at all as a stylesheet, as a selector, and as a page with both
// (#398).
//
// It may not throw. A block closes after it opens, what is in a construct is
// inside what was asked about, and every element of a page has a style.

#include "check.hh"

#include <jlib/util/css.hh>
#include <jlib/util/html.hh>

#include <cstddef>
#include <cstdint>
#include <string>

namespace css = jlib::util::css;
namespace html = jlib::util::html;

static void inside(const css::part& p, const css::part& of, const std::string& in)
{
    JLIB_FUZZ_CHECK(p.begin <= p.end && p.end <= of.end, in);
    JLIB_FUZZ_CHECK(p.begin >= of.begin || p.begin == p.end, in);
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                      std::size_t size)
{
    if(size < 1 || size > 4096) return 0;

    const std::string in(reinterpret_cast<const char*>(data + 1), size - 1);

    const css::tokens all = css::tokenize(in);

    for(std::size_t i = 0; i < all.size(); i++)
        JLIB_FUZZ_CHECK(all[i].close == 0 || (all[i].close > i && all[i].close <= all.size()), in);

    const css::part whole = { 0, all.size() };

    for(const css::within w : { css::within::stylesheet, css::within::rules, css::within::block }) {
        for(const css::construct& c : css::contents(all, whole, w)) {
            inside(c.before, whole, in);
            inside(c.inside, whole, in);

            for(const css::construct& d : css::contents(all, c.inside, css::within::block))
                inside(d.before, c.inside, in);
        }
    }

    // The sheet as it is, over a page that has a little of everything; or the
    // input as a page, with whatever style it has in it.
    const html::document d = html::parse(
        (data[0] & 1) ? in : std::string("<!DOCTYPE html><div class='a b' id=i title='x y'><p>a<b>b</b>"
                                         "<ul><li>c<li class=a>d</ul><table><td>e</table><svg><title>f"));

    css::styles s;

    for(const css::source& from : css::sources(d)) s.add(from.text);

    if(!(data[0] & 1)) s.add(in);

    const css::computed c = s.of(d);

    for(const html::node* n = &d.root(); n; n = n->after(&d.root()))
        JLIB_FUZZ_CHECK(n->type != html::node::kind::element || c.count(n), in);

    if(const auto found = css::select(in, d))
        for(const html::node* n : *found)
            JLIB_FUZZ_CHECK(n->type == html::node::kind::element, in);

    css::imports(in);
    css::applies(in, css::medium());

    return 0;
}
