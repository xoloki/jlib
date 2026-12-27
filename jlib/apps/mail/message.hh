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

#ifndef JLIB_APPS_MAIL_MESSAGE_HH
#define JLIB_APPS_MAIL_MESSAGE_HH

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace jlib {
namespace apps {

/** What jmail and jicama are made of (#603). */
namespace mail {

/**
 * A mail, as something to be read.
 *
 * Whoever sent it wrote every byte of it, and anybody can send one. So there
 * are two halves here. What takes it apart, in_a_box(), is all the code that
 * looks at those bytes, and is run where it can only compute. What comes back
 * is a stranger's still, and read() and summaries() hold it to what is said
 * below, whatever became of the box.
 *
 * **Nothing is fetched**, since nothing here can. A picture that a mail has
 * somewhere else is a word in the text.
 */

/** Something that came with it, and is not shown. */
struct attachment {
    std::string name;           ///< as the mail has it, so not the name of a file yet
    std::string type;           ///< as the mail has it: "application/pdf"
    std::size_t size = 0;
};

/** Who, as far as the mail says. */
struct person {
    std::string address;        ///< or all that there was, if it is none
    std::string name;           ///< what they call themselves, which is anything at all
};

/** Every string is UTF-8, and only `text` has more than one line. */
struct message {
    person from;
    std::string to, cc, date, subject;

    std::string text;

    /** Where the links in `text` go: "[1]" is the first. */
    std::vector<std::string> links;

    std::vector<attachment> attachments;
};

/** What a list of them has of each. */
struct summary {
    person from;
    std::string subject;
};

struct options {
    /** How wide a mail that is HTML is made. One that is text is as it is. */
    std::size_t width = 80;

    /** The HTML of one that came as both. */
    bool html = false;
};

/** What it is done by: sys::box::run() with one of the names below. */
typedef std::function<std::string(const std::string& name, const std::string& input)> elsewhere;

/** The names of what is done in the box, for sys::box::serve(). */
extern const char* const MESSAGE;
extern const char* const SUMMARIES;

/**
 * How much memory a box is to have for some input, as sys::box::limits::memory.
 *
 * A mail is copied some times over while it is taken apart, and may be of 50 MB
 * at Gmail. There is an end to it all the same.
 */
std::size_t memory_for(std::size_t input);

/** The work itself, which is to be in a box. */
std::string message_in_a_box(const std::string& asked);
std::string summaries_in_a_box(const std::string& asked);

message read(const std::string& raw, const options& o, const elsewhere& box);

/**
 * A box for all of them, or one for each if that comes to nothing. So a mail
 * that is made to take all day spoils its own line, which says so, and not the
 * list that it is in.
 *
 * @param heads what each has before its text, or as much of that as there is
 */
std::vector<summary> summaries(const std::vector<std::string>& heads, const elsewhere& box);

/**
 * Text that a terminal shows and does not obey: UTF-8, and no control
 * characters, nor those that turn text around, by which "exe.gpj" is shown as
 * something that it is not.
 *
 * @param lines whether it may have newlines and tabs, which are spaces if not
 */
std::string clean(std::string_view s, bool lines = false);

}
}
}

#endif // JLIB_APPS_MAIL_MESSAGE_HH
