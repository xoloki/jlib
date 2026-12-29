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

// Somebody reading a page, without a terminal: jynx's reader (#398).

#include <jlib/apps/browser/pictures.hh>
#include <jlib/apps/browser/reader.hh>

#include <jlib/util/css.hh>
#include <jlib/util/html.hh>
#include <jlib/util/page.hh>
#include <jlib/util/utf8.hh>

#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <random>
#include <string>

namespace css = jlib::util::css;
namespace html = jlib::util::html;
namespace page = jlib::util::page;

using jlib::apps::browser::reader;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!good && !detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

static reader of(const std::string& s, std::size_t width = 40, std::size_t height = 10) {
    const html::document d = html::parse("<!DOCTYPE html>" + s);

    css::styles styles;
    for(const css::source& from : css::sources(d)) styles.add(from.text);

    page::options o;
    o.base = "https://x.org/";

    reader r(std::make_shared<const page::content>(page::read(d, styles.of(d), o)));
    r.size(width, height, width);

    return r;
}

static std::string row(const reader& r, std::size_t at) {
    std::string out;
    for(const reader::span& s : r.row(at)) out += s.text;
    return out;
}

/** What is on the screen; what is chosen in <>, and what was found in {}. */
static std::string screen(const reader& r, std::size_t height = 10) {
    std::string out;

    for(std::size_t i = r.top(); i < r.top() + height && i < r.rows(); i++) {
        for(const reader::span& s : r.row(i))
            out += s.chosen ? "<" + s.text + ">" : s.found ? "{" + s.text + "}" : s.text;
        out += "\n";
    }

    return out;
}

static std::string all(const reader& r) {
    std::string out;
    for(std::size_t i = 0; i < r.rows(); i++) out += row(r, i) + "\n";
    return out;
}

static std::string paragraphs(int n) {
    std::string out;
    for(int i = 1; i <= n; i++) out += "<p id=p" + std::to_string(i) + ">" + std::to_string(i) + "</p>";
    return out;
}

// ---------------------------------------------------------------------------

static void going_about() {
    std::cout << "\ngoing about:\n";

    reader r = of(paragraphs(50));

    ok("a paragraph and the gap after it, fifty times", r.rows() == 99, std::to_string(r.rows()));

    r.scroll(3);
    ok("down", r.top() == 3 && r.below() == 86);
    r.scroll(-5);
    ok("not past the top", r.top() == 0);
    r.page(1);
    ok("a screen less two rows", r.top() == 8);
    r.end();
    ok("the end is a full screen", r.top() == 89 && r.below() == 0);
    r.page(1);
    ok("and there is nothing after it", r.top() == 89);
    r.page(-1);
    ok("back", r.top() == 81);

    ok("to a part of it by name", r.go_to("p20") && row(r, r.top()) == "20", row(r, r.top()));
    ok("which may be encoded", of("<p id='a b'>x").go_to("a%20b"));
    ok("or not there", !r.go_to("p99") && row(r, r.top()) == "20");
    ok("the top is there without being named", r.go_to("top") && r.top() == 0);

    reader empty = of("");
    empty.page(1); empty.end(); empty.scroll(-1);
    ok("a page of nothing", empty.rows() == 0 && !empty.next() && !empty.previous() && empty.under() == -1 &&
       empty.find("x") == 0 && empty.link().empty() && !empty.unfold());
}

static void staying_there() {
    std::cout << "\nstaying there:\n";

    std::string s;
    for(int i = 0; i < 40; i++) s += "<p>number" + std::to_string(i) + " one two three four five six seven eight nine ten";

    reader r = of(s, 40, 10);

    r.go_to("nowhere");
    r.scroll(81);

    const std::string first = row(r, r.top());
    const reader::place at = r.where();

    ok("in the middle of it", first.find("number") == 0, first);

    r.size(20, 10, 20);
    ok("narrower, it is the same paragraph", row(r, r.top()) == first.substr(0, row(r, r.top()).size()), row(r, r.top()));
    r.size(100, 10, 100);
    ok("and wider", row(r, r.top()).find(first.substr(0, 9)) == 0, row(r, r.top()));
    r.size(40, 10, 40);
    ok("and as it was", row(r, r.top()) == first);

    r.home();
    r.go(at);
    ok("and somewhere can be come back to", row(r, r.top()) == first);
}

