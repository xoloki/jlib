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

// jynx, steered: the real program on a terminal of our own, on a site in this
// process (#398).
//
// What is asserted is what is on the screen, by vt.hh, and not what was sent.
// It is run in the C locale, where what it draws is ASCII and a byte is a cell,
// which is all vt.hh knows.

#include "confined.hh"
#include "certificate.hh"
#include "httpserver.hh"
#include "keychain.hh"
#include "pty.hh"
#include "vt.hh"

#include <jlib/sys/keychain.hh>
#include <jlib/sys/sys.hh>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace tests = jlib::tests;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!good && !detail.empty()) std::cout << ":\n" << detail;
    std::cout << "\n";
}

static const char* const TAB = "\t";
static const char* const ENTER = "\r";
static const char* const BACK = "\x1bOD";
static const char* const FORWARD = "\x1bOC";
static const char* const ESCAPE = "\x1b";

/** The program and its screen. */
class jynx {
public:
    explicit jynx(std::vector<std::string> args, int rows = 24, int cols = 100)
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
    bool hides(const std::string& s) { return until([&](const tests::vt& v) { return !v.shows(s); }); }

    /** On the bottom line. */
    bool says(const std::string& s) {
        return until([&](const tests::vt& v) { return v.row(m_rows - 1).find(s) != std::string::npos; });
    }

    /** At the top of the page, under the title and the rule. */
    bool starts(const std::string& s, int column = 1) {
        return until([&](const tests::vt& v) {
            return v.row(2).size() >= std::size_t(column) && v.row(2).compare(std::size_t(column), std::string::npos, s) == 0;
        });
    }

    void keys(const std::string& k) { m_pty.send(k); }

    void click(int row, int column) {
        keys("\x1b[<0;" + std::to_string(column + 1) + ";" + std::to_string(row + 1) + "M"
             "\x1b[<0;" + std::to_string(column + 1) + ";" + std::to_string(row + 1) + "m");
    }

    std::string dump() { return screen().dump(); }

    bool resize(int rows, int cols) {
        // vt.hh is of one size, so what came before is not for the new one.
        m_rows = rows;
        m_cols = cols;
        return m_pty.resize((unsigned short)rows, (unsigned short)cols);
    }

    /** An exit status, or -1. */
    int ended(double seconds = 5) {
        const int s = m_pty.wait_for_exit(seconds);
        return s >= 0 && WIFEXITED(s) ? WEXITSTATUS(s) : -1;
    }

    tests::pty& terminal() { return m_pty; }

    /** What it is started by, if not by itself. */
    static inline std::vector<std::string> before;

private:
    static std::vector<std::string> with(std::vector<std::string> args) {
        const char* const e = std::getenv("JYNX");
        args.insert(args.begin(), e ? e : "../jlib/apps/jynx");
        args.insert(args.begin(), before.begin(), before.end());
        return args;
    }

    int m_rows, m_cols;
    tests::pty m_pty;
};

static std::string paragraphs(const std::string& name, int n) {
    std::string out;
    for(int i = 1; i <= n; i++) out += "<p id=" + name + std::to_string(i) + ">" + name + " " + std::to_string(i);
    return out;
}

static std::string slurp(const std::string& name) {
    const char* const src = std::getenv("srcdir");
    std::ifstream in(std::string(src ? src : "../../tests") + "/" + name, std::ios::binary);

    return { std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>() };
}

static std::atomic<bool> g_go{false};
static std::atomic<int> g_changes{0};

