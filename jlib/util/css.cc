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

// CSS Syntax Level 3: the tokenizer of section 4 and the parser of section 5,
// as far as rules and declarations. What they mean is css_style.cc's.

#include <jlib/util/css.hh>
#include <jlib/util/utf8.hh>

#include <algorithm>
#include <cmath>

namespace jlib {
namespace util {
namespace css {

namespace {

typedef token::kind kind;

const int END = -1;

bool is_digit(int c) { return c >= '0' && c <= '9'; }
bool is_space(int c) { return c == ' ' || c == '\t' || c == '\n'; }

int hex_digit(int c) {
    if(is_digit(c)) return c - '0';
    if(c >= 'a' && c <= 'f') return c - 'a' + 10;
    if(c >= 'A' && c <= 'F') return c - 'A' + 10;

    return -1;
}

// jlib: anything that is not ASCII. The draft has since left some of those
// out, and the conformance tests have them in, as css has had since 1998.
bool is_ident_start(int c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80;
}

bool is_ident(int c) { return is_ident_start(c) || is_digit(c) || c == '-'; }

bool same_word(std::string_view a, std::string_view b) {
    return a.size() == b.size() &&
        std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
            return (x >= 'A' && x <= 'Z' ? x + 0x20 : x) == y;
        });
}

/** 4.3. A name in here is the standard's "consume a ..." or "check if ...". */
class tokenizer {
public:
    explicit tokenizer(std::string_view css) {
        // 3.3, preprocessing.
        m_in.reserve(css.size());

        for(std::size_t i = 0; i < css.size(); i++) {
            const char c = css[i];

            if(c == '\r') {
                m_in += '\n';
                if(i + 1 < css.size() && css[i + 1] == '\n') i++;
            }
            else if(c == '\f') m_in += '\n';
            else if(c == '\0') m_in += "\xef\xbf\xbd";
            else m_in += c;
        }
    }

    tokens all() {
        std::vector<std::size_t> open;

        for(;;) {
            comments();

            if(at(0) == END) break;

            m_out.emplace_back();
            m_out.back().text.clear();
            one(m_out.back());

            token& t = m_out.back();
            const std::size_t here = m_out.size() - 1;

            // Paired as they come. A closer that does not close the last thing
            // opened closes nothing, and is a token like any other.
            if(t.is(kind::function) || t.is(kind::open_round) ||
               t.is(kind::open_square) || t.is(kind::open_curly)) {
                open.push_back(here);
            }
            else if(!open.empty()) {
                const kind o = m_out[open.back()].type;

                if((t.is(kind::close_round) && (o == kind::function || o == kind::open_round)) ||
                   (t.is(kind::close_square) && o == kind::open_square) ||
                   (t.is(kind::close_curly) && o == kind::open_curly)) {
                    m_out[open.back()].close = here;
                    open.pop_back();
                }
            }
        }

        for(std::size_t i : open) m_out[i].close = m_out.size();

        return std::move(m_out);
    }

private:
    int at(std::size_t ahead) const {
        const std::size_t i = m_at + ahead;

        return i < m_in.size() ? (unsigned char)m_in[i] : END;
    }

    void comments() {
        while(at(0) == '/' && at(1) == '*') {
            const std::size_t end = m_in.find("*/", m_at + 2);

            m_at = end == std::string::npos ? m_in.size() : end + 2;
        }
    }

    /** Whether two characters are a valid escape. */
    bool escape_at(std::size_t ahead) const {
        return at(ahead) == '\\' && at(ahead + 1) != '\n';
    }

    /** Whether three would start an identifier. */
    bool ident_at(std::size_t ahead) const {
        const int c = at(ahead);

        if(c == '-')
            return is_ident_start(at(ahead + 1)) || at(ahead + 1) == '-' || escape_at(ahead + 1);

        return is_ident_start(c) || (c == '\\' && escape_at(ahead));
    }

    /** Whether three would start a number. */
    bool number_at(std::size_t ahead) const {
        const int c = at(ahead);

        if(c == '+' || c == '-')
            return is_digit(at(ahead + 1)) || (at(ahead + 1) == '.' && is_digit(at(ahead + 2)));

        return is_digit(c) || (c == '.' && is_digit(at(ahead + 1)));
    }

    void escaped(std::string& out) {
        // The backslash is behind us.
        if(at(0) == END) {
            out += "\xef\xbf\xbd";
            return;
        }

        if(hex_digit(at(0)) < 0) {
            // As many bytes as it takes to be a character: the rest of it
            // are identifier characters, or belong to a string anyway.
            out += m_in[m_at++];
            return;
        }

        char32_t c = 0;

        for(int i = 0; i < 6 && hex_digit(at(0)) >= 0; i++)
            c = c * 16 + char32_t(hex_digit(m_in[m_at++]));

        if(is_space(at(0))) m_at++;

        utf8_append(out, c ? c : 0xFFFD);
    }

