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
 * sys_async_tls_test -- a TLS connection driven by the reactor.
 *
 * The point is not that TLS works -- sys_tls_server_test covers the blocking
 * path -- but that the *two readiness questions* are both answered.  A reactor
 * reports a descriptor readable; it cannot report that an SSL is holding
 * decrypted plaintext nobody has taken.  A design that asked the descriptor
 * alone would hang waiting for octets that had already arrived, and the
 * section that catches that is the one where a whole message is delivered in a
 * single record and then read out in pieces.
 */

#include "certificate.hh"

#include <jlib/sys/async_tls.hh>
#include <jlib/sys/await.hh>
#include <jlib/sys/listener.hh>
#include <jlib/sys/reactor.hh>
#include <jlib/sys/sslstream.hh>
#include <jlib/sys/tls.hh>
#include <jlib/util/http.hh>

#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <iostream>
#include <string>
#include <atomic>
#include <thread>

namespace sys = jlib::sys;
namespace http = jlib::util::http;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

/**
 * A blocking jlib TLS server on a thread, so the async client has a real peer.
 *
 * Deliberately the *blocking* implementation: if the async one talked only to
 * itself, a shared misunderstanding of the protocol would pass.
 */
struct peer {
    sys::listener l;
    sys::tls_context ctx;
    std::thread t;

    peer(const std::string& cert, const std::string& key)
        : l(0, "127.0.0.1"), ctx(sys::tls_context::server(cert, key)) {}

    template<typename F>
    void serve(F f) {
        t = std::thread([this, f]{
            try {
                const int fd = l.accept(10);

                if(fd < 0) return;

                sys::tlsstream s(sys::tls_server, ctx, sys::adopt, fd, "", 0, 10);

                f(s);
            }
            catch(std::exception&) {}
        });
    }

    ~peer() { if(t.joinable()) t.join(); }
};

/**
 * The coroutines are file-scope functions, not lambdas, and that is not style.
 *
 * A lambda's captures live in the *lambda object*, not in the coroutine frame.
 * Written as `[&x](...) -> task<T> { ... }(arg)` the lambda is a temporary that
 * dies at the end of the call expression, and the coroutine then reads a
 * capture that is gone -- a use-after-free that shows up as a segfault
 * somewhere later and says nothing about where it came from.  This test had
 * exactly that bug.
 *
 * A function's *parameters* are copied into the frame, so they are safe.
 */

static sys::task<std::string> exchange_line(sys::async_tls& t) {
    co_await t.handshake();

    co_await t.writer().write("hello\r\n");

    std::string line;

    for(;;) {
        const int c = t.reader().get();

        if(c == sys::async_reader::empty) {
            if(!co_await t.reader().fill()) break;

            continue;
        }

        if(c == '\n') break;

        if(c != '\r') line += char(c);
    }

    co_return line;
}

static sys::task<void> serve_whole(sys::async_tls& t, std::string whole) {
    co_await t.handshake();

    // One call, one record.
    co_await t.writer().write(whole);
}

static sys::task<std::string> fetch_body(sys::async_tls& t, std::size_t cap) {
    co_await t.handshake();

    const std::string head = co_await http::read_head(t.reader(), 8192);
    const http::Response h = http::parse_head(head, false);

    co_return co_await http::read_body(t.reader(), h, cap);
}

static sys::task<bool> just_handshake(sys::async_tls& t) {
    co_await t.handshake();

    co_return true;
}

