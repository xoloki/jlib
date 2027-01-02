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
#include "smtpserver.hh"
#include "vt.hh"

#include <jlib/sys/keychain.hh>
#include <jlib/sys/sys.hh>

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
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

    bool not_titled(const std::string& s) { return until([&](const tests::vt& v) { return !has(v.row(0), s); }); }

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
    j.keys("c");
    ok("c has what is new", j.row(0, "Just now") && j.row(1, "Newest") && j.titled("3 unread"), j.dump());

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

    j.keys("v");
    ok("v has what it is made of, and the headers", j.titled("Source") && j.shows("Content-Type: ") && j.shows("Subject: Newest"), j.dump());
    j.keys("d");
    ok("where nothing is done to it", j.says("Nothing is done here by d"), j.dump());
    j.keys("/boundary=a\r");
    ok("but words are found", j.says("1 of 1: boundary=a"), j.dump());
    j.keys("v");
    ok("and v is the mail again", j.not_titled("Source") && j.shows("Hello there."), j.dump());
    j.keys("v");
    j.titled("Source");
    j.keys(LEFT);
    ok("as Left is", j.not_titled("Source") && j.shows("Hello there."), j.dump());

    j.keys("/there\r");
    ok("/ finds words in it", j.says("1 of 1: there"), j.dump());

    j.keys("j");
    ok("j has the next one", j.opened("Lunch"), j.dump());
    j.keys("v");
    ok("and v what that is made of", j.titled("Source") && j.shows("Subject: Lunch"), j.dump());
    j.keys("v");
    j.not_titled("Source");
    j.keys("k");
    ok("and k the one before", j.opened("Newest"), j.dump());
    j.keys("J");
    ok("capitals are for nothing", j.says("Nothing is done by J") && j.opened("Newest"), j.dump());
    j.keys("z");
    j.shows("quoted line 9");
    j.keys(DOWN);
    ok("and Down is a line of this one", j.until([](const tests::vt& v) { return !has(v.row(2), "Newest") && has(v.row(2), "==="); }), j.dump());
    j.keys("gz");
    j.keys("v");
    j.titled("Source");
    j.keys("j");
    ok("as j is in its source, which has no next", j.until([](const tests::vt& v) { return has(v.row(2), "To: ") && has(v.row(0), "Source"); }), j.dump());
    j.keys("v");
    j.not_titled("Source");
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

