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

#ifndef JLIB_APPS_HARNESS_COLOURS_HH
#define JLIB_APPS_HARNESS_COLOURS_HH

/**
 * @file
 *
 * What each thing on juanaco's screen is drawn in (#531), as numbers and with no
 * terminal: screen.cc makes pairs of them.
 */

#include <array>
#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace jlib {
namespace apps {
namespace colours {

/** What has a colour. BYPASS has one as well and is not here: that is red,
 *  whatever somebody has chosen for the rest. */
enum class part {
    prompt, heading, code, tool, build, edit, note, question,
    asks, edits, automatic      ///< how much is asked about, a block each
};

const std::size_t PARTS = 11;

/** As `color-heading` and /colors have it: `heading`. */
const char* name_of(part p);

/** One of the 256, or -1 for the terminal's own. */
struct ink {
    int fg = -1, bg = -1;

    bool operator==(const ink& o) const { return fg == o.fg && bg == o.bg; }
};

typedef std::array<ink, PARTS> palette;

/** The set that there is when none is said (Joey, 2027-01-01). */
inline const char* const DEFAULT = "pro";

/** What has been chosen: a set, which there is twice, and what is otherwise. */
struct choice {
    std::string set = DEFAULT;
    bool light = false;                 ///< for a light background
    std::map<part, ink> own;            ///< whatever the set has

    bool operator==(const choice& o) const { return set == o.set && light == o.light && own == o.own; }
    bool operator!=(const choice& o) const { return !(*this == o); }
};

/** The names of the sets, and of all that has a colour. */
std::vector<std::string> sets();
std::vector<std::string> parts();

/**
 * `warm`, `light`, or `warm light`, in either order: what is not said is
 * `pro`, and `dark`.
 *
 * @return why it is none, or empty
 */
std::string choose(const std::string& text, choice& c);

/**
 * `heading` and `208`, `bright-red`, `default` for the terminal's own, or
 * `black on 208`; or `preset`, which is what the set has for it. One colour for
 * a mode is that of its block.
 *
 * @return why not, or empty
 */
std::string choose(const std::string& which, const std::string& text, choice& c);

/** As choose() reads it. */
std::string spell(const ink& i);
std::string spell(const choice& c);

/**
 * What to draw in, on a terminal that has so many colours. One that it does not
 * have is the nearest that it has, and can be read: a config is used in more
 * than one terminal.
 */
palette on(const choice& c, int colours);

/** Red, green and blue of one of the 256, as xterm has them. The first sixteen
 *  are a theme's to change. */
std::array<int, 3> rgb(int colour);

}
}
}

#endif // JLIB_APPS_HARNESS_COLOURS_HH
