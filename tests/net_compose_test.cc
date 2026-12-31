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

// Making a mail, and whether it is still the same one when it has been read
// again, by the part of this library that reads what anybody sends.

#include "unstuff.hh"

#include <jlib/net/Email.hh>
#include <jlib/net/address.hh>
#include <jlib/net/compose.hh>
#include <jlib/net/net.hh>
#include <jlib/net/smtp.hh>

#include <jlib/util/Headers.hh>
#include <jlib/util/util.hh>

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <set>
#include <string>
#include <vector>

namespace net = jlib::net;
namespace util = jlib::util;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!good && !detail.empty()) std::cout << ":\n" << detail;
    std::cout << std::endl;
}

static bool has(const std::string& s, const std::string& what) { return s.find(what) != std::string::npos; }

static std::string wrong(const std::function<void()>& f) {
    try { f(); }
    catch(net::compose_error& e) { return e.what(); }

    return "";
}

static net::draft some(const std::string& text = "hello\n") {
    net::draft d;
    d.from = { "Joe", "joe@example.com" };
    d.to = { { "Ann", "ann@example.com" } };
    d.subject = "Lunch";
    d.text = text;
    d.date = 1798366448;

    return d;
}

/** What any server takes and nobody has a reason to change. */
static std::string sound(const std::string& mail) {
    std::size_t line = 0;

    for(const char c : mail) {
        if(c == '\n') { line = 0; continue; }
        if((unsigned char)c >= 0x7F || ((unsigned char)c < 0x20 && c != '\t' && c != '\r')) return "a byte that is " + std::to_string((unsigned char)c);
        if(++line > 200) return "a line that is too long";
    }

    return "";
}

static std::string text_of(const net::Email& e) {
    std::string s = e.data();
    s.erase(std::remove(s.begin(), s.end(), '\r'), s.end());
    return s;
}

static void headers() {
    std::cout << "headers:\n";

    const std::string m = net::compose(some());
    ok("all of a simple one", has(m, "From: \"Joe\" <joe@example.com>\nTo: \"Ann\" <ann@example.com>\nSubject: Lunch\nDate: Sun, 27 Dec 2026 10:14:08 +0000\nMessage-ID: <") &&
       has(m, "@example.com>\nMIME-Version: 1.0\nContent-Type: text/plain; charset=utf-8\nContent-Transfer-Encoding: 7bit\n\nhello\n"), m);

    std::set<std::string> known;
    for(int i = 0; i < 200; i++) known.insert(util::Headers(net::compose(some()))["Message-ID"]);
    ok("no two have the same Message-ID", known.size() == 200);

    // As headers: what is random in a Message-ID has an "X-" in it now and then.
    ok("and it says nothing of this machine or this program", !has(m, "jlib") && !has(m, "localhost") && !has(m, "\nX-") && !has(m, "\nUser-Agent:"), m);

    // Newfoundland's, but not by its name, which a machine may have no file for.
    ::setenv("TZ", "NST3:30", 1);
    ::tzset();
    ok("half an hour to the west", has(net::compose(some()), "Date: Sun, 27 Dec 2026 06:44:08 -0330\n"), util::Headers(net::compose(some()))["Date"]);
    ::setenv("TZ", "UTC", 1);
    ::tzset();

    for(const std::string& subject : { std::string("sch\xc3\xb6n"), std::string("\xf0\x9f\x8e\x89 party"), std::string("a =?utf-8?Q?b?= c"), std::string(), std::string(500, 'x'),
                                       std::string("one two three four five six seven eight nine ten eleven twelve thirteen fourteen fifteen sixteen seventeen eighteen") }) {
        net::draft d = some();
        d.subject = subject;
        const std::string s = net::compose(d);
        ok("a subject: " + subject.substr(0, 40), util::Headers(s).text("Subject") == subject && (sound(s).empty() || subject.size() == 500), s);
    }
}

