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

// A page as something to read: as lines of a width, and as Markdown.
//
// There is no suite for this, there being no right answer. So there is what it
// is meant to come to, written out; what may never come out of a page whatever
// is in it; and that nothing that went in is lost on the way.

#if defined(__APPLE__)
#include <malloc/malloc.h>
#define ALLOCATED ::malloc_size
#else
#include <malloc.h>
#define ALLOCATED ::malloc_usable_size
#endif

#include <atomic>
#include <cstdlib>
#include <new>

#include <jlib/util/css.hh>
#include <jlib/util/html.hh>
#include <jlib/util/page.hh>
#include <jlib/util/utf8.hh>

#include <algorithm>
#include <iostream>
#include <random>
#include <string>
#include <vector>

namespace css = jlib::util::css;
namespace html = jlib::util::html;
namespace page = jlib::util::page;

/** How much memory there is in use, and the most there has been. */
static std::atomic<std::size_t> in_use{0}, most_in_use{0};

void* operator new(std::size_t n) {
    void* const p = std::malloc(n);
    if(!p) throw std::bad_alloc();

    const std::size_t now = in_use += ALLOCATED(p);
    if(now > most_in_use) most_in_use = now;

    return p;
}

void operator delete(void* p) noexcept { if(p) in_use -= ALLOCATED(p); std::free(p); }
void operator delete(void* p, std::size_t) noexcept { ::operator delete(p); }

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

static page::content read(const std::string& s, const page::options& o = page::options()) {
    const html::document d = html::parse("<!DOCTYPE html>" + s);

    css::styles styles;
    for(const css::source& from : css::sources(d)) styles.add(from.text);

    return page::read(d, styles.of(d), o);
}

static std::string lines(const std::string& s, std::size_t width = 40) {
    return page::text(page::lines(read(s), width));
}

static std::string markdown(const std::string& s) {
    page::options o;
    o.base = "https://x.org/d/p?q";
    return page::markdown(read(s, o)).text;
}

static void same(const std::string& what, const std::string& have, const std::string& want) {
    ok(what, have == want);
    if(have != want) std::cout << "  .. want\n" << want << "  .. got\n" << have;
}

static std::string times(const std::string& s, int n) {
    std::string out;
    for(int i = 0; i < n; i++) out += s;
    return out;
}

// ---------------------------------------------------------------------------

static void paragraphs() {
    std::cout << "\nparagraphs:\n";

    same("white space runs together, across elements too",
         lines(" <p> a  <b> b </b>\n c<i>d</i> </p>"), "a b cd\n");
    same("a gap between two of them, and none between two blocks",
         lines("<p>a<p>b<div>c</div><div>d</div>"), "a\n\nb\n\nc\nd\n");
    same("a line where the page asks for one", lines("<p>a<br>b<br><br>c<br>"), "a\nb\n\nc\n");
    same("folded at spaces", lines("<p>one two three four", 9), "one two\nthree\nfour\n");
    same("or in a word if there are none", lines("<p>abcdefghijkl m", 8), "abcdefgh\nijkl m\n");
    same("after a hyphen, if it is in a word", lines("<p>abcd-efgh -ij", 8), "abcd-\nefgh -ij\n");
    same("and not at a space that says not to", lines("<p>ab cd&nbsp;efg", 8), "ab\ncd efg\n");
    same("Chinese anywhere, but not before what closes",
         lines("<p>你好世界你好。你", 12), "你好世界你\n好。你\n");
    same("and nothing between an accent and its letter", lines("<p>abcdefge&#x301;f", 8),
         "abcdefge\xcc\x81\nf\n");
    same("wherever a line may end", lines("<p>你好你好&#x301;。", 8), "你好你\n好\xcc\x81。\n");
    same("pre-line keeps its lines", lines("<p style='white-space:pre-line'>a  b\n c"), "a b\nc\n");
    same("pre-wrap its spaces as well", lines("<p style='white-space:pre-wrap'>a  b\n c"), "a  b\n c\n");
    same("what is hidden is not there", lines("<p>a<span hidden>b</span>c<span style='visibility:hidden'>d</span>e"),
         "ace\n");
    same("two boxes do not touch, and two words do", lines("<p><button>a</button><button>b</button>c<b>d</b>"),
         "[a] [b]cd\n");
    same("a button is one thing, whatever is in it", lines("<p><button> <div>a</div><div>b</div> </button>"), "[a b]\n");
    same("a heading is one on a line with something else, which is not in it",
         markdown("<div>a</div><div><h2 style=display:inline>One <i>two</i></h2><span><a href=/e>edit</a></span></div>b"),
         "a\n\n## One *two* [edit](https://x.org/e)\n\nb\n");
    ok("and says how much is the heading's", read("<div><h2 style=display:inline>One</h2><a href=/e>edit</a></div>")
       .blocks.at(0).own == 3 && read("<h2>One</h2>").blocks.at(0).own == 0);
    same("but not one that a paragraph begins with",
         markdown("<div><h3 style=display:inline>Name.</h3> And what there is to be said about it, which is a good deal.</div>"),
         "Name. And what there is to be said about it, which is a good deal.\n");
    same("nor one in the middle", markdown("<div>a <h3 style=display:inline>b</h3></div>"), "a b\n");
    same("a paragraph of nothing is not one", lines("<p>a<p>&nbsp;<p> <br>&nbsp;<p>b"), "a\n\nb\n");
    same("an empty page", lines(""), "");
}

