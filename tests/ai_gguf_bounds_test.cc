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

// A tensor's shape comes from the file, and a matrix counts in 32 bits.  A
// shape that does not fit has to be refused, or less is allocated than is then
// read into it.  Unlike ai_gguf_test this writes its own files, so it needs no
// model and never skips.

#include <jlib/ai/gguf.hh>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <new>
#include <string>
#include <vector>

namespace ai = jlib::ai;

static const char* PATH = "ai_gguf_bounds_test.gguf";

/** The most that was asked for at once. */
static std::size_t most = 0;

void* operator new(std::size_t n) {
    if(n > most) most = n;
    if(void* const p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}

void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

/** A file holding one tensor, "t", of this shape, f32 if nothing is said, and 4096 bytes of data. */
static void write_file(const std::vector<std::uint64_t>& shape, std::uint32_t type = 0) {
    std::ofstream f(PATH, std::ios::binary);

    auto u32 = [&](std::uint32_t v) { f.write(reinterpret_cast<char*>(&v), 4); };
    auto u64 = [&](std::uint64_t v) { f.write(reinterpret_cast<char*>(&v), 8); };

    f.write("GGUF", 4);
    u32(3);                             // version
    u64(1);                             // tensors
    u64(0);                             // metadata keys

    u64(1);
    f.write("t", 1);
    u32(static_cast<std::uint32_t>(shape.size()));
    for(std::uint64_t d : shape) u64(d);
    u32(type);
    u64(0);                             // offset

    // Past the padding to the alignment, and then some.
    const std::string data(4096, '\0');
    f.write(data.data(), data.size());
}

int main() {
    int failures = 0;

    const std::uint64_t two32 = std::uint64_t(1) << 32;

    const std::vector<std::uint64_t> bad[] = {
        { 65536, 65536 },               // product is 0 in 32 bits
        { two32 + 1 },                  // one dimension is 1 in 32 bits
        { two32, two32 },               // product is 0 in 64 bits
        { 0, two32 }
    };

    for(const auto& shape : bad) {
        write_file(shape);

        // Refused on opening, before anything can be sized from the shape.
        try {
            const ai::gguf g(PATH);

            std::cerr << "ai_gguf_bounds_test: accepted a shape beginning "
                      << shape[0] << "\n";
            ++failures;
        }
        catch(ai::gguf::exception&) {}
    }

    // One that a matrix could hold, 16 GB of it, in a file of some kilobytes. It
    // was asked for before anybody looked, so this is about the memory; and one
    // that is only a little short, which is a download that was cut off.
    for(const auto& shape : std::vector<std::vector<std::uint64_t>>{ { 65535, 65535 }, { 1025 } }) {
        write_file(shape);

        std::string why;
        most = 0;

        try { const ai::gguf g(PATH); }
        catch(ai::gguf::exception& e) { why = e.what(); }

        if(why.find("ends before tensor 't' does") == std::string::npos || most > 1000000) {
            std::cerr << "ai_gguf_bounds_test: a file that is too short for " << shape[0] << ": " << why << "\n";
            ++failures;
        }
    }

    // A type that is not read here has no size that the file could be held to.
    // It may be there, for somebody who wants the others, and is refused before
    // there is room made for it.
    for(const std::uint32_t type : { 2u, 7u, 15u, 99u }) {
        write_file({ 65535, 65535 }, type);

        std::string why;
        most = 0;

        try { const ai::gguf g(PATH); g.read("t"); }
        catch(ai::gguf::exception& e) { why = e.what(); }

        if(why.find("does not dequantise") == std::string::npos || most > 1000000) {
            std::cerr << "ai_gguf_bounds_test: type " << type << ": " << why << ", and " << most << " bytes\n";
            ++failures;
        }
    }

    // And an ordinary one is still read.
    write_file({ 2, 3 });

    try {
        const ai::gguf g(PATH);
        const jlib::math::matrix<float> m = g.read("t");

        if(m.M != 2 || m.N != 3) {
            std::cerr << "ai_gguf_bounds_test: a 2x3 tensor came back " << m.M
                      << "x" << m.N << "\n";
            ++failures;
        }
    }
    catch(std::exception& e) {
        std::cerr << "ai_gguf_bounds_test: " << e.what() << "\n";
        ++failures;
    }

    std::remove(PATH);

    return failures ? 1 : 0;
}
