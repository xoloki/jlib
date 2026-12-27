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

// jicama, by its screen: a mail server on one side of it and a terminal on the
// other. What it makes of a mail is app_letter_test's.
//
// It is run in the C locale, where what it draws is ASCII and a byte is a cell,
// which is all vt.hh knows.

#include "certificate.hh"
#include "httpserver.hh"
#include "imapserver.hh"
#include "keychain.hh"
#include "pty.hh"
#include "vt.hh"

#include <jlib/sys/keychain.hh>
#include <jlib/sys/sys.hh>

#include <chrono>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <sys/wait.h>

namespace tests = jlib::tests;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!good && !detail.empty()) std::cout << ":\n" << detail;
    std::cout << std::endl;
}

static bool has(const std::string& s, const std::string& what) { return s.find(what) != std::string::npos; }

static const char* const ENTER = "\r";
static const char* const LEFT = "\x1bOD";
static const char* const DOWN = "\x1bOB";
static const char* const ESCAPE = "\x1b";

static std::string program() {
    const char* const e = std::getenv("JICAMA");
    return e ? e : "../jlib/apps/jicama";
}

/** The program and its screen. */
class jicama {
public:
    explicit jicama(std::vector<std::string> args, int rows = 24, int cols = 100)
        : m_rows(rows), m_cols(cols), m_pty(with(std::move(args)), (unsigned short)rows, (unsigned short)cols) {}

    tests::vt screen() {
        tests::vt v(m_rows, m_cols);
        v.feed(m_pty.seen());
        return v;
    }

    bool until(const std::function<bool(const tests::vt&)>& is, double seconds = 10) {
        for(int i = 0; i < int(seconds * 20); i++) {
            if(is(screen())) return true;
            m_pty.settle(0.05);
        }

        return is(screen());
    }

    bool shows(const std::string& s) { return until([&](const tests::vt& v) { return v.shows(s); }); }
    bool says(const std::string& s) { return until([&](const tests::vt& v) { return has(v.row(m_rows - 1), s); }); }
    bool titled(const std::string& s) { return until([&](const tests::vt& v) { return has(v.row(0), s); }); }

    /** Whether a mail is open, by what it is about, which is the first of it. */
    bool opened(const std::string& s) { return until([&](const tests::vt& v) { return has(v.row(3), "===") && has(v.row(2), s); }); }

    /** What a row of the list has in it, the first being 0. */
    bool row(int n, const std::string& s) { return until([&](const tests::vt& v) { return has(v.row(2 + n), s); }); }

    void keys(const std::string& k) { m_pty.send(k); }
    std::string dump() { return screen().dump(); }

    /** An exit status, or -1. */
    int ended(double seconds = 5) {
        const int s = m_pty.wait_for_exit(seconds);
        return s >= 0 && WIFEXITED(s) ? WEXITSTATUS(s) : -1;
    }

    tests::pty& terminal() { return m_pty; }

private:
    static std::vector<std::string> with(std::vector<std::string> args) {
        args.insert(args.begin(), program());
        return args;
    }

    int m_rows, m_cols;
    tests::pty m_pty;
};

static std::string mail(const std::string& from, const std::string& subject, const std::string& rest) {
    return "From: " + from + "\r\nTo: joe@x.example\r\nSubject: " + subject + "\r\n" + rest;
}

struct run_of {
    int status = -1;
    std::string all;
};

static run_of run(std::vector<std::string> args) {
    args.insert(args.begin(), program());

    run_of r;
    std::string out, err;
    try { r.status = jlib::sys::run(args, out, err); }
    catch(std::exception& e) { err = e.what(); }
    r.all = out + err;

    return r;
}

static void arguments() {
    std::cout << "arguments:\n";

    ok("--help", run({ "--help" }).status == 0);
    for(const std::vector<std::string>& bad : std::vector<std::vector<std::string>>{ { "--nonesuch" }, { "a@gmail.com", "b@gmail.com" }, { "--forget" } })
        ok(bad[0] + " and so on is a usage error", run(bad).status == 2);

    const run_of r = run({ "joe@gmail.com" });
    ok("with no terminal it says what is for that", r.status == 1 && has(r.all, "jmail is for a script"), r.all);
}