static void blocks() {
    std::cout << "\nblocks:\n";

    same("headings", lines("<h1>A</h1><h2>Bc</h2><h3>D</h3>e"), "A\n═\n\nBc\n──\n\nD\n\ne\n");
    same("a list, and one in it", lines("<ul><li>a<li>b<ul><li>c</ul><li>d</ul>"),
         "• a\n• b\n  ◦ c\n• d\n");
    same("folded under itself", lines("<ul><li>one two three", 9), "• one two\n  three\n");
    same("numbers, from where it says", lines("<ol start=9><li>a<li>b<li value=20>c<li>d</ol>"),
         "9. a\n10. b\n20. c\n21. d\n");
    same("backwards", lines("<ol reversed><li>a<li>b</ol>"), "2. a\n1. b\n");
    same("and letters", lines("<ol type=a start=26><li>a<li>b</ol><ol type=I start=4><li>c</ol>"),
         "z. a\naa. b\n\nIV. c\n");
    same("a list with no markers has none", lines("<ul style='list-style:none'><li>a<ul style='list-style:none'><li>b</ul></ul>"),
         "a\n  b\n");
    same("an item of single paragraphs is not spread out", lines("<ul><li><p>a</p><li><p>b</p></ul>"), "• a\n• b\n");
    same("and one of two is", lines("<ul><li><p>a<p>b<li>c</ul>"), "• a\n\n  b\n\n• c\n");
    same("a quotation, down its side", lines("<blockquote><p>a<p>b<ul><li>c</ul></blockquote>d"),
         "│ a\n│\n│ b\n│\n│ • c\n\nd\n");
    same("terms", lines("<dl><dt>a<dd>b<dt>c<dd>d</dl>"), "a\n    b\nc\n    d\n");
    same("code is not folded, and its tabs are where they were",
         lines("<pre>int a;\n\tb  = 'cccccccccccc';\n\n</pre>", 12), "int a;\n        b  = 'cccccccccccc';\n");
    same("with a line to each of its lines, however it says so",
         lines("<pre><code><div>a</div><div>b</div></code></pre>"), "a\nb\n");
    same("a closed <details> says so and is open", lines("<details><summary>a</summary>b</details>"),
         "▾ a\nb\n");
    same("very deep is not all margin", lines(times("<blockquote>", 100) + "a b", 16), "│ │ │ │ a b\n");
}

static void rows_and_tables() {
    std::cout << "\nrows and tables:\n";

    same("a menu is on one line", lines("<ul style='display:flex'><li><a href=a>A</a><li><a href=b>B</a></ul>"), "A · B\n");
    same("and columns of a page are not",
         lines("<div style='display:flex'><div><h2>a</h2>b</div><div><p>c<p>d</div></div>"),
         "a\n─\n\nb\n\nc\n\nd\n");
    same("nor are long things in a row", lines("<div style='display:flex'><div>" + times("a ", 40) + "</div><div>b</div>", 100),
         times("a ", 39) + "a\nb\n");
    same("a table",
         lines("<table><caption>T<tr><th>ab<th>c<tr><td>d<td>e f<tr><td>g</table>"),
         "T\nab  c\n──  ───\nd   e f\ng\n");
    same("folded in its columns", lines("<table><tr><td>a<td>one two three four<tr><td>b<td>c</table>", 16),
         "a  one two three\n   four\nb  c\n");
    same("cells across several, and down",
         lines("<table><tr><td colspan=2>ab<td>c<tr><td rowspan=2>d<td>e<td>f<tr><td>g<td>h</table>"),
         "ab    c\nd  e  f\n   g  h\n");
    same("columns that only have cells across them",
         lines("<table><tr><th colspan=2>name<th>b<tr><td colspan=2>longer<td>c</table>"),
         "name    b\n──────  ─\nlonger  c\n");
    same("a list, if there is no room for it",
         lines("<table><tr><th>one<th>two<th>three<tr><td>aaaaaaaaaaaa<td>bbbbbbbbbbbb<td>cccccccccccc</table>", 20),
         "one: aaaaaaaaaaaa\ntwo: bbbbbbbbbbbb\nthree: cccccccccccc\n");
    same("one a page is laid out in is not a table",
         lines("<table><tr><td><h1>a</h1><td><table><tr><td>b<td>c<tr><td>d<td>e</table></table>"),
         "a\n═\n\nb  c\nd  e\n");
}

static void what_is_not_text() {
    std::cout << "\nwhat is not text:\n";

    same("a picture says what the page says of it", lines("<p>a <img src=x alt='a  cat'> <img src=y alt=''><img src=z>b"),
         "a [a cat] b\n");
    same("a form", lines("<p><input value=v> <input placeholder=p> <input> <input type=hidden value=h><input type=radio checked>"
                         " <input type=checkbox> <select><option>a<option selected>b</select> <input type=submit>", 60),
         "[v] [p] [____] (•) [ ] [b ▾] [Submit]\n");
    same("digits above and below the line", lines("<p>H<sub>2</sub>O 10<sup>-3</sup> e<sup>x</sup> x<sub>i</sub> 1<sup>st</sup> a<sup>[1]</sup>"),
         "H₂O 10⁻³ e^x xᵢ 1st a[1]\n");
    same("more digits than are looked at", lines("<p>a<sup>" + times("1", 40) + "b</sup>", 60), "a^" + times("1", 40) + "b\n");
    same("a formula", lines("<p><math><mfrac><mrow><mi>a</mi><mo>+</mo><mi>b</mi></mrow><msup><mi>c</mi><mn>2</mn></msup></mfrac></math>"),
         "(a+b)/c^2\n");
    same("a reading", lines("<p><ruby>漢<rp>(</rp><rt>kan</rt><rp>)</rp></ruby>"), "漢(kan)\n");
    same("a drawing has a name or nothing", lines("<p>a<svg><title>T</title><text>u</text></svg><svg><text>v</text></svg>"),
         "a[T]\n");

    const page::content c = read("<p><a href=/x><svg></svg></a><a href=/y aria-label=Y><i></i></a><a href=#z aria-label=Z></a>"
                                 "<h2>h<a href=#h>¶</a></h2>");
    same("a link with nothing in it says what it is called", page::text(page::lines(c, 40)), "Y\n\nh\n─\n");
}

