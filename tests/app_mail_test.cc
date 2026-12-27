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

// What jmail and jicama make of a mail, without a box round it: what is in the
// box is a function, and what comes out of one can be anything.

#include <jlib/apps/mail/account.hh>
#include <jlib/apps/mail/message.hh>

#include <iostream>
#include <string>

namespace mail = jlib::apps::mail;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!good && !detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

static void is(const std::string& what, const std::string& got, const std::string& want) {
    ok(what, got == want, "'" + got + "' and not '" + want + "'");
}

static bool has(const std::string& s, const std::string& what) { return s.find(what) != std::string::npos; }

static std::string here(const std::string& name, const std::string& input) {
    return name == mail::MESSAGE ? mail::message_in_a_box(input) : mail::summaries_in_a_box(input);
}

static mail::message read(const std::string& raw, bool html = false, std::size_t width = 80) {
    mail::options o;
    o.html = html;
    o.width = width;
    return mail::read(raw, o, here);
}

static mail::summary one(const std::string& head) { return mail::summaries({ head }, here).at(0); }

static void headers() {
    std::cout << "who and what:\n";

    is("a subject", one("Subject: hello\r\n\r\n").subject, "hello");
    is("one that is folded", one("Subject: hello\r\n there\r\n\r\n").subject, "hello there");
    is("in Latin-1", one("Subject: =?iso-8859-1?Q?=D6sterreich?=\r\n\r\n").subject, "\xc3\x96sterreich");
    is("the last of the headers as any other", one("From: a@b.c\r\nSubject: =?iso-8859-1?Q?Sch=F6n?=\r\n").subject, "Sch\xc3\xb6n");
    is("in two character sets", one("Subject: =?iso-8859-1?Q?=F6?= =?koi8-r?B?8NLJ18XU?=\r\n").subject,
       "\xc3\xb6\xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82");
    is("a character that is broken in two", one("Subject: =?utf-8?B?ww==?= =?utf-8?B?tg==?=\r\n").subject, "\xc3\xb6");
    is("words among others", one("Subject: Re: =?utf-8?Q?=C3=B6?= is =?utf-8?Q?a?=\r\n").subject, "Re: \xc3\xb6 is a");
    is("not encoded at all", one("Subject: sch\xf6n\r\n").subject, "sch\xc3\xb6n");
    is("in a set that nobody has", one("Subject: =?x-none?Q?abc?=\r\n").subject, "abc");
    is("the first of two", one("Subject: one\r\nSubject: two\r\n three\r\n").subject, "one");

    mail::person p = one("From: \"Joe Q. Bloggs\" <joe@example.com>\r\n").from;
    ok("an address and a name", p.address == "joe@example.com" && p.name == "Joe Q. Bloggs", p.address + "|" + p.name);

    p = one("From: =?utf-8?Q?boss=40work.example=2C?= <evil@example.com>\r\n").from;
    ok("a name that decodes to an address is a name", p.address == "evil@example.com" && has(p.name, "boss@work.example"), p.address + "|" + p.name);

    p = one("From: =?utf-8?Q?Dr._M=C3=BCller?= =?utf-8?Q?_=28x=29?= <m@example.com>\r\n").from;
    ok("one with a dot in it is all one", p.address == "m@example.com" && p.name == "Dr. M\xc3\xbcller (x)", p.address + "|" + p.name);

    p = one("From: \"=?utf-8?B?w5Y=?=\" <m@example.com>\r\n").from;
    ok("as is one in quotes, where it should not be", p.address == "m@example.com" && p.name == "\xc3\x96", p.address + "|" + p.name);

    p = one("From: =w0= =?utf-8?Q?a?= <m@example.com>\r\n").from;
    ok("and one that looks like what we put for it", p.address == "m@example.com" && p.name == "=w0= a", p.address + "|" + p.name);

    p = one("From: nonsense\r\n").from;
    ok("what is no address is all there is", p.address == "nonsense" && p.name.empty(), p.address + "|" + p.name);

    p = one("Subject: x\r\n").from;
    ok("and nobody is nobody", p.address.empty() && p.name.empty());

    std::string many = "From: ";
    for(int i = 0; i < 100000; i++) many += "\"a\" <a@b.c>, ";
    const std::vector<mail::summary> three = mail::summaries({ "Subject: one\r\n", many + "z@z.z\r\n", "Subject: three\r\n" }, here);
    ok("one with a hundred thousand addresses is in nobody's way", three.at(0).subject == "one" && three.at(2).subject == "three");
    ok("nor is it to be read by itself", read(many + "z@z.z\r\nSubject: many\r\n\r\nx").subject == "many");

    int asked = 0;
    const std::vector<mail::summary> two = mail::summaries({ "Subject: one\r\n", "Subject: bad\r\n" }, [&asked](const std::string& n, const std::string& i) {
        asked++;
        if(has(i, "bad")) throw std::runtime_error("it took longer than it may");
        return here(n, i);
    });
    ok("one that cannot be read says so, and the others can", asked == 3 && two.at(0).subject == "one" && has(two.at(1).subject, "could not be read"));

    ok("none of them is none", mail::summaries({}, [](const std::string&, const std::string&) -> std::string { throw 1; }).empty());
}

