/* -*- mode: C++ c-basic-offset: 4  -*-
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
 *
 */
/*
 * net_http_async_server_test -- the HTTP server, served on a reactor.
 *
 * The question is the one every conversion in #4 has asked: **do the two
 * agree**.  A buffered handler never suspends, so the *same* route table is
 * registered on both servers and every request is sent to both -- a difference
 * between them is a difference in what jlib answers, which is the only thing
 * that matters to a client.
 */

#include "certificate.hh"

#include <jlib/net/http.hh>
#include <jlib/net/http_server.hh>
#include <jlib/sys/await.hh>
#include <jlib/util/URL.hh>

#include <atomic>
#include <set>
#include <mutex>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace http = jlib::net::http;
namespace sys = jlib::sys;
namespace util = jlib::util;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

/** The routes both servers get, none of which is a coroutine. */
static void furnish(http::server& s) {
    s.route("GET", "/hello", [](const http::server::Request&,
                                http::server::response& r) {
        r.status(200).type("text/plain").body("hello from jlib\n");
    });

    s.route("GET", "/echo", [](const http::server::Request& q,
                               http::server::response& r) {
        r.status(200).type("text/plain").body(q.target());
    });

    s.route("POST", "/form", [](const http::server::Request& q,
                                http::server::response& r) {
        r.status(200).type("text/plain").body(q.body());
    });

    s.route("GET", "/boom", [](const http::server::Request&,
                               http::server::response&) {
        throw std::runtime_error("a handler failed");
    });
}

/** What a client saw: everything a caller could branch on. */
struct answer {
    int status = 0;
    std::string body;
    std::string type;
    std::string connection;
    bool threw = false;

    bool operator==(const answer& o) const {
        return status == o.status && body == o.body && type == o.type &&
            connection == o.connection && threw == o.threw;
    }
};

static answer fetch(http::server& s, const std::string& path,
                    const std::string& form = "")
{
    answer a;

    try {
        const util::URL u(s.url(path));

        const util::http::Response r = form.empty()
            ? http::get(u)
            : http::post_form(u, std::map<std::string, std::string>{
                                     { "k", form } });

        a.status = r.status();
        a.body = r.body();
        a.type = util::http::fold(r.fields().get("Content-Type"));
        a.connection = util::http::fold(r.fields().get("Connection"));
    }
    catch(std::exception&) { a.threw = true; }

    return a;
}

/** One server of each, the same routes, the same requests. */
static void the_two_servers_agree() {
    std::cout << "\nthe blocking and async servers agree:\n";

    http::server blocking(0, "127.0.0.1");
    http::server async(http::server::async_t(), 0, "127.0.0.1");

    furnish(blocking);
    furnish(async);

    blocking.transport().on_error([](const std::exception&, const sys::peer&) {});
    async.transport().on_error([](const std::exception&, const sys::peer&) {});

    std::thread bt([&blocking]{ blocking.run(); });
    std::thread at([&async]{ async.run(); });

    struct probe { const char* what; const char* path; const char* form; };

    const probe probes[] = {
        { "a plain GET",                 "/hello",           "" },
        { "the target reaches the handler", "/echo?a=1&b=2",  "" },
        { "a route that does not exist", "/nope",            "" },
        { "a handler that throws",       "/boom",            "" },
        { "an encoded path separator",   "/he%2fllo",        "" },
        { "a POST with a body",          "/form",            "value" },
    };

    for(const probe& p : probes) {
        const answer a = fetch(blocking, p.path, p.form);
        const answer b = fetch(async, p.path, p.form);

        ok(std::string("  ") + p.what, a == b,
           a == b ? "" : "blocking " + std::to_string(a.status) + " \"" +
                         a.body + "\" vs async " + std::to_string(b.status) +
                         " \"" + b.body + "\"");
    }

    blocking.stop();
    async.stop();

    bt.join();
    at.join();
}

/**
 * A request head dribbled in one octet at a time.
 *
 * Where the async server differs from the blocking one: a suspension falls
 * between every pair of characters in the head, so every state of the reader
 * is crossed by a co_await.  The blocking server reads the same bytes through
 * one istream and never suspends at all.
 */
