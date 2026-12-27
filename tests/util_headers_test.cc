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

// The headers of a mail: what is one, what it says, and what may be put there.

#include <jlib/net/Email.hh>
#include <jlib/net/address.hh>
#include <jlib/util/Headers.hh>
#include <jlib/util/encoded_word.hh>
#include <jlib/util/util.hh>

#include <chrono>
#include <iostream>
#include <string>
#include <vector>

using jlib::util::Headers;
namespace net = jlib::net;
namespace rfc2047 = jlib::util::rfc2047;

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

static bool refused(const std::string& name, const std::string& value) {
    try { Headers h; h.set(name, value); }
    catch(Headers::exception&) {
        try { Headers h; h.add(name, value); }
        catch(Headers::exception&) { return true; }
    }

    return false;
}

static const std::string MAIL =
    "Return-Path: <jwy@divisionbyzero.com>\n"
    "Received: from localhost (localhost [127.0.0.1]) by devotchka.germtop.com (8.11.4/8.11.4) with SMTP id f9T8xj318352 for jwy@localhost; Mon, 29 Oct 2001 00:59:52 -0800\n"
    "X-Authentication-Warning: devotchka.germtop.com: localhost [127.0.0.1] didn't use HELO protocol\n"
    "Received: 64.81.68.235\n"
    "From: foo@bar.com\n"
    "Foo: bar\n"
    " baz\n"
    "\tbat\n"
    "Subject: i hate you, so, very much\n";

static void reading() {
    std::cout << "reading:\n";

    const Headers h(MAIL + "\nSubject: this is the text\n");

    is("one of them", h["Subject"], "i hate you, so, very much");
    is("however it is spelled", h["sUBJECT"], "i hate you, so, very much");
    is("none", h["Nonesuch"], "");
    ok("which can be asked", h.has("subject") && !h.has("nonesuch") && !h.has("Subjec") && !h.has(""));
    is("one of several lines", h["Foo"], "bar baz\tbat");
    ok("all of one name, in order", h.all("RECEIVED") == std::vector<std::string>{ h["Received"], "64.81.68.235" });
    ok("and all of them, in order", h.size() == 7 && h.begin()->name == "Return-Path" && (h.end() - 1)->name == "Subject");
    is("where the text is", (MAIL + "\nSubject: this is the text\n").substr(h.length()), "Subject: this is the text\n");
    is("out again as they came", h.str(), MAIL);

    std::string crlf;
    for(const char c : MAIL) crlf += c == '\n' ? "\r\n" : std::string(1, c);
    const Headers w(crlf + "\r\ntext");
    ok("the same with CR LF", w.str() == MAIL && w.length() == crlf.size() + 2, w.str());

    ok("without a text", Headers(MAIL).length() == MAIL.size());
    ok("nor an end to the last line", Headers("Subject: x")["Subject"] == "x" && Headers("Subject: x").length() == 10);
    ok("none at all", Headers("\ntext").empty() && Headers("\ntext").length() == 1 && Headers("").length() == 0);
    is("an empty one", Headers("Subject:\nFrom: x\n")["Subject"], "");
    is("one with a space before the colon", Headers("Subject : x\n")["Subject"], "x");

    const Headers m("From foo@bar.com Mon Oct 29 00:59:52 2001\n goes on\nSubject: x\nno header\n goes on\nTo: y\n");
    ok("what is none is passed over, with what goes on with it", m.size() == 2 && m["Subject"] == "x" && m["To"] == "y", m.str());

    // The names of these were a hang, when they were written out again.
    is("a name that ends in a dash", Headers("X-: y\n").str(), "X-: y\n");
    // Found by the fuzzer: a space there was not one yet when the others went.
    const Headers cr("Subject: a\r \n b\n");
    ok("also at the end of one that goes on", cr["Subject"] == "a b" && Headers(cr.str())["Subject"] == "a b", cr.str());
    ok("a CR or a NUL within a line is a space", Headers(std::string("Subject: a\rX-Evil: b\0c\n", 23))["Subject"] == "a X-Evil: b c", Headers(std::string("Subject: a\rX-Evil: b\0c\n", 23)).str());
}

