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

// HTML tree construction, against the tests browsers are held to.
//
// tests/wpt/parsing is from web-platform-tests, unmodified: a page, and the
// tree that has to come of it, for about two thousand pages chosen for being
// wrong in ways that matter. What is below that is what those do not ask: that
// a page made to be expensive is not, and that the tree is joined up properly
// whatever went in.

#include <jlib/util/html.hh>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace html = jlib::util::html;

typedef html::node::kind kind;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

// ---------------------------------------------------------------------------
// The suite

/** The format in tests/wpt/parsing/README.md. */
static void dump(const html::node& n, int depth, std::string& out) {
    const std::string pad = "| " + std::string(std::size_t(depth) * 2, ' ');

    switch(n.type) {
    case kind::document:
    case kind::contents:
        break;

    case kind::doctype:
        out += pad + "<!DOCTYPE " + n.name;
        if(!n.public_id.empty() || !n.system_id.empty())
            out += " \"" + n.public_id + "\" \"" + n.system_id + "\"";
        out += ">\n";
        break;

    case kind::text:    out += pad + "\"" + n.data + "\"\n"; break;
    case kind::comment: out += pad + "<!-- " + n.data + " -->\n"; break;

    case kind::processing_instruction:
        out += pad + "<?" + n.name + " " + n.data + "?>\n";
        break;

    case kind::element: {
        out += pad + (n.in == html::space::svg ? "<svg " : n.in == html::space::math ? "<math " : "<") +
            n.name + ">\n";

        // Sorted by UTF-16 unit, says the format, and no name here is one
        // that bytes would put anywhere else.
        std::map<std::string, std::string> sorted;
        for(const html::attribute& a : n.attributes)
            sorted[(a.space.empty() ? "" : a.space + " ") + a.name] = a.value;
        for(const auto& a : sorted) out += pad + "  " + a.first + "=\"" + a.second + "\"\n";

        if(n.content) {
            out += pad + "  content\n";
            for(const html::node* c = n.content->first; c; c = c->next) dump(*c, depth + 2, out);
        }
        break;
    }
    }

    const int inside = n.type == kind::document ? 0 : depth + 1;

    for(const html::node* c = n.first; c; c = c->next) dump(*c, inside, out);
}

static std::string dumped(const html::document& d) {
    std::string out;
    dump(d.root(), 0, out);
    if(!out.empty()) out.pop_back();
    return out;
}

/** One test: its sections by name, each without its last newline. */
typedef std::map<std::string, std::string> entry;

/** Read as the suite's own runner does, whose rules for blank lines these are. */
static std::vector<entry> read(const std::string& all) {
    std::vector<entry> out;
    entry e;
    std::string section;

    const auto finish = [&] {
        for(auto& s : e) if(!s.second.empty() && s.second.back() == '\n') s.second.pop_back();
        out.push_back(e);
        e.clear();
    };

    std::size_t at = 0;

    while(at < all.size()) {
        const std::size_t end = std::min(all.find('\n', at), all.size() - 1) + 1;
        const std::string line = all.substr(at, end - at);

        at = end;

        const std::string name = line.substr(0, line.find('\n'));

        // Only these are headings: a page may well have a line that begins #.
        static const std::vector<std::string> HEADINGS = {
            "#description", "#data", "#errors", "#new-errors", "#document-fragment",
            "#script-on", "#script-off", "#document"
        };

        if(std::find(HEADINGS.begin(), HEADINGS.end(), name) == HEADINGS.end()) {
            e[section] += line;
            continue;
        }

        if(!e.empty() && (name == "#description" || (name == "#data" && section != "#description"))) {
            // The blank line between two tests.
            if(!e[section].empty()) e[section].pop_back();
            finish();
        }

        section = name;
        e[section];
    }

    if(!e.empty()) finish();

    return out;
}

struct tally { int tests = 0; int ran = 0; int bad = 0; int widget = 0; };