static std::string site(const httpserver::request& r) {
    const std::size_t a = r.head.find(' ') + 1;
    const std::string path = r.head.substr(a, r.head.find(' ', a) - a);

    const auto page = [](const std::string& s, int status = 200) {
        return httpserver::reply(status, "Whatever", "<!DOCTYPE html>" + s, "Content-Type: text/html\r\n");
    };

    if(path == "/")
        return page("<title>The front</title><nav><p><a href=/m1>menu one</a><p>menu two<p>menu three</nav>"
                    "<main><h1>Front</h1><p>Go to <a href=/long>the long one</a> or <a href=/no>the other</a>."
                    "<p><a href=/gone>gone</a> <a href=file:///etc/passwd>passwd</a> <a href=mailto:a@b.c>mail</a>"
                    " <a href=/slow>slow</a></main>");

    if(path == "/long")
        return page("<title>The long one</title><h1>Long</h1><p><a href='#b9'>to b 9</a>" + paragraphs("a", 40) +
                    "<h2>Second</h2>" + paragraphs("b", 40) + "<h2>Third</h2>" + paragraphs("c", 40));

    if(path == "/shop")
        return page("<title>Shop</title><header><p>a<p>b<p>c<form action=/find><input type=search name=q><input name=near value=here><select name=in><option value=all>"
                    "Everything<option value=b>Books<option value=t>Tapes</select></form></header><h1>Shop</h1>"
                    "<form action=/find><p><input name=q placeholder=what></form>"
                    "<form action=/enter method=post><p><input name=who placeholder=Name> <input type=password name=word placeholder=Word>"
                    "<p><input type=checkbox name=stay> stay <select name=as><option value=1>Reader<option value=2>Writer<option value=3>Warden</select>"
                    " <button name=go value=in>Enter</button></form>"
                    "<p><button type=button>Script</button> <input type=file>");

    if(path.compare(0, 6, "/find?") == 0) return page("<title>Found</title><p>asked " + path);

    if(path == "/secret") {
        if(r.head.find("Cookie: in=yes") != std::string::npos) return page("<title>Secret</title><p>for members <a href=/secret?2>more</a>");
        return page("<title>Who is it</title><form action=/door method=post><input type=password name=p></form>");
    }

    if(path == "/door")
        return httpserver::reply(303, "In", "", r.body == "p=melange" ? "Location: /secret\r\nSet-Cookie: in=yes; Path=/; HttpOnly; SameSite=Strict\r\n"
                                 : "Location: /secret\r\n");

    if(path == "/seen") return page("<title>Seen</title><p>Here is <img src=/a.jpg alt=one> and <img src=/bad.jpg alt=two> and <a href=/long>"
                                    "<img src=http://localhost:1/c.png alt=three></a>.<p>after");
    if(path == "/a.jpg") return httpserver::reply(200, "OK", slurp("image/jpeg/444.jpg"), "Content-Type: image/jpeg\r\n");
    if(path == "/bad.jpg") return httpserver::reply(200, "OK", "GIF89a", "Content-Type: image/gif\r\n");

    if(path == "/enter") return page("<title>In</title><p>got " + r.body);

    if(path == "/no") return page("<title>Just a moment...</title><p>prove your humanity", 403);

    if(path == "/styled" || path == "/styled2") return page("<title>Styled</title><link rel=stylesheet href=/s.css><p>text <a href=/styled2>next</a>");
    if(path == "/s.css") return httpserver::reply(200, "OK", "p { color: red }", "Content-Type: text/css\r\n");

    if(path == "/changes") return page("<p>number " + std::to_string(++g_changes));

    if(path == "/slow") {
        for(int i = 0; i < 600 && !g_go; i++) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        return page("<title>Slow</title><p>it came");
    }

    return page("<title>Not there</title><p>no such page", 404);
}

// ---------------------------------------------------------------------------

static void reading(const httpserver::server& s) {
    std::cout << "\nreading:\n";

    jynx j({ s.url() });

    ok("a page, its title on top and where it is at the bottom",
       j.shows("Go to the long one or the other.") && j.screen().row(0) == " The front" && j.says(s.url()), j.dump());
    ok("its menu is a row", j.shows("+ Menu (1 link)") && !j.screen().shows("menu two"), j.dump());

    j.keys(TAB);
    j.keys(ENTER);
    ok("until it is opened", j.shows("menu two") && j.shows("- Menu"), j.dump());
    j.keys(ENTER);
    ok("and closed", j.hides("menu two"), j.dump());

    j.keys(TAB);
    ok("the next is a link, and says where it goes", j.says(s.url("/long")), j.dump());
    j.keys(ENTER);
    ok("and is followed", j.shows("The long one") && j.shows("a 5"), j.dump());

    j.keys(" ");
    ok("a screen on", j.until([](const tests::vt& v) { return v.row(3) == " a 8"; }), j.dump());

    j.keys("G");
    ok("the end", j.shows("c 40") && j.says("end"), j.dump());

    j.keys("g\t\r");
    ok("a link to a part of the page goes there, and asks nobody", j.starts("b 9"), j.dump());

    j.keys(BACK);
    ok("and back from it", j.starts("Long"), j.dump());

    j.keys("j ");
    ok("somewhere", j.starts("a 8"), j.dump());

    j.keys(BACK);
    ok("back", j.shows("The front") && j.shows("Go to the long one"), j.dump());
    j.keys(FORWARD);
    ok("and forward, to where somebody was", j.starts("a 8"), j.dump());

    std::size_t asked = 0;
    for(const httpserver::request& r : s.requests()) asked += r.head.find("GET /long ") == 0;
    ok("all with one request", asked == 1, std::to_string(asked));

    j.keys(BACK);
    j.shows("The front");
    j.keys(BACK);
    ok("not to before the first", j.says("nowhere to go back"), j.dump());

    j.keys("q");
    ok("and that is that", j.ended() == 0);
    ok("with the terminal as it was", j.terminal().seen().find("\x1b[?1049l") != std::string::npos);
}

static void what_goes_wrong(const httpserver::server& s) {
    std::cout << "\nwhat goes wrong:\n";

    jynx j({ s.url() });

    j.shows("Go to the long one");
    j.keys("\t\t\t\r");
    ok("a refusal is said to be one", j.shows("127.0.0.1") && j.shows("a bot check, 403") && !j.screen().shows("humanity"), j.dump());
    j.keys("a");
    ok("and shown if it is wanted", j.shows("prove your humanity"), j.dump());

    j.keys(BACK);
    j.shows("Go to the long one");
    j.keys("\t\r");
    ok("a page about there not being one", j.shows("no such page") && j.says("answered 404"), j.dump());

    j.keys(BACK);
    j.shows("Go to the long one");
    j.keys("\t\r");
    ok("a page may not lead to a file of ours", j.says("a file on this machine") && j.shows("The front"), j.dump());
    j.keys("\t\r");
    ok("or to what is not a page", j.says("mailto:a@b.c is not something"), j.dump());

    j.keys("ohttp://127.0.0.1:1/\r");
    ok("nobody there leaves what is there", j.says("error connecting") && j.shows("The front"), j.dump());

    j.keys("q");
    j.ended();

    jynx k({ "http://127.0.0.1:1/" });
    ok("unless there is nothing yet", k.shows("There is no page") && k.shows("error connecting"), k.dump());
    k.keys("q");
    ok("which is no reason to fail", k.ended() == 0);
}

