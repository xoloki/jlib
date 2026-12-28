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

#ifndef JLIB_NET_COMPOSE_HH
#define JLIB_NET_COMPOSE_HH

#include <ctime>
#include <stdexcept>
#include <string>
#include <vector>

namespace jlib {
namespace net {

/**
 * Making a mail, out of what somebody has written: RFC 5322 and MIME. What
 * comes out is for smtp::send().
 *
 *     draft d;
 *     d.from = { "Joe", "joe@example.com" };
 *     d.to = { { "", "ann@example.com" } };
 *     d.subject = "Lunch";
 *     d.text = "At one?\n";
 *
 *     const std::string mail = compose(d);
 *
 * It is ASCII, whatever is in it, in lines that any server takes. Every string
 * in here is UTF-8, and is not encoded.
 *
 * It says no more of whoever writes it than they do: no program, no name of a
 * machine. But there is a date with their time zone, as there is in any mail.
 */
struct party {
    std::string name;           ///< or empty
    std::string address;
};

struct draft {
    party from;
    std::vector<party> to, cc;

    std::string subject;
    std::string text;           ///< its lines are its own, and are not folded

    /** For one that answers another: the Message-ID of that, and its References. As they came: what is none is left out. */
    std::string answers;
    std::string references;

    struct file {
        std::string name;       ///< without a path
        std::string type;       ///< "image/png", or empty if it is not known
        std::string bytes;
    };

    std::vector<file> files;

    std::time_t date = 0;       ///< or now
};

class compose_error : public std::runtime_error {
public:
    explicit compose_error(const std::string& msg) : std::runtime_error(msg) {}
};

/**
 * All of a mail, with "\n" at the end of each line.
 * @throws compose_error if there is something in it that no mail can have
 */
std::string compose(const draft& d);

/** Every address that it is for, for smtp::send(). */
std::vector<std::string> recipients(const draft& d);

}
}

#endif // JLIB_NET_COMPOSE_HH
