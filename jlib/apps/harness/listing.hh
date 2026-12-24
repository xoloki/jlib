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

#ifndef JLIB_APPS_HARNESS_LISTING_HH
#define JLIB_APPS_HARNESS_LISTING_HH

/**
 * @file listing.hh
 *
 * The files of a project, in as much detail as there is room for (#544).
 */

#include <cstddef>
#include <string>
#include <vector>

namespace jlib {
namespace apps {
namespace listing {

/**
 * `files`, one to a line, in no more than about `most` bytes.
 *
 * **What does not fit is closed and not cut off.** A list that stops part of
 * the way down says nothing about the rest, and what is first in the alphabet
 * is not what matters most. So a directory may be one line, `tests/ (339
 * files)`, and the smallest are opened first for as long as there is room:
 * small ones say what a project is made of, and a big one is more of the same.
 *
 * @param files paths from the root, each once, in any order
 * @param base  the directory they are all in, with its `/`, or empty
 */
std::string outline(std::vector<std::string> files, const std::string& base, std::size_t most);

/**
 * Every file under `root` but for what is in a `.git`, from there: for where
 * git is not there to say. A symlink is listed and not followed.
 *
 * @param most stop at this many; there is more if there are as many
 */
std::vector<std::string> walk(const std::string& root, std::size_t most);

}
}
}

#endif // JLIB_APPS_HARNESS_LISTING_HH
