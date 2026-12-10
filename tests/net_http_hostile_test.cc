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

/**
 * Hostile input: what #240 found by sending it.
 *
 * Raw bytes rather than net::http::request, because a correct client cannot
 * send most of what is below -- that is the point of sending it.
 *
 * Everything here runs against both servers.  The two dispatch functions share
 * no code, so a check present in one and missing from the other is the shape
 * of bug this file exists to catch.
 */

#include <jlib/net/http_server.hh>
#include <jlib/sys/socketstream.hh>

#include <cstdio>
#include <iostream>
#include <sstream>
#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <vector>
#include <sys/stat.h>
#include <unistd.h>

using namespace jlib;
using namespace jlib::net;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

struct running {
    http::server& s;
    std::thread th;

    explicit running(http::server& server)
        : s(server), th([&server]{ server.run(); }) {}

    ~running() {
        s.stop();

        if(th.joinable()) th.join();
    }

    running(const running&) = delete;
    running& operator=(const running&) = delete;
};

/** A tree with something worth stealing outside the root, and inside it. */
struct tree {
    std::string base;
    std::string root;

    std::string other;

    tree() {
        char pattern[] = "/tmp/jlib_hostile_XXXXXX";

        base = ::mkdtemp(pattern);
        root = base + "/www";
        other = base + "/other";

        ::mkdir(root.c_str(), 0755);
        ::mkdir((root + "/private").c_str(), 0755);
        ::mkdir(other.c_str(), 0755);

        write(root + "/page.html", "<h1>x</h1>\n");
        write(root + "/private/key.txt", "THE KEY\n");

        // A second site, with a file of the same name and different contents,
        // so "which root answered" is visible rather than inferred.
        write(other + "/page.html", "OTHER SITE\n");
    }

    ~tree() {
        const std::string rm = "rm -rf '" + base + "'";

        if(std::system(rm.c_str()) != 0) { }
    }

    static void write(const std::string& path, const std::string& text) {
        std::FILE* f = std::fopen(path.c_str(), "w");

        if(f) { std::fputs(text.c_str(), f); std::fclose(f); }
    }
};

/**
 * Everything the server said, raw.
 *
 * **A request handed to this must end the connection, or it costs the whole
 * timeout.** The read below runs to end of file, which is the only way to get
 * "everything" from a response whose framing is the thing under test -- a
 * malformed request has no trustworthy Content-Length to read to. So a request
 * that gets a well-formed keep-alive 200 leaves the client sitting in read()
 * until set_timeout() fires, and the case still *passes*, thirty seconds later.
 *
 * That is how it went unnoticed: five such cases in "which site a request
 * names" were costing 150 seconds of a 152-second test, all of it idle, with
 * every assertion green. Measured after: two seconds.
 *
 * Most cases here are refusals, and a 400 closes (http_server.cc says every
 * one does, and the framing ones have to), so they return at once and hide the
 * problem. The ones to watch are the cases that expect 200.
 */
static std::string raw_exchange(unsigned short port, const std::string& raw) {
    try {
        sys::socketstream s("127.0.0.1", port, 5);

        // Generous on purpose: this is the *test's* patience, not the
        // server's deadline, and a short one turns a loaded machine into a
        // false failure. What is being measured is what the server said, never
        // how quickly.
        s.set_timeout(30);
        s.write(raw.data(), std::streamsize(raw.size()));
        s.flush();

        std::ostringstream all;

        all << s.rdbuf();

        return all.str();
    }
    catch(std::exception&) {
        return std::string();
    }
}

/**
 * Read exactly one response off a connection and leave it open.
 *
 * `raw_exchange` reads to EOF, which is the right thing for every other test
 * here and the wrong thing for a keepalive one: the whole point is that the
 * connection is still there afterwards, and that the *client* is what ends it.
 */
static std::string one_response(sys::socketstream& c) {
    std::string got;
    char        ch = 0;

    while(got.find("\r\n\r\n") == std::string::npos && c.get(ch)) got += ch;

    const std::string lowered = util::http::fold(got);
    const std::size_t at = lowered.find("content-length:");

    std::size_t want = 0;

    if(at != std::string::npos)
        want = std::strtoul(got.c_str() + at + 15, 0, 10);

    for(std::size_t i = 0; i < want && c.get(ch); i++) got += ch;

    return got;
}

