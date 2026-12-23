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
 *
 */

#ifndef JLIB_APPS_HARNESS_MARKUP_HH
#define JLIB_APPS_HARNESS_MARKUP_HH

/**
 * As much Markdown as a model's reply uses and a terminal can show (#507):
 * bold, inline code, headings and fenced blocks.
 *
 * ## Code is not Markdown, and that decides every rule here
 *
 * This is drawn over replies full of C++, some of it not marked as code at
 * all. A marker taken for a style is a character missing from what the reader
 * sees, and `char **argv` without its stars is wrong code that looks right.
 * So anything in doubt is left as it was written:
 *
 * - nothing inside a fence, a code span or a search/replace block is read;
 * - `**` is bold only as a pair on one line, each against what it encloses
 *   and neither touching a word on its other side;
 * - `*one star*` and underscores are never read, `a * b` and `__init__` being
 *   commoner here than italics;
 * - a heading keeps its `#`, which may be a comment in somebody's Python.
 *
 * ## It reads a reply that has not finished
 *
 * The transcript is drawn again at every fragment, so half of `**bold**` is
 * two stars and a word until the rest arrives, and an unclosed fence is a
 * code block so far. Nothing is remembered between calls.
 */

#include <string>

namespace jlib {
namespace apps {
namespace markup {

/** How a character looks, as bits. */
enum look : char { PLAIN = 0, BOLD = 1, CODE = 2 };

/** Text to draw, and for each byte of it a `look`. */
struct styled {
    std::string text;
    std::string looks;   ///< as long as `text`, always

    void add(const std::string& s, char how) {
        text += s;
        looks.append(s.size(), how);
    }

    /** `n` bytes from `at`, or all the rest. */
    styled part(std::size_t at, std::size_t n = std::string::npos) const {
        return { text.substr(at, n), looks.substr(at, n) };
    }
};

/**
 * Read a reply, taking out the markers it understands.
 *
 * @param ticks keep the backticks round inline code: for a terminal with no
 *              colour, where they are all that says it is code
 */
styled read(const std::string& reply, bool ticks);

}
}
}

#endif // JLIB_APPS_HARNESS_MARKUP_HH