static void links() {
    std::cout << "\nlinks:\n";

    reader r = of("<p>a <a href=/1>one</a> b <a href=/2>two <b>bold</b> and quite a lot more of it than fits</a> c"
                  "<p>d <a href=/2>two again</a>" + paragraphs(20) + "<p><a href=/3>three</a>");

    ok("none to begin with", r.link().empty());
    ok("the first there is", r.next() && r.link() == "https://x.org/1");
    ok("the next, all of it, on two rows", r.next() && r.link() == "https://x.org/2" &&
       screen(r).find("b <two ><bold>< and quite a lot more of>\n<it than fits> c\n") != std::string::npos, screen(r));
    ok("the same one somewhere else is another", r.next() && screen(r).find("d <two again>") != std::string::npos, screen(r));
    ok("one that is not on the screen is gone to", r.next() && r.link() == "https://x.org/3" && r.top() > 0);
    ok("and there are no more", !r.next() && r.link() == "https://x.org/3");
    ok("the one before", r.previous() && screen(r).find("d <two again>") != std::string::npos, screen(r));

    r.home();
    r.choose(0, 3);
    r.scroll(12);
    r.next();
    ok("from where the screen is, if the chosen one is not on it", r.link() == "https://x.org/3", r.link());

    r.go_to("p20");
    r.choose_none();
    ok("backwards as well", r.previous() && r.link() == "https://x.org/3", r.link());

    r.home();
    ok("one can be pointed at", r.choose(0, 3) && r.link() == "https://x.org/1");
    ok("on its second row too", r.choose(1, 0) && r.link() == "https://x.org/2");
    ok("but not where there is none", !r.choose(0, 0) && !r.choose(1, 39) && !r.choose(2, 0) && !r.choose(99, 0));
    ok("which leaves it as it was", r.link() == "https://x.org/2");

    r.size(30, 10, 30);
    ok("still the same one when the page is folded again", r.link() == "https://x.org/2" &&
       screen(r).find("<two >") != std::string::npos, screen(r));

    reader q = of("<blockquote><p><a href=/1>a link in a quotation that goes on</a></blockquote>", 24);
    q.next();
    ok("one in a quotation is one, whatever is down its side", !q.next(), screen(q));

    reader t = of("<table><tr><th>a<th>b<tr><td><a href=/1>x</a><td><a href=/2>y</a><tr><td><a href=/2>z</a><td>w</table>");
    int n = 0;
    while(t.next()) n++;
    ok("and those in a table are each their own", n == 3, std::to_string(n));
}

static const char* const SITE =
    "<header><p>logo<nav aria-label=Main><p><a href=/1>one</a><p><a href=/2>two</a><p><a href=/3>three</a></nav></header>"
    "<nav aria-label=Contents><p><a href=#s>Section</a><p>b<p>c</nav>"
    "<nav><a href=/up>up</a></nav>"
    "<main><h1>Title</h1><p>text<h2 id=s>Section</h2><p>more</main>"
    "<footer><h2>Us</h2><p>who<p id=where>where<p>when</footer>";

