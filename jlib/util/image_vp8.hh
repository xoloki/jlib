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

#ifndef JLIB_UTIL_IMAGE_VP8_HH
#define JLIB_UTIL_IMAGE_VP8_HH

#include <jlib/util/image.hh>

namespace jlib {
namespace util {
namespace image {

/**
 * One key frame of VP8, which is what is in a lossy WebP. For image_webp.cc,
 * and not installed.
 *
 * @param rows how many rows there were before it ended, which is all of them
 *        if it did not. The others are nothing at all.
 */
picture vp8(std::string_view bytes, std::size_t most_pixels, std::size_t& rows);

}
}
}

#endif // JLIB_UTIL_IMAGE_VP8_HH