static void waiting(const httpserver::server& s) {
    std::cout << "\nwaiting:\n";

    g_go = false;

    jynx j({ s.url() });

    j.shows("Go to the long one");
    j.keys("o" + s.url("/slow") + "\r");
    ok("it says what for, and for how long", j.says("127.0.0.1") && j.says("1s"), j.dump());
    j.keys("j");
    ok("and there is still a page to read", j.shows("The front"), j.dump());
    j.keys(ESCAPE);
    ok("it can be stopped", j.says("Stopped waiting"), j.dump());

    g_go = true;
    j.terminal().settle(0.5);
    ok("and what comes after that is not wanted", !j.screen().shows("it came"), j.dump());

    // One that says nothing, and notices when nobody listens any more.
    std::atomic<int> heard{0}, ended{0};

    jlib::sys::server mute(jlib::sys::listener(0, "127.0.0.1"), [&](jlib::sys::socketstream& c, const jlib::sys::peer&) {
        jlib::util::http::read_head(c, 65536);
        heard++;
        c.get();
        ended++;
    });
    mute.on_error([](const std::exception&, const jlib::sys::peer&) {});
    std::thread running([&mute] { mute.run(); });

    j.keys("ohttp://127.0.0.1:" + std::to_string(mute.port()) + "/\r");
    for(int i = 0; i < 100 && !heard; i++) j.terminal().settle(0.05);
    j.keys(ESCAPE);
    for(int i = 0; i < 60 && !ended; i++) j.terminal().settle(0.05);
    ok("and it is, and not only no longer waited for", heard == 1 && ended == 1, std::to_string(heard) + " and " + std::to_string(ended));

    mute.stop();
    running.join();

    g_go = false;
    j.keys("o" + s.url("/slow") + "\r");
    j.says("Escape stops");

    const auto start = std::chrono::steady_clock::now();
    j.keys("q");
    const int status = j.ended();
    const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();

    ok("nor is it waited for by leaving", status == 0 && took < 3, std::to_string(took));
    g_go = true;
}

static void typing(const httpserver::server& s) {
    std::cout << "\ntyping:\n";

    jynx j({});

    ok("with no address it asks for one", j.says("Go to:"), j.dump());
    j.keys(s.url("/longX") + "\x7f");
    ok("which can be corrected", j.says("/long") && !j.screen().shows("/longX"), j.dump());
    j.keys(ENTER);
    ok("and gone to", j.starts("Long"), j.dump());
    j.keys(BACK);
    ok("and what was there before it is nowhere to go back to", j.says("nowhere to go back"), j.dump());

    j.keys("/B 1\r");
    ok("words are looked for", j.says("1 of 11: B 1") && j.shows("b 1"), j.dump());
    j.keys("n");
    ok("and the next", j.says("2 of 11"), j.dump());
    j.keys("NN");
    ok("and round", j.says("11 of 11"), j.dump());
    j.keys("/melange\r");
    ok("or not found", j.says("Not in this page"), j.dump());

    j.keys("/");
    j.says("Look for:");
    j.keys("\x1bOA\x1bOA");
    ok("what was looked for before is there with Up", j.says("Look for: B 1"), j.dump());
    j.keys(ESCAPE);
    ok("and Escape is out of it", j.until([](const tests::vt& v) { return !v.shows("Look for:"); }), j.dump());

    j.keys("e");
    ok("an address can be gone on from", j.says("Go to: " + s.url("/long")), j.dump());
    j.keys("\x15");
    j.keys("nowhere at all");
    j.keys(ESCAPE);

    j.keys("?");
    ok("there is help", j.shows("follow the link"), j.dump());
    j.keys(BACK);
    ok("and it is left as a page is", j.shows("The long one") && j.hides("follow the link"), j.dump());

    j.keys("X");
    ok("a key that does nothing says so", j.says("Nothing is done by X"), j.dump());

    j.keys("o" + s.url("/changes") + "\r");
    j.shows("number 1");
    j.keys("r");
    ok("a page can be had again", j.shows("number 2"), j.dump());
    j.keys(BACK);
    ok("which is not another place", j.shows("The long one"), j.dump());

    const auto styles = [&s] {
        std::size_t n = 0;
        for(const httpserver::request& r : s.requests()) n += r.head.find("GET /s.css ") == 0;
        return n;
    };

    j.keys("o" + s.url("/styled") + "\r");
    j.shows("text next");
    j.keys("\t\r");
    ok("the next page of a site has the stylesheets of the first", j.says("/styled2") && styles() == 1, std::to_string(styles()));
    j.keys("r");
    j.terminal().settle(0.5);
    ok("and `r` asks for them again", j.says("/styled2") && styles() == 2, std::to_string(styles()));

    j.keys("q");
    ok("done", j.ended() == 0);
}

