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

#include <jlib/apps/mail/message.hh>
#include <jlib/apps/mail/password.hh>

#include <termios.h>
#include <unistd.h>

#include <iostream>
#include <stdexcept>

namespace jlib {
namespace apps {
namespace mail {

std::string password(const std::string& whose) {
    std::string s;
    struct termios was;

    if(::isatty(STDIN_FILENO) && ::tcgetattr(STDIN_FILENO, &was) == 0) {
        std::cerr << "password for " << clean(whose) << ": " << std::flush;

        struct termios quiet = was;
        quiet.c_lflag &= ~tcflag_t(ECHO);
        ::tcsetattr(STDIN_FILENO, TCSAFLUSH, &quiet);
        std::getline(std::cin, s);
        ::tcsetattr(STDIN_FILENO, TCSAFLUSH, &was);

        std::cerr << "\n";
    }
    else std::getline(std::cin, s);

    if(!s.empty() && s.back() == '\r') s.pop_back();
    if(s.empty()) throw std::runtime_error("there is no password");

    return s;
}

}
}
}