static void names() {
    std::cout << "names:\n";

    for(const std::string& name : { std::string("Joe Yandle"), std::string("Yandle, Joe"), std::string("Joe \"the\" \\ Yandle"), std::string("a@b.c"), std::string("Hans, M\xc3\xbcller"),
                                    std::string("\xe5\xb1\xb1\xe7\x94\xb0 <\xe5\xa4\xaa\xe9\x83\x8e>"), std::string("=?utf-8?Q?x?="), std::string("eve@evil.example, \xc3\xa9") }) {
        net::draft d = some();
        d.to = { { name, "ann@example.com" }, { "", "bob@example.com" } };
        const std::string m = net::compose(d);
        const auto all = net::mailbox::parse_header(util::Headers(m)["To"], net::strict());

        ok("one of two is " + name, all.size() == 2 && all[0].addr().str() == "ann@example.com" && all[1].addr().str() == "bob@example.com" && sound(m).empty() &&
           (all[0].name() == name || name[0] == '='), m);
    }

    net::draft d = some();
    d.to = { { "", "=?a?q?b@c?=" }, { "Ann", "a=?u?q?x@c" }, { "", "d?=@example.com" } };
    const auto odd = net::mailbox::parse_header(util::Headers(net::compose(d))["To"], net::strict());
    ok("addresses that look like an encoded word", odd.size() == 3 && odd[0].addr().str() == "=?a?q?b@c?=" && odd[1].addr().str() == "a=?u?q?x@c" && odd[2].addr().str() == "d?=@example.com",
       net::compose(d));

    d = some();
    std::string longest;
    for(int i = 0; i < 100; i++) longest += "\xe5\xb1\xb1";
    d.to = { { longest, "ann@example.com" } };
    const std::string m = net::compose(d);
    ok("a very long one, cut nowhere within a character", net::mailbox::parse_header(util::Headers(m)["To"])[0].name() == longest && sound(m).empty(), m);

    d = some();
    d.to.clear();
    for(int i = 0; i < 100; i++) d.to.push_back({ "Somebody", "somebody" + std::to_string(i) + "@example.com" });
    d.cc = { { "", "somebody5@example.com" }, { "", "cc@example.com" } };
    ok("a hundred, in lines that are not too long", net::mailbox::parse_header(util::Headers(net::compose(d))["To"]).size() == 100 && sound(net::compose(d)).empty(), sound(net::compose(d)));
    ok("and each is sent to once", net::recipients(d).size() == 101 && net::recipients(d).back() == "cc@example.com");
}

static void texts() {
    std::cout << "the text:\n";

    const auto back = [](const std::string& text) {
        const std::string m = net::compose(some(text));
        const std::string bad = sound(m);
        // As it is once it has been on its way.
        return bad.empty() ? text_of(net::Email(jlib::tests::dot_unstuff(net::on_the_wire(m)))) : bad;
    };

    std::string all;
    for(int c = 1; c < 128; c++) if(c != '\r') all += char(c);

    for(const std::string& t : { std::string("hello\n"), std::string("sch\xc3\xb6n\n"), std::string("a  \nb\t\n"), std::string("From here on\nFrom there\n"), std::string(3000, 'x') + "\n",
                                 std::string("a = b =3D\n"), std::string("\n\n\nx\n\n"), std::string(".\n.x\n"), std::string("\xf0\x9f\x8e\x89\xf0\x9f\x8e\x89\n"), all + "\n",
                                 std::string("sch\xc3\xb6n\nFrom here\n.\nend\n"), std::string("--=_\n--\n") })
        ok("comes back: " + net::on_the_wire(t.substr(0, 20)).substr(0, 18), back(t) == t, back(t).substr(0, 300) + "\nand not\n" + t.substr(0, 300));

    ok("lines that end in CR LF are lines", back("a\r\nb\r\n") == "a\nb\n");
    ok("the last has an end", back("a") == "a\n");
    ok("none is none", back("").empty(), back(""));
    ok("what is plain is as it was written", has(net::compose(some("a\n  b\n")), "7bit\n\na\n  b\n"));
    ok("no line begins with \"From \", which a mailbox file would change", !has(net::compose(some("x\nFrom me\n")).substr(20), "\nFrom ") && !has(net::compose(some("From me\n")).substr(20), "\nFrom "));

    ok("quoted-printable has one end to a line, and not two", util::qp::encode("a\r\nb\r\n") == "a\r\nb\r\n" && util::qp::encode("a\rb") == "a=0Db" && util::qp::encode("a \r\n") == "a=20\r\n");
}

