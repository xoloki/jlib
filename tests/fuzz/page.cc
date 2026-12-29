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

// Any bytes at all as a page to be read (#398).
//
// It may not throw, and what comes out is text: no control character but a
// newline and a tab, however the page wrote it. No line is wider than was
// asked, a container is in one before it, and a link is one there is.

#include "check.hh"

#include <jlib/util/css.hh>
#include <jlib/util/html.hh>
#include <jlib/util/page.hh>
#include <jlib/util/utf8.hh>

#include <cstddef>
#include <cstdint>
#include <string>

namespace css = jlib::util::css;
namespace html = jlib::util::html;
namespace page = jlib::util::page;

static void safe(const std::string& s, const std::string& in)
{
    JLIB_FUZZ_CHECK(jlib::util::utf8_valid(s), in);

    for(std::size_t at = 0; at < s.size(); ) {
        const char32_t c = jlib::util::utf8_decode(s, at);

        JLIB_FUZZ_CHECK(c >= 0x20 || c == '\n' || c == '\t', in);
        JLIB_FUZZ_CHECK(c < 0x7F || c >= 0xA0, in);
        JLIB_FUZZ_CHECK((c < 0x202A || c > 0x202E) && c < 0xE0000, in);
    }
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                      std::size_t size)
{
    if(size < 2 || size > 4096) return 0;

    const std::string in(reinterpret_cast<const char*>(data + 2), size - 2);
    const html::document d = html::parse(in);

    css::styles s;
    for(const css::source& from : css::sources(d)) s.add(from.text);

    page::options o;
    o.base = "https://x.org/a/b?c";
    o.main = (data[0] & 1) != 0;
    o.pictures = (data[0] & 2) != 0;

    const page::content c = page::read(d, s.of(d), o);

    safe(c.title, in);
    safe(c.description, in);
    for(const std::string& l : c.links) safe(l, in);

    // Somewhere that one can be fetched from, and nothing else.
    for(const page::picture& p : c.pictures) {
        safe(p.url, in);
        JLIB_FUZZ_CHECK(p.url.rfind("http", 0) == 0 || p.url.rfind("file:", 0) == 0, in);
    }

    for(std::size_t i = 0; i < c.containers.size(); i++)
        JLIB_FUZZ_CHECK(c.containers[i].within < int(i), in);

    for(std::size_t i = 0; i < c.regions.size(); i++) {
        JLIB_FUZZ_CHECK(c.regions[i].within < int(i), in);
        safe(c.regions[i].label, in);
    }

    for(const page::block& b : c.blocks) {
        JLIB_FUZZ_CHECK(b.region < int(c.regions.size()), in);
        JLIB_FUZZ_CHECK(!b.own || b.type == page::block::kind::heading, in);
    }

    const std::size_t width = std::max<std::size_t>(8, data[1]);
    const std::vector<page::line> all = page::lines(c, width);

    for(const page::line& l : all) {
        std::size_t columns = 0;

        JLIB_FUZZ_CHECK(l.from < c.blocks.size(), in);

        for(const page::piece& p : l.text) {
            JLIB_FUZZ_CHECK(p.link >= -1 && p.link < int(c.links.size()), in);
            JLIB_FUZZ_CHECK(p.picture >= -1 && p.picture < int(c.pictures.size()), in);
            columns += jlib::util::utf8_columns(p.text);
        }

        JLIB_FUZZ_CHECK(columns <= width || c.blocks[l.from].type == page::block::kind::code, in);
    }

    safe(page::text(all), in);

    // And with room for a box, which may be on top of nothing.
    std::size_t last = 0;

    for(const page::line& l : page::lines(c, width, width + 60)) {
        JLIB_FUZZ_CHECK(l.from >= last && l.from < c.blocks.size(), in);
        last = l.from;

        const page::joined j = page::join(l);
        std::size_t columns = 0, before = 0;

        for(std::size_t i = 0; i < j.all.size(); i++) {
            if(i == j.beside) before = columns;
            columns += jlib::util::utf8_columns(j.all[i].text);
        }

        if(!l.boxed) continue;

        JLIB_FUZZ_CHECK(l.beside_from < c.blocks.size() && c.blocks[l.beside_from].box >= 0, in);
        JLIB_FUZZ_CHECK(columns <= width + 60, in);
        JLIB_FUZZ_CHECK(l.beside.empty() || before == l.beside_at, in);
    }

    // Whatever is sent is a URL, and what goes with it, in ASCII.
    for(const page::field& f : c.fields) {
        JLIB_FUZZ_CHECK(f.form < int(c.forms.size()), in);
        safe(page::shown(f), in);
        safe(f.label, in);

        const page::submission s = page::submit(c, c.fields, f.form, int(&f - c.fields.data()));

        for(const char k : s.body) JLIB_FUZZ_CHECK(k > ' ' && k < 0x7F, in);
        JLIB_FUZZ_CHECK(s.url.find('#') == std::string::npos, in);
        JLIB_FUZZ_CHECK(!s.problem.empty() || s.post == (s.url.find('?') == std::string::npos) || s.post, in);
    }

    // In parts, it gets to the end.
    std::size_t at = 0, parts = 0;

    do {
        const page::portion p = page::markdown(c, at, 64);

        safe(p.text, in);
        safe(page::markdown(c, at, 64, page::addresses::numbered).text, in);
        JLIB_FUZZ_CHECK(p.next == 0 || p.next > at, in);
        JLIB_FUZZ_CHECK(++parts <= c.blocks.size() + 1, in);
        at = p.next;
    } while(at);

    // And what it was made of, which leaves nothing out and is no safer to begin with.
    const page::content made_of = page::source(in);

    for(const page::line& l : page::lines(made_of, width)) {
        std::size_t columns = 0;
        for(const page::piece& p : l.text) columns += jlib::util::utf8_columns(p.text);
        JLIB_FUZZ_CHECK(columns <= width, in);
        safe(page::text({ l }), in);
    }

    return 0;
}
