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

#ifndef JLIB_APPS_NEURAL_INPUT_HH
#define JLIB_APPS_NEURAL_INPUT_HH

#include <jlib/math/matrix.hh>
#include <jlib/util/image.hh>

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace jlib {
namespace apps {

/**
 * A picture as the input of a network that takes r rows of c: a column, row
 * after row, from 0.01 for white to 1 for black.
 *
 * It is put in the middle of white, as little of it as makes both sides the
 * same multiple of the network's, and that is scaled down. So nothing is
 * stretched, and one that is smaller than the network is not made larger. What
 * is not to be seen of it is white too.
 *
 * A network has to be read with what it was trained with. Until #633 this was
 * ImageMagick's, and the two are as good for one another at a square size. At
 * any other, a picture larger than the network came out of that in the wrong
 * shape, so one that was trained on those has to be trained again.
 *
 * @throws util::image::error if there is no size, or far too much white is needed
 */
inline math::matrix<float> neural_input(const util::image::picture& p, std::size_t r, std::size_t c) {
    if(!r || !c || !p.width || !p.height)
        throw util::image::error("a picture or a network of no size");

    const std::size_t times = std::max((p.height + r - 1) / r, (p.width + c - 1) / c);

    if(times * r > 4 * util::image::MOST_PIXELS / (times * c))
        throw util::image::error("too long and thin");

    util::image::picture white;

    white.width = times * c;
    white.height = times * r;
    white.rgba.assign(white.width * white.height * 4, 255);

    const std::size_t left = (white.width - p.width) / 2, top = (white.height - p.height) / 2;

    for(std::size_t y = 0; y < p.height; y++) {
        const std::uint8_t* from = &p.rgba[y * p.width * 4];
        std::uint8_t* to = &white.rgba[((top + y) * white.width + left) * 4];

        for(std::size_t x = 0; x < p.width; x++, from += 4, to += 4)
            for(std::size_t k = 0; k < 3; k++)
                to[k] = std::uint8_t((from[k] * from[3] + 255 * (255 - from[3]) + 127) / 255);
    }

    const util::image::picture small = util::image::smaller(white, c, r);
    math::matrix<float> input(r * c, 1);

    // The weights of Rec. 709, and no gamma.
    for(std::size_t i = 0; i < r * c; i++) {
        const std::uint8_t* const at = &small.rgba[i * 4];
        const double light = (0.212656 * at[0] + 0.715158 * at[1] + 0.072186 * at[2]) / 255;

        input(i, 0) = (1 - light) * 0.99 + 0.01;
    }

    return input;
}

}
}

#endif // JLIB_APPS_NEURAL_INPUT_HH
