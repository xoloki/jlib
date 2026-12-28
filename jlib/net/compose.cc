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

#include <jlib/net/compose.hh>

#include <jlib/net/address.hh>

#include <jlib/util/Headers.hh>
#include <jlib/util/utf8.hh>
#include <jlib/util/util.hh>

#include <openssl/rand.h>

#include <algorithm>

namespace jlib {
namespace net {

namespace {

/** A line that is no longer than this is as it was written everywhere, RFC 5322 2.1.1. */
const std::size_t FITS = 78;

/** Of those that a mail goes back to, the first and so many of the last. */
const std::size_t MOST_REFERENCES = 20;

/** An encoded word may have 75 characters, 12 of which are not what is in it. */
const std::size_t BYTES_IN_A_WORD = 45;

bool ascii(const std::string& s) { return std::all_of(s.begin(), s.end(), [](char c) { return (unsigned char)c < 0x80; }); }

/** One line of text: a break in it would be another header, and there is no other use for the rest of them. */
const std::string& one_line(const std::string& s, const char* what) {
    if(!util::utf8_valid(s)) throw compose_error(std::string(what) + " is not UTF-8");
    if(std::any_of(s.begin(), s.end(), [](char c) { return (unsigned char)c < 0x20 || c == 0x7F; })) throw compose_error("there is a control character in " + std::string(what));

    return s;
}

/**
 * What somebody is called, as RFC 5322 has it before an address.
 *
 * All of it is encoded or nothing: in "Hans, M\u00fcller", with only the second
 * word encoded, the comma would end one address and begin another.
 */
std::string phrase(const std::string& name) {
    std::string out;

    if(ascii(name)) {
        for(const char c : name) {
            if(c == '"' || c == '\\') out += '\\';
            out += c;
        }

        return "\"" + out + "\"";
    }

    for(std::size_t at = 0; at < name.size(); ) {
        const std::size_t from = at;

        // Not in the middle of a character, RFC 2047 5.
        for(std::size_t next = at; next < name.size(); at = next) {
            util::utf8_decode(name, next);
            if(next - from > BYTES_IN_A_WORD) break;
            if(next == name.size()) { at = next; break; }
        }

        out += (out.empty() ? "=?utf-8?B?" : " =?utf-8?B?") + util::base64::encode(name.substr(from, at - from)) + "?=";
    }

    return out;
}

address address_of(const party& p) {
    address a;

    try { a = address::parse(p.address); }
    catch(std::exception&) { throw compose_error("that is no address: " + p.address); }

    if(!ascii(a.str())) throw compose_error("an address that is not in ASCII cannot be written to: " + p.address);

    return a;
}

std::string listed(const std::vector<party>& all) {
    std::string s;

    for(const party& p : all) {
        const std::string a = address_of(p).str();

        s += s.empty() ? "" : ", ";
        s += one_line(p.name, "a name").empty() ? a : phrase(p.name) + " <" + a + ">";
    }

    return s;
}

/**
 * The Message-IDs in a header of somebody else's: `<` something `@` something
 * `>`, 3.6.4. What is anything else is not taken over into a mail of ours.
 */
std::vector<std::string> ids(const std::string& s) {
    std::vector<std::string> all;

    for(std::size_t at = 0; (at = s.find('<', at)) != std::string::npos; at++) {
        const std::size_t end = s.find_first_of("<> \t\r\n", at + 1);
        if(end == std::string::npos) break;
        if(s[end] != '>') continue;

        const std::string id = s.substr(at, end + 1 - at);
        const bool good = id.size() > 4 && id.size() < 500 && std::count(id.begin(), id.end(), '@') == 1 &&
            std::all_of(id.begin(), id.end(), [](char c) { return c > 0x20 && c < 0x7F; });

        if(good && std::find(all.begin(), all.end(), id) == all.end()) all.push_back(id);
    }

    return all;
}

/**
 * Something that nobody has had before, nor can guess.
 *
 * There is one in oauth.hh, and with it would come a client for HTTP and a
 * parser for JSON, which a mail has no use for.
 */
std::string nobodys(std::size_t bytes) {
    std::string raw(bytes, '\0');
    if(RAND_bytes(reinterpret_cast<unsigned char*>(raw.data()), int(bytes)) != 1) throw compose_error("there are no random numbers to be had");

    return util::base64url::encode(raw);
}

/** 3.3, by the clock on the wall here. */
std::string date(std::time_t t) {
    static const char* const DAYS[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    static const char* const MONTHS[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };

    std::tm a = {};
    if(!::localtime_r(&t, &a)) throw compose_error("that is no date");

    const auto two = [](long n) { return (n < 10 ? "0" : "") + std::to_string(n); };
    const long off = std::abs(a.tm_gmtoff / 60);

    return std::string(DAYS[a.tm_wday]) + ", " + std::to_string(a.tm_mday) + " " + MONTHS[a.tm_mon] + " " + std::to_string(a.tm_year + 1900) + " " +
        two(a.tm_hour) + ":" + two(a.tm_min) + ":" + two(a.tm_sec) + " " + (a.tm_gmtoff < 0 ? "-" : "+") + two(off / 60) + two(off % 60);
}

/** Its headers and itself, for a mail that is only this or for the first part of one. */
void write_text(const std::string& text, util::Headers& h, std::string& body) {
    if(!util::utf8_valid(text)) throw compose_error("the text is not UTF-8");

    std::string s;

    for(std::size_t i = 0; i < text.size(); i++) {
        if(text[i] == '\0') throw compose_error("there is a NUL in the text");
        if(text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n') continue;
        s += text[i] == '\r' ? '\n' : text[i];
    }

    if(!s.empty() && s.back() != '\n') s += '\n';

    // As it is, if nothing on its way could want to change it: a space at the
    // end of a line, or a "From " that a mailbox file would put a ">" before.
    bool plain = std::all_of(s.begin(), s.end(), [](char c) { return c == '\n' || c == '\t' || (c >= 0x20 && c < 0x7F); });

    for(std::size_t at = 0; plain && at < s.size(); ) {
        const std::size_t end = s.find('\n', at);
        if(end - at > FITS || s.compare(at, 5, "From ") == 0 || (end > at && (s[end - 1] == ' ' || s[end - 1] == '\t'))) plain = false;
        at = end + 1;
    }

    h.set("Content-Type", "text/plain; charset=utf-8");
    h.set("Content-Transfer-Encoding", plain ? "7bit" : "quoted-printable");

    if(plain) { body = s; return; }

    body = util::qp::encode(s);

    // And there it is written another way.
    for(std::size_t at = 0; at < body.size(); at = body.find('\n', at) + 1) {
        if(body.compare(at, 5, "From ") == 0) body.replace(at, 1, "=46");
        if(body.find('\n', at) == std::string::npos) break;
    }
}

/** What a file is, if it is something that can be said. */
std::string type_of(const std::string& type) {
    const std::size_t slash = type.find('/');
    const auto token = [](const std::string& s) {
        return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z') || c == '-' || c == '.' || c == '+'; });
    };

    // RFC 2046 5.2.1: a mail in a mail may not be in base64, and that is how all
    // of these are.
    const std::string kind = util::lower(type.substr(0, slash));
    if(kind == "message" || kind == "multipart") return "application/octet-stream";

    if(type.empty() || slash == std::string::npos || !token(type.substr(0, slash)) || !token(type.substr(slash + 1))) return "application/octet-stream";

    return util::lower(type);
}

/** RFC 2183, and 2231 for a name that is not in ASCII. */
std::string disposition(const std::string& name) {
    if(one_line(name, "the name of a file").empty()) return "attachment";
    if(name.find('/') != std::string::npos) throw compose_error("the name of a file with a path before it: " + name);

    return "attachment; " + (ascii(name) ? "filename=" + phrase(name) : "filename*=utf-8''" + util::uri::encode(name));
}

}

std::string compose(const draft& d) {
    if(d.to.empty() && d.cc.empty()) throw compose_error("it is for nobody");

    const address from = address_of(d.from);

    util::Headers h;

    h.set("From", listed({ d.from }));
    if(!d.to.empty()) h.set("To", listed(d.to));
    if(!d.cc.empty()) h.set("Cc", listed(d.cc));
    h.set_text("Subject", one_line(d.subject, "the subject"));
    h.set("Date", date(d.date ? d.date : std::time(nullptr)));
    h.set("Message-ID", "<" + nobodys(18) + "@" + from.domain() + ">");

    // 3.6.4: what that one went back to, and then that one.
    if(const std::vector<std::string> one = ids(d.answers); one.size() == 1) {
        std::vector<std::string> all = ids(d.references);

        all.erase(std::remove(all.begin(), all.end(), one[0]), all.end());
        if(all.size() > MOST_REFERENCES) all.erase(all.begin() + 1, all.end() - long(MOST_REFERENCES) + 1);
        all.push_back(one[0]);

        std::string s;
        for(const std::string& id : all) s += (s.empty() ? "" : " ") + id;

        h.set("In-Reply-To", one[0]);
        h.set("References", s);
    }

    h.set("MIME-Version", "1.0");

    std::string body;

    if(d.files.empty()) {
        write_text(d.text, h, body);
        return h.str() + "\n" + body;
    }

    // Nothing that is in it can have this in it.
    const std::string between = "=_" + nobodys(18);
    h.set("Content-Type", "multipart/mixed; boundary=\"" + between + "\"");

    util::Headers of_text;
    write_text(d.text, of_text, body);

    // The line end before what divides them is a part of that, RFC 2046 5.1.1,
    // so the text has one of its own.
    std::string out = h.str() + "\n--" + between + "\n" + of_text.str() + "\n" + body + "\n";

    for(const draft::file& f : d.files) {
        util::Headers p;
        p.set("Content-Type", type_of(f.type));
        p.set("Content-Transfer-Encoding", "base64");
        p.set("Content-Disposition", disposition(f.name));

        std::string bytes = util::base64::encode(f.bytes, 76);
        bytes.erase(std::remove(bytes.begin(), bytes.end(), '\r'), bytes.end());
        if(!bytes.empty() && bytes.back() != '\n') bytes += '\n';

        out += "--" + between + "\n" + p.str() + "\n" + bytes;
    }

    return out + "--" + between + "--\n";
}

std::vector<std::string> recipients(const draft& d) {
    std::vector<std::string> all;

    for(const auto* const list : { &d.to, &d.cc }) for(const party& p : *list) {
        const std::string a = address_of(p).str();
        if(std::find(all.begin(), all.end(), a) == all.end()) all.push_back(a);
    }

    return all;
}

}
}