static void filling_in(const httpserver::server& s) {
    std::cout << "\nfilling in:\n";

    jynx j({ s.url("/shop") });

    j.shows("[what]");
    ok("a header says what is in it", j.screen().shows("+ Header (a search box)"), j.dump());

    j.keys("s");
    ok("the search box is there, wherever it is", j.says("Search 127.0.0.1:"), j.dump());
    j.keys("lynx & co\r");
    ok("and is sent with the rest of its form", j.shows("asked /find?q=lynx+%26+co&near=here&in=all"), j.dump());

    j.keys(BACK);
    j.shows("[what]");
    j.keys("\t\t");
    ok("a field says what Enter does", j.says("Enter types into it: what"), j.dump());
    j.keys("\r");
    j.says("what: ");
    j.keys("tea\r");
    ok("one by itself is sent when it is filled in", j.shows("asked /find?q=tea"), j.dump());

    j.keys(BACK);
    ok("and is as it was left, on the way back", j.shows("[tea]"), j.dump());

    j.keys("\t\r");
    j.says("Name: ");
    j.keys("joey\r");
    ok("one of several is not", j.shows("[joey]") && j.says("Enter types into it: Word"), j.dump());
    j.keys("\r");
    j.says("Word: ");
    j.keys("hunter2");
    ok("a password is not to be seen", j.says("Word: *******"), j.dump());
    j.keys("\r");
    ok("nor when it is there", j.shows("[*******]") && j.terminal().seen().find("unter") == std::string::npos, j.dump());

    ok("a box", j.says("Enter ticks it"), j.dump());
    j.keys("\r");
    ok("is ticked", j.shows("[x] stay"), j.dump());

    j.keys("\t\r");
    ok("a choice", j.says("Reader   (1 of 3"), j.dump());
    j.keys("\x1bOB");
    ok("is gone through", j.says("Writer   (2 of 3"), j.dump());
    j.keys("ward");
    ok("or typed", j.says("Warden   (3 of 3"), j.dump());
    j.keys("\r");
    ok("and made", j.shows("[Warden"), j.dump());

    j.keys("\t");
    ok("a button says where it sends it, and how", j.says("Enter sends it to 127.0.0.1:") && j.says("NOT ENCRYPTED"), j.dump());
    j.keys("\r");
    ok("and does", j.shows("got who=joey&word=hunter2&stay=on&as=3&go=in"), j.dump());

    std::size_t sent = 0;
    const auto count = [&] {
        sent = 0;
        for(const httpserver::request& r : s.requests()) sent += r.head.find("POST /enter ") == 0;
        return sent;
    };

    j.keys("r");
    ok("what comes back is not asked for again", j.says("would send that again") && count() == 1, j.dump());
    j.keys(BACK);
    j.shows("[joey]");
    j.keys(FORWARD);
    ok("nor by going back to it", j.shows("got who=joey") && count() == 1, std::to_string(sent));

    j.keys(BACK);
    j.shows("[joey]");
    j.keys("o\x1bOA");
    ok("nor is it among what was typed before", j.says("Go to:") && !j.screen().shows("hunter2"), j.dump());
    j.keys(ESCAPE);

    j.keys("\t\r");
    ok("a button for a script says so", j.says("for a script") || j.says("does not send files"), j.dump());

    j.keys("q");
    j.ended();
}

static void logging_in(const httpserver::server& s) {
    std::cout << "\nlogging in:\n";

    jynx j({ s.url("/secret") });

    j.shows("[____]");
    j.keys("\t\rwrong\r");
    j.shows("[*****]");
    ok("not with that", j.until([](const tests::vt& v) { return v.shows("[____]"); }), j.dump());
    j.keys("\t\rmelange\r");
    ok("but with this", j.shows("for members"), j.dump());
    j.keys("r");
    ok("and it stays so", j.shows("for members") && !j.screen().shows("Who is it"), j.dump());
    j.keys("K");
    ok("until it is forgotten", j.says("1 cookie forgotten"), j.dump());
    j.keys("r");
    ok("and is nobody again", j.shows("Who is it"), j.dump());
    j.keys("q");
    j.ended();

    jynx n({ "--no-cookies", s.url("/secret") });
    n.shows("[____]");
    n.keys("\t\rmelange\r");
    n.terminal().settle(0.5);
    ok("without cookies nobody is let in", n.shows("Who is it") && !n.screen().shows("for members"), n.dump());
    n.keys("q");
    n.ended();
}

/**
 * Where the keychain cannot be asked, as in a sandbox like juanaco's: one is
 * forgotten all the same, as far as what is in memory goes.
 */