static void folds() {
    std::cout << "\nfolds:\n";

    reader r = of(SITE, 40, 50);

    ok("the menus are a row each, but not one of a single thing",
       all(r) == "▸ Header (3 links)\n▸ Contents (1 link)\n\nup\n\nTitle\n═════\n\ntext\n\nSection\n───────\n\nmore\n\n▸ Footer\n",
       all(r));

    r.next();
    ok("they are chosen as links are", screen(r, 1) == "<▸ Header (3 links)>\n" && r.link().empty(), screen(r, 1));
    ok("and opened", r.unfold() && all(r).find("▾ Header\n\nlogo\n\n▸ Main (3 links)\n▸ Contents (1 link)\n") == 0, all(r));
    ok("which leaves it chosen", screen(r, 1) == "<▾ Header>\n");
    r.next();
    ok("with another in it", r.unfold() &&
       all(r).find("▾ Header\n\nlogo\n\n▾ Main\n\none\n\ntwo\n\nthree\n\n▸ Contents (1 link)\n") == 0, all(r));
    ok("and closed", r.unfold() && all(r).find("▸ Main (3 links)\n") != std::string::npos);

    const std::size_t rows = r.rows();
    r.unfold_all();
    ok("or all at once", all(r).find("▸") == std::string::npos && r.rows() > rows);
    r.unfold_all();
    ok("and back", all(r).find("▸ Header (3 links)\n▸ Contents") == 0, all(r));

    ok("a link to what is in one opens it", r.go_to("where") && all(r).find("▾ Footer\n\nUs\n──\n\nwho\n\nwhere\n") != std::string::npos,
       all(r));

    std::string h;
    for(const reader::heading& x : r.headings()) h += std::to_string(x.level) + x.text + " ";
    ok("the headings are the page's, and not a menu's", h == "1Title 2Section ", h);

    reader s = of(SITE, 40, 5);
    ok("a place after some that are folded is where it is", s.go_to("s") && row(s, s.top()) == "Section", row(s, s.top()));

    reader one = of("<p>text<nav aria-label='A menu whose name goes on for more than there is room for'><p>a<p>b<p>c</nav>"
                    "<p><a href=/x>x</a>", 20, 1);
    one.next();
    ok("a fold is gone to, and not the gap above it", row(one, one.top()).find("▸ A menu") == 0, row(one, one.top()));
    one.next();
    ok("one with a long name is one", one.link() == "https://x.org/x", screen(one));

    ok("a header with the title in it is not folded",
       all(of("<header><h1>Title</h1><p>a<p>b<p>c</header><p>d")).find("Title") == 0);
    ok("nor is what is all there is", all(of("<nav><p>a<p>b<p>c</nav>")) == "a\n\nb\n\nc\n");
    ok("nor what is beside the text", all(of("<aside><p>a<p>b<p>c</aside><p>d")) == "a\n\nb\n\nc\n\nd\n");
}

static void headings() {
    std::cout << "\nheadings:\n";

    reader r = of("<p>before<h1>A</h1>" + paragraphs(20) + "<h2>B\n c</h2>" + paragraphs(20) + "<h2>D</h2>" + paragraphs(20));

    ok("under none to begin with", r.under() == -1 && r.headings().size() == 3 && r.headings()[1].text == "B c");
    r.go_to_heading(1);
    ok("one can be gone to", row(r, r.top()) == "B c" && r.under() == 1, row(r, r.top()));
    r.scroll(9);
    ok("and is what is under it", r.under() == 1);
    r.end();
    ok("until the next", r.under() == 2);
}

static void looking() {
    std::cout << "\nlooking for something:\n";

    reader r = of("<p>The Spice must flow<p>one two three four five six seven SPICE must be here"
                  + paragraphs(30) + "<blockquote>one two three four five the spice must</blockquote><nav><p>spice<p>b<p>c</nav>");

    ok("capitals or not, across lines, and not in what is folded", r.find("spice  must ") == 3, std::to_string(r.found()));
    ok("all of it, wherever it goes on", screen(r, 5).find("The {Spice must} flow\n") == 0 &&
       screen(r, 5).find("seven {SPICE}\n{must} be here") != std::string::npos, screen(r, 5));
    ok("it is at the first", r.finding() == 1);
    ok("the next", r.again(true) && r.finding() == 2);
    ok("and the next is gone to, past the side of a quotation", r.again(true) && r.finding() == 3 && r.top() > 20 &&
       screen(r).find("{spice must}") != std::string::npos, screen(r));
    ok("round again", r.again(true) && r.finding() == 1 && r.top() == 0);
    ok("and backwards", r.again(false) && r.finding() == 3);

    r.size(20, 10, 20);
    ok("they are there at another width", r.found() == 3 && r.finding() == 3);

    ok("from where the screen is", (r.home(), r.scroll(12), r.find("spice")) == 3 && r.finding() == 3,
       std::to_string(r.finding()));
    ok("what is not there is not", r.find("melange") == 0 && !r.again(true) && r.finding() == 0);
    ok("nor is nothing", r.find("  ") == 0 && screen(r).find("{") == std::string::npos);
}

