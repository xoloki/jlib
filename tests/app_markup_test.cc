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

/**
 * What juanaco takes for Markdown in a reply (#507), and mostly what it must
 * not. How it looks on a screen is app_juanaco_test's.
 */

#include <jlib/apps/harness/markup.hh>

#include <iostream>
#include <string>

namespace markup = jlib::apps::markup;

static int failures = 0;

/** A reply as it would look: <b>, <c> for code, and <bc> for both. */
static std::string seen(const std::string& reply, bool ticks = false) {
    const markup::styled s = markup::read(reply, ticks);

    if(s.text.size() != s.looks.size()) return "LOOKS AND TEXT DIFFER IN LENGTH";

    static const char* const NAMES[] = { "", "b", "c", "bc" };

    std::string out;
    int now = 0;

    for(std::size_t i = 0; i <= s.text.size(); i++) {
        const int next = i < s.text.size() ? s.looks[i] : 0;

        if(next != now) {
            if(now) out += std::string("</") + NAMES[now] + ">";
            if(next) out += std::string("<") + NAMES[next] + ">";

            now = next;
        }

        if(i < s.text.size()) out += s.text[i];
    }

    return out;
}

static void is(const std::string& what, const std::string& reply,
               const std::string& want, bool ticks = false)
{
    const std::string got = seen(reply, ticks);

    std::cout << (got == want ? "  ok   " : "  FAIL ") << what;

    if(got != want) {
        std::cout << ": [" << got << "] not [" << want << "]";

        failures++;
    }

    std::cout << "\n";
}

/** Left exactly as it was written, in no style. */
static void untouched(const std::string& text) { is("untouched: " + text, text, text); }

int main() {
    std::cout << "what is styled:\n";

    is("bold", "a **bold** word", "a <b>bold</b> word");
    is("  against punctuation", "- **Foo**: (**bar**), **baz**.",
       "- <b>Foo</b>: (<b>bar</b>), <b>baz</b>.");
    is("  of several words, twice", "**one two** and **three**",
       "<b>one two</b> and <b>three</b>");
    is("  of a dotted name", "see **.gitignore**", "see <b>.gitignore</b>");
    is("  with no spaces round it, where the script has none",
       "\xe7\xb2\x97**\xe4\xbd\x93**\xe5\xad\x97", "\xe7\xb2\x97<b>\xe4\xbd\x93</b>\xe5\xad\x97");
    is("inline code", "run `make check` now", "run <c>make check</c> now");
    is("  with a backtick in it", "a `` `x` `` b", "a <c>`x`</c> b");
    is("  keeps its backticks when there is no colour", "run `make` now",
       "run <c>`make`</c> now", true);
    is("code in bold", "**use `x**y` here**", "<b>use </b><bc>x**y</bc><b> here</b>");
    is("  which can end in stars of its own", "**a `b**` c**",
       "<b>a </b><bc>b**</bc><b> c</b>");
    is("a heading, which keeps its hashes", "## The `x` plan\ntext",
       "<b>## The </b><bc>x</bc><b> plan</b>\ntext");

    is("a fenced block", "a\n```cpp\nint **p; // **no**\n```\n**b**",
       "a\n<c>```cpp</c>\n<c>int **p; // **no**</c>\n<c>```</c>\n<b>b</b>");
    is("  indented in a list", "- a\n  ```\n  `x`\n  ```\n`y`",
       "- a\n<c>  ```</c>\n<c>  `x`</c>\n<c>  ```</c>\n<c>y</c>");
    is("  closed only by as many", "````\n```\n**x**\n````\n**y**",
       "<c>````</c>\n<c>```</c>\n<c>**x**</c>\n<c>````</c>\n<b>y</b>");
    is("  not opened by code on one line", "```x``` **y**", "<c>x</c> <b>y</b>");

    is("a search/replace block, and what is after it",
       "a.md\n<<<<<<< SEARCH\n```\n**x**\n=======\n# y\n>>>>>>> REPLACE\n**z**",
       "a.md\n<c><<<<<<< SEARCH</c>\n<c>```</c>\n<c>**x**</c>\n<c>=======</c>\n"
       "<c># y</c>\n<c>>>>>>>> REPLACE</c>\n<b>z</b>");

    std::cout << "\nwhat is code, or only looks like Markdown:\n";

    for(const char* t : {
            "int main(int argc, char **argv, char **envp)",
            "**p = **q;",
            "if(**p==**q) f(**p);",
            "f(**p) + g(**q)",
            "a ** b ** c",
            "a ** b** c",
            "x**y** z",
            "f(**a ** 2)",
            "void f(int **a, char (**)(int))",
            "2**8 is 256, 2**16 is 65536",
            "f(*args, **kwargs)",
            "{**a, **b}",
            "src/**/*.cc and lib/**/*.hh",
            "__init__.py and __main__",
            "a * b * c, *p and *q",
            "* a bullet",
            "***",
            "****",
            "#include <x>",
            "#1 and #2",
            "####### seven",
            "<<<<<<< HEAD" })
        untouched(t);

    std::cout << "\na reply that has not all arrived:\n";

    is("half a bold is its stars", "so **far", "so **far");
    is("  and with half its closing", "so **far*", "so **far*");
    is("  and does not run on to the next line", "so **far\nand** on", "so **far\nand** on");
    is("half a code span is its backtick", "run `ma", "run `ma");
    is("an open fence is a block so far", "```\n**x", "<c>```</c>\n<c>**x</c>");
    is("nothing is nothing", "", "");
    is("  and blank lines are kept", "a\n\nb\n", "a\n\nb\n");

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": "
              << failures << " failure(s)\n";

    return failures ? 1 : 0;
}
