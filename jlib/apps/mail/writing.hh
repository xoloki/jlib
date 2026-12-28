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

#ifndef JLIB_APPS_MAIL_WRITING_HH
#define JLIB_APPS_MAIL_WRITING_HH

#include <jlib/apps/mail/message.hh>

#include <jlib/net/compose.hh>
#include <jlib/util/page.hh>

#include <ctime>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

namespace jlib {
namespace apps {
namespace mail {

/**
 * Writing a mail (#603): what is given to an editor, and what comes back.
 *
 * It is a text, with a few lines at the top as a mail has them, an empty one,
 * and then what somebody writes:
 *
 *     From: Joe <joe@example.com>
 *     To: Ann <ann@example.com>
 *     Cc:
 *     Subject: Re: Lunch
 *
 *     On 27 Dec 2026 at 10:14, Ann wrote:
 *     > At one?
 *
 * There may be a `Bcc:`, and an `Attach:` with the name of a file, more than
 * one of either.
 */

/** What an answer has to know of the mail that it answers. It is a stranger's, and was taken apart in a box. */
struct origin {
    std::vector<net::party> from;           ///< who it says it is from
    std::vector<net::party> reply_to;       ///< and where it wants an answer, if it says that
    std::vector<net::party> to, cc;
    std::string id, references;
    std::string subject;
    std::string text;                       ///< the plain text of it, whatever it came as
};

extern const char* const ORIGIN;
std::string origin_in_a_box(const std::string& asked);

origin origin_of(const std::string& raw, const elsewhere& box);

/** What is given to an editor, for a new one. */
std::string new_mail(const net::party& me);

/**
 * And for an answer: to who wrote it, or to everybody that it was for as well,
 * but for whoever answers. What it says is below, with a ">" before each line.
 * @param when it came
 */
std::string answer(const origin& to, const net::party& me, bool everybody, std::time_t when);

/** What somebody has written, and what is wrong with it if it cannot be sent. */
struct written_mail {
    net::draft mail;                        ///< without `answers` and `references`
    std::vector<net::party> bcc;

    /** For somebody to read, each a sentence; and then it is not to be sent. */
    std::vector<std::string> problems;

    /** All that it goes to, once each. */
    std::vector<std::string> recipients() const;
};

/**
 * Read it again. Nothing in it is an exception, since what is wrong is to be
 * shown to who wrote it, with all the rest.
 * @param file reads one that is to go with it, and throws if it cannot
 */
written_mail read_written(const std::string& text, const std::function<std::string(const std::string& name)>& file);

/**
 * What is about to be sent, to be looked at once more: every address that it
 * goes to, each on a line of its own, whatever name is with it.
 * @param asked where the mail that is answered came from, if an answer is to go somewhere else
 * @param before what came of it, if this has been tried
 */
util::page::content to_be_sent(const written_mail& w, const std::string& asked = "", const std::string& before = "");

}
}
}

#endif // JLIB_APPS_MAIL_WRITING_HH
