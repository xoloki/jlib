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
 * bold, inline code, headings, fenced blocks and tables (#527).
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
 * - `## two hashes` or more make a heading. One may be a comment in
 *   somebody's Python, so it is one only with a blank line on either side.
 * - a table is a line with bars in it and, under it, a line of dashes with as
 *   many columns. `a || b` is neither.
 *
 * ## It reads a reply that has not finished
 *
 * The transcript is drawn again at every fragment, so half of `**bold**` is
 * two stars and a word until the rest arrives, and an unclosed fence is a
 * code block so far. Nothing is remembered between calls.
 */

#include <cstddef>
#include <string>
#include <vector>

namespace jlib {
namespace apps {
namespace markup {

/** How a character looks, as bits. FAINT is the lines of a table. */
enum look : char { PLAIN = 0, BOLD = 1, CODE = 2, HEADING = 4, FAINT = 8 };

/** Text to draw, and for each byte of it a `look`. */
struct styled {
    std::string text;
    std::string looks;   ///< as long as `text`, always

    /**
     * Where each line of `text` came from: that a line starting at `shown`
     * was made of what starts at `source` in the reply. Several can come from
     * one, and none is before the line above it. Empty when nothing was read.
     */
    struct origin {
        std::size_t shown;
        std::size_t source;
    };

    std::vector<origin> origins;

    void add(const std::string& s, char how) {
        text += s;
        looks.append(s.size(), how);
    }

    /** `n` bytes from `at`, or all the rest. */
    styled part(std::size_t at, std::size_t n = std::string::npos) const {
        return { text.substr(at, n), looks.substr(at, n), {} };
    }

    /** That the line about to be added came from `at` in the reply. */
    void from(std::size_t at) { origins.push_back({ text.size(), at }); }

    /** How far into the reply what is shown at `at` was: for a reader's
     *  place, which is not to move when a table is laid out afresh. */
    std::size_t source(std::size_t at) const;
};

/** What there is to draw on. */
struct paper {
    /** Without any, inline code keeps its backticks, which are then all that
     *  says it is code. */
    bool colour = true;

    /** Whether it can show the characters boxes are drawn with. */
    bool boxes = true;

    /** Columns across, for laying out tables; 0 leaves them as written. */
    std::size_t width = 0;
};

/**
 * How many columns `text` takes up. Not how many characters: most of East
 * Asia's are two wide, and so are the ticks and crosses that tables are full
 * of, while an accent sent by itself is none.
 */
std::size_t columns(const std::string& text);

/** Read a reply, taking out the markers it understands. */
styled read(const std::string& reply, const paper& on);
}
}
}

#endif // JLIB_APPS_HARNESS_MARKUP_HH
