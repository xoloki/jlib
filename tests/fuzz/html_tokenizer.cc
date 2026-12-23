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

// Any bytes at all through the HTML tokenizer (#398).
//
// It may not throw and it may not go on for ever: every string is a document,
// and a token is at least one byte of it. Beyond that it asks what
// util_html_test asks of the inputs it makes up, of inputs nobody did.

#include "check.hh"

#include <jlib/util/html.hh>
#include <jlib/util/utf8.hh>

#include <cstddef>
#include <cstdint>
#include <string>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                      std::size_t size)
{
    using jlib::util::utf8_valid;
    namespace html = jlib::util::html;

    if(size < 1 || size > 16384) return 0;

    static const html::tokenizer::state STARTS[] = {
        html::tokenizer::state::data,        html::tokenizer::state::rcdata,
        html::tokenizer::state::rawtext,     html::tokenizer::state::script_data,
        html::tokenizer::state::plaintext,   html::tokenizer::state::cdata_section
    };

    const std::string in(reinterpret_cast<const char*>(data + 1), size - 1);

    std::size_t errors = 0;

    html::tokenizer z(in, [&errors](const html::parse_error& e) {
        JLIB_FUZZ_CHECK(e.line >= 1 && e.column >= 1, std::string(e.code));
        errors++;
    });

    z.switch_to(STARTS[(data[0] & 7) % 6]);
    z.foreign((data[0] & 8) != 0);
    z.last_start_tag("script");

    html::token t;
    std::size_t tokens = 0;
    bool ended = false;
    bool characters = false;

    while(z.next(t)) {
        JLIB_FUZZ_CHECK(!ended, in);
        JLIB_FUZZ_CHECK(++tokens <= in.size() + 1, in);
        JLIB_FUZZ_CHECK(utf8_valid(t.name) && utf8_valid(t.data), in);

        for(const html::attribute& a : t.attributes)
            JLIB_FUZZ_CHECK(utf8_valid(a.name) && utf8_valid(a.value), in);

        const bool run = t.type == html::token::kind::characters;

        JLIB_FUZZ_CHECK(!(run && (characters || t.data.empty())), in);

        characters = run;
        ended = t.type == html::token::kind::end_of_file;
    }

    JLIB_FUZZ_CHECK(ended, in);

    return 0;
}