static void signing_in(imapserver::server& s, bool keychain) {
    std::cout << "signing in:\n";

    {
        jicama j({ s.url() });
        ok("the password is asked for", j.shows("password for " + s.url()), j.dump());
        j.keys("wrong\r");
        ok("a wrong one is said to be", j.shows("the server did not let joe in"), j.dump());
        ok("and that is the end of it", j.ended() == 1);
        ok("nor is it shown", !has(j.terminal().seen(), "wrong\r"));
    }

    if(keychain) ok("nor kept", run({ "--accounts" }).all.empty(), run({ "--accounts" }).all);

    {
        jicama j({ s.url() });
        j.shows("password for");
        j.keys(s.password + "\r");
        ok("the right one has the mail", j.row(0, "Newest") && j.titled("2 unread"), j.dump());
        ok("it is on no screen", !has(j.terminal().seen(), s.password));
        j.keys("q");
        ok("q leaves", j.ended() == 0);
    }
}

/** With whatever there is to say before there is a list. */
static std::unique_ptr<jicama> in(imapserver::server& s, bool keychain) {
    auto j = keychain ? std::make_unique<jicama>(std::vector<std::string>{}) : std::make_unique<jicama>(std::vector<std::string>{ s.url() });

    if(!keychain) {
        j->shows("password for");
        j->keys(s.password + "\r");
    }

    j->row(0, "Newest");

    return j;
}

static void the_list(imapserver::server& s, bool keychain) {
    std::cout << "the list:\n";

    const auto p = in(s, keychain);
    jicama& j = *p;

    if(keychain) ok("the next time it has only to be started", j.row(0, "Newest") && !has(j.terminal().seen(), "password for"), j.dump());

    ok("the newest is on top, and who has not been read is marked", j.row(0, "  * Ann ") && j.row(1, "    Bob ") && j.row(2, "  * Mallory of Your Bank "), j.dump());
    ok("with the address that it says it is from below", j.says("ann@x.example"), j.dump());

    j.keys(std::string(DOWN) + DOWN);
    ok("whatever name is with that", j.says("mallory@evil.example"), j.dump());

    j.keys("G");
    ok("G is the last there is here", j.says("100 of 130"), j.dump());
    j.keys(DOWN);
    ok("and past that there are more", j.says("101 of 130") && j.shows("old 30"), j.dump());
    j.keys("G");
    j.keys(DOWN);
    ok("until there are none", j.says("There are no more"), j.dump());

    j.keys("g");
    j.keys("/pictured\r");
    ok("/ asks the server", j.titled("\"pictured\" in INBOX") && j.titled("1 found") && j.row(0, "Red"), j.dump());
    j.keys(LEFT);
    ok("and Left has all of them again", j.titled("2 unread") && j.row(0, "Newest"), j.dump());

    j.keys("/no such words\r");
    ok("one that finds nothing says so", j.shows("There is nothing here."), j.dump());
    j.keys(LEFT);
    j.row(0, "Newest");

    j.keys("o");
    ok("o has the folders, spelled as they are meant", j.shows("Archive & more") && j.titled("Folders"), j.dump());
    j.keys("g\r");
    ok("and one can be gone to", j.titled("Archive & more") && j.row(0, "filed away"), j.dump());
    j.keys("o");
    j.titled("Folders");
    j.keys("G\r");
    ok("and back", j.titled("INBOX") && j.row(0, "Newest"), j.dump());

    s.put("INBOX", { 900, false, "27-Dec-2026 12:00:00 +0000", mail("eve@x.example", "Just now", "\r\nhi\r\n") });
    j.keys("r");
    ok("r has what is new", j.row(0, "Just now") && j.row(1, "Newest") && j.titled("3 unread"), j.dump());

    j.keys("q");
    ok("q leaves", j.ended() == 0);
}

