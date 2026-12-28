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

#include <jlib/net/smtp.hh>

#include <jlib/net/address.hh>

#include <jlib/sys/sslstream.hh>
#include <jlib/util/abnf.hh>
#include <jlib/util/util.hh>

#include <algorithm>
#include <cstdlib>
#include <iostream>

namespace jlib {
namespace net {

namespace {

namespace abnf = util::abnf;

/** As much as a server may say in one line, and in one answer. RFC 5321 has 512 bytes, and there are some that say more. */
const std::size_t LONGEST_LINE = 8192;
const std::size_t MOST_LINES = 1000;

/** 4.5.3.1.6: without its line end. */
const std::size_t LONGEST_OF_MAIL = 998;

/** 4.5.3.2.6: for a server to say that it has a mail. */
const double AFTER_MAIL = 600;

/**
 * RFC 5321 4.2 and 4.1.1.1.
 *
 * jlib: a line at a time, since the number at its beginning says whether there
 * is another. And its text is whatever octets there are but for a line end: the
 * RFC has only ASCII, and servers say what they like.
 */
const char* const REPLY = R"ABNF(
reply-line   = reply-code [ ( more / SP ) [ textstring ] ]
more         = "-"
reply-code   = %x32-35 %x30-35 %x30-39
textstring   = 1*( %x01-09 / %x0B-0C / %x0E-FF )
)ABNF";

const char* const EHLO = R"ABNF(
ehlo-line    = ehlo-keyword [ ( SP / "=" ) ehlo-params ]
ehlo-keyword = ( ALPHA / DIGIT ) *( ALPHA / DIGIT / "-" )
ehlo-params  = *( %x20-7E )
)ABNF";

const abnf::grammar& reply_grammar() {
    static const abnf::grammar g = abnf::compile(REPLY);
    return g;
}

const abnf::grammar& ehlo_grammar() {
    static const abnf::grammar g = abnf::compile(EHLO);
    return g;
}

bool debugging() { return std::getenv("JLIB_NET_DEBUG") != nullptr; }

/** An address as it goes into a command: one, and in ASCII. There may be a space in it, in quotes. */
std::string path(const std::string& s) {
    address a;

    try { a = address::parse(s); }
    catch(std::exception&) { throw smtp::exception("that is no address: " + s); }

    const std::string out = a.str();

    if(!std::all_of(out.begin(), out.end(), [](char c) { return c >= 0x20 && c < 0x7F; }))
        throw smtp::exception("an address that is not in ASCII cannot be sent to: " + s);

    return "<" + out + ">";
}

}

std::string smtp::reply::text() const {
    std::string s;

    for(const std::string& l : lines) s += (s.empty() || l.empty() ? "" : " ") + l;

    return s;
}

std::string on_the_wire(const std::string& mail) {
    std::string out;
    out.reserve(mail.size() + mail.size() / 32 + 2);

    bool begins = true;

    for(std::size_t i = 0; i < mail.size(); i++) {
        const char c = mail[i];

        if(c == '\r' || c == '\n') {
            if(c == '\r' && i + 1 < mail.size() && mail[i + 1] == '\n') i++;
            out += "\r\n";
            begins = true;
            continue;
        }

        if(begins && c == '.') out += '.';
        out += c;
        begins = false;
    }

    if(!begins) out += "\r\n";

    return out;
}

smtp::smtp(const util::URL& where) : m_url(where) {
    const std::string scheme = util::lower(where.get_protocol()), tls = util::lower(m_url["tls"]);

    m_tls = scheme == "smtps";
    m_starttls = scheme == "smtp" && tls == "starttls";

    if(!m_tls && scheme != "smtp") throw exception("a mail is sent to smtps:// or smtp://, and not to " + scheme + "://");
    if(!m_tls && !m_starttls && !tls.empty()) throw exception("?tls= can be starttls, and not " + tls);
    if(where.get_host().empty()) throw exception("there is no server in that URL");
}

