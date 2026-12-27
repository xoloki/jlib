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

#ifndef JLIB_APPS_HARNESS_INPUT_HH
#define JLIB_APPS_HARNESS_INPUT_HH

/**
 * What is typed at the prompt, as text: where its characters, words and lines
 * begin and end, and what was sent before. Nothing here knows of a screen.
 */

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace jlib {
namespace apps {
namespace juanaco {

/**
 * The first `chars` characters of a UTF-8 string, not the first bytes.
 *
 * `util/utf8.hh` validates and decodes incrementally but does not truncate,
 * and truncating is what a fixed-width pane needs. A byte starts a character
 * unless it is a continuation, which is `10xxxxxx` -- so counting lead bytes
 * counts characters, and cutting on one cannot split a character in half.
 *
 * Characters, not columns: a CJK character occupies two cells and this counts
 * it as one, so a line of them wraps late. Correcting that needs `wcwidth`
 * and a decode per character, and the narrow version is enough until
 * something in the transcript is wide enough to care.
 */
std::string head(const std::string& s, std::size_t chars);

/** How many characters, for the caret. */
std::size_t chars_in(const std::string& s, std::size_t upto);

/** Where the line of `text` that `at` is on starts, and where it ends: a line
 *  as it was typed, up to a Ctrl-J, whatever it was wrapped into. */
std::size_t line_start(const std::string& text, std::size_t at);

std::size_t line_end(const std::string& text, std::size_t at);

/** The start of the word before `at`, and the end of the one after. */
std::size_t word_left(const std::string& text, std::size_t at);

std::size_t word_right(const std::string& text, std::size_t at);

/** What Ctrl-W deletes back to: a word there is anything between spaces, as
 *  it is in a shell, so that a path goes in one. */
std::size_t rubout_left(const std::string& text, std::size_t at);

/** What Tab makes of a line (#541). */
struct completion {
    std::string text;                   ///< the line, with what is certain filled in
    std::size_t caret = 0;
    std::vector<std::string> choices;   ///< when there is nothing more to fill in
};

/**
 * What a word can be: given the ones before it, and it as far as it goes. All
 * of them, with those that do not begin like it left in; a directory ends in
 * `/`, and goes on.
 */
typedef std::function<std::vector<std::string>(const std::vector<std::string>& before,
                                               const std::string& word)> chooser;

/**
 * Finish the word that the caret is at the end of, as far as all that it can be
 * agree. The only one there is gets a space after it, unless it is a directory.
 *
 * Nothing at all in the middle of a word.
 */
completion complete(const std::string& text, std::size_t caret, const chooser& what);

/**
 * What has been sent, for Up and Down to bring back to the prompt (#514).
 *
 * The last line is always the one being typed now, so coming forward past
 * the newest is no special case: it is there, as it was left. A line brought
 * back and changed keeps the change while it is moved away from and back, and
 * loses it when something is sent, since what was sent is what the history is
 * of.
 */
class input_history {
public:
    /** A line was sent. The same one twice running is there once. */
    void sent(const std::string& line) {
        if(m_sent.empty() || m_sent.back() != line) m_sent.push_back(line);

        m_lines = m_sent;
        m_lines.push_back("");
        m_at = m_sent.size();
    }

    /** Swap `prompt` for the line before it, or say there is none. */
    bool back(std::string& prompt) { return m_at > 0 && go(m_at - 1, prompt); }

    /** And for the one after. */
    bool forward(std::string& prompt) {
        return m_at + 1 < m_lines.size() && go(m_at + 1, prompt);
    }

private:
    bool go(std::size_t to, std::string& prompt) {
        m_lines[m_at] = prompt;
        m_at = to;
        prompt = m_lines[m_at];

        return true;
    }

    std::vector<std::string> m_sent;
    std::vector<std::string> m_lines = std::vector<std::string>(1);
    std::size_t m_at = 0;
};

}
}
}

#endif // JLIB_APPS_HARNESS_INPUT_HH
