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

#include <jlib/apps/mail/parts.hh>

#include <jlib/net/address.hh>

#include <jlib/util/css.hh>
#include <jlib/util/encoded_word.hh>
#include <jlib/util/encoding.hh>
#include <jlib/util/html.hh>
#include <jlib/util/utf8.hh>
#include <jlib/util/util.hh>

namespace jlib {
namespace apps {
namespace mail {

namespace {

namespace encoding = util::encoding;

/** What nobody has said the encoding of. */
std::string guessed(std::string_view s) {
    return util::utf8_valid(s) ? std::string(s) : encoding::to_utf8(s, "windows-1252");
}

/**
 * What can be read of a Content-Type, or of a Content-Disposition: without what
 * comes after the first ";" if it is that which is wrong.  A program is still a
 * program if its name is nonsense, and not some text to be shown.
 */
util::content_type as_far_as(const std::string& field, util::content_type (*parse)(std::string_view)) {
    for(const std::string& s : { field, field.substr(0, field.find(';')) }) {
        try { return parse(s); }
        catch(std::exception&) {}
    }

    return util::content_type();
}

}

std::vector<net::mailbox> mailboxes(const std::string& field) {
    if(field.size() > LONGEST_FIELD) return {};

    try { return net::mailbox::parse_header(field, net::lenient()); }
    catch(std::exception&) { return {}; }
}

/** The first of them, or all that there is if that is nobody. */
person who(const util::Headers& h) {
    const std::vector<net::mailbox> all = mailboxes(h["From"]);

    return all.empty() ? person{ h.text("From"), "" } : person{ all[0].addr().str(), all[0].name() };
}

std::string everybody(const util::Headers& h, const char* name) {
    const std::vector<net::mailbox> all = mailboxes(h[name]);
    std::string s;

    for(const net::mailbox& m : all) s += (s.empty() ? "" : ", ") + m.addr().str() + (m.name().empty() ? "" : " (" + m.name() + ")");

    return all.empty() ? h.text(name) : s;
}

util::page::content page_of(const std::string& bytes, const std::string& set, const util::page::options& o) {
    const util::html::document d = util::html::parse(encoding::to_utf8(bytes, encoding::of_page(bytes, set)));

    // Only those that are in it: nothing is fetched.
    util::css::styles styles;
    for(const util::css::source& s : util::css::sources(d)) if(s.href.empty() && util::css::applies(s.media, util::css::medium())) styles.add(s.text);

    return util::page::read(d, styles.of(d), o);
}

void walk::part(const net::Email& e) {
    const util::content_type type = as_far_as(e.find("CONTENT-TYPE"), util::content_type::parse);
    const util::content_type how = as_far_as(e.find("CONTENT-DISPOSITION"), util::content_type::parse_disposition);

    if(type.is("multipart", "alternative") && !e.empty()) {
        if(const net::Email* const one = chosen(e)) part(*one);
        return;
    }

    if(type.is("multipart") || type.is("message", "rfc822")) {
        if(type.is("message") && !e.empty()) inner(util::Headers(e.begin()->raw()));

        for(const net::Email& in : e) part(in);
        return;
    }

    std::string set = how.charset_of("filename"), name = how.get("filename");
    if(name.empty()) { name = type.get("name"); set = type.charset_of("name"); }

    const bool readable = type.type().empty() || type.is("text", "plain") || type.is("text", "html");

    if(!readable || how.is("attachment") || !name.empty()) {
        const std::string known = encoding::named(set);

        attached(e, { known.empty() ? util::rfc2047::text(name) : encoding::to_utf8(name, known), type.essence(), e.data().size() });
        return;
    }

    if(type.is("text", "html")) return html(e.data(), type.get("charset"));

    const std::string known = encoding::named(type.get("charset"));

    // One that says it is ASCII, or nothing, is often neither.
    text(util::utf8_valid(e.data()) || known.empty() ? guessed(e.data()) : encoding::to_utf8(e.data(), known), type);
}

/** The text or the HTML of one that is the same twice, and else the last, which is meant to be the best. */
const net::Email* walk::chosen(const net::Email& e) const {
    const net::Email* one = nullptr;

    for(const net::Email& in : e) {
        const bool text = in.is("text/plain") && in.data().find_first_not_of(" \t\r\n") != std::string::npos;
        const bool page = in.is("text/html") || in.is("multipart/related");

        if(m_html ? page : text) return &in;
        if(text || page || in.is("multipart")) one = &in;
    }

    return one;
}

}
}
}