static void a_head_delivered_one_octet_at_a_time() {
    std::cout << "\na head delivered one octet at a time:\n";

    http::server s(http::server::async_t(), 0, "127.0.0.1");

    furnish(s);
    s.transport().on_error([](const std::exception&, const sys::peer&) {});

    std::thread t([&s]{ s.run(); });

    sys::socketstream c("127.0.0.1", s.port(), -1, 10.0);

    const std::string head = "GET /hello HTTP/1.1\r\nHost: x\r\n\r\n";

    for(std::size_t i = 0; i < head.size(); i++) {
        c << head[i] << std::flush;

        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    std::string status;

    std::getline(c, status);

    if(!status.empty() && status.back() == '\r') status.pop_back();

    ok("  it is answered", status == "HTTP/1.1 200 OK", status);

    s.stop();
    t.join();
}

/**
 * A slow-loris is dropped; a merely slow client is not.
 *
 * The attack is a client that dribbles a request head forever, never
 * finishing, holding a connection for nothing.  The section above shows one
 * octet at a time *works*; this shows it is bounded.
 *
 * Note what makes this possible and what would not: the blocking server's
 * io_timeout is SO_RCVTIMEO, **per operation**, so a client sending an octet
 * just inside it resets the clock every time and is never dropped.  A deadline
 * over the whole read is what refuses that, and only the async server has one.
 */
static void a_slow_loris_is_dropped() {
    std::cout << "\na slow loris is dropped:\n";

    sys::server::policy p;

    // Short, so the test is quick.  A real one is policy::io_timeout's 30s.
    p.io_timeout = 0.4;

    http::server s(http::server::async_t(), 0, "127.0.0.1",
                   sys::tls_context(), p);

    furnish(s);
    s.transport().on_error([](const std::exception&, const sys::peer&) {});

    std::thread t([&s]{ s.run(); });

    {
        sys::socketstream c("127.0.0.1", s.port(), -1, 10.0);

        const std::string head = "GET /hello HTTP/1.1\r\nHost: x\r\n\r\n";

        const auto start = std::chrono::steady_clock::now();

        // One octet every 50ms: the head needs about a second and a half, and
        // the deadline is four hundred milliseconds.
        bool broke = false;

        for(std::size_t i = 0; i < head.size(); i++) {
            c << head[i] << std::flush;

            if(!c) { broke = true; break; }

            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }

        std::string status;

        std::getline(c, status);

        const double took =
            std::chrono::duration<double>(std::chrono::steady_clock::now()
                                          - start).count();

        // Either the write failed partway or the read came back empty; both
        // mean the server let go.  What must *not* happen is a 200.
        ok("  it never gets an answer",
           status.find("200") == std::string::npos,
           broke ? "the connection broke mid-request" : "\"" + status + "\"");

        // The other way this ends is the client's own ten-second read
        // timeout, at about eleven and a half seconds; the deadline case
        // measures 0.48s.  Six sits between them (#483).
        ok("  and is let go at about the deadline", took < 6.0,
           std::to_string(took) + "s");
    }

    // The same server, a client that is slow but finishes inside the bound.
    {
        sys::socketstream c("127.0.0.1", s.port(), -1, 10.0);

        const std::string head = "GET /hello HTTP/1.1\r\nHost: x\r\n\r\n";

        // Two pieces, 100ms apart: slow, but well within four hundred.
        c << head.substr(0, 12) << std::flush;

        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        c << head.substr(12) << std::flush;

        std::string status;

        std::getline(c, status);

        if(!status.empty() && status.back() == '\r') status.pop_back();

        ok("  while a merely slow client is served",
           status == "HTTP/1.1 200 OK", status);
    }

    s.stop();
    t.join();
}

/** A streaming handler, which is the one kind that has to be written anew. */
static sys::task<void> ticker(const http::server::Request&,
                              http::server::async_responder& out)
{
    http::server::response head;

    head.status(200).type("text/event-stream");

    co_await out.begin(head);

    for(int i = 0; i < 3; i++)
        co_await out.write("data: piece " + std::to_string(i) + "\n\n");
}

static void a_streaming_handler() {
    std::cout << "\na streaming handler:\n";

    http::server s(http::server::async_t(), 0, "127.0.0.1");

    s.route("GET", "/stream", http::server::async_stream_handler(ticker));
    s.transport().on_error([](const std::exception&, const sys::peer&) {});

    std::thread t([&s]{ s.run(); });

    const util::http::Response r = http::get(util::URL(s.url("/stream")));

    ok("  it answers 200", r.status() == 200, std::to_string(r.status()));

    ok("  as an event stream",
       util::http::fold(r.fields().get("Content-Type")) == "text/event-stream",
       r.fields().get("Content-Type"));

    ok("  with no Content-Length, because it was not known",
       !r.fields().has("Content-Length"));

    ok("  and every piece arrives, in order",
       r.body() == "data: piece 0\n\ndata: piece 1\n\ndata: piece 2\n\n",
       "\"" + r.body() + "\"");

    s.stop();
    t.join();
}

/** A route for the wrong kind of server says so rather than 404ing. */
static void a_route_for_the_other_kind_of_server() {
    std::cout << "\na route for the other kind of server:\n";

    {
        http::server blocking(0, "127.0.0.1");

        blocking.route("GET", "/stream",
                       http::server::async_stream_handler(ticker));

        blocking.transport().on_error([](const std::exception&,
                                         const sys::peer&) {});

        std::thread t([&blocking]{ blocking.run(); });

        const answer a = fetch(blocking, "/stream");

        ok("  a suspending route on a blocking server is a 500",
           a.status == 500, std::to_string(a.status));

        ok("  saying which way round it is",
           a.body.find("blocking") != std::string::npos, a.body);

        blocking.stop();
        t.join();
    }

    {
        http::server async(http::server::async_t(), 0, "127.0.0.1");

        async.route("GET", "/stream",
                    [](const http::server::Request&,
                       http::server::responder& out) {
                        http::server::response r;
                        r.status(200).body("x");
                        out.send(r);
                    });

        async.transport().on_error([](const std::exception&,
                                      const sys::peer&) {});

        std::thread t([&async]{ async.run(); });

        const answer a = fetch(async, "/stream");

        ok("  and a blocking route on an async server is too",
           a.status == 500, std::to_string(a.status));

        async.stop();
        t.join();
    }
}

namespace {
    std::mutex g_where_lock;
    std::set<std::thread::id> g_handler_ran_on;
    std::thread::id g_reactor_thread;
}

/**
 * The handler runs on a worker; the I/O does not.
 *
 * Measured before this was wired up: parsing a head of eight fields is 59us
 * and serialising ten fields is 52us, against 5.85us for a hop round trip.
 * All of that was running on the thread that dispatches every other
 * connection.
 *
 * "It still works" would be just as true if the hop had been wired somewhere
 * useless, so this asserts *where* rather than *whether*.
 */
static void the_handler_runs_on_a_worker() {
    std::cout << "\nthe handler runs on a worker:\n";

    {
        std::lock_guard<std::mutex> g(g_where_lock);

        g_handler_ran_on.clear();
        g_reactor_thread = std::thread::id();
    }

    sys::server::policy p;

    p.threads = 4;

    http::server s(http::server::async_t(), 0, "127.0.0.1",
                   sys::tls_context(), p);

    s.route("GET", "/where", [](const http::server::Request&,
                                http::server::response& r) {
        {
            std::lock_guard<std::mutex> g(g_where_lock);

            g_handler_ran_on.insert(std::this_thread::get_id());
        }

        r.status(200).type("text/plain").body("ok\n");
    });

    // A streaming handler is *not* hopped -- it does its own writing -- so it
    // is the control: it must run on the reactor's thread.
    s.route("GET", "/stream-where",
            http::server::async_stream_handler(
                [](const http::server::Request&,
                   http::server::async_responder& out) -> sys::task<void> {
                    {
                        std::lock_guard<std::mutex> g(g_where_lock);

                        g_reactor_thread = std::this_thread::get_id();
                    }

                    http::server::response head;

                    head.status(200).type("text/plain");

                    co_await out.begin(head);
                    co_await out.write("ok\n");
                }));

    s.transport().on_error([](const std::exception&, const sys::peer&) {});

    std::thread t([&s]{ s.run(); });

    // Several, so more than one worker is likely to be seen.
    for(int i = 0; i < 8; i++) {
        const answer a = fetch(s, "/where");

        if(a.status != 200) { ok("  the request was served", false,
                                 std::to_string(a.status)); break; }
    }

    // The control, which pins the reactor's thread id.
    const answer c = fetch(s, "/stream-where");

    ok("  the streaming handler answered", c.status == 200,
       std::to_string(c.status));

    std::lock_guard<std::mutex> g(g_where_lock);

    ok("  the buffered handler ran somewhere", !g_handler_ran_on.empty(),
       std::to_string(g_handler_ran_on.size()) + " thread(s)");

    // The assertion.  Before this commit the handler ran on the reactor's
    // thread and this set would have contained exactly it.
    ok("  and never on the reactor's thread",
       g_handler_ran_on.find(g_reactor_thread) == g_handler_ran_on.end());

    ok("  while the streaming handler did run there",
       g_reactor_thread != std::thread::id());

    s.stop();
    t.join();
}

/**
 * A slow handler does not stop the server.
 *
 * The reason the hop is worth having, and the one the microsecond numbers
 * understate.  Parsing and serialising are the floor -- about 111us for a
 * realistic request -- but a *real* handler does milliseconds of work: a file
 * server reads a file, an application server queries something, a template
 * gets rendered.
 *
 * Without the hop all of that runs on the single thread that dispatches every
 * other connection, so four requests to a 100ms handler take four hundred
 * milliseconds and nothing else is served meanwhile.  With it they overlap.
 *
 * Asserted as a count rather than a duration: more than one request must be
 * inside the handler's sleep at the same moment.
 */
static void a_slow_handler_does_not_stop_the_server() {
    std::cout << "\na slow handler does not stop the server:\n";

    sys::server::policy p;

    p.threads = 4;

    http::server s(http::server::async_t(), 0, "127.0.0.1",
                   sys::tls_context(), p);

    // Stands in for a file read, a query, a render.  live and most count how
    // many are inside the sleep at once, which is the assertion.
    std::atomic<int> live(0);
    std::atomic<int> most(0);

    s.route("GET", "/slow", [&live, &most](const http::server::Request&,
                                           http::server::response& r) {
        const int now = ++live;

        int seen = most.load();
        while(now > seen && !most.compare_exchange_weak(seen, now))
            ;

        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        live--;

        r.status(200).type("text/plain").body("slow\n");
    });

    s.transport().on_error([](const std::exception&, const sys::peer&) {});

    std::thread t([&s]{ s.run(); });

    const int N = 4;

    std::atomic<int> answered(0);

    const auto start = std::chrono::steady_clock::now();

    {
        std::vector<std::thread> clients;

        for(int i = 0; i < N; i++) {
            clients.push_back(std::thread([&s, &answered]{
                if(fetch(s, "/slow").status == 200) ++answered;
            }));
        }

        for(std::size_t i = 0; i < clients.size(); i++) clients[i].join();
    }

    const double took =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
        .count();

    ok("  all four were served", answered.load() == N,
       std::to_string(answered.load()) + " of " + std::to_string(N));

    // Serialised on the reactor the peak is one, whatever the clock says;
    // overlapped on the pool it is more.  This used to be `took < 0.25`
    // against a measured 0.106s -- the tightest bound in the suite, 144ms of
    // slack under make -j8 -- which was this same property measured through
    // the scheduler (#483).  The time is still reported.
    ok("  and they overlapped rather than queueing", most.load() > 1,
       "peak " + std::to_string(most.load()) + ", " +
       std::to_string(took) + "s for " + std::to_string(N) +
       " x 100ms handlers");

    s.stop();
    t.join();
}

int main() {
    std::cout << std::unitbuf;

    the_two_servers_agree();
    a_head_delivered_one_octet_at_a_time();
    the_handler_runs_on_a_worker();
    a_slow_handler_does_not_stop_the_server();
    a_slow_loris_is_dropped();
    a_streaming_handler();
    a_route_for_the_other_kind_of_server();

    // What a green run does not establish.
    //
    // Interoperability.  Both ends are jlib, as net_http_server_test says of
    // itself.  net_http_live_test is where jlib's *client* meets nginx and
    // there is still no equivalent for this direction, async or not.
    //
    // Nothing about TLS on this server.  sys_async_server_test drives the
    // transport's TLS branch with a byte-stream handler; nothing here puts
    // HTTP over it.
    //
    // That a handler is bounded.  The deadline covers the *request read* and
    // is cancelled once it is in hand, so a handler that never returns holds
    // its connection until the server stops.  Bounding that is a different
    // decision -- a slow reply is not an attack -- and nothing here makes it.
    //
    // Nor that this is a defence.  It refuses one shape of abuse; there is no
    // connection rate limit, no per-address cap, and no bound on how many
    // connections one peer may open, and server.hh still says so.
    //
    // And nothing about concurrency here.  sys_async_server_test measures that
    // eight connections are in flight at once; this file has one client at a
    // time and says nothing about what happens under load.
    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    return failures ? 1 : 0;
}
