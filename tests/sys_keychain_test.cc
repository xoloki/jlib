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

// sys::keychain, on one of its own: see keychain.hh, of the tests.
//
// What is not here is what another build of a program may do, since macOS asks
// whoever is at the screen about that. By hand, with two builds: neither is
// given what the other has put there unless the user says so, and either can
// put another in its place, or take it away.

#include "confined.hh"
#include "keychain.hh"

#include <jlib/sys/keychain.hh>

#include <iostream>
#include <string>

using jlib::sys::keychain;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!good && !detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

static std::string all(const keychain& k) {
    std::string s;
    for(const std::string& n : k.names()) s += (s.empty() ? "" : " ") + n;
    return s;
}

int main() {
    std::cout << std::unitbuf;

    if(!keychain::there()) {
        bool said = false;

        try { keychain k("jlib-test"); }
        catch(keychain::unavailable&) { said = true; }

        ok("where there is none it says so", said);

        return failures ? 1 : 0;
    }

    const jlib::tests::own_keychain own;

    if(!own.there()) {
        std::cout << "sys_keychain_test: no keychain could be made to try it on\n";
        return jlib::tests::confined() ? 77 : 1;
    }

    keychain k("jlib-test"), other("jlib-test-2");

    ok("there is nothing to begin with", all(k).empty() && !k.has("a.example") && !k.get("a.example"));

    const std::string any("nought \0, line\n, and \xc3\xa9 \xff", 25);

    k.put("a.example", "one");
    k.put("b.example", any);
    k.put("a.example", "two");

    ok("what is put is had, whatever it is", k.get("b.example") == any);
    ok("and the last of what had a name", k.get("a.example") == "two");
    ok("each name once", all(k) == "a.example b.example", all(k));
    ok("one that is empty is there", (k.put("e", ""), k.has("e")) && k.get("e") == "");
    ok("nobody else's by the same name", !other.get("a.example") && all(other).empty());

    other.put("a.example", "theirs");
    k.forget("a.example");
    k.forget("e");
    k.forget("never.example");

    ok("one that is forgotten is not there, and the others are", !k.get("a.example") && all(k) == "b.example" && other.get("a.example") == "theirs", all(k));

    // One that somebody has put there to be written into: what is put goes
    // somewhere else. This one is by the tool that comes with the system.
    std::string out, err;
    jlib::sys::run({ "/usr/bin/security", "add-generic-password", "-s", "jlib-test", "-a", "trap.example#0", "-w", "planted" }, out, err);
    ok("what somebody else has put there is seen", k.has("trap.example"));
    k.put("trap.example", "secret");
    jlib::sys::run({ "/usr/bin/security", "dump-keychain" }, out, err);
    ok("and is not written into, but is gone", k.get("trap.example") == "secret" && out.find("trap.example#") != std::string::npos &&
       out.find("trap.example#0\"") == std::string::npos);
    ok("it is called what the user will be asked about", out.find("\"jlib-test: trap.example\"") != std::string::npos);

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures << " failure(s)\n";

    return failures ? 1 : 0;
}