static void answers() {
    std::cout << "an answer:\n";

    const auto with = [](const std::string& answers, const std::string& references) {
        net::draft d = some();
        d.answers = answers;
        d.references = references;
        return util::Headers(net::compose(d));
    };

    util::Headers h = with("<b@x>", "<a@x>");
    ok("goes back to that one, and to what that went back to", h["In-Reply-To"] == "<b@x>" && h["References"] == "<a@x> <b@x>", h.str());
    ok("the first answer to one", with("<a@x>", "")["References"] == "<a@x>");
    ok("that one is there once", with("<b@x>", "<a@x> <b@x>")["References"] == "<a@x> <b@x>");
    ok("to one that has none it is not said", !with("", "<a@x>").has("In-Reply-To") && !with("", "<a@x>").has("References"));

    ok("what is none is not taken over", with("<b@x>", "junk <a@x> <no at> <x y@z> <\x01@x> \"q\" <>")["References"] == "<a@x> <b@x>", with("<b@x>", "junk <a@x> <no at> <x y@z> <\x01@x> \"q\" <>")["References"]);
    ok("nor what would be another header", !with("<b@x>\nBcc: eve@evil.example", "<a@x>\r\nBcc: eve@evil.example").has("Bcc"));
    ok("nor two for one", !with("<b@x> <c@x>", "").has("In-Reply-To"));

    std::string many;
    for(int i = 0; i < 500; i++) many += "<" + std::to_string(i) + "@example.com> ";
    h = with("<b@x>", many);
    const std::string r = h["References"];
    ok("of very many, the first and the last", std::count(r.begin(), r.end(), '<') == 21 && r.compare(0, 15, "<0@example.com>") == 0 && has(r, "<499@example.com> <b@x>"), r);
}

static void files() {
    std::cout << "with files:\n";

    net::draft d = some("see this\n");
    std::string bytes;
    for(int i = 0; i < 5000; i++) bytes += char(i * 7);
    d.files = { { "a.bin", "", bytes }, { "na\xc3\xafve \"x\".PNG", "Image/PNG", "x" }, { "", "text/html; x=\"\nBcc: eve@evil.example", "" } };

    const std::string m = net::compose(d);
    const net::Email e(jlib::tests::dot_unstuff(net::on_the_wire(m)));
    std::vector<net::Email> parts;
    for(const net::Email& p : e) parts.push_back(p);

    ok("the text and each of them", parts.size() == 4 && text_of(parts[0]) == "see this\n", m.substr(0, 1500));
    if(parts.size() != 4) return;

    ok("bytes as they were", parts[1].data() == bytes && parts[1].is("application/octet-stream"));
    ok("a name that is not in ASCII", parts[2].get_filename() == "na\xc3\xafve \"x\".PNG" && parts[2].is("image/png"), parts[2].get_filename());
    ok("a type that is none is not taken over", parts[3].is("application/octet-stream") && !has(m, "Bcc") && parts[3].data().empty());
    ok("in lines that any server takes", sound(m).empty(), sound(m));

    // Somebody who sends on what they got has what divides that in it.
    net::draft again = some(m);
    again.files = { { "mail.eml", "message/rfc822", m } };
    const net::Email twice(jlib::tests::dot_unstuff(net::on_the_wire(net::compose(again))));
    std::vector<std::string> two;
    for(const net::Email& p : twice) two.push_back(p.data());
    ok("a mail in a mail", two.size() == 2 && two[1] == m, std::to_string(two.size()));
}

static void refused() {
    std::cout << "what no mail can have:\n";

    const auto with = [](const std::function<void(net::draft&)>& f) { return wrong([&] { net::draft d = some(); f(d); net::compose(d); }); };

    ok("it is for nobody", has(with([](net::draft& d) { d.to.clear(); }), "for nobody"));
    ok("an address that is none", has(with([](net::draft& d) { d.to[0].address = "ann"; }), "no address"));
    ok("two in one", has(with([](net::draft& d) { d.to[0].address = "a@example.com, b@example.com"; }), "no address"));
    ok("another header in an address", has(with([](net::draft& d) { d.to[0].address = "a@example.com\nBcc: b@example.com"; }), "no address"));
    ok("or in a name", has(with([](net::draft& d) { d.to[0].name = "Ann\nBcc: b@example.com"; }), "control character"));
    ok("or in the subject", has(with([](net::draft& d) { d.subject = "x\r\nBcc: b@example.com"; }), "control character"));
    ok("or in the name of a file", has(with([](net::draft& d) { d.files = { { "a\nb", "", "" } }; }), "control character"));
    ok("a path in one", has(with([](net::draft& d) { d.files = { { "/etc/passwd", "", "" } }; }), "with a path"));
    ok("a NUL", has(with([](net::draft& d) { d.text = std::string("a\0b", 3); }), "NUL"));
    ok("what is not UTF-8", has(with([](net::draft& d) { d.text = "\xff"; }), "not UTF-8") && has(with([](net::draft& d) { d.subject = "\xff"; }), "not UTF-8"));
    ok("an address that is not in ASCII", !with([](net::draft& d) { d.to[0].address = "j\xc3\xb6@example.com"; }).empty());
}

int main() {
    ::setenv("TZ", "UTC", 1);
    ::tzset();

    headers();
    names();
    texts();
    answers();
    files();
    refused();

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << "\n";

    return failures ? 1 : 0;
}
