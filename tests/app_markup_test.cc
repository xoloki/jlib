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
    markup::paper on;

    on.colour = !ticks;

    const markup::styled s = markup::read(reply, on);

    if(s.text.size() != s.looks.size()) return "LOOKS AND TEXT DIFFER IN LENGTH";

    static const char* const NAMES[] = { "", "b", "c", "bc", "h", "hb", "hc", "hbc", "f" };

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

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    std::cout << (good ? "  ok   " : "  FAIL ") << what;

    if(!good) { std::cout << ": " << detail; failures++; }

    std::cout << "\n";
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
/** With no width to lay a table out in, and with one, which is what would. */
static void untouched(const std::string& text) {
    is("untouched: " + text, text, text);

    markup::paper on;

    on.width = 80;

    const markup::styled s = markup::read(text, on);

    ok("  on paper with a width", s.text == text && s.looks.find_first_not_of('\0') == std::string::npos,
       s.text);
}

/** A table as it is drawn, in ASCII, with nothing said of how it looks. */
static void table(const std::string& what, std::size_t width, const std::string& reply,
                  const std::string& want, bool boxes = false)
{
    markup::paper on;

    on.boxes = boxes;
    on.width = width;

    const markup::styled s = markup::read(reply, on);

    // Ends of rows are not looked at: a column at the left is not filled out.
    std::string got;

    for(const char c : s.text) {
        if(c == '\n') got.erase(got.find_last_not_of(' ') + 1);

        got += c;
    }

    const bool good = got == want && s.text.size() == s.looks.size();

    std::cout << (good ? "  ok   " : "  FAIL ") << what;

    if(!good) { std::cout << ":\n" << got << "\n--- not\n" << want << "\n---"; failures++; }

    std::cout << "\n";
}

static void tables() {
    std::cout << "\ntables (#527):\n";

    const std::string small = "| File | Curses? |\n|---|---|\n| a.hh | no |\n| screen.cc | yes |\n";

    table("columns as wide as their widest cell", 80, small,
          "File      | Curses?\n----------+--------\na.hh      | no\nscreen.cc | yes\n");

    table("  in lines, where they can be shown", 80, small,
          "File      │ Curses?\n──────────┼────────\na.hh      │ no\nscreen.cc │ yes\n", true);

    table("  with text on both sides of it", 80, "Before\n" + small + "\nafter",
          "Before\nFile      | Curses?\n----------+--------\na.hh      | no\nscreen.cc | yes\n\nafter");

    table("to the left, the middle and the right", 80,
          "| left | middle | right |\n|:--|:-:|--:|\n| a | b | c |\n",
          "left | middle | right\n-----+--------+------\na    |   b    |     c\n");

    table("a cell too wide folds inside its column, and rows are ruled apart", 36,
          "| Name | What |\n|---|---|\n| one | a line that is much too long to fit |\n| two | short |\n",
          "Name | What\n"
          "-----+------------------------------\n"
          "one  | a line that is much too long\n"
          "     | to fit\n"
          "-----+------------------------------\n"
          "two  | short\n");

    table("  two of them share what the narrow one leaves", 41,
          "| N | A | B |\n|---|---|---|\n| 1 | aaaa aaaa aaaa aaaa aaaa | bbbb bbbb bbbb bbbb bbbb |\n",
          "N | A                 | B\n"
          "--+-------------------+------------------\n"
          "1 | aaaa aaaa aaaa    | bbbb bbbb bbbb\n"
          "  | aaaa aaaa         | bbbb bbbb\n");

    table("  a word no column can hold is cut", 19, "| N | A |\n|---|---|\n| 1 | abcdefghijklmnopqrstu |\n",
          "N | A\n--+----------------\n1 | abcdefghijklmno\n  | pqrstu\n");

    table("with no room for its columns it is as it was written", 20,
          "| aaaaaaaaaaaa | bbbbbbbbbbbb | cccccccccccc |\n|---|---|---|\n| 1 | 2 | 3 |\n",
          "| aaaaaaaaaaaa | bbbbbbbbbbbb | cccccccccccc |\n|---|---|---|\n| 1 | 2 | 3 |\n");

    table("a cell's own markup takes no room", 80, "| `code` | **b** |\n|---|---|\n| a | b |\n",
          "code | b\n-----+--\na    | b\n");

    table("a bar that is not one", 80, "| a \\| b | `c | d` |\n|---|---|\n| 1 | 2 |\n",
          "a | b | c | d\n------+------\n1     | 2\n");

    table("rows with too few cells, and too many, which are kept", 80,
          "| a | b |\n|---|---|\n| 1 |\n| 1 | 2 | 3 |\n",
          "a | b\n--+------\n1 |\n1 | 2 | 3\n");

    table("with no bars at its ends", 80, "a | b\n--|--\n1 | 2\n", "a | b\n--+--\n1 | 2\n");

    table("wide characters, and one an emoji's mark goes on", 80,
          "| ok | what |\n|---|---|\n| ✅ | a |\n| ❌ | b |\n| 日本 | c |\n| ⚠️ | d |\n",
          "ok   | what\n-----+-----\n✅   | a\n❌   | b\n日本 | c\n⚠️    | d\n");

    table("it ends where the bars do", 80, "a | b\n--|--\n1 | 2\nand so on\n",
          "a | b\n--+--\n1 | 2\nand so on\n");

    // As it arrives.
    table("a header by itself is text", 80, "| a | b |\n", "| a | b |\n");
    table("  with its dashes, a table with nothing in it yet", 80, "| a | b |\n|---|---|", "a | b\n--+--");
    table("  and with half a row, that half", 80, "| a | b |\n|---|---|\n| 1 | tw", "a | b\n--+---\n1 | tw");

    table("in a fence it is what it was", 80, "```\n" + small + "```\n", "```\n" + small + "```\n");

    markup::paper on;

    on.boxes = false;
    on.width = 80;

    const markup::styled s = markup::read("| a | `b` |\n|---|---|\n| **c** | d |\n", on);

    std::string looks;

    for(const char c : s.looks) looks += c < 10 ? char('0' + c) : '?';

    // a, padding, bar, code in bold; the rule; bold, bar, plain.
    ok("the header is bold and the lines are faint", looks == "1080" "3" "0" "88888" "0" "10800" "0", looks);
}