static void safe() {
    std::cout << "what a terminal is given:\n";

    is("no escape", mail::clean("a\x1b[2Jb\x07"), "a[2Jb");
    is("nor one of the eight-bit ones", mail::clean("a\xc2\x9b" "2Jb"), "a2Jb");
    is("one line, unless it may have more", mail::clean("a\nb\tc\r"), "a b c");
    is("and then no more than that", mail::clean("a\nb\tc\r\x0b", true), "a\nb\tc");
    is("nothing that turns text around", mail::clean("photo\xe2\x80\xaegpj.exe"), "photogpj.exe");
    is("nor isolates it", mail::clean("a\xe2\x81\xa6" "b\xe2\x81\xa9"), "ab");
    is("what is not UTF-8 is said to be", mail::clean("a\xff" "b"), "a\xef\xbf\xbd" "b");

    is("in a subject, encoded", one("Subject: =?utf-8?Q?a=1B]0;x=07=0D=0AFrom:_b?=\r\n").subject, "a]0;x From: b");

    const mail::message m = read("Subject: =?utf-8?B?G1s=?=\r\nFrom: \"\x1b[31m\" <a@b.c>\r\n"
                                 "Content-Type: multipart/mixed; boundary=B\r\n\r\n--B\r\n\r\nx\x1b[2Jy\r\n"
                                 "--B\r\nContent-Type: application/x; name=\"\x1b]0;z\"\r\n\r\nz\r\n--B--\r\n");
    ok("what has no name that can be read is attached all the same", m.attachments.size() == 1 && m.attachments[0].type == "application/x" && m.text.find("z") == std::string::npos, m.text);
    if(m.attachments.empty()) return;
    ok("nowhere in a mail", !has(m.subject + m.from.name + m.from.address + m.text + m.attachments.at(0).name, "\x1b"));
    ok("which is there otherwise", has(m.text, "x[2Jy"), m.text);
}

static const std::string BOTH =
    "From: a@b.c\r\nTo: d@e.f, \"G\" <g@h.i>\r\nDate: Sun, 27 Dec 2026 10:14:08 +0100\r\nSubject: both\r\nMIME-Version: 1.0\r\n"
    "Content-Type: multipart/alternative; boundary=\"B\"\r\n\r\n"
    "--B\r\nContent-Type: text/plain; charset=iso-8859-1\r\nContent-Transfer-Encoding: quoted-printable\r\n\r\nin pl=E4in\r\n"
    "--B\r\nContent-Type: text/html; charset=utf-8\r\n\r\n<style>.no{display:none}</style><p>in <b>HTML</b> <span class=no>hidden</span>"
    "<a href='https://evil.example/x'>https://bank.example/</a> <img src='https://track.example/1.gif' alt='pixel'></p>\r\n--B--\r\n";