static void wide_code() {
    std::cout << "\nwide code:\n";

    reader r = of("<p>text<pre>0123456789abcdefghij你好xyz0123\nshort<a href=/1>x</a>            <a href=/2>far</a></pre>", 10, 10);

    bool cut = false;

    std::string s;
    for(const reader::span& x : r.row(2, &cut)) s += x.text;
    ok("as much as there is room for, and that there is more", s == "0123456789" && cut, s);

    r.row(0, &cut);
    ok("and not where there is not", !cut);

    r.sideways(5);
    ok("along", row(r, 2) == "56789abcde" && row(r, 3) == "x         ", row(r, 3));
    r.sideways(16);
    ok("half a wide one is a space", row(r, 2) == " 好xyz0123", row(r, 2));
    r.sideways(100);
    ok("no further than the end", row(r, 2) == " 好xyz0123", row(r, 2));
    r.sideways(-100);
    ok("and back", row(r, 2) == "0123456789");

    ok("a link that is out of sight that way is gone to", r.next() && r.next() && screen(r).find("<far>") != std::string::npos,
       screen(r));
    r.sideways(-100);
    ok("and so is what is found", r.find("好xyz") == 1 && screen(r).find("{好xyz}") != std::string::npos, screen(r));

    r.sideways(-100);
    r.size(10, 10, 60);
    ok("it may use more room than text does", row(r, 2) == "0123456789abcdefghij你好xyz0123");
}

static void what_it_is_made_of() {
    std::cout << "\nwhat it is made of:\n";

    reader r(std::make_shared<const page::content>(page::source("0123456789abcdefghij\nklm")));
    r.size(12, 10, 12);

    ok("a long line is folded", all(r) == "0123456789ab\ncdefghij\nklm\n", all(r));
    ok("and words are found where that breaks them", r.find("9abcd") == 1 && screen(r).find("{9ab}\n{cd}efghij") != std::string::npos, screen(r));
    ok("but not where a line ends", r.find("ijkl") == 0 && r.find("ij kl") == 1);
}