static void links() {
    std::cout << "\nlinks:\n";

    page::options o;
    o.base = "https://x.org/d/p";

    const page::content c = read("<base href=../e/><p id=top><a href=f>a <b>b</b></a> <a href='#g'>c</a> <a href=f>d</a>"
                                 " <a href=' java\nscr\tipt:x()'>e</a> <a href=data:text/html,x>f</a> <a>g</a><h2 id=g>h</h2>", o);

    ok("are whole, and each once", c.links == std::vector<std::string>{ "https://x.org/e/f", "https://x.org/e/#g" },
       c.links.empty() ? "" : c.links[0]);
    ok("what is not a place is not one", c.blocks[0].text.back().link == -1 && c.blocks[0].text.back().text == " e f g",
       c.blocks[0].text.back().text);
    ok("a block knows what it is called", c.blocks[0].names == std::vector<std::string>{ "top" } &&
       c.blocks[1].names == std::vector<std::string>{ "g" });

    // Folded in the middle of one, both halves are it.
    const std::vector<page::line> l = page::lines(read("<p>aaa <a href=x:y>bbb ccc</a>"), 8);
    ok("a link in two lines is one in each", l.size() == 2 && l[0].text.back().link == 0 && l[1].text[0].link == 0);
    ok("and a line knows its block", page::lines(c, 40).back().from == 1);
}

static void only_the_main_part() {
    std::cout << "\nonly the main part:\n";

    page::options o;
    o.main = true;

    const auto main = [&o](const std::string& s) { return page::text(page::lines(read(s, o), 40)); };

    same("<main>", main("<nav>a</nav><main>b</main>c"), "b\n");
    same("or what says it is", main("a<div role=main>b</div>"), "b\n");
    same("or the only article", main("a<article>b<article>c</article></article>"), "b\nc\n");
    same("but not one of several", main("a<article>b</article><article>c</article>"), "a\nb\nc\n");
    same("without the menus that are in it", main("<main><nav>a</nav><h3>b</h3><div role=navigation>c</div><aside>d<nav>e</nav></aside>f</main>"),
         "b\n\nd\nf\n");
    same("unless they are what there is", main("a<main><nav><p>b<p>c</nav></main>"), "b\n\nc\n");
    same("and all of them, if there is no main part", main("<nav>a</nav><p>b"), "a\n\nb\n");
    same("nor one that is empty, or hidden", main("a<main> <img></main>"), "a\n");
    same("", main("a<main hidden>b</main>"), "a\n");
}

static void what_is_for_getting_about() {
    std::cout << "\nwhat is for getting about:\n";

    const page::content c = read(
        "<header><p>logo<nav aria-label=' Site  menu '><p>one<p>two</nav></header>"
        "<h2 id=t>On this <b>page</b></h2><div role=navigation aria-labelledby=t><p>three</div>"
        "<main><header><p>not one</header><nav role=presentation><p>nor this</nav>"
        "<article><footer><p>nor this</footer></article></main>"
        "<aside><p>beside<header><p>not one</header></aside>"
        "<div role=contentinfo><p>four</div><p>after");

    typedef page::region::kind kind;

    std::string got;

    for(const page::block& b : c.blocks) {
        std::string in;

        for(int r = b.region; r >= 0; r = c.regions[std::size_t(r)].within) {
            const page::region& g = c.regions[std::size_t(r)];

            in += std::string(1, g.type == kind::navigation ? 'n' : g.type == kind::header ? 'h' :
                              g.type == kind::footer ? 'f' : 'a') + (g.label.empty() ? "" : "(" + g.label + ")");
        }

        got += b.text[0].text + ":" + in + " ";
    }

    ok("each block knows which it is in, and that in which",
       got == "logo:h one:n(Site menu)h two:n(Site menu)h On this : three:n(On this page) not one: nor this: "
              "nor this: beside:a not one:a four:f after: ", got);

    same("and it is all still there", lines("<nav><p>a</nav><p>b"), "a\n\nb\n");

    page::options o;
    o.main = true;

    ok("the main part has no header but its own",
       read("<body><main><header><p>a</header></main>", o).blocks.at(0).region == -1);
    same("a menu's button is not a box to tick", lines("<p><input type=checkbox role=button>menu <input type=checkbox>"),
         "menu [ ]\n");
}

/** Six lines of a box, and as much text as is asked for. */
static std::string with_a_box(const std::string& style, int words, const std::string& more = "") {
    return "<p>before<div style='" + style + "'>" + times("<p>box box box box box box box</p>", 3) + "</div>" + more +
        "<p>" + times("text ", words);
}

static std::string beside(const std::string& s, std::size_t width = 80, std::size_t room = 0) {
    return page::text(page::lines(read(s), width, room));
}

/** Whether there is a box beside anything. */
static bool boxed(const std::string& s, std::size_t width = 80, std::size_t room = 0) {
    for(const page::line& l : page::lines(read(s), width, room)) if(l.boxed) return true;
    return false;
}

