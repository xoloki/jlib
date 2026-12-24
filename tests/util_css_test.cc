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

// CSS, as far as it says which text a page shows.
//
// Three halves. The tokenizer and the rules, against css-parsing-tests, which
// other parsers use; selectors and which rule wins, against a browser; and
// what neither asks.

#include <jlib/util/css.hh>
#include <jlib/util/html.hh>
#include <jlib/util/json.hh>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace css = jlib::util::css;
namespace html = jlib::util::html;
namespace json = jlib::util::json;

typedef css::token::kind kind;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

static std::string slurp(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream o;
    o << in.rdbuf();
    return in ? o.str() : "";
}

static std::string tests_dir() {
    const char* const src = std::getenv("srcdir");
    return src ? src : "../../tests";
}

// ---------------------------------------------------------------------------
// The suite. Both sides are written out as text and compared as that.

static std::string number(double d) {
    char s[64];
    std::snprintf(s, sizeof s, "%.9g", d == 0 ? 0 : d);
    return s;
}

/** The suite's JSON, without the errors it lists that have no token. */
static std::string wanted(json::array::ptr a) {
    std::string out;

    for(int i = 0; i < a->size(); i++) {
        std::string one;

        switch(a->kind(i)) {
        case json::object::type_array: {
            const json::array::ptr in = a->arr(i);

            if(in->size() == 2 && in->kind(0) == json::object::type_string &&
               std::string(in->get(0)) == "error") {
                const std::string what = in->get(1);
                if(what == "invalid" || what.compare(0, 7, "eof-in-") == 0) continue;
            }

            one = "[" + wanted(in) + "]";
            break;
        }
        case json::object::type_string: {
            const std::string s = a->get(i);

            // These were tokens until the draft of 2021, and are two now.
            one = s == "~=" || s == "|=" || s == "^=" || s == "$=" || s == "*=" || s == "||"
                ? "'" + s.substr(0, 1) + "','" + s.substr(1) + "'" : "'" + s + "'";
            break;
        }
        case json::object::type_boolean: one = bool(a->get(i)) ? "true" : "false"; break;
        case json::object::type_null:    one = "null"; break;
        default:                         one = number(a->get(i)); break;
        }

        out += (out.empty() ? "" : ",") + one;
    }

    return out;
}

static std::string got(const css::tokens& all, css::part p) {
    std::string out;

    for(std::size_t i = p.begin; i < p.end; i++) {
        const css::token& t = all[i];
        const std::string text = "'" + t.text + "'";
        const std::string type = t.integer ? "'integer'" : "'number'";
        const std::size_t close = std::min(t.close, p.end);

        const auto block = [&](const std::string& what) {
            const std::string inside = got(all, { i + 1, close });
            i = close;
            return "[" + what + (inside.empty() ? "" : "," + inside) + "]";
        };

        std::string one;

        switch(t.type) {
        case kind::ident:        one = "['ident'," + text + "]"; break;
        case kind::at_keyword:   one = "['at-keyword'," + text + "]"; break;
        case kind::hash:         one = "['hash'," + text + (t.identifier ? ",'id']" : ",'unrestricted']"); break;
        case kind::string:       one = "['string'," + text + "]"; break;
        case kind::url:          one = "['url'," + text + "]"; break;
        case kind::bad_string:   one = "['error','bad-string']"; break;
        case kind::bad_url:      one = "['error','bad-url']"; break;
        case kind::delim:        one = text; break;
        case kind::number:       one = "['number'," + text + "," + number(t.number) + "," + type + "]"; break;
        case kind::percentage:   one = "['percentage'," + text + "," + number(t.number) + "," + type + "]"; break;
        case kind::dimension:
            one = "['dimension'," + text + "," + number(t.number) + "," + type + ",'" + t.unit + "']";
            break;
        case kind::whitespace:   one = "' '"; break;
        case kind::cdo:          one = "'<!--'"; break;
        case kind::cdc:          one = "'-->'"; break;
        case kind::colon:        one = "':'"; break;
        case kind::semicolon:    one = "';'"; break;
        case kind::comma:        one = "','"; break;
        case kind::close_round:  one = "['error',')']"; break;
        case kind::close_square: one = "['error',']']"; break;
        case kind::close_curly:  one = "['error','}']"; break;
        case kind::function:     one = block("'function'," + text); break;
        case kind::open_round:   one = block("'()'"); break;
        case kind::open_square:  one = block("'[]'"); break;
        case kind::open_curly:   one = block("'{}'"); break;
        }

        out += (out.empty() ? "" : ",") + one;
    }

    return out;
}