static void text() {
    std::cout << "the text:\n";

    mail::message m = read(BOTH);
    is("the plain one of the two", m.text, "in pl\xc3\xa4in");
    is("to whom", m.to, "d@e.f, g@h.i (G)");
    is("when", m.date, "Sun, 27 Dec 2026 10:14:08 +0100");

    m = read(BOTH, true);
    ok("or the HTML", has(m.text, "in HTML") && !has(m.text, "<b>"), m.text);
    ok("without what it hides", !has(m.text, "hidden"), m.text);
    ok("a link says where it goes, and not what it says", has(m.text, "https://bank.example/[1]") && m.links.size() == 1 && m.links[0] == "https://evil.example/x", m.text);

    m = read("Content-Type: text/html\r\n\r\n<p>only this</p>");
    ok("HTML if there is nothing else", has(m.text, "only this") && !has(m.text, "<p>"), m.text);

    m = read("Content-Type: multipart/alternative; boundary=B\r\n\r\n--B\r\n\r\n \r\n--B\r\nContent-Type: text/html\r\n\r\n<p>only this</p>\r\n--B--\r\n");
    ok("or if the plain one is empty", has(m.text, "only this"), m.text);

    m = read("Content-Type: multipart/alternative; boundary=B\r\n\r\n--B\r\nContent-Type: multipart/related; boundary=C\r\n\r\n"
             "--C\r\nContent-Type: text/html\r\n\r\n<p>within</p>\r\n--C\r\nContent-Type: image/png; name=a.png\r\n\r\nPNG\r\n--C--\r\n--B--\r\n");
    ok("and where it is within, with its picture", has(m.text, "within") && m.attachments.size() == 1 && m.attachments[0].type == "image/png", m.text);

    const std::string both = "Content-Type: multipart/alternative; boundary=B\r\n\r\n"
        "--B\r\nContent-Type: multipart/related; boundary=C\r\n\r\n--C\r\nContent-Type: text/html\r\n\r\n<p>within</p>\r\n--C--\r\n"
        "--B\r\nContent-Type: text/x-other\r\n\r\nother\r\n--B\r\n\r\nplain\r\n--B--\r\n";
    ok("the HTML of both, if it is within", has(read(both, true).text, "within") && has(read(both).text, "plain"), read(both, true).text);

    m = read("Content-Type: text/plain; charset=us-ascii\r\n\r\nsch\xc3\xb6n");
    is("one that says ASCII and is not", m.text, "sch\xc3\xb6n");

    is("no headers and no text", read("").text, "");
    is("no text", read("Subject: x\r\n").text, "");

    m = read("Content-Type: multipart/mixed; boundary=B\r\n\r\n--B\r\nContent-Type: text/html\r\n\r\n<a href='http://a.example/'>a</a>\r\n"
             "--B\r\nContent-Type: text/html\r\n\r\n<a href='http://b.example/'>b</a> <a href='http://b.example/'>c</a>\r\n--B--\r\n");
    ok("links are counted on from part to part", has(m.text, "a[1]") && has(m.text, "b[2]") && has(m.text, "c[2]") && m.links.size() == 2, m.text);
}

static void attached() {
    std::cout << "what came with it:\n";

    const mail::message m = read("Content-Type: multipart/mixed; boundary=B\r\n\r\n"
        "--B\r\n\r\nsee this\r\n"
        "--B\r\nContent-Type: application/pdf; name=\"no.pdf\"\r\nContent-Disposition: attachment; filename=\"../../a b.pdf\"\r\nContent-Transfer-Encoding: base64\r\n\r\naGVsbG8=\r\n"
        "--B\r\nContent-Type: text/plain\r\nContent-Disposition: attachment; filename*=iso-8859-1''sch%F6n.txt\r\n\r\nnot shown\r\n"
        "--B\r\nContent-Type: message/rfc822\r\n\r\nFrom: \"In\" <in@side.example>\r\nSubject: inner\r\n\r\nthe inner text\r\n--B--\r\n");

    const mail::message old = read("Content-Type: application/pdf; name*=iso-8859-1''sch%F6n.pdf\r\n\r\nx");
    is("a name where it used to be", old.attachments.empty() ? "none" : old.attachments[0].name, "sch\xc3\xb6n.pdf");

    ok("two of them", m.attachments.size() == 2);
    if(m.attachments.size() != 2) return;
    is("the name as the mail has it", m.attachments.at(0).name, "../../a b.pdf");
    is("what it is", m.attachments.at(0).type, "application/pdf");
    ok("how big, once decoded", m.attachments.at(0).size == 5, std::to_string(m.attachments.at(0).size));
    is("a name in another set", m.attachments.at(1).name, "sch\xc3\xb6n.txt");
    ok("text that is attached is not shown", has(m.text, "see this") && !has(m.text, "not shown"), m.text);
    ok("a mail in it is, and says that it is", has(m.text, "---- a mail in this one ----\nFrom: in@side.example (In)\nSubject: inner\n") && has(m.text, "the inner text"), m.text);
}