static void nothing_to_ask(const httpserver::server& s) {
    if(!jlib::sys::keychain::there()) return;

    std::cout << "\nno keychain to be had:\n";

    // In one already there is no other, and no need of it.
    if(!jlib::tests::confined()) jynx::before = { "/usr/bin/sandbox-exec", "-p",
        "(version 1)(allow default)(deny file-read* (regex #\"/Library/Keychains/\"))"
        "(deny mach-lookup (global-name \"com.apple.SecurityServer\") (global-name \"com.apple.securityd\") (global-name \"com.apple.securityd.xpc\"))" };

    jynx j({ s.url("/secret") });
    jynx::before.clear();

    j.shows("[____]");
    j.keys("\t\rmelange\r");
    ok("one can log in", j.shows("for members"), j.dump());
    j.keys("K");
    ok("and is forgotten, and told what was not looked at", j.says("1 cookie forgotten, but the Keychain could not be asked"), j.dump());
    j.keys("r");
    ok("so that nobody is there", j.shows("Who is it"), j.dump());
    j.keys("q");
    j.ended();
}

/** From one time to the next, by a keychain of the test's own: see keychain.hh. */
static void staying_logged_in(const httpserver::server& plain, const jlib::tests::own_keychain& own) {
    std::cout << "\nstaying logged in:\n";

    const std::string cert = "browse_cert.pem", key = "browse_key.pem";

    if(!make_cert(cert, key)) return ok("a certificate", false);

    // Whichever way it ends: there may be no keychain to try the most of it on.
    const struct tidy {
        const std::string &cert, &key;
        ~tidy() { ::unsetenv("SSL_CERT_FILE"); std::remove(cert.c_str()); std::remove(key.c_str()); }
    } after{ cert, key };

    httpserver::server s(site, cert, key);
    ::setenv("SSL_CERT_FILE", cert.c_str(), 1);

    const auto ends = [](jynx& j) { j.keys("q"); j.ended(); };
    const auto nobody = [&s](const std::vector<std::string>& more = {}) {
        std::vector<std::string> all = more;
        all.push_back(s.url("/secret"));

        jynx j(all);
        const bool is = j.shows("Who is it") && !j.screen().shows("for members");
        j.keys("q");
        j.ended();
        return is;
    };

    // What jynx has put there is for jynx to read, and never for this: macOS
    // would ask whoever is at the screen. Which there are asks nobody.
    if(!jlib::sys::keychain::there()) {
        jynx j({ s.url("/secret") });
        j.shows("Who is it");
        j.keys("L");
        ok("where there is nowhere safe it is not kept, and that is said", j.says("nowhere here that is safe"), j.dump());
        ends(j);
        return;
    }

    if(!own.there()) return ok("no keychain could be made to try it on, in a sandbox", jlib::tests::confined());

    const auto log_in = [](jynx& j) {
        j.shows("[____]");
        j.keys("\t\rmelange\r");
        return j.shows("for members");
    };

    {
        jynx j({ s.url("/secret") });
        ok("somebody logs in", log_in(j), j.dump());
        ends(j);
        ok("and is nobody the next time, who has not said to be remembered", nobody());
    }

    {
        jynx j({ s.url("/secret") });
        log_in(j);
        j.keys("L");
        ok("L asks, and says where", j.says("Stay logged in to localhost, with its cookies in the Keychain?"), j.dump());
        j.keys("x");
        ok("and anything but an answer is none", j.says("Nothing is changed"), j.dump());
        j.keys("L");
        j.says("Stay logged in");
        j.keys("n");
        ok("nor is no", j.says("Nothing is kept") && jlib::sys::keychain("jynx").names().empty(), j.dump());
        j.keys("L");
        j.says("Stay logged in");
        j.keys("y");
        ok("yes is", j.says("localhost is remembered: 1 cookie in the Keychain") && jlib::sys::keychain("jynx").has("localhost"), j.dump());
        ends(j);
    }

    {
        jynx j({ s.url("/secret") });
        ok("the next time somebody is there", j.shows("for members") && !j.screen().shows("Who is it"), j.dump());
        ends(j);
    }

    const auto prints = [&s](std::vector<std::string> how) {
        std::vector<std::string> all = { std::getenv("JYNX") ? std::getenv("JYNX") : "../jlib/apps/jynx" };
        all.insert(all.end(), how.begin(), how.end());

        std::string out, err;
        jlib::sys::run(all, out, err);
        return out;
    };

    ok("but what is printed is as for anybody", prints({ "--dump", s.url("/secret") }) == "[____]\n" &&
       prints({ "--markdown", s.url("/secret") }).find("members") == std::string::npos, prints({ "--dump", s.url("/secret") }));
    ok("and so it is by asking to be nobody", nobody({ "--no-logins" }) && nobody({ "--no-cookies" }));
    ok("which sites are is to be had", prints({ "--logins" }) == "localhost\n", prints({ "--logins" }));

    {
        // Which anybody on the way could be.
        jynx j({ plain.url("/secret") });
        ok("over http nobody is", j.shows("Who is it"), j.dump());
        j.keys("L");
        ok("nor can be", j.says("Only a site that is reached by https"), j.dump());
        ends(j);
    }

    {
        jynx j({ s.url("/secret") });
        j.shows("for members");
        j.keys("K");
        ok("K asks about what is remembered as well", j.says("Forget localhost, which is remembered, as well?"), j.dump());
        j.keys("n");
        ok("and may leave it", j.says("1 cookie forgotten, and what is remembered still is"), j.dump());
        j.keys("r");
        ok("so that one is there again", j.says("https://localhost") && j.shows("for members"), j.dump());
        j.keys("L");
        ok("L on one that is remembered asks to forget it", j.says("localhost is remembered. Forget it, and be logged out?"), j.dump());
        j.keys("y");
        ok("and does", j.says("localhost is forgotten") && jlib::sys::keychain("jynx").names().empty(), j.dump());
        j.keys("r");
        ok("there and then", j.shows("Who is it"), j.dump());

        log_in(j);
        j.keys("L");
        j.says("Stay logged in");
        j.keys("y");
        j.says("is remembered");
        j.keys("K");
        j.says("as well?");
        j.keys("y");
        ok("K for all of it", j.says("and nothing is remembered") && jlib::sys::keychain("jynx").names().empty(), j.dump());
        ends(j);
    }

    {
        jynx j({ s.url("/secret") });
        log_in(j);
        j.keys("L");
        j.says("Stay logged in");
        j.keys("y");
        j.says("is remembered");
        ends(j);
    }

    const std::string before = prints({ "--logins" });
    prints({ "--forget", "localhost" });
    ok("and one can be forgotten without going there", before == "localhost\n" && prints({ "--logins" }).empty() && nobody());
}

