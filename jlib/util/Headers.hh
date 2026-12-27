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

#ifndef JLIB_UTIL_HEADERS_HH
#define JLIB_UTIL_HEADERS_HH

#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace jlib {
namespace util {

/**
 * The header section of a mail, RFC 5322 2.2, or of one part of it.
 *
 *     Headers h(mail);
 *
 *     h["From"]           what it says, as it came
 *     h.text("Subject")   for somebody to read: UTF-8
 *     h.length()          where the text of the mail begins
 *
 * ## As it came, unless one asks
 *
 * A value has no meaning until it is known what kind it is. An encoded word
 * (RFC 2047) in a subject is text. In a From it is part of a name, and only once
 * the parser of addresses has said which part the name is:
 *
 *     From: =?utf-8?Q?boss=40work.example=2C?= <evil@example.com>
 *
 * Decoded first, that is a mail from boss@work.example, and this did decode it
 * first, for twenty-five years. So `[]` gives what came, without its line
 * breaks, and never decodes. For addresses there is net::mailbox::parse_header(),
 * and for a Content-Type util::content_type, and both want just that.
 *
 * ## Whichever way it is spelled
 *
 * Names are the same in capitals and in small letters. There may be several of
 * one, and they keep their order, among the others too.
 *
 * ## What is not a header
 *
 * A line that is neither a header nor goes on with one is passed over, up to the
 * empty line that ends them all: the "From " line of an mbox, say. A name is
 * what 3.6.8 has it to be, any printable ASCII but a ":".
 */
class Headers {
public:
    class exception : public std::runtime_error {
    public:
        explicit exception(const std::string& msg) : std::runtime_error("jlib::util::Headers: " + msg) {}
    };

    /** One of them. */
    struct field {
        std::string name;       ///< as it is spelled there
        std::string folded;     ///< with its line breaks, each "\n"

        /** In one line, 2.2.3: without the line breaks, and with the spaces after them. */
        std::string value() const;

        /** For somebody to read, as UTF-8: rfc2047::text(). */
        std::string text() const;
    };

    typedef std::vector<field>::const_iterator const_iterator;

    Headers() = default;

    /** Whatever is in it. There may be a text after them, which is not looked at. */
    explicit Headers(std::string_view s);

    void parse(std::string_view s);

    /** Where in what was parsed the text begins: after the empty line, or at its end if there is none. */
    std::size_t length() const { return m_length; }

    bool has(std::string_view name) const;

    /** The first of that name, in one line and as it came, or "" if there is none. */
    std::string operator[](std::string_view name) const;

    /** The first of that name, for somebody to read. */
    std::string text(std::string_view name) const;

    /** All of that name, as `[]` has one. */
    std::vector<std::string> all(std::string_view name) const;

    /**
     * Have one of that name, where the first was, or after the others.
     *
     * The value is as it is to go out, and is folded where it is long. It is
     * encoded already if it has to be, or see set_text().
     *
     * @throws exception if either could be taken for another header, or for the
     *         end of them: a line break in a value, or a name that is none
     */
    void set(std::string_view name, std::string_view value);

    /** One more, after the others. */
    void add(std::string_view name, std::string_view value);

    /** Something in UTF-8 that somebody has written, a subject say, encoded if it has to be. */
    void set_text(std::string_view name, std::string_view text);

    void remove(std::string_view name);
    void clear();

    /** As they go out, each ended by a "\n", without the empty line. Those that came are as they came. */
    std::string str() const;

    const_iterator begin() const { return m_fields.begin(); }
    const_iterator end() const { return m_fields.end(); }
    std::size_t size() const { return m_fields.size(); }
    bool empty() const { return m_fields.empty(); }

private:
    const field* find(std::string_view name) const;

    std::vector<field> m_fields;
    std::size_t m_length = 0;
};

}
}

#endif // JLIB_UTIL_HEADERS_HH
