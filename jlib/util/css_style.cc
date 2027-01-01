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

// Selectors 4, as much of it as is in use, and CSS Cascade 5: which elements a
// rule is about, and which rule wins. css.cc has read the rules by now.

#include <jlib/util/css.hh>
#include <jlib/util/utf8.hh>

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <map>
#include <optional>
#include <unordered_set>

namespace jlib {
namespace util {
namespace css {

namespace {

typedef token::kind kind;
typedef html::node node;

/** How deep selectors go in selectors, and rules in rules. */
const int DEEPEST = 32;

/** How many simple selectors are tried, for a page, before giving up. */
const std::size_t PATIENCE = 50000000;

std::string lower(std::string_view s) {
    std::string out(s);

    for(char& c : out) if(c >= 'A' && c <= 'Z') c = char(c + 0x20);

    return out;
}

bool one_of(std::string_view s, std::initializer_list<std::string_view> all) {
    return std::find(all.begin(), all.end(), s) != all.end();
}

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r'; }

std::size_t skip_space(const tokens& all, std::size_t i, std::size_t end) {
    while(i < end && all[i].is(kind::whitespace)) i++;

    return i;
}

std::size_t past(const tokens& all, std::size_t i, std::size_t end) {
    return all[i].close ? std::min(all[i].close + 1, end) : i + 1;
}

/** Split at the commas that are not inside anything. */
std::vector<part> split(const tokens& all, part p) {
    std::vector<part> out;
    std::size_t start = p.begin;

    for(std::size_t i = p.begin; i < p.end; i = past(all, i, p.end)) {
        if(all[i].is(kind::comma)) {
            out.push_back({ start, i });
            start = i + 1;
        }
    }

    out.push_back({ start, p.end });

    return out;
}

// ---------------------------------------------------------------------------
// Selectors

/** Ids, then classes and what counts as one, then types. */
struct weight {
    unsigned int a = 0, b = 0, c = 0;

    bool operator<(const weight& o) const {
        return a != o.a ? a < o.a : b != o.b ? b < o.b : c < o.c;
    }

    weight& operator+=(const weight& o) {
        a += o.a; b += o.b; c += o.c;
        return *this;
    }
};

struct selector;

typedef std::vector<selector> selectors;

/** One simple selector. */
struct simple {
    enum class test {
        type, any, id, cls, attribute,
        is, has, no,
        root, empty, nth, link, enabled, disabled, checked, required, optional,
        read_only, placeholder, open, language, heading,
        always, never
    };

    test what = test::always;

    std::string name;                       ///< as written; an attribute's, a class
    std::string folded;                     ///< and in lower case
    std::string value;                      ///< an attribute's
    char op = 0;                            ///< before the `=`, or `=`, or 0 for none

    enum class letters { as_usual, same, any } letters = letters::as_usual;

    int a = 0, b = 0;                       ///< of an nth
    bool from_end = false;
    bool of_type = false;

    std::vector<int> levels;                ///< of a heading

    /** Any of these; or, for an nth, none for `of` not being there. */
    std::shared_ptr<const selectors> inside;
};

/** What stands between two combinators. */
struct compound {
    std::vector<simple> all;

    /** How this is related to the one on its left: 0 if there is none. */
    char relation = 0;
};

/** A complex selector, left to right. */
struct selector {
    std::vector<compound> parts;
    weight heavy;

    /** It is about something that is not an element, `::before` say. */
    bool nothing = false;
};

/** A stylesheet's `@namespace` rules: prefix to namespace, and "" by default. */
typedef std::map<std::string, std::optional<html::space> > spaces;

/**
 * 16, the grammar:
 *
 *     <complex-selector-list> = <complex-selector>#
 *     <relative-selector-list> = <relative-selector>#
 *     <complex-selector> = <complex-selector-unit> [ <combinator>? <complex-selector-unit> ]*
 *     <complex-selector-unit> = [ <compound-selector>? <pseudo-compound-selector>* ]!
 *     <relative-selector> = <combinator>? <complex-selector>
 *     <compound-selector> = [ <type-selector>? <subclass-selector>* ]!
 *     <pseudo-compound-selector> =  <pseudo-element-selector> <pseudo-class-selector>*
 *     <combinator> = '>' | '+' | '~'
 *     <wq-name> = <ns-prefix>? <ident-token>
 *     <ns-prefix> = [ <ident-token> | '*' ]? '|'
 *     <type-selector> = <wq-name> | <ns-prefix>? '*'
 *     <subclass-selector> = <id-selector> | <class-selector> |
 *                           <attribute-selector> | <pseudo-class-selector>
 *     <id-selector> = <hash-token>
 *     <class-selector> = '.' <ident-token>
 *     <attribute-selector> = '[' <wq-name> ']' |
 *         '[' <wq-name> <attr-matcher> [ <string-token> | <ident-token> ] <attr-modifier>? ']'
 *     <attr-matcher> = [ '~' | '|' | '^' | '$' | '*' ]? '='
 *     <attr-modifier> = i | s
 *     <pseudo-class-selector> = : <ident-token> |
 *                               : <function-token> <any-value> )
 *     <pseudo-element-selector> = : <pseudo-class-selector> | <legacy-pseudo-element-selector>
 *
 * And `&`, from CSS Nesting, which may stand wherever a subclass selector may.
 */
class reader {
public:
    /**
     * @param parent what `&` is: the selectors of the rule this one is in
     */
    reader(const tokens& all, const spaces& s,
           std::shared_ptr<const selectors> parent = std::shared_ptr<const selectors>())
        : m_all(all), m_spaces(s), m_parent(std::move(parent))
    {}

    enum class list { strict, forgiving, relative, nested };

    /** @return whether it is one. A single bad selector spoils a strict list */
    bool read(part p, list how, selectors& out, int depth = 0) {
        if(depth > DEEPEST) return false;

        const bool within = m_in_has;

        m_in_has = m_in_has || how == list::relative;

        struct leave {
            bool& was;
            bool before;
            ~leave() { was = before; }
        } back = { m_in_has, within };

        for(const part& one : split(m_all, p)) {
            selector s;

            if(complex(one, how, s, depth)) out.push_back(std::move(s));
            else if(how != list::forgiving) return false;
        }

        return true;
    }

private:
    bool complex(part p, list how, selector& out, int depth) {
        std::size_t i = skip_space(m_all, p.begin, p.end);
        std::size_t end = p.end;

        while(end > i && m_all[end - 1].is(kind::whitespace)) end--;

        if(i == end) return false;

        bool ampersand = false;
        char relation = 0;

        if(how == list::relative || how == list::nested) {
            relation = combinator(i, end);

            if(how == list::relative || relation) {
                // What it is relative to: the element `:has()` is asked of, or
                // the rule this rule is in.
                compound c;
                if(how == list::nested) c.all.push_back(parent(out));
                out.parts.push_back(std::move(c));

                if(!relation) relation = ' ';
                ampersand = true;
            }
        }

        for(;;) {
            compound c;

            c.relation = relation;

            if(!unit(i, end, c, out, ampersand, depth)) return false;

            out.parts.push_back(std::move(c));

            if(i == end) break;

            relation = combinator(i, end);

            if(!relation || i == end) return false;
        }

        if(how == list::nested && !ampersand) {
            // Without an `&` it is as if there were one, and a space.
            compound c;
            c.all.push_back(parent(out));
            out.parts.front().relation = ' ';
            out.parts.insert(out.parts.begin(), std::move(c));
        }

        return true;
    }

    /** White space is one too, if there is nothing else. 0 for not even that. */
    char combinator(std::size_t& i, std::size_t end) {
        const std::size_t start = i;

        i = skip_space(m_all, i, end);

        for(const char c : { '>', '+', '~' }) {
            if(i < end && m_all[i].is(c)) {
                i = skip_space(m_all, i + 1, end);
                return c;
            }
        }

        return i > start ? ' ' : 0;
    }

    static weight heaviest(const selectors& all) {
        weight w;
        for(const selector& s : all) w = std::max(w, s.heavy);
        return w;
    }

    simple parent(selector& out) {
        simple s;

        if(m_parent) {
            s.what = simple::test::is;
            s.inside = m_parent;
            out.heavy += heaviest(*m_parent);
        }
        else {
            // Outside any rule `&` is `:scope`, which is the root.
            s.what = simple::test::root;
            out.heavy.b++;
        }

        return s;
    }

    /** The prefix of a name, `svg|a`, if there is one. */
    bool prefix(std::size_t& i, std::size_t end, std::optional<html::space>& in, bool& any) {
        std::string name;
        std::size_t bar = i;

        if(bar < end && (m_all[bar].is(kind::ident) || m_all[bar].is('*')))
            name = m_all[bar++].text;

        if(bar + 1 >= end || !m_all[bar].is('|') || m_all[bar + 1].is('=') ||
           m_all[bar + 1].is('|')) {
            // No prefix, so the default there is, or any at all.
            const auto d = m_spaces.find("");

            any = d == m_spaces.end();
            if(!any) in = d->second;
            return true;
        }

        i = bar + 1;
        any = name == "*";

        if(!any) {
            const auto s = m_spaces.find(name);

            // `|a` is in no namespace, where nothing in a page is.
            if(!name.empty() && s == m_spaces.end()) return false;
            if(!name.empty()) in = s->second;
        }

        return true;
    }

