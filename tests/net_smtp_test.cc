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

// Sending a mail, to a server that does what it should and to some that do not.

#include "unstuff.hh"
#include "certificate.hh"
#include "smtpserver.hh"

#include <jlib/net/smtp.hh>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using jlib::net::on_the_wire;
using jlib::net::smtp;
using how = smtpserver::server::encryption;

static int failures = 0;
static std::string cert, key;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!good && !detail.empty()) std::cout << ": " << detail;
    std::cout << std::endl;
}

static bool has(const std::string& s, const std::string& what) { return s.find(what) != std::string::npos; }

/** What kind of failure it was, and what it said; or empty. */
static std::string wrong(const std::function<void()>& f) {
    try { f(); }
    catch(smtp::maybe_sent& e) { return std::string("maybe: ") + e.what(); }
    catch(smtp::refused& e) { return std::string("refused: ") + e.what(); }
    catch(std::exception& e) { return std::string("no: ") + e.what(); }

    return "";
}

static const std::string MAIL = "From: joe@example.com\nSubject: x\n\nhello\n.signature\n.\nthe end";
static const std::string ARRIVED = "From: joe@example.com\r\nSubject: x\r\n\r\nhello\r\n.signature\r\n.\r\nthe end\r\n";

static std::unique_ptr<smtp> to(const smtpserver::server& s, bool signed_in) {
    auto c = std::make_unique<smtp>(jlib::util::URL(s.url()));
    c->set_timeout(5);
    if(signed_in) c->open(s.user, s.password);
    else c->open();

    return c;
}

static void wire() {
    std::cout << "on the wire:\n";

    ok("every line ends in CR LF, whatever it ended in", on_the_wire("a\nb\r\nc\rd") == "a\r\nb\r\nc\r\nd\r\n");
    ok("a line that begins with a dot has another", on_the_wire("hello\r\n.signature\r\n") == "hello\r\n..signature\r\n");
    ok("and so has one that is only a dot", on_the_wire("a\n.\nb\n") == "a\r\n..\r\nb\r\n");
    ok("the first line too", on_the_wire(".a\n") == "..a\r\n");
    ok("a dot elsewhere has not", on_the_wire("a. b\n") == "a. b\r\n");
    ok("a dot after a CR that is alone is one at the beginning of a line", on_the_wire("a\r.\rb") == "a\r\n..\r\nb\r\n");
    ok("nothing is nothing", on_the_wire("").empty());

    for(const char* const s : { "a\r\n\r\n.\r\nb\r\n", "..\r\n...\r\n", ".\r\n" })
        ok("and it comes back as it was", jlib::tests::dot_unstuff(on_the_wire(s)) == s);

    // It put one byte in at a time, each time moving all that came after.
    const auto from = std::chrono::steady_clock::now();
    on_the_wire(std::string(20000000, '\n'));
    ok("20 MB of line ends take no time", std::chrono::steady_clock::now() - from < std::chrono::seconds(5));
}

static void sending() {
    std::cout << "sending:\n";

    for(const how h : { how::none, how::from_the_start, how::later }) {
        const std::string name = h == how::none ? "without TLS" : h == how::later ? "with STARTTLS" : "with TLS";
        smtpserver::server s(h, cert, key);

        const std::string e = wrong([&] {
            const auto c = to(s, h != how::none);
            c->send("joe@example.com", { "ann@example.com", "bob@example.com" }, MAIL);
            c->send("joe@example.com", { "\"a b\"@example.com" }, "\nsecond");
            c->quit();
        });

        const auto m = s.mails();
        ok(name + ", two on one connection", e.empty() && m.size() == 2, e);
        if(m.size() != 2) continue;

        ok("  as it was written", m[0].mail == ARRIVED, m[0].mail);
        ok("  from and to whom", m[0].from == "joe@example.com" && m[0].to == std::vector<std::string>({ "ann@example.com", "bob@example.com" }));
        ok("  each to its own", m[1].to == std::vector<std::string>{ "\"a b\"@example.com" } && m[1].mail == "\r\nsecond\r\n");

        bool clear = false;
        for(const std::string& l : s.said()) clear = clear || (has(l, "clear: ") && h != how::none && !has(l, "EHLO [127.0.0.1]") && !has(l, "STARTTLS"));
        ok("  and nothing but hello before it was encrypted", !clear);
        ok("  with a goodbye", !s.said().empty() && has(s.said().back(), "QUIT"));
    }

    smtpserver::server s;
    wrong([&] { to(s, false)->send("a@example.com", { "b@example.com", "b@example.com" }, "\nx"); });
    ok("one that is there twice gets it once", s.mails().size() == 1 && s.mails()[0].to.size() == 1);
}

