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

#ifndef JLIB_APPS_MAIL_PARTS_HH
#define JLIB_APPS_MAIL_PARTS_HH

#include <jlib/apps/mail/message.hh>

#include <jlib/net/Email.hh>
#include <jlib/net/address.hh>
#include <jlib/util/Headers.hh>
#include <jlib/util/content_type.hh>
#include <jlib/util/page.hh>

#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace jlib {
namespace apps {
namespace mail {

/**
 * What message.cc and letter.cc have in common: how a mail is gone through, in
 * the box, and how what is found gets out of it. For those two and nobody else.
 */

/** A header as long as this is nobody's subject. */
const std::size_t LONGEST_LINE = 2000;

/** Of one mail's headers, for a list. */
const std::size_t LONGEST_HEAD = 16384;

/** Of a From or a To, to be read as addresses: some hundreds of them. */
const std::size_t LONGEST_FIELD = 65536;

const std::size_t MOST_ATTACHMENTS = 1000;
const std::size_t MOST_LINKS = 5000;

/*
 * Both ways through the box: each string is its length in four octets, and
 * then itself.  A list is how many there are, in four octets too.
 */

inline void put(std::string& to, std::size_t n) {
    for(int i = 24; i >= 0; i -= 8) to += char(n >> i & 255);
}

inline void put(std::string& to, std::string_view s) {
    put(to, s.size());
    to += s;
}

/** What put() wrote, or what somebody would like to be taken for it. */
class unpacked {
public:
    explicit unpacked(std::string_view s) : m_s(s) {}

    std::size_t number() {
        if(m_s.size() < 4) wrong();

        std::size_t n = 0;
        for(const char c : m_s.substr(0, 4)) n = n << 8 | (unsigned char)c;
        m_s.remove_prefix(4);

        return n;
    }

    std::string_view string() {
        const std::size_t n = number();
        if(n > m_s.size()) wrong();

        const std::string_view s = m_s.substr(0, n);
        m_s.remove_prefix(n);

        return s;
    }

    std::string line() { return clean(string().substr(0, LONGEST_LINE)); }

    /** How many of something, none of which can be less than four octets. */
    std::size_t count(std::size_t most) {
        const std::size_t n = number();
        if(n > most || n > m_s.size() / 4) wrong();

        return n;
    }

    /** Which of so many, or -1 for none: as one more than it is. */
    int index(std::size_t of) {
        const std::size_t n = number();
        if(n > of) wrong();

        return int(n) - 1;
    }

    std::string_view rest() const { return m_s; }

    void end() const { if(!m_s.empty()) wrong(); }

    [[noreturn]] static void wrong() { throw std::runtime_error("what took the mail apart did not say what was asked"); }

private:
    std::string_view m_s;
};

/** Those in a From, a To or a Cc, or none if it cannot be read. */
std::vector<net::mailbox> mailboxes(const std::string& field);

person who(const util::Headers& h);

/** All of a To or a Cc, on one line. */
std::string everybody(const util::Headers& h, const char* name);

/** The HTML of a mail, which may say what it is encoded in, as a page. */
util::page::content page_of(const std::string& bytes, const std::string& set, const util::page::options& o = util::page::options());

/**
 * Going through a mail, part by part, to where there is something to read. What
 * is made of that is for who is derived from this.
 */
class walk {
public:
    explicit walk(bool html) : m_html(html) {}
    virtual ~walk() {}

    void part(const net::Email& e);

protected:
    /** Some text, in UTF-8. */
    virtual void text(const std::string& s, const util::content_type& type) = 0;

    virtual void html(const std::string& bytes, const std::string& set) = 0;

    /** What a mail in this one has at its top. */
    virtual void inner(const util::Headers& h) = 0;

    /** What is not to be read, but is only there. */
    virtual void attached(const net::Email& e, const attachment& a) = 0;

private:
    const net::Email* chosen(const net::Email& e) const;

    bool m_html;
};

}
}
}

#endif // JLIB_APPS_MAIL_PARTS_HH
