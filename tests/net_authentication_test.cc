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

// Authentication-Results, RFC 8601: what a server found of where a mail is from.

#include <jlib/net/authentication.hh>

#include <iostream>
#include <string>

using jlib::net::authentication;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!good && !detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

/** All of one: "by|method=value header.from=x|...", or "no". */
static std::string read(const std::string& s) {
    authentication a;
    if(!authentication::parse(s, a)) return a.by.empty() && a.results.empty() ? "no" : "no, and something of it";

    std::string out = a.by;
    for(const authentication::result& r : a.results) {
        out += "|" + r.method + "=" + r.value;
        for(const auto& [k, v] : r.about) out += " " + k + "=" + v;
    }

    return out;
}

static void same(const std::string& what, const std::string& s, const std::string& want) { ok(what, read(s) == want, read(s)); }

int main() {
    std::cout << "as the RFC has them:\n";

    // Appendix B.
    same("nothing was checked", " example.org 1; none", "example.org");
    same("one", " example.com;\r\n          spf=pass smtp.mailfrom=example.net", "example.com|spf=pass smtp.mailfrom=example.net");
    same("several", " example.com;\r\n auth=pass (cram-md5) smtp.auth=sender@example.net;\r\n spf=pass smtp.mailfrom=example.net",
         "example.com|auth=pass smtp.auth=sender@example.net|spf=pass smtp.mailfrom=example.net");
    same("with comments wherever they may be", " foo.example.net (foobar) 1 (baz);\r\n    dkim (Because I like it) / 1 (One yay) = (wait for it) fail\r\n"
         "      policy (A dot can go here) . (like that) expired\r\n    (this surprised me) = (as I wasn't expecting it) 1362471462",
         "foo.example.net|dkim=fail policy.expired=1362471462");
    same("a reason, in quotes", " example.com; dkim=fail reason=\"bad; signature\" header.d=mail-router.example.net",
         "example.com|dkim=fail header.d=mail-router.example.net reason=bad; signature");

    std::cout << "\nas they are written:\n";

    same("what is not a token", " mx.google.com;\r\n       dkim=pass header.i=@example.com header.s=s1 header.b=\"Ab/c+d=\";\r\n"
         "       spf=pass (google.com: domain of a+b=c@mail.example.com designates 192.0.2.1 as permitted sender) smtp.mailfrom=\"a+b=c@mail.example.com\";\r\n"
         "       dmarc=pass (p=REJECT sp=REJECT dis=NONE) header.from=example.com",
         "mx.google.com|dkim=pass header.b=Ab/c+d= header.i=@example.com header.s=s1|spf=pass smtp.mailfrom=a+b=c@mail.example.com|dmarc=pass header.from=example.com");
    same("nor in quotes", " x; dkim=pass header.b=Ab/c+d= header.d=e.example", "x|dkim=pass header.b=Ab/c+d= header.d=e.example");
    same("in capitals", " MX.Example.Com; DMARC=Pass Header.From=Example.Com", "mx.example.com|dmarc=pass header.from=Example.Com");
    same("a value that is not there", " x; spf=none smtp.mailfrom=; dmarc=fail header.from=y", "x|spf=none smtp.mailfrom=|dmarc=fail header.from=y");
    same("a \";\" at the end", " x; spf=none;", "x|spf=none");
    same("a method that begins like none", " x; none-such=pass", "x|none-such=pass");

    std::cout << "\nas somebody would like them to be:\n";

    same("what is in quotes stays there", " x; spf=pass smtp.mailfrom=\"a; dmarc=pass header.from=bank.example\"@evil.example",
         "x|spf=pass smtp.mailfrom=a; dmarc=pass header.from=bank.example@evil.example");
    same("with quotes in it", " x; spf=pass smtp.mailfrom=\"a\\\"; dmarc=pass\"@evil.example", "x|spf=pass smtp.mailfrom=a\"; dmarc=pass@evil.example");
    same("and what is in a comment", " x; spf=pass (domain of \"a(;\\) dmarc=pass\"@evil.example ;) b) smtp.mailfrom=c", "x|spf=pass smtp.mailfrom=c");

    for(const std::string& s : { std::string(), std::string(" "), std::string(";"), std::string(" x; dmarc"), std::string(" x; dmarc="), std::string(" x; =pass"), std::string(" x dmarc=pass"),
                                 std::string(" x; dmarc=pass (never ended"), std::string(" x; dmarc=pass header.from=\"never ended"), std::string(" x; dmarc=pass) y"),
                                 std::string(" x; dmarc=pass\0y", 15), " x; " + std::string(100000, '('), " x; dmarc=pass header.from=" + std::string(20000, 'y') })
        ok("nothing of one that is none: " + s.substr(0, 40), read(s) == "no", read(s).substr(0, 200));

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures << " failure(s)\n";

    return failures ? 1 : 0;
}