static void signing_in() {
    std::cout << "signing in:\n";

    const auto with = [](const std::string& offers) {
        smtpserver::server s(how::from_the_start, cert, key);
        s.offers_encrypted = offers;
        const std::string e = wrong([&] { to(s, true)->send("joe@example.com", { "a@example.com" }, "\nx"); });
        return e.empty() && s.mails().size() == 1 ? std::string("sent") : e;
    };

    ok("PLAIN", with("AUTH PLAIN") == "sent", with("AUTH PLAIN"));
    ok("LOGIN", with("AUTH LOGIN") == "sent", with("AUTH LOGIN"));
    ok("in small letters", with("auth plain") == "sent");
    ok("on the second of two lines", with("AUTH GSSAPI\nAUTH PLAIN") == "sent");
    ok("as some once said it", with("AUTH=PLAIN") == "sent");
    ok("not what is only called something like it", has(with("AUTH XPLAINTEXT NTLM"), "no way to sign in"), with("AUTH XPLAINTEXT NTLM"));
    ok("nor where there is nothing", has(with("ENHANCEDSTATUSCODES"), "no way to sign in"));

    for(const std::string offers : { "AUTH PLAIN", "AUTH LOGIN" }) {
        smtpserver::server s(how::from_the_start, cert, key);
        s.offers_encrypted = offers;
        smtp c{ jlib::util::URL(s.url()) };
        c.set_timeout(5);
        const std::string e = wrong([&] { c.open(s.user, "hunter2"); });
        ok("another password is refused, by " + offers + ", and not said", has(e, "refused: ") && has(e, "535") && has(e, "not you") && !has(e, "hunter2"), e);
    }

    // What somebody looks at to see what is wrong is often shown to somebody else.
    for(const std::string offers : { "AUTH PLAIN", "AUTH LOGIN" }) {
        smtpserver::server s(how::from_the_start, cert, key);
        s.offers_encrypted = offers;

        std::ostringstream all;
        std::streambuf* const err = std::cerr.rdbuf(all.rdbuf());
        std::streambuf* const out = std::cout.rdbuf(all.rdbuf());
        ::setenv("JLIB_NET_DEBUG", "1", 1);
        const std::string e = wrong([&] { to(s, true); });
        ::unsetenv("JLIB_NET_DEBUG");
        std::cerr.rdbuf(err);
        std::cout.rdbuf(out);

        const std::string secret = jlib::util::base64::encode(s.password), both = jlib::util::base64::encode(std::string(1, '\0') + s.user + std::string(1, '\0') + s.password);
        ok("what JLIB_NET_DEBUG prints has no password in it, by " + offers, e.empty() && has(all.str(), "EHLO") && !has(all.str(), s.password) && !has(all.str(), secret) && !has(all.str(), both), all.str());
    }

    for(const std::string says : { "334 more", "250 fine", "354 go ahead" }) {
        smtpserver::server s(how::from_the_start, cert, key);
        s.to("AUTH PLAIN", says);
        smtp c{ jlib::util::URL(s.url()) };
        c.set_timeout(5);
        ok("an answer that is not that one is in is not taken for it: " + says, has(wrong([&] { c.open(s.user, s.password); }), "did not let"));
    }

    {
        smtpserver::server s;
        s.offers = "AUTH PLAIN";
        smtp c{ jlib::util::URL(s.url()) };
        ok("no password goes where it is not encrypted, whatever is offered", has(wrong([&] { c.open(s.user, s.password); }), "not encrypted") && s.said().empty());
    }
    {
        // Somebody in the middle takes the word away.
        smtpserver::server s(how::later, cert, key);
        s.to("EHLO", "250 mail.example.com\nAUTH PLAIN");
        smtp c{ jlib::util::URL(s.url()) };
        const std::string e = wrong([&] { c.open(s.user, s.password); });
        ok("nor if STARTTLS is not offered", has(e, "does not offer to encrypt") && s.said().size() == 1, e);
    }
    {
        // Or says something of their own, to be read as if it had come after.
        smtpserver::server s(how::later, cert, key);
        s.to("STARTTLS", "220 go ahead\r\n250-me\r\n250 AUTH PLAIN\r\n");
        smtp c{ jlib::util::URL(s.url()) };
        c.set_timeout(5);
        const std::string e = wrong([&] { c.open(s.user, s.password); });
        ok("nor on the word of what was said before it was encrypted", has(e, "no: ") && s.mails().empty(), e);
    }
    {
        smtpserver::server s(how::later, cert, key);
        s.to("STARTTLS", "454 not today");
        smtp c{ jlib::util::URL(s.url()) };
        ok("nor if it is refused", has(wrong([&] { c.open(s.user, s.password); }), "454 not today") && s.said().size() == 2);
    }
}