    bool unit(std::size_t& i, std::size_t end, compound& c, selector& out, bool& ampersand,
              int depth) {
        const std::size_t start = i;

        // <type-selector>
        if(m_all[i].is(kind::ident) || m_all[i].is('*') || m_all[i].is('|')) {
            std::optional<html::space> in;
            bool any = false;

            if(!prefix(i, end, in, any)) return false;
            if(i == end) return false;

            simple s;

            if(m_all[i].is(kind::ident)) {
                s.what = simple::test::type;
                s.name = m_all[i].text;
                s.folded = lower(s.name);
                out.heavy.c++;
            }
            else if(m_all[i].is('*')) {
                s.what = simple::test::any;
            }
            else {
                return false;
            }

            if(!any) {
                // Which namespace goes in `a`, less one; b says there is one.
                s.a = in ? int(*in) : -1;
                s.b = 1;
            }

            c.all.push_back(std::move(s));
            i++;
        }

        while(i < end) {
            const token& t = m_all[i];

            if(t.is('&')) {
                c.all.push_back(parent(out));
                ampersand = true;
                i++;
            }
            else if(t.is(kind::hash)) {
                if(!t.identifier) return false;

                simple s;
                s.what = simple::test::id;
                s.name = t.text;
                s.folded = lower(t.text);
                c.all.push_back(std::move(s));
                out.heavy.a++;
                i++;
            }
            else if(t.is('.')) {
                if(i + 1 == end || !m_all[i + 1].is(kind::ident)) return false;

                simple s;
                s.what = simple::test::cls;
                s.name = m_all[i + 1].text;
                s.folded = lower(s.name);
                c.all.push_back(std::move(s));
                out.heavy.b++;
                i += 2;
            }
            else if(t.is(kind::open_square)) {
                simple s;
                if(!attribute({ i + 1, std::min(t.close, end) }, s)) return false;
                c.all.push_back(std::move(s));
                out.heavy.b++;
                i = past(m_all, i, end);
            }
            else if(t.is(kind::colon)) {
                if(!pseudo(i, end, c, out, ampersand, depth)) return false;
            }
            else {
                break;
            }
        }

        return i > start;
    }

    bool attribute(part p, simple& s) {
        std::size_t i = skip_space(m_all, p.begin, p.end);

        std::optional<html::space> in;
        bool any = false;

        if(!prefix(i, p.end, in, any)) return false;
        if(i == p.end || !m_all[i].is(kind::ident)) return false;

        s.what = simple::test::attribute;
        s.name = m_all[i].text;
        s.folded = lower(s.name);

        i = skip_space(m_all, i + 1, p.end);

        if(i == p.end) return true;

        s.op = '=';

        for(const char c : { '~', '|', '^', '$', '*' }) {
            if(m_all[i].is(c)) {
                s.op = c;
                i++;
                break;
            }
        }

        if(i == p.end || !m_all[i].is('=')) return false;

        i = skip_space(m_all, i + 1, p.end);

        if(i == p.end || !(m_all[i].is(kind::ident) || m_all[i].is(kind::string))) return false;

        s.value = m_all[i].text;

        i = skip_space(m_all, i + 1, p.end);

        if(i < p.end) {
            const std::string flag = m_all[i].is(kind::ident) ? lower(m_all[i].text) : "";

            if(flag == "i") s.letters = simple::letters::any;
            else if(flag == "s") s.letters = simple::letters::same;
            else return false;

            i = skip_space(m_all, i + 1, p.end);
        }

        return i == p.end;
    }

    bool pseudo(std::size_t& i, std::size_t end, compound& c, selector& out, bool& ampersand,
                int depth) {
        if(++i == end) return false;

        const bool element = m_all[i].is(kind::colon);

        if(element && ++i == end) return false;

        const token& t = m_all[i];

        if(!t.is(kind::ident) && !t.is(kind::function)) return false;

        const std::string name = lower(t.text);
        const bool function = t.is(kind::function);
        const part args = { i + 1, function ? std::min(t.close, end) : i + 1 };

        i = past(m_all, i, end);

        if(element || (!function && one_of(name, { "before", "after", "first-line", "first-letter" }))) {
            // None of them is an element, so all that matters is whether a
            // browser would know it: a list with one it does not is no list.
            if(!one_of(name, { "before", "after", "first-line", "first-letter", "selection",
                               "marker", "placeholder", "backdrop", "cue", "slotted", "part",
                               "file-selector-button", "view-transition", "view-transition-group",
                               "view-transition-image-pair", "view-transition-new",
                               "view-transition-old", "details-content", "target-text",
                               "search-text", "spelling-error", "grammar-error", "highlight",
                               "picker", "picker-icon", "checkmark", "column", "scroll-marker",
                               "scroll-marker-group", "scroll-button" }) &&
               name.compare(0, 8, "-webkit-") != 0)
                return false;

            out.nothing = true;
            out.heavy.c++;
            return true;
        }

        simple s;

        if(!pseudo_class(name, function, args, s, out, ampersand, depth)) return false;

        c.all.push_back(std::move(s));

        return true;
    }

    bool pseudo_class(const std::string& name, bool function, part args, simple& s,
                      selector& out, bool& ampersand, int depth) {
        typedef simple::test test;

        if(function) {
            if(one_of(name, { "is", "where", "not", "has", "-webkit-any" })) {
                auto in = std::make_shared<selectors>();

                const bool not_ = name == "not", has = name == "has";

                // "The :has() pseudo-class cannot be nested."
                if(has && m_in_has) return false;

                if(!read(args, not_ ? list::strict : has ? list::relative : list::forgiving,
                         *in, depth + 1))
                    return false;

                // `::before` has no place in any of these.
                for(auto k = in->begin(); k != in->end(); ) {
                    if(!k->nothing) ++k;
                    else if(not_ || has) return false;
                    else k = in->erase(k);
                }

                if(name != "where") out.heavy += heaviest(*in);

                for(std::size_t k = args.begin; k < args.end; k++)
                    if(m_all[k].is('&')) ampersand = true;

                s.what = not_ ? test::no : has ? test::has : test::is;
                s.inside = std::move(in);
                return true;
            }

            out.heavy.b++;

            if(one_of(name, { "nth-child", "nth-last-child", "nth-of-type", "nth-last-of-type" })) {
                s.what = test::nth;
                s.from_end = name.find("last") != std::string::npos;
                s.of_type = name.find("type") != std::string::npos;

                part formula = args;

                for(std::size_t k = args.begin; k < args.end && !s.of_type; k = past(m_all, k, args.end)) {
                    if(!m_all[k].is(kind::ident) || lower(m_all[k].text) != "of") continue;

                    auto in = std::make_shared<selectors>();

                    if(!read({ k + 1, args.end }, list::strict, *in, depth + 1)) return false;

                    out.heavy += heaviest(*in);
                    s.inside = std::move(in);
                    formula.end = k;
                    break;
                }

                return an_plus_b(m_all, formula, s.a, s.b);
            }

            if(name == "lang") {
                s.what = test::language;

                for(const part& p : split(m_all, args)) {
                    const std::size_t k = skip_space(m_all, p.begin, p.end);

                    if(k == p.end || !(m_all[k].is(kind::ident) || m_all[k].is(kind::string)))
                        return false;

                    s.value += lower(m_all[k].text) + ",";
                }

                return true;
            }

            if(name == "heading") {
                s.what = test::heading;

                for(const part& p : split(m_all, args)) {
                    const std::size_t k = skip_space(m_all, p.begin, p.end);

                    if(k == p.end || !m_all[k].is(kind::number) || !m_all[k].integer) return false;

                    s.levels.push_back(int(m_all[k].number));
                }

                return true;
            }

            if(name == "dir") {
                // jlib: nothing here works out which way text runs.
                const std::size_t k = skip_space(m_all, args.begin, args.end);

                s.what = k < args.end && lower(m_all[k].text) == "ltr" ? test::always : test::never;
                return true;
            }

            s.what = test::never;

            return one_of(name, { "host", "host-context", "state", "current",
                                  "active-view-transition-type" });
        }

        out.heavy.b++;

        const auto nth = [&s](bool end, bool type) {
            s.what = test::nth;
            s.a = 0;
            s.b = 1;
            s.from_end = end;
            s.of_type = type;
            return true;
        };

        if(name == "first-child")   return nth(false, false);
        if(name == "last-child")    return nth(true, false);
        if(name == "first-of-type") return nth(false, true);
        if(name == "last-of-type")  return nth(true, true);

        if(one_of(name, { "only-child", "only-of-type" })) {
            // Both the first and the last, as two of them in one.
            auto in = std::make_shared<selectors>();
            selector both;
            both.parts.emplace_back();

            for(const bool end : { false, true }) {
                nth(end, name == "only-of-type");
                both.parts[0].all.push_back(s);
            }

            in->push_back(std::move(both));
            s = simple();
            s.what = test::is;
            s.inside = std::move(in);
            return true;
        }

        static const std::unordered_map<std::string_view, test> KNOWN = {
            { "root", test::root }, { "scope", test::root }, { "empty", test::empty },
            { "link", test::link }, { "any-link", test::link }, { "-webkit-any-link", test::link },
            { "enabled", test::enabled }, { "disabled", test::disabled },
            { "checked", test::checked }, { "required", test::required },
            { "optional", test::optional }, { "read-only", test::read_only },
            { "placeholder-shown", test::placeholder }, { "open", test::open },
            { "heading", test::heading }, { "defined", test::always }
        };

        const auto k = KNOWN.find(name);

        if(k != KNOWN.end()) {
            s.what = k->second;
            return true;
        }

        if(name == "read-write") {
            simple in;
            in.what = test::read_only;

            auto list = std::make_shared<selectors>();
            list->emplace_back();
            list->back().parts.emplace_back();
            list->back().parts[0].all.push_back(std::move(in));

            s.what = test::no;
            s.inside = std::move(list);
            return true;
        }

        // What only happens where somebody is pointing at things, or typing, or
        // playing them. None of it is so of a page just read.
        s.what = test::never;

        return one_of(name, { "hover", "active", "focus", "focus-visible", "focus-within",
                              "visited", "target", "target-within", "target-current", "fullscreen",
                              "modal", "popover-open", "picture-in-picture", "playing", "paused",
                              "seeking", "buffering", "stalled", "muted", "volume-locked",
                              "autofill", "-webkit-autofill", "user-valid", "user-invalid",
                              "valid", "invalid", "in-range", "out-of-range", "indeterminate",
                              "default", "blank", "current", "past", "future", "host",
                              "has-slotted", "active-view-transition", "local-link",
                              "interest-source", "interest-target" });
    }