static void side_by_side() {
    std::cout << "\nside by side:\n";

    const std::string text = times("word ", 60);

    same("what floats right is beside what comes after it, and what is after that is not",
         beside("<p>before<table style=float:right><tr><th>Made by<td>Somebody<tr><th>In<td>1992<tr><th>Written in<td>C"
                "<tr><th>Kind<td>Browser<tr><th>Licence<td>One of several there are</table><p>" + times("word ", 40) +
                "<p>after it, and as wide as there is room for, which is a good deal more than there was"),
         "before\n"
         "\n"
         "word word word word word word word word word  │ Made by     Somebody\n"
         "word word word word word word word word word  │ In          1992\n"
         "word word word word word word word word word  │ Written in  C\n"
         "word word word word word word word word word  │ Kind        Browser\n"
         "word word word word                           │ Licence     One of several there\n"
         "                                              │             are\n"
         "\n"
         "after it, and as wide as there is room for, which is a good deal more than there\n"
         "was\n");

    same("and what floats left is on the left of it",
         beside("<div style=float:left>" + times("<p>some of what is in a box</p>", 3) + "<p>and a little more</div><p>" + times("word ", 60), 70),
         "some of what is in a box │ word word word word word word word word\n"
         "                         │ word word word word word word word word\n"
         "some of what is in a box │ word word word word word word word word\n"
         "                         │ word word word word word word word word\n"
         "some of what is in a box │ word word word word word word word word\n"
         "                         │ word word word word word word word word\n"
         "and a little more        │ word word word word word word word word\n"
         "                           word word word word\n");

    ok("a box is where the page has it, for a model",
       page::markdown(read(with_a_box("float:right", 100))).text ==
       page::markdown(read(with_a_box("", 100))).text);

    ok("it may have what the text does not", [] {
        for(const page::line& l : page::lines(read(with_a_box("float:right", 100)), 60, 120))
            if(l.boxed) return l.beside_at == 63;
        return false;
    }());

    ok("there is one", boxed(with_a_box("float:right", 100)));
    ok("not if there is no room to read in", !boxed(with_a_box("float:right", 100), 50) && !boxed(with_a_box("float:right", 100), 8));
    ok("nor if there is some, and not enough", !boxed(with_a_box("float:right", 100), 60) && boxed(with_a_box("float:right", 100), 72));
    ok("nor if there is next to nothing to go beside", !boxed(with_a_box("float:right", 5)) && !boxed(with_a_box("float:right", 0)));
    ok("nor code it would be on top of", !boxed(with_a_box("float:right", 100, "<pre>" + times("x", 70) + "</pre>")));
    ok("nor two in a row", !boxed("<div style=float:left>" + times("<p>box box box box box box box</p>", 9) + "</div><div style=float:left>"
                                  + times("<p>box box box box box box box</p>", 9) + "</div>"));
    ok("a menu is text like another, on either side", boxed(with_a_box("float:right", 0, "<nav><p>" + times("text ", 100) + "</nav>")) &&
       boxed("<nav style=float:right>" + times("<p>box box box box box box box</p>", 3) + "</nav><p>" + text));
    ok("there is none in a list, or a flex", !boxed("<ul><li>" + with_a_box("float:right", 100) + "</ul>") &&
       !boxed("<div style=display:flex><div>a</div>" + with_a_box("float:right", 100).substr(9) + "</div>"));

    same("and one that is not has all of its own",
         lines("<div style=float:right><ul>" + times("<li>box box box box box</li>", 5) + "</ul></div><ol><li>text</ol>", 60),
         times("• box box box box box\n", 5) + "\n1. text\n");
    same("a letter that floats is still the first of a word", lines("<p><span style=float:left>O</span>nce"), "Once\n");
    same("and a number at the end of a line on it", lines("<ul><li>Item <span style=float:right>12</span></ul>"), "• Item 12\n");
    same("a long one in a sentence is not in it", lines("<p>a <span style=float:right>" + times("b", 90) + "</span> c", 100),
         "a\n" + times("b", 90) + "\nc\n");

    // In a random page, everything is there once and nothing is on top of it.
    static const std::vector<std::string> TAGS = {
        "div style=float:left", "div style=float:right", "table style=float:right", "tr", "td", "th", "p", "p", "p", "div", "h2", "ul", "li",
        "blockquote", "nav", "pre", "section", "span style=float:left", "a href=/x", "hr"
    };

    std::mt19937 rng(398);
    int lost = 0, over = 0, order = 0, boxes = 0;

    for(int i = 0; i < 3000; i++) {
        std::string s;
        int count = 0;

        for(unsigned int n = 20 + rng() % 40; n > 0; n--) {
            const std::string& tag = TAGS[rng() % TAGS.size()];

            if(rng() % 3 == 0) s += "</" + tag.substr(0, tag.find(' ')) + ">";
            else s += "<" + tag + ">";

            for(unsigned int w = rng() % 30; w > 0 && count < 676; w--, count++)
                s += "w" + std::string(1, char('a' + count / 26)) + std::string(1, char('a' + count % 26)) + "z ";
        }

        const page::content c = read(s);
        const std::size_t width = 30 + rng() % 70, room = width + rng() % 60;

        std::string main, side;
        std::size_t last = 0;
        bool any = false;

        for(const page::line& l : page::lines(c, width, room)) {
            const auto columns = [](const page::pieces& all) {
                std::size_t n = 0;
                for(const page::piece& p : all) n += jlib::util::utf8_columns(p.text);
                return n;
            };

            for(const page::piece& p : l.text) for(const char ch : p.text) if(ch >= 'a' && ch <= 'z') main += ch;
            for(const page::piece& p : l.beside) for(const char ch : p.text) if(ch >= 'a' && ch <= 'z') side += ch;

            order += l.from < last;
            last = l.from;

            if(!l.boxed) { over += !l.beside.empty(); continue; }

            any = true;
            order += c.blocks[l.beside_from].box < 0;
            over += columns(page::join(l).all) > room;
            over += l.beside_at > l.text_at ? columns(l.text) + 3 > l.beside_at : columns(l.beside) + 3 > l.text_at;
        }

        boxes += any;

        for(int w = 0; w < count; w++) {
            const std::string word = "w" + std::string(1, char('a' + w / 26)) + std::string(1, char('a' + w % 26)) + "z";

            // A table that is a list says its headings again.
            if((main + "." + side).find(word) == std::string::npos) { lost++; break; }
        }
    }

    ok("in 3,000 pages, with boxes in a good many", boxes > 100, std::to_string(boxes));
    ok("nothing is lost", lost == 0, std::to_string(lost));
    ok("nothing is on top of anything", over == 0, std::to_string(over));
    ok("and it is all in order", order == 0, std::to_string(order));
}

/** What sending the only form there is comes to: a URL, and what is sent to it. */
static std::string sent(const std::string& s, int pressed = -1, const std::string& where = "https://x.org/d/p?q=1#f") {
    page::options o;
    o.base = where;

    const page::content c = read(s, o);
    const page::submission all = page::submit(c, c.fields, 0, pressed);

    return !all.problem.empty() ? "cannot: " + all.problem : (all.post ? "POST " : "") + all.url + (all.post ? " " + all.body : "");
}