static void looking_at_pictures(const httpserver::server& s) {
    std::cout << "\nlooking at pictures:\n";

    const auto asked = [&s] {
        std::size_t n = 0;
        for(const httpserver::request& r : s.requests()) n += r.head.find(".jpg ") != std::string::npos;
        return n;
    };

    jynx j({ s.url("/seen") }, 40, 100);

    j.shows("Here is [one] and [two]");
    j.terminal().settle(0.5);
    ok("none is fetched because a page has it", asked() == 0, std::to_string(asked()));

    j.keys("\t");
    ok("one can be chosen, and says whose it is", j.says("Enter shows the picture, from 127.0.0.1:") && !j.screen().shows("ANOTHER SITE"), j.dump());
    j.keys("\r");

    // Decoded in a box and nowhere else, and macOS has none inside of a sandbox.
    if(tests::confined()) {
        ok("SKIP the rest, this being in a sandbox, where there is no box: it says that it cannot",
           j.says("There is no way to decode a picture safely here") && !j.screen().shows("@@@"), j.dump());
        j.keys("q");
        j.ended();

        return;
    }

    ok("and is shown when it is asked for", j.says("Enter closes the picture") && asked() == 1, j.dump());

    // In this terminal, which has eight colours, by how light it is: what is in
    // the middle of it is white and blue by turns, and to the right is red.
    ok("where the page has it, and what is after that is below", j.until([](const tests::vt& v) {
        return v.shows("@@@") && v.find("after") > 20 && v.find("@@@") > v.find("Here is") && v.find("@@@") < v.find("after");
    }), j.dump());

    j.keys("\r");
    ok("and put away again", j.until([](const tests::vt& v) { return !v.shows("@@@") && v.find("after") < 8; }), j.dump());

    j.keys("\t\r");
    ok("one that cannot be read says why", j.says("No picture: gif"), j.dump());
    j.keys("\t");
    ok("one in a link is by `i`, and one that is elsewhere says so", j.says("i shows the picture, from localhost:1, ANOTHER SITE"), j.dump());
    j.keys("i");
    ok("and that nobody is there", j.says("No picture: ") && j.screen().shows("Here is"), j.dump());
    j.keys("\r");
    ok("Enter being for the link", j.shows("The long one"), j.dump());

    jynx k({ s.url("/a.jpg") }, 40, 100);
    ok("a link to one leads to a page with it, chosen", k.shows("image/jpeg, ") && k.says("Enter shows the picture"), k.dump());
    k.keys("\r");
    ok("and there it is", k.until([](const tests::vt& v) { return v.shows("@@@"); }), k.dump());
    k.keys("q");
    ok("left", k.ended() == 0);

    j.keys("q");
    ok("done", j.ended() == 0);
}

static void what_it_is_made_of(const httpserver::server& s) {
    std::cout << "\nwhat it is made of:\n";

    jynx j({ s.url("/long") });

    j.shows("a 1");
    j.keys(" ");
    const bool on = j.until([](const tests::vt& v) { return !v.shows("to b 9"); });
    const std::string was = j.dump();

    const std::size_t asked = s.requests().size();

    j.keys("v");
    ok("v has the source", j.shows("<!DOCTYPE html><title>The long one</title>") && j.shows("Source of " + s.url("/long")) && j.says("Left goes back"), j.dump());
    ok("and the site is not asked again", s.requests().size() == asked);
    j.keys("/id=b40>\r");
    ok("which words can be looked for in", j.says("1 of 1"), j.dump());
    j.keys("v");
    ok("v is the page again, where it was", on && j.until([&](const tests::vt& v) { return v.dump() == was; }), was + j.dump());

    j.keys("v");
    j.shows("Source of");
    j.keys(BACK);
    ok("and so is Left", j.until([&](const tests::vt& v) { return v.dump() == was; }), j.dump());

    j.keys("?");
    j.shows("what the page is made of");
    j.keys("v");
    ok("help is not made of anything", j.says("jynx's own"), j.dump());
    j.keys("q");
    j.ended();
}