static void text() {
    std::cout << "for somebody to read:\n";

    const std::string raw = "Subject: =?iso-8859-1?Q?Sch=F6n?=";
    is("not unless it is asked", Headers(raw)["Subject"], "=?iso-8859-1?Q?Sch=F6n?=");
    is("the last of them", Headers("From: x\n" + raw).text("Subject"), "Sch\xc3\xb6n");
    is("and the first", Headers(raw + "\nFrom: x\n").text("Subject"), "Sch\xc3\xb6n");
    is("in two charsets", Headers("Subject: =?iso-8859-1?Q?=F6?= =?koi8-r?B?8NLJ18XU?=\n").text("Subject"), "\xc3\xb6\xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82");
    is("over two lines", Headers("Subject: =?utf-8?B?U2No?=\r\n =?utf-8?B?w7ZuZW4=?= Tag\r\n").text("Subject"), "Sch\xc3\xb6nen Tag");
    is("a character in two halves", rfc2047::text("=?utf-8?B?ww==?= =?utf-8?B?tg==?="), "\xc3\xb6");
    is("in Latin-1, and not said to be", rfc2047::text("sch\xf6n"), "sch\xc3\xb6n");
    is("in a charset that is none", rfc2047::text("=?x-none?Q?abc?="), "abc");
    is("text with nothing encoded in it", rfc2047::text("a  b =? c ?="), "a  b =? c ?=");
}

static void people() {
    std::cout << "who it is from:\n";

    const auto from = [](const std::string& s) {
        std::string out;
        try { for(const net::mailbox& m : net::Email("From: " + s + "\r\n\r\n").mailboxes("From")) out += "[" + m.addr().str() + "|" + m.name() + "]"; }
        catch(net::address::exception&) { return std::string("no"); }
        return out;
    };

    is("an address and a name", from("\"Joe Q. Bloggs\" <joe@example.com>"), "[joe@example.com|Joe Q. Bloggs]");
    is("a name that decodes to an address is a name", from("=?utf-8?Q?boss=40work.example=2C?= <evil@example.com>"), "[evil@example.com|boss@work.example,]");
    is("also in brackets", from("=?utf-8?Q?=3Cboss=40work.example=3E=2C?= <evil@example.com>"), "[evil@example.com|<boss@work.example>,]");
    is("a dot in one", from("=?utf-8?Q?Dr._M=C3=BCller?= =?utf-8?Q?_x?= <m@example.com>"), "[m@example.com|Dr. M\xc3\xbcller x]");
    is("one in quotes", from("\"=?utf-8?B?w5Y=?=\" <m@example.com>"), "[m@example.com|\xc3\x96]");
    is("one that looks like what is put for it", from("=w0= =?utf-8?Q?a?= <m@example.com>"), "[m@example.com|=w0= a]");
    is("several, over two lines", from("a@b.c,\r\n =?utf-8?Q?=C3=96?= <d@e.f>"), "[a@b.c|][d@e.f|\xc3\x96]");
    is("one that is no address", from("nonsense"), "no");
    is("nobody", from(""), "");

    // One further down was there before the first of the servers had it.
    net::Email e("Return-Path: x\nReceived: one\nreceived: two\nFrom: x\nReceived: three\n\n");
    ok("the hops at the top, and all of them if one asks", e.get_received() == std::vector<std::string>{ "one", "two" } && e.headers().all("Received").size() == 3);

    is("a file's name in a charset", net::Email("Content-Disposition: attachment; filename*=iso-8859-1''sch%F6n\n\n").get_filename(), "sch\xc3\xb6n");
    is("or encoded, where it may not be", net::Email("Content-Disposition: attachment; filename=\"=?utf-8?B?w5Y=?=\"\n\n").get_filename(), "\xc3\x96");
}

