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

// The HTML tokenizer, against the suite browsers' parsers are tested with.
//
// tests/html5lib/tokenizer is html5lib-tests, unmodified: an input, the state
// to start in, the tokens that have to come out, and the parse errors with
// their positions. All of it is compared, so a test fails for an error
// reported one column out as surely as for a token that is wrong.
//
// What is below that is what the suite does not ask: that the caller can
// change the state between two tokens, what becomes of bytes that are not
// UTF-8, and that anything at all is read to its end.

#include <jlib/util/html.hh>
#include <jlib/util/json.hh>
#include <jlib/util/utf8.hh>

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace html = jlib::util::html;
namespace json = jlib::util::json;

typedef html::tokenizer::state state;
typedef html::token::kind kind;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

/** Printable, so that a failure shows what differs. */
static std::string shown(const std::string& s) {
    static const char* const HEX = "0123456789abcdef";

    std::string out = "\"";

    for(char ch : s) {
        const unsigned char c = (unsigned char)ch;

        if(c >= 0x20 && c < 0x7f && c != '"') out += ch;
        else { out += "\\x"; out += HEX[c >> 4]; out += HEX[c & 15]; }
    }

    return out + "\"";
}

static std::string shown(const std::optional<std::string>& s) {
    return s ? shown(*s) : "null";
}

/** One token as one line, which is how two of them are compared. */
static std::string line_of(const html::token& t) {
    std::string out;

    switch(t.type) {
    case kind::doctype:
        // The suite writes a missing name as null.
        return "DOCTYPE " + (t.name.empty() ? "null" : shown(t.name)) + " " +
            shown(t.public_id) + " " + shown(t.system_id) +
            (t.force_quirks ? " quirks" : "");

    case kind::start_tag: {
        out = "StartTag " + shown(t.name);

        // By name: the suite has them as a JSON object, which has no order.
        std::map<std::string, std::string> sorted;
        for(const html::attribute& a : t.attributes) sorted[a.name] = a.value;
        for(const auto& a : sorted) out += " " + shown(a.first) + "=" + shown(a.second);

        return out + (t.self_closing ? " /" : "");
    }

    case kind::end_tag:                return "EndTag " + shown(t.name);
    case kind::comment:                return "Comment " + shown(t.data);
    case kind::processing_instruction: return "PI " + shown(t.name) + " " + shown(t.data);
    case kind::characters:             return "Character " + shown(t.data);
    case kind::end_of_file:            return "EOF";
    }

    return "?";
}

// ---------------------------------------------------------------------------
// Reading the suite

/**
 * The suite's "double escaped": \uHHHH once more, after JSON has had its turn.
 *
 * @param lone set if there is half a surrogate pair, which UTF-8 cannot hold
 */
static std::string unescape(const std::string& s, bool& lone) {
    const auto unit = [&s](std::size_t i) -> long {
        if(i + 6 > s.size() || s[i] != '\\' || s[i + 1] != 'u') return -1;

        return std::strtol(s.substr(i + 2, 4).c_str(), nullptr, 16);
    };

    std::string out;

    for(std::size_t i = 0; i < s.size(); ) {
        const long hi = unit(i);

        if(hi < 0) { out += s[i++]; continue; }

        i += 6;

        const long lo = hi >= 0xD800 && hi <= 0xDBFF ? unit(i) : -1;

        if(lo >= 0xDC00 && lo <= 0xDFFF) {
            jlib::util::utf8_append(out, char32_t(0x10000 + ((hi - 0xD800) << 10) + (lo - 0xDC00)));
            i += 6;
        }
        else {
            if(hi >= 0xD800 && hi <= 0xDFFF) lone = true;

            jlib::util::utf8_append(out, char32_t(hi));
        }
    }

    return out;
}

static state state_named(const std::string& s) {
    if(s == "Data state")          return state::data;
    if(s == "PLAINTEXT state")     return state::plaintext;
    if(s == "RCDATA state")        return state::rcdata;
    if(s == "RAWTEXT state")       return state::rawtext;
    if(s == "Script data state")   return state::script_data;
    if(s == "CDATA section state") return state::cdata_section;

    std::cerr << "a state this test does not know: " << s << "\n";
    std::exit(1);
}

struct tally { int ran = 0; int bad = 0; int surrogates = 0; int misplaced = 0; };

