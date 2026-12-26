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

#ifndef JLIB_TESTS_CONFINED_HH
#define JLIB_TESTS_CONFINED_HH

// Whether this runs in a sandbox (#520), as it does when it is juanaco that
// builds jlib. macOS confines nothing twice, and gives no GPU to what is
// confined, so what needs either cannot be tried there.
//
// To be asked only once something has not worked, and answered with a skip and
// a word of why: outside of a sandbox the same thing is a failure.

#include <sys/types.h>
#include <unistd.h>

#if defined(__APPLE__)
// In no header. Of a process, and with no operation named, it says whether the
// process is confined at all.
extern "C" int sandbox_check(pid_t pid, const char* operation, int type, ...);
#endif

namespace jlib {
namespace tests {

inline bool confined() {
#if defined(__APPLE__)
    return ::sandbox_check(::getpid(), nullptr, 0) == 1;
#else
    return false;
#endif
}

}
}

#endif // JLIB_TESTS_CONFINED_HH