static void beside_the_text() {
    std::cout << "\nbeside the text:\n";

    const std::string page =
        "<h1>Title</h1><table style=float:right><caption>Facts</caption>"
        "<tr><th>Made by<td><a href=/who>Somebody or other whose name is long</a><tr><th>In<td><a href=/year>1992</a>"
        "<tr><th>Kind<td>Browser<tr><th>Known for<td>the spice<tr><th>Seen in<td>terminals of all kinds</table>"
        "<p>word word word word word word word word word <a href=/one>a link that goes on to the next row</a> word word "
        "word word word word word word word word word word word word word the spice must word word word "
        "<a href=/two>two</a><p id=beside>1<p>2<p id=after><a href=/three>three</a>" + paragraphs(30);

    reader r = of(page, 80, 40);

    ok("it is there", screen(r).find(" │ Facts") != std::string::npos && row(r, 3).find("word word") == 0, screen(r, 14));

    std::string order;
    while(r.next()) order += r.link().substr(r.link().rfind('/')) + " ";
    ok("the links of the text, those of the box, and those below", order == "/one /two /who /year /three ", order);

    r.previous(); r.previous();
    ok("one in the box is all of it and no more, on however many rows", r.link() == "https://x.org/who" &&
       screen(r).find("<Somebody or other>\n") != std::string::npos && screen(r).find("<whose name is long>\n") != std::string::npos,
       screen(r, 14));
    r.previous(); r.previous();
    ok("and so is one in the text", r.link() == "https://x.org/one" && screen(r).find("word <a>   │ Facts\n<link that goes on to the next row> word word word │ Made by    Some") != std::string::npos, screen(r, 14));

    ok("one in the box can be pointed at", r.choose(4, 64) && r.link() == "https://x.org/who" && !r.choose(4, 50) &&
       !r.choose(4, 49) && r.choose(4, 2) && r.link() == "https://x.org/one", r.link());

    ok("a phrase is found in each, and not across the two", r.find("the spice") == 2 && r.find("word made by") == 0 &&
       r.find("terminals of all kinds") == 1, std::to_string(r.found()));
    ok("wherever it goes on", r.find("on to the next row word") == 1 && screen(r).find("{") != std::string::npos, screen(r, 14));

    r.find("");
    r.go_to("after");
    ok("a place below it", row(r, r.top()) == "three", row(r, r.top()));
    r.go_to("beside");
    ok("one beside it is where the text is, and not the gap above", row(r, r.top()).find("1 ") == 0, row(r, r.top()));
    r.go_to("after");
    r.size(40, 40, 40);
    ok("is the same one where there is no room for the box", row(r, r.top()) == "three" &&
       all(r).find("│") == std::string::npos, row(r, r.top()));
    r.size(80, 40, 80);
    ok("and when there is again", row(r, r.top()) == "three" && all(r).find("│") != std::string::npos);

    // Every two words of a paragraph that is beside a box and then below it.
    std::string words, lost;
    for(int i = 100; i < 260; i++) words += "w" + std::to_string(i) + " ";

    reader w = of("<div style=float:right>" + std::string("<p>box box box box box box box<p>box box box box box box box<p>box box box box box box box") +
                  " <a href=/box>boxed</a></div><p>" + words, 80, 40);

    for(int i = 100; i < 259; i++) {
        const std::string two = "w" + std::to_string(i) + " w" + std::to_string(i + 1);
        if(w.find(two) != 1) lost += two + ", ";
    }

    ok("a phrase is found where the text goes on below the box", all(w).find("│") != std::string::npos && lost.empty(), lost);

    reader l = of("<div style=float:right>" + std::string("<p><a href=/b1>box box box</a> box box box box<p><a href=/b2>box box</a> box box box box box"
                  "<p>box box box box <a href=/b3>box box box</a></div><p><a href=/long>") + words + "</a>", 80, 40);

    l.next();
    std::string lit;
    for(std::size_t i = 0; i < l.rows(); i++) for(const reader::span& s : l.row(i)) if(s.chosen) lit += s.text;
    ok("and a link that is long is not chosen along with those beside it", l.link() == "https://x.org/long" &&
       lit.find("w100") == 0 && lit.find("box") == std::string::npos, lit);

    l.size(50, 40, 50);
    const bool none = all(l).find("│") == std::string::npos;
    l.size(50, 40, 90);
    ok("more room, and no more for the text, is room for a box", none && all(l).find("│") != std::string::npos);

    const std::string menu = "<p>a<p>b<p>c<p><a href=/m>m</a>";

    reader m = of("<div style=float:right>" + std::string("<p>box box box box box box box box</p>") + "<p>box box box box box box box box</p>"
                  "<p>box</p><p>box</p><p>box</p><p>box</p><p>box box box box box box box box</p><p>last</div><p>one<h2>Two</h2><nav>" + menu + "</nav><p>three<p>four<p>five<p>six", 80, 40);

    ok("a menu that is folded away is a row beside the box, and the text goes on",
       screen(m, 9).find("▸ Menu (1 link)") != std::string::npos && all(m).find("▸ Menu (1 link)") < all(m).find("last") &&
       all(m).find("three") < all(m).find("│ last"), screen(m, 20));
    m.next();
    ok("which can be chosen", m.unfold() && all(m).find("▾ Menu") != std::string::npos && all(m).find("a  ") != std::string::npos &&
       screen(m, 12).find("<▾ Menu>") != std::string::npos, screen(m, 12));

    reader i = of("<div style=float:right><p>box box box box box box box box<p>box box box box box box box box<nav>" + menu +
                  "</nav><p>last box box box box box</div><p>" + words, 80, 40);

    ok("and so is one in a box", screen(i, 9).find("│ ▸ Menu (1 link)") != std::string::npos, screen(i, 9));
    while(i.next() && i.link().empty()) if(i.unfold()) break;
    ok("which can be opened", all(i).find("│ ▾ Menu") != std::string::npos && all(i).find("│ m") != std::string::npos, screen(i, 14));

    reader h = of("<h2>One</h2><div style=float:right><h3>In a box</h3><p>" + std::string(60, 'x') + "<p>b b b b b b b b b b b b"
                  "<p>c</div><p>" + paragraphs(20) + "<h2>Two</h2>" + paragraphs(20), 80, 10);
    h.scroll(3);
    ok("the text is not under a heading of the box's", h.under() == 0, std::to_string(h.under()));
}

