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

#include <jlib/apps/harness/input.hh>

#include <algorithm>
#include <cctype>

namespace jlib {
namespace apps {
namespace juanaco {

namespace {

/** What a word is made of, for moving by one. Every byte of a character past
 *  ASCII is, so that one is never stopped in the middle of. */
bool in_word(char c) {
    return std::isalnum((unsigned char)c) || c == '_' || (unsigned char)c >= 0x80;
}

}

std::string head(const std::string& s, std::size_t chars) {
    std::size_t i = 0;
    std::size_t n = 0;

    while(i < s.size() && n < chars) {
        i++;

        while(i < s.size() && (s[i] & 0xc0) == 0x80) i++;

        n++;
    }

    return s.substr(0, i);
}

std::size_t chars_in(const std::string& s, std::size_t upto) {
    std::size_t n = 0;

    for(std::size_t i = 0; i < upto && i < s.size(); i++)
        if((s[i] & 0xc0) != 0x80) n++;

    return n;
}

std::size_t line_start(const std::string& text, std::size_t at) {
    const std::size_t nl = at ? text.rfind('\n', at - 1) : std::string::npos;

    return nl == std::string::npos ? 0 : nl + 1;
}

std::size_t line_end(const std::string& text, std::size_t at) {
    return std::min(text.find('\n', at), text.size());
}

std::size_t word_left(const std::string& text, std::size_t at) {
    while(at && !in_word(text[at - 1])) at--;
    while(at && in_word(text[at - 1])) at--;

    return at;
}

std::size_t word_right(const std::string& text, std::size_t at) {
    while(at < text.size() && !in_word(text[at])) at++;
    while(at < text.size() && in_word(text[at])) at++;

    return at;
}

std::size_t rubout_left(const std::string& text, std::size_t at) {
    const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\n'; };

    while(at && space(text[at - 1])) at--;
    while(at && !space(text[at - 1])) at--;

    return at;
}

}
}
}
