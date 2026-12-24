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

// Cookies: which are kept, and which are told to whom. RFC 6265 and the draft
// that is to replace it.

#include <jlib/net/cookies.hh>

#include <iostream>
#include <string>
#include <vector>

using jlib::net::cookies;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!good && !detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

static const std::time_t NOW = 1800000000;

/** A jar that has been told these by a URL. */
struct jar {
    cookies c;

    jar(const std::string& url, const std::vector<std::string>& all) { tell(url, all); }

    void tell(const std::string& url, const std::vector<std::string>& all, std::time_t now = NOW) {
        jlib::util::http::fields f;
        for(const std::string& s : all) f.add("Set-Cookie", s);
        c.take(url, f, now);
    }

    std::string at(const std::string& url, const std::string& from = "", bool post = false, std::time_t now = NOW) {
        return c.give(url, { post, from }, now);
    }
};

static void is(const std::string& what, const std::string& have, const std::string& want) {
    ok(what, have == want, "\"" + have + "\" and not \"" + want + "\"");
}

static void who_has_them() {
    std::cout << "\nwho has them:\n";

    jar j("https://www.example.com/a/b", { "h=1", "d=2; Domain=example.com", "p=3; Path=/a/b/c", "r=4; Path=/", "s=5; Secure; Path=/" });

    is("the host that set it, and what is under where it was", j.at("https://www.example.com/a/x"), "h=1; d=2; r=4; s=5");
    is("the longest path first", j.at("https://www.example.com/a/b/c/d"), "p=3; h=1; d=2; r=4; s=5");
    is("one for a whole domain, others in it", j.at("https://shop.example.com/a/"), "d=2");
    is("and one that does not say so, nobody else", jar("https://example.com/", { "a=1", "b=2; Domain=example.com" }).at("https://www.example.com/"), "b=2");
    is("and not somebody whose name ends like it", j.at("https://badexample.com/a/") + j.at("https://www.example.com.evil.org/a/"), "");
    is("a path is not only how it begins", j.at("https://www.example.com/ab"), "r=4; s=5");
    is("what is for a safe connection is not told to another", j.at("http://www.example.com/a/"), "h=1; d=2; r=4");

    is("nobody sets one for somebody else",
       jar("https://www.example.com/", { "a=1; Domain=other.com", "b=1; Domain=sub.www.example.com", "c=1; Domain=com", "d=1; Domain=.example.com" })
           .at("https://www.example.com/"), "d=1");
    is("nor for a country", jar("https://a.co.uk/", { "a=1; Domain=co.uk" }).at("https://b.co.uk/"), "");
    is("nor for everybody at the same place", jar("https://a.github.io/", { "a=1; Domain=github.io" }).at("https://b.github.io/"), "");
    is("which may have one of its own", jar("https://github.io/", { "a=1; Domain=github.io" }).at("https://github.io/"), "a=1");
    is("nor for a part of an address", jar("http://10.0.0.1/", { "a=1; Domain=0.0.1", "b=1" }).at("http://10.0.0.1/"), "b=1");

    std::string all;
    for(const char* const h : { "www.example.com", "example.com", "a.b.example.co.uk", "co.uk", "x.y.github.io", "localhost", "10.0.0.1", "a.b.c.de" })
        all += cookies::site(h) + " ";
    is("whose a host is", all, "example.com example.com example.co.uk co.uk y.github.io localhost 10.0.0.1 c.de ");
}

static void what_another_site_may_do() {
    std::cout << "\nwhat another site may do:\n";

    jar j("https://bank.com/", { "strict=1; SameSite=Strict", "lax=2; SameSite=Lax", "says=3", "none=4; SameSite=None; Secure" });

    is("typed, all of them", j.at("https://bank.com/pay", "", true), "strict=1; lax=2; says=3; none=4");
    is("from the site itself as well", j.at("https://bank.com/pay", "https://www.bank.com/x", true), "strict=1; lax=2; says=3; none=4");
    is("a link from another has those that are not strict", j.at("https://bank.com/", "https://evil.org/"), "lax=2; says=3; none=4");
    is("and a form from another only those that say so", j.at("https://bank.com/pay", "https://evil.org/", true), "none=4");
    is("nor one from the same, unencrypted, or from a file", j.at("https://bank.com/pay", "http://bank.com/", true) +
       j.at("https://bank.com/pay", "file:///x", true), "none=4none=4");
}

