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

#ifndef JLIB_SYS_PASSWORD_HH
#define JLIB_SYS_PASSWORD_HH

#include <string>

namespace jlib {
namespace sys {

/**
 * A line of standard input that nobody should see.
 *
 * From a terminal it is asked for, on standard error, and not shown as it is
 * typed. From anything else it is only read, and nothing is asked, so that it
 * can come out of a pipe.
 *
 * @return without the end of the line, and empty if there was none
 */
std::string password(const std::string& prompt);

}
}

#endif // JLIB_SYS_PASSWORD_HH
