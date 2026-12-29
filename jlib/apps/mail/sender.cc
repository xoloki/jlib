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
#include <jlib/apps/mail/sender.hh>

#include <jlib/net/address.hh>
#include <jlib/net/authentication.hh>
#include <jlib/net/cookies.hh>

#include <jlib/util/Headers.hh>
#include <jlib/util/util.hh>

#include <algorithm>

namespace jlib {
namespace apps {
namespace mail {

namespace {

/** What is after the last "@", or all of it: "header.i" may be "@example.com", and "header.d" has none. */
std::string after_at(const std::string& s) {
    std::string d = util::lower(s.substr(s.rfind('@') + 1));
    if(!d.empty() && d.back() == '.') d.pop_back();

    return d;
}

std::string first_word(const std::string& s) {
    const std::size_t from = std::min(s.find_first_not_of(" \t"), s.size());

    return util::lower(s.substr(from, s.find_first_of(" \t;(", from) - from));
}

bool in(const std::vector<std::string>& all, const std::string& s) { return std::find(all.begin(), all.end(), s) != all.end(); }

bool below(const std::string& a, const std::string& b) { return a.size() > b.size() && a.ends_with(b) && a[a.size() - b.size() - 1] == '.'; }

/**
 * Whether two are of the same owner, as DMARC has it unless it is told to be
 * strict: RFC 7489, 3.1.1.
 *
 * cookies::site() guesses at who shares what, and does not know of `my.id`,
 * where anybody can have a name. So two that are only next to each other are
 * not taken for one owner's where it looks like that: a short name in a country.
 */
bool alike(const std::string& a, const std::string& b) {
    if(a.empty() || b.empty()) return false;
    if(a == b) return true;

    const std::string site = net::cookies::site(a);
    if(site != net::cookies::site(b)) return false;

    const std::size_t dot = site.find('.');

    return below(a, b) || below(b, a) || !(dot <= 3 && site.size() == dot + 3);
}

}

bool is_domain(const std::string& s) {
    return s.size() <= 253 && s.find('.') != std::string::npos && s.front() != '.' && s.back() != '.' && s.find("..") == std::string::npos &&
        std::all_of(s.begin(), s.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_'; });
}

std::string domain_of(const std::string& address) { return address.find('@') == std::string::npos ? "" : after_at(address); }

sender looked_into(const util::Headers& h, const checker& by) {
    if(by.ids.empty()) return {};

    std::vector<net::authentication> words;
    std::vector<std::string> heard;

    for(const std::string& s : h.all("Authentication-Results")) {
        net::authentication a;

        // One that cannot be read may be the server's all the same, and then
        // what is below it is not.
        const bool read = net::authentication::parse(s, a);
        const std::string name = read ? a.by : first_word(s);

        if(!in(by.ids, name) || in(heard, name)) continue;

        heard.push_back(name);
        if(read) words.push_back(std::move(a));
    }

    const person from = who(h);
    const std::string domain = domain_of(from.address);

    if(heard.empty()) return { !by.always || util::lower(from.address) == util::lower(by.own) ? origin_is::unsaid : origin_is::unchecked, "" };

    // One that is from two, or from nobody, is shown as from the first.
    const bool odd = domain.empty() || h.all("From").size() != 1 || mailboxes(h["From"]).size() != 1;

    const bool ascii = std::all_of(domain.begin(), domain.end(), [](char c) { return (unsigned char)c < 0x80; });
    bool confirmed = false, denied = false, another = false;
    std::string sent_by;

    // That it is somebody's, by what DMARC goes by, which is asked here for a
    // domain that does not say it wants that.
    const auto found = [&](const std::string& whose) {
        confirmed = confirmed || alike(whose, domain);
        if(is_domain(whose) && (sent_by.empty() || whose.size() < sent_by.size())) sent_by = whose;
    };

    for(const net::authentication& a : words) {
        for(const net::authentication::result& r : a.results) {
            const auto about = [&r](const char* what) {
                const auto i = r.about.find(what);
                return i == r.about.end() ? std::string() : after_at(i->second);
            };

            if(r.method == "dmarc") {
                const std::string of = about("header.from");

                denied = denied || r.value == "fail";
                // One in letters of its own is written in ASCII there, and they are not compared.
                if(!of.empty() && ascii && !alike(of, domain)) another = true;
                else confirmed = confirmed || (r.value == "pass" && alike(of, domain));
            }

            if(r.method == "dkim" && r.value == "pass") { found(about("header.d")); found(about("header.i")); }
            if(r.method == "spf" && r.value == "pass") found(about("smtp.mailfrom"));
        }
    }

    if(alike(sent_by, domain)) sent_by.clear();
    if(odd) return { origin_is::unconfirmed, sent_by };

    return { denied ? origin_is::denied : another ? origin_is::another : confirmed ? origin_is::confirmed : origin_is::unconfirmed, sent_by };
}

}
}
}