static std::string got(const css::tokens& all, const std::vector<css::construct>& cs) {
    std::string out;

    for(const css::construct& c : cs) {
        std::string one;

        switch(c.type) {
        case css::construct::kind::declaration:
            one = "['declaration','" + c.name + "',[" + got(all, c.before) + "]," +
                (c.important ? "true]" : "false]");
            break;
        case css::construct::kind::at_rule:
            one = "['at-rule','" + c.name + "',[" + got(all, c.before) + "]," +
                (c.block ? "[" + got(all, c.inside) + "]]" : "null]");
            break;
        case css::construct::kind::rule:
            one = "['qualified rule',[" + got(all, c.before) + "],[" + got(all, c.inside) + "]]";
            break;
        }

        out += (out.empty() ? "" : ",") + one;
    }

    return out;
}

static void the_syntax_suite() {
    std::cout << "\ncss-parsing-tests:\n";

    int ran = 0;
    int ranges = 0;

    const auto file = [&](const std::string& name, auto&& run) {
        const std::string text = slurp(tests_dir() + "/css-parsing-tests/" + name);

        if(text.empty()) { ok(name, false, "cannot be read"); return; }

        const json::array::ptr tests = json::array::create(text);
        int good = 0, all = 0;

        for(int i = 0; i + 1 < tests->size(); i += 2) {
            const std::string input = tests->get(i);
            const std::string want = tests->kind(i + 1) == json::object::type_null
                ? "null" : wanted(tests->arr(i + 1));

            // `U+26` was a token of its own, and is read only in @font-face
            // now, which nothing here looks at.
            if(want.find("unicode-range") != std::string::npos) { ranges++; continue; }

            const std::string have = run(input);

            all++;
            ran++;

            if(have == want) good++;
            else std::cout << "  .. " << input << "\n     want " << want << "\n     got  " << have << "\n";
        }

        ok(name, good == all, std::to_string(good) + "/" + std::to_string(all));
    };

    file("component_value_list.json", [](const std::string& s) {
        const css::tokens t = css::tokenize(s);
        return got(t, { 0, t.size() });
    });

    const auto rules = [](css::within w) {
        return [w](const std::string& s) {
            const css::tokens t = css::tokenize(s);
            return got(t, css::contents(t, { 0, t.size() }, w));
        };
    };

    file("stylesheet.json", rules(css::within::stylesheet));
    file("rule_list.json", rules(css::within::rules));
    file("blocks_contents.json", rules(css::within::block));

    file("An+B.json", [](const std::string& s) {
        const css::tokens t = css::tokenize(s);
        int a = 0, b = 0;
        return css::an_plus_b(t, { 0, t.size() }, a, b)
            ? std::to_string(a) + "," + std::to_string(b) : std::string("null");
    });

    ok("all of them were run but those about unicode-range", ran == 213 && ranges == 9,
       std::to_string(ran) + " and " + std::to_string(ranges));
}

// ---------------------------------------------------------------------------
// A browser

static std::vector<const html::node*> elements(const html::document& d) {
    std::vector<const html::node*> out;

    for(const html::node* n = &d.root(); n; n = n->after(&d.root()))
        if(n->type == html::node::kind::element) out.push_back(n);

    return out;
}

