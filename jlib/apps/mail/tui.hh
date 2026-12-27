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

#ifndef JLIB_APPS_MAIL_TUI_HH
#define JLIB_APPS_MAIL_TUI_HH

#include <jlib/apps/browser/pictures.hh>
#include <jlib/util/URL.hh>

#include <string>

namespace jlib {
namespace apps {
namespace mail {

struct start {
    std::string name;           ///< whose mail it is, as they say it
    util::URL where;
    std::string password;

    /** To open a link with, given a URL after its name: jynx. */
    std::string browser;
};

/**
 * Somebody's mail in the terminal, until they have had enough. The keys are in
 * the help, which `?` shows and tui.cc has.
 *
 * What is waited for, a server or a box, is on a thread of its own, so that
 * Escape can end it.
 *
 * @return an exit status, if it returns at all
 */
int go(const start& from, bool colour, bool mouse);

}
}
}

#endif // JLIB_APPS_MAIL_TUI_HH