    const tokens& m_all;
    const spaces& m_spaces;
    std::shared_ptr<const selectors> m_parent;
    bool m_in_has = false;
};

// ---------------------------------------------------------------------------
// Matching

/** A document's elements, with what a selector asks of them worked out once. */
class matcher {
public:
    matcher(const html::document& page, std::size_t patience)
        : m_patience(patience), m_quirks(page.mode() == html::document::quirks::full)
    {
        for(const node* n = page.root().first; n; n = n->next)
            if(n->type == node::kind::element) m_root = n;
    }

    struct facts {
        std::vector<std::string> classes;
        std::string id;
    };

    /** In quirks mode, in lower case. */
    const facts& of(const node* n) {
        const auto i = m_facts.find(n);

        if(i != m_facts.end()) return i->second;

        facts& f = m_facts[n];

        if(const std::string* const c = n->get("class")) {
            for(std::size_t at = 0; at < c->size(); ) {
                while(at < c->size() && is_space((*c)[at])) at++;

                std::size_t end = at;

                while(end < c->size() && !is_space((*c)[end])) end++;

                if(end > at) f.classes.push_back(fold(c->substr(at, end - at)));

                at = end;
            }
        }

        if(const std::string* const id = n->get("id")) f.id = fold(*id);

        return f;
    }

    bool quirks() const { return m_quirks; }

    bool any(const selectors& all, const node* n) {
        return std::any_of(all.begin(), all.end(),
                           [&](const selector& s) { return one(s, n); });
    }

    bool one(const selector& s, const node* n) {
        return m_patience > 0 && !s.nothing && from(s, s.parts.size() - 1, n);
    }

private:
    std::string fold(std::string s) const { return m_quirks ? lower(s) : s; }

    static const node* parent_of(const node* n) {
        n = n->parent;

        return n && n->type == node::kind::element ? n : nullptr;
    }

    static const node* before(const node* n) {
        do n = n->previous; while(n && n->type != node::kind::element);

        return n;
    }

    /** Whether `n` is parts[i], and what is to the left of that is there too. */
    bool from(const selector& s, std::size_t i, const node* n) {
        const compound& c = s.parts[i];

        for(const simple& t : c.all) if(!is(t, n)) return false;

        switch(c.relation) {
        case 0:
            return true;
        case '>':
            n = parent_of(n);
            return n && from(s, i - 1, n);
        case '+':
            n = before(n);
            return n && from(s, i - 1, n);
        case ' ':
            while((n = parent_of(n)) != nullptr) if(from(s, i - 1, n)) return true;
            return false;
        case '~':
            while((n = before(n)) != nullptr) if(from(s, i - 1, n)) return true;
            return false;
        }

        return false;
    }

    /**
     * `:has()`, where parts[0] stands for the element asked of. Looked for from
     * there, forwards, which is the one time a selector is read left to right.
     */
    bool has(const selector& s, std::size_t i, const node* n) {
        if(i == s.parts.size()) return true;

        const compound& c = s.parts[i];

        const auto good = [&](const node* m) {
            if(m->type != node::kind::element) return false;

            for(const simple& t : c.all) if(!is(t, m)) return false;

            return has(s, i + 1, m);
        };

        switch(c.relation) {
        case '>':
            for(const node* m = n->first; m; m = m->next) if(good(m)) return true;
            return false;
        case '+':
            for(const node* m = n->next; m; m = m->next)
                if(m->type == node::kind::element) return good(m);
            return false;
        case '~':
            for(const node* m = n->next; m; m = m->next) if(good(m)) return true;
            return false;
        default:
            for(const node* m = n->after(n); m; m = m->after(n)) if(good(m)) return true;
            return false;
        }
    }

    bool is(const simple& s, const node* n) {
        typedef simple::test test;

        // Out of patience: nothing matches, and not even `:not()` does.
        if(m_patience == 0) return false;

        m_patience--;

        switch(s.what) {
        case test::type:
            if(s.b && int(n->in) != s.a) return false;
            return n->in == html::space::html ? n->name == s.folded : n->name == s.name;

        case test::any:   return !s.b || int(n->in) == s.a;
        case test::id:    return of(n).id == (m_quirks ? s.folded : s.name) && !of(n).id.empty();

        case test::cls: {
            const std::vector<std::string>& c = of(n).classes;
            return std::find(c.begin(), c.end(), m_quirks ? s.folded : s.name) != c.end();
        }

        case test::attribute: return attribute(s, n);
        case test::is:        return any(*s.inside, n);
        case test::no:        return !any(*s.inside, n) && m_patience > 0;

        case test::has:
            return std::any_of(s.inside->begin(), s.inside->end(),
                               [&](const selector& in) { return has(in, 1, n); });

        case test::root:  return n == m_root;

        case test::empty:
            for(const node* c = n->first; c; c = c->next)
                if(c->type == node::kind::element || c->type == node::kind::text) return false;
            return true;

        case test::nth: {
            const long at = position(s, n);

            if(at == 0) return false;
            if(s.a == 0) return at == s.b;

            return (at - s.b) % s.a == 0 && (at - s.b) / s.a >= 0;
        }

        case test::link:
            return (n->name == "a" || n->is("area")) && n->get("href");

        case test::enabled:
        case test::disabled: {
            if(n->in != html::space::html ||
               !one_of(n->name, { "button", "input", "select", "textarea", "optgroup",
                                  "option", "fieldset" }))
                return false;

            return disabled(n) == (s.what == test::disabled);
        }

        case test::checked:
            return (n->is("input") && n->get("checked") && is_type(n, { "checkbox", "radio" })) ||
                (n->is("option") && n->get("selected"));

        case test::required:
        case test::optional:
            return (n->is("input") || n->is("select") || n->is("textarea")) &&
                !n->get("required") == (s.what == test::optional);

        case test::read_only:
            if(n->is("textarea") || (n->is("input") &&
               !is_type(n, { "hidden", "range", "color", "checkbox", "radio", "file", "submit",
                             "image", "reset", "button" })))
                return n->get("readonly") || disabled(n);
            for(const node* e = n; e; e = parent_of(e))
                if(const std::string* const v = e->get("contenteditable"))
                    return lower(*v) == "false";
            return true;

        case test::placeholder: {
            const std::string* const v = n->get("value");

            return (n->is("input") && n->get("placeholder") && (!v || v->empty())) ||
                (n->is("textarea") && n->get("placeholder") && !n->first);
        }

        case test::open:
            return (n->is("details") || n->is("dialog")) && n->get("open");

        case test::heading: {
            if(n->in != html::space::html || n->name.size() != 2 || n->name[0] != 'h' ||
               n->name[1] < '1' || n->name[1] > '6')
                return false;

            return s.levels.empty() ||
                std::find(s.levels.begin(), s.levels.end(), n->name[1] - '0') != s.levels.end();
        }

        case test::language: {
            for(; n; n = parent_of(n)) {
                const std::string* const l = n->get("lang");

                if(!l) continue;

                const std::string have = lower(*l);

                for(std::size_t at = 0; at < s.value.size(); ) {
                    const std::size_t end = s.value.find(',', at);
                    const std::string want = s.value.substr(at, end - at);

                    if(!want.empty() && have.compare(0, want.size(), want) == 0 &&
                       (have.size() == want.size() || have[want.size()] == '-'))
                        return true;

                    at = end + 1;
                }

                return false;
            }

            return false;
        }

        case test::always: return true;
        case test::never:  return false;
        }

        return false;
    }

