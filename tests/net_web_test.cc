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
#include "packed.hh"

#include <jlib/net/web.hh>
#include <jlib/util/page.hh>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <functional>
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

    httpserver::server u(of({
        { "/", sent("<link rel=stylesheet href=a.css><style>@import 'c.css';</style><p class=x>x<p class=y>y") },
        { "/a.css", sent("@import 'b.css'; .x { display: block }", css) },
        { "/b.css", sent(".x { display: none } .y { display: none }", css) },
        { "/c.css", sent("@import 'b.css'; .y { display: block }", css) }
    }));

    ok("what is imported comes before what imports it, and only once", text(web::read(u.url())) == "x\n\ny\n", text(web::read(u.url())));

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
        auto n = std::make_shared<std::atomic<int> >(0);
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

                c << (path == "/" ? sent("<link rel=stylesheet href=1.css><p>text")
                      : path == "/two" ? sent("<link rel=stylesheet href=1.css><link rel=stylesheet href=2.css><p>text")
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

    ok("a page and its stylesheet are one connection", got == "text\n" && connections == 1 && requests == 2,
       std::to_string(connections) + " and " + std::to_string(requests));

    // This server sees to one connection at a time, so whoever has it has to
    // let go before the other can be heard.
    const auto start = std::chrono::steady_clock::now();
    web::read(at + "/two");
    const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();

    ok("and two of them are not waited for by each other", requests == 5 && took < 5, std::to_string(requests) + " in " + std::to_string(took));

    requests = 0;

    // Out, and back in: the way in is still open, and may not be used.
    httpserver::server out([&at](const httpserver::request&) { return to(at + "/back"); });
    elsewhere = out.url();

    int asked = 0;
    web::options o;
    o.outside = [&asked](const jlib::sys::address&) { return ++asked == 2; };

    const std::string why = error_of(at + "/there", o);

    ok("but not for coming back in from outside", why.find("not allowed") != std::string::npos && requests == 1, why);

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
    ok("what it was made of is not kept", web::read(s.url("/says")).source.empty());

    web::options o;
    o.source = true;

    ok("unless it is asked for", web::read(s.url("/says"), o).source == "<meta charset=koi8-r><p>Привет", web::read(s.url("/says"), o).source);
    ok("and of text it is the text, escapes and all", web::read(s.url("/plain"), o).source == "a <b>\n  café \x1b[2J\n");

    ok("and a picture is not a page",
       error_of(s.url("/image")).find("image/png, 8 bytes") != std::string::npos, error_of(s.url("/image")));
}

