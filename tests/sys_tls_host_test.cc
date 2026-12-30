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

// Whether a certificate is of the host that was asked for, a name or an
// address, over the blocking stream and the async one (#504).
//
// All of it goes over 127.0.0.1: the host to check is given apart from the
// connection, so an IPv6 address needs no IPv6 here.

#include "certificate.hh"

#include <jlib/sys/async_tls.hh>
#include <jlib/sys/await.hh>
#include <jlib/sys/listener.hh>
#include <jlib/sys/reactor.hh>
#include <jlib/sys/sslstream.hh>
#include <jlib/sys/tls.hh>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>

namespace sys = jlib::sys;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    (good ? std::cout : std::cerr) << (good ? "  ok   " : "  FAIL ") << what
                                   << (detail.empty() ? "" : ": ") << detail << "\n";
}

static int dial(unsigned short port) {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);

    sockaddr_in at;

    std::memset(&at, 0, sizeof at);

    at.sin_family = AF_INET;
    at.sin_port = htons(port);
    at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if(fd >= 0 && ::connect(fd, reinterpret_cast<sockaddr*>(&at), sizeof at) != 0) {
        ::close(fd);

        return -1;
    }

    return fd;
}

static sys::task<bool> just_handshake(sys::async_tls& t) {
    co_await t.handshake();

    co_return true;
}

/** Why the handshake was refused, or nothing if it was not. */
static std::string blocking(int fd, const std::string& host) {
    try {
        sys::basic_sslbuf<char> buf(host, false, sys::adopt, fd, "peer", 0, 10);

        return "";
    }
    catch(std::exception& e) { return e.what(); }
}

static std::string async(int fd, const std::string& host) {
    std::string said;

    try {
        sys::reactor r;
        sys::async_tls tls(r, fd, host);
        sys::task<bool> shake = just_handshake(tls);

        sys::run_until_complete(r, shake);
    }
    catch(std::exception& e) { said = e.what(); }

    ::close(fd);

    return said;
}

static std::string ask(const sys::tls_context& ctx, const std::string& host,
                       std::string (*how)(int, const std::string&))
{
    sys::listener l(0, "127.0.0.1");

    std::thread server([&l, &ctx] {
        try {
            const int fd = l.accept(10);

            if(fd >= 0) sys::tlsstream s(sys::tls_server, ctx, sys::adopt, fd, "", 0, 10);
        }
        catch(std::exception&) {}
    });

    const int fd = dial(l.port());
    const std::string said = fd < 0 ? "no connection" : how(fd, host);

    server.join();

    return said;
}

static void both(const sys::tls_context& ctx, const std::string& san,
                 const std::string& host, bool good)
{
    std::string shown = host;

    for(char& c : shown) if(c == '\0') c = '?';

    const std::string what = shown + (good ? " is " : " is not ") + san;

    std::string said = ask(ctx, host, blocking);
    ok("blocking: " + what, said.empty() == good, said);

    said = ask(ctx, host, async);
    ok("async:    " + what, said.empty() == good, said);
}

static const std::string CERT = "tls_host_cert.pem";
static const std::string KEY = "tls_host_key.pem";
static const std::string OTHER_CERT = "tls_host_other_cert.pem";
static const std::string OTHER_KEY = "tls_host_other_key.pem";

// The common name is nobody's: without a DNS name in it, a certificate goes by
// its common name, and certificate.hh would put localhost there.
static bool make(const std::string& cert, const std::string& key, const std::string& san) {
    return make_cert(cert, key, "nobody.example", san, 60 * 60, true);
}

static void names_and_addresses() {
    // Each has one that is accepted, or that the others are refused would say
    // nothing: it might be that nothing trusts the certificate.
    const struct { std::string san, host; bool good; } CASES[] = {
        { "DNS:localhost", "localhost", true },
        { "DNS:localhost", "LOCALHOST", true },
        { "DNS:localhost", "other.example", false },
        { "DNS:localhost", "127.0.0.1", false },
        { "DNS:localhost", std::string("localhost\0.other.example", 24), false },

        { "DNS:*.example.com", "a.example.com", true },
        { "DNS:*.example.com", "a.b.example.com", false },
        { "DNS:localhost,DNS:a*.example.com", "localhost", true },
        { "DNS:localhost,DNS:a*.example.com", "ab.example.com", false },

        { "IP:127.0.0.1", "127.0.0.1", true },
        { "IP:127.0.0.1", "127.0.0.2", false },
        { "IP:127.0.0.1", "localhost", false },

        { "IP:::1", "::1", true },
        { "IP:::1", "0:0:0:0:0:0:0:1", true },
        { "IP:::1", "::2", false },
        { "IP:::1", "127.0.0.1", false },

        // An address that is there only as a name. RFC 9110 4.3.5 wants an
        // iPAddress for it, and nobody should have been given the name.
        { "DNS:localhost,DNS:127.0.0.1", "localhost", true },
        { "DNS:localhost,DNS:127.0.0.1", "127.0.0.1", false }
    };

    std::string made;
    sys::tls_context ctx;

    for(const auto& c : CASES) {
        if(c.san != made) {
            if(!make(CERT, KEY, c.san)) { ok("a certificate for " + c.san, false); continue; }

            made = c.san;
            ctx = sys::tls_context::server(CERT, KEY);
        }

        both(ctx, c.san, c.host, c.good);
    }
}

/**
 * What is sent as SNI, by which certificate comes back. Only the one that the
 * trust store has is accepted.
 */
static void only_a_name_is_sent() {
    if(!make(CERT, KEY, "DNS:localhost,IP:127.0.0.1") ||
       !make(OTHER_CERT, OTHER_KEY, "DNS:other.example"))
    {
        ok("two certificates", false);

        return;
    }

    sys::tls_context named = sys::tls_context::server(OTHER_CERT, OTHER_KEY);

    named.add_site("localhost", CERT, KEY);

    both(named, "asked for by name", "localhost", true);

    sys::tls_context unnamed = sys::tls_context::server(CERT, KEY);

    unnamed.add_site("127.0.0.1", OTHER_CERT, OTHER_KEY);

    both(unnamed, "asked for without a name", "127.0.0.1", true);
}

/** A host that cannot be checked is no reason to go on without a check. */
static void what_cannot_be_checked() {
    const sys::tls_context ctx = sys::tls_context::client();

    for(const std::string& host : { std::string(), std::string("[::1]"),
                                    std::string("localhost\0", 10) })
    {
        SSL* ssl = ctx.new_ssl();
        bool threw = false;

        try { sys::expect_host(ssl, host); }
        catch(sys::tls_context::exception&) { threw = true; }

        // OpenSSL 3 takes the brackets for a name, that no certificate has.
        if(host != "[::1]" || OPENSSL_VERSION_NUMBER >= 0x40000000L)
            ok("expect_host() throws for a host of " + std::to_string(host.size()), threw);

        SSL_free(ssl);
    }
}

int main() {
    if(!make(CERT, KEY, "DNS:localhost")) {
        std::cerr << "could not generate a test certificate, skipping" << std::endl;

        return 77;
    }

    ::setenv("SSL_CERT_FILE", CERT.c_str(), 1);

    names_and_addresses();
    only_a_name_is_sent();
    what_cannot_be_checked();

    for(const std::string& f : { CERT, KEY, OTHER_CERT, OTHER_KEY }) std::remove(f.c_str());

    if(failures) std::cerr << failures << " failed\n";

    return failures ? 1 : 0;
}