    static bool is_type(const node* n, std::initializer_list<std::string_view> all) {
        const std::string* const t = n->get("type");

        return t && one_of(lower(*t), all);
    }

    static bool disabled(const node* n) {
        if(n->get("disabled")) return true;

        if(n->is("option")) {
            const node* const p = parent_of(n);
            return p && p->is("optgroup") && p->get("disabled");
        }

        if(n->is("optgroup")) return false;

        // By a fieldset, unless it is in that fieldset's first legend.
        for(const node* child = n; const node* const p = parent_of(child); child = p) {
            if(!p->is("fieldset") || !p->get("disabled")) continue;

            const node* legend = p->first;
            while(legend && !legend->is("legend")) legend = legend->next;

            if(child != legend) return true;
        }

        return false;
    }

    bool attribute(const simple& s, const node* n) {
        // Names in html are in lower case whatever the page said, and are asked
        // for that way. In svg they are as they are.
        const std::string* const have = n->get(n->in == html::space::html ? s.folded : s.name);

        if(!have) return false;
        if(!s.op) return true;

        // The standard has a list of attributes whose values are read without
        // regard to case, by CSS as well as by html.
        const bool fold = s.letters == simple::letters::any ||
            (s.letters == simple::letters::as_usual && n->in == html::space::html &&
             one_of(s.folded, { "accept", "accept-charset", "align", "alink", "axis", "bgcolor",
                                "charset", "checked", "clear", "codetype", "color", "compact",
                                "declare", "defer", "dir", "direction", "disabled", "enctype",
                                "face", "frame", "hreflang", "http-equiv", "lang", "language",
                                "link", "media", "method", "multiple", "nohref", "noresize",
                                "noshade", "nowrap", "readonly", "rel", "rev", "rules", "scope",
                                "scrolling", "selected", "shape", "target", "text", "type",
                                "valign", "valuetype", "vlink" }));

        const std::string h = fold ? lower(*have) : *have;
        const std::string v = fold ? lower(s.value) : s.value;

        switch(s.op) {
        case '=': return h == v;
        case '|': return h == v || (h.compare(0, v.size(), v) == 0 && h[v.size()] == '-');
        case '^': return !v.empty() && h.compare(0, v.size(), v) == 0;
        case '*': return !v.empty() && h.find(v) != std::string::npos;
        case '$':
            return !v.empty() && h.size() >= v.size() &&
                h.compare(h.size() - v.size(), v.size(), v) == 0;
        case '~':
            if(v.empty()) return false;

            for(std::size_t at = 0; (at = h.find(v, at)) != std::string::npos; at++)
                if((at == 0 || is_space(h[at - 1])) &&
                   (at + v.size() == h.size() || is_space(h[at + v.size()])))
                    return true;
            return false;
        }

        return false;
    }

    /** Which child of its parent, from one. 0 for not one that is counted. */
    long position(const simple& s, const node* n) {
        if(s.inside) {
            if(!any(*s.inside, n)) return 0;

            long at = 1;

            for(const node* m = s.from_end ? n->next : n->previous; m;
                m = s.from_end ? m->next : m->previous)
                if(m->type == node::kind::element && any(*s.inside, m)) at++;

            return at;
        }

        auto i = m_places.find(n);

        if(i == m_places.end()) {
            // All of them at once. One at a time is the square of a long list.
            std::map<std::pair<html::space, std::string_view>, long> types;
            long all = 0;

            for(const node* m = n->parent->first; m; m = m->next)
                if(m->type == node::kind::element)
                    m_places[m] = { ++all, 0, ++types[{ m->in, m->name }], 0 };

            for(const node* m = n->parent->first; m; m = m->next) {
                if(m->type != node::kind::element) continue;

                place& p = m_places[m];
                p.last = all + 1 - p.child;
                p.last_of_type = types[{ m->in, m->name }] + 1 - p.of_type;
            }

            i = m_places.find(n);
        }

        const place& p = i->second;

        return s.of_type ? (s.from_end ? p.last_of_type : p.of_type)
                         : (s.from_end ? p.last : p.child);
    }

    struct place { long child, last, of_type, last_of_type; };

    std::size_t m_patience;
    const bool m_quirks;
    const node* m_root = nullptr;

