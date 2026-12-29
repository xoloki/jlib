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

#ifndef JLIB_APPS_MAIL_SENDER_HH
#define JLIB_APPS_MAIL_SENDER_HH

#include <string>
#include <vector>

namespace jlib {
namespace util { class Headers; }

namespace apps {
namespace mail {

/**
 * Whether a mail is from the domain that it says.
 *
 * Anybody can write any address in a From. The server that a mail came to has
 * looked into it, and writes down what it found (net::authentication). That is
 * read here, and nothing is looked into again: it would have to ask the domain
 * in the mail for its keys, which tells whoever has that domain that the mail
 * was opened, and when, and from where.
 *
 * **What it is good for is the domain**, and no more. A mail that is from
 * `your-bank.example` is not from your bank for that.
 */

/** Whose word is taken for it. */
struct checker {
    std::string name;                   ///< for somebody to read: "Gmail"

    /** What it calls itself in the headers that it writes. None, and nothing is said of any mail. */
    std::vector<std::string> ids;

    /** Whether it writes one on all that comes from outside, so that there being none is something to say. */
    bool always = false;

    std::string own;                    ///< the address of whose mail it is, whose own is not from outside
};

/** What came of it, the worst at the end. */
enum class origin_is {
    unsaid,                             ///< there is nobody to ask, or nothing to ask about
    confirmed,
    unconfirmed,                        ///< it was not found to be, and not found not to be
    unchecked,                          ///< the server says nothing of it
    denied,                             ///< it does not come from there
    another                             ///< what was looked at is another domain than the one that the mail shows
};

/** Whether a mail is from the domain that it says, and who sent it if not. */
struct sender {
    origin_is is = origin_is::unsaid;

    /**
     * Who did send it, as far as the server found that: "mail.example.com", the
     * shortest that there is. Empty if it found nobody, or if that is who the
     * mail says.
     */
    std::string by;
};

/** Whether it is one, and can be shown as one: "mail.example.com", in lower case, and in ASCII. */
bool is_domain(const std::string& s);

/**
 * What the server says of one.
 *
 * Of each name the first header there is counts: a server writes its own above
 * all that came. Of what is in it, what is against the mail counts for more,
 * since a sender has some say in what is in there, and gains nothing by that.
 */
sender looked_into(const util::Headers& h, const checker& by);

/** "example.com", of an address, in lower case, or "" if it has none. */
std::string domain_of(const std::string& address);

}
}
}

#endif // JLIB_APPS_MAIL_SENDER_HH
