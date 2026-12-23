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

// Which addresses are public, and a connection that is not made to one that
// is refused.

#include <jlib/sys/listener.hh>
#include <jlib/sys/socketstream.hh>

#include <iostream>
#include <string>
#include <vector>

namespace sys = jlib::sys;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

static void which_are_public() {
    std::cout << "\nwhich are public:\n";

    // The first and the last of each range, and what is on either side of it.
    for(const char* const s : {
            "0.0.0.0", "0.255.255.255", "10.0.0.0", "10.255.255.255", "100.64.0.0", "100.127.255.255",
            "127.0.0.1", "127.255.255.255", "169.254.169.254", "172.16.0.0", "172.31.255.255", "192.0.0.0",
            "192.0.2.255", "192.88.99.1", "192.168.0.0", "192.168.255.255", "198.18.0.0", "198.19.255.255",
            "198.51.100.7", "203.0.113.7", "224.0.0.1", "239.255.255.255", "240.0.0.0", "255.255.255.255",
            "::", "::1", "fe80::1", "fc00::1", "fd12:3456::1", "ff02::1", "2001:db8::1", "2001::1",
            "2001:1ff:ffff::1", "3fff::1", "3fff:fff:ffff::1", "100::1", "4000::1",
            // One of the others, said another way.
            "::ffff:127.0.0.1", "::ffff:10.1.2.3", "64:ff9b::192.168.1.1", "2002:7f00:1::1", "2002:c0a8:101::",
            "::127.0.0.1", "64:ff9b:1::1", "not an address" })
        if(sys::address(std::string(s)).is_public()) ok(s, false, "public");

    for(const char* const s : {
            "1.0.0.0", "9.255.255.255", "11.0.0.0", "100.63.255.255", "100.128.0.0", "126.255.255.255", "128.0.0.0",
            "169.253.255.255", "169.255.0.0", "172.15.255.255", "172.32.0.0", "192.0.1.0", "192.0.3.0",
            "192.167.255.255", "192.169.0.0", "198.17.255.255", "198.20.0.0", "223.255.255.255", "8.8.8.8",
            "2001:200::1", "2001:4860:4860::8888", "2606:4700::1111", "2a00:1450::1", "3fff:1000::1",
            "::ffff:8.8.8.8", "64:ff9b::8.8.8.8", "2002:808:808::1" })
        if(!sys::address(std::string(s)).is_public()) ok(s, false, "not public");

    ok("by the registries", failures == 0);
    ok("and it says which it is", sys::address(std::string("2001:DB8:0::1")).text() == "2001:db8::1" &&
       sys::address(std::string("10.0.0.1")).text() == "10.0.0.1");
}

static void what_is_refused_is_not_connected_to() {
    std::cout << "\nwhat is refused is not connected to:\n";

    sys::listener l(0, "127.0.0.1");

    std::vector<std::string> asked;
    std::string why;

    try {
        sys::socketstream s("127.0.0.1", l.port(), 5, 5, [&asked](const sys::address& a) {
            asked.push_back(a.text());
            return false;
        });
    }
    catch(std::exception& e) { why = e.what(); }

    ok("it is asked about, once", asked.size() == 1 && asked[0] == "127.0.0.1");
    ok("and there is no connection, and it says to what",
       why.find("not allowed") != std::string::npos && why.find("127.0.0.1") != std::string::npos, why);

    // By a name, which is what the check is for.
    asked.clear();
    bool good = false;

    try {
        sys::socketstream s("localhost", l.port(), 5, 5, [&asked](const sys::address& a) {
            asked.push_back(a.text());
            return a.text() == "127.0.0.1";
        });

        good = s.good();
    }
    catch(std::exception& e) { why = e.what(); }

    ok("a name is asked about by what it is, and one of them will do",
       good && !asked.empty() && asked.back() == "127.0.0.1", asked.empty() ? why : asked.back());
}

int main() {
    std::cout << std::unitbuf;

    which_are_public();
    what_is_refused_is_not_connected_to();

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    return failures ? 1 : 0;
}