static void a_mail(imapserver::server& s, const httpserver::server& web, bool keychain) {
    std::cout << "a mail:\n";

    const auto p = in(s, keychain);
    jicama& j = *p;
    j.keys(DOWN);                                               // past Just now

    j.keys(ENTER);
    ok("Enter opens it", j.opened("Newest") && j.shows("From: Ann <ann@x.example>") && j.shows("Hello there."), j.dump());
    ok("with who it is from below", j.says("ann@x.example"), j.dump());
    ok("the title says which it is, and not again what it is about", j.titled("INBOX  *  " + s.url() + "   2 of 131") && !has(j.screen().row(0), "Newest"), j.dump());
    ok("and what is quoted folded", j.shows("+ Quoted text") && !j.screen().shows("quoted line 3"), j.dump());

    j.keys("z");
    ok("z opens it", j.shows("| quoted line 3"), j.dump());
    j.keys("z");

    j.keys("\t");
    ok("Tab goes to a link, and it says where that goes", j.says(web.url("/page")), j.dump());
    j.keys(ENTER);
    ok("which jynx has", j.shows("A page of its own"), j.dump());
    j.keys("q");
    ok("and after that the mail is there again", j.shows("Hello there.") && j.says(web.url("/page")), j.dump());
    ok("and the mouse is asked for again", j.until([&](const tests::vt&) {
        const std::string& all = j.terminal().seen();
        return all.rfind("\x1b[?1000h") != std::string::npos && all.rfind("\x1b[?1000h") > all.rfind("\x1b[?1000l");
    }));

    j.keys("t");
    ok("t has the text of it", j.shows("Hello in text."), j.dump());
    j.keys("t");
    ok("and the page again", j.shows("Hello there."), j.dump());

    j.keys("/there\r");
    ok("/ finds words in it", j.says("1 of 1: there"), j.dump());

    j.keys("J");
    ok("J has the next one", j.opened("Lunch"), j.dump());
    j.keys("K");
    ok("and K the one before", j.opened("Newest"), j.dump());
    j.keys(LEFT);
    ok("Left is the list, where it was", j.titled("unread") && j.says("ann@x.example"), j.dump());

    j.keys("/pictured\r");
    j.row(0, "Red");
    j.keys(ENTER);
    ok("one with a picture", j.opened("Red") && j.shows("[a red square]"), j.dump());
    j.keys("\t");
    ok("says that it came with it", j.says("came with the mail"), j.dump());
    j.keys("i");
    ok("and i shows it", j.says("i closes the picture"), j.dump());
    j.keys("\t");
    ok("one that did not says where it is, and is not fetched", j.says("is not fetched: " + web.url("/spy.png")), j.dump());
    j.keys("i");
    j.keys(LEFT);
    j.keys("q");
    ok("q leaves", j.ended() == 0);

    bool spied = false;
    for(const httpserver::request& r : web.requests()) spied |= has(r.head, "spy.png");
    ok("nobody was told that it was read", !spied && !web.requests().empty());
}

static void trouble(imapserver::server& s, bool keychain) {
    std::cout << "when it goes wrong:\n";

    const auto p = in(s, keychain);
    jicama& j = *p;
    j.row(0, "Just now");

    const int before = s.connections;
    s.hang_up = true;
    j.keys(ENTER);
    ok("a server that has hung up is called again", j.opened("Just now") && s.connections == before + 1, j.dump());
    j.keys(LEFT);

    s.stall = true;
    j.keys(ENTER);
    ok("what is waited for is said", j.says("Fetching it... ") && j.says("Escape stops"), j.dump());
    const auto from = std::chrono::steady_clock::now();
    j.keys(ESCAPE);
    ok("Escape stops it at once", j.says("Stopped") && std::chrono::steady_clock::now() - from < std::chrono::seconds(3), j.dump());
    j.until([&](const tests::vt&) { return s.abandoned == 1; }, 3);
    ok("and hangs up, and does not go on waiting where nobody sees it", s.abandoned == 1);
    s.stall = false;
    j.keys(ENTER);
    ok("and it can be had after all", j.shows("hi") && j.opened("Just now"), j.dump());
    j.keys(LEFT);

    // A folder that is made again while nobody is connected has other mails by the same numbers.
    s.validity = 8;
    s.hang_up = true;
    j.keys(ENTER);
    ok("a number of another time is not taken for this one", j.says("is not what it was"), j.dump());
    j.keys("r");
    j.titled("unread");
    j.until([](const tests::vt& v) { return !has(v.row(23), "is not what it was"); });
    j.keys(ENTER);
    ok("until the list is fetched again", j.shows("hi"), j.dump());
    j.keys(LEFT);

    s.stall = true;
    j.keys(ENTER);
    j.says("Fetching it... ");
    j.keys("q");
    ok("q leaves in the middle of it", j.ended() == 0);
    s.stall = false;
}