static void forms() {
    std::cout << "\nforms:\n";

    same("what is sent is all that has a name, in order, shown or not",
         sent("<form action=/go><input name=a value=1><input type=hidden name=b value=2><input value=3><p style=display:none>"
              "<input name=c value=4></p><textarea name=d>\n5\n6</textarea></form>") + "\n",
         "https://x.org/go?a=1&b=2&c=4&d=5%0D%0A6\n");
    same("but for what is turned off, or not on",
         sent("<form action=/go><input name=a disabled value=1><fieldset disabled><input name=b value=1></fieldset>"
              "<input type=checkbox name=c><input type=checkbox name=d checked><input type=radio name=e value=1>"
              "<input type=radio name=e value=2 checked><input type=file name=f><input type=reset name=g value=r>"
              "<button type=button name=h value=1>x</button><input name=i value=z></form>") + "\n",
         "https://x.org/go?d=on&e=2&i=z\n");
    same("a choice is what is on, and the first if nothing is",
         sent("<form action=/go><select name=a><option value=1>x<option selected>two<option value=3 selected>y</select>"
              "<select name=b><option disabled>no<option>first</select><select name=c multiple><option selected>p<option>q<option selected>r</select>"
              "<select name=d multiple><option>n</select></form>") + "\n",
         "https://x.org/go?a=3&b=first&c=p&c=r\n");

    const std::string two = "<form action=/go><input name=q value=x><button name=how value=a>A</button>"
        "<input type=submit name=how value=B><input type=image name=i alt=I><input type=submit value=C formaction=/other formmethod=post></form>";

    ok("a button only if it was pressed", sent(two) == "https://x.org/go?q=x" && sent(two, 1) == "https://x.org/go?q=x&how=a" &&
       sent(two, 2) == "https://x.org/go?q=x&how=B" && sent(two, 3) == "https://x.org/go?q=x&i.x=0&i.y=0", sent(two, 1));
    ok("which may send it somewhere else", sent(two, 4) == "POST https://x.org/other q=x", sent(two, 4));

    same("everything is in its place", sent("<form action='/go?old=1#there' method=POST><input name='a b&=' value='c+d/é*-._~'></form>") + "\n",
         "POST https://x.org/go?old=1 a+b%26%3D=c%2Bd%2F%C3%A9*-._%7E\n");
    ok("one that does not say goes to where it is", sent("<form><input name=a value=1></form>") == "https://x.org/d/p?a=1" &&
       sent("<form method=post><input name=a value=1></form>") == "POST https://x.org/d/p?q=1 a=1");
    ok("by what the page says its links are from", sent("<base href=/e/f><form action=g><input name=a value=1></form>") == "https://x.org/e/g?a=1");

    same("one written into a table still has what is in the table",
         sent("<table><form action=/go><tr><td><input name=a value=1><tr><td><input type=submit></form></table>") + "\n",
         "https://x.org/go?a=1\n");
    same("one that says whose it is is that one's, from anywhere",
         sent("<input name=a value=1 form=f><form id=f action=/go></form><form id=g><input name=b value=2 form=f><input name=c value=3></form>") + "\n",
         "https://x.org/go?a=1&b=2\n");

    ok("what cannot be sent says why", sent("<form method=post enctype=multipart/form-data><input name=a></form>").find("cannot: ") == 0 &&
       sent("<form method=dialog></form>").find("cannot: ") == 0 && page::submit(page::content(), {}, -1).problem != "");

    page::options o;
    o.base = "https://x.org/";

    const page::content c = read(
        "<label for=x>By  id</label><input id=x><label>Round it <input></label><input aria-label=Said><input placeholder=Hint><input name=last>"
        "<form role=search><input name=n></form><input type=search name=m><form><input name=q></form><form><input type=search name=z></form>"
        "<input type=password value=secret><p><input name=long value='" + times("x", 60) + "'>", o);

    std::string labels;
    for(const page::field& f : c.fields) labels += f.label + (f.search ? "!" : "") + ",";

    ok("what they are called, and which are to search with", labels.find("By id,Round it,Said,Hint,last,n!,m,q!,z!,") == 0, labels);
    ok("a password is not shown, nor all of what is long", lines("<input type=password value=secret>") == "[******]\n" &&
       lines("<input value='" + times("x", 60) + "'>", 80) == "[" + times("x", 40) + "…]\n");

    const page::content p = read("<p>a <input name=b value=c> <button>go <b>now</b></button>", o);
    std::string which;
    for(const page::piece& x : p.blocks.at(0).text) which += x.text + "=" + std::to_string(x.field) + ";";
    ok("and the text knows which is which", which == "a =-1;[c]=0; =-1;[go =1;now=1;]=1;", which);

    ok("ten thousand are enough", read(times("<input>", 12000)).fields.size() == 10000 &&
       read("<select>" + times("<option>a", 60000) + "</select><select><option>b</select>").fields.at(1).options.empty());
}

static void pictures() {
    std::cout << "\npictures:\n";

    page::options o;
    o.base = "https://x.org/d/p";

    const auto urls = [&o](const std::string& s) {
        std::string out;
        for(const page::picture& p : read(s, o).pictures) out += p.url + (p.text.empty() ? "" : "(" + p.text + ")") + " ";
        return out;
    };

    same("where each is, and what is said of it", urls("<img src=a.png alt='An  A'><img src=//y.org/b.jpg alt=''><img alt=none>") + "\n",
         "https://x.org/d/a.png(An A) https://y.org/b.jpg \n");
    same("not one that is there to count", urls("<img src=a.png width=1 height=1><img src=b.png height=0><img src=c.png width=2>") + "\n", "\n");
    same("nor one that is in the page itself, or for a script", urls("<img src='data:image/png;base64,AA'><img src='javascript:x'>") + "\n", "\n");
    same("the one that a script would put there", urls("<img src='data:image/gif;base64,AA' data-src=real.jpg><img data-srcset='s.jpg 1x'>") + "\n",
         "https://x.org/d/real.jpg https://x.org/d/s.jpg \n");
    same("the smallest that is large enough, of several", urls(
         "<img srcset='a.jpg 100w, b.jpg 640w, c.jpg 2000w'><img srcset='a.jpg 100w, b.jpg 300w'><img srcset='c.jpg 1x, d.jpg 2x'>"
         "<img srcset=' e.jpg , f.jpg 2x'><img srcset='g,h.jpg 500w,i.jpg 450w'>") + "\n",
         "https://x.org/d/b.jpg https://x.org/d/b.jpg https://x.org/d/c.jpg https://x.org/d/e.jpg https://x.org/d/i.jpg \n");

    const page::content c = read("<p>a <img src=a.png alt='an a'> and <a href=/l><img src=b.png alt='a b'> more</a>", o);
    std::string which;
    for(const page::piece& p : c.blocks.at(0).text) which += p.text + "=" + std::to_string(p.picture) + "," + std::to_string(p.link) + ";";
    ok("and the text knows which is which", which == "a =-1,-1;an a=0,-1; and =-1,-1;a b=1,0; more=-1,0;", which);

    const std::string quiet = "<p>x<img src=a.png><img src=b.png alt=''><img src=c.png width=20><figure><img src=d.png alt=''>y</figure>";
    same("one that nothing is said of is not in the text", page::text(page::lines(read(quiet, o), 60)), "x\n\ny\n");
    o.pictures = true;
    same("unless somebody may ask to see it", page::text(page::lines(read(quiet, o), 60)), "x[picture]\n\n[picture]y\n");

    page::content room;
    page::block b;
    b.type = page::block::kind::space;
    b.level = 3;
    room.blocks.push_back(b);
    ok("a space is so many lines with nothing in them", page::text(page::lines(room, 40)) == "\n\n\n" && page::markdown(room).text.empty());
}