static void answers() {
    std::cout << "answers:\n";

    const auto opened = [](const std::string& at, const std::string& says) {
        smtpserver::server s;
        s.to(at, says);
        smtp c{ jlib::util::URL(s.url()) };
        c.set_timeout(2);
        const auto from = std::chrono::steady_clock::now();
        std::string e = wrong([&] { c.open(); c.send("a@example.com", { "b@example.com" }, "\nx"); });
        if(std::chrono::steady_clock::now() - from > std::chrono::seconds(4)) e += " (AND IT WAS WAITED FOR)";
        return e.empty() && s.mails().size() != 1 ? "said to be sent" : e;
    };

    ok("a greeting of several lines", opened("(hello)", "220 one\ntwo\nthree").empty(), opened("(hello)", "220 one\ntwo\nthree"));
    ok("any answer of several lines", opened("MAIL", "250 one\ntwo").empty() && opened("RCPT", "250 one\ntwo").empty() && opened("DATA", "354 one\ntwo").empty());
    ok("one without any words", opened("RCPT", "250\r\n").empty(), opened("RCPT", "250\r\n"));
    ok("one that is not in ASCII", opened("RCPT", "250 sch\xc3\xb6n\r\n").empty());

    ok("a server that is not taking any", has(opened("(hello)", "554 go away"), "refused: ") && has(opened("(hello)", "554 go away"), "554 go away"), opened("(hello)", "554 go away"));
    ok("one that refuses EHLO is not waited for", has(opened("EHLO", "502 never heard of it"), "502"), opened("EHLO", "502 never heard of it"));
    ok("one that is something else", has(opened("(hello)", "+OK POP3 ready\r\n"), "no answer of a mail server"));
    ok("two numbers in one answer", has(opened("MAIL", "250-one\r\n550 two\r\n"), "two answers"), opened("MAIL", "250-one\r\n550 two\r\n"));
    ok("a line without an end", has(opened("MAIL", std::string("250 ") + std::string(100000, 'x') + "\r\n"), "the end of a line"));

    std::string many;
    for(int i = 0; i < 5000; i++) many += "250-x\r\n";
    ok("an answer without an end", has(opened("MAIL", many + "250 x\r\n"), "the end of an answer"));
    ok("a server that goes", has(opened("MAIL", ""), "no: "), opened("MAIL", ""));
}

static void refusals() {
    std::cout << "what a server does not want:\n";

    smtpserver::server s;
    const auto c = to(s, false);

    s.to("RCPT TO:<ann@", "550 no such person");
    std::string e = wrong([&] { c->send("joe@example.com", { "bob@example.com", "ann@example.com", "eve@example.com" }, MAIL); });
    ok("one of three that it is for, and it is sent to nobody", has(e, "refused: ") && has(e, "nobody has it") && has(e, "<ann@example.com>") && has(e, "550 no such person") &&
       !has(e, "bob@") && s.mails().empty(), e);

    s.as_usual();
    e = wrong([&] { c->send("joe@example.com", { "bob@example.com" }, MAIL); });
    ok("and the next mail is only its own", e.empty() && s.mails().size() == 1 && s.mails()[0].to == std::vector<std::string>{ "bob@example.com" }, e);

    s.to("MAIL FROM", "553 not you");
    ok("who it is from", has(wrong([&] { c->send("joe@example.com", { "bob@example.com" }, MAIL); }), "553 not you") && s.mails().size() == 1);
    s.as_usual();

    s.to("DATA", "451 later");
    ok("anything at all, just now", has(wrong([&] { c->send("joe@example.com", { "bob@example.com" }, MAIL); }), "451 later") && s.mails().size() == 1);
    s.as_usual();

    s.to("(mail)", "554 that is spam");
    e = wrong([&] { c->send("joe@example.com", { "bob@example.com" }, MAIL); });
    ok("the mail itself, once it has it", has(e, "refused: ") && has(e, "554 that is spam") && s.mails().size() == 1, e);
    s.as_usual();

    ok("after all of that it can still be sent to", wrong([&] { c->send("joe@example.com", { "bob@example.com" }, MAIL); }).empty() && s.mails().size() == 2);

    s.to("(mail)", "");
    e = wrong([&] { c->send("joe@example.com", { "bob@example.com" }, MAIL); });
    ok("one that goes away when it has all of it may have sent it, and that is what is said", has(e, "maybe: ") && s.mails().size() == 3, e);
    ok("and then there is no connection", has(wrong([&] { c->send("joe@example.com", { "bob@example.com" }, MAIL); }), "no connection"));
}