smtp::reply smtp::read(std::istream& from) {
    reply r;

    for(;;) {
        std::string line;

        // To an end, or a server that never says one has all the memory there is.
        for(int c; (c = from.get()) != '\n'; ) {
            if(c == std::char_traits<char>::eof()) throw exception("the server hung up");
            if(line.size() == LONGEST_LINE) throw exception("the server does not come to the end of a line");
            line += char(c);
        }

        if(!line.empty() && line.back() == '\r') line.pop_back();
        if(debugging()) std::cerr << "SMTP >> " << line << std::endl;

        const abnf::parse_result m = reply_grammar().at("reply-line").try_parse(line);
        if(!m) throw exception("that is no answer of a mail server: " + line.substr(0, 100));

        const int code = std::stoi(m.root()["reply-code"].str());
        if(r.code && code != r.code) throw exception("the server gave two answers in one");

        r.code = code;
        const abnf::match text = m.root()["textstring"];
        r.lines.push_back(text ? text.str() : std::string());

        if(!m.root()["more"]) return r;
        if(r.lines.size() == MOST_LINES) throw exception("the server does not come to the end of an answer");
    }
}

/** @param shown what to say of it where somebody looks on, if it has a secret in it */
smtp::reply smtp::command(const std::string& line, const std::string& shown) {
    if(line.find_first_of(std::string("\r\n\0", 3)) != std::string::npos) throw exception("a line break in a command would be another command");
    if(debugging()) std::cerr << "SMTP << " << (shown.empty() ? line : shown) << std::endl;

    *m_sock << line << "\r\n" << std::flush;

    return read(*m_sock);
}

/** Say hello, and hear what it can do. */
void smtp::hello() {
    // Nothing about this machine: what it is called is nobody's business.
    const reply r = command("EHLO [127.0.0.1]");
    if(!r.fine()) throw refused("the server does not say hello", r);

    m_offers.clear();

    // The first line is its name.
    for(std::size_t i = 1; i < r.lines.size(); i++) {
        const abnf::parse_result m = ehlo_grammar().at("ehlo-line").try_parse(r.lines[i]);
        if(!m) continue;

        const abnf::match params = m.root()["ehlo-params"];
        std::string& has = m_offers[util::upper(m.root()["ehlo-keyword"].str())];

        // AUTH may be there twice, and once as "AUTH=", for programs of long ago.
        if(params) has += (has.empty() ? "" : " ") + util::upper(params.str());
    }
}

bool smtp::offers(const std::string& keyword) const { return m_offers.count(util::upper(keyword)) != 0; }

void smtp::open(const std::string& user, const std::string& password) {
    if(!user.empty() && !m_tls && !m_starttls) throw exception("a password does not go over a connection that is not encrypted");

    const std::string host = m_url.get_host();
    const std::string said = m_url.get_port();
    const unsigned int port = !said.empty() ? unsigned(m_url.get_port_val()) : m_tls ? 465 : m_starttls ? 587 : 25;

    sys::tlsstream* tls = nullptr;

    if(m_tls || m_starttls) {
        tls = new sys::tlsstream(host, port, m_starttls, m_timeout, m_timeout, sys::address_check(), m_cut);
        m_sock.reset(tls);
    }
    else m_sock.reset(new sys::socketstream(host, port, m_timeout, m_timeout, sys::address_check(), m_cut));

    const reply greeting = read(*m_sock);
    if(!greeting.fine()) throw refused("the server does not want to talk", greeting);

    hello();

    if(m_starttls) {
        if(!offers("STARTTLS")) throw exception("the server does not offer to encrypt, and nothing goes there without");

        const reply r = command("STARTTLS");
        if(!r.fine()) throw refused("the server does not encrypt", r);

        // It refuses if there is something there already: that would be from
        // before, when anybody could have said it.
        tls->start();

        // What it said before could have been anybody's too.
        hello();
    }

    if(!user.empty()) sign_in(user, password);
}