/** Connect, handshake, exchange a line. */
static void a_client_talks_to_a_blocking_server(const std::string& cert,
                                                const std::string& key)
{
    std::cout << "\nan async client talks to a blocking server:\n";

    peer p(cert, key);

    p.serve([](sys::tlsstream& s) {
        std::string line;
        std::getline(s, line);

        if(!line.empty() && line.back() == '\r') line.pop_back();

        s << "you said: " << line << "\r\n" << std::flush;
        s.close();
    });

    sys::reactor r;

    // A plain connected socket, not a tlsstream: async_tls takes it from here.
    sys::socketstream sock("localhost", p.l.port());

    sys::async_tls tls(r, sock.get_socket(), "localhost");

    ok("  it is not established before the handshake", !tls.established());

    sys::task<std::string> exchange = exchange_line(tls);

    const std::string got = sys::run_until_complete(r, exchange);

    ok("  the handshake completed", tls.established());

    ok("  and the exchange went through", got == "you said: hello", got);
}

/**
 * The section the design exists for.
 *
 * The server sends a whole message in one write -- so it arrives as one TLS
 * record, decrypted in one go -- and the client then reads it out a little at
 * a time.  After the first read the socket has nothing left on it and the SSL
 * has everything.  A reader that waited on the descriptor would wait forever.
 */
static void plaintext_the_reactor_cannot_see(const std::string& cert,
                                             const std::string& key)
{
    std::cout << "\nbuffered plaintext the reactor cannot see:\n";

    // **The server is async here too, and that is not laziness.**  The
    // condition being staged needs the whole payload in *one* TLS record, so
    // that one SSL_read drains the socket and leaves the plaintext inside the
    // SSL.  The blocking tlsstream cannot produce it: its put area is 1024
    // octets, so a large write becomes a run of SSL_writes and a run of
    // records, the socket stays readable between them, and a
    // descriptor-only reader never notices it was wrong.
    //
    // An earlier version of this test used the blocking server and passed
    // against a deliberately naive reader.  That is the whole reason this one
    // looks the way it does.

    sys::listener l(0, "127.0.0.1");
    sys::tls_context ctx = sys::tls_context::server(cert, key);

    const std::string payload(8192, 'x');

    const std::string whole =
        "HTTP/1.1 200 OK\r\nContent-Length: " +
        std::to_string(payload.size()) + "\r\n\r\n" + payload;

    // Set before the close, so a reader that finished can be asked whether
    // the close is what finished it.
    std::atomic<bool> closed{false};

    std::thread server([&l, &ctx, whole, &closed]{
        try {
            const int fd = l.accept(10);

            if(fd < 0) return;

            sys::reactor sr;
            sys::async_tls s(sr, fd, sys::tls_server, ctx);

            sys::task<void> serve = serve_whole(s, whole);

            sys::run_until_complete(sr, serve);

            // Held open, so nothing the client does can be satisfied by a
            // close -- which is the other thing that would wake a
            // descriptor-only reader.  A second and a half rather than the
            // four hundred milliseconds it was: the right reader finishes in
            // seven milliseconds and the wrong one when this close wakes it,
            // the assertion below is about which came first, and the gap
            // between them is the margin a loaded machine gets (#483).
            std::this_thread::sleep_for(std::chrono::milliseconds(1500));

            closed = true;

            ::close(fd);
        }
        catch(std::exception&) {}
    });

    sys::reactor r;
    sys::socketstream sock("localhost", l.port());
    sys::async_tls tls(r, sock.get_socket(), "localhost");

    sys::task<std::string> read_it = fetch_body(tls, 65536);

    // Driven by hand rather than with run_until_complete, and bounded.  A
    // reader that got this wrong does not return a wrong answer -- it *hangs*,
    // waiting on a descriptor that will never be readable again, and a test
    // whose failure mode is a hung suite is a bad test.  Three seconds is far
    // beyond the seven milliseconds the right answer takes and past the
    // second and a half the server holds the connection for, so a wrong
    // reader finishes inside it -- woken by the close -- and is named below,
    // rather than merely timing out here.
    const auto start = std::chrono::steady_clock::now();
    const auto deadline = start + std::chrono::seconds(3);

    read_it.start();

    while(!read_it.done() && std::chrono::steady_clock::now() < deadline)
        r.run_one(std::chrono::milliseconds(50));

    // Taken the moment the read is seen to be done, before anything else:
    // had the server already closed?  The right reader is done long before;
    // the wrong one is done *because* of it.
    const bool after_close = closed.load();

    const double took =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
        .count();

    // The assertion the section exists for.  A descriptor-only reader is still
    // parked here, because the socket was drained into the SSL and the reactor
    // has nothing to report.
    // Two assertions, and only the second one catches the design error.  A
    // reader that asks the descriptor first still *finishes* -- the server's
    // close wakes it -- so "did it finish" passes either way.  What separates
    // them is whether that close had happened yet: measured, 8.8ms against
    // 406ms, back when the server closed at four hundred.
    ok("  the read finished at all", read_it.done(),
       read_it.done() ? std::to_string(took) + "s"
                      : "still parked after " + std::to_string(took) + "s");

    std::string body;

    if(read_it.done()) {
        try { body = read_it.result(); }
        catch(std::exception& e) { ok("  it did not throw", false, e.what()); }
    }

    server.join();

    ok("  and the body came out of the SSL's own buffer", body == payload,
       std::to_string(body.size()) + " octets");

    // The assertion the section exists for, and it is an order of events
    // rather than a clock.  It used to be `took < 0.35`: the right reader
    // takes 7ms and the wrong one 406ms, so the bound sat 56ms under the
    // failure it was there to catch and 343ms over the behaviour it was there
    // to pass -- and under make -j8 a 343ms stall is not rare.  Now the wrong
    // reader is the one the close woke, whenever that was, and a loaded
    // machine has to stall this thread for the whole hold to fail the right
    // one (#483).
    ok("  and without ever waiting on the descriptor",
       read_it.done() && !after_close,
       !read_it.done() ? "never finished"
       : (after_close ? "finished only after the server closed, at "
                      : "finished before the server closed, at ") +
         std::to_string(took) + "s");
}