static void how_long() {
    std::cout << "\nhow long:\n";

    const std::string x = "https://x.com/";

    jar j(x, { "a=1; Max-Age=10", "b=2; Expires=Fri, 15 Jan 2027 08:00:05 GMT", "c=3; Max-Age=20; Expires=Fri, 15 Jan 2027 08:00:05 GMT", "d=4" });

    is("until they go", j.at(x), "a=1; b=2; c=3; d=4");
    is("each in its time, by its age if it says both", j.at(x, "", false, NOW + 6), "a=1; c=3; d=4");
    is("and some not until it ends", j.at(x, "", false, NOW + 1000000), "d=4");

    j.tell(x, { "d=; Max-Age=0" });
    ok("one is taken back by being past, there and then", j.c.size() == 0 && j.at(x).empty(), std::to_string(j.c.size()));

    jar k(x, { "a=1", "b=2" });
    k.tell(x, { "a=3" });
    is("one is changed where it is", k.at(x), "a=3; b=2");
    k.tell(x, { "a=4; Expires=Thu, 01 Jan 1970 00:00:00 GMT" });
    is("or taken back so", k.at(x), "b=2");
    ok("and all of them forgotten", k.c.clear() == 1 && k.at(x).empty() && k.c.size() == 0);

    std::time_t t = 0;
    std::string wrong;
    const std::time_t want = 784111777;

    for(const char* const s : { "Sun, 06 Nov 1994 08:49:37 GMT", "Sunday, 06-Nov-94 08:49:37 GMT", "Sun Nov  6 08:49:37 1994",
                                "08:49:37 6 november 1994", "Sun, 06-Nov-1994 08:49:37 UTC" })
        if(!cookies::date(s, t) || t != want) wrong += std::string(s) + "; ";

    ok("a date however it is written", wrong.empty(), wrong);
    wrong.clear();

    for(const char* const s : { "", "soon", "31 Feb 2030 00:00:00", "1 Jan 2030", "1 Jan 2030 24:00:00", "1 Jan 1600 00:00:00", "0 Jan 2030 00:00:00" })
        if(cookies::date(s, t)) wrong += std::string(s) + "; ";

    ok("and not what is none", wrong.empty(), wrong);
}

static void what_is_not_kept() {
    std::cout << "\nwhat is not kept:\n";

    const std::string s = "https://x.com/", h = "http://x.com/";

    is("one that would be a header", jar(s, { "a=1\x01", "=", "", ";x" }).at(s), "");
    is("one without a name is what it is, and the rest is trimmed", jar(s, { "only", " b = 2 3 ; Path=/" }).at(s), "only; b=2 3");
    is("one that is too long", jar(s, { "a=" + std::string(4096, 'x'), "b=1; Path=/" + std::string(2000, 'x') }).at(s), "b=1");
    is("one for a safe connection that did not come by one", jar(h, { "a=1; Secure", "b=1; SameSite=None" }).at(s), "");
    is("a name that promises what is not so",
       jar(s, { "__Secure-a=1", "__Host-b=1; Secure; Path=/; Domain=x.com", "__Host-c=1; Secure", "__Host-d=1; Secure; Path=/", "__secure-e=1; Secure" }).at(s),
       "__Host-d=1; __secure-e=1");

    jar j(s, { "a=real; Secure" });
    j.tell(h, { "a=false", "b=1" });
    is("nor one in place of a safe one", j.at(s) + "|" + j.at(h), "a=real; b=1|b=1");

    jar many(s, {});
    for(int i = 0; i < 300; i++) many.tell(s, { "n" + std::to_string(i) + "=1" });
    many.tell("https://y.org/", { "other=1" });
    ok("more than there is room for, and only of whoever has so many", many.c.size() == 181 && many.at("https://y.org/") == "other=1" &&
       many.at(s).find("n299=") != std::string::npos && many.at(s).find("n1=") == std::string::npos, std::to_string(many.c.size()));

    for(int i = 0; i < 3200; i++) many.tell("https://h" + std::to_string(i) + ".net/", { "a=1" });
    ok("nor of all together", many.c.size() == 3000, std::to_string(many.c.size()));
    ok("nor from what is not a site", jar("file:///x", { "a=1" }).c.size() == 0 && jar("nonsense", { "a=1" }).c.size() == 0);
}

int main() {
    std::cout << std::unitbuf;

    who_has_them();
    what_another_site_may_do();
    how_long();
    what_is_not_kept();

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    return failures ? 1 : 0;
}