/** As the browser's six are written, but for what comes to the same here. */
static std::string named(const css::style& s) {
    static const char* const DISPLAY[] = {
        "none", "contents", "inline", "inline-block", "block", "list-item",
        "flex", "inline-flex", "grid", "inline-grid", "ruby", "ruby-text",
        "table", "inline-table", "table-row-group", "table-header-group", "table-footer-group",
        "table-row", "table-cell", "table-caption", "table-column", "table-column-group"
    };

    return std::string(DISPLAY[int(s.shown)]) + (s.visible ? " visible" : " hidden") +
        (s.keep_spaces ? s.keep_newlines ? " preserve" : " preserve-spaces"
                       : s.keep_newlines ? " preserve-breaks" : " collapse") +
        (s.wrap ? " wrap" : " nowrap") + (s.marker ? " marked" : " unmarked") +
        (s.floats == css::style::side::left ? " left" : s.floats == css::style::side::right ? " right" : " none");
}

static std::string folded(const std::string& all, const html::node& n) {
    std::istringstream in(all);
    std::string shown, visible, spaces, wrap, marker, floats;

    in >> shown >> visible >> spaces >> wrap >> marker >> floats;

    if(shown == "flow-root") shown = "block";
    if(visible == "collapse") visible = "hidden";
    if(spaces == "break-spaces") spaces = "preserve";
    if(floats == "inline-start") floats = "left";
    if(floats == "inline-end") floats = "right";

    // A browser makes these a box whatever they are told, and there is nothing
    // in one to run into the next line.
    if((n.is("button") || n.is("input")) && shown != "none")
        shown = shown.compare(0, 6, "inline") == 0 || shown == "table-cell" ? "inline" : "block";

    return shown + " " + visible + " " + spaces + " " + wrap + " " + marker + " " + floats;
}

static void against_a_browser() {
    std::cout << "\nagainst a browser:\n";

    const std::string text = slurp(tests_dir() + "/css-browser/answers.json");

    if(text.empty()) { ok("css-browser/answers.json", false, "cannot be read"); return; }

    const json::object::ptr all = json::object::create(text);

    std::cout << "  ..   " << std::string(all->get("browser")) << "\n";

    int asked = 0, good = 0;

    const json::array::ptr pages = all->arr("selectors");

    for(int i = 0; i < pages->size(); i++) {
        const json::object::ptr one = pages->obj(i);
        const std::string page = one->get("page");
        const html::document d = html::parse(page);
        const std::vector<const html::node*> es = elements(d);
        const json::array::ptr ask = one->arr("ask");

        for(int k = 0; k < ask->size(); k++) {
            const std::string selector = ask->arr(k)->get(0);

            std::string want = "not one", have = want;

            if(ask->arr(k)->kind(1) != json::object::type_null) {
                want.clear();
                const json::array::ptr found = ask->arr(k)->arr(1);
                for(int j = 0; j < found->size(); j++) want += std::string(found->get(j)) + " ";
            }

            if(const auto found = css::select(selector, d)) {
                have.clear();
                for(const html::node* n : *found)
                    have += std::to_string(std::find(es.begin(), es.end(), n) - es.begin()) + " ";
            }

            asked++;

            if(have == want) good++;
            else if(asked - good <= 40)
                std::cout << "  .. " << selector << "\n     want " << want << "\n     got  " << have
                          << (i ? "\n     in   " + page : "") << "\n";
        }
    }

    ok("what a selector picks out", good == asked && asked == 677,
       std::to_string(good) + "/" + std::to_string(asked));

    asked = good = 0;
    int shown = 0;

    const json::array::ptr sheets = all->arr("sheets");

    for(int i = 0; i < sheets->size(); i++) {
        const json::object::ptr one = sheets->obj(i);
        const std::string page = one->get("page");
        const html::document d = html::parse(page);
        const std::vector<const html::node*> es = elements(d);
        const json::array::ptr want = one->arr("styles");

        css::styles s;
        for(const css::source& from : css::sources(d)) s.add(from.text);

        const css::computed c = s.of(d);

        bool said = false;

        for(int k = 0; k < want->size(); k++) {
            asked++;

            if(k >= int(es.size())) continue;

            const html::node& n = *es[std::size_t(k)];
            const std::string w = folded(want->get(k), n);
            const std::string h = folded(named(c.at(&n)), n);

            if(w == h) { good++; continue; }

            if(!said && ++shown <= 25) {
                said = true;
                std::cout << "  .. element " << k << ", <" << es[std::size_t(k)]->name << ">: want " << w
                          << ", got " << h << "\n" << page << "\n";
            }
        }
    }

    ok("what an element comes to", good == asked && asked == 7636,
       std::to_string(good) + "/" + std::to_string(asked));
}