/** A framing function converted for plain descriptors works over TLS unchanged. */
static void the_framing_functions_do_not_know(const std::string& cert,
                                              const std::string& key)
{
    std::cout << "\nthe framing functions do not know which they have:\n";

    peer p(cert, key);

    p.serve([](sys::tlsstream& s) {
        s << "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
          << "5\r\nhello\r\n6\r\n world\r\n0\r\n\r\n" << std::flush;

        std::this_thread::sleep_for(std::chrono::milliseconds(200));

        s.close();
    });

    sys::reactor r;
    sys::socketstream sock("localhost", p.l.port());
    sys::async_tls tls(r, sock.get_socket(), "localhost");

    sys::task<std::string> get = fetch_body(tls, 8192);

    const std::string body = sys::run_until_complete(r, get);

    // read_body was written and tested against a pipe, and was not touched
    // when the TLS reader arrived.
    ok("  a chunked body reads the same over TLS", body == "hello world",
       "\"" + body + "\"");
}

/** The certificate still has to belong to the host asked for. */
static void the_name_is_still_checked(const std::string& cert,
                                      const std::string& key)
{
    std::cout << "\nthe name is still checked:\n";

    peer p(cert, key);

    p.serve([](sys::tlsstream&) {});

    sys::reactor r;
    sys::socketstream sock("127.0.0.1", p.l.port());

    // A certificate for "localhost", asked to be good for something else.
    sys::async_tls tls(r, sock.get_socket(), "not.the.name");

    sys::task<bool> shake = just_handshake(tls);

    bool threw = false;
    std::string why;

    try { sys::run_until_complete(r, shake); }
    catch(std::exception& e) { threw = true; why = e.what(); }

    ok("  a certificate for the wrong host is refused", threw, why);

    ok("  and it is not established", !tls.established());
}

/**
 * A handshake against a peer that accepts and then says nothing.
 *
 * The shape a slow-loris takes on a TLS port: the connection completes, the
 * ClientHello goes out, and the server never answers.  SSL_connect returns
 * WANT_READ and the reader parks on a descriptor that will never be ready.
 *
 * Named in the previous commit as untested; this is it.
 */
