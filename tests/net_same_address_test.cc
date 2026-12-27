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

// same_address: a predicate that used to say yes too readily.
//
// same_address extracted both addresses, uppercased, and compared.
// extract_address returns "" for anything with no @ in it, so two unparseable
// strings both became "" and compared equal: same_address("Joe Yandle",
// "Bob Smith") was true.  A function whose whole job is "is this the same
// person" answered yes for two different people whenever it could not read
// either one of them.

#include <jlib/net/net.hh>

#include <iostream>
#include <string>

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

static void an_address_it_cannot_read_matches_nothing() {
    std::cout << "same_address:\n";

    // The regression.  Both of these extract to "", and used to compare equal.
    ok("two different names are not the same person",
       !jlib::net::same_address("Joe Yandle", "Bob Smith"));

    ok("nor are an empty string and some garbage",
       !jlib::net::same_address("", "garbage"));

    ok("nor are two empty strings",
       !jlib::net::same_address("", ""));

    ok("nor is a name the same as a real address",
       !jlib::net::same_address("Joe Yandle", "joey@dbzero.com"));

    // and it still says yes when it should
    ok("the same address is the same address",
       jlib::net::same_address("joey@dbzero.com", "joey@dbzero.com"));

    ok("through a display name",
       jlib::net::same_address("Joey Yandle <joey@dbzero.com>", "joey@dbzero.com"));

    ok("and case does not matter",
       jlib::net::same_address("JOEY@DBZERO.COM", "joey@dbzero.com"));
}

int main() {
    std::cout << std::unitbuf;

    an_address_it_cannot_read_matches_nothing();

    // What this does not establish.
    //
    // same_address still folds case across the whole address, including the
    // local part, which RFC 5321 2.4 says is case sensitive.  That is a
    // deliberate hold rather than an oversight -- the requirement binds
    // relays, jlib is a user agent, and every large provider folds -- and it
    // is due to become a policy flag when the RFC 5322 parser lands.  Nothing
    // here tests the quoted local part ("Joe"@x.com vs "joe"@x.com), which is
    // the case where 5321 is unambiguous and folding is simply wrong.
    return failures ? 1 : 0;
}