static void filling_in() {
    std::cout << "\nfilling in:\n";

    typedef page::field field;

    reader r = of("<form action=/go><p>Name <input name=n value=x> <a href=/l>link</a><p><input type=checkbox name=c> yes"
                  "<p><input type=radio name=r value=1 checked> one <input type=radio name=r value=2> two <input type=radio name=o checked> other"
                  "<p><select name=s><option>red<option>blue</select><p><button>Send <b>it</b></button></form>", 60, 20);

    std::string order;
    while(r.next()) order += r.field() >= 0 ? std::to_string(r.field()) : r.link().substr(r.link().rfind('/'));
    ok("they are chosen as links are, in order", order == "0/l123456", order);
    ok("a button is one thing", screen(r).find("<[Send ><it><]>") != std::string::npos, screen(r));

    field f = r.fields().at(0);
    f.value = "a longer name";
    r.fill(0, f);
    ok("what is filled in is what is there", screen(r).find("Name [a longer name] link") != std::string::npos, screen(r));
    ok("and what was chosen still is", r.field() == 6);

    r.press(3);
    ok("one radio button lets go of the others of its name", screen(r).find("( ) one (•) two (•) other") != std::string::npos, screen(r));

    f = r.fields().at(5);
    f.options[0].on = false;
    f.options[1].on = true;
    r.fill(5, f);
    ok("a choice", screen(r).find("[blue ▾]") != std::string::npos);

    r.reset(0);
    ok("and as it was", screen(r).find("Name [x] link") != std::string::npos && screen(r).find("(•) one ( ) two") != std::string::npos &&
       screen(r).find("[red ▾]") != std::string::npos, screen(r));

    r.home();
    ok("one can be pointed at", r.choose(0, 6) && r.field() == 0 && r.choose(0, 10) && r.link() == "https://x.org/l" && r.field() == -1);

    reader s = of("<header><p>a<p>b<p><a href=/x>x</a><form><input type=search name=q></form></header><p>text");
    ok("a search box is there though it is folded away", s.search() == 0 &&
       all(s).find("▸ Header (1 link and a search box)") != std::string::npos, all(s));
    ok("or there is none", of("<form><input name=n></form>").search() == -1);
}

static jlib::util::image::picture flat(std::size_t width, std::size_t height) {
    jlib::util::image::picture p;
    p.width = width;
    p.height = height;
    for(std::size_t i = 0; i < width * height; i++) for(const int c : { int(i / width), 0, 0, 255 }) p.rgba.push_back(std::uint8_t(c));
    return p;
}

