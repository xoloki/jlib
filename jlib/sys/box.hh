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

#ifndef JLIB_SYS_BOX_HH
#define JLIB_SYS_BOX_HH

#include <jlib/sys/cutoff.hh>
#include <jlib/sys/sys.hh>

#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <string>

namespace jlib {
namespace sys {

/**
 * Work on what a stranger sent, in a process that can only compute (#558).
 *
 * A decoder of pictures is a great deal of arithmetic on numbers that whoever
 * made the file chose, and the usual way into a program that reads them. So it
 * is done in a process of its own, which is given bytes and gives back bytes,
 * and can do nothing else: no file, no network, no other program, no terminal.
 * Whoever takes it over has a process with nothing in it and no way out.
 *
 *     static std::string shrink(const std::string& picture);
 *
 *     int main(int argc, char** argv) {
 *         sys::box::serve(argc, argv, { { "shrink", shrink } });
 *         ...
 *         const std::string small = sys::box::run("shrink", picture);
 *
 * The process is this same program started again, there being nothing then to
 * install and nothing to find, and serve() is where it goes another way. So
 * **serve() is the first line of main**: what comes before it is done in every
 * box as well, and not confined.
 *
 * **What comes back is still a stranger's.** It is no longer than was asked
 * for, and that is all that is known of it: a length in it is to be checked and
 * not trusted, as it would be in the file.
 *
 * The work has one thread. On Linux it can start no other.
 *
 * In a build with AddressSanitizer it is a process of its own and no more, as the
 * sanitizer could not work with less. That is for finding mistakes, and no build
 * to give to anybody.
 */
namespace box {

/** What is done in there: bytes in, and bytes out. What it throws, run() does. */
using work = std::function<std::string(const std::string&)>;

/** How much of anything it may have. */
struct limits {
    /** Memory beyond what the program has when it starts, the input included. */
    std::size_t memory = std::size_t(256) << 20;

    /** The most that may come back. */
    std::size_t output = std::size_t(64) << 20;

    /** By the clock, and starting the program is in it. */
    std::chrono::milliseconds time = std::chrono::seconds(5);
};

/** It did not work out: it failed, crashed, took too long or was stopped. */
class error : public sys_exception {
public:
    explicit error(const std::string& msg) : sys_exception(msg) {}
};

/**
 * There is no box to be had here, so nothing was done.
 *
 * It is not done outside of one instead, which is for nobody but the caller to
 * decide.
 */
class unavailable : public error {
public:
    explicit unavailable(const std::string& msg) : error(msg) {}
};

/**
 * In a process that run() started, do the work and end. In any other, return.
 *
 * @param works what there is to be done, by the names that run() is given
 */
void serve(int argc, char** argv, const std::map<std::string, work>& works);

/**
 * Do one piece of work in a box, and wait for it.
 *
 * Any thread may call it, and several at once: each has a process of its own.
 *
 * @param cut for another thread to end it with, as it would a fetch
 * @throws unavailable if there is no box here, or serve() was not called
 * @throws error if there was one and no answer came out of it
 */
std::string run(const std::string& name, const std::string& input,
                const limits& most = limits(), cutoff* cut = nullptr);

}

}
}

#endif // JLIB_SYS_BOX_HH
