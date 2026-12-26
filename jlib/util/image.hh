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

#ifndef JLIB_UTIL_IMAGE_HH
#define JLIB_UTIL_IMAGE_HH

#include <cstddef>
#include <cstdint>
#include <exception>
#include <string>
#include <string_view>
#include <vector>

namespace jlib {
namespace util {

/**
 * Pictures: PNG, JPEG and WebP, and no others (#398, #560).
 *
 * They are for pictures out of pages, and so for what a stranger has made, and
 * the three are what most of those are in. A decoder is an old way into a
 * program. What is here is small enough to be read from end to end, is held to
 * what libpng, libjpeg and libwebp say, and is fuzzed; and whoever has a picture that
 * they do not trust still does well to decode it in a process that can do
 * nothing else.
 *
 * ## What it leaves out
 *
 * Colour management: what a file says of gamma, or of what its colours mean, is
 * stepped over, and so is which way up a camera was. Animation, of which there
 * is the first picture. JPEG's rarer kinds, arithmetic coding and twelve bits
 * among them, which are errors and say so.
 */
namespace image {

class error : public std::exception {
public:
    error(const std::string& msg = "") { m_msg = "image error: " + msg; }
    virtual ~error() {}
    virtual const char* what() const noexcept { return m_msg.c_str(); }
protected:
    std::string m_msg;
};

/** Rows from the top, and in each from the left: red, green, blue, and how much of it there is. */
struct picture {
    std::size_t width = 0;
    std::size_t height = 0;
    std::vector<std::uint8_t> rgba;
};

/** As many as in a large photograph. A picture says how large it is in a few bytes. */
const std::size_t MOST_PIXELS = 25000000;

/**
 * What a file is, by how it begins: "png", "jpeg", "webp", or one that there is
 * no decoder for here, "gif", "avif", "svg". Empty for none of them.
 */
std::string kind(std::string_view bytes);

/** Decode a PNG, a JPEG or a WebP. @throws error */
picture decode(std::string_view bytes, std::size_t most_pixels = MOST_PIXELS);

picture png(std::string_view bytes, std::size_t most_pixels = MOST_PIXELS);

/**
 * One that ends too soon has what there is of it, as a browser would show it,
 * if that is anything.
 */
picture jpeg(std::string_view bytes, std::size_t most_pixels = MOST_PIXELS);

/**
 * Lossy or lossless, and what libwebp says to the bit. One that ends too soon
 * has the rows that there are of it, and the rest is not to be seen.
 */
picture webp(std::string_view bytes, std::size_t most_pixels = MOST_PIXELS);

/**
 * Made to be so large, no larger than it was, each pixel out of all that it is
 * in place of.
 */
picture smaller(const picture& p, std::size_t width, std::size_t height);

}
}
}

#endif // JLIB_UTIL_IMAGE_HH
