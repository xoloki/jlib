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

#include <iostream>
#include <string>

#include <jlib/net/Email.hh>

using jlib::net::Email;

static int failures = 0;

/** A message holding a message, and so on, this many times over. */
static std::string forwarded(unsigned int levels) {
    std::string m;

    for(unsigned int i = 0; i < levels; i++)
        m += "Content-Type: message/rfc822\r\n\r\n";

    return m + "Content-Type: text/plain\r\n\r\ninnermost\r\n";
}

/** The same with multiparts, each with its own boundary. */
static std::string multiparts(unsigned int levels) {
    std::string m = "Content-Type: text/plain\r\n\r\ninnermost";

    for(unsigned int i = 0; i < levels; i++) {
        const std::string b = "b" + std::to_string(i);

        m = "Content-Type: multipart/mixed; boundary=" + b + "\r\n\r\n"
            "--" + b + "\r\n" + m + "\r\n--" + b + "--\r\n";
    }

    return m;
}

static void check(const std::string& what, const std::string& raw,
                  unsigned int expected) {
    Email email(raw);
    const Email* e = &email;
    unsigned int depth = 0;

    for(; !e->empty(); depth++)
        e = &*e->begin();

    if(depth != expected) {
        std::cerr << "net_email_depth_test: " << what << " parsed " << depth
                  << " deep, not " << expected << "\n";
        ++failures;
    }

    // What was not parsed is still there.
    if(e->data().find("innermost") == std::string::npos) {
        std::cerr << "net_email_depth_test: " << what
                  << " lost its innermost text\n";
        ++failures;
    }
}

int main() {
    const unsigned int most = Email::MAX_DEPTH;

    check("a few forwards", forwarded(3), 3);
    check("a few multiparts", multiparts(3), 3);
    check("forwards at the limit", forwarded(most), most);
    check("forwards past the limit", forwarded(1000), most);
    check("multiparts past the limit", multiparts(200), most);

    return failures ? 1 : 0;
}
