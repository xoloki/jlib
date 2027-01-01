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
 */

// What a stranger nests is read or refused, on a thread with as little stack as
// a second one has on macOS. Without a limit that fits, it ends the program.

#include <jlib/net/Email.hh>
#include <jlib/net/address.hh>
#include <jlib/net/authentication.hh>
#include <jlib/net/imap_response.hh>

#include <jlib/util/conf.hh>
#include <jlib/util/content_type.hh>
#include <jlib/util/dates.hh>
#include <jlib/util/xml.hh>

#include <pthread.h>

#include <exception>
#include <functional>
#include <iostream>
#include <string>

namespace net = jlib::net;
namespace util = jlib::util;

static int failures = 0;

static void ok(const std::string& what, bool good) {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what << std::endl;
}

/** What std::thread gives on macOS, and there is no way to ask it for more. */
static const std::size_t STACK = 512 * 1024
#if defined(__SANITIZE_ADDRESS__)
    // Which puts something around each variable. There it is for what else is
    // wrong, and not for how much this takes.
    * 8
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
    * 8
#endif
#endif
    ;

static void on_a_thread(std::function<void()> f) {
    pthread_attr_t how;
    pthread_t t;

    pthread_attr_init(&how);

    const auto run = [](void* p) -> void* { (*static_cast<std::function<void()>*>(p))(); return nullptr; };

    if(pthread_attr_setstacksize(&how, STACK) == 0 && pthread_create(&t, &how, run, &f) == 0) pthread_join(t, nullptr);
    else ok("a thread", false);

    pthread_attr_destroy(&how);
}

static std::string times(const std::string& s, int n) {
    std::string all;
    while(n-- > 0) all += s;
    return all;
}

int main() {
    const auto comment = [](int n) { return times("(", n) + "x" + times(")", n); };

    const struct { const char* name; std::function<bool(int)> read; } each[] = {
        { "an address", [&](int n) { return net::mailbox::parse_header(comment(n) + " a@b.c", net::lenient()).size() == 1; } },
        { "a Content-Type", [&](int n) { return util::content_type::parse("text/plain " + comment(n)).subtype() == "plain"; } },
        { "a date", [&](int n) { return util::dates::from_mail("Thu, 31 Dec 2026 10:00:00 +0000 " + comment(n)).has_value(); } },
        { "who vouches for a mail", [&](int n) { net::authentication a; return net::authentication::parse("mx.example; dmarc=pass " + comment(n) + " header.from=a.b", a); } },
        { "what an IMAP server says", [](int n) { return net::imap::response::valid("* 1 FETCH (BODYSTRUCTURE " + times("(", n) + "\"TEXT\" 1" + times(")", n) + ")\r\n"); } },
        { "XML", [](int n) { util::xml::parse(times("<a>", n) + "x" + times("</a>", n)); return true; } },
        { "a configuration", [](int n) { return util::conf::parse(times("a { ", n) + "b;" + times(" }", n)).size() == 1; } },
    };

    for(const auto& e : each) {
        const auto read = [&e](int n) {
            bool good = false;

            on_a_thread([&] {
                try { good = e.read(n); }
                catch(std::exception&) {}
            });

            return good;
        };

        ok(std::string(e.name) + ", forty deep", read(40));

        // The deepest that is still read takes the most, and that is another one for each.
        bool last = false;
        for(int n = 40; n <= 1000; n += 40) last = read(n);

        ok("  and a thousand is refused, with nothing between that ends the program", !last);
    }

    // These are written by hand, and "unexpected input" would send somebody looking for it.
    const auto why = [](const std::function<void()>& f) {
        try { f(); }
        catch(std::exception& e) { return std::string(e.what()); }

        return std::string();
    };

    ok("a configuration says that it is too deep", why([] { util::conf::parse(times("a { ", 100) + "b;" + times(" }", 100)); }).find("nested too deep") != std::string::npos);
    ok("and so does XML", why([] { util::xml::parse(times("<a>", 300) + "x" + times("</a>", 300)); }).find("nested too deep") != std::string::npos);

    // And a whole mail, which is all of these at once.
    on_a_thread([&] {
        const std::string c = comment(1000);

        try { net::Email e("From: " + c + " a@b.c\r\nTo: " + c + " b@b.c\r\nDate: " + c + "\r\nContent-Type: text/plain " + c + "\r\n\r\nbody\r\n"); e.mailboxes("From"); }
        catch(std::exception&) {}
    });
    ok("a mail that has them all", true);

    std::cout << (failures ? "FAILED" : "all is well") << std::endl;

    return failures ? 1 : 0;
}
