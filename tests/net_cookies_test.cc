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

#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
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

// ---------------------------------------------------------------------------

/** Where they are kept, that a test can look into. */
struct drawer : cookies::keeper {
    std::map<std::string, std::string> all;
    int asked = 0, put_there = 0;
    std::string wrong;                          ///< with what to fail, if with anything
    std::function<void()> meanwhile;            ///< what happens while it is at work

    std::vector<std::string> sites() override {
        std::vector<std::string> s;
        for(const auto& one : all) s.push_back(one.first);
        return s;
    }

    std::string get(const std::string& site) override { asked++; const std::string s = all.at(site); work(); return s; }
    void put(const std::string& site, const std::string& what) override { put_there++; work(); all[site] = what; }
    void forget(const std::string& site) override { all.erase(site); }

    void work() {
        if(meanwhile) { const auto m = meanwhile; meanwhile = nullptr; m(); }
        if(!wrong.empty()) throw std::runtime_error(wrong);
    }
};

static const std::string SITE = "https://www.example.com/a/b";
static const std::string FIRST = "jlib cookies 1 1800000000\n";

static void from_one_time_to_the_next() {
    std::cout << "\nfrom one time to the next:\n";

    const auto d = std::make_shared<drawer>();
    const auto jar_with = [&d](jar& j) -> jar& { j.c.keep_with(d); return j; };

    const std::vector<std::string> said = { "in=joey; Path=/; Secure; HttpOnly", "look=dark; Domain=example.com; Path=/; Max-Age=86400000", "here=1; SameSite=Strict",
                                            "gone=1; Max-Age=0" };

    jar a("https://other.org/", { "o=1" });
    jar_with(a);
    a.at(SITE);
    a.tell(SITE, said);
    a.tell("http://www.example.com/a/", { "plain=1" });

    ok("nothing is kept by itself", d->all.empty() && a.c.remembered().empty() && a.c.keeps());
    ok("and then what one site has said by https", a.c.remember(SITE, NOW) == 3 && d->all.size() == 1 && d->all.count("example.com") &&
       d->all["example.com"].find("plain") == std::string::npos && d->all["example.com"].find("o=1") == std::string::npos, d->all["example.com"]);
    is("from there on they go nowhere by http", a.at("http://www.example.com/a/b"), "plain=1");
    a.tell("http://www.example.com/", { "look=evil; Domain=example.com; Path=/", "in=; Path=/; Max-Age=0" });
    is("nor can what comes by that take their place", a.at(SITE), "here=1; plain=1; in=joey; look=dark");
    a.tell(SITE, { "later=1; Path=/" });
    is("one that the site gives after that as well", a.at("http://www.example.com/a/b"), "plain=1");
    a.tell(SITE, { "later=; Path=/; Max-Age=0" });
    ok("one from a path that cannot be said is not kept", [&d] {
        jar odd("https://semi.example.net/a;b/c", { "a=1" });
        odd.c.keep_with(d);
        return odd.at("https://semi.example.net/a;b/d") == "a=1" && odd.c.remember("https://semi.example.net/", NOW) == 0;
    }());
    ok("which is not what a page over http can say", a.c.remember("http://www.example.com/", NOW) == 0 && a.c.remember("https://nothing.example.net/", NOW) == 0);

    jar b("https://x.org/", {});
    jar_with(b);

    ok("it is not looked at for anybody else, nor over http", b.at("https://other.org/").empty() && b.at("http://www.example.com/").empty() && d->asked == 0);
    is("the next time it is as it was", b.at(SITE, "", false, NOW + 1000), "here=1; in=joey; look=dark");
    is("and what each says of itself still holds", b.at("https://shop.example.com/", "", false, NOW + 1000) + "|" + b.at(SITE, "https://evil.org/", false, NOW + 1000),
       "look=dark|in=joey; look=dark");
    is("but none of it goes over http, whatever it said", b.at("http://www.example.com/a/b"), "");
    ok("it is asked for once", d->asked == 1);

    // From here on it is the site's to change.
    const int before = d->put_there;
    b.tell(SITE, {}, NOW + 1000);
    ok("that there was a visit is written down", d->put_there == before + 1);
    b.tell(SITE, {}, NOW + 2000);
    b.tell(SITE, { "in=joey; Path=/; Secure" }, NOW + 2000);
    ok("and not again for every page", d->put_there == before + 1);
    b.tell(SITE, { "in=other; Path=/" }, NOW + 3000);
    ok("what it changes is changed there", d->all["example.com"].find("in=other") != std::string::npos && d->all["example.com"].find("joey") == std::string::npos);

    b.tell("http://www.example.com/", { "in=evil; Path=/", "new=evil" }, NOW + 3000);
    b.tell(SITE, { "x=1" }, NOW + 3000);
    ok("but not by http", d->all["example.com"].find("evil") == std::string::npos, d->all["example.com"]);

    b.tell(SITE, { "in=; Path=/; Max-Age=0", "x=; Max-Age=0", "here=; Max-Age=0", "look=; Domain=example.com; Path=/; Max-Age=0" }, NOW + 4000);
    ok("and when it has taken them all back it is not remembered", d->all.empty() && b.c.remembered().empty());
    b.tell(SITE, { "in=again; Path=/" }, NOW + 5000);
    ok("nor again, unless somebody says so", d->all.empty());
}