static void contents(const httpserver::server& s) {
    std::cout << "\ncontents:\n";

    jynx j({ s.url("/long") });

    j.starts("Long");
    j.keys("c");
    ok("beside the page", j.until([](const tests::vt& v) {
        return v.row(2).compare(0, 5, " Long") == 0 && v.row(3).compare(0, 9, "   Second") == 0 && v.row(2).find("Long", 10) != std::string::npos;
    }), j.dump());

    j.keys("jj\r");
    ok("which they go about in", j.until([](const tests::vt& v) { return v.row(2).find("Third", 30) != std::string::npos; }), j.dump());
    j.keys("k");
    ok("and give back to", j.until([](const tests::vt& v) { return v.row(3).find("Third", 30) != std::string::npos ||
                                                                 v.row(4).find("Third", 30) != std::string::npos; }), j.dump());
    j.keys("cc");
    ok("they go away again", j.until([](const tests::vt& v) { return v.row(3).compare(0, 9, "   Second") != 0; }), j.dump());
    j.keys("q");
    j.ended();

    jynx n({ s.url("/long") }, 20, 50);

    n.starts("Long");
    n.keys("c");
    ok("in place of it, where there is no room", n.until([](const tests::vt& v) { return v.row(3) == "   Second" && !v.shows("a 1"); }),
       n.dump());
    n.keys("j\r");
    ok("and then not", n.starts("Second"), n.dump());
    n.keys("q");
    n.ended();
}

/**
 * Never the browser of whoever runs this: what opens a page here is a script,
 * that writes down what it was given.
 */
