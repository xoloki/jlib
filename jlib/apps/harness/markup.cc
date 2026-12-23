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

#include <jlib/apps/harness/markup.hh>

namespace jlib {
namespace apps {
namespace markup {

namespace {

const std::size_t NONE = std::string::npos;

bool in(char c, const char* set) {
    return std::string(set).find(c) != NONE;
}

/** ASCII only. A byte of anything else counts as punctuation, so that bold
 *  works against text whose script puts no spaces between words. */
bool word(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}

std::size_t run(const std::string& l, std::size_t at, char c) {
    std::size_t n = 0;

    while(at + n < l.size() && l[at + n] == c) n++;

    return n;
}

/** Where the code span opened by the `n` backticks at `at` closes: a run of
 *  exactly as many. */
std::size_t span_end(const std::string& l, std::size_t at, std::size_t n) {
    for(std::size_t i = at + n; (i = l.find('`', i)) != NONE; ) {
        const std::size_t m = run(l, i, '`');

        if(m == n) return i;

        i += m;
    }

    return NONE;
}

/** Whether the `**` at `at` can open bold. Not before a `/`, which is a glob. */
bool opens(const std::string& l, std::size_t at) {
    return at + 2 < l.size() && !in(l[at + 2], " \t*)]},;:!?/") &&
           (at == 0 || !word(l[at - 1]));
}

/** Whether the one at `at` can close it. */
bool closes(const std::string& l, std::size_t at) {
    return !in(l[at - 1], " \t([{,") && (at + 2 >= l.size() || !word(l[at + 2]));
}

/** The `**` that closes bold whose text starts at `from`, looking past code. */
std::size_t bold_end(const std::string& l, std::size_t from) {
    for(std::size_t i = from; i + 1 < l.size(); i++) {
        if(l[i] == '`') {
            const std::size_t n = run(l, i, '`');
            const std::size_t end = span_end(l, i, n);

            i = (end == NONE ? i : end) + n - 1;
        }
        else if(i > from && l[i] == '*' && l[i + 1] == '*' && closes(l, i))
            return i;
    }

    return NONE;
}

/** One line of prose, over `base`. */
void prose(const std::string& l, char base, bool ticks, styled& out) {
    std::size_t end = NONE;   // where the bold being read closes

    for(std::size_t i = 0; i < l.size(); ) {
        if(i == end) {
            end = NONE;
            i += 2;

            continue;
        }

        const char how = char(base | (end == NONE ? PLAIN : BOLD));

        if(l[i] == '`') {
            const std::size_t n = run(l, i, '`');
            const std::size_t close = span_end(l, i, n);

            if(close == NONE) { out.add(l.substr(i, n), how); i += n; continue; }

            std::string code = l.substr(i + n, close - i - n);

            // "`` `x` ``" is how code with a backtick in it is written, and
            // the spaces are part of the writing.
            if(n > 1 && code.size() > 2 && code[0] == ' ' && code.back() == ' ')
                code = code.substr(1, code.size() - 2);

            out.add(ticks ? l.substr(i, close + n - i) : code, char(how | CODE));

            i = close + n;

            continue;
        }

        if(end == NONE && l[i] == '*' && i + 1 < l.size() && l[i + 1] == '*' &&
           opens(l, i) && (end = bold_end(l, i + 2)) != NONE) {
            i += 2;

            continue;
        }

        out.add(l.substr(i, 1), how);

        i++;
    }
}

bool heading(const std::string& l) {
    const std::size_t n = run(l, 0, '#');

    return n >= 1 && n <= 6 && n < l.size() && l[n] == ' ';
}

bool starts(const std::string& l, const char* with) {
    return l.rfind(with, 0) == 0;
}

}

styled read(const std::string& reply, bool ticks) {
    styled out;

    std::size_t fence = 0;    // how many backticks opened the block we are in
    bool hunk = false;        // in a search/replace block, fenced or not

    for(std::size_t from = 0; from < reply.size(); ) {
        const std::size_t nl = reply.find('\n', from);
        const std::string l = reply.substr(from, nl == NONE ? NONE : nl - from);

        const std::size_t indent = l.find_first_not_of(" \t");
        const std::size_t n = indent == NONE ? 0 : run(l, indent, '`');
        const std::size_t after = indent == NONE ? 0 : indent + n;

        // The block first: a fence inside one is part of the file it edits.
        if(hunk || starts(l, "<<<<<<< SEARCH")) {
            hunk = !starts(l, ">>>>>>> REPLACE");

            out.add(l, CODE);
        }
        else if(fence) {
            if(n >= fence && l.find_first_not_of(" \t\r", after) == NONE) fence = 0;

            out.add(l, CODE);
        }
        else if(n >= 3 && l.find('`', after) == NONE) {
            fence = n;

            out.add(l, CODE);
        }
        else prose(l, heading(l) ? BOLD : PLAIN, ticks, out);

        if(nl == NONE) break;

        out.add("\n", PLAIN);

        from = nl + 1;
    }

    return out;
}

}
}
}
