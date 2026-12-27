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

// jmail, run as a shell runs it: on a mail in a file, and, where there is a
// Dovecot to start, on a real server over TLS.

#include "confined.hh"
#include "mailserver.hh"

#include <jlib/sys/sys.hh>

#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace sys = jlib::sys;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!good && !detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

static bool has(const std::string& s, const std::string& what) { return s.find(what) != std::string::npos; }

static std::string jmail;

struct result {
    int status = -1;
    std::string out, err;

    std::string all() const { return std::to_string(status) + "\n" + out + err; }
};

/** With this for its input: a password, or a mail. */
static result run(const std::string& in, std::vector<std::string> argv) {
    const std::string file = "app_jmail_test.in";
    std::ofstream(file, std::ios::binary) << in;

    argv.insert(argv.begin(), { "/bin/sh", "-c", "f=$1; shift; exec \"$0\" \"$@\" < \"$f\"", jmail, file });

    result r;
    try { r.status = sys::run(argv, r.out, r.err); }
    catch(std::exception& e) { r.err = e.what(); }

    std::remove(file.c_str());

    return r;
}

static void in_a_file() {
    std::cout << "a mail in a file:\n";

    const std::string raw = "From: \"A\" <a@b.c>\r\nSubject: =?utf-8?Q?=C3=96?=\r\nContent-Type: text/html\r\n\r\n<p>one <a href=\"https://x.example/\">two</a></p>";

    const result r = run(raw, { "show", "-" });
    ok("is shown", r.status == 0 && r.out == "From: a@b.c (A)\nSubject: \xc3\x96\n\none two[1]\n\n[1] https://x.example/\n", r.all());

    const std::string file = "app_jmail_test.eml";
    std::ofstream(file, std::ios::binary) << raw;
    ok("by its name as well", run("", { "show", file }).out == r.out);
    std::remove(file.c_str());

    // As much as Gmail takes in, which is attached and in base64.
    std::string big = "Subject: big\r\nContent-Type: multipart/mixed; boundary=B\r\n\r\n--B\r\n\r\nhello\r\n"
                      "--B\r\nContent-Type: application/pdf; name=a.pdf\r\nContent-Transfer-Encoding: base64\r\n\r\n";
    for(int i = 0; i < 670000; i++) big += "QUJDREVGR0hJSktMTU5PUFFSU1RVVldYWVphYmNkZWZnaGlqa2xtbm9wcXJzdHV2d3h5ejAxMjM0\r\n";
    const result b = run(big + "--B--\r\n", { "show", "-" });
    ok("one of 50 MB is shown", b.status == 0 && has(b.out, "hello\n") && has(b.out, "attached: a.pdf"), b.all());

    ok("one that is not there is a failure", run("", { "show", file }).status == 1);

    std::string deep;
    for(int i = 0; i < 3000; i++) deep += "Content-Type: multipart/mixed; boundary=B\r\n\r\n--B\r\n";
    const result d = run(deep, { "show", "-" });
    ok("one inside of another three thousand times ends", d.status == 0 || d.status == 1, d.all());
}

static void arguments() {
    std::cout << "arguments:\n";

    const std::string who = "joe@gmail.com";

    for(const std::vector<std::string>& bad : std::vector<std::vector<std::string>>{
            {}, { who }, { "show" }, { who, "nonesuch" }, { who, "read" }, { who, "read", "x" }, { who, "read", "0" },
            { who, "read", "1:*" }, { who, "read", "99999999999" }, { who, "list", "x" }, { who, "search" },
            { "--last", "0", who, "list" }, { "--last" }, { "--nonesuch", who, "list" }, { "--width", "5000", who, "list" } }) {
        std::string line;
        for(const std::string& s : bad) line += " " + s;

        const result r = run("", bad);
        ok("jmail" + line + " is a usage error", r.status == 2 && r.out.empty(), r.all());
    }

    result r = run("secret\n", { "imap://joe@127.0.0.1/", "list" });
    ok("nothing goes over anything but TLS", r.status == 1 && has(r.err, "only imaps://"), r.all());

    r = run("", { "imaps://joe:secret@127.0.0.1/", "list" });
    ok("a password on the command line is refused, and not said", r.status == 1 && has(r.err, "not for a command line") && !has(r.all(), "secret"), r.all());

    r = run("", { "imaps://joe@127.0.0.1:1/", "list" });
    ok("no password is said before anybody is called", r.status == 1 && has(r.err, "no password"), r.all());

    r = run("secret\n", { "imaps://joe@127.0.0.1:1/", "list" });
    ok("nobody there is one line", r.status == 1 && std::count(r.err.begin(), r.err.end(), '\n') == 1, r.all());

    ok("--help", run("", { "--help" }).status == 0);
}

