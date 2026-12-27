/* -*- mode: C++ c-basic-offset: 4 -*-
 *
 * Copyright (c) 2001 Joey Yandle <xoloki@gmail.com>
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

#include <jlib/util/Headers.hh>

#include <jlib/util/encoded_word.hh>

#include <algorithm>

namespace jlib {
namespace util {

namespace {

/** RFC 5322 2.1.1: how long a line should be at the most. */
const std::size_t WIDE = 78;

bool blank(char c) { return c == ' ' || c == '\t'; }

/** 3.6.8, ftext. */
bool named(std::string_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c > ' ' && c < 0x7F && c != ':'; });
}

bool same(std::string_view a, std::string_view b) {
    const auto small = [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; };

    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [&](char x, char y) { return small(x) == small(y); });
}

std::string_view trimmed(std::string_view s) {
    while(!s.empty() && blank(s.front())) s.remove_prefix(1);
    while(!s.empty() && blank(s.back())) s.remove_suffix(1);

    return s;
}

/** One line, broken where it has a space, so that no line is longer than need be. */
std::string folded(std::size_t name, std::string_view value) {
    std::string out;
    std::size_t column = name + 2;

    for(std::size_t at = 0; at < value.size(); ) {
        std::size_t word = at;
        while(word < value.size() && blank(value[word])) word++;

        std::size_t end = word;
        while(end < value.size() && !blank(value[end])) end++;

        // Not before the first, which has no space and would leave the name on a
        // line by itself.
        if(word > at && column + (end - at) > WIDE) {
            out += '\n';
            column = 0;
        }

        out += value.substr(at, end - at);
        column += end - at;
        at = end;
    }

    return out;
}

Headers::field made(std::string_view name, std::string_view value) {
    if(!named(name)) throw Headers::exception("not the name of a header");
    if(value.find_first_of(std::string_view("\r\n\0", 3)) != value.npos)
        throw Headers::exception("a line break in the value of " + std::string(name));

    return { std::string(name), folded(name.size(), trimmed(value)) };
}

}

std::string Headers::field::value() const {
    std::string s = folded;
    s.erase(std::remove(s.begin(), s.end(), '\n'), s.end());

    return std::string(trimmed(s));
}

std::string Headers::field::text() const { return rfc2047::text(value()); }

Headers::Headers(std::string_view s) { parse(s); }

void Headers::parse(std::string_view s) {
    clear();

    // Whether a line that begins with a space goes on with a header, and not
    // with something that was passed over.
    bool within = false;

    // 2.2 has neither of these in a line, and 4 says that they were once. A CR
    // by itself is the end of a line to some programs and not to others, which
    // is how one mail comes to be two.
    const auto cleared = [](std::string_view l) {
        std::string out(l);
        for(char& c : out) if(c == '\r' || c == '\0') c = ' ';
        return out;
    };

    for(std::size_t at = 0; at < s.size(); ) {
        const std::size_t newline = s.find('\n', at);
        std::string_view line = s.substr(at, newline == s.npos ? s.npos : newline - at);
        at = newline == s.npos ? s.size() : newline + 1;
        m_length = at;

        while(!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if(line.empty()) return;

        if(blank(line.front())) {
            if(within) m_fields.back().folded += "\n" + cleared(line);
            continue;
        }

        const std::size_t colon = line.find(':');
        // 4.5.8: a space before the ":" is from another time, and still there.
        const std::string_view name = trimmed(line.substr(0, colon == line.npos ? 0 : colon));

        within = named(name);
        if(within) m_fields.push_back({ std::string(name), std::string(trimmed(cleared(line.substr(colon + 1)))) });
    }
}

const Headers::field* Headers::find(std::string_view name) const {
    const auto i = std::find_if(m_fields.begin(), m_fields.end(), [name](const field& f) { return same(f.name, name); });

    return i == m_fields.end() ? nullptr : &*i;
}

bool Headers::has(std::string_view name) const { return find(name); }

std::string Headers::operator[](std::string_view name) const {
    const field* const f = find(name);

    return f ? f->value() : "";
}

std::string Headers::text(std::string_view name) const {
    const field* const f = find(name);

    return f ? f->text() : "";
}

std::vector<std::string> Headers::all(std::string_view name) const {
    std::vector<std::string> out;
    for(const field& f : m_fields) if(same(f.name, name)) out.push_back(f.value());

    return out;
}

void Headers::set(std::string_view name, std::string_view value) {
    const field f = made(name, value);
    const field* const first = find(name);

    if(!first) {
        m_fields.push_back(f);
        return;
    }

    const std::size_t at = std::size_t(first - m_fields.data());
    m_fields[at] = f;
    m_fields.erase(std::remove_if(m_fields.begin() + long(at) + 1, m_fields.end(), [&f](const field& o) { return same(o.name, f.name); }), m_fields.end());
}

void Headers::add(std::string_view name, std::string_view value) { m_fields.push_back(made(name, value)); }

void Headers::set_text(std::string_view name, std::string_view text) {
    std::string s(text);
    for(char& c : s) if(c == '\r' || c == '\n' || c == '\0') c = ' ';

    set(name, rfc2047::encode(s, "utf-8"));
}

void Headers::remove(std::string_view name) {
    // Not by a name that is in here, which would be gone half way.
    const std::string gone(name);
    m_fields.erase(std::remove_if(m_fields.begin(), m_fields.end(), [&gone](const field& f) { return same(f.name, gone); }), m_fields.end());
}

void Headers::clear() {
    m_fields.clear();
    m_length = 0;
}

std::string Headers::str() const {
    std::string out;
    for(const field& f : m_fields) out += f.name + ": " + f.folded + "\n";

    return out;
}

}
}
