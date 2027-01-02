/* -*- mode: C++ c-basic-offset: 4  -*-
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

#include <jlib/util/jinja.hh>

#include <cctype>
#include <charconv>
#include <cstdio>
#include <cstdlib>

namespace jlib {
namespace util {
namespace jinja {

/**
 * The grammar, with the two text rules supplied in combinators.
 *
 * "Everything up to the next tag" cannot be written in ABNF here, because
 * repetition is possessive: `*CHAR "{{"` matches to the end of the input and
 * then has no braces left to match.  until() is that rule, and this is the
 * same shape as RFC 3501's `literal`, which counted() supplies in
 * jlib/net/imap_response.cc for the same reason.
 *
 * check() runs after the definitions, not before -- an undefined rule is only
 * an error once everything that was going to define one has.
 */
const abnf::grammar& grammar()
{
    static const abnf::grammar& g = [] () -> const abnf::grammar& {
        static abnf::grammar h = [] {
            abnf::grammar h = abnf::compile(GRAMMAR);

            // Text runs to the next tag *or to the end of the template*,
            // and that second half is why this is a predicate rather than
            // until(): until() requires its terminator to be present, so a
            // template ending in ordinary text -- which most do -- failed on
            // the last run of characters. The rule reads "up to the next
            // opener" either way; only the end-of-input case differs.
            //
            // Requiring at least one byte is what keeps *node terminating.
            // An alternative that can match empty makes the repetition
            // progress without consuming, and the parse never ends.
            h.define("raw-text", abnf::as("raw-text", abnf::where_pure(
                "text up to the next tag",
                [](std::string_view in, std::size_t& at) {
                    const std::size_t start = at;

                    while(at < in.size()) {
                        // A lone "{" is ordinary text; only "{{", "{%" and
                        // "{#" open a tag. At the very end of the input there
                        // is no next byte to look at, so it is text too.
                        if(in[at] == '{' && at + 1 < in.size() &&
                           (in[at + 1] == '{' || in[at + 1] == '%' ||
                            in[at + 1] == '#'))
                            break;

                        at++;
                    }

                    return at > start;
                })));

            h.define("comment-text",
                     abnf::as("comment-text", abnf::until(abnf::lit("#}"))));

            h.check();

            return h;
        }();

        return h;
    }();

    return g;
}

}
}
}

namespace jlib {
namespace util {
namespace jinja {

// --------------------------------------------------------------------- text

std::string flatten(const text& t)
{
    std::string out;

    for(std::size_t i = 0; i < t.size(); i++) out += t[i].text;

    return out;
}

text literal_text(std::string s)
{
    text t;

    if(!s.empty()) t.push_back(span{ std::move(s), true });

    return t;
}

// -------------------------------------------------------------------- value

value::value() : m_kind(kind::none), m_bool(false), m_number(0) {}
value::value(bool b) : m_kind(kind::boolean), m_bool(b), m_number(0) {}
value::value(long n) : m_kind(kind::number), m_bool(false), m_number(n) {}

value::value(std::string s, bool literal)
    : m_kind(kind::string), m_bool(false), m_number(0)
{
    text t;

    if(!s.empty()) t.push_back(span{ std::move(s), literal });

    m_text = std::make_shared<const text>(std::move(t));
}

value::value(text t)
    : m_kind(kind::string), m_bool(false), m_number(0), m_text(std::make_shared<const text>(std::move(t))) {}

value value::of(std::vector<value> items)
{
    value v;

    v.m_kind = kind::list;
    v.m_items = std::make_shared<const std::vector<value>>(std::move(items));

    return v;
}

value value::of(std::map<std::string, value> fields)
{
    value v;

    v.m_kind = kind::map;
    v.m_fields = std::make_shared<const std::map<std::string, value>>(std::move(fields));

    return v;
}

bool value::truthy() const
{
    switch(m_kind) {
    case kind::none:    return false;
    case kind::boolean: return m_bool;
    case kind::number:  return m_number != 0;
    case kind::string:
        for(const span& s : *m_text) if(!s.text.empty()) return true;
        return false;
    case kind::list:    return !m_items->empty();
    case kind::map:     return !m_fields->empty();
    }

    return false;
}

const text& value::str() const
{
    if(m_kind != kind::string) throw exception("not a string");

    return *m_text;
}

std::string value::flat() const
{
    if(m_kind == kind::string) return flatten(*m_text);
    if(m_kind == kind::number) return std::to_string(m_number);
    if(m_kind == kind::boolean) return m_bool ? "True" : "False";
    if(m_kind == kind::none) return "";

    throw exception("a list or a map has no text");
}

long value::number() const
{
    if(m_kind != kind::number) throw exception("not a number");

    return m_number;
}

const std::vector<value>& value::items() const
{
    if(m_kind != kind::list) throw exception("not a list");

    return *m_items;
}

const std::map<std::string, value>& value::fields() const
{
    if(m_kind != kind::map) throw exception("not a map");

    return *m_fields;
}

bool value::has(const std::string& key) const
{
    return m_kind == kind::map && m_fields->find(key) != m_fields->end();
}

const value& value::at(const std::string& key) const
{
    if(!has(key)) throw exception("no such field '" + key + "'");

    return m_fields->find(key)->second;
}

bool value::operator==(const value& o) const
{
    if(m_kind != o.m_kind) {
        // A template compares a missing field against a string often enough
        // that this has to answer rather than throw: none equals nothing.
        if(m_kind == kind::none || o.m_kind == kind::none) return false;

        return false;
    }

    switch(m_kind) {
    case kind::none:    return true;
    case kind::boolean: return m_bool == o.m_bool;
    case kind::number:  return m_number == o.m_number;
    case kind::string:  return flat() == o.flat();
    case kind::list:    return *m_items == *o.m_items;
    case kind::map:     return *m_fields == *o.m_fields;
    }

    return false;
}

}
}
}

