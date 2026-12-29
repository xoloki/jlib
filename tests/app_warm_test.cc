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
 *
 */

// What a server has in its cache, kept for longer than it keeps it (#548), with
// tenths of a second for minutes.

#include <jlib/ai/anthropic.hh>
#include <jlib/apps/harness/warm.hh>
#include <jlib/sys/server.hh>

#include "scripted.hh"

#include <atomic>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <unistd.h>

namespace anthropic = jlib::ai::anthropic;
namespace sys = jlib::sys;
namespace warm = jlib::apps::warm;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    std::cout << (good ? "  ok   " : "  FAIL ") << what << (good || detail.empty() ? "" : ": " + detail) << std::endl;
    if(!good) failures++;
}

template<typename F> static bool until(F f, double seconds = 10) {
    for(int i = 0; i < int(seconds * 50); i++) { if(f()) return true; ::usleep(20 * 1000); }
    return f();
}

int main() {
    jlib::tests::script sc;

    sys::server::policy many;
    many.threads = 4;

    sys::server server(0, [&sc](sys::socketstream& s, const sys::peer&) { jlib::tests::serve(s, sc); }, "127.0.0.1", sys::tls_context(), many);
    server.on_error([](const std::exception&, const sys::peer&) {});
    std::thread th([&server] { server.run(); });

    std::mutex lock;
    std::vector<warm::came> all;
    const auto told = [&](const warm::came& c) { std::lock_guard<std::mutex> hold(lock); all.push_back(c); };
    const auto said = [&]() { std::lock_guard<std::mutex> hold(lock); return all; };

    anthropic::request r;
    r.max_tokens = 0;
    r.messages = { { "system", std::string(4000, 's') }, { "user", "hello" } };

    warm::plan p;
    p.url = "http://127.0.0.1:" + std::to_string(server.port()) + "/v1/messages";
    p.send.add("anthropic-version", anthropic::VERSION);
    p.body = r.str();
    p.every = std::chrono::milliseconds(150);
    p.most = 3;
    p.adds = true;

    const auto begin = [&]() { std::lock_guard<std::mutex> hold(lock); all.clear(); sc.warmed = 0; sc.kept.clear(); p.last = warm::clock::now(); };

    std::cout << "keeping it:\n";

    begin();
    {
        const warm::clock::time_point at = p.last;
        warm::keeper k(p, told);
        ok("not before it is time", said().empty());
        ok("as often as it may, and no more", until([&] { return said().size() == 3; }) && (::usleep(400 * 1000), said().size() == 3 && sc.warmed == 3), std::to_string(said().size()));
        ok("  each a while after the one before", k.last() - at >= std::chrono::milliseconds(450));
        ok("  the first writes what is new, and the others read it", said()[0].written > 900 && said()[1].written == 0 && said()[1].read > 900 && said()[2].read > 900 && said()[2].failed.empty());
    }

    // The same with nothing that is new to it: then it was not kept.
    begin();
    p.adds = false;
    {
        warm::keeper k(p, told);
        ok("one that finds nothing there is the last", until([&] { return said().size() == 1; }) && (::usleep(500 * 1000), said().size() == 1), std::to_string(said().size()));
    }

    begin();
    p.adds = true;
    sc.kept_for = 0.05;
    {
        warm::keeper k(p, told);
        ok("  and so is one that never finds it again", until([&] { return said().size() == 2; }) && (::usleep(500 * 1000), said().size() == 2), std::to_string(said().size()));
    }
    sc.kept_for = 0;

    // A laptop that was asleep.
    begin();
    p.last = warm::clock::now() - std::chrono::minutes(6);
    {
        warm::keeper k(p, told);
        ::usleep(500 * 1000);
        ok("nothing is asked for when it is long gone", said().empty() && sc.warmed == 0);
    }

    begin();
    p.last = warm::clock::now() - std::chrono::minutes(4);
    {
        warm::keeper k(p, told);
        ok("  and what is only late is done at once", until([&] { return !said().empty(); }));
    }

    std::cout << "ending it:\n";

    begin();
    p.every = std::chrono::minutes(4);
    {
        const auto from = std::chrono::steady_clock::now();
        { warm::keeper k(p, told); ::usleep(200 * 1000); }    // and it is waiting by then
        ok("it does not wait for the next", std::chrono::steady_clock::now() - from < std::chrono::seconds(1) && said().empty());
    }

    begin();
    p.every = std::chrono::milliseconds(50);
    {
        std::atomic<bool> there{false};
        sys::server mute(0, [&there](sys::socketstream&, const sys::peer&) { there = true; ::sleep(3); }, "127.0.0.1");
        mute.on_error([](const std::exception&, const sys::peer&) {});
        std::thread m([&mute] { mute.run(); });

        warm::plan q = p;
        q.url = "http://127.0.0.1:" + std::to_string(mute.port()) + "/v1/messages";
        std::chrono::steady_clock::time_point from;
        {
            warm::keeper k(q, told);
            until([&] { return there.load(); });
            from = std::chrono::steady_clock::now();
        }
        ok("  nor for an answer, and says nothing of it", there && std::chrono::steady_clock::now() - from < std::chrono::seconds(1) && said().empty());
        mute.stop();
        m.join();
    }

    begin();
    p.send = jlib::util::http::fields();
    {
        warm::keeper k(p, told);
        ok("one that is refused is the last, and says why", until([&] { return !said().empty(); }) && (::usleep(300 * 1000), said().size() == 1) &&
           said()[0].failed == "anthropic-version: header is required", said().empty() ? "" : said()[0].failed);
    }

    begin();
    p.url = "http://127.0.0.1:1/v1/messages";
    {
        warm::keeper k(p, told);
        ok("  and so is one that nobody answers", until([&] { return !said().empty(); }) && !said()[0].failed.empty());
    }

    std::cout << "how often it is worth it:\n";

    ok("for what it costs to write it once", warm::worth(2.5, 0.1) == 25 && warm::worth(1.25, 0.1) == 12);
    ok("  and not for ever, nor never, whatever is said to be the price", warm::worth(5, 0.0001) == 100 && warm::worth(0.1, 5) == 1 && warm::worth(0, 0) == 12 && warm::worth(1, 0) == 12);

    sc.closing = true;
    server.stop();
    th.join();

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures << " failure(s)\n";

    return failures ? 1 : 0;
}