static void one_file(const std::string& path, const std::string& name, tally& all) {
    std::ifstream in(path + "/" + name, std::ios::binary);

    std::ostringstream text;
    text << in.rdbuf();

    if(!in) { ok(name, false, "cannot be read"); return; }

    tally here;

    for(entry& e : read(text.str())) {
        here.tests++;

        // A tree never ends in a blank line, whatever the file has after it.
        std::string& want = e["#document"];
        while(!want.empty() && want.back() == '\n') want.pop_back();

        // What these are about is the select element copying the option chosen
        // into its button. That is what the element does and not how a page is
        // read, and nothing here does it.
        if(e["#data"].find("<selectedcontent>") != std::string::npos) {
            here.widget++;
            continue;
        }

        for(const bool scripting : { false, true }) {
            if(e.count(scripting ? "#script-off" : "#script-on")) continue;

            html::options o;
            o.scripting = scripting;

            std::string got;

            if(e.count("#document-fragment")) {
                html::node context;
                std::string what = e["#document-fragment"];

                if(what.compare(0, 4, "svg ") == 0) {
                    context.in = html::space::svg;
                    what.erase(0, 4);
                }
                else if(what.compare(0, 5, "math ") == 0) {
                    context.in = html::space::math;
                    what.erase(0, 5);
                }

                context.name = what;
                got = dumped(html::parse_fragment(e["#data"], context, o));
            }
            else {
                got = dumped(html::parse(e["#data"], o));
            }

            here.ran++;

            if(got == want) continue;

            if(++here.bad <= 3)
                std::cout << "  .. input" << (scripting ? " [scripting]" : "") << "\n"
                          << e["#data"] << "\n  .. want\n" << want
                          << "\n  .. got\n" << got << "\n";
        }
    }

    ok(name, here.bad == 0, std::to_string(here.ran - here.bad) + "/" + std::to_string(here.ran));

    all.tests += here.tests;
    all.ran += here.ran;
    all.bad += here.bad;
    all.widget += here.widget;
}

static void the_conformance_suite() {
    std::cout << "\nweb-platform-tests:\n";

    const char* const src = std::getenv("srcdir");
    const std::string path = std::string(src ? src : "../../tests") + "/wpt/parsing";

    // Not here: the four scripted_*.dat, whose pages change themselves as they
    // are read. Six tests, and they need a script to be run.
    static const char* const FILES[] = {
        "adoption01.dat", "adoption02.dat", "blocks.dat", "comments01.dat",
        "doctype01.dat", "domjs-unsafe.dat", "entities01.dat", "entities02.dat",
        "foreign-fragment.dat", "html5test-com.dat", "inbody01.dat", "isindex.dat",
        "main-element.dat", "math.dat", "menuitem-element.dat",
        "namespace-sensitivity.dat", "noscript01.dat",
        "pending-spec-changes-plain-text-unsafe.dat", "pending-spec-changes.dat",
        "plain-text-unsafe.dat", "processing-instructions.dat", "quirks01.dat",
        "ruby.dat", "scriptdata01.dat", "search-element.dat", "svg.dat", "tables01.dat",
        "template.dat", "tests1.dat", "tests10.dat", "tests11.dat", "tests12.dat",
        "tests14.dat", "tests15.dat", "tests16.dat", "tests17.dat", "tests18.dat",
        "tests19.dat", "tests2.dat", "tests20.dat", "tests21.dat", "tests22.dat",
        "tests23.dat", "tests24.dat", "tests25.dat", "tests26.dat", "tests3.dat",
        "tests4.dat", "tests5.dat", "tests6.dat", "tests7.dat", "tests8.dat", "tests9.dat",
        "tests_innerHTML_1.dat", "tricky01.dat", "void-in-phrasing.dat", "webkit01.dat",
        "webkit02.dat"
    };

    tally all;

    for(const char* f : FILES) one_file(path, f, all);

    ok("every test in it was read", all.tests == 1967, std::to_string(all.tests));
    ok("and run, but four about <selectedcontent>", all.widget == 4, std::to_string(all.widget));
    std::cout << "  ..   " << all.ran - all.bad << "/" << all.ran
              << ", most of them with scripting and without\n";
}

// ---------------------------------------------------------------------------
// What it does not ask