static void not_for_ever() {
    std::cout << "\nnot for ever:\n";

    const std::time_t day = 24 * 60 * 60;
    const std::string both = FIRST + "www.example.com - s=1; Path=/\nwww.example.com " + std::to_string(NOW + 10 * day) + " t=2; Path=/\n";

    const auto after = [&both](std::time_t t, std::string* why = nullptr, bool* still = nullptr, const std::string& what = "") {
        const auto d = std::make_shared<drawer>();
        d->all["example.com"] = what.empty() ? both : what;

        jar j("https://x.org/", {});
        j.c.keep_with(d);

        const std::string s = j.at(SITE, "", false, t);
        if(why) *why = j.c.trouble();
        if(still) *still = d->all.count("example.com");
        return s;
    };

    std::string why;
    bool still = false;

    is("one that has a time goes then, and one that has none stays", after(NOW + 9 * day) + "|" + after(NOW + 11 * day), "s=1; t=2|s=1");
    is("until nobody has been there for thirty days", after(NOW + 30 * day, &why, &still), "s=1");
    ok("  and then it is there no longer", after(NOW + 30 * day + 1, &why, &still).empty() && !still && why.find("thirty days") != std::string::npos, why);
    ok("nor from a time that has not been", after(NOW - 2 * day, &why, &still).empty() && !still);

    jar j(SITE, { "long=1; Expires=Fri, 01 Jan 2100 00:00:00 GMT; Path=/" });
    const auto d = std::make_shared<drawer>();
    j.c.keep_with(d);
    j.c.remember(SITE, NOW);
    ok("no longer than any may last", after(NOW, nullptr, nullptr, d->all["example.com"]) == "long=1");
}

static void a_strangers_word() {
    std::cout << "\na stranger's word:\n";

    // Anybody can put something where these are kept.
    const auto of = [](const std::string& what, std::string* why = nullptr, const std::string& at = SITE) {
        const auto d = std::make_shared<drawer>();
        d->all["example.com"] = what;

        jar j("https://x.org/", {});
        j.c.keep_with(d);

        const std::string s = j.at(at) + "|" + j.at("https://other.org/") + "|" + j.at("http://www.example.com/");
        if(why) *why = j.c.trouble();

        // It is not there to be written over by what comes of that either.
        j.tell(SITE, { "n=1" });
        if(why && d->all["example.com"] != what) *why += " WRITTEN OVER";
        return s;
    };

    std::string why;

    is("what is as it should be", of(FIRST + "example.com - a=1; Path=/; Domain=example.com\n"), "a=1||");
    is("is not for http, whoever says so", of(FIRST + "www.example.com - a=1; Path=/\n"), "a=1||");
    is("nor for another site by its domain", of(FIRST + "www.example.com - a=1; Path=/; Domain=other.org\nwww.example.com - b=2; Path=/; Domain=com\n"), "||");

    for(const std::string& bad : { std::string(), std::string("jlib cookies 2 1800000000\n"), std::string("jlib cookies 1 1800000000"), std::string("jlib cookies 1 -5\n"),
                                   std::string("jlib cookies 1 99999999999999999999\n"), FIRST + "other.org - a=1; Path=/\n", FIRST + "www.example.com a=1\n", FIRST + "x\n",
                                   FIRST + "www.example.com 12x a=1; Path=/\n", FIRST + "WWW.example.com - a=1\n", FIRST + "joey@www.example.com - a=1\n",
                                   FIRST + "www.example.com/x - a=1\n", FIRST + "www.example.com - good=1; Path=/\nother.org - a=1\n", FIRST + "\n" }) {
        is("  not this", of(bad, &why), "||");
        ok("  and it is said, and let be", why.find("could not be had") != std::string::npos && why.find("WRITTEN") == std::string::npos, why);
    }

    is("nor a header in the middle of one", of(FIRST + "www.example.com - a=1\r; Path=/\nwww.example.com - b=2; Path=/\n"), "b=2||");
}