static void one_file(const std::string& path, const std::string& name, tally& all) {
    std::ifstream in(path + "/" + name, std::ios::binary);

    std::ostringstream text;
    text << in.rdbuf();

    if(!in) { ok(name, false, "cannot be read"); return; }

    const json::object::ptr doc = json::object::create(text.str());
    const json::array::ptr tests = doc->arr("tests");

    tally here;

    for(int i = 0; i < tests->size(); i++) {
        const json::object::ptr t = tests->obj(i);

        const bool twice = t->has("doubleEscaped") && bool(t->get("doubleEscaped"));
        bool lone = false;

        const auto text_of = [&](const std::string& s) { return twice ? unescape(s, lone) : s; };
        const std::string input = text_of(t->get("input"));

        std::vector<std::string> want;

        const json::array::ptr output = t->arr("output");

        for(int k = 0; k < output->size(); k++) {
            const json::array::ptr o = output->arr(k);
            const std::string what = o->get(0);

            const auto optional = [&](unsigned int at) -> std::optional<std::string> {
                if(o->kind(at) == json::object::type_null) return std::nullopt;
                return text_of(o->get(at));
            };

            html::token e;

            if(what == "DOCTYPE") {
                e.type = kind::doctype;
                e.name = optional(1).value_or("");
                e.public_id = optional(2);
                e.system_id = optional(3);
                e.force_quirks = !bool(o->get(4));
            }
            else if(what == "StartTag") {
                e.type = kind::start_tag;
                e.name = text_of(o->get(1));

                const json::object::ptr a = o->obj(2);
                for(const std::string& key : a->keys())
                    e.attributes.push_back({ text_of(key), text_of(a->get(key)) });

                e.self_closing = o->size() > 3;
            }
            else if(what == "ProcessingInstruction") {
                e.type = kind::processing_instruction;
                e.name = text_of(o->get(1));
                e.data = text_of(o->get(2));
            }
            else {
                e.type = what == "EndTag" ? kind::end_tag
                       : what == "Comment" ? kind::comment : kind::characters;
                (e.type == kind::end_tag ? e.name : e.data) = text_of(o->get(1));
            }

            want.push_back(line_of(e));
        }

        want.push_back("EOF");

        if(t->has("errors")) {
            const json::array::ptr errors = t->arr("errors");

            for(int k = 0; k < errors->size(); k++) {
                const json::object::ptr e = errors->obj(k);
                const std::string code = e->get("code");

                int column = e->get("col");

                // The suite is wrong about these. `<?a a` ends at column 6 and
                // it says 4, which is where `<?a` ends, the test beside it.
                // Every other end of file in it is at the end of the file.
                if(code == "eof-in-processing-instruction" &&
                   column != int(input.size()) + 1) {
                    column = int(input.size()) + 1;
                    here.misplaced++;
                }

                want.push_back("error " + code + " " +
                               std::to_string(int(e->get("line"))) + ":" +
                               std::to_string(column));
            }
        }

        std::vector<std::string> states;

        if(t->has("initialStates")) {
            const json::array::ptr s = t->arr("initialStates");
            for(int k = 0; k < s->size(); k++) states.push_back(s->get(k));
        }
        else {
            states.push_back("Data state");
        }

        for(const std::string& s : states) {
            if(lone) { here.surrogates++; continue; }

            std::vector<std::string> got, errors;

            html::tokenizer z(input, [&errors](const html::parse_error& e) {
                errors.push_back("error " + std::string(e.code) + " " +
                                 std::to_string(e.line) + ":" + std::to_string(e.column));
            });

            z.switch_to(state_named(s));
            if(t->has("lastStartTag")) z.last_start_tag(t->get("lastStartTag"));

            html::token tok;
            while(z.next(tok)) got.push_back(line_of(tok));

            got.insert(got.end(), errors.begin(), errors.end());

            here.ran++;

            if(got == want) continue;

            // A few in full. Past that it is one fault many times over.
            if(++here.bad <= 5) {
                std::cout << "  .. " << std::string(t->get("description")) << " [" << s << "]\n"
                          << "     input " << shown(input) << "\n";
                for(const std::string& l : want) std::cout << "     want  " << l << "\n";
                for(const std::string& l : got)  std::cout << "     got   " << l << "\n";
            }
        }
    }

    ok(name, here.bad == 0, std::to_string(here.ran - here.bad) + "/" + std::to_string(here.ran));

    all.ran += here.ran;
    all.bad += here.bad;
    all.surrogates += here.surrogates;
    all.misplaced += here.misplaced;
}

