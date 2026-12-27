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

// A mail, which anybody can send to anybody, up to what a terminal is given
// (#603).
//
// The work is an app's and in no library, so it is built in here, which is also
// what has the fuzzer see it.

#include "check.hh"

#include <jlib/apps/mail/message.cc>
#include <jlib/apps/mail/parts.cc>

#include <cstddef>
#include <cstdint>
#include <string>

namespace mail = jlib::apps::mail;

static std::string here(const std::string& name, const std::string& input)
{
    return name == mail::MESSAGE ? mail::message_in_a_box(input) : mail::summaries_in_a_box(input);
}

/** Nothing that a terminal would obey, and no more lines than there may be. */
static void shown(const std::string& s, bool lines, const std::string& in)
{
    JLIB_FUZZ_CHECK(jlib::util::utf8_valid(s), in);
    JLIB_FUZZ_CHECK(mail::clean(s, lines) == s, in);

    for(const char c : s) JLIB_FUZZ_CHECK(((unsigned char)c >= 0x20 && c != 0x7F) || (lines && (c == '\n' || c == '\t')), in);
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                      std::size_t size)
{
    if(size > 16384) return 0;

    const std::string in(reinterpret_cast<const char*>(data), size);

    mail::options o;
    o.html = size % 2;

    const mail::message m = mail::read(in, o, here);

    for(const std::string& s : { m.from.address, m.from.name, m.to, m.cc, m.date, m.subject }) shown(s, false, in);
    for(const std::string& s : m.links) shown(s, false, in);
    for(const mail::attachment& a : m.attachments) { shown(a.name, false, in); shown(a.type, false, in); }
    shown(m.text, true, in);

    // A list of them and one of them are the same mail.
    const mail::summary s = mail::summaries({ in }, here).at(0);
    JLIB_FUZZ_CHECK(s.subject == m.subject && s.from.address == m.from.address && s.from.name == m.from.name, in);

    // And whatever a box says, it is that or it is refused.
    try {
        const mail::message lie = mail::read("", o, [&in](const std::string&, const std::string&) { return in; });
        shown(lie.subject, false, in);
        shown(lie.text, true, in);
    }
    catch(std::runtime_error&) {}

    return 0;
}
