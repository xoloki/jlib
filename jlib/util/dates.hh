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

#ifndef JLIB_UTIL_DATES_HH
#define JLIB_UTIL_DATES_HH

#include <chrono>
#include <ctime>
#include <optional>
#include <string>
#include <string_view>

namespace jlib {
namespace util {

/**
 * The dates of the protocols, over std::chrono, which has a calendar since
 * C++20 and does the arithmetic here.
 *
 * jlib: std::chrono could write and read these too. But Apple's library has no
 * parse() and no time zones, and takes 0.8 us to format one, six times what
 * this does. A server writes one for every request.
 *
 * Nothing here goes by the language that is set. strftime() does, and a mail or
 * a log with the months of another language in it can be read by nobody.
 */
namespace dates {

typedef std::chrono::sys_seconds instant;

inline instant at(std::time_t t) { return instant(std::chrono::seconds(t)); }
inline std::time_t time_t_of(instant t) { return std::time_t(t.time_since_epoch().count()); }

/** What a calendar and a clock on a wall say. */
struct civil {
    int year = 1970;
    unsigned month = 1;         ///< from 1, and not from 0 as in a std::tm
    unsigned day = 1;
    int hour = 0, minute = 0, second = 0;
    unsigned weekday = 4;       ///< from 0, a Sunday. Nothing that reads one looks at it
    int offset = 0;             ///< in minutes, more to the east, that these are ahead of UTC
};

/** One before the year 0 is its beginning, and one after 9999 its end. */
civil utc(instant t);

/** Where this machine is. */
civil local(instant t);

/** Nothing if there is no such day or no such time: the 31st of February, or 24:00. A second may be the 60th. */
std::optional<instant> when(const civil& c);

const char* month_name(unsigned month);         ///< "Jan" for 1
const char* day_name(unsigned weekday);         ///< "Sun" for 0

/** By its first three letters, whatever case they are: 1 for "Jan" and "january", 0 for none. */
unsigned month_of(std::string_view name);

/** RFC 9110, 5.6.7: "Sun, 06 Nov 1994 08:49:37 GMT". */
std::string http(instant t);

/** RFC 5322, 3.3, with this machine's offset: "Sun, 6 Nov 1994 09:49:37 +0100". */
std::string mail(instant t);

/**
 * One of HTTP, in any of its three forms.
 *
 * @param now for a year of two digits, which is the last one that ended so if
 *            it would be more than 50 years ahead
 */
std::optional<instant> from_http(std::string_view s, instant now = at(std::time(nullptr)));

/**
 * One of a mail, however old the way it is written, RFC 5322, 3.3 and 4.3.
 *
 * The 31st of April is taken for the 1st of May, and so on: a mail with a wrong
 * date is a mail all the same, and somebody looks for it near there.
 */
std::optional<instant> from_mail(std::string_view s);

/** One of a cookie, RFC 6265, 5.1.1, which is whatever looks like the parts of one, in any order. */
std::optional<instant> from_cookie(std::string_view s);

/** IMAP's INTERNALDATE, RFC 3501: " 6-Nov-1994 08:49:37 +0100", as it is on the clock there. */
std::optional<civil> from_imap(std::string_view s);

}
}
}

#endif // JLIB_UTIL_DATES_HH
