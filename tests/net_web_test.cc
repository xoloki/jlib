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

// A page and its stylesheets, fetched from a server in this process.

#include "httpserver.hh"

#include <jlib/net/web.hh>
#include <jlib/util/page.hh>

#include <algorithm>
#include <atomic>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <thread>

namespace web = jlib::net::web;
namespace page = jlib::util::page;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

/** What a site has: a path, and what comes back for it. */
typedef std::map<std::string, std::string> site;

static std::string path_of(const httpserver::request& r) {
    const std::size_t a = r.head.find(' ') + 1;

    return r.head.substr(a, r.head.find(' ', a) - a);
}

static httpserver::server::handler of(const site& s) {
    return [s](const httpserver::request& r) {
        const auto i = s.find(path_of(r));

        return i == s.end() ? httpserver::reply(404, "Not Found", "<p>nothing here", "Content-Type: text/html\r\n")
            : i->second;
    };
}

static std::string sent(const std::string& body, const std::string& type = "text/html", int status = 200,
                        const std::string& more = "")
{
    return httpserver::reply(status, "Whatever", body, "Content-Type: " + type + "\r\n" + more);
}

static std::string to(const std::string& where, int status = 302) {
    return httpserver::reply(status, "Elsewhere", "", "Location: " + where + "\r\n");
}

static std::string text(const web::page& p) { return page::text(page::lines(p.content, 80)); }

static std::string error_of(const std::string& url, const web::options& o = web::options()) {
    try { web::read(url, o); }
    catch(web::error& e) { return e.what(); }

    return "";
}

static int asked_for(const httpserver::server& s, const std::string& path) {
    int n = 0;

    for(const httpserver::request& r : s.requests()) if(path_of(r) == path) n++;

    return n;
}

static void a_page_and_its_stylesheets() {
    std::cout << "\na page and its stylesheets:\n";

    const std::string css = "text/css";

    httpserver::server s(of({
        { "/dir/page", sent("<base href=/styles/><title>T</title>"
                            "<link rel=stylesheet href=one.css><link rel=stylesheet href=print.css media=print>"
                            "<link rel=stylesheet href=gone.css><link rel=stylesheet href=lies.css>"
                            "<style>@import 'three.css'; .d { display: none }</style>"
                            "<p>shown<p class=a>one<p class=b>two<p class=c>three<p class=d>four<p class=e>five"
                            "<p><a href=there>link</a>") },
        { "/styles/one.css", sent("@import url(sub/two.css); .a { display: none }", css) },
        { "/styles/sub/two.css", sent("@import '../one.css'; .b { display: none }", css) },
        { "/styles/three.css", sent(".c { display: none }", css) },
        { "/styles/print.css", sent("p { display: none }", css) },
        { "/styles/lies.css", sent(".e { display: none }", "text/html") }
    }));

    web::page p = web::read(s.url("/dir/page?proxy=127.0.0.1:1"));

    // That path is not there: the query is part of what is asked for.
    ok("?proxy= in a URL is the page's own business", p.status == 404, std::to_string(p.status));

    p = web::read(s.url("/dir/page"));

    ok("what they hide is not there, the imported ones too", text(p) == "shown\n\nfive\n\nlink\n", text(p));
    ok("and links are from the base", p.content.links.size() == 1 && p.content.links[0] == s.url("/styles/there"));
    ok("one that is for printing is not fetched", asked_for(s, "/styles/print.css") == 0);
    ok("one that imports the one it is from is fetched once", asked_for(s, "/styles/one.css") == 1);
    ok("it says it is HTML", p.type == "text/html" && p.status == 200 && p.refused.empty() && !p.scripts);

    web::options o;
    o.styles = false;

    const std::size_t before = s.requests().size();

    p = web::read(s.url("/dir/page"), o);

    ok("without them it is one request, and what is in the page still counts",
       s.requests().size() == before + 1 && text(p) == "shown\n\none\n\ntwo\n\nthree\n\nfive\n\nlink\n", text(p));

    std::string many;
    for(int i = 0; i < 100; i++) many += "<link rel=stylesheet href=/" + std::to_string(i) + ".css>";

    httpserver::server t(of({ { "/", sent(many + "<p>still here") } }));

    p = web::read(t.url());

    ok("a page with a hundred gets forty", t.requests().size() == 41 && text(p) == "still here\n",
       std::to_string(t.requests().size()));
}