static std::string get(unsigned short port, const std::string& target) {
    return raw_exchange(port, "GET " + target +
                    " HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
}

static int status_of(const std::string& r) {
    if(r.size() < 12 || r.compare(0, 5, "HTTP/") != 0) return 0;

    return std::atoi(r.c_str() + 9);
}

static std::string body_of(const std::string& r) {
    const std::string::size_type i = r.find("\r\n\r\n");

    return i == std::string::npos ? std::string() : r.substr(i + 4);
}

/**
 * A 400 must not quote the client back to itself.
 *
 * util::http builds genuinely useful messages by naming the offending value.
 * Sending one to the client reflects attacker-chosen bytes into a response
 * body -- measured during the audit, with the whole of a <script> tag coming
 * back verbatim.  The server answers 400 and says nothing else.
 */
static void a_refusal_does_not_quote_the_client(http::server& s) {
    std::cout << "\nwhat a 400 gives back:\n";

    const char* marker = "REFLECT<script>alert(1)</script>ME";

    struct { std::string raw; const char* why; } cases[] = {
        { std::string("POST /ok HTTP/1.1\r\nHost: x\r\nContent-Length: ") +
          marker + "\r\n\r\n", "a Content-Length that is not a number" },
        { std::string("POST /ok HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: ") +
          marker + "\r\n\r\n", "a Transfer-Encoding it cannot frame" },
        { std::string("GET /ok HTTP/1.1\r\nHost: x\r\nX-A: one\r\n  ") +
          marker + "\r\n\r\n", "an obs-fold continuation" }
    };

    for(std::size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        const std::string r = raw_exchange(s.port(), cases[i].raw);
        const std::string body = body_of(r);

        ok(std::string("  ") + cases[i].why + " is refused",
           status_of(r) == 400, std::to_string(status_of(r)));

        ok(std::string("  ") + cases[i].why + ", without quoting it back",
           body.find("REFLECT") == std::string::npos &&
           body.find("<script>") == std::string::npos,
           body.substr(0, 60));
    }
}

/**
 * A control character in the decoded target.
 *
 * Everything above the filesystem works on std::string, which holds a NUL
 * happily; every filesystem call takes c_str(), which stops at one.  So
 * `/static/page.html%00.jpg` was one name to the router and a shorter one to
 * open() -- it returned 200 and the contents of page.html, for a name that was
 * never opened.
 */
static void a_control_character_in_the_target(http::server& s) {
    std::cout << "\na control character in the target:\n";

    struct { const char* target; const char* why; } cases[] = {
        { "/static/page.html%00.jpg", "a NUL, which c_str() would truncate at" },
        { "/static/page%0a.html",     "a newline" },
        { "/static/page%0d.html",     "a carriage return" },
        { "/static/page%7f.html",     "DEL" }
    };

    for(std::size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        const std::string r = get(s.port(), cases[i].target);

        ok(std::string("  ") + cases[i].why + " is refused",
           status_of(r) == 400, std::to_string(status_of(r)));

        ok(std::string("  ") + cases[i].why + ", and serves nothing",
           body_of(r).find("<h1>") == std::string::npos);
    }
}

/**
 * The name asked for must be the name on disk.
 *
 * **This was an authentication bypass**, and it is the audit's find. macOS and
 * Windows have case-insensitive filesystems; `protect()` compares path text
 * case-sensitively, because that is what an HTTP path is. Where they disagree
 * the filesystem wins, because it is the one that opens the file.
 *
 * Measured before the fix: with `protect("/static/private/*")` over
 * `files("/static/*")`, `/static/PRIVATE/key.txt` missed the guard, matched the
 * route, and returned 200 with the guarded file in it, while
 * `/static/private/key.txt` correctly returned 401.
 *
 * **On Linux this passes either way**, because the differently-cased name
 * genuinely does not exist. It is asserted on both because the invariant is
 * the same on both and only the way of breaking it is local.
 */
static void the_name_asked_for_is_the_name_on_disk(http::server& s) {
    std::cout << "\nthe name asked for is the name on disk:\n";

    {
        const std::string r = get(s.port(), "/static/private/key.txt");

        ok("  the guarded file, asked for plainly, is guarded",
           status_of(r) == 401, std::to_string(status_of(r)));
    }

    const char* variants[] = {
        "/static/PRIVATE/key.txt",
        "/static/Private/key.txt",
        "/static/private/KEY.TXT",
        "/static/PAGE.HTML",

        // **A case variant wearing a dot segment.**  The comparison is against
        // the path realpath returns, which has already dropped "." and empty
        // segments -- so without normalising the requested side first, these
        // differ by more than case, the check declines to fire, and the bypass
        // comes back wearing a hat.  Found by breaking the normaliser and
        // watching every assertion above still pass.
        "/static/./PRIVATE/key.txt",
        "/static//PRIVATE/key.txt",
        "/static/./PAGE.HTML"
    };

    for(std::size_t i = 0; i < sizeof variants / sizeof variants[0]; i++) {
        const std::string r = get(s.port(), variants[i]);
        const int st = status_of(r);

        // 401 is a fine answer too: the guard matched, which is the case where
        // the directory was spelled right and only the file was not.
        ok(std::string("  ") + variants[i] + " does not serve a file",
           st == 404 || st == 401, std::to_string(st));

        ok(std::string("  ") + variants[i] + " leaks nothing",
           r.find("THE KEY") == std::string::npos &&
           r.find("<h1>") == std::string::npos);
    }
}

/**
 * And the normalisation that fix needs must not refuse legitimate paths.
 *
 * `realpath` drops empty and "." segments, so comparing its result against the
 * raw request would refuse `/static/./page.html` -- which is a correct request
 * and worked before the audit.
 */
/**
 * A guessed type is declared as final (#270 phase 3).
 *
 * `type_by_extension` decides from three characters at the end of a name, and
 * its own comment rests on the consequence: unknown means
 * application/octet-stream, "the one answer that cannot be wrong in a
 * dangerous direction: a browser will not execute it."
 *
 * That holds only if the browser is told not to sniff. Without
 * `X-Content-Type-Options: nosniff` it may decide for itself, which is the
 * decision the fallback exists to take away -- so the header is what makes
 * the claim in that comment true, and it had never been sent.
 */
static void a_guessed_type_is_not_a_suggestion(http::server& s) {
    std::cout << "\ntypes a browser may not second-guess:\n";

    const std::string served = get(s.port(), "/static/page.html");

    ok("  a served file says its type is not to be sniffed",
       util::http::fold(served).find("x-content-type-options: nosniff")
           != std::string::npos,
       served.substr(0, served.find("\r\n\r\n")));

    // A route that sets its own type has said what it is serving, and the
    // library imposing a policy header there would be deciding something
    // belonging to whoever wrote the route.
    const std::string routed = get(s.port(), "/ok");

    ok("  and a route that names its own type is left alone",
       util::http::fold(routed).find("x-content-type-options")
           == std::string::npos);
}

static void ordinary_paths_still_work(http::server& s) {
    std::cout << "\nand what should still work, does:\n";

    struct { const char* target; const char* why; } fine[] = {
        { "/static/page.html",    "the ordinary case" },
        { "/static/./page.html",  "a dot segment" },
        { "/static//page.html",   "a doubled slash" }
    };

    for(std::size_t i = 0; i < sizeof fine / sizeof fine[0]; i++) {
        const std::string r = get(s.port(), fine[i].target);

        ok(std::string("  ") + fine[i].why + " is served",
           status_of(r) == 200 &&
           body_of(r).find("<h1>") != std::string::npos,
           std::to_string(status_of(r)));
    }
}

/** What the server last told its operator.  See heard_by_the_operator(). */
static std::mutex said;
static std::string complaint;

/** The site the server decided the last request named.  See on_request(). */
static std::string last_site;

/** The status of the last thing the access log was told about. */
static int last_status = 0;

/** How many access records there have been. */
static int noted = 0;

/**
 * Every access record, appended and never reset.
 *
 * **The counter above cannot say which record is yours, and that is #403.**
 * It is one global, every subtest zeroes it and then waits for it to rise, and
 * nothing establishes that the server is quiet first.  A connection abandoned
 * by an earlier subtest has its record written during unwind -- after that
 * subtest returned -- so the wait is satisfied by a straggler and the
 * assertions then read a status this subtest did not cause.  Measured: the
 * record is `/slow`'s, status 200, arriving before the two the keepalive
 * subtest is counting.
 *
 * So a subtest takes a mark, acts, and waits for the record belonging to the
 * connection *it* opened -- identified by the local port, which is in the
 * record and is not what any assertion is about.  Matching on the status
 * would be circular: it would turn "the status was wrong" into "no record
 * arrived", which is the same failure wearing a worse message.
 */
struct record {
    std::string host;
    std::string target;
    int status = 0;
    unsigned short peer_port = 0;
    std::string complaint;
};

static std::vector<record> records;

/** Records so far.  Take this before acting; pass it to await_record. */
static std::size_t mark_records() {
    std::lock_guard<std::mutex> hold(said);

    return records.size();
}

/** The local port of a connected socket, which is what the server records. */
static unsigned short local_port(int fd) {
    struct sockaddr_in me{};
    socklen_t len = sizeof me;

    if(fd < 0 || ::getsockname(fd, reinterpret_cast<struct sockaddr*>(&me), &len) != 0)
        return 0;

    return ntohs(me.sin_port);
}

/**
 * Wait for the nth record from `port` at or after `from`; npos if it never came.
 *
 * `n` is 1 for the first, 2 for the second -- a keepalive connection writes
 * one per request on one port.
 */
static std::size_t await_record(std::size_t from, unsigned short port,
                                int n = 1, int ms = 2000) {
    for(int waited = 0; waited <= ms; waited += 10) {
        {
            std::lock_guard<std::mutex> hold(said);

            int seen = 0;

            for(std::size_t i = from; i < records.size(); i++) {
                if(records[i].peer_port != port) continue;

                if(++seen == n) return i;
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    return std::string::npos;
}

/**
 * How many header fields one message may carry.
 *
 * `max_head` caps the head's *size*, and for a while that was taken to bound
 * the count too.  It does not: several hundred short fields fit inside 8 KB,
 * `fields` looks up linearly, and the server does several lookups per request.
 * Measured at 2.57 ms for 700 fields against 0.17 ms for a plain request --
 * about 15x, for a request costing the sender 6 KB.
 *
 * The exact boundary is asserted rather than a comfortable number either side
 * of it, because an off-by-one in a limit is the kind of thing that survives a
 * test of "100 is fine, 1000 is not".
 */
static void too_many_header_fields(http::server& s) {
    std::cout << "\nhow many header fields is too many:\n";

    // The request line is not a field; Host is.  So `extra` X-headers plus
    // Host is `extra + 1` fields, and the limit is 100.
    struct { int extra; bool served; const char* why; } cases[] = {
        { 20,  true,  "what a browser sends" },
        { 99,  true,  "one under the limit" },
        { 100, false, "one over it" },
        { 400, false, "far over it" }
    };

    for(std::size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        std::string req = "GET /ok HTTP/1.1\r\nHost: x\r\nConnection: close\r\n";

        // Connection is a field too, so allow for it.
        for(int n = 0; n < cases[i].extra - 1; n++)
            req += "X" + std::to_string(n) + ": y\r\n";

        req += "\r\n";

        const std::string r = raw_exchange(s.port(), req);

        ok(std::string("  ") + cases[i].why,
           cases[i].served ? status_of(r) == 200 : status_of(r) == 400,
           std::to_string(status_of(r)) + " for " +
           std::to_string(cases[i].extra) + " fields");
    }

    {
        // The refusal is cheap, which is the point: a message over the limit
        // must not first be parsed in full to discover that it is over.
        std::string req = "GET /ok HTTP/1.1\r\nHost: x\r\nConnection: close\r\n";

        for(int n = 0; n < 700; n++) req += "X" + std::to_string(n) + ": y\r\n";

        req += "\r\n";

        raw_exchange(s.port(), req);

        std::string seen;

        { std::lock_guard<std::mutex> hold(said); seen = complaint; }

        ok("  and the operator is told how many there were",
           seen.find("too many header fields") != std::string::npos, seen);
    }
}

/**
 * A refusal the client cannot read must still be one the operator can.
 *
 * Withholding the diagnosis from the client is only free because it goes
 * somewhere else.  Before the audit it went nowhere at all: a smuggling
 * attempt answered 400 and vanished, so the only account of an attack in
 * progress was the one handed to the attacker.
 */
static void heard_by_the_operator(http::server& s) {
    std::cout << "\nand the operator is told what the client is not:\n";

    { std::lock_guard<std::mutex> hold(said); complaint.clear(); }

    const std::string r = raw_exchange(
        s.port(),
        "POST /ok HTTP/1.1\r\nHost: x\r\n"
        "Content-Length: 6\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n");

    ok("  the smuggle is refused", status_of(r) == 400,
       std::to_string(status_of(r)));

    ok("  the client is told nothing",
       body_of(r).find("Transfer-Encoding") == std::string::npos,
       body_of(r));

    std::string seen;

    { std::lock_guard<std::mutex> hold(said); seen = complaint; }

    ok("  and the operator is told which rule fired",
       seen.find("depends on who is reading it") != std::string::npos, seen);
}

/**
 * A handler that asks whether anybody is still waiting.
 *
 * The case it exists for is a handler that produces one whole answer after a
 * long time: it writes nothing until it finishes, so the failed write that
 * tells a *streaming* handler its client left never happens, and it spends the
 * whole time on a reply nobody will read. jserve's non-streaming path holds a
 * model for the length of a generation on exactly that basis.
 *
 * Driven with a raw socket because the point is to hang up **mid-request**,
 * after the head has been read and before the answer -- which a well-behaved
 * client will not do.
 */
static void a_handler_can_ask_if_the_client_left(http::server& s,
                                                 std::atomic<int>& saw)
{
    saw.store(0);

    std::cout << "\nasking whether the client is still there:\n";

    {
        // Still connected: the handler must not be told to give up on
        // somebody who is waiting.  This is the half that catches a check
        // which simply answers "gone".
        const std::string r = get(s.port(), "/slow");

        ok("  a client that waits is not reported gone",
           status_of(r) == 200 && body_of(r).find("finished") != std::string::npos,
           std::to_string(status_of(r)));

        ok("  and the handler saw it as present", saw.load() == 0,
           std::to_string(saw.load()));
    }

    {
        saw.store(0);

        // Send a complete request, then close without reading the answer.
        const int fd = ::socket(AF_INET, SOCK_STREAM, 0);

        struct sockaddr_in to;

        std::memset(&to, 0, sizeof to);

        to.sin_family = AF_INET;
        to.sin_port = htons(s.port());

        ::inet_pton(AF_INET, "127.0.0.1", &to.sin_addr);

        if(::connect(fd, reinterpret_cast<struct sockaddr*>(&to), sizeof to) == 0) {
            static const char* const req =
                "GET /slow HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n";

            if(::write(fd, req, std::strlen(req)) < 0) { }

            // Gone before the handler finishes.  The handler sleeps in small
            // steps and asks between them, so it has a chance to notice.
            std::this_thread::sleep_for(std::chrono::milliseconds(60));

            ::close(fd);
        }

        // One-sided: wait up to two seconds for the handler to notice, and
        // assert only that it did.  A slow machine cannot fail this; only a
        // check that never reports gone can.
        bool noticed = false;

        for(int i = 0; i < 200 && !noticed; i++) {
            if(saw.load() > 0) noticed = true;
            else std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        ok("  and a client that hangs up mid-request is", noticed,
           std::to_string(saw.load()));
    }
}

static std::atomic<int> gone_seen{0};

/**
 * `Host`, which nothing read until something needed to route on it.
 *
 * The server matched a method and a path and never looked at the field, so
 * three ways of being ambiguous about it went unnoticed. Two are RFC 9112 3.2
 * MUSTs that were measured answering 200 before this: no Host on HTTP/1.1, and
 * more than one Host. The second is the one that matters -- two Host lines is
 * a routing ambiguity of the shape request smuggling exploits, where a front
 * end believes one and a back end the other.
 *
 * The third is 3.2.2: an **absolute-form** target's authority wins and Host is
 * ignored. That one is not a refusal, so it is asserted through the access
 * record -- which is the only place the decision is visible until something
 * routes on it.
 */
static void what_site_a_request_names(http::server& s) {
    std::cout << "\nwhich site a request names:\n";

    struct { const char* raw; int want; const char* why; } cases[] = {
        { "GET /ok HTTP/1.1\r\nHost: a\r\nConnection: close\r\n\r\n", 200,
          "one Host is what a request should have" },
        { "GET /ok HTTP/1.1\r\n\r\n", 400,
          "none on HTTP/1.1 is a 400, per 3.2" },
        { "GET /ok HTTP/1.0\r\n\r\n", 200,
          "and none on HTTP/1.0 is not, because 1.0 had no Host" },
        { "GET /ok HTTP/1.1\r\nHost: a\r\nHost: b\r\n\r\n", 400,
          "two is a 400, which is the smuggling shape" },
        { "GET /ok HTTP/1.1\r\nHost: a.example:8080\r\nConnection: close\r\n\r\n", 200,
          "a port is allowed" }
    };

    for(std::size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        const std::string r = raw_exchange(s.port(), cases[i].raw);

        ok(std::string("  ") + cases[i].why,
           status_of(r) == cases[i].want,
           std::to_string(status_of(r)));
    }

    // And what the server decided, which a refusal cannot show.
    struct { const char* raw; const char* want; const char* why; } named[] = {
        { "GET /ok HTTP/1.1\r\nHost: A.Example\r\nConnection: close\r\n\r\n", "a.example",
          "Host is lowercased, because DNS is case-insensitive" },
        { "GET /ok HTTP/1.1\r\nHost: a.example:8080\r\nConnection: close\r\n\r\n", "a.example",
          "and its port is not part of the name" },

        // **3.2.2.**  Not a refusal: the RFC says use the target's authority
        // and ignore Host, not that a disagreement is an error.  So the only
        // way to see it is to ask what the server concluded.
        { "GET http://from.target/ok HTTP/1.1\r\nHost: from.field\r\n"
          "Connection: close\r\n\r\n",
          "from.target",
          "an absolute-form target beats the Host field" }
    };

    for(std::size_t i = 0; i < sizeof named / sizeof named[0]; i++) {
        { std::lock_guard<std::mutex> hold(said); last_site.clear(); }

        raw_exchange(s.port(), named[i].raw);

        std::string seen;

        for(int n = 0; n < 100; n++) {
            { std::lock_guard<std::mutex> hold(said); seen = last_site; }

            if(!seen.empty()) break;

            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        ok(std::string("  ") + named[i].why, seen == named[i].want,
           "\"" + seen + "\"");
    }
}

/**
 * Virtual hosts: which root answers, and what a client can talk its way into.
 *
 * #270 flagged the shape before this existed: **every `files()` containment
 * property is stated against *a* root, and picking the root from a
 * client-supplied header is a new way to be wrong.** Containment itself is
 * unchanged -- each registration resolves its own root and checks against that
 * one -- so what is left to get wrong is *selection*, and that is what these
 * assert.
 */
/** The first line of a body, so a detail string stays on one line. */
static std::string first_line(const std::string& body) {
    const std::string::size_type nl = body.find('\n');

    return nl == std::string::npos ? body.substr(0, 24)
                                   : body.substr(0, nl);
}

static void which_site_answers(http::server& s, const tree& t) {
    std::cout << "\nwhich site answers:\n";

    struct { const char* host; const char* want; const char* why; } cases[] = {
        { "other.example", "OTHER SITE", "a name with a site of its own" },
        { "OTHER.EXAMPLE", "OTHER SITE", "and the same name shouted" },
        { "other.example:8080", "OTHER SITE", "and with a port on it" },

        // **RFC 1034 3.1: the same name.**  Without normalising this, the
        // request matched no site and fell through to the route carrying no
        // host -- which on a server with a default root is another site's
        // content under this site's name. Over TLS, SNI had already chosen
        // the certificate for the name asked for, so it was a valid
        // certificate in front of the wrong pages.
        { "other.example.", "OTHER SITE", "and fully qualified, with the root dot" },
        { "other.example.:8080", "OTHER SITE", "and with both a dot and a port" },

        // One dot, not a loop: an empty label is not the same name, and
        // folding it in would put several distinct strings on one site.
        { "other.example..", "<h1>x</h1>", "but an empty label is a different name" },

        { "unclaimed.example", "<h1>x</h1>", "a name nobody claimed gets the default" },
        { "", "<h1>x</h1>", "and so does HTTP/1.0, which has no name to give" }
    };

    for(std::size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        std::string raw;

        if(*cases[i].host == 0) {
            raw = "GET /static/page.html HTTP/1.0\r\nConnection: close\r\n\r\n";
        }
        else {
            raw = std::string("GET /static/page.html HTTP/1.1\r\nHost: ") +
                  cases[i].host + "\r\nConnection: close\r\n\r\n";
        }

        const std::string r = raw_exchange(s.port(), raw);

        ok(std::string("  ") + cases[i].why,
           status_of(r) == 200 &&
           body_of(r).find(cases[i].want) != std::string::npos,
           std::to_string(status_of(r)) + " " + first_line(body_of(r)));
    }

    {
        // RFC 9112 3.2.2, now doing real work: the target's authority selects
        // the site and the field is ignored.  Before virtual hosts this was
        // invisible; it is the host-confusion bug if it goes the other way.
        const std::string r = raw_exchange(
            s.port(),
            "GET http://other.example/static/page.html HTTP/1.1\r\n"
            "Host: unclaimed.example\r\nConnection: close\r\n\r\n");

        ok("  an absolute-form target picks the site, not the Host field",
           body_of(r).find("OTHER SITE") != std::string::npos,
           first_line(body_of(r)));
    }

    {
        // **The containment question.**  A name cannot reach another site's
        // files, because each registration checks against the root it was
        // given -- the Host chooses which registration, never what it may
        // reach.
        const std::string r = raw_exchange(
            s.port(),
            "GET /static/../other/page.html HTTP/1.1\r\n"
            "Host: unclaimed.example\r\nConnection: close\r\n\r\n");

        ok("  and no name reaches another site's root by traversal",
           body_of(r).find("OTHER SITE") == std::string::npos,
           std::to_string(status_of(r)) + " " + first_line(body_of(r)));
    }

    {
        // A guard on one site does not guard another, and -- the direction
        // that matters -- a site does not escape a server-wide guard by
        // existing.
        const std::string r = raw_exchange(
            s.port(),
            "GET /static/private/key.txt HTTP/1.1\r\n"
            "Host: other.example\r\nConnection: close\r\n\r\n");

        ok("  and a site does not escape a server-wide guard",
           status_of(r) == 401 || r.find("THE KEY") == std::string::npos,
           std::to_string(status_of(r)));
    }
}

static void furnish(http::server& s, const tree& t) {
    s.route("GET", "/ok", [](const http::server::Request&,
                             http::server::response& r) {
        r.status(200).type("text/plain").body("ok");
    });

    // A handler that takes its time and writes nothing until the end -- the
    // shape peer_gone() is for.  It asks between steps rather than once, since
    // the answer can change while it works.
    s.route("GET", "/slow",
            [](const http::server::Request&,
               http::server::async_responder& out) -> sys::task<void> {
        // **Twelve, not forty.**  Each step costs two reactor hops as well as
        // its sleep, and the client waiting on the other side has a socket
        // timeout. On a machine busy with something else -- a GPU benchmark
        // next door, in the run that caught this -- eighty hops can outlast
        // that timeout, and the client gives up. The assertion then fails
        // because the request never completed, which says nothing about
        // peer_gone() and reads exactly like a real defect.
        //
        // Twelve is still several chances to notice a departure, and a
        // quarter of the exposure.
        for(int i = 0; i < 12; i++) {
            co_await sys::on_pool(out.pool());

            std::this_thread::sleep_for(std::chrono::milliseconds(10));

            co_await sys::on_reactor(out.reactor());

            if(out.peer_gone()) { gone_seen++; break; }
        }

        http::server::response r;

        r.status(200).type("text/plain").body("finished\n");

        co_await out.send(r);
    });

    s.files("/static/*", t.root);

    // A second site over the same prefix, with its own root.
    s.site_of("other.example").files("/static/*", t.other);

    s.protect("/static/private/*", "Basic realm=\"jlib\"",
              [](const http::server::credentials& c) {
                  return c.user == "root" && c.password == "hunter2";
              });
}


/**
 * A peer that connects and says nothing.
 *
 * Browsers do this constantly -- a speculative preconnect, opened to have the
 * socket warm and abandoned when the page turns out not to need it -- and so
 * do health checks and anything scanning the address space.
 *
 * **It is not a bad request, because it is not a request.** It used to be
 * read as a head that ended after zero octets, which threw, which meant a 400
 * written down a socket that had already gone, an access record for a request
 * nobody made, and a line in the *error* log for something that is not an
 * error.
 *
 * Measured against Apache on the server this tree's own sites run on, because
 * the right answer here is a convention rather than a deduction:
 *
 *   - Apache logs it, as `"-" 408`. Twenty-five in nineteen hours, from two
 *     addresses, several times each. That is somebody knocking, and dropping
 *     the record would make the server quietly blind to it.
 *   - Apache's *error* log mentions those clients zero times. What is in there
 *     is traversal attempts and access denials -- nineteen lines against nine
 *     thousand access lines, all of them things an operator would act on.
 *
 * So: logged, 408 rather than 400, and nothing in the error log.
 */
static void a_peer_that_says_nothing(http::server& s) {
    std::cout << "\na connection with no request on it:\n";

    {
        std::lock_guard<std::mutex> hold(said);

        complaint.clear();
        last_status = 0;
        noted = 0;
    }

    const std::size_t from = mark_records();
    unsigned short mine = 0;

    // Connect and close, which is the whole of a preconnect.
    {
        sys::socketstream c("127.0.0.1", s.port(), 5);

        mine = local_port(c.get_socket());
    }

    // This connection's record, by local port.  Waiting for the counter to
    // rise is satisfied by any straggler still unwinding from an earlier
    // subtest, and the assertions below would then read its status.
    const std::size_t at = await_record(from, mine);

    {
        std::lock_guard<std::mutex> hold(said);

        ok("  it is still written down", at != std::string::npos,
           at == std::string::npos
               ? "no record for port " + std::to_string(mine) : "");

        if(at == std::string::npos) return;

        // 408, not 400: nothing malformed arrived, nothing arrived at all.
        // RFC 9110 15.5.9 -- the server did not receive a complete request
        // within the time it was prepared to wait.
        ok("  as a timeout rather than a bad request",
           records[at].status == 408, std::to_string(records[at].status));

        // The half that made the error log useless: one line per preconnect
        // buries the traversal attempt somebody should be reading.
        ok("  and the operator is told nothing, because nothing went wrong",
           records[at].complaint.empty(), records[at].complaint);

        // Counted inline rather than in a helper: this block already holds
        // `said` and the mutex is not recursive.
        int mine_n = 0;

        for(std::size_t i = from; i < records.size(); i++)
            if(records[i].peer_port == mine) mine_n++;

        ok("  and it is the only record on that connection", mine_n == 1,
           std::to_string(mine_n));
    }

    // **The line that must stay on the other side of it.**  A head cut short
    // after some octets is a real truncated request: somebody sent something
    // broken, and that is worth both the 400 and the diagnosis. Without this
    // the section above passes on a server that had stopped noticing either.
    {
        std::lock_guard<std::mutex> hold(said);

        complaint.clear();
        last_status = 0;
        noted = 0;
    }

    const std::size_t cut_from = mark_records();
    unsigned short cut_port = 0;

    {
        sys::socketstream c("127.0.0.1", s.port(), 5);

        cut_port = local_port(c.get_socket());

        c << "GET /ok HTTP/1.1\r\nHost: x" << std::flush;
    }

    // Its own record again.  This block has **no count assertion** -- it reads
    // the status and the complaint only -- so a straggler satisfying a
    // count-based wait would be read as this subtest's answer with nothing
    // noticing.  That is why the fix cannot be "wait for a bigger count".
    const std::size_t cut_at = await_record(cut_from, cut_port);

    {
        std::lock_guard<std::mutex> hold(said);

        ok("  a head cut off part way is written down at all",
           cut_at != std::string::npos,
           cut_at == std::string::npos
               ? "no record for port " + std::to_string(cut_port) : "");

        if(cut_at == std::string::npos) return;

        ok("  a head cut off part way is still a bad request",
           records[cut_at].status == 400,
           std::to_string(records[cut_at].status));
        ok("  and the operator is still told why",
           records[cut_at].complaint.find("ended") != std::string::npos ||
               records[cut_at].complaint.find("octets") != std::string::npos,
           records[cut_at].complaint);
    }
}


/**
 * An encoded separator is a path problem, not a target problem.
 *
 * `%2F` in a path is refused because decoding it would change how many
 * segments the path has, which is the shape of a traversal. In a *query* it is
 * an ordinary character: RFC 3986 2.2 makes "/" a sub-delimiter there, so
 * `%2F` means a literal slash inside a value and has no separator meaning to
 * strip.
 *
 * The check used to run over the whole request target, before the query was
 * split off, so every request carrying an encoded slash in its query was
 * refused (#320). Found in the access log of a live server, from a scanner
 * that happened to send the same endpoint both ways and got 405 for one and
 * 400 for the other. What it would break for a real caller is an OAuth
 * redirect_uri, an API taking a URL as a parameter, or a search for anything
 * with a slash in it.
 */
static void an_encoded_separator_is_about_the_path(http::server& s) {
    std::cout << "\nan encoded separator, and where it is:\n";

    struct { const char* target; int want; const char* why; } cases[] = {
        // In the path: refused, exactly as before.
        { "/static/page%2Ehtml",          200, "an encoded dot is not a separator" },
        { "/static%2Fpage.html",          400, "an encoded slash in the path" },
        // 404 rather than 400, and the difference is which defence catches
        // it: %2E is an encoded *dot*, not a separator, so this decodes to
        // /static/../secret.txt and is refused by containment in locate()
        // rather than by the separator check above. Asserted as "refused and
        // leaks nothing" below, because which of the two stops it is not a
        // property worth pinning -- only that one of them does.
        { "/static/%2E%2E/secret.txt",    404, "an encoded dot-dot with a real slash" },
        { "/static%5Cpage.html",          400, "an encoded backslash in the path" },

        // In the query: served, which is the change.
        { "/static/page.html?a=%2Fb",     200, "an encoded slash in the query" },
        { "/static/page.html?a=%5Cb",     200, "an encoded backslash in the query" },
        { "/static/page.html?u=https%3A%2F%2Fx.example%2Fy", 200,
          "a whole URL as a parameter, which is what bit" },

        // Both: the path decides.
        { "/static%2Fx?a=%2Fb",           400, "a path with one, whatever the query has" }
    };

    for(std::size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        const std::string r = get(s.port(), cases[i].target);

        ok(std::string("  ") + cases[i].why, status_of(r) == cases[i].want,
           std::string(cases[i].target) + " -> " + std::to_string(status_of(r)));
    }

    // Whichever defence refused it, nothing came back from outside the root.
    {
        const std::string r = get(s.port(), "/static/%2E%2E/secret.txt");

        ok("  and an encoded dot-dot serves nothing from outside the root",
           body_of(r).find("never see this") == std::string::npos,
           first_line(body_of(r)));
    }

    // **The refusal still says nothing back.**  A 400 that quoted the target
    // would hand an attacker their own bytes, which is what #240 removed.
    {
        const std::string r = get(s.port(), "/static%2F<script>alert(1)</script>");

        ok("  and a refused target is not quoted back",
           body_of(r).find("script") == std::string::npos,
           first_line(body_of(r)));
    }
}

static void everything(http::server& s, const tree& t) {
    a_refusal_does_not_quote_the_client(s);
    a_control_character_in_the_target(s);
    the_name_asked_for_is_the_name_on_disk(s);
    ordinary_paths_still_work(s);
    a_guessed_type_is_not_a_suggestion(s);
    heard_by_the_operator(s);
    too_many_header_fields(s);
    what_site_a_request_names(s);
    which_site_answers(s, t);
    a_peer_that_says_nothing(s);
    an_encoded_separator_is_about_the_path(s);
}

/**
 * A connection that finished is not a connection that timed out (#330).
 *
 * `serve_request_async` is called in a loop and writes one access record per
 * *call*. The call that discovers the peer has gone was writing a record too,
 * so every keepalive connection ended with a 408 for a request nobody made.
 *
 * Measured on six live sites before the fix: 117 of 1748 requests were 408,
 * 6.7% against Apache's 0.27% on the same traffic, and 105 of the 117 followed
 * a request that had been served from the same address. Per-address it was
 * exact -- fourteen 408s from a client that made fourteen requests.
 *
 * **Async only, by construction.** The keepalive loop is the async server's;
 * `sys::server` hands a blocking connection to the handler once, so one
 * connection is one request and the last-call problem cannot arise.
 */
static void a_keepalive_connection_that_finishes(http::server& s) {
    std::cout << "\na keepalive connection the client closes:\n";

    {
        std::lock_guard<std::mutex> hold(said);

        last_status = 0;
        noted = 0;
    }

    const std::size_t ka_from = mark_records();
    unsigned short ka_port = 0;

    {
        sys::socketstream c("127.0.0.1", s.port(), 5);

        c.set_timeout(30);

        ka_port = local_port(c.get_socket());

        // Two requests, neither asking to close, then the client hangs up --
        // which is what a browser does at the end of a visit and what 105 of
        // those 117 lines were.
        for(int i = 0; i < 2; i++) {
            const std::string one =
                "GET /static/page.html HTTP/1.1\r\nHost: x\r\n\r\n";

            c.write(one.data(), std::streamsize(one.size()));
            c.flush();

            const std::string r = one_response(c);

            ok("  request served on the same connection", status_of(r) == 200,
               std::to_string(status_of(r)));
        }
    }

    // Both of **this connection's** records, then keep waiting: the bug is an
    // extra line, so settling for "at least two" would pass with it still in.
    //
    // By port rather than by count, because the count was the defect. The
    // /slow connection the previous subtest abandons writes its record during
    // unwind, after that subtest has returned, and it was landing inside this
    // window and being counted here as a third line (#403).
    await_record(ka_from, ka_port, 2);

    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    // **A straggler, on purpose**, because a fix that merely made this subtest
    // slower would look identical from the outside.
    //
    // This is the shape of #403: a record from a connection that is not this
    // one, landing inside this subtest's window -- really the /slow request
    // the previous subtest abandons, whose record is written during unwind
    // after that subtest has returned. Port 1 because no ephemeral client
    // port is 1, so it cannot collide with a real connection.
    //
    // The two assertions below then say both halves: three records landed
    // here, and two of them are ours. Counting records rather than *our*
    // records is what made the third one a failure.
    {
        std::lock_guard<std::mutex> hold(said);

        records.push_back(record{ "x", "/slow", 200, 1, "" });
    }

    {
        std::lock_guard<std::mutex> hold(said);

        const int in_window = int(records.size() - ka_from);

        int mine = 0;
        std::size_t last = std::string::npos;

        for(std::size_t i = ka_from; i < records.size(); i++) {
            if(records[i].peer_port != ka_port) continue;

            mine++;
            last = i;
        }

        ok("  two requests are two access lines, not three", mine == 2,
           std::to_string(mine));

        // **What the assertion above was tested against**: a foreign record
        // really is in this window, so `mine == 2` is a filtered result and
        // not merely a count of everything that happened to be here.
        //
        // It does not say "the plant landed", which an earlier version of
        // this comment claimed.  The plant is an unconditional push_back
        // under the mutex a few lines up, so it cannot fail to land, and
        // asserting that it did would be a check that cannot fail (#407).
        // What this does catch is a later edit that removes the plant, which
        // would leave the assertion above passing on a quiet window and
        // demonstrating nothing.
        //
        // Matched by port rather than counted, which is what port 1 was
        // chosen for.  The earlier `in_window == 3` pinned the number of
        // *foreign* records at exactly one -- an assertion that the machine
        // is quiet, which is the #403 assumption reappearing in the one
        // subtest written to show it retired.  The battery before this one
        // decides how many connections are still unwinding, so under
        // `make check` load the total is sometimes four.
        int planted = 0;

        for(std::size_t i = ka_from; i < records.size(); i++)
            if(records[i].peer_port == 1) planted++;

        ok("  a foreign record is in this window, so the count above was filtered",
           planted == 1,
           std::to_string(planted) + " planted of " + std::to_string(in_window) +
           " in the window");

        // 0 is not a status, and it is what the deadline path used to write.
        ok("  and the last of them is the request, not a phantom timeout",
           last != std::string::npos && records[last].status == 200,
           last == std::string::npos ? "none"
                                     : std::to_string(records[last].status));
    }
}

/**
 * The two pipelines answer alike (#270 phase 2).
 *
 * `serve()` and `serve_request_async()` are two implementations of one
 * contract. Everything else in this file runs `everything(s, t)` against each
 * in turn and reads the two outputs -- which is a comparison a human does,
 * and did not do: **#330 was async-only for a week.** Every keepalive
 * connection logged a 408 that never happened, on the server that was
 * deployed, while the blocking server was correct and the suite was green.
 *
 * So this sends the same bytes to both and compares the answers
 * mechanically -- the status the client is told, and the access record the
 * operator is shown, which are two different ways for the pipelines to
 * diverge and only one of them is visible from outside.
 *
 * A difference here is not automatically a bug: the async server has a
 * keepalive loop and the blocking one does not, so some asymmetry is by
 * construction. What this refuses is an asymmetry **nobody wrote down**.
 *
 * ## What this is and is not evidence of
 *
 * It is a differential oracle for the decisions the two share -- `path_of`,
 * `authority_of`, the guards, the caps on head and body. Two implementations
 * reaching the same answer is evidence both are right, and one of them
 * changing alone is the signal.
 *
 * It is **not** a claim that the two are interchangeable in production. They
 * are not: the async server is the one with a connection cap, keepalive and
 * per-phase timeouts, and it is what a deployment runs. The blocking server
 * is a fixture and a second opinion -- valuable because it is simple enough
 * to be obviously correct, which is what makes it worth comparing against.
 *
 * So a divergence found here means "one of these two is wrong", not
 * necessarily "the blocking server needs fixing".
 */
struct recorded {
    std::mutex  lock;
    int         status = 0;
    std::size_t bytes = 0;
    std::string reason;
    std::string host;
    int         count = 0;

    void clear() {
        std::lock_guard<std::mutex> hold(lock);

        status = 0;
        bytes = 0;
        count = 0;

        reason.clear();
        host.clear();
    }

    void take(const http::server::access& a) {
        std::lock_guard<std::mutex> hold(lock);

        status = a.status;
        bytes = a.bytes;
        reason = a.reason;
        host = a.host;
        count++;
    }

    /** Waits for a record rather than sleeping for one. */
    bool settled() {
        for(int i = 0; i < 200; i++) {
            {
                std::lock_guard<std::mutex> hold(lock);

                if(count > 0) return true;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        return false;
    }
};

static void the_two_pipelines_answer_alike(const tree& t) {
    std::cout << "\nthe two pipelines answer alike:\n";

    http::server blocking(0, "127.0.0.1");
    http::server asynchronous(http::server::async_t(), 0, "127.0.0.1");

    furnish(blocking, t);
    furnish(asynchronous, t);

    recorded from_blocking;
    recorded from_async;

    blocking.on_request([&from_blocking](const http::server::access& a) {
        from_blocking.take(a);
    });

    asynchronous.on_request([&from_async](const http::server::access& a) {
        from_async.take(a);
    });

    running one(blocking);
    running two(asynchronous);

    struct probe { const char* why; const char* raw; };

    // Every one carries Connection: close, so raw_exchange's read-to-EOF is
    // the whole answer and neither server is measured mid-keepalive.
    const probe probes[] = {
        { "an ordinary request",
          "GET /ok HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n" },

        { "a traversal",
          "GET /static/../../etc/passwd HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n" },

        { "an encoded separator in the path",
          "GET /static%2Fpage.html HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n" },

        { "an encoded separator in the query",
          "GET /ok?u=https%3A%2F%2Fx.example HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n" },

        { "a request with no Host",
          "GET /ok HTTP/1.1\r\nConnection: close\r\n\r\n" },

        { "a method the route does not have",
          "POST /ok HTTP/1.1\r\nHost: x\r\nContent-Length: 0\r\nConnection: close\r\n\r\n" },

        { "a path that is not there",
          "GET /nowhere HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n" },

        { "a guarded path without credentials",
          "GET /static/private/x HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n" },

        { "a request line that is not one",
          "GARBAGE\r\nHost: x\r\n\r\n" },

        { "a control character in the target",
          "GET /ok\x01 HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n" },

        { "a target in absolute form",
          "GET http://x/ok HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n" }
    };

    // The limits, built rather than spelled: a head over max_head and a body
    // over max_body. Both pipelines read these with different code -- the
    // blocking one through read_request_head_if_any, the async one through
    // read_head_if_any and an async read_body -- so a limit enforced in one
    // and not the other is exactly the shape #330 had.
    std::string big_head = "GET /ok HTTP/1.1\r\nHost: x\r\n";

    for(int i = 0; i < 400; i++)
        big_head += "X-Pad-" + std::to_string(i) + ": " +
                    std::string(200, 'a') + "\r\n";

    big_head += "Connection: close\r\n\r\n";

    std::string big_body = "POST /ok HTTP/1.1\r\nHost: x\r\n"
                           "Content-Length: 4000000\r\n"
                           "Connection: close\r\n\r\n";

    big_body += std::string(4000000, 'b');

    const probe limits[] = {
        { "a head over the cap",  big_head.c_str() },
        { "a body over the cap",  big_body.c_str() }
    };

    std::vector<probe> all(probes, probes + sizeof probes / sizeof probes[0]);

    all.push_back(limits[0]);
    all.push_back(limits[1]);

    // **#360's message half.** A proxy probe, which production sent as
    // `CONNECT azenv.nethttp:443` and which was refused as "a request target
    // that is not an absolute path". The target is a valid authority-form;
    // what is true is that this server is not a proxy. Refusing stays right
    // either way -- what is asserted below is what the operator is told.
    const probe proxy = {
        "a CONNECT proxy probe",
        "CONNECT azenv.net:443 HTTP/1.1\r\nHost: azenv.net\r\n"
        "Connection: close\r\n\r\n"
    };

    all.push_back(proxy);

    for(std::size_t i = 0; i < all.size(); i++) {
        from_blocking.clear();
        from_async.clear();

        const std::string a = raw_exchange(blocking.port(), all[i].raw);
        const std::string b = raw_exchange(asynchronous.port(), all[i].raw);

        const int sa = status_of(a);
        const int sb = status_of(b);

        ok(std::string("  ") + all[i].why + ": same status",
           sa == sb, std::to_string(sa) + " vs " + std::to_string(sb));

        // **The right status, not merely the same one** (#361). Agreement
        // between the pipelines was all this asserted, and both answered 400
        // for a message that is well formed and simply too big. RFC 9110 has
        // a code for each, and 413 is the one a client can act on: it means
        // "the same request, smaller".
        const std::string which = all[i].why;

        if(which == "a head over the cap") {
            ok("  #361 an over-cap head is 431 on both pipelines",
               sa == 431 && sb == 431,
               std::to_string(sa) + " vs " + std::to_string(sb));
        }
        else if(which == "a body over the cap") {
            ok("  #361 an over-cap body is 413 on both pipelines",
               sa == 413 && sb == 413,
               std::to_string(sa) + " vs " + std::to_string(sb));
        }
        else if(which == "a CONNECT proxy probe") {
            // Still refused, and still 400 -- authority-form is valid HTTP
            // that this server does not implement, which is a bad request
            // here. Only the diagnosis changes.
            ok("  #360 a proxy probe is still refused 400",
               sa == 400 && sb == 400,
               std::to_string(sa) + " vs " + std::to_string(sb));

            ok("  #360 and the operator is told it is authority-form",
               from_blocking.reason.find("authority-form") != std::string::npos,
               from_blocking.reason);
        }

        // The record an operator is shown, which can differ while the client
        // sees the same thing -- which is exactly what #330 was.
        const bool ra = from_blocking.settled();
        const bool rb = from_async.settled();

        ok(std::string("  ") + all[i].why + ": both write one record",
           ra == rb && from_blocking.count == from_async.count,
           std::to_string(from_blocking.count) + " vs "
               + std::to_string(from_async.count));

        ok(std::string("  ") + all[i].why + ": same recorded status",
           from_blocking.status == from_async.status,
           std::to_string(from_blocking.status) + " vs "
               + std::to_string(from_async.status));

        ok(std::string("  ") + all[i].why + ": same diagnosis, or none",
           from_blocking.reason.empty() == from_async.reason.empty(),
           "\"" + from_blocking.reason + "\" vs \"" + from_async.reason + "\"");

        // Combined's %O. Two pipelines that answer the same status with a
        // different body length are telling an operator two different things
        // about the same request.
        ok(std::string("  ") + all[i].why + ": same body octets recorded",
           from_blocking.bytes == from_async.bytes,
           std::to_string(from_blocking.bytes) + " vs "
               + std::to_string(from_async.bytes));
    }
}

int main() {
    // Unbuffered, as 62 of the tests here already are.  Piped anywhere -- which
    // is what `make check` does -- this is otherwise block-buffered and the
    // whole run arrives at exit, so a test that stalls looks like a test that
    // printed nothing and there is no way to see which section it is in.  That
    // cost two measurement attempts while finding the stall fixed above.
    std::cout << std::unitbuf;

    std::cout << "net_http_hostile_test\n";

    try {
        tree t;

        {
            http::server s(0, "127.0.0.1");

            furnish(s, t);
            s.transport().on_error([](const std::exception& e, const sys::peer&) {
                std::lock_guard<std::mutex> hold(said);

                complaint = e.what();
            });

            s.on_request([](const http::server::access& a) {
                std::lock_guard<std::mutex> hold(said);

                last_site = a.host;
                last_status = a.status;
                noted++;
                records.push_back(record{ a.host, a.target, a.status,
                                          a.peer_port, complaint });
            });

            running go(s);

            std::cout << "\n-- the blocking server --";
            everything(s, t);
        }

        {
            http::server s(http::server::async_t(), 0, "127.0.0.1");

            furnish(s, t);
            s.transport().on_error([](const std::exception& e, const sys::peer&) {
                std::lock_guard<std::mutex> hold(said);

                complaint = e.what();
            });

            s.on_request([](const http::server::access& a) {
                std::lock_guard<std::mutex> hold(said);

                last_site = a.host;
                last_status = a.status;
                noted++;
                records.push_back(record{ a.host, a.target, a.status,
                                          a.peer_port, complaint });
            });

            running go(s);

            std::cout << "\n-- the async server --";
            everything(s, t);

            // **Async only, by construction.**  peer_gone() is on
            // async_responder, so the route that uses it is an async
            // streaming route -- which a blocking server refuses where it
            // reaches it, with a 500.  The blocking half's equivalent is
            // responder::live(), and it learns the same thing the same way a
            // streaming handler always has: from a write that fails.
            a_handler_can_ask_if_the_client_left(s, gone_seen);
            a_keepalive_connection_that_finishes(s);
        }

        // Both at once, so the comparison is made rather than eyeballed.
        {
            the_two_pipelines_answer_alike(t);
        }
    }
    catch(std::exception& e) {
        std::cerr << "net_http_hostile_test: " << e.what() << "\n";
        return 1;
    }

    if(failures) {
        std::cerr << "net_http_hostile_test: " << failures << " failed\n";
        return 1;
    }

    std::cout << "net_http_hostile_test: all good\n";

    return 0;
}
