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

#ifndef JLIB_APPS_BROWSER_PICTURES_HH
#define JLIB_APPS_BROWSER_PICTURES_HH

#include <jlib/sys/cutoff.hh>
#include <jlib/util/image.hh>

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>

namespace jlib {
namespace apps {
namespace browser {

/**
 * Decoding a picture somewhere else (#398).
 *
 * A picture is a stranger's, and is decoded in a process that can do nothing
 * but that. What goes to it is how large the picture is to be and then its
 * bytes, and what comes back is how large it is and then its pixels, or why
 * there are none. What comes back is as little to be trusted as what went, if
 * the picture has got the better of that process, and is looked at as such.
 */

/**
 * Runs decoded() somewhere else, given what to give it, and gives back what it
 * said. The cutoff is to end it with, or null.
 */
typedef std::function<std::string(const std::string&, sys::cutoff*)> elsewhere;

/** The other side of it: decode what is asked for, and say what came of it. */
std::string decoded(std::string_view asked);

/**
 * Have a picture decoded, no larger than so many pixels each way.
 * @throws util::image::error if there is none to be had of it
 */
util::image::picture decode(std::string_view bytes, std::size_t width, std::size_t height, const elsewhere& run,
                            sys::cutoff* cut = nullptr);

}
}
}

#endif // JLIB_APPS_BROWSER_PICTURES_HH