// ---------------------------------------------------------------------------
// What neither asks

/** The ids of what a page shows, by css alone: shown, and all it is in. */
static std::string shown(const std::string& page, const css::medium& m = css::medium(),
                         html::document::quirks q = html::document::quirks::none) {
    html::options o;
    o.scripting = m.scripting;

    html::document d = html::parse("<!DOCTYPE html>" + page, o);
    d.mode(q);

    css::styles s(m);
    for(const css::source& from : css::sources(d))
        if(css::applies(from.media, m)) s.add(from.text);

    const css::computed c = s.of(d);
    std::string out;

    for(const html::node* n = &d.root(); n; ) {
        if(n->type == html::node::kind::element && c.at(n).shown == css::display::none) {
            n = n->past(&d.root());
            continue;
        }

        if(n->type == html::node::kind::element && c.at(n).visible)
            if(const std::string* const id = n->get("id")) out += *id + " ";

        n = n->after(&d.root());
    }

    return out;
}

static void check(const std::string& what, const std::string& want, const std::string& have) {
    ok(what, want == have, have == want ? "" : "\"" + have + "\" and not \"" + want + "\"");
}

static void how_much_a_selector_weighs() {
    std::cout << "\nhow much a selector weighs:\n";

    // Each hides, and then something lighter or heavier shows. The browser's
    // pages were made at random and hardly ever turn on this.
    const auto wins = [](const std::string& first, const std::string& second, bool shows) {
        check(first + (shows ? " gives way to " : " stands against ") + second, shows ? "a " : "",
              shown("<style>" + first + "{display:none}" + (first.find('{') == std::string::npos ? "" : "}") + second + "{display:block}</style>"
                    "<div class=d><p id=a class=c title=t>"));
    };

    wins("p", "p", true);
    wins(".c", "p", false);
    wins("#a", ".c.c.c.c.c.c.c.c.c.c.c.c", false);
    wins(":where(#a)", "p", true);
    wins(":where(#a)", "*", true);
    wins(":is(#a, q)", ".c", false);
    wins(":is(p, #nobody)", ".c", false);
    wins(":not(#nobody)", ".c", false);
    wins("div:has(#a) p", ".c.c", false);
    wins("[title]", ".c", true);
    wins(":first-child", "p", false);
    wins(":nth-child(1 of #a)", ".c.c", false);
    wins("div p", "p", false);
    wins(".d{p", "p.c", true);
    wins(".d, #nobody{p", ".c.c", false);
}

