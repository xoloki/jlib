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

// A mail as a page. As in mail.cc, what is done in a box is done here where the
// fuzzer sees it, and then the same bytes are what a box says that somebody has
// taken over: whatever they are, it is refused or it can be laid out and shown.

#include "check.hh"

#include <jlib/apps/browser/pictures.cc>
#include <jlib/apps/browser/reader.cc>
#include <jlib/apps/mail/letter.cc>
#include <jlib/apps/mail/message.cc>
#include <jlib/apps/mail/parts.cc>
#include <jlib/apps/mail/saving.cc>
#include <jlib/apps/mail/sender.cc>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace mail = jlib::apps::mail;

static std::string here(const std::string& name, const std::string& input)
{
    return name == mail::ATTACHMENT ? mail::attachment_in_a_box(input) : mail::letter_in_a_box(input);
}

static void plain(const std::string& s, const std::string& in)
{
    JLIB_FUZZ_CHECK(jlib::util::utf8_valid(s), in);
    for(const char c : s) JLIB_FUZZ_CHECK((unsigned char)c >= 0x20 && c != 0x7F, in);
}

static void shown(const mail::letter& l, const std::string& in)
{
    const jlib::util::page::content& c = l.page;

    JLIB_FUZZ_CHECK(l.pictures.size() == c.pictures.size(), in);
    for(const int i : l.pictures) JLIB_FUZZ_CHECK(i >= -1 && i < int(l.about.attachments.size()), in);
    JLIB_FUZZ_CHECK(l.files.size() == c.links.size(), in);
    for(const int i : l.files) JLIB_FUZZ_CHECK(i >= -1 && i < int(l.about.attachments.size()), in);

    // What each would be saved as is the name of one file, in the directory that it is saved in.
    for(const mail::attachment& a : l.about.attachments) {
        const std::string f = mail::file_name(a.name, a.type);
        plain(f, in);
        JLIB_FUZZ_CHECK(!f.empty() && f.size() <= 200 && f[0] != '.' && f[0] != '-' && f.find_first_of("/\\:") == std::string::npos, in);
    }

    for(std::size_t i = 0; i < c.containers.size(); i++) JLIB_FUZZ_CHECK(c.containers[i].within < int(i), in);
    for(std::size_t i = 0; i < c.regions.size(); i++) JLIB_FUZZ_CHECK(c.regions[i].within < int(i), in);
    for(const std::string& s : c.links) plain(s, in);
    plain(c.title, in);

    jlib::apps::browser::reader r(std::make_shared<const jlib::util::page::content>(c));

    r.size(60, 20, 60);
    r.unfold_all();
    for(std::size_t i = 0; i < r.rows() && i < 2000; i++) for(const auto& s : r.row(i)) plain(s.text, in);
    for(int i = 0; i < 50 && r.next(); i++) plain(r.link(), in);
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    if(size > 16384) return 0;

    const std::string in(reinterpret_cast<const char*>(data), size);

    const mail::letter l = mail::open(in, size % 2, here, { "Gmail", { "mx.google.com" }, size % 3 != 0, "joe@gmail.com" });
    shown(l, in);

    // And each is as long as the list says, or it would not be saved.
    for(std::size_t i = 0; i < l.about.attachments.size() && i < 8; i++)
        JLIB_FUZZ_CHECK(mail::attached(in, size % 2, int(i), here).size() == l.about.attachments[i].size, in);

    try { shown(mail::open("", true, [&in](const std::string&, const std::string&) { return in; }), in); }
    catch(std::runtime_error&) {}

    return 0;
}
