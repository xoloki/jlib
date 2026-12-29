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

#include <jlib/sys/password.hh>

#include <iostream>

#include <termios.h>
#include <unistd.h>

namespace jlib {
namespace sys {

namespace {

/** A terminal that does not show what is typed, for as long as this is there. */
class quiet {
public:
    quiet() {
        if(::tcgetattr(STDIN_FILENO, &m_was) != 0) return;

        struct termios t = m_was;
        t.c_lflag &= ~tcflag_t(ECHO);
        m_is = ::tcsetattr(STDIN_FILENO, TCSAFLUSH, &t) == 0;
    }

    ~quiet() { if(m_is) ::tcsetattr(STDIN_FILENO, TCSAFLUSH, &m_was); }

    quiet(const quiet&) = delete;
    quiet& operator=(const quiet&) = delete;

private:
    struct termios m_was;
    bool m_is = false;
};

}

std::string password(const std::string& prompt) {
    std::string s;

    if(!::isatty(STDIN_FILENO)) {
        std::getline(std::cin, s);
        return s;
    }

    {
        // Before it is asked for, and not after: what is typed at once would be
        // shown, and then thrown away by the flush.
        const quiet q;

        std::cerr << prompt << std::flush;
        std::getline(std::cin, s);
    }

    std::cerr << "\n";

    return s;
}

}
}