namespace jlib {
namespace util {
namespace jinja {

namespace {

/** Immediate children with this name.  all() would reach into nested blocks. */
abnf::match::list direct(const abnf::match& m, const char* name)
{
    abnf::match::list out;
    const abnf::match::list kids = m.children();

    for(std::size_t i = 0; i < kids.size(); i++)
        if(kids[i].name() == name) out.push_back(kids[i]);

    return out;
}

/**
 * What one rendering may take. A template is somebody else's, and a loop in a
 * loop, or a string that is set to itself and itself again, is in a few lines
 * more than there is time or memory for. A real one is far from either: for
 * ten thousand messages of a thousand letters the templates of tests/ take
 * 280,000 steps at the most, and 24 MiB.
 */
struct budget {
    std::size_t steps = tmpl::STEPS;
    std::size_t bytes = std::size_t(256) << 20;

    void step(std::size_t n = 1)
    {
        if(n > steps) throw tmpl::exception("this template takes too long");

        steps -= n;
    }

    /** Before it is made: so much text is to be written, or joined to something. */
    void take(std::size_t n)
    {
        if(n > bytes) throw tmpl::exception("this template writes too much");

        bytes -= n;
    }

    void take(const text& t) { take(size(t)); }

    /** For @p n letters of the template itself, which are gone through each time. */
    void letters(std::size_t n) { step(1 + n / 64); }

    /** Before it is read from end to end, which for a long one is no one step. */
    void read(const value& v, std::size_t times = 1) { step(times * (size(v) / 1024)); }

private:
    static std::size_t size(const text& t)
    {
        std::size_t n = t.size() * sizeof(span);

        for(const span& one : t) n += one.text.size();

        return n;
    }

    static std::size_t size(const value& v)
    {
        std::size_t n = sizeof(value);

        if(v.type() == value::kind::string) n += size(v.str());
        else if(v.type() == value::kind::list) for(const value& one : v.items()) n += size(one);
        else if(v.type() == value::kind::map) for(const auto& one : v.fields()) n += one.first.size() + size(one.second);

        return n;
    }
};

/**
 * Names bound while rendering: the context, plus set and loop variables.
 *
 * Those of a block, and around it those of the block that
 * it is in. What is set in a loop does not leave it.
 */
struct scope {
    explicit scope(budget& b) : left(&b) {}
    explicit scope(const scope& around) : left(around.left), m_around(&around) {}

    scope& operator=(const scope&) = delete;

    value& operator[](const std::string& name) { return m_own[name]; }

    const value* find(const std::string& name) const
    {
        for(const scope* s = this; s; s = s->m_around) {
            const auto i = s->m_own.find(name);

            if(i != s->m_own.end()) return &i->second;

            // A hundred loops of one turn each are a hundred to go through.
            left->step();
        }

        return nullptr;
    }