static void as_markdown() {
    std::cout << "\nas Markdown:\n";

    same("looks", markdown("<p>a <b>b </b><i>c</i> <code>d*e</code> <s>f</s> <b><i>g</i></b>"),
         "a **b** *c* `d*e` ~~f~~ ***g***\n");
    same("links, whole or short", markdown("<p><a href=../a>b <b>c</b></a> <a href=#d>e</a> <a href='f(g)'>h</a> <a href=/>https://x.org/</a>"),
         "[b **c**](https://x.org/a) [e](#d) [h](<https://x.org/d/f(g)>) <https://x.org/>\n");
    same("headings", markdown("<h1>a <b>b</b></h1><h3>c<br>d</h3>"), "# a b\n\n### c d\n");
    same("lists", markdown("<ul><li>a<li>b<ol><li>c</ol></ul><p>d"), "- a\n- b\n  1. c\n\nd\n");
    same("a paragraph after a block is apart from it", markdown("<div>a</div><div>b</div>"), "a\n\nb\n");
    same("terms", markdown("<dl><dt>a<dd>b</dl>"), "a\n: b\n");
    same("a quotation", markdown("<blockquote><p>a<br>b<p>c</blockquote>"), "> a  \n> b\n>\n> c\n");
    same("code, to the byte", markdown("<pre class='x language-c++'>\n\ta  *b*  \n\n```\n&lt;c>\n</pre>"),
         "````c++\n\ta  *b*  \n\n```\n<c>\n````\n");
    same("in an item", markdown("<ul><li>a<pre>b\n\n c</pre></ul>"), "- a\n\n  ```\n  b\n  \n   c\n  ```\n");
    same("a backtick in code", markdown("<p><code>a`b</code> <code>`</code>"), "``a`b`` `` ` ``\n");
    same("a table", markdown("<table><tr><th>a<th>b|c<tr><td>d<br>e<td></table>"),
         "| a | b\\|c |\n| --- | --- |\n| d<br>e | |\n");
    same("one with no headings", markdown("<table><tr><td>a<td>b<tr><td colspan=2>c</table>"),
         "| | |\n| --- | --- |\n| a | b |\n| c | |\n");
    same("what would be something else", markdown("<p># a<p>1. b<p>- c<p>2*3*4<p>a_b_c<p>#d<p>---"),
         "\\# a\n\n1\\. b\n\n\\- c\n\n2\\*3\\*4\n\na_b_c\n\n#d\n\n\\---\n");
    same("a picture", markdown("<p><a href=/><img alt=x></a>"), "[[image: x]](https://x.org/)\n");
}

static void numbered_links() {
    std::cout << "\nlinks by number:\n";

    page::options o;
    o.base = "https://x.org/d/p?q";

    const page::content c = read("<h2>About <a href=/a>one</a></h2><p><a href=/b>two <b>bold</b></a>, <a href=/a>one again</a> and <a href=#n>here</a>[1]"
                                 " <a href=https://x.org/c>https://x.org/c</a><table><tr><th>k<th>l<tr><td><a href=/b>v</a><td>w<tr><td>x<td>y<tr><td>z<td>z</table>", o);

    same("the address is somewhere else, and one here is only text", page::markdown(c, 0, std::string::npos, page::addresses::numbered).text,
         "## About [one][1]\n\n[two **bold**][2], [one again][1] and here[1] <https://x.org/c>\n\n| k | l |\n| --- | --- |\n| [v][2] | w |\n| x | y |\n| z | z |\n");
    ok("which is what the page has in that place", c.links.at(0) == "https://x.org/a" && c.links.at(1) == "https://x.org/b");
    ok("and is as it was if nobody asks", page::markdown(c).text.find("[one](https://x.org/a)") != std::string::npos);
    ok("a part of the same page is known", page::part_of(c, "https://x.org/d/p?q#n") == "#n" && page::part_of(c, "https://x.org/d/p#n").empty() &&
       page::part_of(c, "https://x.org/a").empty());
}

static void a_part_at_a_time() {
    std::cout << "\na part at a time:\n";

    std::string s;
    for(int i = 0; i < 50; i++) s += "<ol><li>item " + std::to_string(i) + "<p>more<pre>c\nd</pre></ol>";

    const page::content c = read(s);

    std::string all;
    std::size_t at = 0, parts = 0, most = 0;

    do {
        const page::portion p = page::markdown(c, at, 300);
        if(!all.empty()) all += "\n";
        all += p.text;
        at = p.next;
        parts++;
        most = std::max(most, p.text.size());
    } while(at && parts < 100);

    same("together they are the whole of it", all, page::markdown(c).text);
    ok("none is more than was asked", most <= 300 && parts > 5, std::to_string(parts) + " of up to " + std::to_string(most));
    ok("but for one block that is by itself", page::markdown(read("<p>" + times("a", 500) + "<p>b"), 0, 10).next == 1);
}