static void where_it_leads() {
    std::cout << "\nwhere it leads:\n";

    httpserver::server s(of({
        { "/a", to("b/c?d") },
        { "/b/c?d", to("../e", 301) },
        { "/e", sent("<p><a href=f>x</a>") },
        { "/round", to("/round") },
        { "/soon", sent("<meta http-equiv=Refresh content=\"0; URL='/e'\"><p>moved") },
        { "/later", sent("<meta http-equiv=refresh content='300; url=/e'><p>news") },
        { "/self", sent("<meta http-equiv=refresh content='0; url=/self#x'><p>self") },
        { "/file", to("file:///etc/passwd") }
    }));

    web::page p = web::read(s.url("/a#part"));

    ok("a redirect from where it is", p.url == s.url("/e#part"), p.url);
    ok("and links from where that leads", p.content.links.size() == 1 && p.content.links[0] == s.url("/f"));

    ok("one that goes round is given up on", error_of(s.url("/round")).find("redirects") != std::string::npos);
    ok("eleven requests later", asked_for(s, "/round") == 11, std::to_string(asked_for(s, "/round")));

    ok("a page that is only a redirect", web::read(s.url("/soon")).url == s.url("/e"));
    ok("but not one that reloads now and then", text(web::read(s.url("/later"))) == "news\n");
    ok("or that leads to itself", text(web::read(s.url("/self"))) == "self\n");

    ok("nothing but http and https", error_of(s.url("/file")).find("file:///etc/passwd") != std::string::npos,
       error_of(s.url("/file")));

    web::options o;
    o.https_only = true;

    const std::size_t before = s.requests().size();

    ok("and only https, if asked", !error_of(s.url("/e"), o).empty() && s.requests().size() == before);
}

static void what_may_be_connected_to() {
    std::cout << "\nwhat may be connected to:\n";

    httpserver::server inside(of({ { "/", sent("<p>secret") }, { "/x.css", sent("p { display: none }", "text/css") } }));

    const std::string there = inside.url();

    httpserver::server s(of({
        { "/", to(there) },
        { "/page", sent("<link rel=stylesheet href=" + inside.url("/x.css") + "><p>text") },
        { "/moved", sent("<meta http-equiv=refresh content='0; url=" + there + "'>") }
    }));

    ok("from this machine, anywhere", text(web::read(s.url())) == "secret\n");
    ok("a stylesheet as well", text(web::read(s.url("/page"))) == "");

    const std::size_t before = inside.requests().size();

    // Every address here is this machine's, so which is outside is said: the
    // first to be connected to, and no other.
    web::options o;

    const auto first = [&o] {
        auto n = std::make_shared<int>(0);
        o.outside = [n](const jlib::sys::address&) { return (*n)++ == 0; };
    };

    first();
    const std::string why = error_of(s.url(), o);
    ok("but not from outside", why.find("not allowed") != std::string::npos, why);
    first();
    ok("nor by a page that is only a redirect", error_of(s.url("/moved"), o).find("not allowed") != std::string::npos);
    first();
    ok("and a page is without such a stylesheet", text(web::read(s.url("/page"), o)) == "text\n");
    ok("nothing of it got there", inside.requests().size() == before);

    web::options only;
    only.allow = [](const jlib::sys::address& a) { return a.is_public(); };

    const std::size_t had = s.requests().size();

    ok("and nowhere that is not allowed at all", error_of(s.url(), only).find("127.0.0.1") != std::string::npos);
    ok("which it does not hear of", s.requests().size() == had);
}

