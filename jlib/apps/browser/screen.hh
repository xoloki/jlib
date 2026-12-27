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

#ifndef JLIB_APPS_BROWSER_SCREEN_HH
#define JLIB_APPS_BROWSER_SCREEN_HH

#include <jlib/apps/browser/reader.hh>
#include <jlib/apps/harness/terminal.hh>

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace jlib {
namespace apps {
namespace browser {

/**
 * What jynx draws: the title, the page, its contents beside it if they are
 * wanted, and a line at the bottom. curses is included by screen.cc alone.
 */
class screen : public terminal {
public:
    screen(bool colour, bool mouse);

    /** What is on the screen besides the page. */
    struct view {
        std::string title;

        /** On the bottom line, on the left and on the right. */
        std::string says;
        std::string at;
        bool warns = false;

        /** Something is being typed there: what for, what, and where. */
        bool typing = false;
        std::string asks;
        std::string typed;
        std::size_t caret = 0;
        bool secret = false;        ///< a password: how much of it, and not what

        bool contents = false;      ///< whether they are open
        bool in_contents = false;   ///< whether the keys are for them
        std::size_t heading = 0;    ///< which of them is chosen
    };

    /** Ask the terminal how big it is now. */
    void layout();

    /** How much room there is for a page, with the contents open or not. */
    std::size_t page_columns(bool contents) const;
    std::size_t page_rows() const;

    /** And for a line that is not folded, which may use what is left. */
    std::size_t page_room(bool contents) const;

    /** Whether there is room for both. If not, the contents are all there is. */
    bool beside() const { return m_cols >= 80; }

    void draw(const reader& r, const view& v);

    /** Which heading is at a row and column of the screen, or -1. */
    int heading_at(int row, int column, const reader& r, const view& v) const;

    /** A page's row and column, of the screen's. @return false if not on it */
    bool on_page(int& row, int& column, const view& v) const;

protected:
    // For jicama, which has a page like these, and a list that is its own.

    enum tone { plain = 0, link_tone, note_tone, code_tone, fold_tone, found_tone, warn_tone };

    /** Where the page starts, past the contents. */
    int left(bool contents) const { return contents && beside() ? pane() + 2 : 1; }
    int pane() const;

    /** The first heading that is shown, so that the chosen one is. */
    std::size_t first_heading(const reader& r, const view& v) const;

    void put(int row, int column, const std::string& s) const;
    void tone_on(tone t, unsigned also = 0) const;
    void draw_page(const reader& r, const view& v) const;
    void draw_contents(const reader& r, const view& v) const;
    void draw_bottom(const view& v) const;

    int m_rows = 0;
    int m_cols = 0;
    bool m_colour = false;

    // -- Pictures, which are not curses' to draw: it has only so many pairs of
    // colours, and a photograph has more. Where one is, curses has blanks, and
    // it is written over them afterwards.

    /** What there is of them in a row of the screen, as it is written. */
    std::string strip_of(const reader& r, const view& v, std::size_t row) const;
    std::string colour(const std::uint8_t* rgb, bool behind) const;

    /** What was written in each row last, and what curses had in it. */
    std::vector<std::pair<std::string, std::string> > m_painted;

    enum class shades { none, few, many, all } m_shades = shades::none;
};

}
}
}

#endif // JLIB_APPS_BROWSER_SCREEN_HH