/** What must not come out of a page: see page.hh. */
static bool safe(const std::string& s) {
    if(!jlib::util::utf8_valid(s)) return false;

    for(std::size_t at = 0; at < s.size(); ) {
        const char32_t c = jlib::util::utf8_decode(s, at);

        if((c < 0x20 && c != '\n' && c != '\t') || (c >= 0x7F && c < 0xA0) || (c >= 0x202A && c <= 0x202E) ||
           (c >= 0x2066 && c <= 0x2069) || (c >= 0xE000 && c <= 0xF8FF) || c >= 0xE0000)
            return false;
    }

    return true;
}

static std::string source(const std::string& s, std::size_t room, std::size_t most = 1000000) {
    return page::text(page::lines(page::source(s, most), 40, room));
}

static void what_it_is_made_of() {
    std::cout << "\nwhat it is made of:\n";

    same("just as it was written", source("<p>\n\n   a &amp;  b\t<!-- c -->\n", 60), "<p>\n\n   a &amp;  b   <!-- c -->\n");
    same("the end of a mail's line is that", source("A: b\r\n\r\nc\rd\r\n", 60), "A: b\n\nc<U+000D>d\n");
    same("what cannot be seen can be", source("a\x1b[2Jb\xe2\x80\xae" "c\xc2\xad\x7f\xf3\xa0\x81\x81", 60), "a<U+001B>[2Jb<U+202E>c<U+00AD><U+007F><U+E0041>\n");
    same("what is not UTF-8 is no letter", source("caf\xe9 x", 60), "caf\xef\xbf\xbd x\n");
    same("nothing is nothing", source("", 60), "");

    const page::content c = page::source("<U+202E>\xe2\x80\xae");
    ok("one that somebody wrote is told from one that is", c.blocks.size() == 1 && c.blocks[0].text.size() == 2 &&
       c.blocks[0].text[0].looks == page::PLAIN && c.blocks[0].text[1].looks == page::BOLD && c.blocks[0].text[0].text == c.blocks[0].text[1].text);

    same("a long line goes on in the next, as wide as there is room", source(times("x", 65) + "\ny", 60), times("x", 60) + "\nxxxxx\ny\n");
    same("wherever that is", source(times("0123456789", 5) + "x\ny", 45), times("0123456789", 4) + "01234\n56789x\ny\n");
    same("and not in the middle of a wide letter", source(times("你", 23) + "\n", 45), times("你", 22) + "\n你\n");
    same("nor for nothing", source(times("x", 45) + "\ny", 45), times("x", 45) + "\ny\n");

    const std::vector<page::line> l = page::lines(page::source(times("x", 100) + "\ny"), 40, 45);
    ok("and which do is known", l.size() == 4 && l[0].goes_on && l[1].goes_on && !l[2].goes_on && !l[3].goes_on);

    same("no more than is asked for, and how much more there is", source("0123456789", 60, 4), "0123\n\nAnd 6 more bytes, which are not shown.\n");
    ok("nor a great many lines of nothing", page::lines(page::source(times("\n", 1000000), 64000), 80).size() < 1100);
}

static void what_it_says_of_itself() {
    std::cout << "\nwhat it says of itself:\n";

    const auto said = [](const std::string& head) { return read(head + "<body><meta name=description content=late><p>x").description; };
    const std::string shared = "<meta property='og:description' content='for a link'>";

    ok("in its head, in one line", said("<meta name=Description content=' a\n  <b> &amp; c '>") == "a <b> & c", said("<meta name=Description content=' a\n  <b> &amp; c '>"));
    ok("or what it has for a link to it", said(shared) == "for a link" && said("<meta name=description content=' '>" + shared) == "for a link");
    ok("the first before the other, whichever comes first", said(shared + "<meta name=description content=one><meta name=description content=two>") == "one");
    ok("or nothing", said("<meta name=description><meta name=keywords content=no><meta content=no>").empty());

    std::string e;
    for(int i = 0; i < 1001; i++) e += "\xc3\xa9";
    ok("and no more than there is a use for", said("<meta name=description content=" + e + ">") == e.substr(0, 2000) + "\xe2\x80\xa6" &&
       said("<meta name=description content=" + e.substr(2) + ">") == e.substr(2));
}

static void a_strangers_words() {
    std::cout << "\na stranger's words:\n";

    const std::string escape = "&#27;]0;x&#7;&#x9b;31m\x1b[2J\xc2\x9b"
        "\f&#12;\rA&#x202E;B&#x2066;C&#xE0041;&#xE0042;D&#x200B;E&#xAD;F&#xE123;&#xF1234;";

    const page::content c = read("<title>" + escape + "</title><meta name=description content='" + escape + "'><body><p id=i>" + escape + "<img alt='" + escape + "'><input value='" +
                                 escape + "'><pre class='language-" + escape + "'>" + escape + "</pre><table><tr><td>" + escape +
                                 "<td>x<tr><td>y<td>z</table><a href='http://x/" + escape + "'>" + escape +
                                 "</a><button aria-label='" + escape + "'></button><select><option>" + escape + "</select>");

    const std::string all = page::text(page::lines(c, 40)) + page::markdown(c).text + c.title + c.description;

    ok("no escape gets to the terminal, however it is written", safe(all));
    ok("and what is left is the text", c.title.find("ABCDEF") != std::string::npos && c.description.find("ABCDEF") != std::string::npos, c.title);
    for(const std::string& l : c.links) ok("nor in a link", safe(l) && l.find('\x1b') == std::string::npos, l);

    // Sixteen of these can be told apart, so a row of them is a message.
    ok("a variation selector is one to a character",
       read("<p>\xe2\x9d\xa4\xef\xb8\x8f\xef\xb8\x80\xef\xb8\x81x").blocks[0].text[0].text == "\xe2\x9d\xa4\xef\xb8\x8fx");
}