static void a_handshake_can_be_cancelled() {
    std::cout << "\na handshake can be cancelled:\n";

    sys::listener l(0, "127.0.0.1");

    // Accepts and holds the connection open without speaking TLS at all.
    // gave_up is set before the close, so the client can tell a cancellation
    // it was handed at the deadline from one it only noticed when the peer
    // went away.
    std::atomic<bool> gave_up{false};

    std::thread mute([&l, &gave_up]{
        try {
            const int fd = l.accept(10);

            if(fd < 0) return;

            std::this_thread::sleep_for(std::chrono::seconds(3));

            gave_up = true;

            ::close(fd);
        }
        catch(std::exception&) {}
    });

    sys::reactor r;
    sys::socketstream sock("127.0.0.1", l.port());

    sys::cancel_token t = sys::cancel_token::create();

    sys::async_tls tls(r, sock.get_socket(), "localhost", t);

    sys::task<bool> shake = just_handshake(tls);

    shake.start();

    ok("  the handshake is parked", !shake.done());

    sys::deadline(r, std::chrono::milliseconds(100), t);

    const auto start = std::chrono::steady_clock::now();

    bool cancelled = false;

    try { sys::run_until_complete(r, shake); }
    catch(sys::cancelled&) { cancelled = true; }

    // Read the moment the wait returns, before the join below makes it true
    // for everybody.
    const bool peer_had_gone = gave_up.load();

    const double took =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
        .count();

    ok("  a deadline ends it", cancelled);

    // Without the deadline it would sit until the peer closed at three
    // seconds, or forever against one that did not.  Asserted as an order of
    // events: the cancellation arrived while the peer was still holding the
    // connection.  It used to be `took < 1.5` against a measured 0.1s, which
    // said the same thing through the clock and could not tell a deadline
    // that *fired* at 100ms from one whose cancellation was only delivered
    // when the close woke the task (#483).
    ok("  well before the peer gives up", !peer_had_gone,
       std::to_string(took) + "s" +
       (peer_had_gone ? ", after the peer had closed" : ""));

    ok("  and it never established", !tls.established());

    mute.join();
}

/** Writes until it cannot, which is said by the type of what is thrown. */
static sys::task<std::string> write_on(sys::async_tls& t, std::atomic<bool>& reset) {
    co_await t.handshake();
    co_await t.writer().write("hello\r\n");

    // The peer may be slower than this. One write after it has gone can still
    // go into the buffer of the socket, so it is not one that is asked for.
    while(!reset) ::usleep(1000);

    const std::string much(65536, 'x');

    try { for(int i = 0; i < 10000; i++) co_await t.writer().write(much); }
    catch(sys::async_tls::closed& e) { co_return std::string("closed: ") + e.what(); }
    catch(std::exception& e) { co_return std::string("a failure: ") + e.what(); }

    co_return "it was all written";
}

/** As a browser does whose tab is closed in the middle of a picture (#691). */
static void a_peer_that_drops_the_connection(const std::string& cert, const std::string& key) {
    std::cout << "\na peer that drops the connection:\n";

    peer p(cert, key);
    std::atomic<bool> reset{false};

    p.serve([&reset](sys::tlsstream& s) {
        std::string line;
        std::getline(s, line);

        // No close_notify and no FIN: with no time to linger, closing is a reset.
        const linger none = { 1, 0 };
        const int fd = s.get_socket();
        ::setsockopt(fd, SOL_SOCKET, SO_LINGER, &none, sizeof none);

        // Over the same number, so that what the stream closes is this one.
        const int nothing = ::open("/dev/null", O_RDWR);
        ::dup2(nothing, fd);
        ::close(nothing);
        reset = true;
    });

    sys::reactor r;
    sys::socketstream sock("localhost", p.l.port());
    sys::async_tls tls(r, sock.get_socket(), "localhost");

    sys::task<std::string> writing = write_on(tls, reset);
    const std::string got = sys::run_until_complete(r, writing);

    ok("  is a peer that has gone, and no failure of ours", got.find("closed: ") == 0, got);
}