/** What is wrong with how a tree is joined up, or nothing. */
static std::string unsound(const html::node& top, std::size_t nodes, std::size_t& deepest) {
    std::vector<std::pair<const html::node*, std::size_t> > todo = { { &top, 0 } };
    std::size_t seen = 0;

    while(!todo.empty()) {
        const html::node* const n = todo.back().first;
        const std::size_t depth = todo.back().second;

        todo.pop_back();
        deepest = std::max(deepest, depth);

        if(++seen > nodes) return "a node is in it twice";
        if(!n->first != !n->last) return "a first child and no last";
        if(n->first && n->first->previous) return "something before the first child";
        if(n->last && n->last->next) return "something after the last child";
        if(n->content && (n->content->parent || n->first)) return "a template with children";

        for(const html::node* c = n->first; c; c = c->next) {
            if(c->parent != n) return "a child with another parent";
            if(c->next && c->next->previous != c) return "a sibling that looks elsewhere";
            if(!c->next && n->last != c) return "a last child that is not";
            if(c->type == kind::text && c->data.empty()) return "a text with none in it";
            if(c->type == kind::text && c->next && c->next->type == kind::text)
                return "two texts together";

            todo.push_back({ c, depth + 1 });
        }

        if(n->content) todo.push_back({ n->content, depth + 1 });
    }

    return "";
}

/** All the text there is, templates' included. */
static std::string words_of(const html::node& top) {
    std::string out;

    for(const html::node* n = &top; n; n = n->after(&top)) {
        if(n->type == kind::text) out += n->data;
        if(n->content) out += words_of(*n->content);
    }

    return out;
}

static std::string times(const std::string& s, int n) {
    std::string out;
    for(int i = 0; i < n; i++) out += s;
    return out;
}

static void walking_it() {
    std::cout << "\nwalking it:\n";

    const html::document d = html::parse("<ul><li>a<b>b</b><li>c</ul>d");

    const html::node* body = &d.root();
    while(!body->is("body")) body = body->after(&d.root());

    const html::node* const ul = body->first;

    std::string all, inside, over;
    for(const html::node* n = ul; n; n = n->after(ul)) all += n->name + n->data + " ";
    for(const html::node* n = ul->first; n; n = n->past(ul)) over += n->name + " ";
    for(const html::node* n = body; n; n = n->after(body)) inside += n->data;

    ok("after() is the order of the page, and stops at the end of what it was given",
       all == "ul li a b b li c ", all);
    ok("past() goes over what is inside", over == "li li ", over);
    ok("and the text is the text", inside == "abcd", inside);

    const html::document e = html::parse("<p CLASS=x>");
    const html::node* p = &e.root();
    while(!p->is("p")) p = p->after(&e.root());

    ok("an attribute is there by name", p->get("class") && *p->get("class") == "x");
    ok("and null if it is not", !p->get("id"));
}

static void more_blocks_than_the_algorithm_has_rounds() {
    std::cout << "\nmore blocks than the adoption agency has rounds:\n";

    // It goes round eight times, and with fewer blocks than that an <a> is
    // closed by the end of it and where it was in the list makes no odds. With
    // more it is still in the list, and has to be after the <b>: that is what
    // the bookmark is for, and no test in the suite notices if it is ignored.
    const html::document d = html::parse("<a><b>" + times("<div>", 10) + "x</a>" +
                                         times("</div>", 10) + "y");

    const html::node* n = &d.root();
    while(n && !(n->type == kind::text && n->data == "y")) n = n->after(&d.root());

    std::string above;
    for(; n; n = n->parent) above += n->name + " ";

    ok("the text after them is in an <a> in the <b>", above == " a b body html  ", above);
}

static void a_page_made_to_be_expensive() {
    std::cout << "\na page made to be expensive:\n";

    // Counted, and not timed. Each of these was the square of its length or
    // worse, and what keeps it from that is a limit on something here.
    const auto look = [](const std::string& what, const std::string& page, std::size_t most) {
        const html::document d = html::parse(page);

        std::size_t deepest = 0;
        const std::string wrong = unsound(d.root(), d.size(), deepest);

        ok(what, wrong.empty() && deepest <= 1200 && d.size() <= most,
           wrong.empty() ? std::to_string(d.size()) + " nodes, " + std::to_string(deepest) + " deep"
                         : wrong);
    };

    look("a hundred thousand nested elements", times("<div>", 100000), 100010);
    look("or tables", times("<table><td>", 50000), 250010);
    look("or templates", times("<template>", 50000), 100010);
    look("or things in svg", times("<svg><g>", 50000), 100010);

    std::string different;
    for(int i = 0; i < 2000; i++) different += "<b id=" + std::to_string(i) + ">";

    // Two thousand by two thousand, if nothing stopped it.
    look("formatting left open", different + times("<p>x", 2000), 60000);

    // The copies are what costs, and here each is a hundred kilobytes.
    look("and with a great deal in it",
         "<b title='" + std::string(100000, 'x') + "'>" + times("<p>x", 20000), 41000);

    const html::document deep = html::parse(times("<div>x", 5000));
    ok("no text is lost to the limit on depth", words_of(deep.root()) == times("x", 5000));

    const html::document bold = html::parse(different + times("<p>x", 2000));
    ok("or to the one on formatting", words_of(bold.root()) == times("x", 2000));
}