static void when_it_cannot() {
    std::cout << "\nwhen it cannot:\n";

    const auto d = std::make_shared<drawer>();
    d->all["example.com"] = FIRST + "www.example.com - in=joey; Path=/\n";
    d->wrong = "the user said no";

    jar j("https://x.org/", {});
    j.c.keep_with(d);

    ok("somebody who says no is nobody there", j.at(SITE).empty());
    const std::string why = j.c.trouble();
    ok("which is said once", why.find("example.com") != std::string::npos && why.find("said no") != std::string::npos && j.c.trouble().empty(), why);

    d->wrong.clear();
    j.tell(SITE, { "in=nobody; Path=/" });
    ok("and what comes of that does not take the place of it", d->all["example.com"].find("joey") != std::string::npos && j.at(SITE) == "in=nobody" && d->asked == 1);

    j.c.clear();
    ok("until all is forgotten here, and it can be asked for again", j.at(SITE) == "in=joey" && d->asked == 2);

    d->wrong = "locked";
    j.tell(SITE, { "in=newer; Path=/" });
    ok("one that cannot be put is said", j.c.trouble().find("locked") != std::string::npos && j.at(SITE) == "in=newer");
    d->wrong.clear();
    j.tell(SITE, {});
    ok("and is put the next time", d->all["example.com"].find("in=newer") != std::string::npos);
}

static void forgetting() {
    std::cout << "\nforgetting:\n";

    const auto d = std::make_shared<drawer>();
    jar j(SITE, { "in=joey; Path=/" });
    j.c.keep_with(d);
    j.tell("https://other.org/", { "o=1; Path=/" });
    j.c.remember(SITE, NOW);
    j.c.remember("https://other.org/", NOW);

    j.c.forget("example.com");
    ok("one, here and there, and not the other", j.at(SITE).empty() && j.at("https://other.org/") == "o=1" && d->all.size() == 1 && d->all.count("other.org"));

    j.c.clear();
    j.tell("https://other.org/", {});
    ok("what is only here, and it is had again", d->all.count("other.org") && j.at("https://other.org/") == "o=1");

    // While it is being put there, or had from there: whoever said to forget it
    // has the last word.
    d->meanwhile = [&j] { j.c.forget("other.org"); };
    j.tell("https://other.org/", { "o=2; Path=/" });
    ok("while it is being put there", d->all.empty() && j.c.remembered().empty() && j.at("https://other.org/").empty());

    // All that is here, while one is being put there: that is not the site's
    // having taken it back.
    d->all["example.com"] = FIRST + "www.example.com - in=joey; Path=/\n";
    j.c.clear();
    j.at(SITE);
    d->meanwhile = [&j] { j.c.clear(); };
    j.tell(SITE, { "in=newer; Path=/" });
    j.tell(SITE, {});
    ok("nor is what is there lost by what is here being cleared", d->all.count("example.com") && j.at(SITE) == "in=newer", d->all["example.com"]);

    d->all["example.com"] = FIRST + "www.example.com - in=joey; Path=/\n";
    j.c.clear();
    d->meanwhile = [&j] { j.c.forget("example.com"); };
    ok("and while it is being had", j.at(SITE).empty() && d->all.empty());

    d->all["example.com"] = FIRST + "www.example.com - in=joey; Path=/\n";
    j.c.clear();
    bool refused = false;
    d->meanwhile = [&j, &refused] {
        std::thread([&j, &refused] { try { j.c.remember(SITE, NOW); } catch(std::exception&) { refused = true; } }).join();
    };
    ok("whoever is at the keys is not kept waiting", j.at(SITE) == "in=joey" && refused);
}

int main() {
    std::cout << std::unitbuf;

    who_has_them();
    what_another_site_may_do();
    how_long();
    what_is_not_kept();
    from_one_time_to_the_next();
    not_for_ever();
    a_strangers_word();
    when_it_cannot();
    forgetting();

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    return failures ? 1 : 0;
}
