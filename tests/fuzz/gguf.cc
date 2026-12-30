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

// A model's file, which somebody has downloaded: what it says of itself, and what
// is in it.

#include "check.hh"

#include <jlib/ai/gguf.cc>
#include <cstdio>
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <string>

using jlib::ai::gguf;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    if(size > 8192) return 0;

    const std::string in(reinterpret_cast<const char*>(data), size);

    // It is read by its name, so there has to be one.
    static const std::string name = "/tmp/jlib_fuzz_gguf_" + std::to_string(::getpid());

    std::FILE* const f = std::fopen(name.c_str(), "wb");
    if(!f) return 0;
    std::fwrite(in.data(), 1, in.size(), f);
    std::fclose(f);

    try {
        const gguf g(name);

        for(const auto& [k, v] : g.metadata()) JLIB_FUZZ_CHECK(g.has(k) && v.strings.size() <= in.size() && v.numbers.size() <= in.size(), in);

        for(const gguf::tensor_info& t : g.tensors()) {
            try { JLIB_FUZZ_CHECK(g.read_raw(t).size() <= in.size(), in); }
            catch(const gguf::exception&) {}

            try { g.read(t); }
            catch(const gguf::exception&) {}
        }
    }
    catch(const gguf::exception&) {}

    std::remove(name.c_str());

    return 0;
}
