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

// jynx, run as a shell runs it, on a site in this process.

#include "httpserver.hh"
#include "pty.hh"

#include <jlib/sys/sys.hh>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace sys = jlib::sys;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

/** The program, beside this test in the build tree. */
static std::string find_jynx() {
    for(const char* const n : { "../jlib/apps/jynx", "./jlib/apps/jynx" }) if(std::ifstream(n)) return n;

    return "";
}

struct result {
    int status = -1;
    std::string out, err;
};

static result run(std::vector<std::string> argv) {
    result r;

    argv.insert(argv.begin(), find_jynx());

    try { r.status = sys::run(argv, r.out, r.err); }
    catch(std::exception& e) { r.err = e.what(); }

    return r;
}

int main() {
    std::cout << std::unitbuf;

    if(find_jynx().empty()) {
        std::cerr << "no jynx built here\n";

        return 77;
    }

    httpserver::server s([](const httpserver::request& r) {
        const std::string html = "Content-Type: text/html\r\n";

        if(r.head.find("GET / ") == 0)
            return httpserver::reply(200, "OK", "<title>T</title><nav>menu</nav><main><h1>Title</h1>"
                                     "<p>Some <b>bold</b> <a href=/a>one</a>, <a href=/b>two</a> and "
                                     "<a href=/a>one</a> again.<p hidden>not this</main>", html);

        if(r.head.find("GET /box ") == 0)
            return httpserver::reply(200, "OK", "<table style=float:right><tr><th>Made by<td><a href=/who>Somebody or other</a>"
                                     "<tr><th>In<td>1992<tr><th>Written in<td>C<tr><th>Kind<td>Browser<tr><th>Licence"
                                     "<td>One of several there are</table><p>It is one two three four five six seven "
                                     "eight nine ten eleven twelve thirteen fourteen fifteen sixteen seventeen.", html);

        if(r.head.find("GET /part ") == 0)
            return httpserver::reply(200, "OK", "<p><a href=#x>here</a> or <a href=/a>there</a><p id=x>x", html);

        if(r.head.find("GET /no ") == 0) return httpserver::reply(403, "Forbidden", "<p>go away", html);

        if(r.head.find("GET /app ") == 0)
            return httpserver::reply(200, "OK", "<div id=root></div><script src=/x.js></script>", html);

        return httpserver::reply(404, "Not Found", "<p>no such page", html);
    });

    const std::string at = s.url();

    std::cout << "\nto a file:\n";

    result r = run({ "--dump", at });

    ok("it is text", r.status == 0 && r.err.empty() &&
       r.out == "menu\n\nTitle\n═════\n\nSome bold one, two and one again.\n", r.out + r.err);

    r = run({ "--markdown", "--main", at });

    ok("or Markdown, and the main part", r.status == 0 && r.out.find("# Title\n") == 0 &&
       r.out.find("**bold**") != std::string::npos && r.out.find("menu") == std::string::npos, r.out);

    r = run({ "--markdown", "--links", "--main", at });

    ok("links by number, and where they go after it", r.out.find("[one][1], [two][2] and [one][1] again.\n\n[1]: <" + s.url("/a") + ">\n[2]: <" +
       s.url("/b") + ">\n") != std::string::npos, r.out);

    r = run({ "--markdown", "--links", s.url("/part") });

    ok("but not of what is on the page itself", r.out == "here or [there][2]\n\nx\n\n[2]: <" + s.url("/a") + ">\n", r.out);

    r = run({ "--links", "--main", at });

    ok("links are numbered, and the same one is the same", r.out.find("one[1], two[2] and one[1] again") != std::string::npos &&
       r.out.find("[1] " + s.url("/a") + "\n[2] " + s.url("/b") + "\n") != std::string::npos, r.out);

    r = run({ "--width", "10", "--main", at });

    ok("as wide as it is told", r.out.find("Some bold\none, two\n") != std::string::npos, r.out);

    r = run({ s.url("/box") });

    ok("what is beside the text is beside it", r.out.find("It is one two three four five six seven eight │ Made by     Somebody or other\n") == 0,
       r.out);

    std::cout << "\nwhen there is something to say:\n";

    r = run({ s.url("/no") });

    ok("refused is 3, and nothing is printed as if it were the page", r.status == 3 && r.out.empty() &&
       r.err.find("refused: it is forbidden, 403") != std::string::npos, r.err);

    r = run({ "--anyway", s.url("/no") });

    ok("unless it is wanted", r.out == "go away\n" && r.status == 4, std::to_string(r.status));

    r = run({ s.url("/gone") });

    ok("an error's page is a page, and 4", r.status == 4 && r.out == "no such page\n" &&
       r.err.find("404") != std::string::npos, r.err);

    r = run({ s.url("/app") });

    ok("a page of scripts says why it is empty", r.status == 0 && r.err.find("scripts") != std::string::npos, r.err);

    r = run({ "--public-only", at });

    ok("nothing here, if it is told so", r.status == 1 && r.err.find("not allowed") != std::string::npos, r.err);

    r = run({ "--timeout", "2", "http://127.0.0.1:1/" });

    ok("nobody there is 1", r.status == 1 && r.out.empty() && !r.err.empty(), r.err);

    r = run({ "--max-time", "0.000001", at });
    ok("nor is a time that is none", r.status == 2, r.err);

    ok("and not saying what is wanted is 2", run({}).status == 2 && run({ "--nope", at }).status == 2 &&
       run({ "--width", "x", at }).status == 2 && run({ "--width" }).status == 2 && run({ at, at }).status == 2);

    std::cout << "\nfrom a file:\n";

    const std::string file = "app_jynx_run_test.html";

    std::ofstream(file) << "<p>from a <i>file</i>";

    r = run({ file });
    ok("by its name", r.status == 0 && r.out == "from a file\n", r.out + r.err);

    std::string out, err;
    sys::run({ "sh", "-c", find_jynx() + " - < " + file }, out, err);
    ok("or from stdin", out == "from a file\n", out + err);

    std::remove(file.c_str());

    std::cout << "\nto a terminal:\n";

    ::unsetenv("NO_COLOR");

    {
        jlib::tests::pty t({ find_jynx(), "--dump", "--main", at }, 24, 20);

        ok("bold is, and a link can be clicked",
           t.expect("\x1b[1mbold\x1b[0m") && t.expect("\x1b]8;;" + s.url("/b") + "\x1b\\\x1b[4mtwo\x1b[0m\x1b]8;;\x1b\\"), t.seen());
        ok("and it is as wide as the terminal", t.expect("two\x1b[0m\x1b]8;;\x1b\\\r\nand "), t.seen());
        t.wait_for_exit();
    }

    {
        jlib::tests::pty t({ find_jynx(), "--dump", s.url("/box") }, 24, 80);

        ok("and what is beside the text is there too", t.expect("│ \x1b[1mMade by\x1b[0m") && t.expect("\x1b[4mSomebody or other"), t.seen());
        t.wait_for_exit();
    }

    {
        jlib::tests::pty t({ find_jynx(), "--dump", "--plain", "--main", at });

        ok("and plain if it is told so", t.expect("one again.") && t.seen().find('\x1b') == std::string::npos, t.seen());
        t.wait_for_exit();
    }

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    return failures ? 1 : 0;
}