    std::string ident() {
        std::string out;

        for(;;) {
            if(is_ident(at(0))) {
                out += m_in[m_at++];
            }
            else if(escape_at(0)) {
                m_at++;
                escaped(out);
            }
            else {
                return out;
            }
        }
    }

    void number(token& t) {
        const std::size_t start = m_at;

        double sign = 1;
        double value = 0;
        double scale = 1;
        int power = 0;
        int power_sign = 1;

        t.integer = true;

        if(at(0) == '+' || at(0) == '-') sign = m_in[m_at++] == '-' ? -1 : 1;

        while(is_digit(at(0))) value = value * 10 + (m_in[m_at++] - '0');

        if(at(0) == '.' && is_digit(at(1))) {
            t.integer = false;
            m_at++;

            while(is_digit(at(0))) value += (m_in[m_at++] - '0') * (scale /= 10);
        }

        if((at(0) == 'e' || at(0) == 'E') &&
           (is_digit(at(1)) || ((at(1) == '+' || at(1) == '-') && is_digit(at(2))))) {
            t.integer = false;
            m_at++;

            if(!is_digit(at(0))) power_sign = m_in[m_at++] == '-' ? -1 : 1;

            while(is_digit(at(0))) power = std::min(power * 10 + (m_in[m_at++] - '0'), 9999);
        }

        // Worked out here and not by strtod(), whose decimal point is the
        // locale's: anything that draws with curses has set one.
        t.number = sign * value * std::pow(10.0, power_sign * power);
        t.text = m_in.substr(start, m_at - start);
    }

    void numeric(token& t) {
        number(t);

        if(ident_at(0)) {
            t.type = kind::dimension;
            t.unit = ident();
        }
        else if(at(0) == '%') {
            m_at++;
            t.type = kind::percentage;
        }
        else {
            t.type = kind::number;
        }
    }

    void string(token& t, int quote) {
        t.type = kind::string;

        for(;;) {
            const int c = at(0);

            if(c == END) return;

            if(c == '\n') {
                // And it is read again, as white space.
                t.type = kind::bad_string;
                t.text.clear();
                return;
            }

            m_at++;

            if(c == quote) return;

            if(c != '\\') {
                t.text += char(c);
            }
            else if(at(0) == '\n') {
                m_at++;
            }
            else if(at(0) != END) {
                escaped(t.text);
            }
        }
    }

    void bad_url(token& t) {
        t.type = kind::bad_url;
        t.text.clear();

        for(;;) {
            const int c = at(0);

            if(c == END) return;

            m_at++;

            if(c == ')') return;

            // So that an escaped bracket does not end it.
            if(c == '\\' && at(0) != '\n' && at(0) != END) m_at++;
        }
    }

    void url(token& t) {
        t.type = kind::url;

        while(is_space(at(0))) m_at++;

        for(;;) {
            const int c = at(0);

            if(c == END) return;

            if(is_space(c)) {
                while(is_space(at(0))) m_at++;

                if(at(0) == END) return;
                if(at(0) != ')') return bad_url(t);

                continue;
            }

            if(c == '\\') {
                if(!escape_at(0)) return bad_url(t);

                m_at++;
                escaped(t.text);
                continue;
            }

            if(c == '"' || c == '\'' || c == '(' || c < 0x09 || c == 0x0B ||
               (c >= 0x0E && c <= 0x1F) || c == 0x7F)
                return bad_url(t);

            m_at++;

            if(c == ')') return;

            t.text += char(c);
        }
    }

    void ident_like(token& t) {
        t.text = ident();
        t.type = kind::ident;

        if(at(0) != '(') return;

        m_at++;
        t.type = kind::function;

        if(!same_word(t.text, "url")) return;

        // `url("a")` is a function with a string in it, and `url(a)` is a
        // token of its own, for no reason but that it was always allowed.
        std::size_t ahead = 0;

        while(is_space(at(ahead))) ahead++;

        if(at(ahead) == '"' || at(ahead) == '\'') return;

        t.text.clear();
        url(t);
    }