static void here() {
    std::cout << "what is wrong before anybody hears of it:\n";

    smtpserver::server s;
    s.offers = "SIZE 1000";
    const auto c = to(s, false);
    const std::size_t before = s.said().size();

    const auto sent = [&](const std::string& from, const std::vector<std::string>& to, const std::string& mail) { return wrong([&] { c->send(from, to, mail); }); };

    ok("nobody", has(sent("a@example.com", {}, "\nx"), "for nobody"));
    ok("no address", has(sent("a@example.com", { "bob" }, "\nx"), "no address"));
    ok("two in one", has(sent("a@example.com", { "bob@example.com, eve@example.com" }, "\nx"), "no address"));
    ok("a command in one", has(sent("a@example.com", { "bob@example.com>\r\nRCPT TO:<eve@example.com" }, "\nx"), "no address"));
    ok("nor from one", has(sent("a@example.com>\r\nDATA", { "bob@example.com" }, "\nx"), "no address"));
    ok("more than it takes", has(sent("a@example.com", { "bob@example.com" }, "\n" + std::string(900, 'x') + "\n" + std::string(900, 'x')), "this server takes 1000"));
    ok("a line that is too long", has(sent("a@example.com", { "bob@example.com" }, "\n" + std::string(999, 'x')), "longer than a mail may have"));
    ok("and one that is just as long as it may be is not", !has(sent("a@example.com", { "bob@example.com" }, "\n" + std::string(998, 'x') + "\n"), "longer"));
    ok("also with a dot before it", !has(sent("a@example.com", { "bob@example.com" }, "\n." + std::string(997, 'x') + "\n"), "longer") &&
       has(sent("a@example.com", { "bob@example.com" }, "\n." + std::string(998, 'x') + "\n"), "longer"));
    ok("what is not in ASCII, if it takes nothing else", has(sent("a@example.com", { "bob@example.com" }, "\nsch\xc3\xb6n"), "not in ASCII"));
    ok("a NUL", has(sent("a@example.com", { "bob@example.com" }, std::string("\na\0b", 4)), "NUL"));
    ok("and nobody has", s.said().size() == before && s.mails().empty(), std::to_string(s.said().size() - before));

    for(const std::string u : { "http://localhost/", "smtp://localhost/?tls=no", "imaps://localhost/", "smtps:///" })
        ok("a URL that is " + u, !wrong([&] { smtp{ jlib::util::URL(u) }; }).empty());
}

static void ended() {
    std::cout << "ended from outside:\n";

    // It says that there is more, and then no more.
    smtpserver::server s;
    s.to("EHLO", "250-one\r\n");
    smtp c{ jlib::util::URL(s.url()) };
    const auto cut = std::make_shared<jlib::sys::cutoff>();
    c.set_cutoff(cut);

    std::thread t([&] { std::this_thread::sleep_for(std::chrono::milliseconds(300)); cut->cut(); });
    const auto from = std::chrono::steady_clock::now();
    const std::string e = wrong([&] { c.open(); });
    const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();
    t.join();

    ok("by a cutoff, while it waits", !e.empty() && took < 5, e + ", " + std::to_string(took) + "s");
}

int main() {
    cert = "net_smtp_test.crt";
    key = "net_smtp_test.key";
    if(!make_cert(cert, key)) { std::cout << "no certificate, no test\n"; return 77; }
    ::setenv("SSL_CERT_FILE", cert.c_str(), 1);

    wire();
    sending();
    signing_in();
    answers();
    refusals();
    here();
    ended();

    std::remove(cert.c_str());
    std::remove(key.c_str());

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << "\n";

    return failures ? 1 : 0;
}