void smtp::sign_in(const std::string& user, const std::string& password) {
    if(user.find('\0') != std::string::npos || password.find('\0') != std::string::npos) throw exception("there can be no NUL in a name or a password");

    const auto i = m_offers.find("AUTH");
    const std::vector<std::string> ways = i == m_offers.end() ? std::vector<std::string>() : util::tokenize(i->second);
    const auto can = [&ways](const char* w) { return std::find(ways.begin(), ways.end(), w) != ways.end(); };

    reply r;

    if(can("PLAIN")) {
        r = command("AUTH PLAIN " + util::base64::encode(std::string(1, '\0') + user + std::string(1, '\0') + password), "AUTH PLAIN ********");
    }
    else if(can("LOGIN")) {
        // It asks for one and then the other. What it calls them is no matter.
        r = command("AUTH LOGIN");
        if(r.code == 334) r = command(util::base64::encode(user), "********");
        if(r.code == 334) r = command(util::base64::encode(password), "********");
    }
    else throw exception("the server offers no way to sign in that is known here");

    if(r.code != 235) throw refused("the server did not let " + user + " in", r);
}

void smtp::send(const std::string& from, const std::vector<std::string>& to, const std::string& mail) {
    if(!m_sock) throw exception("there is no connection");
    if(to.empty()) throw exception("it is for nobody");

    // All that can be wrong with it here, before anybody hears of it.
    const std::string sender = path(from), body = on_the_wire(mail);

    std::vector<std::string> paths;
    for(const std::string& s : to) if(const std::string p = path(s); std::find(paths.begin(), paths.end(), p) == paths.end()) paths.push_back(p);

    bool eight = false;

    for(std::size_t at = 0, end; at < body.size(); at = end + 2) {
        end = body.find("\r\n", at);

        // The dot that was put before another is not counted.
        if(end - at - (body[at] == '.') > LONGEST_OF_MAIL) throw exception("a line of it is longer than a mail may have");
    }

    for(const char c : body) {
        if(c == '\0') throw exception("there is a NUL in it");
        eight = eight || (unsigned char)c >= 0x80;
    }

    if(eight && !offers("8BITMIME")) throw exception("it is not in ASCII, and this server takes nothing else");

    std::string more;

    if(offers("SIZE")) {
        const std::size_t most = std::strtoull(m_offers["SIZE"].c_str(), nullptr, 10);
        if(most && body.size() > most) throw exception("it is of " + std::to_string(body.size()) + " bytes, and this server takes " + std::to_string(most));
        more += " SIZE=" + std::to_string(body.size());
    }
    if(eight) more += " BODY=8BITMIME";

    // What is refused is done with: the next mail is not to be a part of it.
    const auto give_up = [this] {
        try { command("RSET"); }
        catch(std::exception&) { m_sock.reset(); }
    };

    reply r = command("MAIL FROM:" + sender + more);
    if(!r.fine()) { give_up(); throw refused("the server does not take mail from " + sender, r); }

    std::string who;
    reply no;

    for(const std::string& p : paths) {
        r = command("RCPT TO:" + p);
        if(r.fine()) continue;

        who += (who.empty() ? "" : ", ") + p;
        no = r;
    }

    if(!who.empty()) { give_up(); throw refused("it was sent to nobody, as the server does not take mail for " + who, no); }

    r = command("DATA");
    if(r.code != 354) { give_up(); throw refused("the server does not want it", r); }

    // From here on there is no way back, only an end.
    try {
        m_sock->write(body.data(), std::streamsize(body.size()));
        if(!*m_sock) throw exception("the connection was lost in the middle of it");
    }
    catch(std::exception& e) {
        m_sock.reset();
        throw exception(std::string("it was not sent: ") + e.what());
    }

    try {
        m_sock->set_timeout(std::max(m_timeout, AFTER_MAIL));
        r = command(".");
        m_sock->set_timeout(m_timeout);
    }
    catch(std::exception& e) {
        m_sock.reset();
        throw maybe_sent(e.what());
    }

    if(!r.fine()) throw refused("the server does not take it", r);
}

void smtp::quit() {
    if(!m_sock) return;

    try { command("QUIT"); }
    catch(std::exception&) {}

    m_sock.reset();
}

}
}