static void a_connection_is_kept() {
    std::cout << "\na connection is kept:\n";

    std::atomic<int> connections{0}, requests{0};
    std::string elsewhere;

    // One that answers for as long as it is asked, unlike the others here.
    jlib::sys::server s(jlib::sys::listener(0, "127.0.0.1"),
                        [&](jlib::sys::socketstream& c, const jlib::sys::peer&) {
        connections++;

        try {
            for(;;) {
                httpserver::request r;
                r.head = jlib::util::http::read_head(c, 65536);
                requests++;

                const std::string path = path_of(r);

                c << (path == "/" ? sent("<link rel=stylesheet href=1.css><link rel=stylesheet href=2.css><p>text")
                      : path == "/there" ? to(elsewhere)
                      : path == "/back" ? sent("<p>secret")
                      : sent("", "text/css")) << std::flush;
            }
        }
        catch(std::exception&) {}
    });

    s.on_error([](const std::exception&, const jlib::sys::peer&) {});

    std::thread running([&s] { s.run(); });

    const std::string at = "http://127.0.0.1:" + std::to_string(s.port());

    const std::string got = text(web::read(at + "/"));

    ok("a page and two stylesheets are one connection", got == "text\n" && connections == 1 && requests == 3,
       std::to_string(connections) + " and " + std::to_string(requests));

    // Out, and back in: the way in is still open, and may not be used.
    httpserver::server out([&at](const httpserver::request&) { return to(at + "/back"); });
    elsewhere = out.url();

    int asked = 0;
    web::options o;
    o.outside = [&asked](const jlib::sys::address&) { return ++asked == 2; };

    const std::string why = error_of(at + "/there", o);

    ok("but not for coming back in from outside", why.find("not allowed") != std::string::npos && requests == 4, why);

    s.stop();
    running.join();
}

static void what_it_is_written_in() {
    std::cout << "\nwhat it is written in:\n";

    httpserver::server s(of({
        { "/sent", sent("<meta charset=big5><p>\xf0\xd2\xc9\xd7\xc5\xd4", "text/html; charset=koi8-r") },
        { "/says", sent("<meta charset=koi8-r><p>\xf0\xd2\xc9\xd7\xc5\xd4") },
        { "/not", sent("<p>caf\xe9") },
        { "/plain", sent("a <b>\n  caf\xe9 \x1b[2J\n", "text/plain") },
        { "/json", sent("{\"a\": \"<p>\"}", "application/json") },
        { "/feed", sent("<rss/>", "application/rss+xml") },
        { "/none", httpserver::reply(200, "OK", "<!doctype html><p>guessed") },
        { "/image", sent(std::string("\x89PNG\r\n\0\0", 8), "image/png") }
    }));

    ok("what it was sent as", text(web::read(s.url("/sent"))) == "Привет\n");
    ok("or what it says", text(web::read(s.url("/says"))) == "Привет\n");
    ok("or neither", text(web::read(s.url("/not"))) == "café\n");

    web::page p = web::read(s.url("/plain"));

    ok("text is only text, and can do nothing to a terminal", text(p) == "a <b>\n  café [2J\n", text(p));

    p = web::read(s.url("/json"));

    ok("JSON says that it is", page::markdown(p.content).text == "```json\n{\"a\": \"<p>\"}\n```\n",
       page::markdown(p.content).text);
    ok("a feed is there to be read", text(web::read(s.url("/feed"))) == "<rss/>\n");
    ok("what was sent as nothing is looked at", text(web::read(s.url("/none"))) == "guessed\n");
    ok("and a picture is not a page",
       error_of(s.url("/image")).find("image/png, 8 bytes") != std::string::npos, error_of(s.url("/image")));
}

static void how_much() {
    std::cout << "\nhow much:\n";

    const std::string big(3 << 20, 'x');

    httpserver::server s(of({
        { "/big", sent("<p>" + big) },
        { "/head", sent("<p>it", "text/html", 200, "Content-Security-Policy: " + std::string(20000, 'p') + "\r\n") }
    }));

    web::options o;

    ok("three megabytes are a page", web::read(s.url("/big")).content.blocks.size() == 1);

    o.most = 1 << 20;

    ok("unless they are too many", !error_of(s.url("/big"), o).empty(), error_of(s.url("/big"), o));
    ok("and a site may have a great deal to say first", text(web::read(s.url("/head"))) == "it\n");
}

