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

#include <jlib/apps/mail/writing.hh>
#include <jlib/apps/mail/letter.hh>
#include <jlib/apps/mail/parts.hh>

#include <jlib/net/address.hh>

#include <jlib/util/encoded_word.hh>
#include <jlib/util/utf8.hh>
#include <jlib/util/util.hh>

#include <algorithm>

namespace jlib {
namespace apps {
namespace mail {

const char* const ORIGIN = "mail-origin";

namespace {

namespace page = util::page;

/** Of those that a mail was for, to be answered. */
const std::size_t MOST_PEOPLE = 500;

/** As much as is quoted, in bytes and in lines. The rest of it is at who wrote it. */
const std::size_t MOST_QUOTED = 200000;
const std::size_t MOST_LINES = 2000;

/** What Gmail and most others take. */
const std::size_t MOST_FILES = 25000000;

std::vector<net::party> people(const std::string& field) {
    std::vector<net::party> all;
    if(field.size() > LONGEST_FIELD) return all;

    try {
        for(const net::mailbox& m : net::mailbox::parse_header(field, net::lenient()))
            if(all.size() < MOST_PEOPLE) all.push_back({ m.name(), m.addr().str() });
    }
    catch(std::exception&) {}

    return all;
}

void put_people(std::string& to, const std::vector<net::party>& all) {
    put(to, all.size());
    for(const net::party& p : all) { put(to, p.name); put(to, p.address); }
}

std::vector<net::party> get_people(unpacked& in) {
    std::vector<net::party> all;

    for(std::size_t n = in.count(MOST_PEOPLE); n; n--) {
        net::party p;
        p.name = in.line();
        p.address = in.line();

        // It said so. It is held to that here, as whoever has the box would lie.
        if(net::address::valid(p.address, net::lenient())) all.push_back(p);
    }

    return all;
}

bool same(const std::string& a, const std::string& b) { return util::iequals(a, b); }

/** A name and an address, to be read again by read_written(). */
std::string spelled(const net::party& p) {
    if(p.name.empty()) return p.address;

    // In quotes unless it is letters and spaces: "Yandle, Joe" is two without.
    const bool plain = std::all_of(p.name.begin(), p.name.end(), [](char c) { return (unsigned char)c >= 0x80 || ((c | 32) >= 'a' && (c | 32) <= 'z') || (c >= '0' && c <= '9') || c == ' ' || c == '-'; });
    std::string s;

    for(const char c : p.name) { if(c == '"' || c == '\\') s += '\\'; s += c; }

    return (plain ? p.name : "\"" + s + "\"") + " <" + p.address + ">";
}

std::string list(const std::vector<net::party>& all) {
    std::string s;
    for(const net::party& p : all) s += (s.empty() ? "" : ", ") + spelled(p);
    return s;
}

/** The subject of an answer: with one "Re: ", however many there were, or what other programs have for that. */
std::string about(std::string s) {
    for(;;) {
        s = util::trim(s);

        bool any = false;
        for(const std::string re : { "re:", "aw:", "sv:", "antw:" })
            if(s.size() >= re.size() && util::lower(s.substr(0, re.size())) == re) { s.erase(0, re.size()); any = true; break; }

        if(!any) return s.empty() ? "Re:" : "Re: " + s;
    }
}

std::string quoted(const std::string& text) {
    std::string out;
    std::size_t lines = 0;

    // Without the empty ones at its end, and without a signature.
    std::string s = text.substr(0, text.find("\n-- \n"));
    while(!s.empty() && (s.back() == '\n' || s.back() == ' ')) s.pop_back();

    for(std::size_t at = 0; at < s.size(); lines++) {
        if(lines == MOST_LINES || at > MOST_QUOTED) return out + "> [...]\n";

        const std::size_t end = std::min(s.find('\n', at), s.size());
        const std::string line = s.substr(at, end - at);

        out += line.empty() ? ">" : line[0] == '>' ? ">" + line : "> " + line;
        out += '\n';
        at = end + 1;
    }

    return out;
}

/** "27 Dec 2026 at 10:14", by the clock on the wall here. */
std::string said_when(std::time_t t) {
    static const char* const MONTHS[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };

    std::tm a = {};
    if(!t || !::localtime_r(&t, &a)) return "";

    const auto two = [](int n) { return (n < 10 ? "0" : "") + std::to_string(n); };

    return std::to_string(a.tm_mday) + " " + MONTHS[a.tm_mon] + " " + std::to_string(a.tm_year + 1900) + " at " + two(a.tm_hour) + ":" + two(a.tm_min);
}

/** One line of a stranger's, which is not to be two. */
std::string one_line(const std::string& s) { return clean(s); }

page::block paragraph(const std::string& s, bool apart = false) {
    page::block b;
    b.text.push_back({ s, page::PLAIN, -1 });
    b.apart = apart;
    return b;
}

}

std::string origin_in_a_box(const std::string& asked) {
    unpacked in(asked);

    const std::string raw(in.string());
    const util::Headers h(raw);

    std::string out;
    for(const char* const name : { "From", "Reply-To", "To", "Cc" }) put_people(out, people(h[name]));
    for(const std::string& s : { h["Message-ID"], h["References"], h.text("Subject") }) put(out, s);

    return out;
}

origin origin_of(const std::string& raw, const elsewhere& box) {
    std::string asked;
    put(asked, raw);

    const std::string said = box(ORIGIN, asked);
    unpacked in(said);

    origin o;
    for(auto* const all : { &o.from, &o.reply_to, &o.to, &o.cc }) *all = get_people(in);
    o.id = in.line();
    o.references = clean(in.string());
    o.subject = in.line();
    in.end();

    options how;
    how.width = 72;
    o.text = read(raw, how, box).text;

    return o;
}

std::string new_mail(const net::party& me) { return "From: " + spelled(me) + "\nTo: \nCc: \nSubject: \n\n"; }

std::string answer(const origin& to, const net::party& me, bool everybody, std::time_t when) {
    std::vector<net::party> first, others;

    const auto add = [&](std::vector<net::party>& where, const std::vector<net::party>& all) {
        for(const net::party& p : all) {
            const auto is = [&p](const net::party& q) { return same(p.address, q.address); };
            if(same(p.address, me.address) || std::any_of(first.begin(), first.end(), is) || std::any_of(others.begin(), others.end(), is)) continue;
            where.push_back(p);
        }
    };

    const std::vector<net::party>& back = to.reply_to.empty() ? to.from : to.reply_to;

    add(first, back);

    // One's own is answered to who it was for, and not to oneself.
    if(first.empty()) add(first, to.to);
    if(first.empty()) first = back;

    if(everybody) { add(others, to.to); add(others, to.cc); }

    const std::string who = to.from.empty() ? "somebody" : to.from[0].name.empty() ? to.from[0].address : to.from[0].name, at = said_when(when);

    return "From: " + spelled(me) + "\nTo: " + list(first) + "\nCc: " + list(others) + "\nSubject: " + one_line(about(to.subject)) + "\n\n\n" +
        (at.empty() ? "" : "On " + at + ", ") + one_line(who) + " wrote:\n" + quoted(clean(to.text, true));
}

std::vector<std::string> written_mail::recipients() const {
    std::vector<std::string> all = net::recipients(mail);

    net::draft hidden;
    hidden.to = bcc;
    for(const std::string& s : net::recipients(hidden)) if(std::find(all.begin(), all.end(), s) == all.end()) all.push_back(s);

    return all;
}

written_mail read_written(const std::string& text, const std::function<std::string(const std::string&)>& file) {
    written_mail w;
    const auto wrong = [&w](const std::string& s) { w.problems.push_back(s); };

    if(!util::utf8_valid(text)) { wrong("It is not UTF-8."); return w; }

    std::string s;
    for(std::size_t i = 0; i < text.size(); i++) if(text[i] != '\r' || i + 1 == text.size() || text[i + 1] != '\n') s += text[i];

    std::size_t at = 0, size = 0;
    std::string* before = nullptr;
    std::vector<std::pair<std::string, std::string> > fields;

    for(; at < s.size(); ) {
        const std::size_t end = std::min(s.find('\n', at), s.size());
        const std::string line = s.substr(at, end - at);
        at = std::min(end + 1, s.size());

        if(line.find_first_not_of(" \t") == std::string::npos) break;

        // Somebody's editor may have folded it.
        if((line[0] == ' ' || line[0] == '\t') && before) { *before += " " + util::trim(line); continue; }

        const std::size_t colon = line.find(':');
        if(colon == std::string::npos) { wrong("This is no header, and there is no empty line before it: " + line); before = nullptr; continue; }

        fields.emplace_back(util::lower(util::trim(line.substr(0, colon))), util::trim(line.substr(colon + 1)));
        before = &fields.back().second;
    }

    w.mail.text = s.substr(at);

    bool from = false, subject = false;

    for(const auto& [name, value] : fields) {
        if(name == "subject") {
            if(subject) wrong("There are two subjects.");
            w.mail.subject = value;
            subject = true;
        }
        else if(name == "attach") {
            if(value.empty()) continue;

            try {
                net::draft::file f;
                f.name = value.substr(value.rfind('/') + 1);
                f.bytes = file(value);
                size += f.bytes.size();
                w.mail.files.push_back(std::move(f));
            }
            catch(std::exception& e) { wrong(value + " cannot go with it: " + clean(e.what())); }
        }
        else if(name == "from" || name == "to" || name == "cc" || name == "bcc") {
            std::vector<net::party> all;

            if(value.find_first_not_of(" ,") == std::string::npos) continue;

            try {
                for(const net::mailbox& m : net::mailbox::parse_header(value, net::lenient())) all.push_back({ m.name(), m.addr().str() });

                // What only a program that sends it could say, said here.
                net::draft one;
                one.to = all;
                net::recipients(one);
            }
            catch(std::exception&) { wrong("This is not a list of addresses, with a comma between each: " + value); continue; }

            if(name == "from") {
                if(from || all.size() != 1) wrong("It can only be from one.");
                else w.mail.from = all[0];
                from = true;
            }
            else {
                std::vector<net::party>& where = name == "to" ? w.mail.to : name == "cc" ? w.mail.cc : w.bcc;
                where.insert(where.end(), all.begin(), all.end());
            }
        }
        else wrong("jicama does not know what to do with " + name + ":");
    }

    if(!from) wrong("It does not say who it is from.");
    if(w.mail.to.empty() && w.mail.cc.empty() && w.bcc.empty()) wrong("It is for nobody.");
    else if(w.mail.to.empty() && w.mail.cc.empty()) wrong("There has to be somebody in To or Cc.");
    if(size > MOST_FILES) wrong("What goes with it is of " + std::to_string(size / 1000000) + " MB, and hardly any server takes more than 25.");

    // Whatever else there is that no mail can have.
    if(w.problems.empty()) {
        try { net::compose(w.mail); }
        catch(std::exception& e) { wrong("It cannot be sent: " + clean(e.what()) + "."); }
    }

    return w;
}

page::content to_be_sent(const written_mail& w, const std::string& asked, const std::string& before) {
    page::content c = written(w.mail.text);
    std::vector<page::block> top;

    page::block title;
    title.type = page::block::kind::heading;
    title.level = 1;
    title.text.push_back({ w.mail.subject.empty() ? "(no subject)" : clean(w.mail.subject), page::PLAIN, -1 });
    top.push_back(title);

    if(!before.empty()) {
        page::block b = paragraph(clean(before), true);
        b.text[0].looks = page::BOLD;
        top.push_back(b);
    }

    for(const std::string& p : w.problems) {
        page::block b = paragraph(clean(p), true);
        b.text[0].looks = page::BOLD;
        top.push_back(b);
    }

    const auto shown = [](const net::party& p) { return p.address + (p.name.empty() ? "" : "   (" + p.name + ")"); };

    std::string says = "From: " + shown(w.mail.from);
    for(const auto& [name, all] : { std::pair("To", &w.mail.to), std::pair("Cc", &w.mail.cc), std::pair("Bcc", &w.bcc) })
        for(const net::party& p : *all) says += "\n" + std::string(name) + ": " + shown(p);

    if(!asked.empty()) says += "\n\nThe mail that this answers came from " + asked + ", and asks for answers to go to another address.";

    page::block who;
    who.text.push_back({ clean(says, true), page::PLAIN, -1 });
    who.apart = true;
    top.push_back(who);

    for(const net::draft::file& f : w.mail.files) top.push_back(paragraph(clean("Attached: " + f.name + ", " + std::to_string(f.bytes.size()) + " bytes")));

    page::block rule;
    rule.type = page::block::kind::rule;
    top.push_back(rule);

    if(!c.blocks.empty()) c.blocks.front().apart = true;
    c.blocks.insert(c.blocks.begin(), top.begin(), top.end());

    return c;
}

}
}
}