    void one(token& t) {
        const int c = at(0);

        if(is_space(c)) {
            while(is_space(at(0))) m_at++;

            t.type = kind::whitespace;
            return;
        }

        if(c == '"' || c == '\'') {
            m_at++;
            return string(t, c);
        }

        if(c == '#' && (is_ident(at(1)) || escape_at(1))) {
            m_at++;
            t.type = kind::hash;
            t.identifier = ident_at(0);
            t.text = ident();
            return;
        }

        if(number_at(0)) return numeric(t);

        if(c == '-' && at(1) == '-' && at(2) == '>') {
            m_at += 3;
            t.type = kind::cdc;
            return;
        }

        if(ident_at(0)) return ident_like(t);

        if(c == '<' && at(1) == '!' && at(2) == '-' && at(3) == '-') {
            m_at += 4;
            t.type = kind::cdo;
            return;
        }

        if(c == '@' && ident_at(1)) {
            m_at++;
            t.type = kind::at_keyword;
            t.text = ident();
            return;
        }

        m_at++;

        switch(c) {
        case '(': t.type = kind::open_round;   return;
        case ')': t.type = kind::close_round;  return;
        case '[': t.type = kind::open_square;  return;
        case ']': t.type = kind::close_square; return;
        case '{': t.type = kind::open_curly;   return;
        case '}': t.type = kind::close_curly;  return;
        case ',': t.type = kind::comma;        return;
        case ':': t.type = kind::colon;        return;
        case ';': t.type = kind::semicolon;    return;
        }

        t.type = kind::delim;
        t.text = char(c);
    }