    /** What is left for all of the rendering. */
    budget* left;

private:
    const scope* m_around = nullptr;
    std::map<std::string, value> m_own;
};

std::string trim_ws(const std::string& s)
{
    std::size_t b = 0, e = s.size();

    while(b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\n' || s[b] == '\r')) b++;
    while(e > b && (s[e-1] == ' ' || s[e-1] == '\t' || s[e-1] == '\n' || s[e-1] == '\r')) e--;

    return s.substr(b, e - b);
}

/** A quoted literal's characters, with the backslash escapes resolved. */
std::string unquote(const std::string& lit)
{
    if(lit.size() < 2) return std::string();

    const std::string body = lit.substr(1, lit.size() - 2);
    std::string out;

    for(std::size_t i = 0; i < body.size(); i++) {
        if(body[i] != '\\' || i + 1 == body.size()) { out += body[i]; continue; }

        switch(body[++i]) {
        case 'n':  out += '\n'; break;
        case 't':  out += '\t'; break;
        case 'r':  out += '\r'; break;
        case '\\': out += '\\'; break;
        case '\'': out += '\''; break;
        case '"':  out += '"';  break;
        default:   out += '\\'; out += body[i]; break;
        }
    }

    return out;
}

/**
 * Template text, with the whitespace rules applied.
 *
 * Decided from the source either side of the run rather than from its
 * neighbours in the tree, because a run's neighbours may be in a different
 * block -- the text before {% endif %} is the if-body's last node, and the
 * tag that trims it belongs to the block above.  The bytes are unambiguous
 * and always there.
 *
 * Four rules, in precedence order.  An explicit dash beats the defaults, and
 * the defaults are transformers' rather than Jinja's: see jinja.hh.
 */
std::string layout(const std::string& src, std::size_t b, std::size_t e)
{
    std::string t = src.substr(b, e - b);

    // What comes before: "-%}" strips all leading whitespace, a plain block
    // close strips one newline (trim_blocks), an output close strips nothing.
    const bool dash_before = b >= 3 && src[b-3] == '-' &&
        (src.compare(b-2, 2, "%}") == 0 || src.compare(b-2, 2, "#}") == 0 ||
         src.compare(b-2, 2, "}}") == 0);

    const bool block_before = !dash_before && b >= 2 &&
        (src.compare(b-2, 2, "%}") == 0 || src.compare(b-2, 2, "#}") == 0);

    if(dash_before) {
        std::size_t i = 0;

        while(i < t.size() && std::isspace(static_cast<unsigned char>(t[i]))) i++;

        t.erase(0, i);
    }
    else if(block_before) {
        if(t.compare(0, 2, "\r\n") == 0) t.erase(0, 2);
        else if(!t.empty() && t[0] == '\n') t.erase(0, 1);
    }

    // What comes after: "{%-" strips all trailing whitespace, a plain block
    // open strips the run of spaces and tabs back to the line start
    // (lstrip_blocks) but leaves the newline that began the line.
    const bool dash_after = e + 2 < src.size() && src[e+2] == '-' &&
        (src.compare(e, 2, "{%") == 0 || src.compare(e, 2, "{#") == 0 ||
         src.compare(e, 2, "{{") == 0);

    const bool block_after = !dash_after && e + 1 < src.size() &&
        (src.compare(e, 2, "{%") == 0 || src.compare(e, 2, "{#") == 0);

    if(dash_after) {
        std::size_t i = t.size();

        while(i > 0 && std::isspace(static_cast<unsigned char>(t[i-1]))) i--;

        t.erase(i);
    }
    else if(block_after) {
        std::size_t i = t.size();

        while(i > 0 && (t[i-1] == ' ' || t[i-1] == '\t')) i--;

        if(i == 0 || t[i-1] == '\n') t.erase(i);
    }

    return t;
}

// The evaluator is mutually recursive: an expression may contain a block's
// variable and a block's body contains expressions.
value eval(const abnf::match& m, const scope& s);
std::string to_json(const value& v, budget& left, long indent, long depth);
void render_nodes(const std::string& src, const abnf::match& node,
                  scope& s, text& out);

const value& look_up(const std::string& name, const scope& s)
{
    static const value nothing;
    const value* const v = s.find(name);

    return v ? *v : nothing;
}

/**
 * The name, if this expression is nothing but one.
 *
 * "x is defined" asks whether the caller bound x, which the evaluated value
 * cannot answer: an unbound name and a name bound to none both read as none.
 * Walking down to the atom is how the question stays about the name.
 */
std::string bare_name(const abnf::match& m)
{
    abnf::match at = m;

    // Down the precedence chain, refusing as soon as a level has more than
    // one child -- an operator, a filter or a subscript means this is an
    // expression rather than a name.
    const char* chain[] = { "term", "filtered", "postfix", "atom" };

    for(std::size_t i = 0; i < sizeof(chain)/sizeof(chain[0]); i++) {
        const abnf::match::list kids = at.children();

        if(kids.size() != 1 || kids[0].name() != chain[i]) return std::string();

        at = kids[0];
    }

    const abnf::match n = at.child("name");

    return n ? std::string(n.text()) : std::string();
}

/**
 * A number from two, or a refusal. A template is somebody else's, and what is
 * more than a long is undefined here; the least of them by -1 ends a program.
 */
long arithmetic(const std::string& op, long a, long b)
{
    long out = 0;
    bool over = false;

    if(op == "+") over = __builtin_add_overflow(a, b, &out);
    else if(op == "-") over = __builtin_sub_overflow(a, b, &out);
    else if(op == "*") over = __builtin_mul_overflow(a, b, &out);
    else {
        if(b == 0) throw tmpl::exception("division by zero in the template");

        // Towards the lesser one, as Python does, and not towards zero.
        const long rest = b == -1 ? 0 : a % b;
        const bool lower = rest != 0 && (rest < 0) != (b < 0);

        // "/" and "//" alike: integers only.
        if(op == "%") out = lower ? rest + b : rest;
        else if(b == -1) over = __builtin_sub_overflow(0L, a, &out);
        else out = a / b - (lower ? 1 : 0);
    }

    if(over) throw tmpl::exception("a number in the template is too large");

    return out;
}

/**
 * Whether @p what is somewhere in @p all, in a time that is the two of them
 * together (Knuth, Morris and Pratt). std::string::find takes the one times
 * the other, for a text that is nearly there everywhere.
 */
bool holds(const std::string& all, const std::string& what)
{
    if(what.empty()) return true;

    // For each beginning of it, how much of its end is its beginning again.
    std::vector<std::size_t> again(what.size(), 0);

    for(std::size_t i = 1, n = 0; i < what.size(); i++) {
        while(n > 0 && what[i] != what[n]) n = again[n - 1];
        if(what[i] == what[n]) n++;
        again[i] = n;
    }

    std::size_t n = 0;

    for(const char c : all) {
        while(n > 0 && c != what[n]) n = again[n - 1];
        if(c == what[n]) n++;
        if(n == what.size()) return true;
    }

    return false;
}

value eval_atom(const abnf::match& m, const scope& s)
{
    s.left->letters(m.text().size());

    if(const abnf::match str = m.child("string"))
        return value(unquote(std::string(str.text())), true);

    if(const abnf::match n = m.child("number")) {
        const std::string digits(n.text());
        long out = 0;

        if(std::from_chars(digits.data(), digits.data() + digits.size(), out).ec != std::errc())
            throw tmpl::exception("a number in the template is too large");

        return value(out);
    }

    if(const abnf::match b = m.child("boolean")) {
        const std::string t = std::string(b.text());

        return value(t == "true" || t == "True");
    }

    if(m.child("none")) return value();
    if(const abnf::match g = m.child("group")) return eval(g.child("expr"), s);
    if(const abnf::match n = m.child("name")) return look_up(std::string(n.text()), s);

    throw tmpl::exception("an expression this does not understand");
}

value eval_postfix(const abnf::match& m, const scope& s)
{
    const abnf::match::list kids = m.children();

    if(kids.empty()) throw tmpl::exception("an empty expression");

    value v = eval_atom(kids[0], s);

    // The name of the thing being called, kept so that raise_exception can be
    // recognised at the point its arguments arrive.
    std::string called = kids[0].child("name")
        ? std::string(kids[0].child("name").text()) : std::string();

    for(std::size_t i = 1; i < kids.size(); i++) {
        const std::string what = kids[i].name();

        if(what == "attribute") {
            const std::string field = std::string(kids[i].child("name").text());

            v = v.type() == value::kind::map && v.has(field) ? v.at(field) : value();
            called.clear();
        }
        else if(what == "subscript" && kids[i].child("slice")) {
            const abnf::match sl = kids[i].child("slice");
            const abnf::match lo_e = sl.child("slice-lo");
            const abnf::match hi_e = sl.child("slice-hi");

            // Omitted and negative are separate questions.  Reading them
            // positionally conflated them, so "[:-1]" -- drop the last -- came
            // out as "[:]" and kept it.
            const bool has_lo = static_cast<bool>(lo_e);
            const bool has_hi = static_cast<bool>(hi_e);
            const long lo_v = has_lo ? eval(lo_e.child("expr"), s).number() : 0;
            const long hi_v = has_hi ? eval(hi_e.child("expr"), s).number() : 0;

            if(v.type() == value::kind::list) s.left->step(v.items().size() / 16);
            else s.left->read(v);

            const std::size_t n = v.type() == value::kind::list
                ? v.items().size() : v.flat().size();

            // Python's rule: a negative bound counts from the end, and either
            // end clamps rather than throwing.
            long b = has_lo ? (lo_v < 0 ? long(n) + lo_v : lo_v) : 0;
            long e = has_hi ? (hi_v < 0 ? long(n) + hi_v : hi_v) : long(n);

            if(b < 0) b = 0;
            if(e < 0) e = 0;
            if(b > long(n)) b = long(n);
            if(e > long(n)) e = long(n);
            if(e < b) e = b;

            if(v.type() == value::kind::list) {
                const std::vector<value>& all = v.items();

                v = value::of(std::vector<value>(all.begin() + b, all.begin() + e));
            }
            else {
                const std::string all = v.flat();

                v = value(all.substr(std::size_t(b), std::size_t(e - b)), true);
            }

            called.clear();
        }
        else if(what == "subscript") {
            // The expr sits under "index" now that subscript alternates
            // between a slice and an index, so this reaches a level deeper
            // than a strict child().
            const value key = eval(kids[i]["expr"], s);

            if(v.type() == value::kind::list) {
                // A string key on a list is nothing, not element zero.  A
                // missing map field already answers none; a list has to give
                // the same answer or "items['nope']" quietly yields items[0].
                if(key.type() != value::kind::number) v = value();
                else {
                    const long n = key.number();

                    v = n >= 0 && std::size_t(n) < v.items().size()
                        ? v.items()[std::size_t(n)] : value();
                }
            }
            else {
                s.left->read(key);

                const std::string k = key.flat();

                v = v.type() == value::kind::map && v.has(k) ? v.at(k) : value();
            }

            called.clear();
        }
        else if(what == "call-args") {
            // The one call a chat template makes.  Anything else would have
            // to be implemented rather than guessed at, so it says so.
            if(called != "raise_exception")
                throw tmpl::exception("this template calls '" +
                                      (called.empty() ? std::string("something")
                                                      : called) +
                                      "', and only raise_exception() is implemented");

            // The grammar is `arg-list = arg *( ows "," ows arg )`, so the
            // children are `arg` and never `expr` -- this asked for "expr",
            // got an empty list, and indexed [0] on it.  Gemma 2's template
            // calls raise_exception for a system role, so **every** request
            // carrying one segfaulted, which is what a coding harness sends
            // on every turn.
            std::string why;

            if(const abnf::match args = kids[i].child("arg-list")) {
                const abnf::match::list all = direct(args, "arg");

                // Guarded as well as named correctly.  `raise_exception()`
                // with no argument is legal Jinja and reaching for [0] would
                // be undefined behaviour again for a different reason.
                if(!all.empty())
                    if(const abnf::match e = all[0].child("expr"))
                        why = eval(e, s).flat();
            }

            throw tmpl::exception("the template refused" +
                                  (why.empty() ? std::string()
                                               : ": " + why));
        }
    }

    return v;
}

/**
 * A value as JSON, for the tojson filter.
 *
 * indent 0 is the compact form; anything larger is Python's json.dumps
 * layout, which is what a template asking for indent=4 was written against.
 *
 * What it makes is taken from @p left before it is made: quoting what has been
 * quoted is twice as long each time.
 */
std::string to_json(const value& v, budget& left, long indent = 0, long depth = 0)
{
    const std::string pad(std::size_t(indent * (depth + 1)), ' ');
    const std::string close_pad(std::size_t(indent * depth), ' ');
    const std::string nl = indent > 0 ? "\n" : "";
    const std::string sep = indent > 0 ? "," : ", ";

    switch(v.type()) {
    case value::kind::none:    return "null";
    case value::kind::boolean: return v.flat() == "True" ? "true" : "false";
    case value::kind::number:  return v.flat();

    case value::kind::string: {
        std::size_t n = 2;

        for(const span& one : v.str())
            for(const char c : one.text)
                n += c == '"' || c == '\\' || c == '\n' || c == '\t' || c == '\r' ? 2 : static_cast<unsigned char>(c) < 0x20 ? 6 : 1;

        left.take(n);

        const std::string t = v.flat();
        std::string out = "\"";

        out.reserve(n);

        for(std::size_t i = 0; i < t.size(); i++) {
            const unsigned char c = static_cast<unsigned char>(t[i]);

            switch(c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\t': out += "\\t";  break;
            case '\r': out += "\\r";  break;
            default:
                if(c < 0x20) {
                    char b[8];

                    std::snprintf(b, sizeof(b), "\\u%04x", c);
                    out += b;
                }
                else out += char(c);
            }
        }

        return out + "\"";
    }

    case value::kind::list: {
        if(v.items().empty()) return "[]";

        std::string out = "[" + nl;

        for(std::size_t i = 0; i < v.items().size(); i++) {
            if(i) out += sep + nl;

            left.take(pad.size() + sizeof(value));
            out += pad + to_json(v.items()[i], left, indent, depth + 1);
        }

        return out + nl + close_pad + "]";
    }

    case value::kind::map: {
        const std::map<std::string, value>& f = v.fields();

        if(f.empty()) return "{}";

        std::string out = "{" + nl;
        bool first = true;

        for(std::map<std::string, value>::const_iterator i = f.begin();
            i != f.end(); ++i) {
            if(!first) out += sep + nl;

            first = false;
            left.take(pad.size() + sizeof(value));
            out += pad + to_json(value(i->first, true), left) + ": " +
                   to_json(i->second, left, indent, depth + 1);
        }

        return out + nl + close_pad + "}";
    }
    }

    return "null";
}

value apply_filter(const value& v, const abnf::match& f, const scope& s)
{
    const std::string name = std::string(f.child("name").text());

    if(name == "trim") {
        s.left->read(v);

        // Trimming a span list has to keep the spans: the characters go, the
        // provenance of what is left does not change.
        text t = v.type() == value::kind::string ? v.str()
                                                 : literal_text(v.flat());

        std::size_t blank = 0;

        for(; blank < t.size(); blank++) {
            std::string& front = t[blank].text;
            std::size_t i = 0;

            while(i < front.size() &&
                  std::isspace(static_cast<unsigned char>(front[i]))) i++;

            front.erase(0, i);

            if(!front.empty()) break;
        }

        // At once: one by one, each moves all that come after it.
        t.erase(t.begin(), t.begin() + long(blank));

        while(!t.empty()) {
            std::string& back = t.back().text;
            std::size_t i = back.size();

            while(i > 0 && std::isspace(static_cast<unsigned char>(back[i-1]))) i--;

            back.erase(i);

            if(!back.empty()) break;

            t.pop_back();
        }

        return value(t);
    }

    if(name == "length") {
        if(v.type() == value::kind::list)
            return value(static_cast<long>(v.items().size()));

        if(v.type() == value::kind::map)
            return value(static_cast<long>(v.fields().size()));

        s.left->read(v);

        return value(static_cast<long>(v.flat().size()));
    }

    if(name == "tojson") {
        long indent = 0;

        if(const abnf::match args = f.child("call-args"))
            if(const abnf::match list = args.child("arg-list")) {
                const abnf::match::list all = direct(list, "arg");

                for(std::size_t i = 0; i < all.size(); i++)
                    if(const abnf::match kw = all[i].child("kwarg"))
                        if(std::string(kw.child("name").text()) == "indent")
                            indent = eval(kw.child("expr"), s).number();
            }

        // It is written before each line, once for each level.
        if(indent < 0 || indent > 64)
            throw tmpl::exception("tojson(indent=" + std::to_string(indent) + ") is not implemented: from 0 to 64 is");

        // The result is the template's own text, not the value's: it is a
        // *rendering* of the value, produced here, and a model reading it
        // reads punctuation this code wrote.  Marking it literal keeps that
        // honest, at the cost of a caller's string losing its origin when it
        // is serialised -- which is the right trade, because the quotes and
        // braces around it were never theirs.
        return value(to_json(v, *s.left, indent), true);
    }

    throw tmpl::exception("this template uses the filter '" + name +
                          "', which is not implemented");
}

value eval(const abnf::match& m, const scope& s)
{
    const std::string what = m.name();

    if(what == "expr") return eval(m.child("or-expr"), s);

    // or and and yield an *operand*, not a boolean: "a or b" is the first
    // truthy one, else the last, which is what makes "{{ x or 'default' }}"
    // the idiom it is.  Returning true/false works for every use inside an
    // if -- which is why a test suite that only ever puts them there will not
    // notice.
    if(what == "or-expr") {
        const abnf::match::list parts = direct(m, "and-expr");

        if(parts.size() == 1) return eval(parts[0], s);

        value last;

        for(std::size_t i = 0; i < parts.size(); i++) {
            last = eval(parts[i], s);

            if(last.truthy()) return last;
        }

        return last;
    }

    if(what == "and-expr") {
        const abnf::match::list parts = direct(m, "not-expr");

        if(parts.size() == 1) return eval(parts[0], s);

        value last;

        for(std::size_t i = 0; i < parts.size(); i++) {
            last = eval(parts[i], s);

            if(!last.truthy()) return last;
        }

        return last;
    }

    if(what == "not-expr") {
        if(const abnf::match inner = m.child("not-expr"))
            return value(!eval(inner, s).truthy());

        return eval(m.child("comparison"), s);
    }

    if(what == "comparison") {
        const abnf::match::list parts = direct(m, "concat");

        if(const abnf::match t = m.child("is-test")) {
            const value v = eval(parts[0], s);
            const std::string test = std::string(t.child("name").text());

            // From the tree, not from searching the text: a test whose own
            // name contained "not" would otherwise invert the answer.
            const bool negated = static_cast<bool>(t.child("is-not"));
            bool held = false;

            // "defined" is the one that matters: a name that was never bound
            // reads as none, so this is the question of whether the caller
            // supplied it at all.
            // "defined" is a question about the *name*, not the value, so a
            // bare name is looked up in the scope.  Anything else falls back
            // to "is not none", which differs from Jinja only for a caller who
            // deliberately binds a name to none -- Jinja calls that defined
            // and this does not.
            if(test == "defined") {
                const std::string bare = bare_name(parts[0]);

                held = bare.empty() ? v.type() != value::kind::none
                                    : s.find(bare) != nullptr;
            }
            else if(test == "none")     held = v.type() == value::kind::none;
            else if(test == "string")   held = v.type() == value::kind::string;
            else if(test == "number")   held = v.type() == value::kind::number;
            else if(test == "mapping")  held = v.type() == value::kind::map;
            else if(test == "iterable") held = v.type() == value::kind::list ||
                                               v.type() == value::kind::map;
            else
                throw tmpl::exception("the test 'is " + test +
                                      "' is not implemented");

            return value(negated ? !held : held);
        }

        if(parts.size() == 1) return eval(parts[0], s);

        const value l = eval(parts[0], s);
        const value r = eval(parts[1], s);
        const std::string op = trim_ws(std::string(m.child("compare-op").text()));

        s.left->read(l, r.type() == value::kind::list ? 1 + r.items().size() : 1);
        s.left->read(r);

        if(op == "==") return value(l == r);
        if(op == "!=") return value(l != r);

        if(op == "in" || op == "not in") {
            bool found = false;

            if(r.type() == value::kind::list) {
                for(std::size_t i = 0; i < r.items().size() && !found; i++)
                    found = r.items()[i] == l;
            }
            else if(r.type() == value::kind::map) found = r.has(l.flat());
            else found = holds(r.flat(), l.flat());

            return value(op == "in" ? found : !found);
        }

        // The remaining four order their operands.  Numbers compare as
        // numbers and strings compare as strings, which is what Python does;
        // anything else throws.
        //
        // It used to coerce a non-number to zero, under a comment saying the
        // case was not modelled -- which modelled it, as zero, in silence.
        // Saying a thing is unsupported and then quietly supporting it wrongly
        // is the failure this file exists to avoid.
        if(l.type() == value::kind::number && r.type() == value::kind::number) {
            const long a = l.number(), b = r.number();

            if(op == ">")  return value(a >  b);
            if(op == "<")  return value(a <  b);
            if(op == ">=") return value(a >= b);
            if(op == "<=") return value(a <= b);
        }

        if(l.type() == value::kind::string && r.type() == value::kind::string) {
            const std::string a = l.flat(), b = r.flat();

            if(op == ">")  return value(a >  b);
            if(op == "<")  return value(a <  b);
            if(op == ">=") return value(a >= b);
            if(op == "<=") return value(a <= b);
        }

        throw tmpl::exception("'" + op + "' between a " +
                              std::to_string(int(l.type())) + " and a " +
                              std::to_string(int(r.type())) +
                              " is not implemented");
    }

    if(what == "term") {
        const abnf::match::list parts = direct(m, "filtered");

        if(parts.size() == 1) return eval(parts[0], s);

        const abnf::match::list ops = direct(m, "mul-op");
        value acc = eval(parts[0], s);

        for(std::size_t i = 1; i < parts.size(); i++) {
            const value r = eval(parts[i], s);
            const std::string op = std::string(ops[i-1].text());

            if(acc.type() != value::kind::number ||
               r.type() != value::kind::number)
                throw tmpl::exception("'" + op + "' wants two numbers");

            acc = value(arithmetic(op, acc.number(), r.number()));
        }

        return acc;
    }

    if(what == "concat") {
        const abnf::match::list parts = direct(m, "term");

        if(parts.size() == 1) return eval(parts[0], s);

        // "-" is arithmetic; "+" is concatenation when either side is a
        // string, and arithmetic when neither is.  That is Jinja following
        // Python, and it is why this cannot simply join the spans.
        const abnf::match::list ops = direct(m, "add-op");

        // Each of them once: twice is twice as long for each pair of brackets
        // around it, and thirty of those are hours.
        std::vector<value> of;

        for(std::size_t i = 0; i < parts.size(); i++) of.push_back(eval(parts[i], s));

        bool all_plus = true;

        for(std::size_t i = 0; i < ops.size(); i++)
            if(std::string(ops[i].text()) != "+") all_plus = false;

        if(all_plus) {
            bool numeric = true;

            for(const value& v : of) if(v.type() != value::kind::number) numeric = false;

            if(!numeric) {

                // Concatenation is where provenance would be lost if a
                // string were a string: the spans of each part are kept, in
                // order.
                text joined;

                for(const value& v : of) {
                    const text t = v.type() == value::kind::string
                        ? v.str() : literal_text(v.flat());

                    s.left->take(t);
                    joined.insert(joined.end(), t.begin(), t.end());
                }

                return value(joined);
            }
        }

        long acc = 0;

        for(std::size_t i = 0; i < of.size(); i++) {
            if(of[i].type() != value::kind::number)
                throw tmpl::exception("arithmetic on something that is not a "
                                      "number");

            acc = i == 0 ? of[i].number() : arithmetic(std::string(ops[i-1].text()), acc, of[i].number());
        }

        return value(acc);
    }

    if(what == "filtered") {
        value v = eval_postfix(m.child("postfix"), s);
        const abnf::match::list filters = direct(m, "filter");

        for(std::size_t i = 0; i < filters.size(); i++) v = apply_filter(v, filters[i], s);

        return v;
    }

    if(what == "postfix") return eval_postfix(m, s);

    throw tmpl::exception("an expression node this does not understand: " + what);
}

/** The loop variable Jinja exposes inside a for. */
value loop_state(std::size_t i, std::size_t n)
{
    std::map<std::string, value> f;

    f["index0"] = value(static_cast<long>(i));
    f["index"]  = value(static_cast<long>(i + 1));
    f["first"]  = value(i == 0);
    f["last"]   = value(i + 1 == n);
    f["length"] = value(static_cast<long>(n));

    return value::of(f);
}

void render_if(const std::string& src, const abnf::match& m,
               scope& s, text& out)
{
    // Children arrive in order: if-tag, its body, then each elif-part, then
    // any else-part.  The body of the "if" is whatever sits between the tag
    // and the first part that is not a node.
    const abnf::match::list kids = m.children();

    if(eval(kids[0].child("expr"), s).truthy()) {
        for(std::size_t i = 1; i < kids.size(); i++) {
            if(kids[i].name() != "node") break;

            render_nodes(src, kids[i], s, out);
        }

        return;
    }

    for(std::size_t i = 1; i < kids.size(); i++) {
        if(kids[i].name() == "elif-part") {
            if(!eval(kids[i].child("elif-tag").child("expr"), s).truthy()) continue;

            const abnf::match::list body = direct(kids[i], "node");

            for(std::size_t j = 0; j < body.size(); j++) render_nodes(src, body[j], s, out);

            return;
        }

        if(kids[i].name() == "else-part") {
            const abnf::match::list body = direct(kids[i], "node");

            for(std::size_t j = 0; j < body.size(); j++) render_nodes(src, body[j], s, out);

            return;
        }
    }
}

void render_for(const std::string& src, const abnf::match& m,
                scope& s, text& out)
{
    const abnf::match::list kids = m.children();
    const abnf::match tag = kids[0];
    const abnf::match::list names = direct(tag.child("name-list"), "name");
    const value seq = eval(tag.child("expr"), s);

    std::vector<value> items;

    if(seq.type() == value::kind::list) items = seq.items();
    else if(seq.type() == value::kind::map) {
        const std::map<std::string, value>& f = seq.fields();

        for(std::map<std::string, value>::const_iterator i = f.begin();
            i != f.end(); ++i)
            items.push_back(value(i->first, true));
    }

    if(items.empty()) {
        for(std::size_t i = 1; i < kids.size(); i++)
            if(kids[i].name() == "else-part") {
                const abnf::match::list body = direct(kids[i], "node");

                for(std::size_t j = 0; j < body.size(); j++)
                    render_nodes(src, body[j], s, out);
            }

        return;
    }

    for(std::size_t i = 0; i < items.size(); i++) {
        s.left->step();

        // One for each iteration: Jinja scopes the loop variable to the block,
        // and a set inside the body does not escape it.
        scope inner(s);

        if(names.size() == 1) inner[std::string(names[0].text())] = items[i];
        else {
            // "for k, v in items" -- the item has to be a pair-shaped list.
            for(std::size_t k = 0; k < names.size(); k++)
                inner[std::string(names[k].text())] =
                    items[i].type() == value::kind::list &&
                    k < items[i].items().size() ? items[i].items()[k] : value();
        }

        inner["loop"] = loop_state(i, items.size());

        for(std::size_t j = 1; j < kids.size(); j++) {
            if(kids[j].name() != "node") continue;

            render_nodes(src, kids[j], inner, out);
        }
    }
}

/** One node: the single alternative that matched under it. */
void render_nodes(const std::string& src, const abnf::match& node,
                  scope& s, text& out)
{
    s.left->step();

    const abnf::match::list kids = node.children();

    if(kids.empty()) return;

    const abnf::match& m = kids[0];
    const std::string what = m.name();

    if(what == "raw-text") {
        // layout() reads the bytes on either side of this run, which are not
        // part of it -- hence the whole source rather than just the match.
        // Counted as it is there: of blanks there may be nothing left.
        s.left->letters(m.end() - m.begin());

        std::string t = layout(src, m.begin(), m.end());

        if(!t.empty()) {
            const text one{ span{ std::move(t), true } };

            s.left->take(one);
            out.insert(out.end(), one.begin(), one.end());
        }

        return;
    }

    if(what == "comment") return;

    if(what == "output") {
        const value v = eval(m.child("expr"), s);
        const text t = v.type() == value::kind::string ? v.str()
                                                       : literal_text(v.flat());

        s.left->take(t);
        out.insert(out.end(), t.begin(), t.end());

        return;
    }

    if(what == "set-stmt") {
        s[std::string(m.child("name").text())] = eval(m.child("expr"), s);

        return;
    }

    if(what == "if-block")  { render_if(src, m, s, out);  return; }
    if(what == "for-block") { render_for(src, m, s, out); return; }

    throw tmpl::exception("a node this does not understand: " + what);
}

}

// --------------------------------------------------------------------- tmpl

tmpl::tmpl(std::string source)
    : m_source(std::make_shared<const std::string>(std::move(source)))
{
    // The deepest of the templates in tests/ takes 45. 200 are read with 256
    // KiB of stack, and a second thread of macOS has 512: it is on one that a
    // server loads the model somebody asks for.
    abnf::options o;
    o.max_depth = 200;

    const abnf::parse_result r = grammar().at("template").try_parse(*m_source, o);

    if(!r)
        throw exception(std::string("this template does not parse: ") +
                        r.why().what());

    m_root = r.root();
}

text tmpl::render(const value& context, std::size_t steps) const
{
    budget all;
    all.steps = steps;
    scope s(all);

    if(context.type() == value::kind::map) {
        const std::map<std::string, value>& f = context.fields();

        for(std::map<std::string, value>::const_iterator i = f.begin();
            i != f.end(); ++i)
            s[i->first] = i->second;
    }

    const abnf::match t = m_root.name() == "template" ? m_root
                                                      : m_root["template"];

    if(!t) throw exception("the parse produced no template");

    const abnf::match::list nodes = direct(t, "node");
    text out;

    for(std::size_t i = 0; i < nodes.size(); i++)
        render_nodes(*m_source, nodes[i], s, out);

    return out;
}

std::string tmpl::str(const value& context) const
{
    return flatten(render(context));
}

}
}
}
