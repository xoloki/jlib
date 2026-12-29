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

// What a server says of where a mail is from, with a sender's words in it.

#include "check.hh"

#include <jlib/net/authentication.hh>

#include <cstddef>
#include <cstdint>
#include <string>

using jlib::net::authentication;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    if(size > 4096) return 0;

    const std::string in(reinterpret_cast<const char*>(data), size);
    authentication a;

    if(!authentication::parse(in, a)) JLIB_FUZZ_CHECK(a.by.empty() && a.results.empty(), in);
    else for(const authentication::result& r : a.results) JLIB_FUZZ_CHECK(!r.method.empty() && !r.value.empty(), in);

    // Whatever is in quotes or in a comment is not another result, nor is it
    // less than there was.
    std::string quoted, comment;

    for(const char c : in) {
        if((unsigned char)c < 0x20 || c == 0x7F) continue;
        if(c == '"' || c == '\\') quoted += '\\';
        if(c == '(' || c == ')' || c == '\\') comment += '\\';
        quoted += c;
        comment += c;
    }

    JLIB_FUZZ_CHECK(authentication::parse("mx.example; spf=pass (" + comment + ") smtp.mailfrom=\"" + quoted + "\"@x.example; dmarc=fail header.from=y.example", a), in);
    JLIB_FUZZ_CHECK(a.results.size() == 2 && a.results[1].method == "dmarc" && a.results[1].value == "fail", in);
    JLIB_FUZZ_CHECK(a.results[0].about.size() == 1 && a.results[0].about["smtp.mailfrom"].ends_with("@x.example"), in);

    return 0;
}