static void in_another_browser(const httpserver::server& s) {
    std::cout << "\nin another browser:\n";

    char name[] = "/tmp/jlib-outside-XXXXXX";
    const std::string dir = ::mkdtemp(name);
    const std::string path = std::getenv("PATH") ? std::getenv("PATH") : "";

    const auto opens = [&](const std::string& what) {
        for(const char* const p : { "/open", "/xdg-open" }) {
            std::ofstream(dir + p) << "#!/bin/sh\n" << what << "\n";
            ::chmod((dir + p).c_str(), 0755);
        }
    };
    const auto given = [&] {
        std::ifstream in(dir + "/given");
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    };
    const auto soon = [](const std::function<bool()>& is) {
        for(int i = 0; i < 200 && !is(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        return is();
    };

    // It writes on what it has for a terminal as well, which is not to be this one.
    opens("echo all over the screen; echo and here >&2; for a; do echo \"<$a>\"; done >> " + dir + "/given");
    ::setenv("PATH", (dir + ":" + path).c_str(), 1);
    ::setenv("DISPLAY", ":99", 1);

    {
        jynx j({ s.url("/long?a=1&b='$(x)'") });
        j.says("/long");
        j.keys("O");
        ok("O opens the page", j.says("Opened in your browser") && soon([&] { return !given().empty(); }), j.dump());
        ok("and it is one word, whatever is in it", given() == "<" + s.url("/long?a=1&b='$(x)'") + ">\n", given());

        j.keys("v");
        j.shows("Source of");
        j.keys("O");
        ok("from its source it is the page as well", soon([&] { return given() == "<" + s.url("/long?a=1&b='$(x)'") + ">\n<" + s.url("/long?a=1&b='$(x)'") + ">\n"; }), given());
        ok("nothing that it writes is on the screen", !j.screen().shows("all over the screen") && !j.screen().shows("and here"), j.dump());

        j.keys("?");
        j.shows("open this page in the browser");
        j.keys("O");
        ok("help is no page of the web", j.says("jynx's own"), j.dump());

        opens("exit 3");
        j.keys(BACK);
        j.until([](const tests::vt& v) { return !v.shows("open this page in the browser"); });
        j.keys("O");
        ok("if it could not be, that is said", j.says("did not open it") && j.says("ended with 3"), j.dump());
        j.keys("q");
        ok("and jynx goes on, and leaves", j.ended() == 0);
    }

    opens("echo wrong >> " + dir + "/wrong");

    {
        std::ofstream(dir + "/page.html") << "<p>a page of here";
        jynx j({ dir + "/page.html" });
        j.shows("a page of here");
        j.keys("O");
        ok("a file does not go there", j.says("Only a page of the web"), j.dump());
        j.keys("q");
        j.ended();
    }

    {
        jynx j({ s.url("/shop") });
        j.shows("Shop");
        j.keys("\t\t\t");
        j.until([](const tests::vt& v) { return v.row(23).find("Name") != std::string::npos; });
        j.keys("\rme\r");
        j.keys("\t\t\t");
        j.says("Enter sends it");
        j.keys(ENTER);
        j.shows("/enter");
        j.keys("O");
        ok("nor does the answer to a form", j.says("the answer to a form"), j.dump());
        j.keys("q");
        j.ended();
    }

#ifndef __APPLE__
    ::unsetenv("DISPLAY");
    ::unsetenv("WAYLAND_DISPLAY");

    {
        jynx j({ s.url("/long") });
        j.shows("Long");
        j.keys("O");
        ok("nor anything where there is no screen", j.says("There is no screen here"), j.dump());
        j.keys("q");
        j.ended();
    }
#else
    // Not in Linux: jynx is started by a script of libtool's here, which wants a PATH.
    ::setenv("PATH", "/nonexistent", 1);

    {
        jynx j({ s.url("/long") });
        j.shows("Long");
        j.keys("O");
        ok("nor is there anything to open it with, where there is nothing", j.says("which knows your browser"), j.dump());
        j.keys("q");
        j.ended();
    }
#endif

    ok("and none of those was opened", !std::ifstream(dir + "/wrong"));

    ::setenv("PATH", path.c_str(), 1);
    ::unsetenv("DISPLAY");
    for(const char* const p : { "/open", "/xdg-open", "/given", "/page.html", "/wrong" }) std::remove((dir + p).c_str());
    ::rmdir(dir.c_str());
}

static void the_mouse(const httpserver::server& s) {
    std::cout << "\nthe mouse:\n";

    jynx j({ s.url() });

    j.shows("Go to the long one");

    const int row = j.screen().find("Go to the long one");

    j.click(row, 2);
    j.terminal().settle(0.3);
    ok("a click on nothing is nothing", j.screen().shows("The front"), j.dump());
    j.click(row, 10);
    ok("one on a link follows it", j.shows("The long one"), j.dump());

    j.keys("\x1b[<65;1;1M\x1b[<65;1;1M\x1b[<65;1;1M");
    ok("the wheel turns the page", j.until([](const tests::vt& v) { return !v.shows("===="); }), j.dump());
    j.keys("\x1b[<64;1;1M\x1b[<64;1;1M\x1b[<64;1;1M");
    ok("and back", j.starts("Long"), j.dump());

    j.keys("c");
    j.until([](const tests::vt& v) { return v.row(3).compare(0, 9, "   Second") == 0; });
    j.click(3, 5);
    ok("one on a heading goes there", j.until([](const tests::vt& v) { return v.row(2).find("Second", 30) != std::string::npos; }), j.dump());

    j.keys("q");
    j.ended();
}

static void other_ways_in_and_out(const httpserver::server& s) {
    std::cout << "\nother ways in and out:\n";

    {
        jynx j({ s.url("/long#c5") });
        ok("to a part of a page", j.starts("c 5"), j.dump());

        j.resize(12, 60);
        j.terminal().settle(0.5);
        j.keys("jk");
        ok("where it stays when the terminal is another size",
           j.until([](const tests::vt& v) { return v.shows("c 5") && v.shows("c 7") && !v.shows("c 30"); }), j.dump());

        // Or curses sees that there is a key, does not find it, and waits for
        // another: a Ctrl-C right behind one was not heard until then.
        ok("a Ctrl-C throws away no key that curses has seen", j.terminal().keeps_what_was_typed());

        j.keys("\x03");
        const int status = j.ended();
        const bool given_back = j.terminal().seen().find("\x1b[?1049l") != std::string::npos;
        ok("Ctrl-C leaves by the front door", status == 0 && given_back,
           (status == -1 ? "it is still there, or was killed" : "status " + std::to_string(status)) + (given_back ? "" : ", and the terminal was not given back"));
    }

    const std::string file = "app_browse_test.html";
    std::ofstream(file) << "<title>A file</title><p>in a file, with <a href=app_browse_test.html#x>one</a><p id=x>there";

    {
        jynx j({ file });
        ok("a file", j.shows("in a file, with one"), j.dump());
        j.keys("q");
        j.ended();
    }

    {
        const char* const e = std::getenv("JYNX");
        tests::pty p({ "/bin/sh", "-c", std::string(e ? e : "../jlib/apps/jynx") + " - < " + file }, 24, 80);
        ok("or stdin", p.expect("in a file, with ", 10), p.seen());
        p.send("q");
        ok("with the keys still from the terminal", p.wait_for_exit() == 0);
    }

    std::remove(file.c_str());
}

int main() {
    std::cout << std::unitbuf;

    ::setenv("LC_ALL", "C", 1);
    ::unsetenv("NO_COLOR");
    ::unsetenv("COLORTERM");

    // For all of it, and before any jynx is started: each asks what is remembered,
    // and that is to be nothing of whoever runs this. It was once, and one key
    // more would have forgotten it.
    const jlib::tests::own_keychain own;

    httpserver::server s(site);

    reading(s);
    what_goes_wrong(s);
    waiting(s);
    typing(s);
    filling_in(s);
    logging_in(s);
    nothing_to_ask(s);
    staying_logged_in(s, own);
    looking_at_pictures(s);
    what_it_is_made_of(s);
    contents(s);
    in_another_browser(s);
    the_mouse(s);
    other_ways_in_and_out(s);

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    return failures ? 1 : 0;
}