/** For what is done on the server, which is after it is done on the screen. */
static bool soon(const std::function<bool()>& is, double seconds = 5) {
    for(int i = 0; i < int(seconds * 50); i++) {
        if(is()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    return is();
}

/** A folder of its own, where each has a number and a subject that go together. */
static void fill(imapserver::server& s) {
    s.purpose("Bin", "\\Trash");
    s.purpose("Kept", "\\Archive");

    const char* const names[] = { "one", "two", "three", "four", "five", "six" };
    for(unsigned long i = 0; i < 6; i++)
        s.put("Zoo", { 700 + i, i != 1, "2" + std::to_string(i) + "-Dec-2026 10:00:00 +0000", mail(std::string(names[i]) + "@x.example", names[i], "\r\nthis is " + std::string(names[i]) + "\r\n") });
}

static void go_to_zoo(jicama& j, const std::string& first = "six") {
    j.keys("o");
    j.titled("Folders");
    j.keys("G\r");
    j.titled("Zoo");
    j.row(0, first);
}

/** What was moved away is there again, on the server and then here. What it says may be from the time before. */
static void undo(imapserver::server& s, jicama& j) {
    const auto away = [&s] { return s.in("Bin").size() + s.in("Kept").size(); };
    const std::size_t was = away();

    j.keys("U");
    soon([&] { return away() < was; });
    j.says("It is back");
}

static void changes(imapserver::server& s, bool keychain) {
    std::cout << "marking and deleting:\n";

    fill(s);
    const std::size_t all = s.size();

    const auto p = in(s, keychain);
    jicama& j = *p;
    go_to_zoo(j);

    ok("what is there", s.in("Zoo") == "700 701* 702 703 704 705" && j.titled("1 unread"), s.in("Zoo") + "\n" + j.dump());

    // -- Read, or not. It is for a connection that there is no need of to be quick:
    // this is the first change, on one that has just been made.
    s.noop_takes = 4000;
    j.keys("u");
    ok("u marks one as not read, where the server takes its time", j.row(0, "  * six") && j.titled("2 unread") && soon([&] { return s.in("Zoo") == "700 701* 702 703 704 705*"; }, 30), s.in("Zoo") + "\n" + j.dump());
    s.noop_takes = 0;
    j.keys("u");
    ok("and as read", j.row(0, "    six") && soon([&] { return s.in("Zoo") == "700 701* 702 703 704 705"; }), s.in("Zoo"));

    j.keys("GkkkkG" "k\r");
    ok("one that is opened", j.opened("two"), j.dump());
    ok("is read", soon([&] { return s.in("Zoo") == "700 701 702 703 704 705"; }), s.in("Zoo"));
    j.keys("u");
    ok("unless it is marked otherwise in there", j.says("Marked as not read") && soon([&] { return s.in("Zoo") == "700 701* 702 703 704 705"; }), s.in("Zoo"));
    j.keys("t");
    j.says("two@x.example");
    j.keys("t");
    j.says("two@x.example");
    j.keys(LEFT);
    ok("which its plain text does not undo", j.titled("1 unread") && j.row(4, "  * two") && s.in("Zoo") == "700 701* 702 703 704 705", s.in("Zoo") + "\n" + j.dump());

    // -- To the trash, and back
    j.keys("g" "d");
    ok("d takes one off the list, and is on the next", j.row(0, "five") && j.says("U brings it back") && j.until([](const tests::vt& v) { return !v.shows("six"); }), j.dump());
    ok("and it is in the trash", soon([&] { return s.in("Bin") == "5001" && s.in("Zoo") == "700 701* 702 703 704"; }), s.in("Bin") + " | " + s.in("Zoo"));

    j.keys("U");
    ok("U brings it back, to where it was", j.row(0, "six") && j.row(1, "five") && soon([&] { return s.in("Bin").empty() && s.in("Zoo") == "700 701* 702 703 704 5002"; }), s.in("Zoo") + "\n" + j.dump());
    j.keys("g\r");
    ok("where it can be read", j.shows("this is six"), j.dump());

    // The connection has had the trash open, where there may be the same number.
    j.keys("d");
    ok("d in a mail opens the next", j.opened("five") && j.shows("this is five"), j.dump());
    ok("and it is that one that went", soon([&] { return s.in("Bin") == "5003" && s.in("Zoo") == "700 701* 702 703 704"; }), s.in("Bin") + " | " + s.in("Zoo"));
    j.keys("a");
    ok("a archives", j.opened("four") && soon([&] { return s.in("Kept") == "5004" && s.in("Zoo") == "700 701* 702 703"; }), s.in("Kept") + " | " + s.in("Zoo"));
    undo(s, j);
    j.keys("U");
    ok("U twice brings back both", soon([&] { return s.in("Bin").empty() && s.in("Kept").empty(); }) && j.opened("four"), s.in("Zoo") + "\n" + j.dump());
    j.keys(LEFT);
    ok("each where it was", j.row(0, "six") && j.row(1, "five") && j.row(2, "four") && j.titled("1 unread"), j.dump());
    j.keys("U");
    ok("and there is no more to bring back", j.says("There is nothing to bring back"), j.dump());

    j.keys("g\r");
    j.opened("six");
    j.keys("t" + std::string(LEFT));
    ok("Left is the list, also when something is on its way", j.titled("1 unread") && !j.until([](const tests::vt& v) { return has(v.row(3), "==="); }, 1), j.dump());

    j.keys("G" "d");
    ok("the last of the list goes too, and the one before it is chosen", j.says("two@x.example") || j.says("U brings it back"), j.dump());
    ok("and is gone", soon([&] { return s.in("Bin") == "5007"; }), s.in("Bin"));
    undo(s, j);

    // -- As fast as somebody can press it
    j.keys("g");
    j.keys("ddd");
    ok("three at once are three", soon([&] { return s.size() == all && s.in("Bin").size() == 14; }) && j.row(0, "three") && j.row(1, "two") && j.row(2, "one"), s.in("Bin") + " | " + s.in("Zoo") + "\n" + j.dump());
    j.keys("c");
    ok("and are not there when it is fetched again", j.until([](const tests::vt& v) { return has(v.row(0), "1 unread") && has(v.row(23), "1 of 3"); }) && j.row(0, "three"), j.dump());

    // -- What does not work
    s.when("UID MOVE", "NO");
    j.keys("g" "d");
    ok("one that the server refuses is on the list again, and it says why", j.says("Not deleted: ") && j.says("not today") && j.row(0, "three"), j.dump());
    ok("with the next one still chosen, for whoever has gone on", j.says("2 of 3"), j.dump());
    s.when("UID STORE", "NO");
    j.keys("gu");
    ok("and is marked as it was", j.says("Not marked: ") && j.says("not today") && j.row(0, "    three") && j.titled("1 unread"), j.dump());

    s.when("UID MOVE", "HANG UP");
    const std::string before = s.in("Zoo");
    j.keys("d");
    ok("one that nobody knows of is not tried twice", j.says("Not deleted: the server hung up") && j.row(0, "three") && s.in("Zoo") == before, j.dump());
    j.keys("gd");
    ok("but the next is done, on another connection", soon([&] { return s.in("Zoo") != before; }) && j.row(0, "two"), s.in("Zoo") + "\n" + j.dump());
    undo(s, j);

    // -- The server is not where it was, or not who
    // With the folder open already, or it would be the opening that finds out.
    const std::string then = s.in("Zoo");
    j.keys("gu");
    soon([&] { return s.in("Zoo") != then; });
    j.keys("u");
    soon([&] { return s.in("Zoo") == then; });

    s.hang_up = true;               // at whatever comes next, and that is not to be the move
    j.keys("gd");
    ok("a server that has hung up in the meantime is called again first", soon([&] { return s.in("Zoo") != then; }) && s.size() == all, s.in("Zoo") + "\n" + j.dump());
    undo(s, j);

    const std::string as_it_is = s.in("Zoo");
    s.validity = 9;
    s.when("NOOP", "HANG UP");
    j.keys("gd");
    ok("a folder that was made again has other mails by these numbers, and none is moved",
       j.says("Not deleted: this folder is not what it was") && s.in("Zoo") == as_it_is && s.in("Bin").find("5") == 0, s.in("Zoo") + "\n" + j.dump());
    j.keys("c");
    j.until([](const tests::vt& v) { return !has(v.row(23), "Not deleted"); });

    // -- To bring one back is to open the trash, on the connection that the next one goes by
    j.keys("o");
    j.titled("Folders");
    j.until([](const tests::vt& v) { return v.shows("INBOX"); });
    j.keys("gjj\r");
    j.titled("INBOX");
    j.row(0, "Just now");
    const std::string inbox = s.in("INBOX");
    j.keys("gd");
    j.row(0, "Newest");
    undo(s, j);
    j.keys("gjd");
    ok("after one was brought back the next goes from where it is, and not out of the trash",
       j.says("U brings it back") && soon([&] { return s.in("INBOX").find("503") == std::string::npos; }) && !j.until([](const tests::vt& v) { return has(v.row(23), "Not deleted"); }, 1),
       inbox + " | " + s.in("INBOX") + "\n" + j.dump());
    undo(s, j);
    go_to_zoo(j, "three");

    // -- While something else is waited for
    s.when("UID MOVE", "WAIT");
    j.keys("g" "d");
    j.keys("/this is\r");
    j.titled("found");
    ok("one on its way out is not found by a search", !j.screen().shows("three@x.example") && j.row(0, "two"), j.dump());
    j.keys(ESCAPE);
    j.keys(LEFT);
    j.titled("unread");
    j.keys("c");
    ok("nor on the list, fetched before it has gone", j.until([](const tests::vt& v) { return has(v.row(2), "two") && has(v.row(23), "of 2"); }), j.dump());
    s.when("", "");
    ok("and nothing that is pressed stops it", soon([&] { return s.in("Zoo").find("702") == std::string::npos && s.size() == all; }), s.in("Zoo"));

    // -- Leaving
    s.when("UID MOVE", "WAIT");
    j.keys("g" "d" "q");
    ok("q waits for it, and says so", j.says("Finishing: Moving it to the trash"), j.dump());
    s.when("", "");
    ok("and leaves when it is done", j.ended() == 0);
    ok("which it is", s.in("Zoo").find("701") == std::string::npos && s.size() == all, s.in("Zoo"));
}

static std::string slurp(const std::string& name) {
    std::ifstream in(name, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), {});
}

/**
 * An editor: it keeps what it was given, where that was and who could read it,
 * and has something else be there instead.
 */
class editor {
public:
    editor() {
        const std::string here = std::filesystem::current_path().string() + "/app_jicama_test";
        m_script = here + ".editor";
        m_given = here + ".given";
        m_next = here + ".next";
        m_where = here + ".where";

        std::ofstream(m_script) << "cp \"$1\" '" << m_given << "'; ls -ld \"$1\" \"$(dirname \"$1\")\" > '" << m_where << "'; echo \"$1\" >> '" << m_where << "'\n"
            "touch \"$1~\"\n[ -f '" << m_next << "' ] && cp '" << m_next << "' \"$1\" && rm '" << m_next << "'\n[ -f '" << m_next << ".fail' ] && rm '" << m_next << ".fail' && exit 3\nexit 0\n";
        ::setenv("EDITOR", ("/bin/sh " + m_script).c_str(), 1);
    }

    ~editor() {
        for(const std::string& f : { m_script, m_given, m_next, m_where }) std::remove(f.c_str());
        ::setenv("EDITOR", "/usr/bin/false", 1);
    }

    void writes(const std::string& s) { std::remove(m_given.c_str()); std::ofstream(m_next, std::ios::binary) << s; }
    void leaves_it() { std::remove(m_given.c_str()); std::remove(m_next.c_str()); }
    void fails() { leaves_it(); std::ofstream(m_next + ".fail") << "x"; }

    std::string given() const { return slurp(m_given); }
    std::string where() const { return slurp(m_where); }

private:
    std::string m_script, m_given, m_next, m_where;
};

static void writing(imapserver::server& s, const std::string& cert, const std::string& key) {
    std::cout << "writing:\n";

    smtpserver::server out(smtpserver::server::encryption::from_the_start, cert, key);
    out.user = "joe";
    out.password = s.password;

    s.can(" MOVE UIDPLUS SPECIAL-USE");
    s.purpose("Bin", "\\Trash");
    s.purpose("Outbox", "\\Sent");
    s.put("Outbox", { 1, true, "01-Dec-2026 10:00:00 +0000", mail("Joe Bloggs <joe@example.com>", "before", "\r\nx\r\n") });
    s.put("INBOX", { 950, false, "28-Dec-2026 11:00:00 +0000", "From: Ann <ann@x.example>\r\nTo: joe@example.com, bob@x.example\r\nSubject: Lunch\r\nMessage-ID: <950@x.example>\r\n\r\nAt one?\r\n" });

    editor e;
    const std::string account = s.url() + "?send=localhost:" + std::to_string(out.port()) + "&from=joe@example.com";
    const auto start = [&](const std::string& who) {
        auto p = std::make_unique<jicama>(std::vector<std::string>{ "--ask", who });
        p->shows("password for");
        p->keys(s.password + "\r");
        p->row(0, "Lunch");
        return p;
    };

    {
        const auto p = start(s.url());
        p->keys("m");
        ok("an account that does not say how to send says what it wants", p->says("wants ?send=SERVER&from=ADDRESS at its end"), p->dump());
        p->keys("q");
        ok("and there is nothing to lose", p->ended() == 0);
    }

    const auto p = start(account);
    jicama& j = *p;

    // -- An answer
    e.leaves_it();
    j.keys("r");
    ok("one that is left as it was is not sent", j.says("Nothing was written") && j.titled("INBOX"), j.dump());
    ok("the editor has who it is to and what that said", e.given().find("From: Joe Bloggs <joe@example.com>\nTo: Ann <ann@x.example>\nCc: \nSubject: Re: Lunch\n\n\nOn 28 Dec 2026 at 11:00, ") == 0 &&
       has(e.given(), "Ann wrote:\n> At one?\n"), e.given());

    const std::string where = e.where();
    const std::string file = where.substr(where.rfind('\n', where.size() - 2) + 1, where.size() - where.rfind('\n', where.size() - 2) - 2);
    ok("in a file that nobody else can read", has(where, "-rw-------") && has(where, "drwx------"), where);
    ok("which is gone after, with what the editor left there", !std::filesystem::exists(file) && !std::filesystem::exists(std::filesystem::path(file).parent_path()), file);

    e.writes("From: Joe Bloggs <joe@example.com>\nTo: Ann <ann@x.example>\nBcc: eve@x.example\nSubject: Re: Lunch\n\nAt two.\n\n> At one?\n");
    j.keys("r");
    ok("what was written is shown, and every address", j.titled("Not sent yet") && j.shows("To: ann@x.example   (Ann)") && j.shows("Bcc: eve@x.example") && j.shows("At two.") &&
       j.says("y sends it to these 2 addresses"), j.dump());
    ok("and nothing is sent by that", out.mails().empty());

    j.keys("q");
    ok("q does not lose it", j.says("There is a mail to ann@x.example that is not sent"), j.dump());
    j.keys(LEFT);
    ok("Left puts it aside", j.titled("INBOX") && j.says("r on that mail goes on with it"), j.dump());
    j.keys("j");
    j.keys("qj");
    ok("where q still knows of it", j.titled("INBOX"), j.dump());

    e.leaves_it();
    j.keys("gr");
    ok("and r goes on with it", j.titled("Not sent yet") && has(e.given(), "At two.\n") && j.shows("At two."), e.given() + j.dump());
    e.writes("From: joe@example.com\nTo: ann\nSubject: Re: Lunch\n\nAt two.\n");
    j.keys("e");
    ok("e has it again, and what is wrong is said", j.shows("This is not a list of addresses") && j.says("It cannot be sent like this"), j.dump());
    j.keys("y");
    ok("nor is it sent then", j.says("It cannot be sent like this") && out.mails().empty());

    // Or it would go to those that are right, and nobody would know of the other.
    e.writes("From: joe@example.com\nTo: ann@x.example\nCc: bob\nSubject: Re: Lunch\n\nAt two.\n");
    j.keys("e");
    j.shows("list of addresses, with a comma between each: bob");
    j.keys("y");
    ok("not to one either, if there is something wrong with another", !soon([&] { return !out.mails().empty(); }, 1.5) && j.titled("Not sent yet"), j.dump());
    e.fails();
    j.keys("e");
    ok("an editor that fails changes nothing", j.says("ended with 3") && j.titled("Not sent yet"), j.dump());

    e.writes("From: Joe Bloggs <joe@example.com>\nTo: Ann <ann@x.example>\nBcc: eve@x.example\nSubject: Re: Lunch\n\nAt two, sch\xc3\xb6n.\n");
    j.keys("e");
    j.says("y sends it");
    j.keys("y");
    ok("y sends it", j.says("Sent to ann@x.example and 1 more") && j.titled("INBOX") && out.mails().size() == 1, j.dump());
    if(out.mails().empty()) return;

    const smtpserver::delivered m = out.mails()[0];
    ok("to both, from whom it says", m.from == "joe@example.com" && m.to == std::vector<std::string>({ "ann@x.example", "eve@x.example" }));
    ok("as an answer to that mail, and who is in Bcc is not in it", has(m.mail, "In-Reply-To: <950@x.example>") && has(m.mail, "References: <950@x.example>") && !has(m.mail, "eve@") && has(m.mail, "At two, sch=C3=B6n."), m.mail);
    ok("a copy is with what was sent, and has that", soon([&] { return s.in("Outbox") != "1"; }) && has(s.one("Outbox", 0).raw, "Bcc: eve@x.example") && s.one("Outbox", 0).seen && has(s.one("Outbox", 0).raw, "In-Reply-To"), s.in("Outbox"));
    ok("and the one that it answers is marked", soon([&] { return s.one("INBOX", 950).answered; }));

    // -- To everybody, out of a mail
    e.writes("From: joe@example.com\nTo: ann@x.example\nCc: bob@x.example\nSubject: x\n\nto all\n");
    j.keys("g\r");
    j.opened("Lunch");
    j.keys("R");
    ok("R is for everybody, and not oneself", j.titled("Not sent yet") && has(e.given(), "To: Ann <ann@x.example>\nCc: bob@x.example\n"), e.given());

    // -- What does not work
    out.to("RCPT TO:<bob@", "550 no such person");
    j.keys("y");
    ok("one that is refused is said to be, and sent to nobody", j.says("Not sent: ") && j.says("550") && out.mails().size() == 1 && j.opened("Lunch"), j.dump());
    out.as_usual();
    e.leaves_it();
    j.keys("R");
    ok("and is not lost, and says at its top what came of it", j.titled("Not sent yet") && has(e.given(), "to all") && j.shows("Not sent: nobody has it, since <bob@x.example> was refused: 550 no such person."), e.given() + j.dump());

    out.to("(mail)", "");
    j.keys("y");
    ok("where nobody can know, that is what is said", j.says("It may have been sent"), j.dump());
    out.as_usual();

    e.leaves_it();
    j.keys("R");
    j.titled("Not sent yet");
    const std::size_t before = out.mails().size();
    j.keys("yq");
    ok("q right after y waits until it is sent", j.ended(10) == 0 && out.mails().size() == before + 1 && soon([&] { return has(s.one("Outbox", 0).raw, "to all"); }), std::to_string(out.mails().size()));

    // -- A new one, with a file
    {
        const auto q = start(account);
        std::ofstream("app_jicama_test.txt") << "in a file";
        e.writes("From: joe@example.com\nTo: ann@x.example\nSubject: new\nAttach: " + std::filesystem::current_path().string() + "/app_jicama_test.txt\n\nsee this\n");
        q->keys("m");
        ok("m is a new one", q->shows("Attached: app_jicama_test.txt, 9 bytes") && has(e.given(), "From: Joe Bloggs <joe@example.com>\nTo: \nCc: \nSubject: \n"), e.given() + q->dump());
        const std::size_t n = out.mails().size();
        q->keys("y");
        ok("with what goes with it", q->says("Sent to ann@x.example") && out.mails().size() == n + 1 && has(out.mails().back().mail, "filename=\"app_jicama_test.txt\"") && has(out.mails().back().mail, "aW4gYSBmaWxl") &&
           !has(out.mails().back().mail, "In-Reply-To"), q->dump());
        std::remove("app_jicama_test.txt");

        e.writes("From: joe@example.com\nTo: ann@x.example\nSubject: never\n\nx\n");
        q->keys("m");
        q->titled("Not sent yet");
        q->keys("q");
        q->says("q again leaves without it");
        q->keys("q");
        ok("q twice leaves without it", q->ended() == 0 && out.mails().size() == n + 1);
    }

    bool clear = false;
    for(const std::string& l : out.said()) clear = clear || has(l, "clear: ");
    ok("and none of it went in the clear", !clear);
}

static void from_whom(imapserver::server& s) {
    std::cout << "whom it is from:\n";

    const std::string found = "Authentication-Results: mx.x.example; ";
    s.put("INBOX", { 957, true, "28-Dec-2026 11:27:00 +0000", found + "dmarc=fail header.from=bank.example\r\n" + mail("The Bank <info@bank.example>", "Forged", "\r\nsend money\r\n") });
    s.put("INBOX", { 956, true, "28-Dec-2026 11:26:00 +0000", found + "dmarc=pass header.from=bank.example\r\n" + mail("The Bank <info@bank.example>", "Genuine", "\r\nhello\r\n") });

    jicama j({ "--ask", s.url() + "?checks=mx.x.example" });
    j.shows("password for");
    j.keys(s.password + "\r");
    j.keys("/from bank\r");
    j.row(0, "Forged");
    j.keys("g\r");
    ok("one that is not from there says so, above all that it says itself", j.until([](const tests::vt& v) { return has(v.row(2), "says that this is not from bank.example"); }), j.dump());
    ok("and where that cannot be scrolled away", j.says("info@bank.example   localhost says that it is not from there"), j.dump());
    j.keys("t");
    ok("as text too", j.until([](const tests::vt& v) { return has(v.row(2), "says that this is not from bank.example"); }), j.dump());
    j.keys("j");
    ok("one that is says nothing", j.opened("Genuine") && j.says("info@bank.example") && !j.screen().shows("localhost says"), j.dump());
    j.keys("q");
    j.ended();
}

static void saving(imapserver::server& s) {
    std::cout << "saving what came with one:\n";

    // The home that own_keychain made, and that goes when it does. In any other
    // this does nothing, and nothing is deleted here in any case.
    const char* const h = std::getenv("HOME");
    const std::string home = h ? h : "";
    const bool ours = has(home, "/tmp/jlib-keychain-");
    ok("in a home that is only for this", ours, home);
    if(!ours) return;

    const std::filesystem::path there = std::filesystem::path(home) / "Downloads";

    s.put("INBOX", { 960, true, "28-Dec-2026 11:30:00 +0000", mail("Ann <ann@x.example>", "Files", "Content-Type: multipart/mixed; boundary=M\r\n\r\n--M\r\n\r\nhere they are\r\n"
        "--M\r\nContent-Type: application/pdf; name=\"../../.evil.pdf\"\r\nContent-Transfer-Encoding: base64\r\n\r\nYQBi\r\n"
        "--M\r\nContent-Type: application/zip; name=\"b.zip\"\r\nContent-Transfer-Encoding: base64\r\n\r\nUEs=\r\n--M--\r\n") });
    s.put("INBOX", { 959, true, "28-Dec-2026 11:29:00 +0000", mail("Ann <ann@x.example>", "None", "\r\nx\r\n") });

    jicama j({ "--ask", s.url() });
    j.shows("password for");
    j.keys(s.password + "\r");
    j.row(0, "Files");
    j.keys("g\r");
    ok("they are listed", j.opened("Files") && j.shows("evil.pdf, application/pdf, 3 bytes") && j.shows("b.zip"), j.dump());

    j.keys("s");
    ok("of two, one has to be chosen", j.says("Tab goes to one of the 2") && !std::filesystem::exists(there), j.dump());
    j.keys("\t");
    ok("Tab does that", j.says("s saves it in ~/Downloads"), j.dump());
    j.keys("s");
    ok("and s saves it, by a name that is only a name", j.says("Saved as ~/Downloads/evil.pdf") && slurp((there / "evil.pdf").string()) == std::string("a\0b", 3), j.dump());
    j.keys("s");
    ok("again is another, and the first is as it was", j.says("Saved as ~/Downloads/evil (2).pdf") && slurp((there / "evil.pdf").string()).size() == 3, j.dump());
    j.keys("S");
    ok("S saves them all", j.says("Saved all 2 in ~/Downloads") && slurp((there / "b.zip").string()) == "PK" && std::filesystem::exists(there / "evil (3).pdf"), j.dump());

    std::size_t n = 0;
    std::error_code e;
    for(const auto& f : std::filesystem::directory_iterator(there, e)) { n++; (void)f; }
    ok("and there is nothing else", n == 4, std::to_string(n));

    j.keys("j");
    j.opened("None");
    j.keys("s");
    ok("where there is nothing it says so", j.says("Nothing came with this mail"), j.dump());
    j.keys("q");
    ok("q leaves", j.ended() == 0);
}

/** Servers that can do less, and folders with other names. */
static void servers(imapserver::server& s, bool keychain) {
    std::cout << "other servers:\n";

    const std::size_t all = s.size();
    s.put("Zoo", { 800, true, "20-Dec-2026 10:00:00 +0000", mail("a@x.example", "eighty", "\r\nx\r\n") });
    s.put("Zoo", { 801, true, "21-Dec-2026 10:00:00 +0000", mail("b@x.example", "ninety", "\r\nx\r\n") });

    const auto pile = [&](const std::string& with) {
        s.can(with);
        auto p = in(s, keychain);
        p->keys("o");
        p->titled("Folders");
        p->keys("G\r");
        p->titled("Zoo");
        p->row(0, "ninety");
        return p;
    };

    {
        const auto j = pile(" UIDPLUS SPECIAL-USE");
        j->keys("d");
        ok("without MOVE it is a copy, and that one taken away", soon([&] { return s.in("Zoo").find("801") == std::string::npos; }) && s.size() == all + 2, s.in("Zoo"));
        j->keys("U");
        ok("which U can bring back", j->row(0, "ninety") && j->says("It is back"), j->dump());
        j->keys("q");
        j->ended();
    }
    {
        const std::string was = s.in("Zoo"), bin = s.in("Bin");
        const auto j = pile(" SPECIAL-USE");
        j->keys("d");
        ok("where only all can be taken away, none is", j->says("cannot move one mail and no other") && j->row(0, "ninety") && s.in("Zoo") == was && s.in("Bin") == bin, s.in("Zoo") + "\n" + j->dump());
        j->keys("q");
        j->ended();
    }
    {
        // It says what folders are for, and of none that it is the trash.
        s.purpose("Bin", "\\Sent");
        s.purpose("Trash", "\\Junk");
        const std::string was = s.in("Zoo");
        const auto j = pile(" MOVE UIDPLUS SPECIAL-USE");
        j->keys("d");
        ok("no folder is taken for the trash by its name, if the server says what they are for",
           j->says("does not say which folder is for the trash") && s.in("Zoo") == was && s.in("Trash").empty(), j->dump());
        j->keys("q");
        j->ended();
    }
    {
        const auto j = pile(" MOVE UIDPLUS");
        j->keys("d");
        ok("and if it does not say, the usual one is", soon([&] { return !s.in("Trash").empty(); }), s.in("Trash"));
        j->keys("o");
        j->titled("Folders");
        j->keys("Gk\r");
        j->titled("Trash");
        j->row(0, "ninety");
        j->keys("d");
        ok("what is in the trash stays there", j->says("jicama erases nothing") && j->row(0, "ninety") && !s.in("Trash").empty(), j->dump());
        j->keys("q");
        j->ended();
    }

    ok("in all of this no mail was lost, and there is none twice", s.size() == all + 2, std::to_string(s.size()));

    {
        // Somebody has a telephone as well.
        s.put("Zoo", { 900, true, "28-Dec-2026 10:00:00 +0000", mail("c@x.example", "ninety", "\r\nx\r\n") });
        const auto j = pile(" MOVE UIDPLUS SPECIAL-USE");
        s.purpose("Bin", "\\Trash");
        s.take("Zoo", 900);
        const std::string bin = s.in("Bin");
        j->keys("gd");
        ok("one that another program has moved in the meantime is not said to have gone", j->says("Not deleted: it is not here any more") && s.in("Bin") == bin, j->dump());
        j->keys("q");
        j->ended();
    }
}

static void trouble(imapserver::server& s, bool keychain) {
    std::cout << "when it goes wrong:\n";

    const auto p = in(s, keychain);
    jicama& j = *p;
    j.row(0, "Just now");

    const int before = s.connections;
    s.hang_up = true;
    j.keys(ENTER);
    ok("a server that has hung up is called again", j.opened("Just now") && s.connections > before, j.dump());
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
    j.keys("c");
    j.titled("unread");
    j.until([](const tests::vt& v) { return !has(v.row(23), "is not what it was"); });
    j.keys(ENTER);
    // By its title: there is a "hi" in "Fetching" as well.
    ok("until the list is fetched again", j.opened("Just now"), j.dump());
    j.keys(LEFT);

    // What a machine that was asleep has: a connection that looks as it did, and
    // nobody there who says anything, not even that it is over.
    j.titled("unread");
    s.fall_silent();
    ::sleep(12);
    const int there = s.connections;
    const auto woken = std::chrono::steady_clock::now();
    const auto since = [&woken] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - woken).count(); };
    j.keys(ENTER);
    ok("one that has gone without a word is known to have in a moment", j.until([](const tests::vt& v) { return has(v.row(3), "===") && has(v.row(2), "Just now"); }, 150) && s.connections > there && since() < 20,
       std::to_string(since()) + " s\n" + j.dump());
    j.keys(LEFT);

    s.stall = true;
    j.keys(ENTER);
    j.says("Fetching it... ");
    j.keys("q");
    ok("q leaves in the middle of it", j.ended() == 0);
    s.stall = false;
}