static void packed_for_the_way() {
    std::cout << "\npacked for the way:\n";

    const auto as_asked = [](const httpserver::request& r, const std::string& body, const std::string& type) {
        return r.head.find("Accept-Encoding: gzip\r\n") == std::string::npos ? sent(body, type)
            : sent(tests::packed(body), type, 200, "Content-Encoding: gzip\r\n");
    };

    httpserver::server s([&](const httpserver::request& r) {
        const std::string path = path_of(r);

        if(path == "/a.css") return as_asked(r, ".x { display: none }", "text/css");
        if(path == "/a.png") return as_asked(r, "bytes", "image/png");
        if(path == "/much") return sent(tests::a_great_deal(), "text/html", 200, "Content-Encoding: gzip\r\n");

        return as_asked(r, "<link rel=stylesheet href=a.css><p class=x>one<p>caf\xc3\xa9<img src=a.png alt=it>", "text/html; charset=utf-8");
    });

    const auto asked = [&s](const std::string& path) {
        const char* last = "never";

        for(const httpserver::request& r : s.requests())
            if(path_of(r) == path) last = r.head.find("Accept-Encoding: gzip\r\n") != std::string::npos ? "gzip" : "not";

        return last;
    };

    const std::string page = text(web::read(s.url("/")));

    ok("a page, and its stylesheet", page.find("caf\xc3\xa9") == 0 && page.find("one") == std::string::npos && asked("/") == std::string("gzip") &&
       asked("/a.css") == std::string("gzip"), page);

    // It would be undone here, and it is to be nowhere but where pictures are.
    ok("but never a picture", web::picture(s.url("/a.png"), web::page()).bytes == "bytes" && asked("/a.png") == std::string("not"));

    web::options o;
    o.most = 99999;
    const std::string why = error_of(s.url("/much"), o);
    o.most = 100000;

    ok("and how much there may be is for what comes of it", why.find("more of it") != std::string::npos && error_of(s.url("/much"), o).empty(), why);

    o.gzip = false;
    ok("or not at all", text(web::read(s.url("/"), o)) == page && asked("/") == std::string("not"));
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

    const std::string itself = "<meta name=description content='what it is about'>";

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
        { "/full", sent(itself + "<script>x</script><p>" + std::string(300, 'y')) },
        { "/says", sent(itself + "<body><div id=root></div><script src=/app.js></script><p>a menu") },
        { "/says-so", sent(itself + "<body><script src=/app.js></script><p>Here is what it is about, twice") },
        { "/quiet", sent(itself + "<body><p>hello") },
        { "/wall", sent(itself + "<title>Just a moment...</title><script src=/app.js></script>", "text/html", 403) }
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

    // Of what is there otherwise, all is as it was.
    ok("what it says of itself is in one that has nothing else", text(web::read(s.url("/says"))) == "a menu\n\nThis page says of itself: what it is about\n",
       text(web::read(s.url("/says"))));
    ok("one that is here already as well", text(web::read(itself + "<script></script>", "", "a.html")) == "This page says of itself: what it is about\n");
    ok("but not in one that has, or says it, or is only short, or is not the page", text(web::read(s.url("/full"))).find("about") == std::string::npos &&
       text(web::read(s.url("/says-so"))) == "Here is what it is about, twice\n" && text(web::read(s.url("/quiet"))) == "hello\n" &&
       web::read(s.url("/wall")).refused == "a bot check, 403" && text(web::read(s.url("/wall"))).find("about") == std::string::npos);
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

/** A server that answers several at once, and says how many it had. */
class busy {
public:
    typedef std::function<std::string(const std::string& path)> handler;

    explicit busy(handler h, int threads = 16)
        : m_handler(std::move(h)),
          m_server(jlib::sys::listener(0, "127.0.0.1"), [this](jlib::sys::socketstream& c, const jlib::sys::peer&) { serve(c); },
                   jlib::sys::tls_context(), of(threads))
    {
        m_server.on_error([](const std::exception&, const jlib::sys::peer&) {});
        m_thread = std::thread([this] { m_server.run(); });
    }

    ~busy() { m_server.stop(); m_thread.join(); }

    std::string url(const std::string& path = "/") const { return "http://127.0.0.1:" + std::to_string(m_server.port()) + path; }

    std::atomic<int> connections{0}, now{0}, most{0}, asked{0};

    /** Wait until so many are being asked for at once, and no longer than that takes. */
    void until(int n) {
        for(int i = 0; i < 1000 && most < n; i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

private:
    static jlib::sys::server::policy of(int threads) {
        jlib::sys::server::policy p;
        p.threads = (unsigned int)threads;
        return p;
    }

    void serve(jlib::sys::socketstream& c) {
        connections++;

        try {
            for(;;) {
                httpserver::request r;
                r.head = jlib::util::http::read_head(c, 65536);

                const int n = ++now;
                asked++;
                for(int was = most; n > was && !most.compare_exchange_weak(was, n); ) {}

                const std::string s = m_handler(path_of(r));
                now--;
                c << s << std::flush;
            }
        }
        catch(std::exception&) {}
    }

    handler m_handler;
    jlib::sys::server m_server;
    std::thread m_thread;
};

static void several_at_once() {
    std::cout << "\nseveral at once:\n";

    std::string links;
    for(int i = 0; i < 20; i++) links += "<link rel=stylesheet href=/" + std::to_string(i) + ".css>";

    busy* self = nullptr;

    // Each says something else of the same, and the first of them come last.
    busy s([&](const std::string& path) {
        if(path == "/") return sent(links + "<p>text");

        const int i = std::atoi(path.c_str() + 1);

        self->until(6);
        std::this_thread::sleep_for(std::chrono::milliseconds(20 - i));

        return sent(i == 19 ? "p { display: block }" : "p { display: none }", "text/css");
    });
    self = &s;

    const web::page p = web::read(s.url());

    ok("six, and no more than that", s.most == 6 && s.connections == 6, std::to_string(s.most) + " on " + std::to_string(s.connections));
    ok("each once", s.asked == 21, std::to_string(s.asked));
    ok("and what they say is in the order of the page", text(p) == "text\n", text(p));

    busy one([](const std::string& path) {
        return path == "/" ? sent("<link rel=stylesheet href=/a.css><p>text") : sent("", "text/css");
    });

    web::read(one.url());
    ok("one comes by the connection there is", one.connections == 1, std::to_string(one.connections));
}

static void the_next_page() {
    std::cout << "\nthe next page:\n";

    typedef web::shelf::clock clock;

    std::atomic<int> version{1};

    busy s([&](const std::string& path) {
        if(path == "/a.css") return sent("@import '/b.css'; .a { display: none }", "text/css");
        if(path == "/b.css") return sent(version == 1 ? ".b { display: none }" : "", "text/css");
        if(path == "/gone.css") return httpserver::reply(404, "No", "", "Content-Type: text/css\r\n");
        return sent("<link rel=stylesheet href=/a.css><link rel=stylesheet href=/gone.css><p class=a>a<p class=b>b<p>c");
    });

    web::options o;
    o.sheets = std::make_shared<web::shelf>();

    ok("the first has all it asks for", text(web::read(s.url("/1"), o)) == "c\n" && s.asked == 4 && o.sheets->size() == 2,
       std::to_string(s.asked) + ", " + std::to_string(o.sheets->size()));

    version = 2;
    ok("the next only what was not there", text(web::read(s.url("/2"), o)) == "c\n" && s.asked == 6, std::to_string(s.asked));

    o.afresh = true;
    ok("unless it is asked for again", text(web::read(s.url("/2"), o)) == "b\n\nc\n" && s.asked == 10, std::to_string(s.asked));

    // The page is outside, by its being the first that is connected to, and what
    // is on the shelf was had by somebody who is not.
    web::options p;
    p.sheets = o.sheets;
    auto n = std::make_shared<std::atomic<int> >(0);
    p.outside = [n](const jlib::sys::address&) { return (*n)++ == 0; };

    httpserver::server elsewhere([&](const httpserver::request&) { return sent("<link rel=stylesheet href=" + s.url("/a.css") + "><p class=a>a"); });

    ok("what somebody here had is not for somebody there", text(web::read(elsewhere.url(), p)) == "a\n");

    // A page of ours has a stylesheet from outside, and that asks for one of ours.
    httpserver::server inside(of({ { "/secret.css", sent("p { display: none }", "text/css") } }));
    httpserver::server far(of({ { "/far.css", sent("@import '" + inside.url("/secret.css") + "';", "text/css") } }));
    httpserver::server mine(of({ { "/", sent("<link rel=stylesheet href=" + far.url("/far.css") + "><p>text") } }));

    web::options q;
    auto k = std::make_shared<std::atomic<int> >(0);
    q.outside = [k](const jlib::sys::address&) { return (*k)++ == 1; };

    ok("nor is what a stylesheet from there asks for from here", text(web::read(mine.url(), q)) == "text\n" && inside.requests().empty() &&
       far.requests().size() == 1, std::to_string(inside.requests().size()));

    web::shelf few(100);
    const auto of = [](std::size_t bytes) {
        auto x = std::make_shared<web::sheet>();
        x->text = std::string(bytes, 'x');
        return x;
    };
    const clock::time_point now = clock::now();

    few.put("a", of(40), now);
    few.put("b", of(40), now);
    few.find("a", now);
    few.put("c", of(40), now);
    ok("there is room for so much, and the longest unused go", few.find("a", now) && !few.find("b", now) && few.find("c", now) && few.size() == 2);
    few.put("d", of(101), now);
    few.put("a", of(60), now);
    ok("or do not come, and one is there once", few.size() == 2 && !few.find("d", now) && few.find("a", now)->text.size() == 60);
    ok("for ten minutes", few.find("a", now + std::chrono::minutes(9)) && !few.find("a", now + std::chrono::minutes(10)) && few.size() == 1);
}

/** Something, and then a byte at a time for as long as anybody listens. */
class dripping {
public:
    explicit dripping(std::function<std::string(const std::string& path)> first)
        : m_server(jlib::sys::listener(0, "127.0.0.1"), [this, first](jlib::sys::socketstream& c, const jlib::sys::peer&) {
              try {
                  httpserver::request r;
                  r.head = jlib::util::http::read_head(c, 65536);
                  c << first(path_of(r)) << std::flush;

                  for(int i = 0; i < 3000 && c && !m_enough; i++) {
                      c << 'x' << std::flush;
                      std::this_thread::sleep_for(std::chrono::milliseconds(10));
                  }
              }
              catch(std::exception&) {}
          }, jlib::sys::tls_context(), several())
    {
        m_server.on_error([](const std::exception&, const jlib::sys::peer&) {});
        m_thread = std::thread([this] { m_server.run(); });
    }

    ~dripping() { m_enough = true; m_server.stop(); m_thread.join(); }

    std::string url(const std::string& path = "/") const { return "http://127.0.0.1:" + std::to_string(m_server.port()) + path; }

private:
    static jlib::sys::server::policy several() {
        jlib::sys::server::policy p;
        p.threads = 4;
        return p;
    }

    std::atomic<bool> m_enough{false};
    jlib::sys::server m_server;
    std::thread m_thread;
};

static void no_longer_than_that() {
    std::cout << "\nno longer than that:\n";

    const std::string ok200 = "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n";

    dripping s([&](const std::string& path) {
        if(path == "/head") return std::string("HTTP/1.1 200 OK\r\nX-Slow: ");
        if(path == "/length") return ok200 + "Content-Length: 1000000\r\n\r\n<p>";
        if(path == "/x.css") return std::string("HTTP/1.1 200 OK\r\nContent-Type: text/css\r\n\r\np { display: none } ");
        return ok200 + "\r\n<p>";
    });

    web::options o;
    o.overall = 0.5;

    const auto start = std::chrono::steady_clock::now();
    const auto took = [&start] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(); };

    std::string bad;
    for(const char* const p : { "/head", "/length", "/body" }) {
        const std::string e = error_of(s.url(p), o);
        if(e.find("took more than") == std::string::npos) bad += std::string(p) + ": " + e + "; ";
    }

    ok("a server that goes on for ever, in its head or its body, however long that is to be", bad.empty() && took() < 6, bad + std::to_string(took()));

    // The page comes at once, and its stylesheet does not.
    httpserver::server t(of({ { "/", sent("<link rel=stylesheet href=" + s.url("/x.css") + "><p>text") }, { "/quick", sent("<p>quick") } }));

    o.sheets = std::make_shared<web::shelf>();
    ok("a page is had without the stylesheet that is late, and half of that is not kept", text(web::read(t.url(), o)) == "text\n" && o.sheets->size() == 0);
    ok("and one that is quick is not hurried", text(web::read(t.url("/quick"), o)) == "quick\n");

    web::options p;
    p.cut = std::make_shared<jlib::sys::cutoff>();

    std::thread stop([&p] {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        p.cut->cut();
    });

    const std::string e = error_of(s.url("/body"), p);
    stop.join();
    ok("nor has anybody to wait for that", e.find("was stopped") != std::string::npos, e);
}

static void only_their_own() {
    std::cout << "\nonly their own:\n";

    const std::string css = "text/css";

    httpserver::server far(of({ { "/x.css", sent(".far { display: none }", css) }, { "/y.css", sent(".led { display: none }", css) } }));

    // The same machine by another name, which is another site.
    const std::string there = "http://localhost:" + std::to_string(far.port());

    httpserver::server s(of({
        { "/", sent("<link rel=stylesheet href=/own.css><link rel=stylesheet href=" + there + "/x.css><link rel=stylesheet href=/led.css>"
                    "<style>.in { display: none }</style><p class=own>own<p class=far>far<p class=led>led<p class=imp>imp<p class=in>in<p>text") },
        { "/own.css", sent("@import '" + there + "/z.css'; .own { display: none }", css) },
        { "/led.css", to(there + "/y.css") }
    }));

    web::options o;
    o.sheets = std::make_shared<web::shelf>();

    ok("from anywhere, if nobody says", text(web::read(s.url(), o)) == "imp\n\ntext\n", text(web::read(s.url(), o)));

    const std::size_t had = far.requests().size();

    o.own_styles = true;

    ok("or none from elsewhere: linked to, imported, led to or kept from before", text(web::read(s.url(), o)) == "far\n\nled\n\nimp\n\ntext\n",
       text(web::read(s.url(), o)));
    o.afresh = true;
    web::read(s.url(), o);
    ok("which do not hear of it", far.requests().size() == had, std::to_string(far.requests().size() - had));

    // Fifty of somebody else's, and twelve of its own, by several connections.
    std::string many, all;
    for(int i = 0; i < 50; i++) many += "<link rel=stylesheet href=" + there + "/" + std::to_string(i) + ".css>";
    for(int i = 0; i < 12; i++) {
        many += "<link rel=stylesheet href=/" + std::to_string(i) + ".css>";
        all += "<p class=c" + std::to_string(i) + ">" + std::to_string(i);
    }

    busy* self = nullptr;
    busy b([&](const std::string& path) {
        if(path == "/") return sent(many + all + "<p>text");
        self->until(3);
        return sent(".c" + std::to_string(std::atoi(path.c_str() + 1)) + " { display: none }", css);
    });
    self = &b;

    ok("and its own are all there, however many others there are", text(web::read(b.url(), o)) == "text\n" && b.most >= 3,
       text(web::read(b.url(), o)));
}

static void a_picture() {
    std::cout << "\na picture:\n";

    httpserver::server s([&](const httpserver::request& r) {
        const std::string path = path_of(r);
        if(path == "/moved.png") return to("/a.png");
        if(path == "/big.png") return httpserver::reply(200, "OK", std::string(3000000, 'x'), "Content-Type: image/png\r\n");
        if(path == "/a%1b%5bb%20c.jpg") return httpserver::reply(200, "OK", "bytes", "Content-Type: image/jpeg; q=1\r\n");
        if(path == "/w.webp") return httpserver::reply(200, "OK", "bytes", "Content-Type: image/webp\r\n");
        if(path == "/g.gif") return httpserver::reply(200, "OK", "bytes", "Content-Type: image/gif\r\n");
        if(path == "/no.png") return httpserver::reply(404, "No", "<p>words", "Content-Type: image/png\r\n");
        if(path == "/a.png") return httpserver::reply(200, "OK", "bytes", "Content-Type: image/png\r\nSet-Cookie: seen=1; Path=/\r\n");
        return httpserver::reply(404, "No", "");
    });

    web::options o;
    o.jar = std::make_shared<jlib::net::cookies>();
    jlib::util::http::fields f;
    f.add("Set-Cookie", "who=joey; Path=/");
    o.jar->take(s.url(), f);
    o.own_styles = true;

    const web::file p = web::picture(s.url("/moved.png"), web::page(), o);

    ok("it is what is there, wherever that leads", p.bytes == "bytes" && p.type == "image/png" && p.url == s.url("/a.png"));

    bool cookie = false, kinds = true;
    for(const httpserver::request& r : s.requests()) {
        cookie = cookie || r.head.find("Cookie:") != std::string::npos;
        kinds = kinds && r.head.find("Accept: image/png,image/jpeg;q=0.9,image/webp;q=0.8\r\n") != std::string::npos;
    }
    ok("with no cookies, and leaving none, and saying which kinds are wanted", !cookie && kinds && o.jar->size() == 1);

    const auto why = [&](const std::string& url, const web::page& from) {
        try { web::picture(url, from, o); }
        catch(web::error& e) { return std::string(e.what()); }
        return std::string();
    };

    ok("one that is not there", why(s.url("/b.png"), web::page()).find("404") != std::string::npos);

    // One that is gone to as a page is one with that in it, and is not read.
    web::options small = o;
    small.pictures = true;
    small.most = 1000;

    const web::page is = web::read(s.url("/big.png#x"), small);
    ok("a link to one leads to it, however large, and what it is", is.content.pictures.size() == 1 && is.content.pictures[0].url == s.url("/big.png") &&
       is.type == "image/png" && is.status == 200 && text(is).find("big.png") != std::string::npos && text(is).find("image/png, 3 MB") != std::string::npos,
       text(is));
    const web::page odd = web::read(s.url("/a%1b%5bb%20c.jpg"), small);
    ok("and its name is not for the terminal to obey", odd.content.title == "a[b c.jpg", odd.content.title);

    const auto page_why = [&](const std::string& url, const web::options& with) {
        try { web::read(url, with); }
        catch(web::error& e) { return std::string(e.what()); }
        return std::string();
    };

    ok("but not if nobody can show it, or it is another kind", page_why(s.url("/a.png"), o).find("not something to read") != std::string::npos &&
       page_why(s.url("/g.gif"), small).find("image/gif") != std::string::npos);
    ok("a WebP being one of those, wherever it is", web::read(s.url("/w.webp"), small).type == "image/webp" &&
       web::read(std::string("RIFF\x0c\0\0\0WEBPVP8 ", 16), "", "a.webp", small).type == "image/webp");
    ok("nor what is an error", page_why(s.url("/no.png"), small).find("not something to read") != std::string::npos, page_why(s.url("/no.png"), small));

    small.most_picture = 1000;
    bool large = false;
    try { web::picture(s.url("/big.png"), web::page(), small); }
    catch(web::error&) { large = true; }
    small.most_picture = 4000000;
    ok("and one may be so large and no larger, whatever a page may be", large && web::picture(s.url("/big.png"), web::page(), small).bytes.size() == 3000000);

    web::page far;
    far.outside = true;
    const std::size_t before = s.requests().size();
    ok("a page from outside may not have one from here", why(s.url("/a.png"), far).find("not allowed") != std::string::npos && s.requests().size() == before,
       why(s.url("/a.png"), far));

    o.outside = [](const jlib::sys::address&) { return true; };
    ok("and a page says whether it is", web::read(s.url("/"), o).outside && !web::read(s.url("/")).outside);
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
    packed_for_the_way();
    how_much();
    being_refused();
    sending_a_form();
    a_picture();
    keeping_cookies();
    several_at_once();
    the_next_page();
    no_longer_than_that();
    only_their_own();
    one_that_is_here_already();

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    return failures ? 1 : 0;
}