static void being_refused() {
    std::cout << "\nbeing refused:\n";

    std::string about = "<title>How bot checks work</title>";
    for(int i = 0; i < 100; i++) about += "<p>Then it says: enable JavaScript and cookies to continue.";

    httpserver::server s(of({
        { "/403", sent("<p>no", "text/html", 403) },
        { "/429", sent("<p>slower", "text/html", 429) },
        { "/cf", sent("<title>Just a moment...</title><p>Enable JavaScript and cookies to continue", "text/html", 403,
                      "cf-mitigated: challenge\r\n") },
        { "/200", sent("<title>Making sure you\xe2\x80\x99re not a bot!</title><p>Loading...") },
        { "/202", sent("<p>Unfortunately, bots use us too. Please complete the CAPTCHA", "text/html", 202) },
        { "/about", sent(about) },
        { "/short", sent("<title>Notes</title><p>I had to solve a captcha today.") },
        { "/404", sent("<p>no such page", "text/html", 404) },
        { "/empty", sent("<div id=root></div><script src=/app.js></script>") },
        { "/full", sent("<script>x</script><p>" + std::string(300, 'y')) }
    }));

    const auto refused = [&s](const char* path) { return web::read(s.url(path)).refused; };

    ok("by a status", refused("/403") == "it is forbidden, 403", refused("/403"));
    ok("which there are several of", refused("/429") == "too many requests, 429", refused("/429"));
    ok("by a bot check", refused("/cf") == "a bot check, 403", refused("/cf"));
    ok("one that says it is fine", refused("/200") == "a bot check, 200", refused("/200"));
    ok("or something else", refused("/202") == "a bot check, 202", refused("/202"));
    ok("not by a page about them", refused("/about") == "");
    ok("however short", refused("/short") == "", refused("/short"));

    const web::page p = web::read(s.url("/404"));

    ok("and there not being one is something else", p.refused == "" && p.status == 404 && text(p) == "no such page\n");
    ok("a page that is all script says so", web::read(s.url("/empty")).scripts);
    ok("and one that is not does not", !web::read(s.url("/full")).scripts);
}

static void sending_a_form() {
    std::cout << "\nsending a form:\n";

    const std::string html = "Content-Type: text/html\r\n";
    std::string elsewhere;

    httpserver::server s([&](const httpserver::request& r) {
        const std::string path = path_of(r);
        const bool post = r.head.find("POST ") == 0;

        if(path == "/303") return to("/end", 303);
        if(path == "/302") return to("/end", 302);
        if(path == "/307" && post) return to("/end", 307);
        if(path == "/away") return to(elsewhere, 307);
        if(path == "/meta") return httpserver::reply(200, "OK", "<meta http-equiv=refresh content='0; url=/end'>", html);

        return httpserver::reply(200, "OK", "<p>" + r.head.substr(0, r.head.find(' ')) + " " + r.body, html);
    });

    httpserver::server other([&](const httpserver::request&) { return httpserver::reply(200, "OK", "<p>other", html); });
    elsewhere = other.url();

    ok("it gets there", text(web::send(s.url("/x"), "a=1&b=2")) == "POST a=1&b=2\n");
    ok("saying what it is", s.requests().back().head.find("Content-Type: application/x-www-form-urlencoded\r\n") != std::string::npos &&
       s.requests().back().head.find("Content-Length: 7\r\n") != std::string::npos, s.requests().back().head);
    ok("a redirect after it is only followed", text(web::send(s.url("/303"), "a=1")) == "GET\n" && text(web::send(s.url("/302"), "a=1")) == "GET\n");
    ok("and so is a page that is one", text(web::send(s.url("/meta"), "a=1")) == "GET\n");
    ok("but for one that says to send it again", text(web::send(s.url("/307"), "a=1")) == "POST a=1\n");

    std::string why;
    try { web::send(s.url("/away"), "password=1"); }
    catch(web::error& e) { why = e.what(); }

    ok("which is not done for another site", why.find("another site") != std::string::npos && other.requests().empty(), why);

    // One that takes it and says nothing. It may have done what it was asked.
    std::atomic<int> times{0};

    jlib::sys::server gone(jlib::sys::listener(0, "127.0.0.1"), [&](jlib::sys::socketstream& c, const jlib::sys::peer&) {
        jlib::util::http::read_head(c, 65536);
        times++;
    });
    gone.on_error([](const std::exception&, const jlib::sys::peer&) {});
    std::thread running([&gone] { gone.run(); });

    why.clear();
    try { web::send("http://127.0.0.1:" + std::to_string(gone.port()) + "/", "pay=1"); }
    catch(web::error& e) { why = e.what(); }

    ok("it is not sent twice, whatever comes of it", !why.empty() && times == 1, std::to_string(times));

    gone.stop();
    running.join();
}

