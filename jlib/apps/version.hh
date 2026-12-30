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

#ifndef JLIB_APPS_VERSION_HH
#define JLIB_APPS_VERSION_HH

#include <ostream>
#include <string>

namespace jlib {
namespace apps {

/**
 * What a program says to --version: `jynx (jlib) 2.0.0`.
 *
 * The number is from Makefile.am and not from config.h, whose VERSION is a
 * macro and would replace the constant of that name in ai/anthropic.hh.
 */
inline void print_version(std::ostream& to, const std::string& program) {
    to << program << " (jlib) " << JLIB_APPS_VERSION << "\n";
}

}
}

#endif
