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

// Ending, from another thread, what is waiting on a socket.

#include <jlib/sys/cutoff.hh>
#include <jlib/sys/listener.hh>
#include <jlib/sys/socketstream.hh>
#include <jlib/sys/sslstream.hh>

#include <chrono>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <unistd.h>

namespace sys = jlib::sys;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

/** How long something took that was cut off after a fifth of a second. */
static double cut_after(const std::shared_ptr<sys::cutoff>& c, const std::function<void()>& what) {
    const auto start = std::chrono::steady_clock::now();

    std::thread t([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        c->cut();
    });

    try { what(); }
    catch(std::exception&) {}

    const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    t.join();

    return took;
}

static bool soon(double took) { return took > 0.1 && took < 5; }

int main() {
    std::cout << std::unitbuf;
    std::cout << "\ncut off:\n";

    // Nobody accepts here, so a connection is made and nothing comes.
    sys::listener quiet(0, "127.0.0.1");

    auto c = std::make_shared<sys::cutoff>();
    int got = 0;

    double took = cut_after(c, [&] {
        sys::socketstream s("127.0.0.1", quiet.port(), 30, 30, sys::address_check(), c);
        got = s.get();
    });
    ok("a read comes back, with the end", soon(took) && got == EOF && c->is_cut(), std::to_string(took));

    std::string why;
    try { sys::socketstream s("127.0.0.1", quiet.port(), 30, 30, sys::address_check(), c); }
    catch(std::exception& e) { why = e.what(); }
    ok("and nothing is connected after it", !why.empty(), why);

    ok("one that was made in the meantime is told that it is too late", !c->add(12345) && sys::cutoff().add(12345));

    c = std::make_shared<sys::cutoff>();
    took = cut_after(c, [&] { sys::tlsstream s("127.0.0.1", quiet.port(), false, 30, 30, sys::address_check(), c); });
    ok("a handshake that nobody answers", soon(took), std::to_string(took));

    // On Linux a write to a connection that is over is a signal, which nobody
    // here handles: not being alive would be the failure. The other end goes
    // away in the middle of this one, with something unread, which is a reset.
    int gone = 0;

    for(int i = 0; i < 20; i++) {
        sys::listener l(0, "127.0.0.1");
        std::thread leaves([&l] { ::close(l.accept(5)); });

        try { sys::tlsstream s("127.0.0.1", l.port(), false, 5, 5); }
        catch(std::exception&) { gone++; }

        leaves.join();
    }

    ok("and one whose server has gone is only an error", gone == 20, std::to_string(gone));

    // One whose backlog is full does not answer at all, as in net_http_test.
    sys::listener full(0, "127.0.0.1", 1);
    std::vector<std::unique_ptr<sys::socketstream> > waiting;
    bool stuck = false;

    while(!stuck && waiting.size() < 64) {
        try { waiting.emplace_back(new sys::socketstream("127.0.0.1", full.port(), 0.5)); }
        catch(std::exception&) { stuck = true; }
    }

    for(const double timeout : { 30.0, 0.0 }) {
        c = std::make_shared<sys::cutoff>();
        took = cut_after(c, [&] { sys::socketstream s("127.0.0.1", full.port(), timeout, 30, sys::address_check(), c); });
        ok(timeout > 0 ? "connecting" : "connecting, for as long as it takes", stuck && soon(took), std::to_string(took));
    }

    c = std::make_shared<sys::cutoff>();
    const auto start = std::chrono::steady_clock::now();
    try { sys::socketstream s("127.0.0.1", full.port(), 0.5, 30, sys::address_check(), c); }
    catch(std::exception&) {}
    took = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    ok("which still ends by itself in its time", took > 0.4 && took < 3, std::to_string(took));

    // One that has been closed is nobody's any more, and its number is soon
    // somebody else's.
    c = std::make_shared<sys::cutoff>();
    { sys::socketstream s("127.0.0.1", quiet.port(), 5, 5, sys::address_check(), c); }

    sys::socketstream other("127.0.0.1", quiet.port(), 5, 0.3);
    c->cut();
    other.get();
    ok("one that was closed is not ended again, whoever has its number", other.timed_out());

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    return failures ? 1 : 0;
}
