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

#ifndef JLIB_APPS_BROWSER_TYPING_HH
#define JLIB_APPS_BROWSER_TYPING_HH

#include <cstddef>
#include <string>

namespace jlib {
namespace apps {
namespace browser {

/**
 * What a key does to a line that is being typed, and to where in it the caret
 * is: jynx's and jicama's. Not Enter, nor Escape, nor what goes through what
 * was typed before, which are for whoever asked for the line.
 *
 * @param c as terminal::key() has it
 */
void edit(int c, std::string& s, std::size_t& at);

}
}
}

#endif // JLIB_APPS_BROWSER_TYPING_HH