static bool live() {
    std::string out, err;

    try { if(sys::run({ "dovecot", "--version" }, out, err) != 0) return false; }
    catch(std::exception&) { return false; }

    mailserver::server s;
    if(!s.start()) return false;

    std::cout << "a server:\n";

    const std::string secret = std::string(mailserver::PASSWORD) + "\n";
    const std::string at = "imaps://joe@localhost:" + std::to_string(s.tls_port) + "/";

    result r = run(secret, { at, "folders" });
    ok("its folders", r.status == 0 && r.out == "INBOX\n", r.all());

    r = run(secret, { at, "list" });
    ok("what is in one", r.status == 0 && std::count(r.out.begin(), r.out.end(), '\n') == 2 && has(r.out, "\ta@b.c\t\tone\n") && has(r.out, "\tb@c.d\t\ttwo\n"), r.all());
    ok("none of it read", has(r.out, "1\tN\t20") && has(r.out, "\n2\tN\t20"), r.all());

    const std::string one = has(r.out.substr(0, r.out.find('\n')), "\tone") ? "1" : "2", two = one == "1" ? "2" : "1";

    r = run(secret, { "--last", "1", at, "list" });
    ok("the last of them", r.out.substr(0, 2) == "2\t" && std::count(r.out.begin(), r.out.end(), '\n') == 1, r.all());

    r = run(secret, { at, "read", one });
    ok("one of them", r.status == 0 && r.out == "From: a@b.c\nSubject: one\n\nhello\n", r.all());

    r = run(secret, { at, "raw", two });
    ok("one as it came, which looks like the end of itself", r.out == mailserver::impersonating_body(), r.all());

    r = run(secret, { at, "search", "hello" });
    ok("those that say something", r.status == 0 && r.out.substr(0, 2) == one + "\t" && std::count(r.out.begin(), r.out.end(), '\n') == 1, r.all());

    r = run(secret, { at, "search", "sch\xc3\xb6n \"and\" \\" });
    ok("none of them", r.status == 0 && r.out.empty(), r.all());

    r = run(secret, { at, "search", "a\r\nA1 LOGOUT" });
    ok("words that are a command are refused", r.status == 1 && r.out.empty(), r.all());

    r = run(secret, { at, "read", "77" });
    ok("one that is not there", r.status == 1 && r.out.empty(), r.all());

    ok("and still none of it read", has(run(secret, { at, "list" }).out, one + "\tN\t"));

    r = run("wrong\n", { at, "list" });
    ok("another password is refused, and not said", r.status == 1 && r.out.empty() && has(r.err, "did not let joe in") && !has(r.err, "wrong"), r.all());

    r = run(secret, { "--folder", "no such", at, "list" });
    ok("another folder", r.status == 1 && r.out.empty(), r.all());

    r = run(secret, { "imap://joe@localhost:" + std::to_string(s.port) + "/?tls=starttls", "list" });
    ok("the same by STARTTLS", r.status == 0 && std::count(r.out.begin(), r.out.end(), '\n') == 2, r.all());

    r = run(secret, { "imaps://joe@127.0.0.1:" + std::to_string(s.tls_port) + "/", "list" });
    ok("not where the certificate is for another name", r.status == 1 && r.out.empty(), r.all());

    ::unsetenv("SSL_CERT_FILE");
    r = run(secret, { at, "list" });
    ok("nor where nobody vouches for it", r.status == 1 && r.out.empty(), r.all());

    return true;
}

int main() {
    std::cout << std::unitbuf;

    for(const char* const n : { "../jlib/apps/jmail", "./jlib/apps/jmail" }) if(jmail.empty() && std::ifstream(n)) jmail = n;

    if(jmail.empty()) {
        std::cerr << "no jmail built here\n";
        return 77;
    }

    // macOS confines nothing twice, so in a sandbox there is no box to take a
    // mail apart in, and jmail says so and does not.
    if(jlib::tests::confined()) std::cout << "this is in a sandbox, so no mail was taken apart\n";
    else in_a_file();

    arguments();

    if(!live()) std::cout << "no dovecot to start, so nothing was read from a server\n";

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << "\n";

    return failures ? 1 : 0;
}
