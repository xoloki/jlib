/* -*- mode: C++ c-basic-offset: 4 -*-
 *
 * Copyright (c) 2027 Joey Yandle <xoloki@gmail.com>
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

// Which server a key is for (#704): what is one server and what is not, which is
// all that keeps a key from being sent to somebody else. What is kept, and what
// is sent, is in app_juanaco_test.

#include <jlib/apps/harness/keeping.hh>

#include <iostream>
#include <string>

namespace juanaco = jlib::apps::juanaco;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(good) { std::cout << "  ok   " << what << "\n"; return; }

    ++failures;
    std::cerr << "  FAIL " << what << ": " << detail << "\n";
}

int main() {
    const std::string a = "https://api.anthropic.com/v1";

    const struct { std::string url, name; } NAMES[] = {
        { a, "api.anthropic.com" },
        { "https://API.Anthropic.com:443/other", "api.anthropic.com" },
        { "https://api.anthropic.com:8443/v1", "api.anthropic.com:8443" },
        { "http://api.anthropic.com/v1", "http://api.anthropic.com" },
        { "http://127.0.0.1:8080/v1", "http://127.0.0.1:8080" },
        { "http://localhost:80/v1", "http://localhost" },
        { "http://[::1]:8080/v1", "http://[::1]:8080" },
        // Whom it is sent to, and not what it looks like.
        { "https://api.anthropic.com@evil.example/v1", "evil.example" },
        { "https://api.anthropic.com:x@evil.example:443/v1", "evil.example" },
        { "https://evil.example/api.anthropic.com", "evil.example" },
        { "https://evil.example/?https://api.anthropic.com", "evil.example" },
        { "https://api.anthropic.com.evil.example/v1", "api.anthropic.com.evil.example" },
        { "", "" }, { "api.anthropic.com", "" }, { "not a url", "" },
    };

    for(const auto& n : NAMES) ok("\"" + n.url + "\" is \"" + n.name + "\"", juanaco::server_of(n.url) == n.name, juanaco::server_of(n.url));

    ok("one server by two ways to write it", juanaco::same_server(a, "https://API.anthropic.com:443/v2"));
    ok("another port is another", !juanaco::same_server(a, "https://api.anthropic.com:444/v1"));
    ok("and so is one in the clear", !juanaco::same_server(a, "http://api.anthropic.com/v1") && !juanaco::same_server(a, "http://api.anthropic.com:443/v1"));
    ok("what is no address is no server, and not the same as another", !juanaco::same_server("", "") && !juanaco::same_server("nonsense", "nonsense"));

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures << " failure(s)\n";

    return failures ? 1 : 0;
}