/** What a box says that somebody has taken over. */
static void lies() {
    std::cout << "a box that lies:\n";

    std::string good;
    mail::options html;
    html.html = true;
    mail::read(BOTH, html, [&good](const std::string& n, const std::string& i) { return good = here(n, i); });

    int wrong = 0, fine = 0, odd = 0;
    const auto say = [&](const std::string& s) {
        try {
            const mail::message m = mail::read("", {}, [&s](const std::string&, const std::string&) { return s; });
            fine++;
            for(const std::string& t : { m.subject, m.from.address, m.from.name, m.to, m.date }) if(has(t, "\x1b") || has(t, "\n")) odd++;
            if(has(m.text, "\x1b")) odd++;
            for(const std::string& t : m.links) if(has(t, "\x1b") || has(t, "\n")) odd++;
        }
        catch(std::runtime_error&) { wrong++; }
    };

    for(std::size_t n = 0; n < good.size(); n++) say(good.substr(0, n));
    ok("one that stops short is wrong, wherever that is", fine == 0 && wrong == int(good.size()), std::to_string(fine));

    say(good + "x");
    ok("as is one that goes on", fine == 0);

    for(std::size_t n = 0; n < good.size(); n++) for(const char c : { '\xff', '\x1b', '\n', '\0' }) { std::string s = good; s[n] = c; say(s); }
    ok("and nothing gets by it to a terminal", odd == 0 && fine > 0, std::to_string(odd));

    try {
        mail::read("", {}, [](const std::string&, const std::string&) { return std::string(24, '\0') + std::string(4, '\0') + std::string(4, '\x7f'); });
        ok("a number of links that there cannot be", false);
    }
    catch(std::runtime_error&) { ok("a number of links that there cannot be", true); }
}

static std::string server(const std::string& s) {
    try {
        const jlib::util::URL u = mail::server_of(s);
        return u.get_protocol() + " " + u.get_user() + " " + u.get_host();
    }
    catch(std::exception& e) { return std::string("no: ") + e.what(); }
}

static void accounts() {
    std::cout << "whose mail:\n";

    is("Gmail", server("joe@gmail.com"), "imaps joe@gmail.com imap.gmail.com");
    is("iCloud, by what is before the @", server("joe@icloud.com"), "imaps joe imap.mail.me.com");
    is("whichever way it is written", server("joe@Me.com"), "imaps joe imap.mail.me.com");
    ok("another says that it has to be told", has(server("joe@example.com"), "no: where the mail of example.com"), server("joe@example.com"));
    is("which it can be", server("imaps://joe@mail.example.com/"), "imaps joe mail.example.com");
    ok("with STARTTLS as well", has(server("imap://joe@mail.example.com/?tls=starttls"), "imap joe"), server("imap://joe@mail.example.com/?tls=starttls"));

    for(const char* const s : { "imap://joe@mail.example.com/", "imap://joe@mail.example.com/?tls=no", "http://joe@mail.example.com/", "pop3s://joe@mail.example.com/" })
        ok(std::string("not ") + s, has(server(s), "no: only imaps"), server(s));

    ok("nor with a password in it", has(server("imaps://joe:secret@mail.example.com/"), "no: a password") && !has(server("imaps://joe:secret@mail.example.com/"), "secret"));
    ok("nor without a name", has(server("imaps://mail.example.com/"), "no: whose"), server("imaps://mail.example.com/"));
    ok("nor what is neither", has(server("joe"), "no: that is neither"), server("joe"));
}

int main() {
    headers();
    safe();
    text();
    attached();
    lies();
    accounts();

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << "\n";

    return failures ? 1 : 0;
}
