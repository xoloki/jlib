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


// Both ends of sending a mail: what a server may answer, and what somebody may
// write. A mail that is made is read again, and has to say the same.

#include "../unstuff.hh"
#include "check.hh"

#include <jlib/net/Email.hh>
#include <jlib/net/compose.hh>
#include <jlib/net/net.hh>
#include <jlib/net/smtp.hh>

#include <jlib/util/Headers.hh>
#include <jlib/util/utf8.hh>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <sstream>
#include <string>

namespace net = jlib::net;

static void answer(const std::string& in)
{
    std::istringstream from(in);

    try {
        const net::smtp::reply r = net::smtp::read(from);

        JLIB_FUZZ_CHECK(r.code >= 200 && r.code < 560, in);
        JLIB_FUZZ_CHECK(!r.lines.empty() && r.lines.size() <= 1000, in);
        for(const std::string& l : r.lines) JLIB_FUZZ_CHECK(l.find('\n') == std::string::npos, in);
    }
    catch(net::smtp::exception&) {}
}

static void mail(const std::string& in)
{
    // Its lines are a name, a subject, an address, two headers, and the text.
    std::string part[6];
    std::size_t at = 0;

    for(int i = 0; i < 5 && at < in.size(); i++) {
        const std::size_t end = std::min(in.find('\n', at), in.size());
        part[i] = in.substr(at, end - at);
        at = end + 1;
    }
    if(at < in.size()) part[5] = in.substr(at);

    net::draft d;
    d.from = { part[0], "a@example.com" };
    d.to = { { "", "b@example.com" }, { part[0], part[2].empty() ? "c@example.com" : part[2] } };
    d.subject = part[1];
    d.answers = part[3];
    d.references = part[4];
    d.text = part[5];
    d.date = 1;
    if(in.size() % 3 == 0) d.files = { { "x", "", part[5] } };

    std::string made;

    try { made = net::compose(d); }
    catch(net::compose_error&) { return; }

    for(const char c : made) JLIB_FUZZ_CHECK((unsigned char)c < 0x7F && ((unsigned char)c >= 0x20 || c == '\n' || c == '\t' || c == '\r'), in);

    net::Email e(jlib::tests::dot_unstuff(net::on_the_wire(made)));

    int headers = 0;
    for(const auto& f : e.headers()) headers += !f.name.empty();
    JLIB_FUZZ_CHECK(headers <= 10, in);
    JLIB_FUZZ_CHECK(!e.headers().has("Bcc") && e.mailboxes("From").size() == 1 && e.mailboxes("To").size() == 2, in);
    JLIB_FUZZ_CHECK(e.mailboxes("To")[0].addr().str() == "b@example.com", in);

    if(!d.files.empty()) {
        int n = 0;
        for(const net::Email& p : e) { n++; if(n == 2) JLIB_FUZZ_CHECK(p.data() == part[5], in); }
        JLIB_FUZZ_CHECK(n == 2, in);
        return;
    }

    std::string want, got = e.data();
    for(std::size_t i = 0; i < part[5].size(); i++) {
        if(part[5][i] == '\r' && i + 1 < part[5].size() && part[5][i + 1] == '\n') continue;
        want += part[5][i] == '\r' ? '\n' : part[5][i];
    }
    if(!want.empty() && want.back() != '\n') want += '\n';
    got.erase(std::remove(got.begin(), got.end(), '\r'), got.end());
    JLIB_FUZZ_CHECK(got == want, in);
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    if(size > 16384) return 0;

    const std::string in(reinterpret_cast<const char*>(data), size);

    answer(in);
    mail(in);

    return 0;
}
