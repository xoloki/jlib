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

#include <jlib/apps/mail/account.hh>

#include <jlib/net/address.hh>
#include <jlib/net/imap_response.hh>
#include <jlib/util/util.hh>

#include <algorithm>
#include <map>
#include <stdexcept>

namespace jlib {
namespace apps {
namespace mail {

namespace imap = net::imap;

namespace {

/** How long the server may say nothing. */
const double PATIENCE = 60;

struct known {
    const char* domain;
    const char* imap;
    bool whole;                 ///< whether the name is all of the address, or what is before the @
};

const known KNOWN[] = {
    { "gmail.com", "imap.gmail.com", true },
    { "googlemail.com", "imap.gmail.com", true },
    { "icloud.com", "imap.mail.me.com", false },
    { "me.com", "imap.mail.me.com", false },
    { "mac.com", "imap.mail.me.com", false }
};

/** "27-Dec-2026 10:14:08 +0100" as "2026-12-27 10:14", or "" if it is not that. */
std::string sorted_date(std::string s) {
    static const std::string MONTHS = "JanFebMarAprMayJunJulAugSepOctNovDec";

    if(s.size() < 17) return "";
    if(s[0] == ' ') s[0] = '0';

    const std::size_t month = MONTHS.find(s.substr(3, 3));
    const auto digits = [&s](std::initializer_list<int> at) { return std::all_of(at.begin(), at.end(), [&s](int i) { return s[std::size_t(i)] >= '0' && s[std::size_t(i)] <= '9'; }); };

    if(month == std::string::npos || month % 3 || !digits({ 0, 1, 7, 8, 9, 10, 12, 13, 15, 16 })) return "";

    const std::string m = std::to_string(month / 3 + 1);

    return s.substr(7, 4) + "-" + (m.size() < 2 ? "0" : "") + m + "-" + s.substr(0, 2) + " " + s.substr(12, 2) + ":" + s.substr(15, 2);
}

const std::string WHAT = "(UID FLAGS INTERNALDATE BODY.PEEK[HEADER.FIELDS (FROM SUBJECT)])";

}

util::URL server_of(const std::string& account) {
    if(account.find("://") == std::string::npos) {
        net::address a;

        try { a = net::address::parse(account); }
        catch(std::exception&) { throw std::runtime_error("that is neither an address nor a URL"); }

        for(const known& k : KNOWN) {
            if(util::lower(a.domain()) != k.domain) continue;

            util::URL u("imaps://" + std::string(k.imap) + "/");
            u.set_user(k.whole ? a.str() : a.local());

            return u;
        }

        throw std::runtime_error("where the mail of " + a.domain() + " is read is not known here; say so with imaps://NAME@SERVER/");
    }

    util::URL u(account);
    const std::string scheme = util::lower(u.get_protocol());

    if(!u.get_pass().empty()) throw std::runtime_error("a password is not for a command line, where others can read it");
    if(scheme != "imaps" && !(scheme == "imap" && util::lower(u["tls"]) == "starttls"))
        throw std::runtime_error("only imaps://, or imap:// with ?tls=starttls: a password does not go over anything else");
    if(u.get_user().empty()) throw std::runtime_error("whose mail it is has to be in the URL: imaps://NAME@SERVER/");
    if(u.get_host().empty()) throw std::runtime_error("there is no server in that URL");

    return u;
}

account::account(const util::URL& where) : m_imap(where), m_user(where.get_user()) {
    m_imap.set_timeout(PATIENCE);
}

account::~account() {
    if(!m_sock) return;

    try { m_imap.logout(*m_sock); m_imap.disconnect(*m_sock); }
    catch(std::exception&) {}
}

void account::open(const std::string& password) {
    m_sock.reset(m_imap.connect());
    m_imap.capability(*m_sock);

    try { m_imap.login(*m_sock, m_user, password); }
    catch(net::Imap4::exception& e) {
        throw std::runtime_error("the server did not let " + m_user + " in. Gmail and iCloud want a password made for this program, "
                                 "which is gone when that of the account is changed (" + util::trim(std::string(e.what())) + ")");
    }
}

std::vector<std::string> account::folders() {
    std::vector<std::string> all;

    for(const imap::response& r : m_imap.command(*m_sock, "LIST \"\" \"*\"")) {
        const std::vector<std::string>& f = r.flags();

        if(r.name() == "LIST" && std::none_of(f.begin(), f.end(), [](const std::string& s) { return util::upper(s) == "\\NOSELECT"; }))
            all.push_back(r.mailbox());
    }

    std::sort(all.begin(), all.end());

    return all;
}

std::size_t account::enter(const std::string& folder) {
    m_there = 0;
    m_validity = 0;

    for(const imap::response& r : m_imap.command(*m_sock, "EXAMINE " + imap::quote(folder))) {
        if(r.name() == "EXISTS") m_there = r.number();
        if(util::ibegins(r.code(), "UIDVALIDITY ")) m_validity = r.code_number();
    }

    return m_there;
}

std::vector<entry> account::entries(const std::vector<imap::response>& said) const {
    std::vector<entry> all;

    for(const imap::response& r : said) {
        if(r.name() != "FETCH") continue;

        entry e;

        for(const auto& [name, value] : r.attributes()) {
            if(util::upper(name) == "UID") e.uid = std::stoul(value);
            else if(util::upper(name) == "INTERNALDATE") e.date = sorted_date(value);
            else if(util::ibegins(name, "BODY[")) e.head = value;
        }

        for(const std::string& f : r.flags()) if(util::upper(f) == "\\SEEN") e.seen = true;

        // A server may say at any time that the flags of another have changed.
        if(e.uid && !e.head.empty()) all.push_back(e);
    }

    std::sort(all.begin(), all.end(), [](const entry& a, const entry& b) { return a.uid < b.uid; });

    return all;
}

std::vector<entry> account::last(std::size_t how_many) {
    if(!m_there || !how_many) return {};

    const std::size_t from = m_there > how_many ? m_there - how_many + 1 : 1;

    // By number only to say which are the last, in the one command: what comes
    // back has its UID.
    return entries(m_imap.command(*m_sock, "FETCH " + std::to_string(from) + ":* " + WHAT));
}

std::vector<entry> account::with(const std::string& words, std::size_t how_many) {
    const bool ascii = std::all_of(words.begin(), words.end(), [](char c) { return (unsigned char)c < 0x80; });
    std::vector<unsigned long> found;

    for(const imap::response& r : m_imap.uid(*m_sock, "SEARCH", (ascii ? "" : "CHARSET UTF-8 ") + ("TEXT " + imap::quote(words))))
        if(r.name() == "SEARCH") found.insert(found.end(), r.numbers().begin(), r.numbers().end());

    std::sort(found.begin(), found.end());
    if(found.size() > how_many) found.erase(found.begin(), found.end() - long(how_many));
    if(found.empty()) return {};

    std::string set;
    for(const unsigned long uid : found) set += (set.empty() ? "" : ",") + std::to_string(uid);

    return entries(m_imap.uid(*m_sock, "FETCH", set + " " + WHAT));
}

std::string account::raw(unsigned long uid) {
    for(const imap::response& r : m_imap.uid(*m_sock, "FETCH", std::to_string(uid) + " (UID BODY.PEEK[])")) {
        if(r.name() != "FETCH") continue;

        const auto& all = r.attributes();
        const auto is = all.find("UID"), body = all.find("BODY[]");

        if(is != all.end() && body != all.end() && is->second == std::to_string(uid)) return body->second;
    }

    throw std::runtime_error("there is no " + std::to_string(uid) + " in that folder");
}

}
}
}