static void pictures() {
    std::cout << "\npictures:\n";

    reader r = of("<p>one <img src=a.png alt=A> two<p>three <a href=/l><img src=b.png alt=B></a><ul><li>four <img src=c.png alt=C></ul>"
                  "<p id=end>five" + paragraphs(30), 40, 12);

    std::string order;
    while(r.next() && order.size() < 40) order += std::to_string(r.picture()) + (r.link().empty() ? "" : "l") + " ";
    ok("they are chosen as links are", order == "0 1l 2 ", order);

    r.home();
    r.choose(0, 5);
    const std::size_t rows = r.rows();

    r.open_picture(0, flat(20, 13));
    ok("one that is open has its rows below where it is", r.rows() == rows + 7 && r.is_open(0) && r.strips(0).empty() &&
       r.strips(1).size() == 1 && r.strips(1)[0].row == 0 && r.strips(7).size() == 1 && r.strips(7)[0].row == 6 && r.strips(8).empty() &&
       row(r, 9) == "three [B]", std::to_string(r.rows() - rows) + "\n" + screen(r, 12));
    ok("and it is as large as it is, and still chosen", r.strips(1)[0].of->width == 20 && r.strips(1)[0].column == 0 && r.picture() == 0);

    r.open_picture(0, flat(400, 300));
    ok("or as there is room for, across and down", r.strips(1)[0].of->width <= 40 && r.strips(1)[0].of->height <= 20 &&
       r.strips(1)[0].of->width * 3 >= r.strips(1)[0].of->height * 4 - 4);
    r.size(40, 40, 40);
    ok("which is more when there is more of it", r.strips(1)[0].of->width == 40 && r.strips(1)[0].of->height == 30);
    r.size(20, 40, 20);
    ok("and less when there is less", r.strips(2)[0].of->width == 20, screen(r, 5));
    r.size(40, 12, 40);

    r.go_to("end");
    const std::string top = row(r, r.top());
    r.close_picture(0);
    ok("closing one leaves somebody where they were", row(r, r.top()) == top && r.rows() == rows && !r.is_open(0), row(r, r.top()));

    r.open_picture(2, flat(8, 4));
    std::size_t at = 0;
    while(at < r.rows() && r.strips(at).empty()) at++;
    ok("one in a list is under its item", at < r.rows() && r.strips(at)[0].column == 2 && row(r, at - 1).find("four [C]") != std::string::npos);

    reader b = of("<table style=float:right><tr><td><img src=a.png alt=A><tr><th>Made by<td>Somebody or other whose name is long<tr><th>In<td>1992"
                  "<tr><th>Kind<td>a thing that has a picture<tr><th>Of<td>it</table><p><img src=b.png alt=B> " + [] {
                      std::string s;
                      for(int i = 0; i < 150; i++) s += "word ";
                      return s;
                  }(), 90, 60);
    b.open_picture(0, flat(30, 20));
    b.open_picture(1, flat(30, 20));
    bool beside = false, wide = false;
    for(std::size_t i = 0; i < b.rows(); i++)
        for(const reader::strip& s : b.strips(i)) {
            beside = beside || s.column > 40;
            wide = wide || s.column + s.of->width > 90;
        }
    ok("one in a box is in the box", beside && !wide, screen(b, 30));

    reader low = of(paragraphs(4) + "<p><img src=a.png alt=A>" + paragraphs(30), 40, 12);
    low.next();
    low.open_picture(0, flat(40, 20));
    ok("one that would be out of sight is scrolled to, all of it", !low.strips(low.top() + 11).empty() && low.strips(low.top() + 11)[0].row == 9 &&
       row(low, low.top() + 1) == "[A]", screen(low, 12));

    r.open_picture(1, jlib::util::image::picture());
    ok("one that is nothing is not open", !r.is_open(1));
}

