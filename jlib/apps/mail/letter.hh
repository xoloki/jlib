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

#ifndef JLIB_APPS_MAIL_LETTER_HH
#define JLIB_APPS_MAIL_LETTER_HH

#include <jlib/apps/mail/message.hh>
#include <jlib/apps/mail/sender.hh>

#include <jlib/util/image.hh>
#include <jlib/util/page.hh>

#include <cstddef>
#include <string>
#include <vector>

namespace jlib {
namespace apps {
namespace mail {

/**
 * A mail as a page, for somebody to go about in (#603). read() makes a text of
 * one, for a file or a script.
 *
 * It is taken apart in a box too. What comes out is a page that is as little
 * to be trusted as a page of the web is, and has the same done to it: whatever
 * became of the box, there are no control characters in it, no link or picture
 * that is not there, and nothing that is in itself.
 */
struct letter {
    /** Who, when, what about, and what came with it. Its text is in the page. */
    message about;

    /** Whether it is from the domain that it says, and what to say of that if there is something. */
    sender origin;
    std::string warning;                ///< in a few words, or none if there is no need

    /**
     * What is above it, all it says, and what came with it. What it quotes, if
     * that is long, is a region of its own, for browser::reader to fold.
     */
    util::page::content page;

    /**
     * Which of about.attachments each picture of the page is, or -1 for one
     * that is not here but somewhere on the web.
     */
    std::vector<int> pictures;

    /**
     * And which each link is, or -1 for one that goes somewhere, which are all
     * that the mail has: those that are not were made here, at its end.
     */
    std::vector<int> files;
};

/** The names of what is done in the box. */
extern const char* const LETTER;
extern const char* const PICTURE;
extern const char* const ATTACHMENT;

std::string letter_in_a_box(const std::string& asked);
std::string picture_in_a_box(const std::string& asked);
std::string attachment_in_a_box(const std::string& asked);

/**
 * @param html as options::html, and the width is whoever shows it's
 * @param by   whose word is taken for where it is from
 */
letter open(const std::string& raw, bool html, const elsewhere& box, const checker& by = checker());

/**
 * One that came with a mail, no larger than so many pixels each way. It goes
 * into the box as part of the mail, and comes out as pixels.
 * @param which in message::attachments
 * @throws util::image::error if there is none to be had of it
 */
util::image::picture picture(const std::string& raw, bool html, int which, std::size_t width, std::size_t height, const elsewhere& box);

/** The bytes of one that came with a mail, whatever they are. */
std::string attached(const std::string& raw, bool html, int which, const elsewhere& box);

/** Text that is not HTML, as part of a page: its quotations and its links. */
util::page::content written(const std::string& text, bool flowed = false);

}
}
}

#endif // JLIB_APPS_MAIL_LETTER_HH