    std::unordered_map<const node*, facts> m_facts;
    std::unordered_map<const node*, place> m_places;
};

// ---------------------------------------------------------------------------
// Conditions: Media Queries 4, and @supports

/** Yes, no, and the standard's "unknown", which is neither and not the same as no. */
enum class truth { no, unknown, yes };

truth negated(truth t) {
    return t == truth::yes ? truth::no : t == truth::no ? truth::yes : t;
}

/**
 * The part of it the two share:
 *
 *     <condition> = not <in-parens> | <in-parens> [ and <in-parens> ]*
 *                                   | <in-parens> [ or <in-parens> ]*
 *     <in-parens> = ( <condition> ) | <leaf>
 */
template<typename Leaf>
truth condition(const tokens& all, part p, const Leaf& leaf, int depth = 0) {
    std::size_t i = skip_space(all, p.begin, p.end);

    if(depth > DEEPEST || i == p.end) return truth::unknown;

    const auto word = [&](std::string_view w) {
        return i < p.end && all[i].is(kind::ident) && lower(all[i].text) == w;
    };

    const auto in_parens = [&]() -> truth {
        if(i == p.end) return truth::unknown;

        const std::size_t start = i;

        i = past(all, i, p.end);

        if(all[start].is(kind::open_round)) {
            const part inside = { start + 1, std::min(all[start].close, p.end) };
            const std::size_t first = skip_space(all, inside.begin, inside.end);

            // More conditions in there, or one thing to look at.
            if(first < inside.end &&
               (all[first].is(kind::open_round) || all[first].is(kind::function) ||
                (all[first].is(kind::ident) && lower(all[first].text) == "not")))
                return condition(all, inside, leaf, depth + 1);

            return leaf(inside, std::string());
        }

        if(all[start].is(kind::function))
            return leaf({ start + 1, std::min(all[start].close, p.end) }, lower(all[start].text));

        return truth::unknown;
    };

    truth t;

    if(word("not")) {
        i = skip_space(all, i + 1, p.end);
        t = negated(in_parens());
    }
    else {
        t = in_parens();

        i = skip_space(all, i, p.end);

        const bool both = word("and");

        while(word(both ? "and" : "or")) {
            i = skip_space(all, i + 1, p.end);

            const truth next = in_parens();

            t = both ? std::min(t, next) : std::max(t, next);
            i = skip_space(all, i, p.end);
        }
    }

    return skip_space(all, i, p.end) == p.end ? t : truth::unknown;
}

/** A length in pixels, or a ratio, or a number. Nothing for a `calc()`. */
std::optional<double> size_of(const tokens& all, std::size_t& i, std::size_t end) {
    i = skip_space(all, i, end);

    if(i == end) return std::nullopt;

    const token& t = all[i];

    if(t.is(kind::number)) {
        const std::size_t slash = skip_space(all, i + 1, end);
        const std::size_t second = slash < end && all[slash].is('/')
            ? skip_space(all, slash + 1, end) : end;

        if(second < end && all[second].is(kind::number)) {
            i = second + 1;
            return t.number / all[second].number;
        }

        i++;
        return t.number;
    }

    if(!t.is(kind::dimension)) return std::nullopt;

    // The font is the one a browser starts with: these are not the page's.
    static const std::map<std::string, double> UNITS = {
        { "px", 1 }, { "em", 16 }, { "rem", 16 }, { "ex", 8 }, { "ch", 8 },
        { "in", 96 }, { "cm", 96 / 2.54 }, { "mm", 96 / 25.4 }, { "q", 96 / 101.6 },
        { "pt", 96 / 72.0 }, { "pc", 16 }, { "dppx", 1 }, { "x", 1 }, { "dpi", 1 / 96.0 },
        { "dpcm", 2.54 / 96 }
    };

    const auto u = UNITS.find(lower(t.unit));

    if(u == UNITS.end()) return std::nullopt;

    i++;
    return t.number * u->second;
}

/** 2.4, one media feature. */
truth feature(const tokens& all, part p, const medium& m) {
    std::size_t i = skip_space(all, p.begin, p.end);

    const auto number = [&m](std::string_view name) -> std::optional<double> {
        if(name == "width" || name == "device-width") return m.width;
        if(name == "height" || name == "device-height") return m.height;
        if(name == "aspect-ratio" || name == "device-aspect-ratio") return m.width / m.height;
        if(name == "resolution" || name == "-webkit-device-pixel-ratio") return 1;
        if(name == "color") return 8;
        if(name == "monochrome" || name == "color-index") return 0;
        if(name == "grid") return 1;        // which means a terminal, and always has

        return std::nullopt;
    };

    const auto word = [&m](std::string_view name) -> std::string {
        if(name == "orientation") return m.height >= m.width ? "portrait" : "landscape";
        if(name == "prefers-color-scheme") return m.dark ? "dark" : "light";
        if(name == "prefers-reduced-motion") return "reduce";
        if(name == "scripting") return m.scripting ? "enabled" : "none";
        if(name == "update") return "slow";
        if(name == "display-mode") return "browser";
        if(name == "scan") return "progressive";
        if(name == "overflow-block") return "scroll";

        if(one_of(name, { "hover", "any-hover", "pointer", "any-pointer", "forced-colors",
                          "inverted-colors", "overflow-inline" }))
            return "none";

        if(one_of(name, { "prefers-contrast", "prefers-reduced-transparency",
                          "prefers-reduced-data" }))
            return "no-preference";

        return "";
    };

    const auto compare = [](double a, const std::string& op, double b) {
        return op == "<" ? a < b : op == "<=" ? a <= b : op == ">" ? a > b :
               op == ">=" ? a >= b : a == b;
    };

    const auto comparison = [&](std::string& op) {
        i = skip_space(all, i, p.end);

        op.clear();

        if(i < p.end && (all[i].is('<') || all[i].is('>') || all[i].is('='))) op = all[i++].text;
        if(op.size() == 1 && op != "=" && i < p.end && all[i].is('=')) op += all[i++].text;

        return !op.empty();
    };

    const auto known = [](bool b) { return b ? truth::yes : truth::no; };

    if(i == p.end) return truth::unknown;

    if(!all[i].is(kind::ident)) {
        // 400px <= width, and maybe <= 700px.
        const std::optional<double> low = size_of(all, i, p.end);
        std::string op, op2;

        if(!low || !comparison(op)) return truth::unknown;

        i = skip_space(all, i, p.end);

        if(i == p.end || !all[i].is(kind::ident)) return truth::unknown;

        const std::optional<double> have = number(lower(all[i++].text));

        if(!have) return truth::unknown;

        bool good = compare(*low, op, *have);

        if(comparison(op2)) {
            const std::optional<double> high = size_of(all, i, p.end);

            if(!high) return truth::unknown;

            good = good && compare(*have, op2, *high);
        }

        return skip_space(all, i, p.end) == p.end ? known(good) : truth::unknown;
    }

    std::string name = lower(all[i++].text);

    i = skip_space(all, i, p.end);

    if(i == p.end) {
        // Just the name: is it anything but nothing?
        if(const std::optional<double> n = number(name)) return known(*n != 0);

        const std::string w = word(name);

        if(w.empty()) return truth::unknown;

        return known(w != "none" && w != "no-preference");
    }

    std::string op = "=";

    if(all[i].is(kind::colon)) {
        i = skip_space(all, i + 1, p.end);

        for(const bool least : { true, false }) {
            const std::string_view with = least ? "min-" : "max-";
            const std::size_t at = name.compare(0, 8, "-webkit-") == 0 ? 8 : 0;

            if(name.compare(at, 4, with) == 0) {
                name.erase(at, 4);
                op = least ? ">=" : "<=";
                break;
            }
        }
    }
    else if(!comparison(op)) {
        return truth::unknown;
    }

    if(const std::optional<double> have = number(name)) {
        const std::optional<double> want = size_of(all, i, p.end);

        if(!want || skip_space(all, i, p.end) != p.end) return truth::unknown;

        return known(compare(*have, op, *want));
    }

    const std::string have = word(name);

    i = skip_space(all, i, p.end);

    if(have.empty() || op != "=" || i == p.end || !all[i].is(kind::ident)) return truth::unknown;

    return known(lower(all[i].text) == have);
}

/** 2.1 and 2.2, a list of media queries: whether any of them is true. */
bool media(const tokens& all, part p, const medium& m) {
    if(skip_space(all, p.begin, p.end) == p.end) return true;

    const auto leaf = [&](part inside, const std::string& function) {
        return function.empty() ? feature(all, inside, m) : truth::unknown;
    };

    for(const part& q : split(all, p)) {
        std::size_t i = skip_space(all, q.begin, q.end);

        if(i == q.end) continue;

        bool no = false;

        if(all[i].is(kind::ident)) {
            std::string word = lower(all[i].text);
            const std::size_t next = skip_space(all, i + 1, q.end);

            if(one_of(word, { "not", "only" }) && next < q.end && all[next].is(kind::ident)) {
                no = word == "not";
                i = next;
                word = lower(all[i].text);
            }

            if(word != "not") {
                truth t = one_of(word, { "all", "screen" }) ? truth::yes : truth::no;

                i = skip_space(all, i + 1, q.end);

                if(i < q.end) {
                    if(!all[i].is(kind::ident) || lower(all[i].text) != "and") continue;

                    t = std::min(t, condition(all, { i + 1, q.end }, leaf));
                }

                if((no ? negated(t) : t) == truth::yes) return true;

                continue;
            }
        }

        if(condition(all, q, leaf) == truth::yes) return true;
    }

    return false;
}

// ---------------------------------------------------------------------------
// Declarations

/** The properties there are. */
enum property : std::size_t { DISPLAY, VISIBILITY, COLLAPSE, WRAP, MARKER, FLOAT, PROPERTIES };

/** A value that is not the property's own, kept beside those that are. */
enum special : int { INHERIT = -1, INITIAL = -2, UNSET = -3, REVERT = -4 };

/** What `white-space-collapse` can be. */
enum { SPACES = 1, NEWLINES = 2 };

struct setting {
    property what;
    int value;
};

std::optional<display> display_named(const std::vector<std::string>& words) {
    static const std::map<std::string, display> ONE = {
        { "none", display::none }, { "contents", display::contents },
        { "inline", display::inline_ }, { "block", display::block },
        { "flow-root", display::block }, { "flow", display::block },
        { "inline-block", display::inline_block }, { "list-item", display::list_item },
        { "flex", display::flex }, { "inline-flex", display::inline_flex },
        { "grid", display::grid }, { "inline-grid", display::inline_grid },
        { "ruby", display::ruby }, { "ruby-text", display::ruby_text },
        { "ruby-base", display::inline_ }, { "ruby-base-container", display::inline_ },
        { "ruby-text-container", display::ruby_text }, { "math", display::inline_ },
        { "run-in", display::inline_ },
        { "table", display::table }, { "inline-table", display::inline_table },
        { "table-row-group", display::table_row_group },
        { "table-header-group", display::table_header_group },
        { "table-footer-group", display::table_footer_group },
        { "table-row", display::table_row }, { "table-cell", display::table_cell },
        { "table-caption", display::table_caption }, { "table-column", display::table_column },
        { "table-column-group", display::table_column_group },
        // From before flex had settled, and still written for the sake of
        // `-webkit-line-clamp`.
        { "-webkit-box", display::flex }, { "-webkit-inline-box", display::inline_flex },
        { "-webkit-flex", display::flex }, { "-webkit-inline-flex", display::inline_flex }
    };

    if(words.size() == 1) {
        const auto i = ONE.find(words[0]);
        return i == ONE.end() ? std::nullopt : std::optional<display>(i->second);
    }

    // The two-value form: an outside and an inside, in either order.
    bool outside = false, inline_ = false, item = false;
    std::string inside;

    for(const std::string& w : words) {
        if(w == "list-item" && !item) item = true;
        else if((w == "block" || w == "inline") && !outside) { outside = true; inline_ = w == "inline"; }
        else if(inside.empty() && one_of(w, { "flow", "flow-root", "table", "flex", "grid", "ruby" }))
            inside = w;
        else return std::nullopt;
    }

    if(item) return display::list_item;
    if(inside == "table") return inline_ ? display::inline_table : display::table;
    if(inside == "flex") return inline_ ? display::inline_flex : display::flex;
    if(inside == "grid") return inline_ ? display::inline_grid : display::grid;
    if(inside == "ruby") return inline_ || !outside ? display::ruby : display::block;
    if(inside == "flow-root") return inline_ ? display::inline_block : display::block;

    return inline_ ? display::inline_ : display::block;
}

/** What a declaration sets, if it is one of ours and makes sense. */
std::vector<setting> settings(const tokens& all, const construct& c) {
    const std::string name = lower(c.name);

    if(!one_of(name, { "display", "visibility", "white-space", "white-space-collapse",
                       "text-wrap", "text-wrap-mode", "list-style", "list-style-type", "float", "all" }))
        return {};

    std::vector<std::string> words;

    for(std::size_t i = c.before.begin; i < c.before.end; i++) {
        if(all[i].is(kind::whitespace)) continue;

        // A picture for a bullet, or a string.
        if(name.compare(0, 10, "list-style") == 0 &&
           (all[i].is(kind::string) || all[i].is(kind::url) ||
            (all[i].is(kind::function) && lower(all[i].text) != "var"))) {
            words.push_back(all[i].is(kind::string) ? "\"" : "()");
            i = past(all, i, c.before.end) - 1;
            continue;
        }

        if(!all[i].is(kind::ident)) return {};

        words.push_back(lower(all[i].text));
    }

    if(words.empty()) return {};

    std::vector<property> which;

    if(name == "display") which = { DISPLAY };
    else if(name == "visibility") which = { VISIBILITY };
    else if(name == "white-space") which = { COLLAPSE, WRAP };
    else if(name == "white-space-collapse") which = { COLLAPSE };
    else if(name == "all") which = { DISPLAY, VISIBILITY, COLLAPSE, WRAP, MARKER, FLOAT };
    else if(name.compare(0, 10, "list-style") == 0) which = { MARKER };
    else if(name == "float") which = { FLOAT };
    else which = { WRAP };

    if(words.size() == 1) {
        static const std::map<std::string, int> WIDE = {
            { "inherit", INHERIT }, { "initial", INITIAL }, { "unset", UNSET },
            // jlib: to what there would have been without any of the page's
            // own, for revert-layer too.
            { "revert", REVERT }, { "revert-layer", REVERT }
        };

        const auto w = WIDE.find(words[0]);

        if(w != WIDE.end()) {
            std::vector<setting> out;
            for(const property p : which) out.push_back({ p, w->second });
            return out;
        }
    }

    if(name == "all") return {};

    if(name == "display") {
        const std::optional<display> d = display_named(words);

        return d ? std::vector<setting>{ { DISPLAY, int(*d) } } : std::vector<setting>();
    }

    if(name == "list-style-type")
        return words.size() == 1 && words[0] != "()"
            ? std::vector<setting>{ { MARKER, words[0] != "none" } } : std::vector<setting>();

    if(name == "list-style") {
        // A type, a picture and a place, each at most once and in any order;
        // `none` may be either of the first two.
        int none = 0, type = 0, image = 0, place = 0;

        for(const std::string& w : words) {
            if(w == "none") none++;
            else if(w == "()") image++;
            else if(one_of(w, { "inside", "outside" })) place++;
            else type++;
        }

        if(type > 1 || image > 1 || place > 1 || none + type + image > 2) return {};

        return { { MARKER, image > 0 || type > 0 || none == 0 } };
    }

    if(name == "float") {
        static const std::map<std::string, style::side> SIDES = {
            { "none", style::side::none }, { "left", style::side::left }, { "right", style::side::right },
            // jlib: as if everything were written from left to right.
            { "inline-start", style::side::left }, { "inline-end", style::side::right }
        };

        const auto s = SIDES.find(words[0]);

        return words.size() == 1 && s != SIDES.end() ? std::vector<setting>{ { FLOAT, int(s->second) } }
            : std::vector<setting>();
    }

    if(name == "visibility") {
        if(words.size() != 1 || !one_of(words[0], { "visible", "hidden", "collapse" })) return {};

        return { { VISIBILITY, words[0] == "visible" } };
    }

    static const std::map<std::string, std::pair<int, int> > SPACE = {
        { "normal", { 0, 1 } }, { "pre", { SPACES | NEWLINES, 0 } },
        { "pre-wrap", { SPACES | NEWLINES, 1 } }, { "pre-line", { NEWLINES, 1 } }
    };

    if(name == "white-space" && words.size() == 1) {
        const auto s = SPACE.find(words[0]);

        if(s != SPACE.end())
            return { { COLLAPSE, s->second.first }, { WRAP, s->second.second } };
    }

    // The longhands, or the shorthand made of them.
    std::optional<int> collapse, wrap;

    for(const std::string& w : words) {
        if(name.compare(0, 9, "text-wrap") != 0 && !collapse) {
            if(w == "collapse") { collapse = 0; continue; }
            if(w == "preserve" || w == "break-spaces") { collapse = SPACES | NEWLINES; continue; }
            if(w == "preserve-breaks") { collapse = NEWLINES; continue; }
            if(w == "preserve-spaces") { collapse = SPACES; continue; }
        }

        if(name != "white-space-collapse") {
            if((w == "wrap" || w == "nowrap") && !wrap) { wrap = w == "wrap"; continue; }

            // text-wrap-style, which is about where and not whether.
            if(name == "text-wrap" && one_of(w, { "auto", "balance", "stable", "pretty",
                                                  "avoid-orphans" })) {
                if(words.size() == 1) wrap = 1;
                continue;
            }
        }

        return {};
    }

    std::vector<setting> out;

    // A shorthand sets what it does not mention, too.
    if(name == "white-space" || collapse) out.push_back({ COLLAPSE, collapse.value_or(0) });
    if(name != "white-space-collapse") out.push_back({ WRAP, wrap.value_or(1) });

    return out;
}

/** Where a cascade layer comes among the others: outermost first. */
typedef std::vector<std::uint32_t> layer;

/** For what is in a layer itself, or in none: after all the layers in it. */
const std::uint32_t OWN = std::numeric_limits<std::uint32_t>::max();

/** What decides between two declarations, the most telling first. */
struct rank {
    int origin = 0;                 ///< ours, the page's, the page's important, ours important
    bool attached = false;          ///< from a style attribute
    layer in = { OWN };
    weight heavy;
    std::size_t order = 0;

