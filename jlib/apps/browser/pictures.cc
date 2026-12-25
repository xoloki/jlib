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

#include <jlib/apps/browser/pictures.hh>

#include <algorithm>
#include <cstdint>

namespace jlib {
namespace apps {
namespace browser {

namespace image = util::image;

namespace {

/** More than util::image has for anybody, this having a box round it: cameras make 102 million. */
const std::size_t MOST_PIXELS = 120000000;

/** Of a message about why there is no picture. */
const std::size_t LONGEST = 200;

std::string number(std::size_t n) {
    std::string s;
    for(int i = 24; i >= 0; i -= 8) s += char(n >> i & 255);
    return s;
}

std::size_t number(std::string_view s) {
    std::size_t n = 0;
    for(const char c : s.substr(0, 4)) n = n << 8 | (unsigned char)c;
    return n;
}

}

std::string decoded(std::string_view asked) {
    try {
        if(asked.size() < 8) throw image::error("nothing was asked for");

        const std::size_t width = number(asked), height = number(asked.substr(4));

        image::picture p = image::decode(asked.substr(8), MOST_PIXELS);

        // All of it in both ways, whichever is the tighter.
        std::size_t w = std::min(p.width, width), h = std::max<std::size_t>(1, p.height * w / p.width);

        if(h > height) {
            h = height;
            w = std::max<std::size_t>(1, p.width * h / p.height);
        }

        p = image::smaller(p, w, h);

        return "P" + number(p.width) + number(p.height) + std::string(p.rgba.begin(), p.rgba.end());
    }
    catch(std::exception& e) {
        return "E" + std::string(e.what());
    }
}

image::picture decode(std::string_view bytes, std::size_t width, std::size_t height, const elsewhere& run, sys::cutoff* cut) {
    const std::string said = run(number(width) + number(height) + std::string(bytes), cut);

    if(said.size() > 1 && said[0] == 'E') {
        // It is for somebody to read, on a terminal.
        std::string why;
        for(const char c : said.substr(1, LONGEST)) if(c >= ' ' && c < 0x7F) why += c;

        const std::string layer = "image error: ";
        throw image::error(why.compare(0, layer.size(), layer) == 0 ? why.substr(layer.size()) : why);
    }

    image::picture p;

    if(said.size() >= 9 && said[0] == 'P') {
        p.width = number(std::string_view(said).substr(1));
        p.height = number(std::string_view(said).substr(5));
    }

    if(!p.width || !p.height || p.width > width || p.height > height || said.size() != 9 + p.width * p.height * 4)
        throw image::error("what decoded it did not say what was asked");

    p.rgba.assign(said.begin() + 9, said.end());

    return p;
}

}
}
}
