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

#ifndef JLIB_APPS_MAIL_PANES_HH
#define JLIB_APPS_MAIL_PANES_HH

#include <jlib/apps/browser/screen.hh>
#include <jlib/apps/mail/listing.hh>

#include <string>

namespace jlib {
namespace apps {
namespace mail {

/** What jicama draws: jynx's pages for a mail, and lists. curses is included by panes.cc alone. */
class panes : public browser::screen {
public:
    using browser::screen::screen;

    /** @param nothing what to say if there is nothing in it */
    void draw_list(const listing& l, const view& v, const std::string& nothing);

    /** Which of the rows shown is at a row of the screen, or -1. */
    int row_at(int row) const { return row >= 2 && row < 2 + int(page_rows()) ? row - 2 : -1; }

private:
    /** Some of a row in so many columns, what is left of them being spaces. */
    void cell(int row, int column, std::size_t columns, const std::string& s) const;
};

}
}
}

#endif // JLIB_APPS_MAIL_PANES_HH