    bool operator<(const rank& o) const {
        if(origin != o.origin) return origin < o.origin;

        // Before layers, so that nothing in a layer can be more important.
        if(attached != o.attached) return !attached;

        // Among important ones the first layer wins, and among others the last.
        if(in != o.in) return origin >= 2 ? o.in < in : in < o.in;
        if(heavy < o.heavy || o.heavy < heavy) return heavy < o.heavy;

        return order < o.order;
    }
};

struct declaration {
    std::vector<setting> sets;
    bool important;
};

/** A rule that says something we care about. */
struct rule {
    selector who;
    std::shared_ptr<const std::vector<declaration> > says;
    layer in;
    std::size_t order;
};

/** Layers' names, in the order they were first heard of. */
struct layer_names {
    std::map<std::string, std::pair<std::uint32_t, std::unique_ptr<layer_names> > > inside;
    std::uint32_t next = 0;

    std::pair<std::uint32_t, layer_names*> get(const std::string& name) {
        // One without a name is a new one every time.
        auto& e = inside[name.empty() ? "\n" + std::to_string(next) : name];

        if(!e.second) e = { next++, std::make_unique<layer_names>() };

        return { e.first, e.second.get() };
    }
};

/** Rules, by something their last compound says, so that few are ever tried. */
class ruleset {
public:
    void add(rule r) {
        const compound& last = r.who.parts.back();

        const simple* by = nullptr;

        for(const simple& s : last.all) {
            if(s.what == simple::test::id) { by = &s; break; }
            if(s.what == simple::test::cls && (!by || by->what == simple::test::type)) by = &s;
            if(s.what == simple::test::type && !by) by = &s;
        }

        const std::size_t at = m_all.size();

        m_all.push_back(std::move(r));

        // By the folded name, which quirks mode needs and does no harm.
        if(!by) m_any.push_back(at);
        else if(by->what == simple::test::id) m_ids[by->folded].push_back(at);
        else if(by->what == simple::test::cls) m_classes[by->folded].push_back(at);
        else m_types[by->folded].push_back(at);
    }

    std::size_t size() const { return m_all.size(); }

    template<typename Found>
    void each(matcher& m, const node* n, const Found& found) const {
        const auto look = [&](const std::vector<std::size_t>& among) {
            for(const std::size_t i : among) if(m.one(m_all[i].who, n)) found(m_all[i]);
        };

        const auto in = [&](const std::unordered_map<std::string, std::vector<std::size_t> >& by,
                            const std::string& key) {
            const auto i = by.find(key);
            if(i != by.end()) look(i->second);
        };

        look(m_any);
        in(m_types, lower(n->name));

        if(!m_ids.empty() && !m.of(n).id.empty()) in(m_ids, lower(m.of(n).id));

        if(!m_classes.empty()) {
            // A class written twice is not twice the rules; and two that fold
            // together are, which costs a look and changes nothing.
            for(const std::string& c : m.of(n).classes) in(m_classes, lower(c));
        }
    }

private:
    std::vector<rule> m_all;

    std::vector<std::size_t> m_any;
    std::unordered_map<std::string, std::vector<std::size_t> > m_ids;
    std::unordered_map<std::string, std::vector<std::size_t> > m_classes;
    std::unordered_map<std::string, std::vector<std::size_t> > m_types;
};

/** The three parts of a stylesheet that outlive the reading of one rule. */
class sheet_reader {
public:
    sheet_reader(const tokens& all, const medium& m, ruleset& into, layer_names& layers,
                 std::size_t& order)
        : m_all(all), m_medium(m), m_into(into), m_layers(layers), m_order(order)
    {}

    void read() {
        rules({ 0, m_all.size() }, within::stylesheet, { &m_layers, {} },
              std::shared_ptr<const selectors>(), 0);
    }

private:
    struct where_in {
        layer_names* names;
        layer path;
    };

    static layer own(layer path) {
        path.push_back(OWN);
        return path;
    }

