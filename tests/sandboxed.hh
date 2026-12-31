/* -*- mode: C++ c-basic-offset: 4  -*-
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

#ifndef JLIB_TESTS_SANDBOXED_HH
#define JLIB_TESTS_SANDBOXED_HH

// What there is of a sandbox here (#520), asked of the system and not of the
// code that is tested: sandbox-exec on macOS, and bwrap on Linux.

#include <cstdlib>
#include <string>
#include <vector>

namespace jlib {
namespace tests {

#if defined(__APPLE__)

/** One that lets everything through, and is one all the same: neither system
 *  makes another inside of it. To go in front of a program. */
inline std::vector<std::string> in_a_sandbox() {
    // One that denies nothing does not count as one.
    return { "/usr/bin/sandbox-exec", "-p", "(version 1)(allow default)(deny file-read* (literal \"/none\"))" };
}

/** What only one that is in none can do, for a shell; it has no `"` in it. */
const char* const IS_FREE = "/usr/bin/sandbox-exec -p '(version 1)(allow default)' /bin/echo is-free";

/** What is said of a file that is closed, and of one that may not be written. */
const char* const CLOSED = "Operation not permitted", * const NOT_WRITTEN = "Operation not permitted";

/** Whether /undo has snapshots to go back to. */
const bool SNAPSHOTS = true;

#else

inline std::vector<std::string> in_a_sandbox() {
    return { "/usr/bin/bwrap", "--unshare-user", "--disable-userns", "--dev-bind", "/", "/", "--proc", "/proc" };
}

const char* const IS_FREE = "/usr/bin/bwrap --unshare-user --ro-bind / / /bin/echo is-free";
const char* const CLOSED = "Permission denied", * const NOT_WRITTEN = "Read-only file system";
const bool SNAPSHOTS = false;

#endif

inline bool can_sandbox() {
#if defined(__APPLE__)
    return std::system((std::string(IS_FREE) + " > /dev/null 2>&1").c_str()) == 0;
#else
    return std::system("/usr/bin/bwrap --unshare-user --unshare-pid --unshare-net --disable-userns --ro-bind / / --dev /dev --proc /proc "
                       "/bin/true > /dev/null 2>&1") == 0;
#endif
}

}
}

#endif // JLIB_TESTS_SANDBOXED_HH