    std::string m_in;
    std::size_t m_at = 0;
    tokens m_out;
};

/** Past one component value: a token, or a block and all that is in it. */
std::size_t past(const tokens& all, std::size_t i, std::size_t end) {
    switch(all[i].type) {
    case kind::function:
    case kind::open_round:
    case kind::open_square:
    case kind::open_curly:
        return std::min(all[i].close + 1, end);
    default:
        return i + 1;
    }
}

std::size_t skip_space(const tokens& all, std::size_t i, std::size_t end) {
    while(i < end && all[i].is(kind::whitespace)) i++;

    return i;
}

/** 5.5.6, on what is already known to go as far as `end`. */
bool declaration(const tokens& all, std::size_t i, std::size_t end, construct& out) {
    if(!all[i].is(kind::ident)) return false;

    out.type = construct::kind::declaration;
    out.name = all[i].text;

    i = skip_space(all, i + 1, end);

    if(i == end || !all[i].is(kind::colon)) return false;

    i = skip_space(all, i + 1, end);

    const auto trimmed = [&](std::size_t e) {
        while(e > i && all[e - 1].is(kind::whitespace)) e--;

        return e;
    };

    std::size_t last = trimmed(end);

    if(last > i && all[last - 1].is(kind::ident) && same_word(all[last - 1].text, "important")) {
        const std::size_t bang = trimmed(last - 1);

        if(bang > i && all[bang - 1].is('!')) {
            out.important = true;
            last = trimmed(bang - 1);
        }
    }

    out.before = { i, last };

    if(out.name.compare(0, 2, "--") == 0) return true;

    // `a:hover { ... }` looks like a declaration as far as the brace. One
    // may be the whole of a value, and may not be part of it.
    std::size_t blocks = 0, others = 0;

    for(std::size_t j = i; j < last; j = past(all, j, last)) {
        if(all[j].is(kind::open_curly)) blocks++;
        else if(!all[j].is(kind::whitespace)) others++;
    }

    return blocks == 0 || (blocks == 1 && others == 0);
}

}

tokens tokenize(std::string_view css) { return tokenizer(css).all(); }

std::vector<construct> contents(const tokens& all, part p, within w) {
    std::vector<construct> out;

    const bool block = w == within::block;

    for(std::size_t i = p.begin; i < p.end; ) {
        const token& t = all[i];

        if(t.is(kind::whitespace) || (block && t.is(kind::semicolon)) ||
           (w == within::stylesheet && (t.is(kind::cdo) || t.is(kind::cdc)))) {
            i++;
            continue;
        }

        construct c;

        if(t.is(kind::at_keyword)) {
            c.type = construct::kind::at_rule;
            c.name = t.text;
            c.before.begin = ++i;

            while(i < p.end && !all[i].is(kind::semicolon) && !all[i].is(kind::open_curly))
                i = past(all, i, p.end);

            c.before.end = i;

            if(i < p.end && all[i].is(kind::open_curly)) {
                c.block = true;
                c.inside = { i + 1, std::min(all[i].close, p.end) };
                i = past(all, i, p.end);
            }
            else if(i < p.end) {
                i++;
            }

            out.push_back(std::move(c));
            continue;
        }

        if(block) {
            std::size_t end = i;

            // jlib: a declaration that is not one is found out at its brace,
            // as the standard suggests, and not after its semicolon. Going on
            // to that each time would take the square of a long block.
            bool brace = false;
            const bool custom = t.is(kind::ident) && t.text.compare(0, 2, "--") == 0;

            while(end < p.end && !all[end].is(kind::semicolon)) {
                if(brace && !custom && !all[end].is(kind::whitespace) &&
                   !all[end].is('!') && !all[end].is(kind::ident))
                    break;
                if(all[end].is(kind::open_curly)) {
                    if(brace && !custom) break;
                    brace = true;
                }
                end = past(all, end, p.end);
            }

            const bool whole = end == p.end || all[end].is(kind::semicolon);

            if(whole && declaration(all, i, end, c)) {
                out.push_back(std::move(c));
                i = end;
                continue;
            }

            c = construct();
        }

        // 5.5.3, a qualified rule.
        c.type = construct::kind::rule;
        c.before.begin = i;

        while(i < p.end && !all[i].is(kind::open_curly) && !(block && all[i].is(kind::semicolon)))
            i = past(all, i, p.end);

        // Nothing but a prelude is nothing.
        if(i == p.end || !all[i].is(kind::open_curly)) continue;

        c.before.end = i;
        c.inside = { i + 1, std::min(all[i].close, p.end) };
        i = past(all, i, p.end);

        // `--foo:hover { }` is never a rule.
        const std::size_t first = skip_space(all, c.before.begin, c.before.end);
        const std::size_t second = first < c.before.end
            ? skip_space(all, first + 1, c.before.end) : c.before.end;

        if(second < c.before.end && all[first].is(kind::ident) &&
           all[first].text.compare(0, 2, "--") == 0 && all[second].is(kind::colon))
            continue;

        out.push_back(std::move(c));
    }

    return out;
}

/**
 * Section 6. The tokens of `2n - 1` fall in a dozen ways, because `n-1` is an
 * identifier, `2n-` is a dimension and `-1` is a number; the grammar there
 * lists them all, and this is that list.
 */
bool an_plus_b(const tokens& all, part p, int& a, int& b) {
    std::size_t i = skip_space(all, p.begin, p.end);

    const auto limit = [](double d) { return int(std::max(-1e9, std::min(1e9, d))); };

    const auto finish = [&](std::size_t from) {
        return skip_space(all, from, p.end) == p.end;
    };

    if(i == p.end) return false;

    bool plus = false;

    if(all[i].is('+')) {
        // Only before an `n`, and only if they touch.
        if(++i == p.end || !all[i].is(kind::ident)) return false;
        plus = true;
    }

    const token& t = all[i];

    std::string rest;       // from the n on

    if(t.is(kind::number) && t.integer) {
        a = 0;
        b = limit(t.number);
        return finish(i + 1);
    }

    if(t.is(kind::ident)) {
        std::string s = t.text;

        for(char& c : s) if(c >= 'A' && c <= 'Z') c = char(c + 0x20);

        if(!plus && (s == "odd" || s == "even")) {
            a = 2;
            b = s == "odd";
            return finish(i + 1);
        }

        a = 1;

        if(!plus && s[0] == '-') {
            a = -1;
            s.erase(0, 1);
        }

        rest = s;
    }
    else if(t.is(kind::dimension) && t.integer) {
        a = limit(t.number);
        rest = t.unit;

        for(char& c : rest) if(c >= 'A' && c <= 'Z') c = char(c + 0x20);
    }
    else {
        return false;
    }

    if(rest.empty() || rest[0] != 'n') return false;

    rest.erase(0, 1);
    b = 0;

    // n-1, in one piece.
    if(rest.size() > 1 && rest[0] == '-' &&
       std::all_of(rest.begin() + 1, rest.end(), [](char c) { return is_digit(c); })) {
        double d = 0;
        for(std::size_t k = 1; k < rest.size(); k++) d = d * 10 + (rest[k] - '0');

        b = limit(-d);
        return finish(i + 1);
    }

    int sign = 0;

    if(rest == "-") sign = -1;
    else if(!rest.empty()) return false;

    i = skip_space(all, i + 1, p.end);

    if(i == p.end) return sign == 0;

    if(!sign && (all[i].is('+') || all[i].is('-'))) {
        sign = all[i].is('-') ? -1 : 1;
        i = skip_space(all, i + 1, p.end);
    }

    if(i == p.end || !all[i].is(kind::number) || !all[i].integer) return false;

    const bool written = all[i].text[0] == '+' || all[i].text[0] == '-';

    // One sign, and exactly one.
    if(written == (sign != 0)) return false;

    b = limit(sign ? sign * all[i].number : all[i].number);

    return finish(i + 1);
}

}
}
}