static int all() {
    // Before anything else asks for one.
    const tests::own_keychain own;

    // Or jicama would have that of whoever runs this.
    if(jlib::sys::keychain::there() && !own.there()) { std::cout << "no keychain of its own, no test\n"; return 77; }

    ::setenv("LC_ALL", "C", 1);
    ::setenv("TERM", "xterm", 1);
    ::setenv("TZ", "UTC", 1);
    ::unsetenv("COLORTERM");
    ::unsetenv("NO_COLOR");

    const std::string cert = "app_jicama_test.crt", key = "app_jicama_test.key";

    if(!make_cert(cert, key)) { std::cout << "no certificate, no test\n"; return 77; }
    ::setenv("SSL_CERT_FILE", cert.c_str(), 1);

    arguments();

    {
        const httpserver::server web([](const httpserver::request&) {
            const std::string page = "<title>There</title><p>A page of its own";
            return "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nConnection: close\r\nContent-Length: " + std::to_string(page.size()) + "\r\n\r\n" + page;
        });

        imapserver::server s(cert, key);

        std::string quoted;
        for(int i = 0; i < 40; i++) quoted += "<p>quoted line " + std::to_string(i) + " of what somebody said before</p>";

        for(unsigned long i = 0; i < 126; i++)
            s.put("INBOX", { 10 + i, true, "01-Mar-2025 10:00:00 +0000", mail("old@x.example", "old " + std::to_string(i + 1), "\r\nold\r\n") });

        s.put("INBOX", { 500, true, "26-Dec-2026 09:00:00 +0000", mail("Red <red@x.example>", "Red",
            "Content-Type: multipart/related; boundary=R\r\n\r\n--R\r\nContent-Type: text/html\r\n\r\n<p>pictured <img src=\"cid:one\" alt=\"a red square\"> "
            "<img src=\"" + web.url("/spy.png") + "\" alt=\"spy\"></p>\r\n--R\r\nContent-Type: image/png\r\nContent-ID: <one>\r\n"
            "Content-Transfer-Encoding: base64\r\n\r\niVBORw0KGgoAAAANSUhEUgAAAAgAAAAICAIAAABLbSncAAAAEklEQVR4nGP4z8CAFWEXHbQSACj/P8Fu7N9hAAAAAElFTkSuQmCC\r\n--R--\r\n") });
        s.put("INBOX", { 501, false, "27-Dec-2026 09:00:00 +0000", mail("\"Mallory of Your Bank\" <mallory@evil.example>", "Urgent", "\r\nsend money\r\n") });
        s.put("INBOX", { 502, true, "27-Dec-2026 09:30:00 +0000", mail("Bob <bob@x.example>", "Lunch", "\r\nat one?\r\n") });
        s.put("INBOX", { 503, false, "27-Dec-2026 10:00:00 +0000", mail("Ann <ann@x.example>", "Newest",
            "Content-Type: multipart/alternative; boundary=A\r\n\r\n--A\r\nContent-Type: text/plain\r\n\r\nHello in text.\r\n--A\r\nContent-Type: text/html\r\n\r\n"
            "<p>Hello there. <a href=\"" + web.url("/page") + "\">a link</a></p><blockquote>" + quoted + "</blockquote>\r\n--A--\r\n") });
        s.put("Archive &- more", { 1, true, "01-Mar-2026 10:00:00 +0000", mail("a@x.example", "filed away", "\r\nx\r\n") });

        const bool keychain = own.there();
        if(!keychain) std::cout << "(there is no keychain here, so it asks each time)\n";

        signing_in(s, keychain);
        the_list(s, keychain);
        a_mail(s, web, keychain);
        trouble(s, keychain);

        if(keychain) {
            ok("--accounts has whose it is", run({ "--accounts" }).all == s.url() + "\n", run({ "--accounts" }).all);
            ok("--forget has it be gone", run({ "--forget", s.url() }).status == 0 && run({ "--accounts" }).all.empty());
            ok("and only once", run({ "--forget", s.url() }).status == 1);
        }

        std::string changed;

        for(const std::string& c : s.said()) {
            for(const char* const w : { "SELECT", "STORE", "APPEND", "COPY", "MOVE", "EXPUNGE", "DELETE", "CREATE", "CLOSE" }) if(has(c.substr(0, 14), w)) changed = c;
            if(has(c, "BODY[")) changed = c;
        }

        ok("nothing was changed on the server, nor marked as read", changed.empty(), changed);
    }

    std::remove(cert.c_str());
    std::remove(key.c_str());

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << "\n";

    return failures ? 1 : 0;
}

int main() {
    try { return all(); }
    catch(std::exception& e) {
        // The program has ended, and somebody was still typing.
        std::cout << "  FAIL " << e.what() << "\nFAILED\n";
        return 1;
    }
}