static void the_conformance_suite() {
    std::cout << "\nhtml5lib-tests:\n";

    const char* const src = std::getenv("srcdir");
    const std::string path = std::string(src ? src : "../../tests") + "/html5lib/tokenizer";

    // Not here: xmlViolation.test, which is about turning a document into XML,
    // and nothing in jlib does that.
    static const char* const FILES[] = {
        "contentModelFlags.test", "domjs.test", "entities.test", "escapeFlag.test",
        "namedEntities.test", "numericEntities.test", "pendingSpecChanges.test",
        "test1.test", "test2.test", "test3.test", "test4.test",
        "unicodeChars.test", "unicodeCharsProblematic.test"
    };

    tally all;

    for(const char* f : FILES) one_file(path, f, all);

    // Counted, so that a suite that was not found, or half read, is not a
    // pass; and so that what was left out is a number and not a silence.
    ok("every test in it was run but four", all.ran == 7042, std::to_string(all.ran));
    ok("and those have half a surrogate pair in them", all.surrogates == 4,
       std::to_string(all.surrogates));
    ok("sixteen positions in it are corrected", all.misplaced == 16,
       std::to_string(all.misplaced));
}

// ---------------------------------------------------------------------------
// What it does not ask

static std::vector<std::string> lines(const std::string& input) {
    html::tokenizer z(input);
    html::token t;
    std::vector<std::string> out;

    while(z.next(t)) out.push_back(line_of(t));

    return out;
}

static std::string joined(const std::vector<std::string>& v) {
    std::string out;
    for(const std::string& s : v) out += (out.empty() ? "" : " | ") + s;
    return out;
}

static void the_caller_changes_the_state() {
    std::cout << "\nthe caller can change the state between two tokens:\n";

    // Text before the tag, so the tag is the second of two tokens finished in
    // one go, and what follows it is markup only if nobody says otherwise.
    const std::string page = "a<script>if(a<b)</b></script>c";

    html::tokenizer z(page);
    html::token t;
    std::vector<std::string> out;

    while(z.next(t)) {
        out.push_back(line_of(t));

        if(t.type == kind::start_tag && t.name == "script")
            z.switch_to(state::script_data);
    }

    ok("a script is one run of text",
       joined(out) == "Character \"a\" | StartTag \"script\" | "
                      "Character \"if(a<b)</b>\" | EndTag \"script\" | "
                      "Character \"c\" | EOF", joined(out));

    ok("and markup, if nobody does", joined(lines(page)) != joined(out));

    html::tokenizer done("");
    ok("the end of the file is given once", done.next(t) && t.type == kind::end_of_file);
    ok("and then there is no more", !done.next(t) && !done.next(t));
}

static void cdata_needs_to_be_told() {
    std::cout << "\nCDATA:\n";

    html::tokenizer z("<![CDATA[a<b]]>");
    z.foreign(true);

    html::token t;
    z.next(t);

    ok("is text in svg", line_of(t) == "Character \"a<b\"", line_of(t));
    ok("and a comment in html",
       lines("<![CDATA[a<b]]>")[0] == "Comment \"[CDATA[a<b]]\"", lines("<![CDATA[a<b]]>")[0]);
}

static void bytes_that_are_not_utf8() {
    std::cout << "\nbytes that are not UTF-8:\n";

    const std::string R = "\xef\xbf\xbd";

    const auto text = [](const std::string& s) {
        html::tokenizer z(s);
        html::token t;
        z.next(t);
        return t.data;
    };

    // The Encoding Standard's count, which is one for each sequence that began
    // well and one for each byte that could not begin one.
    ok("a stray continuation", text("a\x80z") == "a" + R + "z", shown(text("a\x80z")));
    ok("a character cut short is one", text("\xf0\x9f\x8dz") == R + "z",
       shown(text("\xf0\x9f\x8dz")));
    ok("and at the very end", text("z\xf0\x9f\x8d") == "z" + R, shown(text("z\xf0\x9f\x8d")));
    ok("half a surrogate pair is three", text("\xed\xa0\x80") == R + R + R,
       shown(text("\xed\xa0\x80")));
    ok("an overlong slash is two", text("\xc0\xaf") == R + R, shown(text("\xc0\xaf")));
    ok("and a good one is left alone", text("\xf0\x9f\x8d\x95") == "\xf0\x9f\x8d\x95");

    // The byte that spoils a character is still itself. If it were eaten, a
    // page could hide a tag from this and not from a browser.
    ok("what spoils one is read as itself",
       joined(lines("\xe2\x82<b>")) == "Character " + shown(R) + " | StartTag \"b\" | EOF",
       joined(lines("\xe2\x82<b>")));
}

