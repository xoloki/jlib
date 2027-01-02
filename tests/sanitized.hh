/* -*- mode: C++ c-basic-offset: 4 -*-
 *
 * Copyright (c) 2027 Joey Yandle <xoloki@gmail.com>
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
#ifndef JLIB_TESTS_SANITIZED_HH
#define JLIB_TESTS_SANITIZED_HH

// Whether this is with AddressSanitizer, for the few tests of what it changes:
// how much stack there is, and what a process may have. GCC says so by a macro
// and clang by a feature.

#if defined(__SANITIZE_ADDRESS__)
#define JLIB_TESTS_SANITIZED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define JLIB_TESTS_SANITIZED 1
#endif
#endif

#ifndef JLIB_TESTS_SANITIZED
#define JLIB_TESTS_SANITIZED 0
#endif

#endif