static void what_a_browser_would_say_differently() {
    std::cout << "\nour own:\n";

    // One of sixty thousand from the browser found this, and it is not among
    // those that are kept.
    check("an important style attribute is above an important layer", "a ",
          shown("<style>@layer x{p{display:none!important}}</style><p id=a style='display:block!important'>"));
    check("and an important layer above an important rule", "",
          shown("<style>@layer x{p{display:none!important}} p{display:block!important}</style><p id=a>"));

    check("a custom element is there though nothing defined it", "a ",
          shown("<style>:not(:defined){display:none}</style><x-y id=a></x-y>"));
    check("a declaration with var() is not", "a ",
          shown("<style>p{display:block;display:var(--x, none)}</style><p id=a>"));
    check("nor is a container query ever so", "a ",
          shown("<style>@container (width > 1px){p{display:none}}</style><p id=a>"));

    check("hidden is hidden", "b ", shown("<p id=a hidden><p id=b>"));
    check("unless the page shows it", "a ", shown("<style>p{display:block}</style><p id=a hidden>"));
    check("or it is to be found", "a ", shown("<p id=a hidden=until-found>"));
    check("a closed <details> is read, as it cannot be opened", "a b ",
          shown("<details id=a><summary></summary><p id=b></details>"));
    check("a closed <dialog> is not", "b ", shown("<dialog id=a></dialog><dialog id=b open></dialog>"));

    check("a title in svg is not shown, nor is one in html", "s t ",
          shown("<title id=a></title><svg id=s><title id=b>x</title><text id=t>y</text></svg>"));
    check("and a page may not say otherwise of the first", "s ",
          shown("<style>title{display:block!important}</style><svg id=s><title id=b>x</title></svg>"));

    css::medium scripting;
    scripting.scripting = true;

    check("noscript is shown without scripts", "a b ", shown("<body><noscript id=a><p id=b></noscript>"));
    check("and not with them", "", shown("<body><noscript id=a><p id=b></noscript>", scripting));

    // Quirks mode, which a browser does not have in the frame it was asked in.
    const std::string quirky = "<style>.A{display:none}</style><p id=a class=a><p id=b class=A>";

    check("a class is as it is written", "a ", shown(quirky));
    check("but in quirks mode, where it is not", "",
          shown(quirky, css::medium(), html::document::quirks::full));

    html::document d = html::parse("<!DOCTYPE html><pre><table><td>x</table></pre>");

    for(const bool quirks : { false, true }) {
        d.mode(quirks ? html::document::quirks::full : html::document::quirks::none);

        const css::computed c = css::styles().of(d);
        const auto t = css::select("table", d);

        ok(quirks ? "a table in a pre is not pre, in quirks mode" : "and is otherwise",
           t && t->size() == 1 && c.at(t->front()).keep_newlines == !quirks);
    }

    check("a page out of `@layer` names carries on", "b ",
          shown("<style>@layer a.b.;@layer a.b{p#a{display:none}}</style><p id=a><p id=b>"));
}

static void media() {
    std::cout << "\nmedia:\n";

    css::medium m;
    m.width = 80 * 8;
    m.height = 24 * 16;

    const auto is = [&m](const std::string& q, bool want) {
        const bool have = css::applies(q, m);
        ok(q + (want ? " is so" : " is not"), have == want);
    };

    is("", true);
    is("screen and (max-width: 40em)", true);
    is("(min-width: 641px)", false);
    is("(600px < width <= 640px)", true);
    is("(prefers-color-scheme: dark)", false);
    m.dark = true;
    is("(prefers-color-scheme: dark)", true);

    // A terminal, which moves nothing about and has no mouse to speak of.
    is("(prefers-reduced-motion)", true);
    is("(hover: hover)", false);
    is("(grid)", true);

    // Neither so nor not so.
    is("(nope)", false);
    is("not (nope)", false);
    is("(min-width: calc(1px + 1px))", false);
}

static void where_a_page_keeps_it() {
    std::cout << "\nwhere a page keeps it:\n";

    const html::document d = html::parse(
        "<link rel=stylesheet href=a.css><style media=print>b</style><link rel=icon href=c>"
        "<link rel='alternate stylesheet' href=d><link rel=StyleSheet href=e media=screen>"
        "<style type=text/less>f</style><body><style>g</style><link rel=stylesheet>"
        "<link rel=stylesheet href=h disabled><svg><style>i</style></svg>");

    std::string all;
    for(const css::source& s : css::sources(d)) all += s.href + s.text + (s.media.empty() ? "" : "/" + s.media) + " ";

    check("in the order it says it", "a.css b/print e/screen g i ", all);

    all.clear();
    for(const css::source& s : css::imports(
            "@charset 'x'; @layer z; @import 'a'; @import url(b) print; @import url('c') layer(q) screen;"
            "@import 'd' supports(display: grid) (min-width: 1px); p{} @import 'e';"))
        all += s.href + " ";

    check("and what it imports, up to its first rule", "a c d ", all);
}