static void keeping_cookies() {
    std::cout << "\nkeeping cookies:\n";

    const std::string html = "Content-Type: text/html\r\n";

    httpserver::server s([&](const httpserver::request& r) {
        const std::string path = path_of(r);

        // As a login goes: a cookie with a redirect, that is looked for next.
        if(path == "/login") return httpserver::reply(303, "In", "", "Location: /home\r\nSet-Cookie: who=joey; Path=/\r\nSet-Cookie: odd=\xe9; Path=/\r\n");
        if(path == "/x.css") return httpserver::reply(200, "OK", "", "Content-Type: text/css\r\nSet-Cookie: sheet=1; Path=/\r\n");

        const std::size_t at = r.head.find("Cookie: ");
        return httpserver::reply(200, "OK", "<link rel=stylesheet href=/x.css><p>[" +
                                 (at == std::string::npos ? "" : r.head.substr(at + 8, r.head.find("\r\n", at) - at - 8)) + "]", html);
    });

    web::options o;

    ok("none, unless there is somewhere to", text(web::read(s.url("/login"), o)) == "[]\n");

    o.jar = std::make_shared<jlib::net::cookies>();

    ok("one that comes with a redirect is there where it leads", text(web::send(s.url("/login"), "a=1", o)).find("[who=joey; odd=") == 0,
       text(web::send(s.url("/login"), "a=1", o)));
    ok("and after that", text(web::read(s.url("/"), o)).find("[who=joey") == 0);

    bool sheet = false;
    for(const httpserver::request& r : s.requests()) sheet = sheet || (path_of(r) == "/x.css" && r.head.find("Cookie: ") != std::string::npos);
    ok("a stylesheet has none, and leaves none", !sheet && asked_for(s, "/x.css") > 0 && o.jar->size() == 2, std::to_string(o.jar->size()));

    o.from = "https://evil.org/form?x=1";
    ok("nor has a form from somewhere else", text(web::send(s.url("/"), "pay=1", o)) == "[]\n");
    ok("which the site is told of", s.requests()[s.requests().size() - 2].head.find("Origin: https://evil.org\r\n") != std::string::npos,
       s.requests()[s.requests().size() - 2].head);
}

static void one_that_is_here_already() {
    std::cout << "\none that is here already:\n";

    httpserver::server s(of({ { "/x.css", sent(".a { display: none }", "text/css") } }));

    const std::string html = "<link rel=stylesheet href=x.css><p class=a>one<p>two";

    ok("with stylesheets that are not", text(web::read(html, "text/html", s.url("/dir/../"))) == "two\n");
    ok("or none that can be had", text(web::read(html, "", "file:///tmp/x.html")) == "one\n\ntwo\n");
    ok("nothing is nothing", text(web::read("", "", "stdin:")) == "");
}

int main() {
    std::cout << std::unitbuf;

    a_page_and_its_stylesheets();
    where_it_leads();
    what_may_be_connected_to();
    a_connection_is_kept();
    what_it_is_written_in();
    how_much();
    being_refused();
    sending_a_form();
    keeping_cookies();
    one_that_is_here_already();

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    return failures ? 1 : 0;
}