static void writing() {
    std::cout << "writing:\n";

    Headers h;
    h.set("Return-Path", "<jwy@divisionbyzero.com>");
    h.add("X-Thing", "one");
    h.add("Subject", "  hello  ");
    h.add("x-thing", "two");
    is("as they were put there", h.str(), "Return-Path: <jwy@divisionbyzero.com>\nX-Thing: one\nSubject: hello\nx-thing: two\n");

    h.set("X-THING", "only");
    is("one in the place of all of that name", h.str(), "Return-Path: <jwy@divisionbyzero.com>\nX-THING: only\nSubject: hello\n");
    h.remove("subject");
    h.remove("nonesuch");
    ok("and one less", h.size() == 2 && !h.has("Subject"));

    ok("a line break is refused", refused("Subject", "a\nX-Evil: b") && refused("Subject", "a\rb") && refused("Subject", std::string("a\0b", 3)));
    ok("as is a name that is none", refused("", "x") && refused("a b", "x") && refused("a:", "x") && refused("a\nb", "x") && refused("\xc3\xb6", "x"));

    std::string words;
    for(int i = 0; i < 60; i++) words += (i ? "  word" : "word") + std::to_string(i);
    h.set("Subject", words);
    std::size_t longest = 0, at = 0;
    for(std::size_t end; (end = h.str().find('\n', at)) != std::string::npos; at = end + 1) longest = std::max(longest, end - at);
    ok("a long one is folded", longest <= 78 && longest > 60, std::to_string(longest));
    is("and is the same when it is read", Headers(h.str())["Subject"], words);

    const std::string one(200, 'x');
    h.set("Subject", one);
    is("one that has no space is not", Headers(h.str())["Subject"], one);
}

static void round(const std::string& what, const std::string& s) {
    Headers h;
    h.set_text("Subject", s);

    bool plain = true;
    for(const char c : h.str()) if(c != '\n' && ((unsigned char)c < 0x20 || (unsigned char)c > 0x7E)) plain = false;

    is(what, Headers(h.str()).text("Subject"), s);
    if(!plain || Headers(h.str()).size() != 1) ok("  in one header of ASCII", false, h.str());
}

static void somebody_wrote() {
    std::cout << "what somebody wrote, there and back:\n";

    round("ASCII", "hello there");
    round("not ASCII", "Sch\xc3\xb6nen guten Tag");
    round("emoji", "\xf0\x9f\x8e\x84 merry \xf0\x9f\x8e\x85\xf0\x9f\x8f\xbd");
    round("what looks encoded", "what is =?utf-8?Q?a?= then");
    round("something to press", "a\x1b[2J b");

    std::string all;
    for(int i = 0; i < 80; i++) all += "\xe2\x82\xac";
    round("one word of 240 octets", all);

    // RFC 2047 5: a word has whole characters in it, and is of 75 at the most.
    Headers h;
    h.set_text("Subject", "a" + all);
    const std::string wire = h["Subject"];
    bool whole = true, brief = true;
    for(std::size_t at = 0; at < wire.size(); ) {
        const std::size_t end = std::min(wire.find(' ', at), wire.size());
        std::vector<std::string> sets;
        const std::string part = rfc2047::decode(wire.substr(at, end - at), sets);
        if(rfc2047::text(wire.substr(at, end - at)).find("\xef\xbf\xbd") != std::string::npos || (part.size() - (at == 0)) % 3) whole = false;
        if(end - at > 75) brief = false;
        at = end + 1;
    }
    ok("no character in two words", whole, wire);
    ok("nor a word too long", brief, wire);

    h.set_text("Subject", "a\r\nX-Evil: b");
    ok("no line break", h.size() == 1 && Headers(h.str()).size() == 1, h.str());
}

static void much() {
    std::cout << "a great deal:\n";

    const auto took = [](const std::string& s) {
        const auto from = std::chrono::steady_clock::now();
        const Headers h(s);
        (void)h["Nonesuch"]; (void)h.text("Subject"); (void)h.str();
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();
    };

    std::string many, lines = "Subject: x\n", encoded = "Subject:", marks = "Subject:";
    for(int i = 0; i < 200000; i++) { many += "A: b\n"; lines += " y\n"; encoded += " =?utf-8?Q?a?="; marks += " =?"; }

    for(const auto& t : { std::make_pair("200,000 headers", &many), std::make_pair("one of 200,000 lines", &lines), std::make_pair("200,000 words encoded", &encoded),
                          std::make_pair("and begun, and not", &marks) }) {
        const double s = took(*t.second);
        ok(std::string(t.first) + " are read", s < 10, std::to_string(s) + " s");
    }

    ok("a name of dashes, and no delimiter, come to an end", jlib::util::studly_caps("a--b-") == "A--B-" && jlib::util::tokenize("a b", "").size() == 1 && jlib::util::tokenize_list("a b", "").size() == 1,
       jlib::util::studly_caps("a--b-"));
}

int main() {
    reading();
    text();
    people();
    writing();
    somebody_wrote();
    much();

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << "\n";

    return failures ? 1 : 0;
}
