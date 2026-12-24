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

#ifndef JLIB_APPS_BROWSER_BROWSE_HH
#define JLIB_APPS_BROWSER_BROWSE_HH

#include <jlib/net/web.hh>

#include <memory>
#include <string>

namespace jlib {
namespace apps {
namespace browser {

/** What browse() is to begin with. */
struct start {
    std::string url;                        ///< or empty, to ask for one
    std::shared_ptr<net::web::page> page;   ///< if it is here already
};

/**
 * Read pages in the terminal until somebody has had enough.
 *
 * The keys are in the help, which `?` shows and browse.cc has. A page is
 * fetched on a thread of its own, so that Escape can stop waiting for one. It
 * does not stop the fetching, which there is no way to: what comes of it is
 * thrown away, and leaving does not wait for it either.
 *
 * @return an exit status, if it returns at all
 */
int browse(const start& from, const net::web::options& o, bool colour, bool mouse);

}
}
}

#endif // JLIB_APPS_BROWSER_BROWSE_HH
