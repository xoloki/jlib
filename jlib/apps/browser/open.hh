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

#ifndef JLIB_APPS_BROWSER_OPEN_HH
#define JLIB_APPS_BROWSER_OPEN_HH

#include <jlib/net/web.hh>

#include <string>

namespace jlib {
namespace apps {
namespace browser {

/**
 * What somebody typed, as a URL: a file if there is one of that name, and
 * otherwise a site, which is as often as not without its `https://`.
 */
std::string as_url(const std::string& typed);

/** The file that a `file:` URL is for, or empty if it is another kind. */
std::string file_of(const std::string& url);

/**
 * Read what is at a URL, a `file:` one as well.
 * @throws net::web::error
 */
net::web::page open(const std::string& url, const net::web::options& o);

/**
 * Fetch a picture that a page has. One that is a file of ours, only for a page
 * that is.
 * @throws net::web::error
 */
net::web::file picture(const std::string& url, const net::web::page& from, const net::web::options& o);

}
}
}

#endif // JLIB_APPS_BROWSER_OPEN_HH