    void rules(part p, within w, const where_in& in, std::shared_ptr<const selectors> parent,
               int depth) {
        if(depth > DEEPEST) return;

        auto says = std::make_shared<std::vector<declaration> >();

        // Whatever is declared here is about `parent`. Collected until a rule
        // comes between, since the order counts.
        const auto finish = [&] {
            if(says->empty()) return;

            if(parent)
                for(const selector& s : *parent)
                    if(!s.nothing) m_into.add({ s, says, own(in.path), m_order });

            m_order++;
            says = std::make_shared<std::vector<declaration> >();
        };

        for(const construct& c : contents(m_all, p, w)) {
            if(c.type == construct::kind::declaration) {
                std::vector<setting> sets = settings(m_all, c);

                if(!sets.empty()) says->push_back({ std::move(sets), c.important });
                continue;
            }

            finish();

            if(c.type == construct::kind::at_rule) {
                at_rule(c, w, in, parent, depth);
                continue;
            }

            auto who = std::make_shared<selectors>();

            if(reader(m_all, m_spaces, parent).read(
                   c.before, parent ? reader::list::nested : reader::list::strict, *who))
                rules(c.inside, within::block, in, std::move(who), depth + 1);
        }

        finish();
    }

    void at_rule(const construct& c, within w, const where_in& in,
                 const std::shared_ptr<const selectors>& parent, int depth) {
        const std::string name = lower(c.name);

        // Rules in there, and declarations too if this is inside a rule.
        const within inner = parent ? within::block : within::rules;

        if(name == "media") {
            if(c.block && media(m_all, c.before, m_medium))
                rules(c.inside, inner, in, parent, depth + 1);
        }
        else if(name == "supports") {
            if(c.block && supports(c.before)) rules(c.inside, inner, in, parent, depth + 1);
        }
        else if(name == "layer") {
            for(const part& p : split(m_all, c.before)) {
                where_in here = in;

                if(!layer_named(p, here)) return;

                if(c.block) {
                    rules(c.inside, inner, here, parent, depth + 1);
                    return;
                }
            }
        }
        else if(name == "namespace" && w == within::stylesheet && !c.block) {
            std::string prefix;
            std::size_t i = skip_space(m_all, c.before.begin, c.before.end);

            if(i < c.before.end && m_all[i].is(kind::ident)) {
                prefix = m_all[i].text;
                i = skip_space(m_all, i + 1, c.before.end);
            }

            if(i < c.before.end && m_all[i].is(kind::function))
                i = skip_space(m_all, i + 1, c.before.end);

            if(i == c.before.end || !(m_all[i].is(kind::string) || m_all[i].is(kind::url))) return;

            const std::string& uri = m_all[i].text;

            m_spaces[prefix] =
                uri == "http://www.w3.org/1999/xhtml" ? std::optional<html::space>(html::space::html) :
                uri == "http://www.w3.org/2000/svg" ? std::optional<html::space>(html::space::svg) :
                uri == "http://www.w3.org/1998/Math/MathML" ? std::optional<html::space>(html::space::math) :
                std::nullopt;
        }
    }

    /** `a.b`, or nothing for one without a name. */
    bool layer_named(part p, where_in& here) {
        std::size_t i = skip_space(m_all, p.begin, p.end);

        const auto into = [&here](const std::string& name) {
            const auto l = here.names->get(name);

            here.path.push_back(l.first);
            here.names = l.second;
        };

        if(i == p.end) {
            into("");
            return true;
        }

        for(;;) {
            if(i == p.end || !m_all[i].is(kind::ident)) return false;

            into(m_all[i++].text);

            if(i < p.end && m_all[i].is('.')) { i++; continue; }

            return skip_space(m_all, i, p.end) == p.end;
        }
    }

    bool supports(part p) {
        const auto leaf = [&](part inside, const std::string& function) {
            if(function == "selector") {
                selectors s;

                return reader(m_all, m_spaces).read(inside, reader::list::strict, s) &&
                    s.size() == 1 ? truth::yes : truth::no;
            }

            if(!function.empty()) return truth::no;

            // jlib: said to be supported whatever it is. A page asks so as to
            // do without what an old browser lacks, and what it does instead is
            // no more use here.
            const std::size_t i = skip_space(m_all, inside.begin, inside.end);

            if(i == inside.end || !m_all[i].is(kind::ident)) return truth::unknown;

            const std::size_t colon = skip_space(m_all, i + 1, inside.end);

            return colon < inside.end && m_all[colon].is(kind::colon) ? truth::yes : truth::unknown;
        };

        return condition(m_all, p, leaf) == truth::yes;
    }

    const tokens& m_all;
    const medium& m_medium;
    ruleset& m_into;
    layer_names& m_layers;
    std::size_t& m_order;
    spaces m_spaces;
};

/**
 * A browser's own stylesheet: section 15.3 of the HTML standard, every rule in
 * it that sets one of our properties, as it is there and in its order.
 *
 * Departures are marked "jlib:".
 *
 * The rules are the Standard's:
 * Copyright (c) WHATWG (Apple, Google, Mozilla, Microsoft). See NOTICE.
 */
const char* const HTML_SHEET = R"css(
@namespace "http://www.w3.org/1999/xhtml";

area, base, basefont, datalist, head, link, meta, noembed,
noframes, param, rp, script, style, template, title {
  display: none;
}

[hidden]:not([hidden=until-found i]):not(embed) {
  display: none;
}

/* jlib: hidden=until-found is content-visibility in a browser, and opens when
   somebody searches for what is in it. Here it is open. So is <details>, whose
   contents are hidden the same way. */

embed[hidden] { display: inline; }

input[type=hidden i] { display: none !important; }

@media (scripting) {
  noscript { display: none !important; }
}

html, body { display: block; }

address, blockquote, center, dialog, div, figure, figcaption, footer, form,
header, hr, legend, listing, main, p, plaintext, pre, search, xmp {
  display: block;
}

listing, plaintext, pre, xmp { white-space: pre; }

dialog:not([open]) { display: none; }

[popover]:not(:popover-open):not(dialog[open]) {
  display:none;
}

slot { display: contents; }

pre[wrap] { white-space: pre-wrap; }

ruby { display: ruby; }
rt { display: ruby-text; }

nobr { white-space: nowrap; }
nobr wbr { white-space: normal; }

article, aside, :heading, hgroup, nav, section {
  display: block;
}

dir, dd, dl, dt, menu, ol, ul { display: block; }
li { display: list-item; }

ol { list-style-type: decimal; }

dir, menu, ul {
  list-style-type: disc;
}
:is(dir, menu, ol, ul) :is(dir, menu, ul) {
  list-style-type: circle;
}
:is(dir, menu, ol, ul) :is(dir, menu, ol, ul) :is(dir, menu, ul) {
  list-style-type: square;
}

table { display: table; }
caption { display: table-caption; }
colgroup, colgroup[hidden] { display: table-column-group; }
col, col[hidden] { display: table-column; }
thead, thead[hidden] { display: table-header-group; }
tbody, tbody[hidden] { display: table-row-group; }
tfoot, tfoot[hidden] { display: table-footer-group; }
tr, tr[hidden] { display: table-row; }
td, th { display: table-cell; }

colgroup[hidden], col[hidden], thead[hidden], tbody[hidden],
tfoot[hidden], tr[hidden] {
  visibility: collapse;
}

td[nowrap], th[nowrap] { white-space: nowrap; }

:is(table, thead, tbody, tfoot, tr) > form { display: none !important; }

input, button { display: inline-block; }

/* jlib: "expected to render as an inline-block box", which the standard says
   of these three in words. */
textarea, meter, progress { display: inline-block; }

textarea { white-space: pre-wrap; }

fieldset { display: block; }

details, summary { display: block; }
details > summary:first-of-type {
  display: list-item;
  list-style: disclosure-closed inside;
}

marquee { display: inline-block; }

option { display: block; }
optgroup { display: block; }

select { display: inline-block; }
)css";

/** SVG 2, what is never rendered. */
const char* const SVG_SHEET = R"css(
@namespace "http://www.w3.org/2000/svg";

clipPath, defs, desc, linearGradient, marker, mask, metadata, pattern,
radialGradient, script, style, symbol, title {
  display: none !important;
}
)css";

/** MathML Core: what a formula says about itself, for something else to read. */
const char* const MATH_SHEET = R"css(
@namespace "http://www.w3.org/1998/Math/MathML";

annotation, annotation-xml { display: none; }
)css";

}

// ---------------------------------------------------------------------------

struct styles::rules {
    medium m;

    ruleset ours;
    layer_names our_layers;
    std::size_t our_order = 0;

    ruleset theirs;
    layer_names layers;
    std::size_t order = 0;
};

styles::styles(const medium& m) : m_rules(new rules) {
    m_rules->m = m;

    // In quirks mode a table does not take white-space from around it.
    for(const char* const s : { HTML_SHEET, SVG_SHEET, MATH_SHEET }) {
        const tokens all = tokenize(s);

        sheet_reader(all, m_rules->m, m_rules->ours, m_rules->our_layers, m_rules->our_order).read();
    }
}

