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

#include <jlib/net/authentication.hh>

#include <jlib/util/abnf.hh>
#include <jlib/util/util.hh>

namespace jlib {
namespace net {

namespace {

using util::abnf::grammar;
using util::abnf::match;
using util::abnf::options;

/** One that is longer says nothing that is wanted, and would take its time. */
const std::size_t LONGEST = 16384;

/**
 * RFC 8601, 2.2, and what is written all the same.
 *
 * A value goes on to the next space, ";" or bracket, but for what is in quotes.
 * The address that a mail is sent back to is in there, which is for the sender
 * to choose, so what is in quotes or in a comment has to stay in it.
 */
const char* const GRAMMAR = R"abnf(
authres    = [ws] by [ ws version ] [ws] *( ";" [ws] [ result ] )
by         = value
version    = 1*DIGIT
result     = found / none
none       = "none" [ws]
found      = method [ws] [ "/" [ws] version [ws] ] "=" [ws] verdict [ws] *( property [ws] "=" [ws] [ value ] [ws] )
method     = word
verdict    = word
property   = word [ws] [ "." [ws] word ]
word       = 1*( ALPHA / DIGIT / "-" / "_" )
value      = 1*( quoted / plain )
plain      = %x21 / %x23-27 / %x2A-3A / %x3C-7E / %x80-FF
quoted     = %x22 *( %x20-21 / %x23-5B / %x5D-7E / %x80-FF / %x09 / escaped ) %x22
escaped    = %x5C ( %x20-7E / %x80-FF )
ws         = 1*( %x20 / %x09 / %x0D / %x0A / comment )
comment    = "(" *( %x20-27 / %x2A-5B / %x5D-7E / %x80-FF / %x09 / %x0D / %x0A / escaped / comment ) ")"
)abnf";

const grammar& rules() {
    static const grammar g = [] {
        grammar g = util::abnf::compile(GRAMMAR);
        g.check();
        return g;
    }();

    return g;
}

/** Without the quotes, and the space there may be around the point of a property. */
std::string plain(std::string_view s) {
    std::string out;
    bool in = false;

    for(std::size_t i = 0; i < s.size(); i++) {
        if(s[i] == '"') in = !in;
        else if(in && s[i] == '\\' && i + 1 < s.size()) out += s[++i];
        else out += s[i];
    }

    return out;
}

/** The two words of a property, whatever is between them and the point. */
std::string named(const match& m) {
    std::string out;
    for(const match& w : m.children()) out += (out.empty() ? "" : ".") + util::lower(std::string(w.text()));

    return out;
}

}

bool authentication::parse(std::string_view s, authentication& to) {
    to = authentication();

    if(s.size() > LONGEST) return false;

    static const options how = [] {
        options o;
        o.captures = options::capture_policy::listed;
        o.capture_only = { "by", "found", "method", "verdict", "property", "value", "word" };
        return o;
    }();

    try {
        const util::abnf::parse_result r = rules().at("authres").try_parse(s, how);
        if(!r) return false;

        authentication a;

        for(const match& m : r.root().children()) {
            if(m.name() == "by") a.by = util::lower(plain(m.text()));
            if(m.name() != "found") continue;

            result one;
            std::string about;

            for(const match& c : m.children()) {
                if(c.name() == "method") one.method = util::lower(std::string(c.text()));
                else if(c.name() == "verdict") one.value = util::lower(std::string(c.text()));
                else if(c.name() == "property") one.about.emplace(about = named(c), "");
                else if(c.name() == "value" && one.about[about].empty()) one.about[about] = plain(c.text());
            }

            a.results.push_back(std::move(one));
        }

        to = std::move(a);
    }
    catch(const util::abnf::exception&) { return false; }       // too deep, or too long about it

    return true;
}

}
}