static void a_great_many_attributes() {
    std::cout << "\na great many attributes:\n";

    // Across the point where the search for a duplicate changes how it works.
    std::string tag = "<a";

    for(int i = 0; i < 40; i++) tag += " n" + std::to_string(i) + "=" + std::to_string(i);
    for(int i = 0; i < 40; i++) tag += " N" + std::to_string(i) + "=again";

    int duplicates = 0;

    html::tokenizer z(tag + " last>", [&duplicates](const html::parse_error& e) {
        if(std::string(e.code) == "duplicate-attribute") duplicates++;
    });

    html::token t;
    z.next(t);

    bool first = t.attributes.size() == 41;

    for(int i = 0; first && i < 40; i++)
        first = t.attributes[i].name == "n" + std::to_string(i) &&
            t.attributes[i].value == std::to_string(i);

    ok("the first of each is kept, in order", first, std::to_string(t.attributes.size()));
    ok("the rest are duplicates", duplicates == 40, std::to_string(duplicates));
    ok("and what comes after them is not", first && t.attributes[40].name == "last");
}

static void anything_at_all() {
    std::cout << "\nanything at all:\n";

    // Made of the pieces that move the machine about, since bytes at random
    // hardly leave the data state.
    static const std::vector<std::string> PIECES = {
        "<", ">", "/", "!", "-", "--", "<!--", "-->", "--!>", "<!", "?", "<?", "=", "\"", "'",
        "`", "&", "&#", "&#x", ";", "&amp", "&notit;", "[CDATA[", "]]>", "]", "DOCTYPE",
        "PUBLIC", "SYSTEM", "script", "</script", "<script", "title", "a", "Z", "9", " ", "\n",
        "\r", "\r\n", "\t", "\f", std::string(1, '\0'), "\x80", "\xf0\x9f", "\xf0\x9f\x8d\x95",
        "\x01", "xml"
    };

    static const state STARTS[] = {
        state::data, state::rcdata, state::rawtext, state::script_data,
        state::plaintext, state::cdata_section
    };

    std::mt19937 rng(398);

    int unended = 0, invalid = 0, empty = 0, adjacent = 0;

    for(int i = 0; i < 20000; i++) {
        std::string input;

        for(unsigned int n = rng() % 24; n > 0; n--) input += PIECES[rng() % PIECES.size()];

        html::tokenizer z(input);
        z.switch_to(STARTS[rng() % 6]);
        z.last_start_tag("script");

        html::token t;
        kind before = kind::end_of_file;
        std::size_t count = 0;

        // A token is at least one character of input, but for the end.
        while(z.next(t) && ++count <= input.size() + 1) {
            if(!jlib::util::utf8_valid(t.data) || !jlib::util::utf8_valid(t.name)) invalid++;
            if(t.type == kind::characters && t.data.empty()) empty++;
            if(t.type == kind::characters && before == kind::characters) adjacent++;

            before = t.type;
        }

        if(before != kind::end_of_file || count == 0 || z.next(t)) unended++;
    }

    ok("it always comes to the end", unended == 0, std::to_string(unended));
    ok("and what it gives is always UTF-8", invalid == 0, std::to_string(invalid));
    ok("no run of characters is empty", empty == 0, std::to_string(empty));
    ok("or next to another", adjacent == 0, std::to_string(adjacent));
}

int main() {
    std::cout << std::unitbuf;

    the_conformance_suite();
    the_caller_changes_the_state();
    cdata_needs_to_be_told();
    bytes_that_are_not_utf8();
    a_great_many_attributes();
    anything_at_all();

    // What a green run does not establish: that a page comes out right. Which
    // state to be in after a <title> is the tree construction stage's to say,
    // and there is not one yet.
    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    return failures ? 1 : 0;
}