static std::string times(const std::string& s, int n) {
    std::string out;
    for(int i = 0; i < n; i++) out += s;
    return out;
}

static void a_stylesheet_made_to_be_expensive() {
    std::cout << "\na stylesheet made to be expensive:\n";

    // Every one of these ends because something here counts. None is timed: a
    // test that took its whole patience would be the slow one here, and one
    // that had none would not come back.
    const auto survives = [](const std::string& what, const std::string& css, const std::string& page) {
        check(what, "z ", shown("<style>" + css + "</style>" + page + "<p id=z>"));
    };

    survives("a hundred thousand brackets", times("(", 100000), "");
    survives("or blocks", times("a{", 100000), "");
    survives("or selectors in selectors", times(":is(", 100000) + "p{display:none}", "");
    survives("or conditions", "@media " + times("(", 100000) + "width{p{display:none}}", "");
    survives("declarations that are not", "a{" + times("b:c{", 20000), "");

    // Each doubles what the one before it asks.
    survives("rules in rules, each twice over", "p" + times("{& &", 30) + "{display:none}", "");

    const std::string deep = times("<div>", 400) + times("</div>", 400);

    // Every way of picking forty out of four hundred.
    survives("a great many descendants", times("div ", 40) + "a{display:none}", deep + "<a>");
    survives("and at the end of them", times("div ", 40) + "> b > i{display:none}",
             times("<div>", 400) + "<i>" + times("</div>", 400));

    survives("everything having everything", "*:has(* * *:has(q), * * q){display:none}",
             times("<b><i>", 200) + times("</i></b>", 200));
    survives("a long list counted from each of it", ":nth-child(n+90000 of i:not(b)){display:none}",
             times("<i></i>", 5000));

    // Having given up on a page's own, the browser's are still kept to.
    check("and when patience runs out, scripts are still not text", "z ",
          shown("<style>" + times("*:has(* * * * q),", 50) + "q{display:none}</style>" +
                times("<b><i><u>", 150) + times("</u></i></b>", 150) + "<script id=s>x</script><p id=z>"));
}

static void floating() {
    std::cout << "\nfloating:\n";

    const auto of = [](const std::string& page) {
        const html::document d = html::parse("<!DOCTYPE html>" + page);

        css::styles s;
        for(const css::source& from : css::sources(d)) s.add(from.text);

        const css::computed c = s.of(d);

        for(const html::node* n = &d.root(); n; n = n->after(&d.root()))
            if(n->get("id")) return c.at(n);

        return css::style();
    };

    typedef css::style::side side;

    const css::style s = of("<span id=x style=float:left>");

    ok("it is a block, and says what it would have been", s.floats == side::left && s.shown == css::display::block &&
       s.otherwise == css::display::inline_);
    ok("`all` is of this as well", of("<style>#x { all: unset }</style><style>div { float: right }</style><div id=x>").floats == side::none);
    ok("and what is in it does not", of("<div style=float:left><p id=x>").floats == side::none);
}

int main() {
    std::cout << std::unitbuf;

    the_syntax_suite();
    against_a_browser();
    floating();
    how_much_a_selector_weighs();
    what_a_browser_would_say_differently();
    media();
    where_a_page_keeps_it();
    a_stylesheet_made_to_be_expensive();

    // What a green run does not establish: that a page looks as it does in a
    // browser. Four properties are not a layout, and a page that hides
    // something by moving it off the screen has not hidden it here.

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    return failures ? 1 : 0;
}