static void the_other_side() {
    std::cout << "\ndecoding it somewhere else:\n";

    namespace browser = jlib::apps::browser;

    std::ifstream in(std::string(std::getenv("srcdir") ? std::getenv("srcdir") : "../../tests") + "/image/jpeg/444.jpg", std::ios::binary);
    const std::string jpeg((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

    const browser::elsewhere here = [](const std::string& s, jlib::sys::cutoff*) { return browser::decoded(s); };

    const jlib::util::image::picture p = browser::decode(jpeg, 400, 300, here), q = browser::decode(jpeg, 20, 300, here), s = browser::decode(jpeg, 400, 9, here);
    ok("a picture, no larger than it is or was asked for", p.width == 67 && p.height == 45 && q.width == 20 && q.height == 13 && s.width == 13 && s.height == 9,
       std::to_string(q.height) + " " + std::to_string(s.width));

    const auto why = [&](const std::string& bytes, const browser::elsewhere& run) {
        try { browser::decode(bytes, 40, 30, run); }
        catch(std::exception& e) { return std::string(e.what()); }
        return std::string("nothing");
    };

    ok("or why there is none", why("GIF89a", here).find("gif") != std::string::npos && why("", here).find("not a picture") != std::string::npos);

    // It may say anything, if a picture has got the better of it.
    std::string bad;
    for(const std::string& said : { std::string(), std::string("P"), std::string("E"), std::string("X123456789"), std::string("P\0\0\0\1\0\0\0\1abc", 12),
                                    std::string("P\0\0\0\1\0\0\0\1abcde", 14), std::string("P\0\0\0\0\0\0\0\0", 9),
                                    std::string("P\0\0\0\x29\0\0\0\1", 9) + std::string(41 * 4, 'x'),
                                    std::string("P\xff\xff\xff\xff\xff\xff\xff\xff", 9) })
        if(why("x", [&said](const std::string&, jlib::sys::cutoff*) { return said; }).find("did not say") == std::string::npos) bad += std::to_string(said.size()) + " ";
    ok("and is not believed when it says something else", bad.empty(), bad);

    const std::string told = why("x", [](const std::string&, jlib::sys::cutoff*) { return "E\x1b[2J" + std::string(5000, 'y'); });
    ok("nor may it speak to the terminal, or at length", told.find('\x1b') == std::string::npos && told.size() < 300);
}

static void anything_at_all() {
    std::cout << "\nanything at all:\n";

    static const char* const PARTS[] = {
        "<nav>", "</nav>", "<header>", "</header>", "<footer>", "</footer>", "<main>", "</main>", "<p>", "word ", "<a href=/x>",
        "<a href=/y>", "</a>", "<h1>", "</h1>", "<h2 id=h>", "</h2>", "<table><tr><td>", "<td>", "</table>", "<pre>a\tb\n", "</pre>",
        "<blockquote>", "</blockquote>", "<ul><li>", "</ul>", "你好 ", "a long run of words to be folded somewhere ", "<hr>", "<br>",
        "<img src=a.png alt=pic>", "<img src=b.png alt=pic>", "<div style=float:right>", "<table style=float:left>", "</div>", "a long run of words to be put beside something, or not ",
        "a long run of words to be put beside something, or not "
    };

    std::mt19937 random(398);
    const auto up_to = [&random](std::size_t n) { return std::size_t(random() % n); };

    int wrong = 0;
    std::string why;

    for(int i = 0; i < 1500; i++) {
        std::string s;
        for(std::size_t n = up_to(60); n-- > 0; ) s += PARTS[up_to(std::size(PARTS))];

        std::size_t width = 8 + up_to(90), height = 1 + up_to(20);
        reader r = of(s, width, height);

        for(int k = 0; k < 40; k++) {
            switch(up_to(16)) {
            case 14: r.open_picture(int(up_to(3)), flat(1 + up_to(90), 1 + up_to(60))); break;
            case 15: r.close_picture(int(up_to(3))); break;
            case 0: r.scroll(long(up_to(30)) - 15); break;
            case 1: r.page(1); break;
            case 2: r.end(); break;
            case 3: case 4: r.next(); break;
            case 5: r.previous(); break;
            case 6: r.unfold(); break;
            case 7: r.unfold_all(); break;
            case 8: r.go_to("h"); break;
            case 9: r.find(up_to(2) ? "word" : "of words to"); break;
            case 10: r.again(up_to(2)); break;
            case 11: width = 8 + up_to(90); height = 1 + up_to(20); r.size(width, height, width + up_to(20)); break;
            case 12: r.choose(up_to(height), up_to(width)); break;
            case 13: if(!r.headings().empty()) r.go_to_heading(up_to(r.headings().size())); break;
            }

            bool good = r.top() == 0 || r.top() + height <= r.rows();

            const reader::place at = r.where();
            const std::size_t top = r.top();
            r.go(at);
            good = good && r.top() == top;

            int chosen = 0;
            bool out_of_sight = false;
            for(std::size_t q = 0; q < r.rows(); q++) {
                std::size_t wide = 0;
                bool cut = false;
                for(const reader::span& x : r.row(q, &cut)) {
                    wide += jlib::util::utf8_columns(x.text);
                    chosen += x.chosen;
                    good = good && (!x.chosen || x.link || x.fold || x.picture);
                }
                good = good && wide <= width + 20;
                for(const reader::strip& t : r.strips(q)) good = good && t.row * 2 < t.of->height && t.column + t.of->width <= width + 20;
                out_of_sight = out_of_sight || cut;
            }

            good = good && (r.link().empty() || chosen > 0 || out_of_sight);

            if(!good && wrong++ == 0) why = s + " at " + std::to_string(k);
        }
    }

    ok("1,500 pages and sixty thousand things done to them", wrong == 0, std::to_string(wrong) + ", the first " + why);
}

int main() {
    std::cout << std::unitbuf;

    going_about();
    staying_there();
    links();
    folds();
    headings();
    looking();
    wide_code();
    what_it_is_made_of();
    beside_the_text();
    filling_in();
    pictures();
    the_other_side();
    anything_at_all();

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    return failures ? 1 : 0;
}
