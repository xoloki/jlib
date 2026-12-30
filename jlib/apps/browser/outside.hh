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

#ifndef JLIB_APPS_BROWSER_OUTSIDE_HH
#define JLIB_APPS_BROWSER_OUTSIDE_HH

#include <memory>
#include <mutex>
#include <string>

namespace jlib {
namespace apps {
namespace browser {

/** What came of handing a page to somebody else, which is not waited for. */
struct handed {
    std::mutex lock;
    bool done = false;
    std::string wrong;          ///< why not, or empty if it was taken
};

/**
 * Open a page in the browser that this machine opens pages in: by `open` on
 * macOS, and by `xdg-open` elsewhere.
 *
 * Only http and https. What either does with anything else is up to what it is:
 * a file may be a program, and would be started.
 *
 * No shell sees the URL, and what is started has nothing of this terminal, so it
 * cannot write on the screen. It may go on for longer than whoever asked.
 *
 * @throws std::runtime_error if it is not such a page, or nothing can be started
 */
std::shared_ptr<handed> open_outside(const std::string& url);

}
}
}

#endif // JLIB_APPS_BROWSER_OUTSIDE_HH