static void anything_at_all() {
    std::cout << "\nanything at all:\n";

    // Without what is allowed to swallow text: a frameset, and the elements
    // whose text is not markup and so may hide the end of a word's tag.
    static const std::vector<std::string> TAGS = {
        "a", "b", "i", "nobr", "font", "p", "div", "span", "h1", "h2", "ul", "li", "dl", "dd",
        "dt", "pre", "form", "button", "table", "caption", "colgroup", "col", "tbody", "thead",
        "tr", "td", "th", "select", "option", "optgroup", "input", "hr", "br", "img", "image",
        "object", "marquee", "ruby", "rt", "rtc", "rp", "svg", "math", "mi", "annotation-xml",
        "foreignObject", "desc", "title", "template", "html", "head", "body", "address",
        "center", "meta", "link", "noscript", "sarcasm"
    };

    std::mt19937 rng(398);

    int joined = 0, headless = 0, lost = 0;

    for(int i = 0; i < 20000; i++) {
        std::string page, words;
        int count = 0;

        for(unsigned int n = rng() % 40; n > 0; n--) {
            const std::string& tag = TAGS[rng() % TAGS.size()];

            // The one place the standard itself throws text away: after a
            // <col> in a <template>. So a page has one or the other.
            if(tag == (i % 2 ? "col" : "template")) continue;

            switch(rng() % 5) {
            case 0:
            case 1:
                page += "<" + tag + (rng() % 8 ? "" : " type=hidden") + (rng() % 12 ? ">" : "/>");

                // A title in html is all text, up to its end tag. In svg it is
                // not; closing it at once is right for both.
                if(tag == "title") page += "</title>";
                break;
            case 2: page += "</" + tag + ">"; break;
            case 3: page += rng() % 4 ? " " : "<!--c-->"; break;
            case 4: {
                const std::string word = "w" + std::to_string(count++) + ";";
                page += word;
                words += word;
                break;
            }
            }
        }

        const html::document d = html::parse(page);

        std::size_t deepest = 0;
        const std::string wrong = unsound(d.root(), d.size(), deepest);

        if(!wrong.empty() && ++joined <= 3) std::cout << "  .. " << wrong << ": " << page << "\n";

        const html::node* h = d.root().first;
        while(h && !h->is("html")) h = h->next;
        // Not first and last: a comment may come before the head, or after
        // the body.
        std::string found;
        for(const html::node* c = h ? h->first : nullptr; c; c = c->next)
            if(c->type == kind::element) found += c->name + " ";

        if(found != "head body " && ++headless <= 3)
            std::cout << "  .. " << found << "in " << page << "\n";

        // Each once. Not in the same order: text in a table is moved before it.
        const std::string got = words_of(d.root());

        for(int w = 0; w < count; w++) {
            const std::string word = "w" + std::to_string(w) + ";";
            const std::size_t at = got.find(word);

            if(at == std::string::npos || got.find(word, at + 1) != std::string::npos) {
                if(++lost <= 3) std::cout << "  .. " << word << " in " << page << "\n";
                break;
            }
        }
    }

    ok("is joined up properly", joined == 0, std::to_string(joined));
    ok("has an html element with a head and a body", headless == 0, std::to_string(headless));
    ok("and every word that went in comes out once", lost == 0, std::to_string(lost));
}

int main() {
    std::cout << std::unitbuf;

    the_conformance_suite();
    walking_it();
    more_blocks_than_the_algorithm_has_rounds();
    a_page_made_to_be_expensive();
    anything_at_all();

    // What a green run does not establish: anything about a page that is not
    // UTF-8, or one whose scripts write the rest of it.

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    return failures ? 1 : 0;
}