/**
 * What a reader's place is kept as: how far into the reply, which is the same
 * however wide it is drawn.
 */
static void places() {
    std::cout << "\nwhere what is shown came from (#527):\n";

    const std::string reply = "one\ntext\n## Two\n| a | b |\n|---|---|\n| 1 | long enough to fold |\n| 2 | x |\nend";

    bool good = true;

    std::string wrong;

    for(const std::size_t width : { 18, 40, 0 }) {
        markup::paper on;

        on.boxes = false;
        on.width = width;

        const markup::styled s = markup::read(reply, on);

        std::size_t was = 0;

        for(std::size_t at = 0; at <= s.text.size(); ) {
            const std::size_t from = s.source(at);

            // Each at the start of a line of the reply, and never going back.
            if(from < was || from > reply.size() || (from && reply[from - 1] != '\n')) {
                good = false;
                wrong += std::to_string(width) + ": " + std::to_string(at) + "->" + std::to_string(from) + " ";
            }

            was = from;

            const std::size_t nl = s.text.find('\n', at);

            if(nl == std::string::npos) break;

            at = nl + 1;
        }

        if(s.source(s.text.find("end")) != reply.find("end")) { good = false; wrong += "end "; }
        if(s.source(s.text.find("text") + 2) != reply.find("text") + 2) { good = false; wrong += "text "; }
    }

    ok("every line comes from the start of one, in order, at any width", good, wrong);
}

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
    is("a heading, without its hashes", "## The `x` plan\ntext",
       "<h>The </h><hc>x</hc><h> plan</h>\ntext");
    is("  or the ones some close it with", "### C# and F# ###\n", "<h>C# and F#</h>\n");
    is("  with a line above it, if it was given none", "text\n## A\n\n## B\n",
       "text\n\n<h>A</h>\n\n<h>B</h>\n");
    is("  of one hash, with a blank line on either side", "# Title\n\ntext\n\n# Next\n\n",
       "<h>Title</h>\n\ntext\n\n<h>Next</h>\n\n");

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
            "# a comment\nx = 1",
            "x = 1\n# a comment\n\ny = 2",
            "# one\n# two\n\nx = 1",
            "##",
            "a || b",
            "ls | wc -l\n---",
            "| not | a table |\nnext",
            "| a | b |\n|---|",
            "| a | b |\n|---|-x-|",
            "####### seven",
            "<<<<<<< HEAD" })
        untouched(t);

    std::cout << "\na reply that has not all arrived:\n";

    is("half a bold is its stars", "so **far", "so **far");
    is("  and with half its closing", "so **far*", "so **far*");
    is("  and does not run on to the next line", "so **far\nand** on", "so **far\nand** on");
    is("half a code span is its backtick", "run `ma", "run `ma");
    is("one hash is a comment until what follows says it is not", "# Title", "# Title");
    is("  nor is the end of the line enough", "# Title\n", "# Title\n");
    is("  while two are a heading at once", "## Ti", "<h>Ti</h>");
    is("an open fence is a block so far", "```\n**x", "<c>```</c>\n<c>**x</c>");
    is("nothing is nothing", "", "");
    is("  and blank lines are kept", "a\n\nb\n", "a\n\nb\n");

    tables();
    places();

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": "
              << failures << " failure(s)\n";

    return failures ? 1 : 0;
}
