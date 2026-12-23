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

#ifndef JLIB_UTIL_ENCODING_HH
#define JLIB_UTIL_ENCODING_HH

#include <string>
#include <string_view>

namespace jlib {
namespace util {

/**
 * What bytes are written in, and making them UTF-8.
 *
 * Everything in jlib that reads text reads UTF-8, and says that converting to
 * it is the caller's. This is what a caller converts with.
 *
 * The names are the Encoding Standard's, and so is what they mean, which is
 * what browsers have done with them and not what they say: a page that claims
 * to be ISO-8859-1 or ASCII is read as Windows-1252, because it is.
 */
namespace encoding {

/**
 * The encoding that a label is a name for, `latin1` say, or "" if it is none.
 * It is the standard's own spelling that comes back: "windows-1252".
 */
std::string named(std::string_view label);

/**
 * What an HTML page says it is in: by its byte order mark, or a `<meta>` that
 * says so, found as 13.2.3.2 of the HTML standard finds one. "" for neither.
 *
 * jlib: the standard looks through 1024 bytes, and if there is a `<meta>`
 * further on it begins the page again when it gets there. This looks through
 * all of it to begin with, having all of it.
 */
std::string declared(std::string_view html);

/**
 * What an HTML page is in: by its byte order mark, or `label`, which is what
 * it was sent as, or what it says itself. And if none of them says, UTF-8 if
 * that is what it is, and Windows-1252 if not.
 */
std::string of_page(std::string_view html, std::string_view label = "");

/**
 * Text as UTF-8, without its byte order mark.
 *
 * What is not in the encoding comes out as U+FFFD. It does not throw: if this
 * machine has no way to read the encoding at all, that is all of it but the
 * ASCII.
 *
 * @param name from named() or of_page()
 */
std::string to_utf8(std::string_view bytes, const std::string& name);

}
}
}

#endif // JLIB_UTIL_ENCODING_HH