/** And there is nobody to say goodbye to. */
static void leaving_nobody(imapserver::server& s, bool keychain) {
    const auto p = in(s, keychain);
    jicama& j = *p;
    j.row(0, "Just now");

    s.fall_silent();
    const auto from = std::chrono::steady_clock::now();
    j.keys("q");
    const bool left = j.ended(150) == 0;
    const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();
    ok("q does not wait for a server that says nothing to it", left && took < 15, std::to_string(took));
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
        leaving_nobody(s, keychain);
        changes(s, keychain);
        servers(s, keychain);
        writing(s, cert, key);
        from_whom(s);
        saving(s);

        if(keychain) {
            ok("--accounts has whose it is", run({ "--accounts" }).all == s.url() + "\n", run({ "--accounts" }).all);
            ok("--forget has it be gone", run({ "--forget", s.url() }).status == 0 && run({ "--accounts" }).all.empty());
            ok("and only once", run({ "--forget", s.url() }).status == 1);
        }

        std::string wrong;

        for(const std::string& c : s.said()) {
            // What erases more than the one mail that it names, or a folder.
            for(const char* const w : { "EXPUNGE", "CLOSE", "DELETE", "RENAME", "CREATE" }) if(c.compare(0, std::strlen(w), w) == 0) wrong = c;
            if(has(c, "STORE") && !has(c, ".SILENT (\\Seen)") && !has(c, "+FLAGS.SILENT (\\Deleted)") && !has(c, "+FLAGS.SILENT (\\Answered)")) wrong = c;
            if(has(c, "BODY[")) wrong = c;
        }

        ok("nothing was ever sent that erases more than it names, or marks what is only fetched", wrong.empty(), wrong);
    }

    std::remove(cert.c_str());
    std::remove(key.c_str());

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << "\n";

    return failures ? 1 : 0;
}

int main() {
    // An editor that one test had is not for another.
    ::setenv("EDITOR", "/usr/bin/false", 1);

    try { return all(); }
    catch(std::exception& e) {
        // The program has ended, and somebody was still typing.
        std::cout << "  FAIL " << e.what() << "\nFAILED\n";
        return 1;
    }
}