styles::~styles() = default;
styles::styles(styles&&) noexcept = default;
styles& styles::operator=(styles&&) noexcept = default;

void styles::add(std::string_view css) {
    const tokens all = tokenize(css);

    sheet_reader(all, m_rules->m, m_rules->theirs, m_rules->layers, m_rules->order).read();
}

/** What an item of a flex or a grid comes to, and what floats, which is never inline: CSS Display 2.7. */
static display blockified(display d) {
    switch(d) {
    case display::inline_:
    case display::inline_block:
    case display::table_row_group: case display::table_header_group:
    case display::table_footer_group: case display::table_row: case display::table_cell:
    case display::table_caption: case display::table_column: case display::table_column_group:
    case display::ruby: case display::ruby_text:
        return display::block;
    case display::inline_flex:  return display::flex;
    case display::inline_grid:  return display::grid;
    case display::inline_table: return display::table;
    default: return d;
    }
}

computed styles::of(const html::document& page) const {
    computed out;

    // Two, so that a page that uses up all there is of one still has a browser's
    // own rules, and its scripts are not shown as text.
    matcher our_matcher(page, std::numeric_limits<std::size_t>::max());
    matcher matcher(page, PATIENCE);

    const node& root = page.root();

    for(const node* n = &root; n; n = n->after(&root)) {
        if(n->type != node::kind::element) continue;

        struct best { rank r; int value = UNSET; bool any = false; };

        best ours[PROPERTIES], all[PROPERTIES];

        const auto consider = [](best (&into)[PROPERTIES], const declaration& d, const rank& r) {
            for(const setting& s : d.sets) {
                best& b = into[s.what];

                if(!b.any || !(r < b.r)) b = { r, s.value, true };
            }
        };

        const auto from = [&](const rule& r, bool our_own) {
            for(const declaration& d : *r.says) {
                rank k;

                k.origin = our_own ? (d.important ? 3 : 0) : (d.important ? 2 : 1);
                k.in = r.in;
                k.heavy = r.who.heavy;
                k.order = r.order;

                consider(all, d, k);
                if(our_own) consider(ours, d, k);
            }
        };

        m_rules->ours.each(our_matcher, n, [&](const rule& r) { from(r, true); });

        // In quirks mode, only.
        if(n->is("table") && page.mode() == html::document::quirks::full) {
            for(auto* into : { &ours, &all }) {
                (*into)[COLLAPSE] = { rank(), INITIAL, true };
                (*into)[WRAP] = { rank(), INITIAL, true };
            }
        }

        if(m_rules->theirs.size()) m_rules->theirs.each(matcher, n, [&](const rule& r) { from(r, false); });

        if(const std::string* const s = n->get("style")) {
            const tokens t = tokenize(*s);

            for(const construct& c : contents(t, { 0, t.size() }, within::block)) {
                if(c.type != construct::kind::declaration) continue;

                rank k;

                k.origin = c.important ? 2 : 1;
                k.attached = true;

                consider(all, { settings(t, c), c.important }, k);
            }
        }

        const auto p = n->parent ? out.find(n->parent) : out.end();
        const style above = p == out.end() ? style() : p->second;
        const style initial;

        const auto value = [&](property what) {
            int v = all[what].value;

            if(v == REVERT) v = ours[what].any ? ours[what].value : int(UNSET);

            // The two of them that are not handed down.
            if(v == UNSET || v == REVERT) v = what == DISPLAY || what == FLOAT ? INITIAL : INHERIT;

            if(v >= 0) return v;

            const style& s = v == INHERIT ? above : initial;

            switch(what) {
            case DISPLAY:    return int(s.shown);
            case VISIBILITY: return int(s.visible);
            case COLLAPSE:   return (s.keep_spaces ? SPACES : 0) | (s.keep_newlines ? NEWLINES : 0);
            case WRAP:       return int(s.wrap);
            case MARKER:     return int(s.marker);
            case FLOAT:      return int(s.floats);
            case PROPERTIES: break;
            }

            return 0;
        };

        style s;

        s.shown = display(value(DISPLAY));

        // CSS Display, appendix B: what is one thing cannot be left out from
        // around its contents, so asking for that leaves out all of it.
        if(s.shown == display::contents && n->in == html::space::html &&
           one_of(n->name, { "br", "wbr", "meter", "progress", "canvas", "embed", "object",
                             "audio", "iframe", "img", "video", "frame", "frameset", "input",
                             "textarea", "select" }))
            s.shown = display::none;

        // Whose item it is: `display: contents` is not there to have any.
        const node* box = n->parent;
        display around = above.shown;

        while(around == display::contents && box->parent) {
            box = box->parent;

            const auto b = out.find(box);
            around = b == out.end() ? display::inline_ : b->second.shown;
        }

        if(box->type == node::kind::document)
            s.shown = s.shown == display::contents ? display::block : blockified(s.shown);
        // What is in a <details> is in a box of its own inside it, whatever
        // the <details> is.
        else if(!box->is("details") &&
                (around == display::flex || around == display::inline_flex ||
                 around == display::grid || around == display::inline_grid))
            s.shown = blockified(s.shown);

        s.otherwise = s.shown;
        s.floats = style::side(value(FLOAT));

        if(s.floats != style::side::none && s.shown != display::contents) s.shown = blockified(s.shown);

        s.visible = value(VISIBILITY) != 0;
        s.keep_spaces = value(COLLAPSE) & SPACES;
        s.keep_newlines = value(COLLAPSE) & NEWLINES;
        s.wrap = value(WRAP) != 0;
        s.marker = value(MARKER) != 0;

        out.emplace(n, s);
    }

    return out;
}

std::vector<source> sources(const html::document& page) {
    std::vector<source> out;

    const node& root = page.root();

    for(const node* n = &root; n; n = n->after(&root)) {
        const bool link = n->is("link");

        if(!link && !(n->type == node::kind::element && n->name == "style" &&
                      n->in != html::space::math))
            continue;

        const std::string* const type = n->get("type");

        if(type && !type->empty() && lower(*type) != "text/css") continue;

        source s;

        if(const std::string* const m = n->get("media")) s.media = *m;

        if(link) {
            const std::string* const rel = n->get("rel");
            const std::string* const href = n->get("href");

            if(!rel || !href || href->empty() || n->get("disabled")) continue;

            const std::string words = " " + lower(*rel) + " ";

            // An alternate one is for somebody to choose, and nobody has.
            if(words.find(" stylesheet ") == std::string::npos ||
               words.find(" alternate ") != std::string::npos)
                continue;

            s.href = *href;
        }
        else {
            for(const node* c = n->first; c; c = c->next)
                if(c->type == node::kind::text) s.text += c->data;
        }

        out.push_back(std::move(s));
    }

    return out;
}

std::vector<source> imports(std::string_view css, const medium& m) {
    std::vector<source> out;

    const tokens all = tokenize(css);

    for(const construct& c : contents(all, { 0, all.size() }, within::stylesheet)) {
        if(c.type != construct::kind::at_rule) break;

        const std::string name = lower(c.name);

        // Before anything else, but for these.
        if(name == "charset" || (name == "layer" && !c.block)) continue;
        if(name != "import" || c.block) break;

        std::size_t i = skip_space(all, c.before.begin, c.before.end);

        if(i == c.before.end) continue;

        source s;

        if(all[i].is(kind::string) || all[i].is(kind::url)) {
            s.href = all[i++].text;
        }
        else if(all[i].is(kind::function) && lower(all[i].text) == "url") {
            const std::size_t in = skip_space(all, i + 1, c.before.end);

            if(in < c.before.end && all[in].is(kind::string)) s.href = all[in].text;

            i = past(all, i, c.before.end);
        }

        if(s.href.empty()) continue;

        // jlib: `layer` and `supports()` are stepped over. What is imported
        // comes first anyway, which is most of what putting it in a layer says.
        for(i = skip_space(all, i, c.before.end); i < c.before.end; ) {
            const std::string word = lower(all[i].text);

            if((all[i].is(kind::ident) && word == "layer") ||
               (all[i].is(kind::function) && one_of(word, { "layer", "supports" })))
                i = skip_space(all, past(all, i, c.before.end), c.before.end);
            else
                break;
        }

        if(media(all, { i, c.before.end }, m)) out.push_back(std::move(s));
    }

    return out;
}

bool applies(std::string_view query, const medium& m) {
    const tokens all = tokenize(query);

    return media(all, { 0, all.size() }, m);
}

std::optional<std::vector<const html::node*> > select(std::string_view selector,
                                                      const html::document& page)
{
    const tokens all = tokenize(selector);
    const spaces none;

    selectors s;

    if(!reader(all, none).read({ 0, all.size() }, reader::list::strict, s)) return std::nullopt;

    std::vector<const node*> out;

    matcher m(page, PATIENCE);

    const node& root = page.root();

    for(const node* n = &root; n; n = n->after(&root))
        if(n->type == node::kind::element && m.any(s, n)) out.push_back(n);

    return out;
}

}
}
}