int main() {
    std::cout << std::unitbuf;

    const std::string cert = "async_tls_cert.pem";
    const std::string key = "async_tls_key.pem";

    if(!make_cert(cert, key)) {
        std::cerr << "could not generate a test certificate, skipping"
                  << std::endl;

        return 77;
    }

    ::setenv("SSL_CERT_FILE", cert.c_str(), 1);

    a_client_talks_to_a_blocking_server(cert, key);
    plaintext_the_reactor_cannot_see(cert, key);
    the_framing_functions_do_not_know(cert, key);
    the_name_is_still_checked(cert, key);
    a_handshake_can_be_cancelled();
    a_peer_that_drops_the_connection(cert, key);

    std::remove(cert.c_str());
    std::remove(key.c_str());

    // What a green run does not establish.
    //
    // **That async_tls throws `closed` rather than `exception` when the peer
    // closes cleanly** -- the library half of #438. jhttpd's sort_error()
    // sorts by type and its tests construct the exception directly, so with
    // both throws reverted to the base type, every one of them still passes:
    // checked, three green assertions and zero `closed` in the library. The
    // thrower is therefore unguarded, and it is unguarded on purpose rather
    // than by oversight.
    //
    // A test was written for it and removed. Three findings, in order:
    //
    //   - `SSL_ERROR_ZERO_RETURN` on a *write* is the case production shows
    //     -- all 23 lines that prompted #438 read "the connection was
    //     closed" -- and it needs a peer that sends close_notify and leaves
    //     the socket open. A tlsstream cannot: basic_tlsbuf::close() is
    //     SSL_shutdown followed by Base::close(), so the alert and the FIN
    //     always travel together.
    //   - What a departing tlsstream peer actually produces is
    //     SSL_ERROR_SYSCALL, "an I/O error ... Broken pipe". Measured twice,
    //     with the server returning at once and with it holding the thread
    //     two seconds after close().
    //   - And that is not even stable. The same write *succeeded* under
    //     `make check -j4` where it had thrown when the test ran alone: the
    //     64 KB went into the socket buffer before the FIN was processed.
    //     Three outcomes from one scenario, chosen by the scheduler.
    //
    // a_peer_that_drops_the_connection() has the second of them, by a reset and
    // with writes that do not end before one fails (#691). For the first,
    // no assertion here can pin the thrower without keying on a race, and
    // a test whose answer moves with the load is worse than none -- it fails
    // intermittently until somebody deletes it or adds a retry. Raw OpenSSL
    // on the server side of this file would do it, and that is its own piece
    // of work.
    //
    // That the *server* side handshakes asynchronously.  async_tls takes a
    // tls_server_t and the code path exists, but every test here is an async
    // client against a blocking jlib server -- which is deliberate, since two
    // async ends talking only to each other would pass a shared
    // misunderstanding.  Nothing has driven SSL_accept through the reactor.
    //
    // Not a real peer.  Both ends are jlib and the certificate is one this
    // test generated, as sys_tls_server_test says of itself.
    //
    // Not renegotiation or a KeyUpdate, which is the case WANT_WRITE on a read
    // exists for.  The branch is there and is reached by nothing here; TLS 1.3
    // makes it rare and OpenSSL handles most of it internally.
    //
    // Nothing about the descriptor being shared.  async_tls sets O_NONBLOCK and
    // restores it on destruction, and the rule that a descriptor is either
    // async or blocking is documented rather than enforced -- a caller that
    // hands the same one to a socketstream at the same time gets EAGAIN, and
    // nothing here stops them.
    //
    // And nothing about cancelling a handshake, which the token reaches
    // through want() but which is not exercised.
    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    return failures ? 1 : 0;
}