static void a_page_made_to_be_expensive() {
    std::cout << "\na page made to be expensive:\n";

    // They come back, which is what is asked of them. What each would take
    // without a limit is hours.
    const auto survives = [](const std::string& what, const std::string& s) {
        const page::content c = read(s + "<p>end");
        const std::string all = page::text(page::lines(c, 80));

        ok(what, all.find("end") != std::string::npos && page::markdown(c).text.find("end") != std::string::npos,
           std::to_string(c.blocks.size()) + " blocks");
    };

    survives("quotations in quotations", times("<blockquote>x", 20000));
    survives("lists in lists", times("<ul><li>x", 20000));
    survives("rows in rows, and nothing in them", times("<div style=display:flex><div>", 500) + times("<i></i>", 50000));
    survives("tables in tables", times("<table><tr><td>x<td>", 5000));
    survives("a cell that says it is very wide", "<table>" + times("<tr><td colspan=9999999 rowspan=9999999>x<td>y", 200) + "</table>");
    survives("a table of a great many columns", "<table><tr>" + times("<td>x", 5000) + "<tr><td>y</table>");
    survives("one long word", "<p>" + times("x", 500000));
    survives("and one long line of code", "<pre>" + times("\tx", 200000) + "</pre>");
    survives("one item of a great many paragraphs", "<li>" + times("<p>x</p>", 50000));
    survives("one formula of a great many letters", "<math><mrow>" + times("<mi>x</mi>", 50000) + "</mrow></math>");
    survives("anchors in anchors", times("<a href=x><b><i>", 20000));
}

static void anything_at_all() {
    std::cout << "\nanything at all:\n";

    static const std::vector<std::string> TAGS = {
        "a href=x", "b", "i", "code", "p", "div", "span", "h1", "h3", "ul", "ol", "li", "dl", "dd", "dt", "blockquote",
        "pre", "table", "caption", "tr", "td", "th", "sup", "sub", "q", "button", "section", "details", "summary",
        "div style=display:flex", "div style=display:grid", "span style=display:inline-block", "p style=white-space:pre",
        "ul style=list-style:none", "div style=display:contents", "main", "article", "figure", "center"
    };

    std::mt19937 rng(398);

    int lost = 0, wide = 0, bad = 0, mislinked = 0;

    for(int i = 0; i < 5000; i++) {
        std::string s;
        int count = 0;

        for(unsigned int n = rng() % 50; n > 0; n--) {
            const std::string& tag = TAGS[rng() % TAGS.size()];

            switch(rng() % 6) {
            case 0: case 1: s += "<" + tag + ">"; break;
            case 2: s += "</" + tag.substr(0, tag.find(' ')) + ">"; break;
            case 3: s += rng() % 3 ? " " : rng() % 2 ? "\n" : "<br>"; break;
            // Not digits, which <sup> would have in the air.
            default: s += "w" + std::string(1, char('a' + count / 26)) + std::string(1, char('a' + count % 26)) + "z"; count++; break;
            }
        }

        const page::content c = read(s);
        const std::size_t width = 8 + rng() % 60;
        const std::vector<page::line> l = page::lines(c, width);

        std::string narrow, all = page::text(page::lines(c, 100000)), md = page::markdown(c).text;

        for(const page::line& one : l) {
            std::size_t columns = 0;

            for(const page::piece& p : one.text) {
                columns += jlib::util::utf8_columns(p.text);
                if(p.link >= int(c.links.size())) mislinked++;
                for(const char ch : p.text) if(ch >= 'a' && ch <= 'z') narrow += ch;
            }

            if(columns > width && c.blocks[one.from].type != page::block::kind::code) {
                if(++wide <= 3) std::cout << "  .. " << columns << " in " << width << ": " << s << "\n";
            }
        }

        if(!safe(all) || !safe(md)) bad++;

        // Each once, in both. In the narrow one a word may be in two halves,
        // and a table that is a list says its headings again.
        for(int w = 0; w < count; w++) {
            const std::string word = "w" + std::string(1, char('a' + w / 26)) + std::string(1, char('a' + w % 26)) + "z";
            const auto once = [&word](const std::string& in) {
                const std::size_t at = in.find(word);
                return at != std::string::npos && in.find(word, at + 1) == std::string::npos;
            };

            if(!once(all) || !once(md) || narrow.find(word) == std::string::npos) {
                if(++lost <= 3) std::cout << "  .. " << word << " in " << s << "\n" << all << "--\n" << md;
                break;
            }
        }
    }

    ok("every word that went in comes out once", lost == 0, std::to_string(lost));
    ok("no line is wider than was asked, but one of code", wide == 0, std::to_string(wide));
    ok("nothing comes out that should not", bad == 0, std::to_string(bad));
    ok("and every link is to something", mislinked == 0, std::to_string(mislinked));
}

/**
 * Each line of a paragraph once took as much memory as all of the paragraph
 * while they were made, and there was no end to what 90,000 of them took. What
 * came out was as small as it is now, so it is the most at any time that counts.
 */
static void what_lines_take() {
    std::string text;
    for(int i = 0; i < 2000; i++) text += (i ? "\nline " : "line ") + std::to_string(i);

    for(const page::block::kind type : { page::block::kind::paragraph, page::block::kind::code }) {
        page::content c;
        page::block b;

        b.type = type;
        b.text.push_back({ text, page::PLAIN, -1 });
        c.blocks.push_back(b);

        const std::size_t before = in_use;
        most_in_use = before;

        const std::size_t lines = page::lines(c, 80).size(), took = most_in_use - before;

        ok("2,000 lines of 19 KB take less than 5 MB", lines == 2000 && took < 5000000, std::to_string(took) + " bytes, " + std::to_string(lines) + " lines");
    }
}

int main() {
    what_lines_take();
    std::cout << std::unitbuf;

    paragraphs();
    blocks();
    rows_and_tables();
    what_is_not_text();
    links();
    only_the_main_part();
    what_is_for_getting_about();
    side_by_side();
    forms();
    pictures();
    as_markdown();
    numbered_links();
    a_part_at_a_time();
    what_it_is_made_of();
    what_it_says_of_itself();
    a_strangers_words();
    a_page_made_to_be_expensive();
    anything_at_all();

    // What a green run does not establish: that a real page reads well. That is
    // for somebody to look at, and they should.
    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    return failures ? 1 : 0;
}
