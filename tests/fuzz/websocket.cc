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

// Frames of a WebSocket, from either end.

#include "check.hh"

#include <jlib/net/websocket.hh>

#include <cstddef>
#include <cstdint>
#include <string>

namespace ws = jlib::net::websocket;

static void from(ws::sender who, const std::string& in)
{
    std::size_t at = 0;

    try {
        while(at < in.size()) {
            ws::frame f;
            const std::size_t n = ws::decode(std::string_view(in).substr(at), f, who, 4096);

            if(!n) break;

            JLIB_FUZZ_CHECK(n >= 2 && at + n <= in.size() && f.payload.size() <= 4096 && f.payload.size() < n, in);
            JLIB_FUZZ_CHECK(!ws::control(f.op) || (f.fin && f.payload.size() <= 125), in);

            // Written again it is as long, since there is one way to say how long.
            const std::string s = ws::encode(f, who, 0x12345678);
            ws::frame g;

            JLIB_FUZZ_CHECK(s.size() == n && ws::decode(s, g, who, 4096) == n && g.payload == f.payload && g.op == f.op && g.fin == f.fin, in);

            // And no less of it is a frame.
            JLIB_FUZZ_CHECK(ws::decode(std::string_view(s).substr(0, n - 1), g, who, 4096) == 0, in);

            at += n;
        }
    }
    catch(const ws::error&) {}
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    if(size > 8192) return 0;

    const std::string in(reinterpret_cast<const char*>(data), size);

    from(ws::sender::client, in);
    from(ws::sender::server, in);

    return 0;
}
